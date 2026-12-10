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
#include "crypto/pbkdf2.hpp"
#include "crypto/wipe.hpp"
#include "net/net_types.hpp"
#include "net/wifi_ccmp.hpp"
#include "net/wifi_eapol.hpp"
#include "net/wifi_frames.hpp"
#include "net/wifi_radio.hpp"
#include "net/wifi_sim.hpp"

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

namespace {

constexpr u8 kApMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kSecondMac[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
constexpr u8 kOwn[kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kPeer[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
constexpr u8 kGroupMac[kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr char kPassphrase[] = "correct horse";
constexpr char kWrongPassphrase[] = "wrong horse";
constexpr u32 kFrameBytes = 1600;
constexpr u32 kHeaderBytes = 24;
constexpr u32 kSnapBytes = 8;
constexpr u32 kKeyInfoOffset = 5;
constexpr u32 kEapolM1Bytes = 99;

u64 g_now_us = 0;

u64 read_clock() {
    return g_now_us;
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

ApSimConfig make_config(ApKind kind, const char* passphrase) {
    ApSimConfig config;
    config.ssid = make_ssid("hombre-sim");
    copy(config.bssid, kApMac, kMacBytes);
    config.channel = 6;
    config.kind = kind;
    config.passphrase = passphrase;
    config.signal_dbm = -42;
    config.seed = 7;
    return config;
}

u32 make_ethernet(u8* out, const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes],
                  u16 ethertype, const u8* payload, u32 bytes) {
    copy(out, dst, kMacBytes);
    copy(out + 6, src, kMacBytes);
    out[12] = static_cast<u8>(ethertype >> 8);
    out[13] = static_cast<u8>(ethertype);
    copy(out + 14, payload, bytes);
    return 14 + bytes;
}

void derive_pmk(const char* passphrase, const Ssid& ssid, u8 (&pmk)[32]) {
    usize length = 0;
    while (passphrase[length] != '\0') {
        ++length;
    }
    crypto::pbkdf2_sha1(reinterpret_cast<const u8*>(passphrase), length, ssid.bytes,
                        ssid.length, crypto::kWpaPskIterations, pmk, sizeof pmk);
}

u32 eapol_offset(const u8* frame, u32 bytes) {
    const u32 header = header_length(frame, bytes);
    if (header == 0 || bytes < header + kSnapBytes) {
        return 0;
    }
    const u8* const snap = frame + header;
    if (snap[0] != 0xAA || snap[1] != 0xAA || snap[2] != 0x03 ||
        snap[6] != 0x88 || snap[7] != 0x8E) {
        return 0;
    }
    return header + kSnapBytes;
}

struct Driver {
    ApSim& ap;
    u64 now_us = 0;
    u8 frame[kFrameBytes]{};

    explicit Driver(ApSim& access_point) : ap(access_point) {}

    void send(const u8* data, u32 bytes) {
        ap.receive_air(data, bytes, now_us);
    }

    u32 next() {
        return ap.send_air(frame, sizeof frame, now_us);
    }

    u32 wait_for(u8 fc0, u32 steps = 4000) {
        for (u32 i = 0; i < steps; ++i) {
            const u32 bytes = next();
            if (bytes != 0) {
                if (frame[0] == fc0) {
                    return bytes;
                }
                continue;
            }
            now_us += 1000;
        }
        return 0;
    }
};

u32 send_eapol(Driver& driver, const u8 (&bssid)[kMacBytes], const u8* eapol, u32 bytes,
               u16 seq) {
    u8 eth[14 + kEapolMaxBytes];
    copy(eth, bssid, kMacBytes);
    copy(eth + 6, kOwn, kMacBytes);
    eth[12] = 0x88;
    eth[13] = 0x8E;
    copy(eth + 14, eapol, bytes);
    u8 frame[kFrameBytes];
    const u32 length = from_ethernet(eth, 14 + bytes, bssid, seq, frame, sizeof frame);
    if (length != 0) {
        driver.send(frame, length);
    }
    return length;
}

struct Session {
    Driver driver;
    Bss bss{};
    u16 seq = 1;
    u16 auth_status = 0xFFFF;
    u16 assoc_status = 0xFFFF;
    u16 aid = 0;
    u8 frame[kFrameBytes]{};

    explicit Session(ApSim& ap) : driver(ap) {}

    bool discover() {
        const u32 probe = build_probe_request(kOwn, nullptr, seq++, frame, sizeof frame);
        if (probe == 0) {
            return false;
        }
        driver.send(frame, probe);
        const u32 bytes = driver.wait_for(0x50);
        if (bytes == 0) {
            return false;
        }
        return parse_bss(driver.frame, bytes, driver.ap.config().channel,
                         driver.ap.config().signal_dbm, driver.now_us, bss);
    }

    bool authenticate() {
        const u32 auth = build_auth(kOwn, bss.bssid, seq++, frame, sizeof frame);
        if (auth == 0) {
            return false;
        }
        driver.send(frame, auth);
        const u32 bytes = driver.wait_for(0xB0);
        if (bytes == 0) {
            return false;
        }
        AuthReply reply{};
        if (!parse_auth(driver.frame, bytes, reply)) {
            return false;
        }
        auth_status = reply.status;
        return true;
    }

    bool associate() {
        const u32 request = build_assoc_request(kOwn, bss, true, seq++, frame, sizeof frame);
        if (request == 0) {
            return false;
        }
        driver.send(frame, request);
        const u32 bytes = driver.wait_for(0x10);
        if (bytes == 0) {
            return false;
        }
        AssocReply reply{};
        if (!parse_assoc_response(driver.frame, bytes, reply)) {
            return false;
        }
        assoc_status = reply.status;
        aid = reply.aid;
        return true;
    }
};

void joins_and_completes_the_handshake() {
    ApSim ap;
    ap.configure(make_config(ApKind::Wpa2, kPassphrase));
    Session session(ap);
    CHECK(session.discover());
    CHECK_EQ(session.bss.security, Security::Wpa2Psk);
    CHECK_EQ(session.bss.channel, 6);
    CHECK(ssid_equal(session.bss.ssid, ap.config().ssid));
    CHECK(session.authenticate());
    CHECK_EQ(session.auth_status, 0);
    CHECK(session.associate());
    CHECK_EQ(session.assoc_status, 0);
    CHECK_EQ(session.aid, 1);
    CHECK_EQ(ap.associations(), 1u);

    Driver& driver = session.driver;
    const u32 m1_bytes = driver.wait_for(0x08);
    CHECK(m1_bytes != 0);
    const u32 m1_offset = eapol_offset(driver.frame, m1_bytes);
    CHECK(m1_offset != 0);
    const u8* const m1 = driver.frame + m1_offset;
    CHECK_EQ(m1_bytes - m1_offset, kEapolM1Bytes);
    CHECK_EQ(be16(m1 + kKeyInfoOffset), static_cast<u16>(0x008A));

    u8 pmk[32];
    derive_pmk(kPassphrase, session.bss.ssid, pmk);
    u8 snonce[32];
    for (u32 i = 0; i < 32; ++i) {
        snonce[i] = static_cast<u8>(0x40 + i);
    }
    Supplicant supplicant;
    supplicant.begin(pmk, kOwn, session.bss.bssid, session.bss.rsn, session.bss.rsn_bytes,
                     nullptr, 0, snonce);

    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m1, m1_bytes - m1_offset, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(send_eapol(driver, session.bss.bssid, reply, reply_bytes, session.seq++) != 0);

    const u32 m3_bytes = driver.wait_for(0x08);
    CHECK(m3_bytes != 0);
    const u32 m3_offset = eapol_offset(driver.frame, m3_bytes);
    CHECK(m3_offset != 0);
    const u8* const m3 = driver.frame + m3_offset;
    CHECK_EQ(be16(m3 + kKeyInfoOffset), static_cast<u16>(0x13CA));
    CHECK_EQ(supplicant.receive(m3, m3_bytes - m3_offset, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(send_eapol(driver, session.bss.bssid, reply, reply_bytes, session.seq++) != 0);
    CHECK_EQ(ap.handshakes(), 1u);
    CHECK(ap.station_has_keys());

    u8 tk[16];
    u8 gtk[16];
    u8 gtk_id = 0;
    u64 gtk_rsc = 0;
    CHECK(supplicant.take_pairwise(tk));
    CHECK(supplicant.take_group(gtk, gtk_id, gtk_rsc));
    CHECK(supplicant.keys_in_place());
    crypto::secure_zero(pmk, sizeof pmk);

    const u8 payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    u8 eth[22];
    const u32 eth_bytes = make_ethernet(eth, kPeer, kOwn, 0x0800, payload, sizeof payload);
    u8 frame[kFrameBytes];
    u32 length = from_ethernet(eth, eth_bytes, session.bss.bssid, session.seq++, frame,
                               sizeof frame);
    CHECK(length != 0);
    CcmpKey station_tx;
    ccmp_install(station_tx, tk, 0, 0);
    length = ccmp_encrypt(station_tx, frame, kHeaderBytes, length, sizeof frame);
    CHECK(length != 0);
    driver.send(frame, length);
    u8 relayed[kMaxFrameBytes];
    const u32 relayed_bytes = ap.to_ds(relayed, sizeof relayed);
    CHECK_EQ(relayed_bytes, eth_bytes);
    CHECK(same(relayed, eth, eth_bytes));

    u8 eth2[22];
    const u32 eth2_bytes = make_ethernet(eth2, kOwn, kPeer, 0x0800, payload, sizeof payload);
    CHECK(ap.from_ds(eth2, eth2_bytes));
    const u32 down_bytes = driver.wait_for(0x08);
    CHECK(down_bytes != 0);
    CHECK((driver.frame[1] & 0x40) != 0);
    CcmpKey station_rx;
    ccmp_install(station_rx, tk, 0, 0);
    u32 plain_bytes = 0;
    CHECK_EQ(ccmp_decrypt(station_rx, driver.frame, kHeaderBytes, down_bytes, plain_bytes),
             CcmpResult::Ok);
    u8 eth_out[kMaxFrameBytes];
    const u32 eth_out_bytes =
        to_ethernet(driver.frame, kHeaderBytes, plain_bytes, eth_out, sizeof eth_out);
    CHECK_EQ(eth_out_bytes, eth2_bytes);
    CHECK(same(eth_out, eth2, eth2_bytes));

    u8 eth3[22];
    const u32 eth3_bytes =
        make_ethernet(eth3, kGroupMac, kPeer, 0x0800, payload, sizeof payload);
    CHECK(ap.from_ds(eth3, eth3_bytes));
    const u32 group_bytes = driver.wait_for(0x08);
    CHECK(group_bytes != 0);
    CcmpKey group_rx;
    ccmp_install(group_rx, gtk, gtk_id, gtk_rsc);
    u32 group_plain = 0;
    CHECK_EQ(ccmp_decrypt(group_rx, driver.frame, kHeaderBytes, group_bytes, group_plain),
             CcmpResult::Ok);
    CHECK_EQ(to_ethernet(driver.frame, kHeaderBytes, group_plain, eth_out, sizeof eth_out),
             eth3_bytes);
    CHECK(same(eth_out, eth3, eth3_bytes));

    ap.send_plain_data(eth2, eth2_bytes);
    const u32 clear_bytes = driver.wait_for(0x08);
    CHECK(clear_bytes != 0);
    CHECK_EQ(driver.frame[1] & 0x40, 0);

    ap.replay_last_data();
    const u32 repeated_bytes = driver.wait_for(0x08);
    CHECK(repeated_bytes != 0);
    u32 repeated_plain = 0;
    CHECK_EQ(ccmp_decrypt(group_rx, driver.frame, kHeaderBytes, repeated_bytes,
                          repeated_plain),
             CcmpResult::Replay);

    ap.resend_m3();
    const u32 newer_m3_bytes = driver.wait_for(0x08);
    CHECK(newer_m3_bytes != 0);
    const u32 newer_m3_offset = eapol_offset(driver.frame, newer_m3_bytes);
    CHECK(newer_m3_offset != 0);
    CHECK_EQ(supplicant.receive(driver.frame + newer_m3_offset,
                                newer_m3_bytes - newer_m3_offset, reply, sizeof reply,
                                reply_bytes),
             Supplicant::Result::Reply);
    CHECK(!supplicant.take_pairwise(tk));
    CHECK(!supplicant.take_group(gtk, gtk_id, gtk_rsc));
    crypto::secure_zero(tk, sizeof tk);
    crypto::secure_zero(gtk, sizeof gtk);
}

void a_wrong_passphrase_ends_in_a_deauth() {
    ApSim ap;
    ap.configure(make_config(ApKind::Wpa2, kWrongPassphrase));
    Session session(ap);
    CHECK(session.discover());
    CHECK(session.authenticate());
    CHECK(session.associate());
    CHECK_EQ(session.assoc_status, 0);

    u8 pmk[32];
    derive_pmk(kPassphrase, session.bss.ssid, pmk);
    u8 snonce[32];
    for (u32 i = 0; i < 32; ++i) {
        snonce[i] = static_cast<u8>(0x60 + i);
    }
    Supplicant supplicant;
    supplicant.begin(pmk, kOwn, session.bss.bssid, session.bss.rsn, session.bss.rsn_bytes,
                     nullptr, 0, snonce);
    crypto::secure_zero(pmk, sizeof pmk);

    Driver& driver = session.driver;
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    u32 m1_count = 0;
    for (u32 attempt = 0; attempt < 4; ++attempt) {
        const u32 bytes = driver.wait_for(0x08);
        CHECK(bytes != 0);
        const u32 offset = eapol_offset(driver.frame, bytes);
        CHECK(offset != 0);
        const u8* const m1 = driver.frame + offset;
        CHECK_EQ(be16(m1 + kKeyInfoOffset), static_cast<u16>(0x008A));
        ++m1_count;
        CHECK_EQ(supplicant.receive(m1, bytes - offset, reply, sizeof reply, reply_bytes),
                 Supplicant::Result::Reply);
        CHECK(send_eapol(driver, session.bss.bssid, reply, reply_bytes, session.seq++) != 0);
    }
    CHECK_EQ(m1_count, 4u);

    const u32 deauth_bytes = driver.wait_for(0xC0);
    CHECK(deauth_bytes != 0);
    u16 reason = 0;
    CHECK(parse_reason(driver.frame, deauth_bytes, reason));
    CHECK_EQ(reason, static_cast<u16>(15));
    CHECK(!ap.station_has_keys());
    CHECK_EQ(ap.handshakes(), 0u);
}

void a_tkip_group_refuses_association() {
    ApSim ap;
    ap.configure(make_config(ApKind::TkipGroup, kPassphrase));
    Session session(ap);
    CHECK(session.discover());
    CHECK_EQ(session.bss.security, Security::Unsupported);
    CHECK(session.authenticate());
    CHECK_EQ(session.auth_status, 0);
    CHECK(session.associate());
    CHECK_EQ(session.assoc_status, static_cast<u16>(43));
    CHECK_EQ(ap.associations(), 0u);
    CHECK(!ap.station_has_keys());
}

void a_hidden_access_point_answers_directed_probes() {
    ApSimConfig config = make_config(ApKind::Wpa2, kPassphrase);
    config.hidden = true;
    ApSim ap;
    ap.configure(config);
    Driver driver(ap);

    u8 frame[kFrameBytes];
    const u32 broadcast = build_probe_request(kOwn, nullptr, 1, frame, sizeof frame);
    CHECK(broadcast != 0);
    driver.send(frame, broadcast);

    bool saw_probe_response = false;
    bool saw_hidden_beacon = false;
    const u64 end_us = driver.now_us + 200000;
    while (driver.now_us < end_us) {
        const u32 bytes = driver.next();
        if (bytes == 0) {
            driver.now_us += 1000;
            continue;
        }
        if (driver.frame[0] == 0x50) {
            saw_probe_response = true;
        }
        if (driver.frame[0] == 0x80 && bytes >= 38 && driver.frame[36] == 0 &&
            driver.frame[37] == 0) {
            saw_hidden_beacon = true;
        }
    }
    CHECK(!saw_probe_response);
    CHECK(saw_hidden_beacon);

    const u32 directed = build_probe_request(kOwn, &ap.config().ssid, 2, frame,
                                             sizeof frame);
    CHECK(directed != 0);
    driver.send(frame, directed);
    const u32 response_bytes = driver.wait_for(0x50);
    CHECK(response_bytes != 0);
    Bss bss{};
    CHECK(parse_bss(driver.frame, response_bytes, ap.config().channel,
                    ap.config().signal_dbm, driver.now_us, bss));
    CHECK(ssid_equal(bss.ssid, ap.config().ssid));
}

void the_radio_scans_and_joins() {
    ApSim first;
    first.configure(make_config(ApKind::Wpa2, kPassphrase));
    ApSimConfig second_config = make_config(ApKind::Open, nullptr);
    copy(second_config.bssid, kSecondMac, kMacBytes);
    second_config.channel = 11;
    second_config.signal_dbm = -70;
    ApSim second;
    second.configure(second_config);

    SimRadio sim;
    sim.set_clock(read_clock);
    sim.set_mac(kOwn);
    sim.add(first);
    sim.add(second);
    Radio radio = sim.radio();
    CHECK_EQ(radio.channel_count, 13u);
    CHECK_EQ(radio.channels[0].number, static_cast<u8>(1));
    CHECK_EQ(radio.channels[12].number, static_cast<u8>(13));
    CHECK(radio.channels[12].active);

    g_now_us = 0;
    CHECK(radio.scan(radio.ctx, nullptr));
    CHECK(radio.busy(radio.ctx));

    bool have_first = false;
    bool have_second = false;
    u8 first_channel = 0;
    u8 second_channel = 0;
    while (g_now_us < 300000) {
        u8 frame[kFrameBytes];
        RxInfo info{};
        u32 bytes = 0;
        while ((bytes = radio.receive(radio.ctx, frame, sizeof frame, info)) != 0) {
            if (frame[0] != 0x50) {
                continue;
            }
            Bss bss{};
            if (!parse_bss(frame, bytes, info.channel, info.signal_dbm, g_now_us, bss)) {
                continue;
            }
            if (same(bss.bssid, first.config().bssid, kMacBytes)) {
                have_first = true;
                first_channel = bss.channel;
            }
            if (same(bss.bssid, second.config().bssid, kMacBytes)) {
                have_second = true;
                second_channel = bss.channel;
            }
        }
        g_now_us += 5000;
    }
    CHECK(!radio.busy(radio.ctx));
    CHECK(have_first);
    CHECK(have_second);
    CHECK_EQ(first_channel, static_cast<u8>(6));
    CHECK_EQ(second_channel, static_cast<u8>(11));

    JoinParams params{};
    copy(params.bssid, first.config().bssid, kMacBytes);
    params.channel = 6;
    CHECK(radio.join(radio.ctx, params));
    CHECK(radio.associate(radio.ctx, params));
    CHECK_EQ(radio.service(radio.ctx), RadioState::Ready);
    CHECK_EQ(radio.missed_beacons(radio.ctx), 0u);

    g_now_us += 150000;
    u8 frame[kFrameBytes];
    RxInfo info{};
    bool saw_beacon = false;
    for (u32 i = 0; i < 40 && !saw_beacon; ++i) {
        const u32 bytes = radio.receive(radio.ctx, frame, sizeof frame, info);
        if (bytes != 0) {
            saw_beacon = frame[0] == 0x80;
        } else {
            g_now_us += 1000;
        }
    }
    CHECK(saw_beacon);
    CHECK_EQ(info.channel, static_cast<u8>(6));
    CHECK_EQ(info.signal_dbm, static_cast<i8>(-42));
    CHECK_EQ(radio.missed_beacons(radio.ctx), 0u);

    first.set_beaconing(false);
    g_now_us += 350000;
    CHECK(radio.missed_beacons(radio.ctx) >= 2u);

    const u32 probe = build_probe_request(kOwn, nullptr, 9, frame, sizeof frame);
    CHECK(probe != 0);
    CHECK(radio.send(radio.ctx, frame, probe));
    u32 response = 0;
    for (u32 i = 0; i < 20 && response == 0; ++i) {
        response = radio.receive(radio.ctx, frame, sizeof frame, info);
        if (response == 0) {
            g_now_us += 1000;
        }
    }
    CHECK(response != 0);
    CHECK_EQ(frame[0], static_cast<u8>(0x50));
}

}

int main() {
    joins_and_completes_the_handshake();
    a_wrong_passphrase_ends_in_a_deauth();
    a_tkip_group_refuses_association();
    a_hidden_access_point_answers_directed_probes();
    the_radio_scans_and_joins();
    return check::finish("test_wifi_sim");
}
