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
#include "crypto/aes_wrap.hpp"
#include "crypto/hmac_sha1.hpp"
#include "crypto/pbkdf2.hpp"
#include "crypto/wipe.hpp"
#include "net/net_types.hpp"
#include "net/wifi_device.hpp"
#include "net/wifi_frames.hpp"
#include "net/wifi_radio.hpp"
#include "net/wifi_sim.hpp"
#include "net/wifi_station.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

namespace hombre::net::wifi {

struct StationTest {
    static bool psk_is_zero(const Station& station) {
        for (u8 byte : station.psk_) {
            if (byte != 0) {
                return false;
            }
        }
        return true;
    }
    static bool has_psk(const Station& station) { return station.has_psk_; }
    static bool pairwise_installed(const Station& station) {
        return station.pairwise_.installed;
    }
    static bool group_installed(const Station& station) { return station.group_.installed; }
    static u8 group_key_id(const Station& station) { return station.group_.key_id; }
    static u64 rejected(const Station& station) { return station.rx_rejected_; }
};

}

namespace {

constexpr u8 kApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kSecondApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
constexpr u8 kThirdApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
constexpr u8 kFourthApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x04};
constexpr u8 kOwn[kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kPeer[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
constexpr u8 kBroadcast[kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr char kSsid[] = "hombre-sim";
constexpr char kPassphrase[] = "correct horse";
constexpr char kWrongPassphrase[] = "wrong horse";
constexpr u32 kFrameBytes = 2400;
constexpr u32 kHeaderBytes = 24;
constexpr u32 kSnapBytes = 8;

// The simulated clock, the hooks and what the air carried.
u64 g_now_us = 0;
u32 g_random = 0x2545F491u;
std::vector<std::string> g_lines;
std::vector<std::string> g_all_lines;
std::vector<std::string> g_secrets;

Radio g_inner{};
bool g_block_air = false;
// Changes data frames on their way to the station.
void (*g_mangle)(u8* frame) = nullptr;
bool g_force_state = false;
RadioState g_forced = RadioState::Ready;
u32 g_sent_frames = 0;
u32 g_scans = 0;
u8 g_last_sent[kFrameBytes]{};
u32 g_last_sent_bytes = 0;
u8 g_last_data[kFrameBytes]{};
u32 g_last_data_bytes = 0;

// What the test derives from the frames it sees, to know the keys.
u8 g_pmk[32]{};
u8 g_anonce[32]{};
u8 g_ptk[48]{};
bool g_have_ptk = false;

u64 read_clock() {
    return g_now_us;
}

void next_random(void* out, usize bytes) {
    auto* to = static_cast<u8*>(out);
    for (usize i = 0; i < bytes; ++i) {
        g_random ^= g_random << 13;
        g_random ^= g_random >> 17;
        g_random ^= g_random << 5;
        to[i] = static_cast<u8>(g_random);
    }
}

void collect(const char* line) {
    g_lines.emplace_back(line);
    g_all_lines.emplace_back(line);
}

bool logged(const std::string& line) {
    for (const std::string& seen : g_lines) {
        if (seen == line) {
            return true;
        }
    }
    return false;
}

u32 times_logged(const std::string& start) {
    u32 count = 0;
    for (const std::string& seen : g_lines) {
        if (seen.compare(0, start.size(), start) == 0) {
            ++count;
        }
    }
    return count;
}

void copy(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

bool same(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

u16 be16(const u8* at) {
    return static_cast<u16>((at[0] << 8) | at[1]);
}

std::string hex(const u8* bytes, u32 count) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    for (u32 i = 0; i < count; ++i) {
        text += kDigits[bytes[i] >> 4];
        text += kDigits[bytes[i] & 0x0F];
    }
    return text;
}

std::string upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return text;
}

Ssid make_ssid(const char* text) {
    Ssid ssid;
    u32 length = 0;
    while (length < kSsidBytes && text[length] != '\0') {
        ssid.bytes[length] = static_cast<u8>(text[length]);
        ++length;
    }
    ssid.length = static_cast<u8>(length);
    return ssid;
}

void derive_pmk(const char* passphrase, const Ssid& ssid, u8 (&pmk)[32]) {
    usize length = 0;
    while (passphrase[length] != '\0') {
        ++length;
    }
    crypto::pbkdf2_sha1(reinterpret_cast<const u8*>(passphrase), length, ssid.bytes,
                        ssid.length, crypto::kWpaPskIterations, pmk, sizeof pmk);
}

u32 make_ethernet(u8* out, const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes],
                  u8 fill, u32 payload) {
    copy(out, dst, kMacBytes);
    copy(out + 6, src, kMacBytes);
    out[12] = 0x08;
    out[13] = 0x00;
    for (u32 i = 0; i < payload; ++i) {
        out[14 + i] = static_cast<u8>(fill + i);
    }
    return 14 + payload;
}

// The EAPOL frame inside an unprotected data frame, or null.
const u8* eapol_in(const u8* frame, u32 bytes, u32& eapol_bytes) {
    if (bytes < kHeaderBytes || ((frame[0] >> 2) & 0x03) != 2 || (frame[1] & 0x40) != 0) {
        return nullptr;
    }
    const u32 header = header_length(frame, bytes);
    if (header == 0 || bytes < header + kSnapBytes + 99) {
        return nullptr;
    }
    const u8* const snap = frame + header;
    if (snap[0] != 0xAA || snap[1] != 0xAA || snap[6] != 0x88 || snap[7] != 0x8E) {
        return nullptr;
    }
    eapol_bytes = bytes - header - kSnapBytes;
    return snap + kSnapBytes;
}

void derive_ptk(const u8* aa, const u8* spa, const u8* snonce) {
    u8 data[2 * kMacBytes + 64];
    const bool aa_first = !std::lexicographical_compare(spa, spa + kMacBytes, aa,
                                                        aa + kMacBytes);
    copy(data, aa_first ? aa : spa, kMacBytes);
    copy(data + kMacBytes, aa_first ? spa : aa, kMacBytes);
    const bool anonce_first =
        !std::lexicographical_compare(snonce, snonce + 32, g_anonce, g_anonce + 32);
    copy(data + 12, anonce_first ? g_anonce : snonce, 32);
    copy(data + 44, anonce_first ? snonce : g_anonce, 32);
    crypto::prf_sha1(g_pmk, sizeof g_pmk, "Pairwise key expansion", data, sizeof data, g_ptk,
                     sizeof g_ptk);
    g_have_ptk = true;
    g_secrets.push_back(hex(g_ptk + 32, 16));
}

void note_gtk(const u8* eapol, u32 bytes) {
    if (!g_have_ptk) {
        return;
    }
    const u32 wrapped = be16(eapol + 97);
    if (wrapped < 24 || wrapped % 8 != 0 || 99 + wrapped > bytes || wrapped > 256) {
        return;
    }
    u8 kek[16];
    copy(kek, g_ptk + 16, sizeof kek);
    u8 plain[256];
    if (!crypto::aes_key_unwrap(kek, eapol + 99, wrapped / 8 - 1, plain)) {
        return;
    }
    const u32 length = wrapped - 8;
    for (u32 at = 0; at + 2 <= length;) {
        const u32 element = plain[at + 1];
        if (plain[at] == 0xDD && element >= 22 && at + 2 + element <= length &&
            plain[at + 5] == 0x01) {
            g_secrets.push_back(hex(plain + at + 8, 16));
        }
        at += 2 + element;
    }
}

void observe_sent(const u8* frame, u32 bytes) {
    u32 eapol_bytes = 0;
    const u8* const eapol = eapol_in(frame, bytes, eapol_bytes);
    if (eapol != nullptr && be16(eapol + 5) == 0x010A) {
        derive_ptk(frame + 4, frame + 10, eapol + 17);
    }
}

void observe_received(const u8* frame, u32 bytes) {
    if (((frame[0] >> 2) & 0x03) != 2) {
        return;
    }
    copy(g_last_data, frame, bytes);
    g_last_data_bytes = bytes;
    u32 eapol_bytes = 0;
    const u8* const eapol = eapol_in(frame, bytes, eapol_bytes);
    if (eapol == nullptr) {
        return;
    }
    const u16 key_info = be16(eapol + 5);
    if (key_info == 0x008A) {
        copy(g_anonce, eapol + 17, 32);
    } else if (key_info == 0x13CA || key_info == 0x1382) {
        note_gtk(eapol, eapol_bytes);
    }
}

RadioState wrap_service(void* ctx) {
    const RadioState state = g_inner.service(ctx);
    return g_force_state ? g_forced : state;
}

bool wrap_scan(void* ctx, const Ssid* ssid) {
    const bool started = g_inner.scan(ctx, ssid);
    g_scans += started ? 1 : 0;
    return started;
}

bool wrap_send(void* ctx, const u8* frame, u32 bytes) {
    ++g_sent_frames;
    if (bytes <= kFrameBytes) {
        copy(g_last_sent, frame, bytes);
        g_last_sent_bytes = bytes;
        observe_sent(frame, bytes);
    }
    if (g_block_air) {
        return true;
    }
    return g_inner.send(ctx, frame, bytes);
}

u32 wrap_receive(void* ctx, u8* out, u32 capacity, RxInfo& info) {
    for (u32 i = 0; i < 64; ++i) {
        const u32 bytes = g_inner.receive(ctx, out, capacity, info);
        if (bytes == 0) {
            return 0;
        }
        if (g_block_air) {
            continue;
        }
        if (g_mangle != nullptr && ((out[0] >> 2) & 0x03) == 2) {
            g_mangle(out);
        }
        observe_received(out, bytes);
        return bytes;
    }
    return 0;
}

struct Rig {
    ApSim aps[kMaxSimAps];
    u32 ap_count = 0;
    SimRadio sim;
    Station station;

    ApSim& add(ApKind kind, const char* ssid, const u8 (&bssid)[kMacBytes], u8 channel,
               i8 signal_dbm, bool hidden = false, const char* passphrase = kPassphrase) {
        ApSimConfig config;
        config.ssid = make_ssid(ssid);
        copy(config.bssid, bssid, kMacBytes);
        config.channel = channel;
        config.kind = kind;
        config.passphrase = kind == ApKind::Open || kind == ApKind::Wep ? nullptr : passphrase;
        config.signal_dbm = signal_dbm;
        config.hidden = hidden;
        config.seed = 11 + ap_count;
        ApSim& ap = aps[ap_count++];
        ap.configure(config);
        return ap;
    }

    void start() {
        g_now_us = 5000000;
        g_lines.clear();
        g_block_air = false;
        g_mangle = nullptr;
        g_force_state = false;
        g_sent_frames = 0;
        g_scans = 0;
        g_last_sent_bytes = 0;
        g_last_data_bytes = 0;
        g_have_ptk = false;
        derive_pmk(kPassphrase, make_ssid(kSsid), g_pmk);
        sim.set_clock(read_clock);
        sim.set_mac(kOwn);
        for (u32 i = 0; i < ap_count; ++i) {
            sim.add(aps[i]);
        }
        g_inner = sim.radio();
        Radio radio = g_inner;
        radio.service = wrap_service;
        radio.scan = wrap_scan;
        radio.send = wrap_send;
        radio.receive = wrap_receive;
        StationHooks hooks;
        hooks.now_us = read_clock;
        hooks.random = next_random;
        hooks.log = collect;
        station.attach(radio, hooks);
        CHECK_EQ(state(), WifiState::Starting);
        step();
        CHECK_EQ(state(), WifiState::NoNetwork);
    }

    void step(u32 ms = 1) {
        for (u32 i = 0; i < ms; ++i) {
            g_now_us += 1000;
            station.poll();
        }
    }

    WifiState state() const {
        WifiStatus status;
        station.status(status);
        return status.state;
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

Rig* wpa2_rig() {
    Rig* rig = new Rig;
    rig->add(ApKind::Wpa2, kSsid, kApMac, 6, -45);
    rig->start();
    return rig;
}

Rig* connected_wpa2_rig() {
    Rig* rig = wpa2_rig();
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    CHECK(rig->connect_within(2000));
    CHECK(rig->station.link().up);
    return rig;
}

u64 pn_of(const u8* frame) {
    return static_cast<u64>(frame[24]) | (static_cast<u64>(frame[25]) << 8) |
           (static_cast<u64>(frame[28]) << 16) | (static_cast<u64>(frame[29]) << 24) |
           (static_cast<u64>(frame[30]) << 32) | (static_cast<u64>(frame[31]) << 40);
}

// Ethernet from the station to the peer comes out of the access point.
void check_uplink(Rig& rig, ApSim& ap, bool protected_on_air) {
    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kPeer, kOwn, 0x30, 40);
    CHECK(rig.station.send_ethernet(eth, bytes));
    CHECK(g_last_sent_bytes != 0);
    CHECK_EQ((g_last_sent[1] & 0x40) != 0, protected_on_air);
    u8 relayed[kMaxFrameBytes];
    CHECK_EQ(ap.to_ds(relayed, sizeof relayed), bytes);
    CHECK(same(relayed, eth, bytes));
}

// Ethernet from the peer to the station comes out of receive_ethernet.
void check_downlink(Rig& rig, ApSim& ap, bool protected_on_air,
                    const u8 (&dst)[kMacBytes] = kOwn) {
    u8 eth[64];
    const u32 bytes = make_ethernet(eth, dst, kPeer, 0x50, 30);
    CHECK(ap.from_ds(eth, bytes));
    u8 out[kMaxFrameBytes];
    CHECK_EQ(rig.receive_within(out, sizeof out, 50), bytes);
    CHECK(same(out, eth, bytes));
    CHECK_EQ((g_last_data[1] & 0x40) != 0, protected_on_air);
}

void joins_an_open_network() {
    Rig* rig = new Rig;
    ApSim& ap = rig->add(ApKind::Open, "hombre-open", kApMac, 6, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(1000));
    CHECK(rig->station.link().up);
    CHECK(logged("wifi: joining \"hombre-open\" 02:00:00:00:00:01 channel 6 signal -50 dBm"));
    CHECK(logged("wifi: associated, id 1"));
    check_uplink(*rig, ap, false);
    check_downlink(*rig, ap, false);
    delete rig;
}

void joins_a_wpa2_network() {
    Rig* rig = wpa2_rig();
    ApSim& ap = rig->aps[0];
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    CHECK_EQ(rig->state(), WifiState::Deriving);
    SavedNetwork early;
    CHECK(!rig->station.take_saved_network(early));
    u32 polls = 0;
    while (rig->state() == WifiState::Deriving && polls < 100) {
        rig->step();
        ++polls;
    }
    CHECK_EQ(polls, 16u);
    CHECK(rig->connect_within(2000));
    CHECK(logged("wifi: keys in place"));
    CHECK(ap.station_has_keys());
    CHECK_EQ(ap.handshakes(), 1u);
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    check_downlink(*rig, ap, true, kBroadcast);

    SavedNetwork saved;
    CHECK(rig->station.take_saved_network(saved));
    CHECK(ssid_equal(saved.ssid, make_ssid(kSsid)));
    CHECK_EQ(saved.security, Security::Wpa2Psk);
    CHECK(saved.has_psk);
    u8 pmk[32];
    derive_pmk(kPassphrase, make_ssid(kSsid), pmk);
    CHECK(same(saved.psk, pmk, sizeof pmk));
    CHECK(!rig->station.take_saved_network(saved));
    crypto::secure_zero(saved.psk, sizeof saved.psk);
    crypto::secure_zero(pmk, sizeof pmk);
    delete rig;
}

void restores_a_saved_network_without_deriving() {
    Rig* rig = wpa2_rig();
    SavedNetwork saved;
    saved.ssid = make_ssid(kSsid);
    saved.security = Security::Wpa2Psk;
    saved.has_psk = true;
    derive_pmk(kPassphrase, saved.ssid, saved.psk);
    rig->station.restore(saved);
    crypto::secure_zero(saved.psk, sizeof saved.psk);
    rig->step();
    CHECK(rig->state() != WifiState::Deriving);
    CHECK(rig->connect_within(2000));
    CHECK(rig->station.link().up);
    SavedNetwork again;
    CHECK(!rig->station.take_saved_network(again));
    delete rig;
}

void a_wrong_password_stops_the_joining() {
    Rig* rig = wpa2_rig();
    ApSim& ap = rig->aps[0];
    CHECK(rig->station.choose(make_ssid(kSsid), kWrongPassphrase));
    CHECK(rig->run_until(10000, [rig] { return rig->state() == WifiState::WrongPassword; }));
    CHECK(logged("wifi: wrong password for \"hombre-sim\"?"));
    CHECK(!rig->station.link().up);
    const u32 associations = ap.associations();
    CHECK_EQ(associations, 2u);
    rig->step(30000);
    CHECK_EQ(ap.associations(), associations);
    CHECK_EQ(rig->state(), WifiState::WrongPassword);

    // One more try after a minute, and back to rest when it fails too.
    CHECK(rig->run_until(45000, [&ap, associations] {
        return ap.associations() == associations + 1;
    }));
    CHECK(rig->run_until(10000, [rig] { return rig->state() == WifiState::WrongPassword; }));
    CHECK_EQ(ap.associations(), associations + 1);
    delete rig;
}

// The stronger of two access points of one network refuses the password:
// the weaker one is joined, and the password is not called wrong.
void a_failing_access_point_gives_way_to_another() {
    Rig* rig = new Rig;
    ApSim& failing = rig->add(ApKind::Wpa2, kSsid, kSecondApMac, 11, -40, false,
                              kWrongPassphrase);
    ApSim& good = rig->add(ApKind::Wpa2, kSsid, kApMac, 6, -60);
    rig->start();
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    bool wrong = false;
    CHECK(rig->run_until(20000, [rig, &wrong] {
        wrong = wrong || rig->state() == WifiState::WrongPassword;
        return rig->state() == WifiState::Connected;
    }));
    CHECK(!wrong);
    CHECK(!logged("wifi: wrong password for \"hombre-sim\"?"));
    CHECK_EQ(failing.associations(), 1u);
    CHECK_EQ(good.associations(), 1u);
    WifiStatus status;
    rig->station.status(status);
    CHECK(same(status.bssid, kApMac, kMacBytes));
    check_uplink(*rig, good, true);
    delete rig;
}

void a_deauthentication_is_followed_by_a_new_join() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    ap.deauthenticate(2);
    CHECK(rig->run_until(100, [rig] { return rig->state() != WifiState::Connected; }));
    CHECK(logged("wifi: disconnected by the access point, reason 2"));
    CHECK(!rig->station.link().up);
    CHECK(rig->connect_within(3000));
    CHECK_EQ(ap.handshakes(), 2u);
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    delete rig;
}

// An access point that sends the station away before the link is up is
// asked less and less often; after a link that worked the new join is quick.
void an_early_deauthentication_backs_off() {
    Rig* rig = wpa2_rig();
    ApSim& ap = rig->aps[0];
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    const auto handshaking = [rig] { return rig->state() == WifiState::Handshaking; };
    CHECK(rig->run_until(2000, handshaking));
    const u64 least_gaps_us[] = {2000000, 5000000, 10000000};
    for (u64 least_us : least_gaps_us) {
        const u64 sent_away_us = g_now_us;
        ap.deauthenticate(1);
        CHECK(rig->run_until(100, [rig] { return rig->state() == WifiState::Searching; }));
        CHECK(rig->run_until(20000, handshaking));
        CHECK(g_now_us - sent_away_us >= least_us);
    }
    CHECK_EQ(times_logged("wifi: disconnected by the access point"), 3u);
    CHECK(rig->connect_within(2000));

    ap.deauthenticate(1);
    CHECK(rig->run_until(100, [rig] { return rig->state() != WifiState::Connected; }));
    const u64 sent_away_us = g_now_us;
    CHECK(rig->run_until(1500, handshaking));
    CHECK(g_now_us - sent_away_us < 1500000);
    CHECK(rig->connect_within(2000));
    delete rig;
}

// The scans of a search are told only when what they find changes, and a
// scan asked for always.
void repeated_scans_are_told_once() {
    Rig* rig = wpa2_rig();
    CHECK(rig->station.choose(make_ssid("elsewhere"), ""));
    rig->step(120000);
    CHECK(g_scans >= 4u);
    CHECK_EQ(times_logged("wifi: scan found 1 networks"), 1u);
    CHECK_EQ(times_logged("wifi: \"elsewhere\" not found"), 1u);
    rig->station.request_scan();
    const u32 scans = g_scans;
    CHECK(rig->run_until(2000, [scans] { return g_scans > scans; }));
    rig->step(1000);
    CHECK_EQ(times_logged("wifi: scan found 1 networks"), 2u);

    // A scan that finds more is told.
    rig->add(ApKind::Open, "elsewhere", kSecondApMac, 11, -70);
    rig->sim.add(rig->aps[1]);
    CHECK(rig->run_until(90000, [] { return logged("wifi: scan found 2 networks"); }));
    CHECK(rig->connect_within(2000));
    delete rig;
}

void a_silent_access_point_is_lost_and_found_again() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    // Out of range: no beacons, and nothing gets through either way.
    ap.set_beaconing(false);
    g_block_air = true;
    CHECK(rig->run_until(3000, [rig] { return rig->state() != WifiState::Connected; }));
    CHECK(logged("wifi: lost \"hombre-sim\""));
    CHECK(!rig->station.link().up);
    rig->step(3000);
    CHECK(rig->state() != WifiState::Connected);

    ap.set_beaconing(true);
    g_block_air = false;
    CHECK(rig->connect_within(15000));
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    delete rig;
}

void a_new_group_key_is_taken() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    const u8 before = StationTest::group_key_id(rig->station);
    ap.rekey_group();
    rig->step(50);
    CHECK(logged("wifi: group key updated"));
    CHECK(StationTest::group_key_id(rig->station) != before);
    CHECK_EQ(rig->state(), WifiState::Connected);
    check_downlink(*rig, ap, true, kBroadcast);
    check_downlink(*rig, ap, true);
    delete rig;
}

