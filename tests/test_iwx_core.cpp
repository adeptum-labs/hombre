/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#include "check.hpp"
#include "fake_ax200.hpp"
#include "net/iwx_core.hpp"
#include "net/iwx_dma.hpp"
#include "net/iwx_regs.hpp"
#include "net/wifi_sim.hpp"
#include "net/wifi_station.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwx;
using hombre::net::wifi::Radio;
using hombre::net::wifi::RadioState;

namespace wifi = hombre::net::wifi;

namespace {

std::vector<u8> read_firmware() {
    FILE* f = std::fopen("firmware/intel/iwlwifi-cc-a0-77.ucode", "rb");
    CHECK(f != nullptr);
    CHECK(std::fseek(f, 0, SEEK_END) == 0);
    const long bytes = std::ftell(f);
    CHECK(bytes > 0);
    CHECK(std::fseek(f, 0, SEEK_SET) == 0);
    std::vector<u8> data(static_cast<usize>(bytes));
    CHECK_EQ(std::fread(data.data(), 1, data.size(), f), data.size());
    std::fclose(f);
    return data;
}

struct LoggingBus {
    Bus inner;
    Bus outer;
    std::vector<std::string> lines;
    u32 max_spin = 0;
    u32 reads = 0;
    u32 writes = 0;

    explicit LoggingBus(FakeAx200& f) : inner(f.bus()) {
        outer = Bus{this, &LoggingBus::read, &LoggingBus::write,
                    &LoggingBus::clock, &LoggingBus::spin, &LoggingBus::log};
    }

    u64 now() { return inner.now_us(inner.ctx); }

    static LoggingBus& self(void* ctx) {
        return *static_cast<LoggingBus*>(ctx);
    }

    static u32 read(void* ctx, u32 reg) {
        LoggingBus& bus = self(ctx);
        ++bus.reads;
        return bus.inner.read32(bus.inner.ctx, reg);
    }

    static void write(void* ctx, u32 reg, u32 value) {
        LoggingBus& bus = self(ctx);
        ++bus.writes;
        bus.inner.write32(bus.inner.ctx, reg, value);
    }

    static u64 clock(void* ctx) {
        LoggingBus& bus = self(ctx);
        return bus.inner.now_us(bus.inner.ctx);
    }

    static void spin(void* ctx, u32 us) {
        LoggingBus& bus = self(ctx);
        CHECK(us <= 50);
        if (us > bus.max_spin) {
            bus.max_spin = us;
        }
        bus.inner.spin_us(bus.inner.ctx, us);
    }

    static void log(void* ctx, const char* line) {
        LoggingBus& bus = self(ctx);
        bus.lines.emplace_back(line);
        if (bus.inner.log != nullptr) {
            bus.inner.log(bus.inner.ctx, line);
        }
    }
};

void collect_copies(const LoggingBus& log, usize from, std::vector<u32>& out) {
    const std::string prefix = "iwx: CopySections ";
    for (usize i = from; i < log.lines.size(); ++i) {
        const std::string& line = log.lines[i];
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }
        u32 value = 0;
        bool any = false;
        for (usize at = prefix.size();
             at < line.size() && line[at] >= '0' && line[at] <= '9'; ++at) {
            value = value * 10u + static_cast<u32>(line[at] - '0');
            any = true;
        }
        if (any) {
            out.push_back(value);
        }
    }
}

std::vector<std::string> command_names(const std::vector<std::string>& lines) {
    std::vector<std::string> names;
    const std::string prefix = "iwx: command ";
    for (const std::string& line : lines) {
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }
        const usize start = prefix.size();
        usize end = line.find(' ', start);
        if (end == std::string::npos) {
            end = line.size();
        }
        names.push_back(line.substr(start, end - start));
    }
    return names;
}

bool has_line(const std::vector<std::string>& lines, const char* text) {
    for (const std::string& line : lines) {
        if (line.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

struct Rig {
    FakeAx200 fake;
    std::vector<u8> file;
    LoggingBus log;
    FwInfo fw_info{};
    FwLayout fw{};
    RingLayout layout{};
    DmaBlock rings{};
    DmaBlock fw_block{};
    Core core;
    bool attached = false;
    bool firmware = false;

    explicit Rig(bool blank_mac = false) : file(read_firmware()), log(fake) {
        fake.blank_mac = blank_mac;
        CHECK(fake.load_firmware(file.data(), static_cast<u32>(file.size())) ==
              FwError::Ok);
        CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()),
                             fw_info) == FwError::Ok);
        fw = fw_layout(fw_info);
        CHECK(fw.valid);
        layout = ring_layout();
        rings = fake.allocate(static_cast<u64>(layout.pages) * kPageBytes);
        fw_block = fake.allocate(static_cast<u64>(fw.pages) * kPageBytes);
        PciFacts pci{};
        pci.link_control = 0;
        pci.device_control2 = 1u << 10;
        pci.hw_rev = fake.hw_rev;
        attached = core.attach(log.outer, pci, rings);
        if (attached) {
            firmware =
                core.take_firmware(file.data(), static_cast<u32>(file.size()),
                                   fw_block) == FwError::Ok;
        }
    }

    RadioState run_to_ready(std::vector<u32>* copies = nullptr) {
        Radio radio = core.radio();
        RadioState state = RadioState::Starting;
        for (u32 ticks = 0; ticks < 4000; ++ticks) {
            const usize before = log.lines.size();
            fake.advance(1000);
            state = radio.service(radio.ctx);
            if (copies != nullptr) {
                collect_copies(log, before, *copies);
            }
            if (state == RadioState::Ready || state == RadioState::Failed ||
                state == RadioState::SwitchedOff) {
                return state;
            }
        }
        return state;
    }
};

