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
#include "net/wifi_frames.hpp"

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

namespace {

constexpr u8 kBssid[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kOwn[kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kPeer[kMacBytes] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
constexpr u8 kBroadcast[kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr u8 kSsidText[] = {'t', 'e', 's', 't'};
constexpr u8 kRates[] = {0x02, 0x04, 0x0B, 0x16, 0x0C, 0x12, 0x18, 0x24};
constexpr u8 kExtendedRates[] = {0x30, 0x48, 0x60, 0x6C};

bool same(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void copy(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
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

u32 add_element(u8* out, u32 at, u8 id, const u8* data, u32 bytes) {
    out[at] = id;
    out[at + 1] = static_cast<u8>(bytes);
    copy(out + at + 2, data, bytes);
    return at + 2 + bytes;
}

u32 begin_beacon(u8* out, u16 capability) {
    out[0] = 0x80;
    for (u32 i = 1; i < 24; ++i) {
        out[i] = 0;
    }
    copy(out + 4, kBroadcast, kMacBytes);
    copy(out + 10, kBssid, kMacBytes);
    copy(out + 16, kBssid, kMacBytes);
    for (u32 i = 24; i < 32; ++i) {
        out[i] = 0;
    }
    out[32] = 100;
    out[33] = 0;
    out[34] = static_cast<u8>(capability);
    out[35] = static_cast<u8>(capability >> 8);
    return 36;
}

u32 full_beacon(u8* out) {
    u32 at = begin_beacon(out, 0x0431);
    at = add_element(out, at, 0, kSsidText, sizeof kSsidText);
    at = add_element(out, at, 1, kRates, sizeof kRates);
    const u8 ds[] = {6};
    at = add_element(out, at, 3, ds, sizeof ds);
    const u8 erp[] = {0x02};
    at = add_element(out, at, 42, erp, sizeof erp);
    at = add_element(out, at, 48, kStationRsn + 2, sizeof kStationRsn - 2);
    at = add_element(out, at, 50, kExtendedRates, sizeof kExtendedRates);
    const u8 wpa1[] = {0x00, 0x50, 0xF2, 0x01};
    return add_element(out, at, 221, wpa1, sizeof wpa1);
}

u32 hidden_beacon(u8* out, const u8* bytes, u32 length) {
    u32 at = begin_beacon(out, 0x0001);
    at = add_element(out, at, 0, bytes, length);
    return add_element(out, at, 1, kRates, sizeof kRates);
}

RsnInfo rsn_with(u32 at, u8 value) {
    u8 element[sizeof kStationRsn];
    copy(element, kStationRsn, sizeof kStationRsn);
    element[at] = value;
    return parse_rsn(element, sizeof element);
}

void measures_headers() {
    u8 frame[40]{};
    frame[0] = 0x80;
    CHECK_EQ(header_length(frame, 24), 24u);
    CHECK_EQ(header_length(frame, 23), 0u);

    frame[0] = 0xB0;
    CHECK_EQ(header_length(frame, 24), 24u);

    frame[0] = 0x08;
    frame[1] = 0x01;
    CHECK_EQ(header_length(frame, 24), 24u);
    CHECK_EQ(header_length(frame, 23), 0u);

    frame[0] = 0x88;
    CHECK_EQ(header_length(frame, 26), 26u);
    CHECK_EQ(header_length(frame, 25), 0u);

    frame[0] = 0x08;
    frame[1] = 0x03;
    CHECK_EQ(header_length(frame, 30), 30u);
    CHECK_EQ(header_length(frame, 29), 0u);

    frame[0] = 0x88;
    frame[1] = 0x03;
    CHECK_EQ(header_length(frame, 32), 32u);

    frame[1] = 0x83;
    CHECK_EQ(header_length(frame, 36), 36u);

    frame[0] = 0x88;
    frame[1] = 0x80;
    CHECK_EQ(header_length(frame, 30), 30u);

    u8 one[1] = {0x08};
    CHECK_EQ(header_length(one, 1), 0u);
    CHECK_EQ(header_length(nullptr, 24), 0u);
}

void parses_rsn_elements() {
    RsnInfo info = rsn_with(0, 0x30);
    CHECK(info.present);
    CHECK_EQ(info.group, 4);
    CHECK(info.pairwise_ccmp);
    CHECK(info.akm_psk);
    CHECK(!info.mfpr);
    CHECK(!info.mfpc);
    CHECK_EQ(classify(0x0011, info, false), Security::Wpa2Psk);

    CHECK_EQ(classify(0x0011, rsn_with(7, 2), false), Security::Unsupported);
    CHECK_EQ(classify(0x0011, rsn_with(19, 8), false), Security::Unsupported);
    CHECK_EQ(classify(0x0011, rsn_with(20, 0x40), false), Security::Unsupported);

    const u8 both[] = {0x30, 0x18, 0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04, 0x01, 0x00, 0x00, 0x0F,
                       0xAC, 0x04, 0x02, 0x00, 0x00, 0x0F, 0xAC, 0x02, 0x00, 0x0F, 0xAC, 0x08,
                       0x80, 0x00};
    const RsnInfo psk_and_sae = parse_rsn(both, sizeof both);
    CHECK(psk_and_sae.akm_psk);
    CHECK(psk_and_sae.mfpc);
    CHECK_EQ(classify(0x0011, psk_and_sae, false), Security::Wpa2Psk);

    const u8 overrun[20] = {0x30, 0x12, 0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04, 0xC8, 0x00,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const RsnInfo bad = parse_rsn(overrun, sizeof overrun);
    CHECK(bad.present);
    CHECK(!bad.pairwise_ccmp);
    CHECK_EQ(classify(0x0011, bad, false), Security::Unsupported);

    const u8 not_rsn[] = {0x00, 0x04, 't', 'e', 's', 't'};
    CHECK(!parse_rsn(not_rsn, sizeof not_rsn).present);

    const RsnInfo none{};
    CHECK_EQ(classify(0x0001, none, false), Security::Open);
    CHECK_EQ(classify(0x0010, none, false), Security::Unsupported);
    CHECK_EQ(classify(0x0011, none, true), Security::Unsupported);
}

void parses_beacons() {
    u8 beacon[256];
    const u32 bytes = full_beacon(beacon);
    CHECK_EQ(header_length(beacon, bytes), 24u);

    Bss bss;
    CHECK(parse_bss(beacon, bytes, 11, -42, 5000, bss));
    CHECK(same(bss.bssid, kBssid, kMacBytes));
    CHECK_EQ(bss.ssid.length, 4);
    CHECK(same(bss.ssid.bytes, kSsidText, 4));
    CHECK_EQ(bss.channel, 6);
    CHECK_EQ(bss.beacon_interval, 100);
    CHECK_EQ(bss.capability, 0x0431);
    CHECK_EQ(bss.rate_count, 12);
    CHECK_EQ(bss.rates[0], 0x02);
    CHECK_EQ(bss.rates[7], 0x24);
    CHECK_EQ(bss.rates[8], 0x30);
    CHECK_EQ(bss.rates[11], 0x6C);
    CHECK(bss.erp_protection);
    CHECK_EQ(bss.security, Security::Wpa2Psk);
    CHECK_EQ(bss.rsn_bytes, 22);
    CHECK(same(bss.rsn, kStationRsn, 22));
    CHECK_EQ(bss.signal_dbm, -42);
    CHECK_EQ(bss.seen_us, 5000u);

    char text[kSsidBytes + 1];
    format_ssid(bss.ssid, text);
    CHECK(text[0] == 't' && text[1] == 'e' && text[2] == 's' && text[3] == 't' && text[4] == '\0');

    u8 probe[256];
    copy(probe, beacon, bytes);
    probe[0] = 0x50;
    CHECK(parse_bss(probe, bytes, 1, -50, 0, bss));

    const u8 blank[] = {0x00, 0x00, 0x00};
    u8 hidden[128];
    u32 hidden_bytes = hidden_beacon(hidden, kSsidText, 0);
    CHECK(parse_bss(hidden, hidden_bytes, 6, -40, 0, bss));
    CHECK_EQ(bss.ssid.length, 0);

    hidden_bytes = hidden_beacon(hidden, blank, sizeof blank);
    CHECK(parse_bss(hidden, hidden_bytes, 6, -40, 0, bss));
    CHECK_EQ(bss.ssid.length, 0);

    for (u32 n = 0; n <= bytes; ++n) {
        Bss truncated;
        const bool ok = parse_bss(beacon, n, 6, -40, 0, truncated);
        if (n == bytes) {
            CHECK(ok);
        }
    }
}

void builds_association_requests() {
    Bss bss;
    copy(bss.bssid, kBssid, kMacBytes);
    bss.ssid = make_ssid("test");
    bss.capability = 0x0431;

    u8 frame[128];
    CHECK_EQ(build_assoc_request(kOwn, bss, true, 0x123, frame, sizeof frame), 72u);
    CHECK_EQ(frame[0], 0x00);
    CHECK_EQ(frame[1], 0x00);
    CHECK(same(frame + 4, kBssid, kMacBytes));
    CHECK(same(frame + 10, kOwn, kMacBytes));
    CHECK(same(frame + 16, kBssid, kMacBytes));
    CHECK_EQ(frame[22], 0x30);
    CHECK_EQ(frame[23], 0x12);
    CHECK_EQ(frame[24], 0x31);
    CHECK_EQ(frame[25], 0x04);
    CHECK_EQ(frame[26], 10);
    CHECK_EQ(frame[27], 0);
    CHECK_EQ(frame[28], 0x00);
    CHECK_EQ(frame[29], 4);
    CHECK(same(frame + 30, kSsidText, 4));
    CHECK_EQ(frame[34], 0x01);
    CHECK_EQ(frame[35], 0x08);
    CHECK(same(frame + 36, kRates, sizeof kRates));
    CHECK_EQ(frame[44], 0x32);
    CHECK_EQ(frame[45], 0x04);
    CHECK(same(frame + 46, kExtendedRates, sizeof kExtendedRates));
    CHECK(same(frame + 50, kStationRsn, sizeof kStationRsn));
    CHECK_EQ(build_assoc_request(kOwn, bss, true, 0x123, frame, 71), 0u);

    u8 probe[64];
    CHECK_EQ(build_probe_request(kOwn, nullptr, 1, probe, sizeof probe), 42u);
    CHECK_EQ(probe[0], 0x40);
    CHECK(same(probe + 4, kBroadcast, kMacBytes));
    CHECK(same(probe + 10, kOwn, kMacBytes));
    CHECK(same(probe + 16, kBroadcast, kMacBytes));
    CHECK_EQ(probe[24], 0x00);
    CHECK_EQ(probe[25], 0x00);
    CHECK_EQ(probe[26], 0x01);
    CHECK_EQ(probe[27], 0x08);
    CHECK(same(probe + 28, kRates, sizeof kRates));
    CHECK_EQ(probe[36], 0x32);
    CHECK_EQ(probe[37], 0x04);
    CHECK(same(probe + 38, kExtendedRates, sizeof kExtendedRates));
}

void round_trips_ethernet_frames() {
    u8 eth[14 + 20]{};
    copy(eth, kPeer, kMacBytes);
    copy(eth + 6, kOwn, kMacBytes);
    eth[12] = 0x08;
    eth[13] = 0x00;
    for (u32 i = 0; i < 20; ++i) {
        eth[14 + i] = static_cast<u8>(0x40 + i);
    }

    u8 tods[64];
    const u32 length = from_ethernet(eth, sizeof eth, kBssid, 0x321, tods, sizeof tods);
    CHECK_EQ(length, 52u);
    CHECK_EQ(tods[0], 0x08);
    CHECK_EQ(tods[1], 0x01);
    CHECK(same(tods + 4, kBssid, kMacBytes));
    CHECK(same(tods + 10, kOwn, kMacBytes));
    CHECK(same(tods + 16, kPeer, kMacBytes));
    const u8 snap[] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x08, 0x00};
    CHECK(same(tods + 24, snap, sizeof snap));
    CHECK(same(tods + 32, eth + 14, 20));
    CHECK_EQ(from_ethernet(eth, sizeof eth, kBssid, 0x321, tods, 51), 0u);

    u8 ap[64];
    copy(ap, tods, length);
    ap[1] = 0x02;
    copy(ap + 4, eth, kMacBytes);
    copy(ap + 10, kBssid, kMacBytes);
    copy(ap + 16, eth + 6, kMacBytes);

    u8 back[64];
    CHECK_EQ(to_ethernet(ap, 24, length, back, sizeof back), 34u);
    CHECK(same(back, eth, 34));

    eth[12] = 0x80;
    eth[13] = 0xF3;
    const u32 aarp = from_ethernet(eth, sizeof eth, kBssid, 0x322, tods, sizeof tods);
    CHECK_EQ(aarp, 52u);
    CHECK_EQ(tods[29], 0xF8);
    CHECK_EQ(tods[30], 0x80);
    CHECK_EQ(tods[31], 0xF3);

    copy(ap, tods, aarp);
    ap[1] = 0x02;
    copy(ap + 4, eth, kMacBytes);
    copy(ap + 10, kBssid, kMacBytes);
    copy(ap + 16, eth + 6, kMacBytes);
    CHECK_EQ(to_ethernet(ap, 24, aarp, back, sizeof back), 34u);
    CHECK(same(back, eth, 34));
}

void parses_replies() {
    u8 frame[64];
    CHECK_EQ(build_auth(kOwn, kBssid, 7, frame, sizeof frame), 30u);
    CHECK_EQ(frame[0], 0xB0);
    CHECK_EQ(frame[22], 0x70);
    CHECK_EQ(frame[23], 0x00);

    AuthReply auth{};
    CHECK(parse_auth(frame, 30, auth));
    CHECK_EQ(auth.algorithm, 0);
    CHECK_EQ(auth.sequence, 1);
    CHECK_EQ(auth.status, 0);
    CHECK(!parse_auth(frame, 29, auth));

    frame[26] = 2;
    frame[28] = 1;
    CHECK(parse_auth(frame, 30, auth));
    CHECK_EQ(auth.sequence, 2);
    CHECK_EQ(auth.status, 1);

    u8 assoc[30]{};
    assoc[0] = 0x10;
    assoc[24] = 0x31;
    assoc[25] = 0x04;
    assoc[28] = 0x34;
    assoc[29] = 0xD2;   // AID 0x1234 with bits 14 and 15 set
    AssocReply reply{};
    CHECK(parse_assoc_response(assoc, 30, reply));
    CHECK_EQ(reply.capability, 0x0431);
    CHECK_EQ(reply.status, 0);
    CHECK_EQ(reply.aid, 0x1234);

    u8 deauth[26]{};
    deauth[0] = 0xC0;
    deauth[24] = 15;
    u16 reason = 0;
    CHECK(parse_reason(deauth, 26, reason));
    CHECK_EQ(reason, 15);
    deauth[0] = 0xA0;
    CHECK(parse_reason(deauth, 26, reason));

    CHECK_EQ(build_deauth(kOwn, kBssid, 3, 9, frame, sizeof frame), 26u);
    CHECK_EQ(frame[0], 0xC0);
    CHECK_EQ(frame[24], 3);
    CHECK_EQ(frame[25], 0);
}

void refuses_foreign_snap_headers() {
    u8 frame[32]{};
    frame[0] = 0x08;
    frame[1] = 0x02;
    const u8 snap[] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x01, 0x08, 0x00};
    copy(frame + 24, snap, sizeof snap);

    u8 out[64];
    CHECK_EQ(to_ethernet(frame, 24, 32, out, sizeof out), 0u);
    frame[0] = 0x48;
    CHECK_EQ(to_ethernet(frame, 24, 32, out, sizeof out), 0u);
    CHECK_EQ(to_ethernet(frame, 23, 32, out, sizeof out), 0u);
}

}

int main() {
    measures_headers();
    parses_rsn_elements();
    parses_beacons();
    builds_association_requests();
    round_trips_ethernet_frames();
    parses_replies();
    refuses_foreign_snap_headers();
    return check::finish("test_wifi_frames");
}
