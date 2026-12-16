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
#include "net/iwx_fw.hpp"
#include "net/wifi_device.hpp"
#include "net/wifi_frames.hpp"
#include "net/wifi_radio.hpp"
#include "net/wifi_sim.hpp"
#include "net/wifi_station.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwx;
using namespace hombre::net::wifi;

namespace {

constexpr u8 kOwn[kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kPeer[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
constexpr u8 kBroadcast[kMacBytes] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
constexpr char kSsid[] = "hombre-ax200";
constexpr char kPassphrase[] = "correct horse";
constexpr u32 kAirBytes = 2400;
constexpr u32 kEtherBytes = 1600;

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

void copy_bytes(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

bool same_bytes(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

Ssid make_ssid(const char* text) {
    Ssid ssid{};
    u32 length = 0;
    while (length < kSsidBytes && text[length] != '\0') {
        ssid.bytes[length] = static_cast<u8>(text[length]);
        ++length;
    }
    ssid.length = static_cast<u8>(length);
    return ssid;
}

u32 make_ethernet(u8* out, const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes],
                  u8 fill, u32 payload) {
    copy_bytes(out, dst, kMacBytes);
    copy_bytes(out + 6, src, kMacBytes);
    out[12] = 0x08;
    out[13] = 0x00;
    for (u32 i = 0; i < payload; ++i) {
        out[14 + i] = static_cast<u8>(fill + i);
    }
    return 14 + payload;
}

struct Rig;

Rig* g_rig = nullptr;

u64 read_clock();
void collect(const char* line);

u32 g_random = 0x2545f491u;

void next_random(void* out, usize bytes) {
    u8* const to = static_cast<u8*>(out);
    for (usize i = 0; i < bytes; ++i) {
        g_random ^= g_random << 13;
        g_random ^= g_random >> 17;
        g_random ^= g_random << 5;
        to[i] = static_cast<u8>(g_random);
    }
}

struct Rig {
    FakeAx200 fake;
    std::vector<u8> file;
    Bus bus{};
    FwInfo fw_info{};
    FwLayout fw{};
    RingLayout layout{};
    DmaBlock rings{};
    DmaBlock fw_block{};
    Core core;
    ApSim ap;
    Radio inner{};
    Station station;
    std::vector<std::string> lines;
    std::vector<u8> last_data_sent;
    std::vector<u8> last_data_received;
    u32 scans = 0;
    u32 probes = 0;
    u32 probe_responses = 0;
    u32 sent_frames = 0;

    static RadioState wrap_service(void*) {
        return g_rig->inner.service(g_rig->inner.ctx);
    }

    static bool wrap_scan(void*, const Ssid* ssid) {
        const bool started = g_rig->inner.scan(g_rig->inner.ctx, ssid);
        if (started) {
            ++g_rig->scans;
        }
        return started;
    }

    static bool wrap_send(void*, const u8* frame, u32 bytes) {
        Rig& self = *g_rig;
        ++self.sent_frames;
        if (frame != nullptr && bytes <= kAirBytes && bytes >= 24) {
            if ((frame[0] & 0x0cu) == 0x08u) {
                self.last_data_sent.assign(frame, frame + bytes);
            }
            if ((frame[0] & 0xfcu) == 0x40u) {
                ++self.probes;
            }
        }
        return self.inner.send(self.inner.ctx, frame, bytes);
    }

    static u32 wrap_receive(void*, u8* out, u32 capacity, RxInfo& info) {
        Rig& self = *g_rig;
        const u32 bytes = self.inner.receive(self.inner.ctx, out, capacity, info);
        if (bytes != 0 && out != nullptr && bytes <= kAirBytes && bytes >= 24) {
            if ((out[0] & 0x0cu) == 0x08u) {
                self.last_data_received.assign(out, out + bytes);
            }
            if ((out[0] & 0xfcu) == 0x50u) {
                ++self.probe_responses;
            }
        }
        return bytes;
    }

    Rig() : file(read_firmware()) {
        fake.set_mac(kOwn);
        CHECK(fake.load_firmware(file.data(), static_cast<u32>(file.size())) ==
              FwError::Ok);
        CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()),
                             fw_info) == FwError::Ok);
        fw = fw_layout(fw_info);
        CHECK(fw.valid);
        layout = ring_layout();
        rings = fake.allocate(static_cast<u64>(layout.pages) * kPageBytes);
        fw_block = fake.allocate(static_cast<u64>(fw.pages) * kPageBytes);
        bus = fake.bus();
        PciFacts pci{};
        pci.link_control = 0;
        pci.device_control2 = 1u << 10;
        pci.hw_rev = fake.hw_rev;
        CHECK(core.attach(bus, pci, rings));
        CHECK(core.take_firmware(file.data(), static_cast<u32>(file.size()),
                                 fw_block) == FwError::Ok);
        // Taken before bring-up, as the kernel takes it.
        inner = core.radio();
        Radio r = inner;
        bool ready = false;
        for (u32 ticks = 0; ticks < 4000; ++ticks) {
            fake.advance(1000);
            if (r.service(r.ctx) == RadioState::Ready) {
                ready = true;
                break;
            }
        }
        CHECK(ready);
    }

    ApSim& setup_ap(ApKind kind, const char* ssid, u8 channel, i8 signal,
                    const char* passphrase = nullptr) {
        ApSimConfig config{};
        config.ssid = make_ssid(ssid);
        copy_bytes(config.bssid, kApMac, kMacBytes);
        config.channel = channel;
        config.kind = kind;
        config.passphrase = kind == ApKind::Open ? nullptr : passphrase;
        config.signal_dbm = signal;
        config.seed = 7;
        ap.configure(config);
        return ap;
    }

    void start() {
        g_rig = this;
        lines.clear();
        last_data_sent.clear();
        last_data_received.clear();
        scans = 0;
        probes = 0;
        probe_responses = 0;
        sent_frames = 0;
        fake.add_ap(ap);
        Radio r = inner;
        r.service = &Rig::wrap_service;
        r.scan = &Rig::wrap_scan;
        r.send = &Rig::wrap_send;
        r.receive = &Rig::wrap_receive;
        StationHooks hooks{};
        hooks.now_us = &read_clock;
        hooks.random = &next_random;
        hooks.log = &collect;
        station.attach(r, hooks);
        step();
        CHECK_EQ(state(), WifiState::NoNetwork);
    }

    u64 now() const {
        return bus.now_us(bus.ctx);
    }

    void step(u32 ms = 1) {
        for (u32 i = 0; i < ms; ++i) {
            fake.advance(1000);
            station.poll();
        }
    }

    WifiState state() const {
        WifiStatus status{};
        station.status(status);
        return status.state;
    }

    bool logged(const char* text) const {
        for (const std::string& line : lines) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    template <typename Pred>
    bool run_until(u32 max_ms, Pred pred) {
        for (u32 i = 0; i < max_ms; ++i) {
            step();
            if (pred()) {
                return true;
            }
        }
        return false;
    }

    bool connect_within(u32 max_ms) {
        return run_until(max_ms, [this] { return state() == WifiState::Connected; });
    }

    u32 receive_within(u8* out, u32 capacity, u32 max_ms) {
        for (u32 i = 0; i < max_ms; ++i) {
            step();
            const u32 bytes = station.receive_ethernet(out, capacity);
            if (bytes != 0) {
                return bytes;
            }
        }
        return 0;
    }
};

u64 read_clock() {
    return g_rig->bus.now_us(g_rig->bus.ctx);
}

void collect(const char* line) {
    g_rig->lines.emplace_back(line);
}

void check_uplink(Rig& rig, ApSim& ap, bool protected_on_air) {
    u8 eth[128];
    const u32 bytes = make_ethernet(eth, kPeer, kOwn, 0x30, 40);
    CHECK(rig.station.send_ethernet(eth, bytes));
    CHECK(rig.last_data_sent.size() >= 24);
    CHECK_EQ((rig.last_data_sent[1] & 0x40) != 0, protected_on_air);
    u8 relayed[kMaxFrameBytes];
    CHECK_EQ(ap.to_ds(relayed, sizeof relayed), bytes);
    CHECK(same_bytes(relayed, eth, bytes));
    CHECK_EQ(rig.fake.error_count(), 0u);
}

void check_downlink(Rig& rig, ApSim& ap, bool protected_on_air,
                    const u8 (&dst)[kMacBytes] = kOwn) {
    u8 eth[128];
    const u32 bytes = make_ethernet(eth, dst, kPeer, 0x50, 30);
    CHECK(ap.from_ds(eth, bytes));
    u8 out[kEtherBytes];
    CHECK_EQ(rig.receive_within(out, sizeof out, 100), bytes);
    CHECK(same_bytes(out, eth, bytes));
    CHECK(rig.last_data_received.size() >= 24);
    CHECK_EQ((rig.last_data_received[1] & 0x40) != 0, protected_on_air);
    CHECK_EQ(rig.fake.error_count(), 0u);
}

Rig* connected_wpa2() {
    Rig* rig = new Rig;
    rig->setup_ap(ApKind::Wpa2, kSsid, 6, -45, kPassphrase);
    rig->start();
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    CHECK(rig->connect_within(6000));
    CHECK_EQ(rig->state(), WifiState::Connected);
    CHECK(rig->station.link().up);
    return rig;
}

Rig* connected_open() {
    Rig* rig = new Rig;
    rig->setup_ap(ApKind::Open, "hombre-open", 6, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(6000));
    CHECK_EQ(rig->state(), WifiState::Connected);
    CHECK(rig->station.link().up);
    return rig;
}

void open_network_carries_data_both_ways() {
    Rig* rig = connected_open();
    CHECK_EQ(rig->ap.associations(), 1u);
    CHECK(rig->sent_frames >= 2u);
    CHECK_EQ(rig->fake.error_count(), 0u);
    check_uplink(*rig, rig->ap, false);
    check_downlink(*rig, rig->ap, false);
    CHECK_EQ(rig->state(), WifiState::Connected);
    CHECK_EQ(rig->fake.error_count(), 0u);
    delete rig;
}

void wpa2_handshake_rekey_and_replay() {
    Rig* rig = connected_wpa2();
    ApSim& ap = rig->ap;
    CHECK(rig->logged("wifi: keys in place"));
    CHECK(ap.station_has_keys());
    CHECK_EQ(ap.handshakes(), 1u);
    CHECK_EQ(rig->fake.error_count(), 0u);
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);

    ap.rekey_group();
    CHECK(rig->run_until(300, [rig] { return rig->logged("wifi: group key updated"); }));
    CHECK_EQ(rig->state(), WifiState::Connected);
    check_downlink(*rig, ap, true, kBroadcast);
    check_downlink(*rig, ap, true);

    ap.replay_last_data();
    u8 out[kEtherBytes];
    CHECK_EQ(rig->receive_within(out, sizeof out, 100), 0u);
    CHECK_EQ(rig->state(), WifiState::Connected);
    check_downlink(*rig, ap, true);
    CHECK_EQ(rig->fake.error_count(), 0u);
    delete rig;
}

void deauthentication_rejoins() {
    Rig* rig = connected_wpa2();
    ApSim& ap = rig->ap;
    const u32 associations = ap.associations();
    const u32 handshakes = ap.handshakes();
    ap.deauthenticate(2);
    CHECK(rig->run_until(200, [rig] { return rig->state() != WifiState::Connected; }));
    CHECK(rig->logged("wifi: disconnected by the access point, reason 2"));
    CHECK(!rig->station.link().up);
    CHECK(rig->run_until(6000, [rig] { return rig->state() == WifiState::Connected; }));
    CHECK(rig->station.link().up);
    CHECK(ap.associations() > associations);
    CHECK(ap.handshakes() > handshakes);
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    delete rig;
}

void silent_ap_probes_then_gives_up() {
    Rig* rig = connected_open();
    ApSim& ap = rig->ap;
    ap.set_beaconing(false);
    rig->fake.set_missed_beacons(8);
    CHECK(rig->run_until(2000, [rig] { return rig->probes != 0; }));
    CHECK(rig->probes != 0);
    CHECK(rig->run_until(2000, [rig] { return rig->probe_responses != 0; }));
    rig->fake.set_missed_beacons(0);
    rig->step(10);
    const u64 probe_at = rig->now();
    CHECK(rig->run_until(33000, [rig] {
        return rig->state() != WifiState::Connected;
    }));
    const u64 lost_at = rig->now();
    CHECK(lost_at >= probe_at + 29000000);
    CHECK(lost_at <= probe_at + 31500000);
    CHECK(rig->logged("wifi: lost"));
    CHECK(!rig->station.link().up);
    delete rig;
}

void connected_scan_leaves_scans_and_rejoins() {
    Rig* rig = connected_open();
    ApSim& ap = rig->ap;
    const u32 scans = rig->scans;
    const u32 associations = ap.associations();
    rig->station.request_scan();
    CHECK(rig->run_until(300, [rig] { return rig->state() != WifiState::Connected; }));
    CHECK(!rig->station.link().up);
    CHECK(rig->run_until(8000, [rig] { return rig->state() == WifiState::Connected; }));
    CHECK(rig->scans > scans);
    CHECK(ap.associations() > associations);
    check_uplink(*rig, ap, false);
    check_downlink(*rig, ap, false);
    delete rig;
}

void five_ghz_channel_36_uses_ofdm_management() {
    Rig* rig = new Rig;
    rig->setup_ap(ApKind::Open, "hombre-5g", 36, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-5g"), ""));
    CHECK(rig->connect_within(6000));
    CHECK_EQ(rig->state(), WifiState::Connected);
    CHECK(rig->station.link().up);
    WifiStatus status{};
    rig->station.status(status);
    CHECK_EQ(status.channel, static_cast<u8>(36));
    CHECK(rig->fake.frames_sent() >= 2u);
    CHECK_EQ(rig->fake.error_count(), 0u);
    check_uplink(*rig, rig->ap, false);
    check_downlink(*rig, rig->ap, false);
    CHECK_EQ(rig->fake.error_count(), 0u);
    delete rig;
}

void recovers_after_firmware_error() {
    Rig* rig = connected_wpa2();
    ApSim& ap = rig->ap;
    const u32 associations = ap.associations();
    const u32 handshakes = ap.handshakes();
    rig->fake.software_error();
    CHECK(rig->run_until(100, [rig] { return rig->state() != WifiState::Connected; }));
    CHECK(!rig->station.link().up);
    CHECK(rig->run_until(16000, [rig] { return rig->state() == WifiState::Connected; }));
    CHECK(rig->station.link().up);
    CHECK(ap.associations() > associations);
    CHECK(ap.handshakes() > handshakes);
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    CHECK_EQ(rig->fake.error_count(), 0u);
    delete rig;
}

}

int main() {
    open_network_carries_data_both_ways();
    wpa2_handshake_rekey_and_replay();
    deauthentication_rejoins();
    silent_ap_probes_then_gives_up();
    connected_scan_leaves_scans_and_rejoins();
    five_ghz_channel_36_uses_ofdm_management();
    recovers_after_firmware_error();
    return check::finish("test_iwx_station");
}