void a_repeated_third_message_keeps_the_keys() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    check_uplink(*rig, ap, true);
    const u64 first_pn = pn_of(g_last_sent);
    check_uplink(*rig, ap, true);
    const u64 earlier_pn = pn_of(g_last_sent);
    CHECK(earlier_pn > first_pn);
    check_downlink(*rig, ap, true, kBroadcast);

    const u32 sent = g_sent_frames;
    ap.resend_m3();
    rig->step(50);
    CHECK(g_sent_frames > sent);
    // The fourth message went out under the pairwise key, which the access
    // point removes and hands on.
    u8 relayed[kMaxFrameBytes];
    const u32 relayed_bytes = ap.to_ds(relayed, sizeof relayed);
    CHECK(relayed_bytes >= 14 + 99);
    CHECK_EQ(be16(relayed + 12), static_cast<u16>(0x888E));
    CHECK_EQ(be16(relayed + 14 + 5), static_cast<u16>(0x030A));
    CHECK_EQ(rig->state(), WifiState::Connected);

    check_uplink(*rig, ap, true);
    CHECK(pn_of(g_last_sent) > earlier_pn);
    CHECK(pn_of(g_last_sent) != 1);

    const u64 rejected = StationTest::rejected(rig->station);
    ap.replay_last_data();
    u8 out[kMaxFrameBytes];
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), 0u);
    CHECK(StationTest::rejected(rig->station) > rejected);
    delete rig;
}