wifi::ApSimConfig make_ap(const char* name, u8 channel, u8 id, i8 signal,
                          u16 interval = 100) {
    wifi::ApSimConfig config{};
    const usize length = std::strlen(name);
    config.ssid.length = static_cast<u8>(length <= wifi::kSsidBytes
                                            ? length
                                            : wifi::kSsidBytes);
    std::memcpy(config.ssid.bytes, name, config.ssid.length);
    const u8 bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, id};
    std::memcpy(config.bssid, bssid, sizeof bssid);
    config.channel = channel;
    config.kind = wifi::ApKind::Open;
    config.signal_dbm = signal;
    config.beacon_interval = interval;
    return config;
}

wifi::JoinParams make_join(const wifi::ApSimConfig& ap, u8 aid) {
    wifi::JoinParams params{};
    std::memcpy(params.bssid, ap.bssid, sizeof params.bssid);
    params.channel = ap.channel;
    params.five_ghz = ap.channel > 14;
    const u8 rates[] = {0x02, 0x04, 0x0b, 0x16, 0x0c, 0x12,
                        0x18, 0x24, 0x30, 0x48, 0x60, 0x6c};
    std::memcpy(params.rates, rates, sizeof rates);
    params.rate_count = static_cast<u8>(sizeof rates);
    params.short_preamble = true;
    params.short_slot = true;
    params.beacon_interval = ap.beacon_interval;
    params.aid = aid;
    return params;
}

bool run_while_busy(Rig& rig, Radio& radio, u32 ticks = 3000) {
    for (u32 i = 0; i < ticks; ++i) {
        const RadioState state = radio.service(radio.ctx);
        if (state == RadioState::Failed ||
            state == RadioState::SwitchedOff) {
            return false;
        }
        if (!radio.busy(radio.ctx)) {
            return true;
        }
        rig.fake.advance(1000);
    }
    return false;
}

u32 drain_radio(Radio& radio, u8* frame, u32 capacity, wifi::RxInfo& info) {
    return radio.receive(radio.ctx, frame, capacity, info);
}

struct StationCapture {
    Rig* rig = nullptr;
    std::vector<std::string> lines;
};

StationCapture* station_capture = nullptr;

u64 station_clock() {
    return station_capture->rig->log.now();
}

void station_random(void* out, usize bytes) {
    u8* const bytes_out = static_cast<u8*>(out);
    for (usize i = 0; i < bytes; ++i) {
        bytes_out[i] = static_cast<u8>(i * 37u + 11u);
    }
}

void station_log(const char* line) {
    station_capture->lines.emplace_back(line);
}

void brings_up_to_ready() {
    Rig rig;
    CHECK(rig.attached);
    CHECK(rig.firmware);
    CHECK_EQ(rig.fake.unknown_reads(), 0u);
    std::vector<u32> copies;
    CHECK(rig.run_to_ready(&copies) == RadioState::Ready);
    CHECK(rig.core.step() == Step::Ready);
    CHECK(rig.core.mac_ready());
    CHECK_EQ(rig.fake.unknown_reads(), 0u);
    CHECK_EQ(rig.fake.error_count(), 0u);
    CHECK(rig.fake.alive_posted());
    CHECK(rig.fake.logged("WaitAlive"));
    CHECK(rig.fake.logged("PostAlive"));
    CHECK(rig.log.max_spin <= 50u);
    CHECK(!copies.empty());
    for (const u32 bytes : copies) {
        CHECK(bytes > 0);
        CHECK(bytes <= 131072u);
    }
    const std::vector<std::string> expected = {
        "INIT_EXTENDED_CFG", "NVM_ACCESS_COMPLETE", "NVM_GET_INFO",
        "TX_ANT_CONFIG",     "BT_CONFIG",           "SOC_CONFIGURATION",
        "LTR_CONFIG",        "TEMP_REPORTING_THRESHOLDS", "POWER_TABLE",
        "MCC_UPDATE",        "SCAN_CFG",            "BEACON_FILTER",
    };
    const std::vector<std::string> seen = command_names(rig.log.lines);
    CHECK_EQ(seen.size(), expected.size());
    for (usize i = 0; i < expected.size() && i < seen.size(); ++i) {
        CHECK(seen[i] == expected[i]);
    }
    CHECK(!has_line(rig.log.lines, "PHY_CONFIGURATION"));
    CHECK(!has_line(rig.log.lines, "DQA_ENABLE"));
    const Radio radio = rig.core.radio();
    CHECK_EQ(radio.channel_count, 38u);
    CHECK_EQ(radio.mac[0], static_cast<u8>(0x02));
    CHECK_EQ(radio.mac[5], static_cast<u8>(0x01));
}

