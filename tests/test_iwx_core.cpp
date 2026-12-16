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

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwx;
using hombre::net::wifi::Radio;
using hombre::net::wifi::RadioState;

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
        return bus.inner.read32(bus.inner.ctx, reg);
    }

    static void write(void* ctx, u32 reg, u32 value) {
        LoggingBus& bus = self(ctx);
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
    return check::finish("test_iwx_core");
}