void a_replayed_frame_is_dropped() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    check_downlink(*rig, ap, true);
    const u64 rejected = StationTest::rejected(rig->station);
    ap.replay_last_data();
    u8 out[kMaxFrameBytes];
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), 0u);
    CHECK(StationTest::rejected(rig->station) > rejected);
    check_downlink(*rig, ap, true);
    delete rig;
}

void unprotected_data_is_dropped_once_keys_are_in_place() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kOwn, kPeer, 0x10, 20);
    ap.send_plain_data(eth, bytes);
    u8 out[kMaxFrameBytes];
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), 0u);
    CHECK(g_last_data_bytes != 0);
    CHECK_EQ(g_last_data[1] & 0x40, 0);
    CHECK_EQ(rig->state(), WifiState::Connected);
    delete rig;
}

// Fragments are not put together, so none passes for a whole frame.
void fragments_are_dropped() {
    Rig* rig = new Rig;
    ApSim& ap = rig->add(ApKind::Open, "hombre-open", kApMac, 6, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(1000));

    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kOwn, kPeer, 0x60, 20);
    u8 out[kMaxFrameBytes];
    void (*const manglers[])(u8*) = {
        [](u8* frame) { frame[1] = static_cast<u8>(frame[1] | 0x04); },   // more fragments
        [](u8* frame) { frame[22] = static_cast<u8>(frame[22] | 0x01); },  // fragment 1
        [](u8* frame) { frame[22] = static_cast<u8>(frame[22] | 0x0F); },  // fragment 15
    };
    for (void (*mangle)(u8*) : manglers) {
        const u64 rejected = StationTest::rejected(rig->station);
        g_mangle = mangle;
        CHECK(ap.from_ds(eth, bytes));
        CHECK_EQ(rig->receive_within(out, sizeof out, 20), 0u);
        CHECK(StationTest::rejected(rig->station) > rejected);
    }
    g_mangle = nullptr;
    CHECK(ap.from_ds(eth, bytes));
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), bytes);
    CHECK(same(out, eth, bytes));
    delete rig;
}