void no_alive_times_out_at_wait_alive() {
    Rig rig;
    rig.fake.no_alive = true;
    Radio radio = rig.core.radio();
    RadioState state = RadioState::Starting;
    u64 wait_started = 0;
    u64 failed_at = 0;
    for (u32 ticks = 0; ticks < 2000; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (wait_started == 0 && rig.core.step() == Step::WaitAlive) {
            wait_started = rig.log.now();
        }
        if (state == RadioState::Failed) {
            failed_at = rig.log.now();
            break;
        }
    }
    CHECK(state == RadioState::Failed);
    CHECK(wait_started != 0);
    CHECK(failed_at >= wait_started + 1000000);
    CHECK(failed_at < wait_started + 1000000 + 5000);
    CHECK(has_line(rig.log.lines, "WaitAlive"));
}

void gone_fails_in_one_tick_at_each_step() {
    const Step steps[] = {
        Step::Prepare,     Step::PersistenceBit, Step::SwReset,
        Step::ApmInit,     Step::ClockWait,      Step::MsiMode,
        Step::RfKillCheck, Step::CopySections,   Step::NicInit,
        Step::ContextInfo, Step::WaitAlive,      Step::FillRx,
        Step::WaitAliveNotif, Step::PostAlive,
    };
    for (const Step target : steps) {
        Rig rig;
        CHECK(rig.attached);
        CHECK(rig.firmware);
        Radio radio = rig.core.radio();
        bool reached = false;
        for (u32 ticks = 0; ticks < 2000; ++ticks) {
            rig.fake.advance(1000);
            radio.service(radio.ctx);
            if (rig.core.step() == target) {
                reached = true;
                break;
            }
            if (rig.core.step() == Step::Failed) {
                break;
            }
        }
        CHECK(reached);
        rig.fake.gone = true;
        CHECK(radio.service(radio.ctx) == RadioState::Failed);
        CHECK(rig.core.step() == Step::Failed);
    }
}

void rf_kill_before_bringup_gives_switched_off() {
    Rig rig;
    rig.fake.rf_kill(true);
    Radio radio = rig.core.radio();
    RadioState state = RadioState::Starting;
    for (u32 ticks = 0; ticks < 200; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (state == RadioState::SwitchedOff || state == RadioState::Failed) {
            break;
        }
    }
    CHECK(state == RadioState::SwitchedOff);
    CHECK(rig.core.step() == Step::SwitchedOff);
}

void ring_block_crossing_four_gib_is_refused() {
    FakeAx200 fake;
    Core core;
    PciFacts pci{};
    pci.hw_rev = fake.hw_rev;
    const u64 bytes = static_cast<u64>(ring_layout().pages) * kPageBytes;
    DmaBlock high = fake.allocate_at(0xfffff000ull, bytes);
    Bus bus = fake.bus();
    CHECK(!core.attach(bus, pci, high));
    CHECK(!core.attached());
}

void lar_disabled_skips_mcc_update() {
    Rig rig;
    rig.fake.lar_enabled = false;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    const std::vector<std::string> seen = command_names(rig.log.lines);
    for (const std::string& name : seen) {
        CHECK(name != "MCC_UPDATE");
    }
}

void nvm_without_5ghz_only_offers_2ghz() {
    Rig rig;
    rig.fake.nvm_band_52 = false;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    const Radio radio = rig.core.radio();
    CHECK_EQ(radio.channel_count, 13u);
    for (u32 i = 0; i < radio.channel_count; ++i) {
        CHECK(!radio.channels[i].five_ghz);
    }
    CHECK_EQ(radio.channels[0].number, static_cast<u8>(1));
    CHECK_EQ(radio.channels[12].number, static_cast<u8>(13));
}

void dropped_nvm_reply_fails_at_one_second() {
    Rig rig;
    rig.fake.drop_reply(wide_id(kRegulatoryAndNvmGroup, kNvmGetInfo));
    Radio radio = rig.core.radio();
    RadioState state = RadioState::Starting;
    for (u32 ticks = 0; ticks < 3000; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (state == RadioState::Failed) {
            break;
        }
    }
    CHECK(state == RadioState::Failed);
    CHECK(has_line(rig.log.lines, "NVM_GET_INFO"));
}

void blank_mac_is_read_again_before_ready() {
    Rig rig(true);
    CHECK(rig.attached);
    CHECK(rig.firmware);
    CHECK(!rig.core.mac_ready());
    Radio radio = rig.core.radio();
    const u8 valid[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    bool set = false;
    RadioState state = RadioState::Starting;
    for (u32 ticks = 0; ticks < 3000; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (rig.core.step() == Step::Runtime && !set) {
            rig.fake.set_mac(valid);
            set = true;
        }
        if (state == RadioState::Ready || state == RadioState::Failed) {
            break;
        }
    }
    CHECK(set);
    CHECK(state == RadioState::Ready);
    CHECK(rig.core.mac_ready());
    const Radio after = rig.core.radio();
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(after.mac[i], valid[i]);
    }
}

void restrict_to_channel(Rig& rig, u8 channel, bool five_ghz) {
    for (const wifi::RadioChannel& c : kIwxChannels) {
        rig.fake.set_nvm_channel(c.number, c.five_ghz, false);
    }
    rig.fake.set_nvm_channel(channel, five_ghz, true, true, false);
}

void scan_receives_three_access_points() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    wifi::ApSim aps[3];
    const wifi::ApSimConfig configs[3] = {
        make_ap("one", 1, 1, -40), make_ap("six", 6, 2, -55),
        make_ap("high", 36, 3, -60)};
    for (u32 i = 0; i < 3; ++i) {
        aps[i].configure(configs[i]);
        rig.fake.add_ap(aps[i]);
    }
    Radio radio = rig.core.radio();
    CHECK(radio.scan(radio.ctx, nullptr));
    bool seen[3] = {false, false, false};
    i8 signal[3] = {0, 0, 0};
    u8 frame[2400]{};
    for (u32 ticks = 0; ticks < 4000; ++ticks) {
        rig.fake.advance(1000);
        radio.service(radio.ctx);
        for (;;) {
            wifi::RxInfo info{};
            const u32 bytes = drain_radio(radio, frame, sizeof frame, info);
            if (bytes == 0) {
                break;
            }
            if (frame[0] != 0x80) {
                continue;
            }
            for (u32 i = 0; i < 3; ++i) {
                if (info.channel == configs[i].channel) {
                    seen[i] = true;
                    signal[i] = info.signal_dbm;
                }
            }
        }
        if (!radio.busy(radio.ctx)) {
            break;
        }
    }
    CHECK(!radio.busy(radio.ctx));
    for (u32 i = 0; i < 3; ++i) {
        CHECK(seen[i]);
        const int diff = static_cast<int>(signal[i]) -
                         static_cast<int>(configs[i].signal_dbm);
        CHECK(diff >= -1 && diff <= 1);
    }
}

void directed_scan_carries_ssid() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::Ssid ssid{};
    ssid.length = 4;
    std::memcpy(ssid.bytes, "test", 4);
    CHECK(radio.scan(radio.ctx, &ssid));
    const scan_req_umac_v14* const req = reinterpret_cast<const scan_req_umac_v14*>(
        rig.rings.virt + rig.layout.large_command);
    CHECK_EQ(req->scan_params.probe_params.direct_scan[0].id,
             static_cast<u8>(0));
    CHECK_EQ(req->scan_params.probe_params.direct_scan[0].len,
             ssid.length);
    CHECK(std::memcmp(req->scan_params.probe_params.direct_scan[0].ssid,
                      ssid.bytes, ssid.length) == 0);
    CHECK((req->scan_params.channel_params.channel_config[0].flags & 1u) != 0);
    for (u32 ticks = 0; ticks < 4000 && radio.busy(radio.ctx); ++ticks) {
        rig.fake.advance(1000);
        radio.service(radio.ctx);
    }
    CHECK(!radio.busy(radio.ctx));
}

void frame_queue_full_stalls_without_loss() {
    Rig rig;
    restrict_to_channel(rig, 1, false);
    CHECK(rig.run_to_ready() == RadioState::Ready);
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("flood", 1, 4, -45, 1);
    ap.configure(config);
    rig.fake.add_ap(ap);
    Radio radio = rig.core.radio();
    CHECK(radio.scan(radio.ctx, nullptr));
    u8 frame[2400]{};
    u32 received = 0;
    std::vector<bool> seen_seq(4096, false);
    u32 trigger = 0;
    bool trigger_stable = true;
    bool have_trigger = false;
    for (u32 ticks = 0; ticks < 260; ++ticks) {
        rig.fake.advance(1000);
        radio.service(radio.ctx);
        if (ticks >= 42 && ticks < 47) {
            const u32 current = rig.fake.rfh_widx_trg();
            CHECK((current & 7u) == 0);
            if (!have_trigger) {
                trigger = current;
                have_trigger = true;
            } else if (current != trigger) {
                trigger_stable = false;
            }
        }
        if (ticks >= 46) {
            for (;;) {
                wifi::RxInfo info{};
                const u32 bytes = drain_radio(radio, frame, sizeof frame, info);
                if (bytes == 0) {
                    break;
                }
                ++received;
                CHECK(bytes >= 24);
                const u16 seq =
                    static_cast<u16>((static_cast<u32>(frame[22]) |
                                      (static_cast<u32>(frame[23]) << 8)) >>
                                     4) &
                    0x0fffu;
                CHECK(!seen_seq[seq]);
                seen_seq[seq] = true;
            }
        }
        if (ticks >= 46 && !radio.busy(radio.ctx)) {
            break;
        }
    }
    for (;;) {
        wifi::RxInfo info{};
        const u32 bytes = drain_radio(radio, frame, sizeof frame, info);
        if (bytes == 0) {
            break;
        }
        ++received;
        CHECK(bytes >= 24);
        const u16 seq =
            static_cast<u16>((static_cast<u32>(frame[22]) |
                              (static_cast<u32>(frame[23]) << 8)) >>
                             4) &
            0x0fffu;
        CHECK(!seen_seq[seq]);
        seen_seq[seq] = true;
    }
    CHECK(!radio.busy(radio.ctx));
    CHECK(have_trigger);
    CHECK(trigger_stable);
    CHECK_EQ(received, rig.fake.air_frames_delivered());
    CHECK_EQ(rig.fake.error_count(), 0u);
}