void data_from_another_bssid_is_dropped() {
    Rig* rig = new Rig;
    ApSim& ap = rig->add(ApKind::Open, "hombre-open", kApMac, 6, -50);
    ApSim& other = rig->add(ApKind::Open, "elsewhere", kSecondApMac, 6, -60);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(1000));

    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kOwn, kPeer, 0x20, 20);
    other.send_plain_data(eth, bytes);
    u8 out[kMaxFrameBytes];
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), 0u);
    CHECK(same(g_last_data + 10, kSecondApMac, kMacBytes));

    ap.send_plain_data(eth, bytes);
    CHECK_EQ(rig->receive_within(out, sizeof out, 20), bytes);
    CHECK(same(out, eth, bytes));
    delete rig;
}

void unsupported_networks_are_shown_and_not_joined() {
    Rig* rig = new Rig;
    rig->add(ApKind::TkipGroup, "net-tkip", kApMac, 1, -40);
    rig->add(ApKind::PmfRequired, "net-pmf", kSecondApMac, 6, -50);
    rig->add(ApKind::Wpa3Only, "net-sae", kThirdApMac, 11, -60);
    rig->add(ApKind::Wep, "net-wep", kFourthApMac, 3, -70);
    rig->start();

    rig->station.request_scan();
    CHECK(rig->run_until(1000, [rig] {
        WifiStatus status;
        rig->station.status(status);
        return status.scan_generation != 0;
    }));
    CHECK(logged("wifi: scan found 4 networks"));
    ScanEntry entries[kMaxScanEntries];
    const u32 count = rig->station.scan_results(entries, kMaxScanEntries);
    CHECK_EQ(count, 4u);
    for (u32 i = 0; i < count; ++i) {
        CHECK_EQ(entries[i].security, Security::Unsupported);
        if (i != 0) {
            CHECK(entries[i - 1].signal_dbm >= entries[i].signal_dbm);
        }
    }
    CHECK(ssid_equal(entries[0].ssid, make_ssid("net-tkip")));

    const char* const names[] = {"net-tkip", "net-pmf", "net-sae", "net-wep"};
    for (const char* name : names) {
        const bool wep = name[4] == 'w';
        CHECK(rig->station.choose(make_ssid(name), wep ? "" : kPassphrase));
        CHECK(rig->run_until(2000, [rig] { return rig->state() == WifiState::Unsupported; }));
        CHECK(logged("wifi: \"" + std::string(name) + "\" uses security Hombre lacks"));
    }
    rig->step(5000);
    CHECK_EQ(rig->state(), WifiState::Unsupported);
    for (u32 i = 0; i < rig->ap_count; ++i) {
        CHECK_EQ(rig->aps[i].associations(), 0u);
    }
    delete rig;
}