void scan_without_completion_aborts_after_ten_seconds() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    rig.fake.drop_reply(wide_id(kLegacyGroup, kScanCompleteUmac));
    Radio radio = rig.core.radio();
    CHECK(radio.scan(radio.ctx, nullptr));
    const u64 start = rig.log.now();
    u64 ended = 0;
    for (u32 ticks = 0; ticks < 12000; ++ticks) {
        rig.fake.advance(1000);
        radio.service(radio.ctx);
        if (!radio.busy(radio.ctx)) {
            ended = rig.log.now();
            break;
        }
    }
    CHECK(ended != 0);
    CHECK(ended >= start + 10000000);
    CHECK(ended < start + 10000000 + 5000);
    CHECK(rig.fake.logged("SCAN_ABORT_UMAC"));
    rig.fake.advance(1000);
    radio.service(radio.ctx);
}

void oversized_packet_mid_buffer_keeps_earlier_frames() {
    Rig rig;
    restrict_to_channel(rig, 1, false);
    CHECK(rig.run_to_ready() == RadioState::Ready);
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("middle", 1, 5, -45, 1);
    ap.configure(config);
    rig.fake.add_ap(ap);
    Radio radio = rig.core.radio();
    CHECK(radio.scan(radio.ctx, nullptr));
    rig.fake.advance(1000);
    radio.service(radio.ctx);
    rig.fake.advance(1000);
    rig.fake.oversized_packet = true;
    rig.fake.advance(2000);
    rig.fake.oversized_packet = false;
    rig.fake.advance(1000);
    radio.service(radio.ctx);
    u8 frame[2400]{};
    wifi::RxInfo info{};
    const u32 bytes = drain_radio(radio, frame, sizeof frame, info);
    CHECK(bytes >= 24);
    CHECK_EQ(frame[0], static_cast<u8>(0x80));
}

void join_open(Rig& rig, Radio& radio, wifi::ApSim& ap,
               const wifi::ApSimConfig& config) {
    ap.configure(config);
    rig.fake.add_ap(ap);
    const wifi::JoinParams params = make_join(config, 0);
    CHECK(radio.join(radio.ctx, params));
    CHECK(run_while_busy(rig, radio));
}

void associate_open(Rig& rig, Radio& radio, const wifi::ApSimConfig& config) {
    const wifi::JoinParams params = make_join(config, 1);
    CHECK(radio.associate(radio.ctx, params));
    CHECK(run_while_busy(rig, radio));
}

void join_associate_leave_match_model_state() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("order", 6, 6, -50);
    const usize before = command_names(rig.log.lines).size();
    join_open(rig, radio, ap, config);
    CHECK(rig.fake.phy_active());
    CHECK(rig.fake.mac_active());
    CHECK(rig.fake.binding_active());
    CHECK(rig.fake.station_active());
    CHECK(rig.fake.queue1_active());
    CHECK(rig.fake.session_active());
    CHECK(!rig.fake.associated());
    associate_open(rig, radio, config);
    CHECK(rig.fake.associated());
    CHECK(rig.fake.last_mac_assoc());
    CHECK_EQ(rig.fake.last_mac_assoc_id(), 1u);
    CHECK(rig.fake.have_last_beacon());
    CHECK_EQ(rig.fake.last_mac_dtim_tsf(), rig.fake.last_beacon_tsf());
    CHECK_EQ(rig.fake.last_mac_dtim_time(), rig.fake.last_beacon_gp2());
    CHECK_EQ(rig.fake.last_mac_dtim_interval(),
             static_cast<u32>(config.beacon_interval) * 1u);
    CHECK(radio.leave(radio.ctx));
    CHECK(run_while_busy(rig, radio));
    CHECK(!rig.fake.phy_active());
    CHECK(!rig.fake.mac_active());
    CHECK(!rig.fake.binding_active());
    CHECK(!rig.fake.station_active());
    CHECK(!rig.fake.queue1_active());
    CHECK(!rig.fake.session_active());
    CHECK(!rig.fake.associated());
    const std::vector<std::string> expected = {
        "PHY_CONTEXT", "RLC_CONFIG", "MAC_CONTEXT", "BINDING",
        "ADD_STA", "SCD_QUEUE_CONFIG", "STATISTICS_CMD", "SESSION_PROTECTION",
        "ADD_STA", "MAC_CONTEXT", "SF_CFG", "MCAST_FILTER",
        "MAC_PM_POWER_TABLE", "TLC_MNG_CONFIG", "TX_PATH_FLUSH",
        "SF_CFG", "MAC_CONTEXT", "SESSION_PROTECTION", "SCD_QUEUE_CONFIG",
        "REMOVE_STA", "BINDING", "MAC_CONTEXT", "PHY_CONTEXT"};
    const std::vector<std::string> seen = command_names(rig.log.lines);
    CHECK_EQ(seen.size() - before, expected.size());
    for (usize i = 0; i < expected.size() && before + i < seen.size(); ++i) {
        CHECK(seen[before + i] == expected[i]);
    }
}

void failed_binding_add_skips_binding_removal() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    const wifi::ApSimConfig config = make_ap("fail", 6, 7, -50);
    wifi::ApSim ap;
    ap.configure(config);
    rig.fake.add_ap(ap);
    rig.fake.set_command_status(wide_id(kLongGroup, kBindingContextCmd), 1);
    CHECK(radio.join(radio.ctx, make_join(config, 0)));
    CHECK(run_while_busy(rig, radio));
    CHECK(!radio.busy(radio.ctx));
    CHECK(rig.fake.phy_active());
    CHECK(rig.fake.mac_active());
    CHECK(!rig.fake.binding_active());
    CHECK(!rig.fake.station_active());
    const usize before = command_names(rig.log.lines).size();
    CHECK(radio.leave(radio.ctx));
    CHECK(run_while_busy(rig, radio));
    const std::vector<std::string> expected = {"MAC_CONTEXT", "PHY_CONTEXT"};
    const std::vector<std::string> seen = command_names(rig.log.lines);
    CHECK_EQ(seen.size() - before, expected.size());
    for (usize i = 0; i < expected.size() && before + i < seen.size(); ++i) {
        CHECK(seen[before + i] == expected[i]);
    }
    CHECK(!rig.fake.phy_active());
    CHECK(!rig.fake.mac_active());
    CHECK(!rig.fake.binding_active());
}

void send_refuses_at_high_mark_and_resumes() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("traffic", 6, 8, -50);
    join_open(rig, radio, ap, config);
    associate_open(rig, radio, config);
    u8 frame[36]{};
    frame[0] = 0x08;
    frame[1] = 0x01;
    std::memcpy(frame + 4, config.bssid, 6);
    std::memcpy(frame + 10, radio.mac, 6);
    std::memcpy(frame + 16, config.bssid, 6);
    rig.fake.tx_batch = 10;
    u32 accepted = 0;
    u32 first_refused = 0;
    bool resumed = false;
    for (u32 ticks = 0; ticks < 2000 && accepted < 300; ++ticks) {
        while (accepted < 300) {
            if (radio.send(radio.ctx, frame, sizeof frame)) {
                ++accepted;
                if (first_refused != 0) {
                    resumed = true;
                }
                continue;
            }
            if (first_refused == 0) {
                first_refused = accepted;
            }
            break;
        }
        if (accepted >= 300) {
            break;
        }
        rig.fake.advance(1000);
        radio.service(radio.ctx);
    }
    CHECK_EQ(accepted, 300u);
    CHECK_EQ(first_refused, 224u);
    CHECK(resumed);
    CHECK_EQ(rig.fake.frames_sent(), 300u);
    CHECK_EQ(rig.fake.error_count(), 0u);
}

void missed_beacons_reset_on_beacon() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("beacon", 6, 9, -50);
    join_open(rig, radio, ap, config);
    associate_open(rig, radio, config);
    rig.fake.set_missed_beacons(8);
    rig.fake.advance(1000);
    radio.service(radio.ctx);
    CHECK_EQ(radio.missed_beacons(radio.ctx), 8u);
    rig.fake.advance(200000);
    radio.service(radio.ctx);
    CHECK_EQ(radio.missed_beacons(radio.ctx), 0u);
}

void firmware_error_logs_tables_and_restarts() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("recover", 6, 10, -50);
    join_open(rig, radio, ap, config);
    associate_open(rig, radio, config);
    rig.fake.software_error();
    rig.fake.advance(1000);
    const RadioState first = radio.service(radio.ctx);
    CHECK(first == RadioState::Starting);
    CHECK(rig.fake.logged("NMI_INTERRUPT_WDG"));
    CHECK(rig.fake.logged("NMI_INTERRUPT_UMAC_FATAL"));
    const usize mark = rig.log.lines.size();
    std::vector<u32> copies;
    RadioState state = RadioState::Starting;
    for (u32 ticks = 0; ticks < 4000; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        collect_copies(rig.log, mark, copies);
        if (state == RadioState::Ready || state == RadioState::Failed) {
            break;
        }
    }
    CHECK(state == RadioState::Ready);
    CHECK(!copies.empty());
    CHECK_EQ(rig.fake.error_count(), 0u);
}

void four_errors_within_minute_fail() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    for (u32 n = 0; n < 4; ++n) {
        rig.fake.software_error();
        rig.fake.advance(1000);
        RadioState state = radio.service(radio.ctx);
        if (n < 3) {
            CHECK(state == RadioState::Starting);
            for (u32 ticks = 0; ticks < 4000; ++ticks) {
                rig.fake.advance(1000);
                state = radio.service(radio.ctx);
                if (state == RadioState::Ready ||
                    state == RadioState::Failed) {
                    break;
                }
            }
            CHECK(state == RadioState::Ready);
        } else {
            CHECK(state == RadioState::Failed);
            CHECK(rig.core.step() == Step::Failed);
        }
    }
    for (u32 ticks = 0; ticks < 50; ++ticks) {
        rig.fake.advance(1000);
        CHECK(radio.service(radio.ctx) == RadioState::Failed);
    }
}

void rf_kill_stops_and_resumes() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("switch", 6, 11, -50);
    join_open(rig, radio, ap, config);
    associate_open(rig, radio, config);
    rig.fake.rf_kill(true);
    RadioState state = RadioState::Ready;
    for (u32 ticks = 0; ticks < 20; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (state == RadioState::SwitchedOff) {
            break;
        }
    }
    CHECK(state == RadioState::SwitchedOff);
    CHECK(rig.core.step() == Step::SwitchedOff);
    CHECK(rig.fake.dma_stopped());
    rig.fake.rf_kill(false);
    for (u32 ticks = 0; ticks < 4000; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
        if (state == RadioState::Ready || state == RadioState::Failed) {
            break;
        }
    }
    CHECK(state == RadioState::Ready);
    CHECK(rig.core.step() == Step::Ready);
    CHECK_EQ(rig.fake.error_count(), 0u);
}