// A neighbour of the same name with WPA3 alone, while the network wanted is
// away: said once, and the search goes on until the network is back.
void an_unsupported_namesake_does_not_end_the_search() {
    Rig* rig = new Rig;
    ApSim& namesake = rig->add(ApKind::Wpa3Only, kSsid, kSecondApMac, 11, -40);
    rig->start();
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    CHECK(rig->run_until(2000, [rig] { return rig->state() == WifiState::Unsupported; }));
    const std::string lacks = "wifi: \"hombre-sim\" uses security Hombre lacks";
    CHECK(logged(lacks));
    rig->step(30000);
    CHECK_EQ(rig->state(), WifiState::Unsupported);
    CHECK_EQ(times_logged(lacks), 1u);
    // Scans go on, further and further apart.
    CHECK(g_scans >= 3u);
    CHECK(g_scans <= 6u);

    ApSim& own = rig->add(ApKind::Wpa2, kSsid, kApMac, 6, -60);
    rig->sim.add(own);
    CHECK(rig->connect_within(120000));
    CHECK_EQ(namesake.associations(), 0u);
    CHECK_EQ(own.associations(), 1u);
    check_uplink(*rig, own, true);
    CHECK_EQ(times_logged(lacks), 1u);
    delete rig;
}

void a_hidden_network_is_found_by_its_name() {
    Rig* rig = new Rig;
    ApSim& ap = rig->add(ApKind::Wpa2, kSsid, kApMac, 6, -45, true);
    rig->start();
    rig->station.request_scan();
    CHECK(rig->run_until(1000, [rig] {
        WifiStatus status;
        rig->station.status(status);
        return status.scan_generation != 0;
    }));
    ScanEntry entries[kMaxScanEntries];
    CHECK_EQ(rig->station.scan_results(entries, kMaxScanEntries), 0u);

    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    CHECK(rig->connect_within(2000));
    check_uplink(*rig, ap, true);
    check_downlink(*rig, ap, true);
    delete rig;
}