void quiesce_stops_in_every_step() {
    const Step steps[] = {
        Step::Prepare,     Step::PersistenceBit, Step::SwReset,
        Step::ApmInit,     Step::ClockWait,      Step::MsiMode,
        Step::RfKillCheck, Step::CopySections,   Step::NicInit,
        Step::ContextInfo, Step::WaitAlive,      Step::FillRx,
        Step::WaitAliveNotif, Step::PostAlive,   Step::InitConfig,
        Step::WaitInitComplete, Step::NvmGetInfo, Step::Runtime,
        Step::Ready,
    };
    for (const Step target : steps) {
        Rig rig;
        CHECK(rig.attached);
        CHECK(rig.firmware);
        Radio radio = rig.core.radio();
        bool reached = false;
        if (target == Step::Ready) {
            reached = rig.run_to_ready() == RadioState::Ready;
        } else {
            for (u32 ticks = 0; ticks < 4000; ++ticks) {
                rig.fake.advance(1000);
                radio.service(radio.ctx);
                if (rig.core.step() == target) {
                    reached = true;
                    break;
                }
                if (rig.core.step() == Step::Failed ||
                    rig.core.step() == Step::SwitchedOff) {
                    break;
                }
            }
        }
        CHECK(reached);
        CHECK(rig.core.quiesce());
        CHECK(rig.fake.dma_stopped());
        const u32 reads = rig.log.reads;
        const u32 writes = rig.log.writes;
        const u32 errors = rig.fake.error_count();
        const u32 commands = rig.fake.commands_processed();
        const u32 frames = rig.fake.frames_sent();
        for (u32 i = 0; i < 3; ++i) {
            radio.service(radio.ctx);
        }
        CHECK(!radio.busy(radio.ctx));
        u8 frame[64]{};
        wifi::RxInfo info{};
        CHECK_EQ(radio.receive(radio.ctx, frame, sizeof frame, info), 0u);
        CHECK(!radio.send(radio.ctx, frame, 24));
        CHECK_EQ(rig.log.reads, reads);
        CHECK_EQ(rig.log.writes, writes);
        CHECK_EQ(rig.fake.error_count(), errors);
        CHECK_EQ(rig.fake.commands_processed(), commands);
        CHECK_EQ(rig.fake.frames_sent(), frames);
    }
}

void quiesce_mid_copy_and_with_command_in_flight() {
    {
        Rig rig;
        CHECK(rig.attached);
        CHECK(rig.firmware);
        Radio radio = rig.core.radio();
        for (u32 ticks = 0; ticks < 4000 && rig.core.step() != Step::CopySections;
             ++ticks) {
            rig.fake.advance(1000);
            radio.service(radio.ctx);
        }
        for (u32 ticks = 0; ticks < 2 && rig.core.step() == Step::CopySections;
             ++ticks) {
            rig.fake.advance(1000);
            radio.service(radio.ctx);
        }
        CHECK(rig.core.step() == Step::CopySections);
        CHECK(rig.core.quiesce());
        CHECK(rig.fake.dma_stopped());
    }
    {
        Rig rig;
        CHECK(rig.run_to_ready() == RadioState::Ready);
        Radio radio = rig.core.radio();
        const wifi::ApSimConfig config = make_ap("flight", 6, 12, -50);
        CHECK(radio.join(radio.ctx, make_join(config, 0)));
        rig.fake.advance(1000);
        radio.service(radio.ctx);
        CHECK(rig.core.quiesce());
        CHECK(rig.fake.dma_stopped());
        const u32 writes = rig.log.writes;
        rig.fake.advance(1000);
        CHECK(radio.service(radio.ctx) == RadioState::Failed);
        CHECK_EQ(rig.log.writes, writes);
    }
}

void station_sees_network_loss_and_restart() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("station", 6, 13, -45);
    ap.configure(config);
    rig.fake.add_ap(ap);
    StationCapture capture;
    capture.rig = &rig;
    station_capture = &capture;
    wifi::StationHooks hooks{};
    hooks.now_us = &station_clock;
    hooks.random = &station_random;
    hooks.log = &station_log;
    wifi::Station station;
    station.attach(radio, hooks);
    CHECK(station.choose(config.ssid, nullptr));
    bool connected = false;
    for (u32 ticks = 0; ticks < 12000; ++ticks) {
        rig.fake.advance(1000);
        station.poll();
        wifi::WifiStatus status{};
        station.status(status);
        if (status.state == wifi::WifiState::Connected &&
            !radio.busy(radio.ctx)) {
            connected = true;
            break;
        }
    }
    CHECK(connected);
    CHECK(station.link().up);
    rig.fake.software_error();
    rig.fake.advance(1000);
    station.poll();
    CHECK(!station.link().up);
    wifi::WifiStatus lost{};
    station.status(lost);
    CHECK(lost.state != wifi::WifiState::Connected);
    bool ready_again = false;
    for (u32 ticks = 0; ticks < 4000; ++ticks) {
        rig.fake.advance(1000);
        station.poll();
        if (rig.core.step() == Step::Ready) {
            ready_again = true;
            break;
        }
    }
    CHECK(ready_again);
}

}