void the_strongest_access_point_is_joined() {
    Rig* rig = new Rig;
    rig->add(ApKind::Open, "twin", kApMac, 1, -70);
    ApSim& strong = rig->add(ApKind::Open, "twin", kSecondApMac, 11, -40);
    rig->start();
    CHECK(rig->station.choose(make_ssid("twin"), ""));
    CHECK(rig->connect_within(1000));
    WifiStatus status;
    rig->station.status(status);
    CHECK(same(status.bssid, kSecondApMac, kMacBytes));
    CHECK_EQ(status.channel, 11);
    CHECK_EQ(status.signal_dbm, -40);
    CHECK_EQ(strong.associations(), 1u);
    CHECK_EQ(rig->aps[0].associations(), 0u);
    ScanEntry entries[kMaxScanEntries];
    CHECK_EQ(rig->station.scan_results(entries, kMaxScanEntries), 1u);
    CHECK_EQ(entries[0].signal_dbm, -40);
    delete rig;
}

void forget_wipes_the_key() {
    Rig* rig = connected_wpa2_rig();
    SavedNetwork saved;
    CHECK(rig->station.take_saved_network(saved));
    crypto::secure_zero(saved.psk, sizeof saved.psk);
    CHECK(StationTest::has_psk(rig->station));
    CHECK(StationTest::pairwise_installed(rig->station));
    CHECK(StationTest::group_installed(rig->station));

    rig->station.forget();
    CHECK(!rig->station.link().up);
    CHECK_EQ(rig->state(), WifiState::NoNetwork);
    CHECK(rig->station.take_saved_network(saved));
    CHECK_EQ(saved.ssid.length, 0);
    CHECK(!saved.has_psk);
    CHECK(!StationTest::has_psk(rig->station));
    CHECK(StationTest::psk_is_zero(rig->station));
    CHECK(!StationTest::pairwise_installed(rig->station));
    CHECK(!StationTest::group_installed(rig->station));
    CHECK(!rig->station.take_saved_network(saved));
    rig->step(2000);
    CHECK_EQ(rig->state(), WifiState::NoNetwork);
    delete rig;
}

bool holds_bytes(const Station& station, const u8* bytes, u32 count) {
    const auto* const memory = reinterpret_cast<const u8*>(&station);
    for (usize at = 0; at + count <= sizeof station; ++at) {
        if (same(memory + at, bytes, count)) {
            return true;
        }
    }
    return false;
}

// What a warm restart leaves of the station holds no key.
void a_wiped_station_holds_no_key() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    check_downlink(*rig, ap, true);
    u8 tk[16];
    copy(tk, g_ptk + 32, sizeof tk);
    CHECK(holds_bytes(rig->station, g_pmk, sizeof g_pmk));
    CHECK(holds_bytes(rig->station, tk, sizeof tk));
    const u32 sent = g_sent_frames;
    rig->station.wipe();
    CHECK_EQ(g_sent_frames, sent);
    CHECK(!StationTest::has_psk(rig->station));
    CHECK(StationTest::psk_is_zero(rig->station));
    CHECK(!StationTest::pairwise_installed(rig->station));
    CHECK(!StationTest::group_installed(rig->station));
    CHECK(!holds_bytes(rig->station, g_pmk, sizeof g_pmk));
    CHECK(!holds_bytes(rig->station, tk, sizeof tk));
    crypto::secure_zero(tk, sizeof tk);
    delete rig;

    // A derivation part way through.
    rig = wpa2_rig();
    CHECK(rig->station.choose(make_ssid(kSsid), kPassphrase));
    rig->step(8);
    CHECK_EQ(rig->state(), WifiState::Deriving);
    rig->station.wipe();
    CHECK(!StationTest::has_psk(rig->station));
    CHECK(StationTest::psk_is_zero(rig->station));
    CHECK(!holds_bytes(rig->station, g_pmk, sizeof g_pmk));
    delete rig;
}

void switching_off_sends_nothing_more() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    rig->station.set_enabled(false);
    CHECK_EQ(rig->state(), WifiState::Off);
    CHECK(!rig->station.link().up);
    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kPeer, kOwn, 0x40, 20);
    CHECK(!rig->station.send_ethernet(eth, bytes));
    const u32 sent = g_sent_frames;
    rig->step(5000);
    CHECK_EQ(g_sent_frames, sent);
    CHECK_EQ(rig->state(), WifiState::Off);

    rig->station.set_enabled(true);
    CHECK(rig->connect_within(3000));
    check_uplink(*rig, ap, true);
    delete rig;
}