void hardware_error_stops_for_good() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    rig.fake.hardware_error();
    for (u32 ticks = 0; ticks < 100; ++ticks) {
        rig.fake.advance(1000);
        CHECK(radio.service(radio.ctx) == RadioState::Failed);
    }
    CHECK(rig.core.step() == Step::Failed);
}

void leave_during_join_removes_what_was_added() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("abort", 6, 11, -50);
    ap.configure(config);
    rig.fake.add_ap(ap);
    CHECK(radio.join(radio.ctx, make_join(config, 0)));
    rig.fake.advance(1000);
    radio.service(radio.ctx);
    CHECK(radio.leave(radio.ctx));
    CHECK(run_while_busy(rig, radio));
    CHECK(!rig.fake.phy_active());
    CHECK(!rig.fake.mac_active());
    CHECK(!rig.fake.binding_active());
    CHECK(!rig.fake.station_active());
    CHECK(radio.join(radio.ctx, make_join(config, 0)));
}

void attach_stops_firmware_left_running() {
    FakeAx200 fake;
    LoggingBus log(fake);
    const RingLayout layout = ring_layout();
    const DmaBlock rings =
        fake.allocate(static_cast<u64>(layout.pages) * kPageBytes);
    PciFacts pci{};
    pci.hw_rev = fake.hw_rev;
    fake.leave_running();
    Core core;
    CHECK(core.attach(log.outer, pci, rings));
    CHECK(fake.dma_stopped());

    fake.leave_running();
    fake.stuck_master = true;
    CHECK(!core.attach(log.outer, pci, rings));
    CHECK(!core.attached());
}

void unanswered_command_at_runtime_restarts_the_card() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    rig.fake.drop_reply(wide_id(kLongGroup, kScanReqUmac));
    CHECK(radio.scan(radio.ctx, nullptr));
    RadioState state = RadioState::Ready;
    for (u32 ticks = 0; ticks < 2000 && state == RadioState::Ready; ++ticks) {
        rig.fake.advance(1000);
        state = radio.service(radio.ctx);
    }
    CHECK(state == RadioState::Starting);
    CHECK(rig.run_to_ready() == RadioState::Ready);
}

void leave_during_timing_update_runs_every_step() {
    Rig rig;
    CHECK(rig.run_to_ready() == RadioState::Ready);
    Radio radio = rig.core.radio();
    wifi::ApSim ap;
    const wifi::ApSimConfig config = make_ap("late", 6, 12, -50);
    ap.configure(config);
    // The access point is heard only after the association, so the timing
    // follows in a command of its own.
    CHECK(radio.join(radio.ctx, make_join(config, 0)));
    CHECK(run_while_busy(rig, radio));
    associate_open(rig, radio, config);
    rig.fake.add_ap(ap);
    const u32 processed = rig.fake.commands_processed();
    for (u32 ticks = 0;
         ticks < 3000 && rig.fake.commands_processed() == processed; ++ticks) {
        rig.fake.advance(1000);
        radio.service(radio.ctx);
    }
    CHECK(rig.fake.commands_processed() != processed);
    const usize mark = rig.log.lines.size();
    CHECK(radio.leave(radio.ctx));
    CHECK(run_while_busy(rig, radio));
    CHECK(has_line({rig.log.lines.begin() + mark, rig.log.lines.end()},
                   "TX_PATH_FLUSH"));
    CHECK(!rig.fake.station_active());
    CHECK(!rig.fake.phy_active());
    CHECK_EQ(rig.fake.error_count(), 0u);
}

int main() {
    brings_up_to_ready();
    no_alive_times_out_at_wait_alive();
    gone_fails_in_one_tick_at_each_step();
    rf_kill_before_bringup_gives_switched_off();
    ring_block_crossing_four_gib_is_refused();
    lar_disabled_skips_mcc_update();
    nvm_without_5ghz_only_offers_2ghz();
    dropped_nvm_reply_fails_at_one_second();
    blank_mac_is_read_again_before_ready();
    scan_receives_three_access_points();
    directed_scan_carries_ssid();
    frame_queue_full_stalls_without_loss();
    scan_without_completion_aborts_after_ten_seconds();
    oversized_packet_mid_buffer_keeps_earlier_frames();
    join_associate_leave_match_model_state();
    failed_binding_add_skips_binding_removal();
    send_refuses_at_high_mark_and_resumes();
    missed_beacons_reset_on_beacon();
    firmware_error_logs_tables_and_restarts();
    four_errors_within_minute_fail();
    rf_kill_stops_and_resumes();
    quiesce_stops_in_every_step();
    quiesce_mid_copy_and_with_command_in_flight();
    station_sees_network_loss_and_restart();
    hardware_error_stops_for_good();
    attach_stops_firmware_left_running();
    unanswered_command_at_runtime_restarts_the_card();
    leave_during_timing_update_runs_every_step();
    leave_during_join_removes_what_was_added();
    return check::finish("test_iwx_core");
}