void a_wifi_device_carries_ethernet() {
    Rig* rig = connected_wpa2_rig();
    ApSim& ap = rig->aps[0];
    WifiDevice wifi;
    wifi.bind(rig->station, g_inner);
    NetDevice device = wifi.device();
    CHECK(device.ctx != nullptr);
    CHECK(device.kind == LinkKind::Wireless);
    CHECK(std::string(device.name) == "sim-radio");
    CHECK(same(device.mac, kOwn, kMacBytes));

    u8 eth[64];
    const u32 bytes = make_ethernet(eth, kPeer, kOwn, 0x30, 40);
    CHECK(device.transmit(device.ctx, eth, bytes));
    u8 relayed[kMaxFrameBytes];
    CHECK_EQ(ap.to_ds(relayed, sizeof relayed), bytes);
    CHECK(same(relayed, eth, bytes));

    u8 down[64];
    const u32 down_bytes = make_ethernet(down, kOwn, kPeer, 0x50, 30);
    CHECK(ap.from_ds(down, down_bytes));
    u8 out[kMaxFrameBytes];
    u32 got = 0;
    for (u32 poll = 0; poll < 50 && got == 0; ++poll) {
        g_now_us += 1000;
        CHECK(device.service(device.ctx).up);
        got = device.receive(device.ctx, out, sizeof out);
    }
    CHECK_EQ(got, down_bytes);
    CHECK(same(out, down, down_bytes));
    delete rig;
}

void no_secret_reaches_the_log() {
    std::vector<std::string> secrets = g_secrets;
    CHECK(secrets.size() >= 10);
    secrets.emplace_back(kPassphrase);
    secrets.emplace_back(kWrongPassphrase);
    u8 pmk[32];
    derive_pmk(kPassphrase, make_ssid(kSsid), pmk);
    secrets.push_back(hex(pmk, sizeof pmk));
    crypto::secure_zero(pmk, sizeof pmk);
    CHECK(!g_all_lines.empty());
    for (const std::string& line : g_all_lines) {
        const std::string loud = upper(line);
        for (const std::string& secret : secrets) {
            CHECK(line.find(secret) == std::string::npos);
            CHECK(loud.find(upper(secret)) == std::string::npos);
        }
    }
}

void a_failed_card_is_left_and_searched_again() {
    Rig* rig = new Rig;
    ApSim& ap = rig->add(ApKind::Open, "hombre-open", kApMac, 6, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(1000));

    g_forced = RadioState::Failed;
    g_force_state = true;
    rig->step(5);
    CHECK_EQ(rig->state(), WifiState::CardFailed);
    CHECK(!rig->station.link().up);
    rig->step(500);
    CHECK_EQ(rig->state(), WifiState::CardFailed);

    g_force_state = false;
    rig->step();
    WifiStatus status;
    rig->station.status(status);
    CHECK_EQ(status.state, WifiState::Searching);
    CHECK(status.scanning);
    CHECK(rig->connect_within(1000));
    CHECK_EQ(ap.associations(), 2u);
    check_uplink(*rig, ap, false);
    delete rig;
}

void a_switched_off_radio_holds_until_it_returns() {
    Rig* rig = new Rig;
    rig->add(ApKind::Open, "hombre-open", kApMac, 6, -50);
    rig->start();
    CHECK(rig->station.choose(make_ssid("hombre-open"), ""));
    CHECK(rig->connect_within(1000));
    g_forced = RadioState::SwitchedOff;
    g_force_state = true;
    rig->step(2000);
    CHECK_EQ(rig->state(), WifiState::SwitchedOff);
    CHECK(!rig->station.link().up);
    g_force_state = false;
    CHECK(rig->connect_within(1000));
    delete rig;
}

}

int main() {
    joins_an_open_network();
    joins_a_wpa2_network();
    restores_a_saved_network_without_deriving();
    a_wrong_password_stops_the_joining();
    a_failing_access_point_gives_way_to_another();
    a_deauthentication_is_followed_by_a_new_join();
    an_early_deauthentication_backs_off();
    repeated_scans_are_told_once();
    a_silent_access_point_is_lost_and_found_again();
    a_new_group_key_is_taken();
    a_repeated_third_message_keeps_the_keys();
    a_replayed_frame_is_dropped();
    unprotected_data_is_dropped_once_keys_are_in_place();
    data_from_another_bssid_is_dropped();
    fragments_are_dropped();
    unsupported_networks_are_shown_and_not_joined();
    an_unsupported_namesake_does_not_end_the_search();
    a_hidden_network_is_found_by_its_name();
    the_strongest_access_point_is_joined();
    forget_wipes_the_key();
    a_wiped_station_holds_no_key();
    switching_off_sends_nothing_more();
    a_wifi_device_carries_ethernet();
    no_secret_reaches_the_log();
    a_failed_card_is_left_and_searched_again();
    a_switched_off_radio_holds_until_it_returns();
    return check::finish("test_wifi_station");
}
