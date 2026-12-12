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
#include "net/iwn4965_calib.hpp"
#include "net/iwn4965_cmds.hpp"
#include "net/iwn4965_regs.hpp"
#include "net/wifi_radio.hpp"
#include "net/wifi_types.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;

namespace {

constexpr u8 kMac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kBssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};

u16 le16(const u8* at) {
    return static_cast<u16>(at[0] | (at[1] << 8));
}

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

void put16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

void put32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
    at[2] = static_cast<u8>(value >> 16);
    at[3] = static_cast<u8>(value >> 24);
}

wifi::JoinParams join_params() {
    wifi::JoinParams join{};
    std::memcpy(join.bssid, kBssid, sizeof kBssid);
    join.channel = 6;
    join.short_preamble = true;
    join.short_slot = true;
    join.protection = true;
    join.aid = 0x0123;
    return join;
}

void rxon_config_layout() {
    Rxon rxon{};
    CHECK_EQ(build_rxon_config(kMac, 6, rxon), kRxonSize4965);
    CHECK(std::memcmp(rxon.myaddr, kMac, sizeof kMac) == 0);
    CHECK(std::memcmp(rxon.wlap, kMac, sizeof kMac) == 0);
    CHECK_EQ(rxon.mode, kModeSta);
    CHECK_EQ(rxon.chan, static_cast<u8>(6));
    CHECK_EQ(rxon.flags, static_cast<u32>(kRxonTsf | kRxonCtsToSelf | kRxonAuto | kRxon24ghz));
    CHECK_EQ(rxon.filter, static_cast<u32>(kFilterMulticast));
    CHECK_EQ(rxon.cck_mask, static_cast<u8>(0x0F));
    CHECK_EQ(rxon.ofdm_mask, static_cast<u8>(0xFF));
    CHECK_EQ(rxon.ht_single_mask, static_cast<u8>(0xFF));
    CHECK_EQ(rxon.ht_dual_mask, static_cast<u8>(0xFF));
    CHECK_EQ(rxon.ht_triple_mask, static_cast<u8>(0xFF));
    CHECK_EQ(rxon.rxchain, static_cast<u16>(0x3C0E));
}

void rxon_auth_layout() {
    Rxon base{};
    build_rxon_config(kMac, 1, base);
    const wifi::JoinParams join = join_params();

    Rxon rxon{};
    CHECK_EQ(build_rxon_auth(base, join, rxon), kRxonSize4965);
    CHECK(std::memcmp(rxon.bssid, kBssid, sizeof kBssid) == 0);
    CHECK(std::memcmp(rxon.myaddr, kMac, sizeof kMac) == 0);
    CHECK_EQ(rxon.chan, static_cast<u8>(6));
    CHECK_EQ(rxon.flags, static_cast<u32>(kRxonTsf | kRxonCtsToSelf | kRxonAuto | kRxon24ghz |
                                         kRxonTggProt | kRxonShslot | kRxonShpreamble));
    CHECK_EQ(rxon.cck_mask, static_cast<u8>(0x0F));
    CHECK_EQ(rxon.ofdm_mask, static_cast<u8>(0x15));
}

void rxon_run_layout() {
    Rxon base{};
    build_rxon_config(kMac, 1, base);
    Rxon auth{};
    const wifi::JoinParams join = join_params();
    build_rxon_auth(base, join, auth);

    Rxon rxon{};
    CHECK_EQ(build_rxon_run(auth, join, rxon), kRxonSize4965);
    CHECK_EQ(rxon.associd, static_cast<u16>(0x0123));
    CHECK_EQ(rxon.filter, static_cast<u32>(kFilterMulticast | kFilterBss));
    CHECK_EQ(rxon.chan, auth.chan);
    CHECK(std::memcmp(rxon.bssid, kBssid, sizeof kBssid) == 0);
}

void timing_layout() {
    wifi::JoinParams join{};
    join.beacon_interval = 100;
    const u64 tsf = 3 * 100 * 1024 + 512;

    CmdTiming timing{};
    CHECK_EQ(build_timing(join, tsf, timing), static_cast<u32>(sizeof(CmdTiming)));
    CHECK_EQ(timing.tstamp, tsf);
    CHECK_EQ(timing.bintval, static_cast<u16>(100));
    CHECK_EQ(timing.lintval, static_cast<u16>(10));
    CHECK_EQ(timing.binitval, static_cast<u32>(100 * 1024 - 512));

    join.beacon_interval = 0;
    build_timing(join, tsf, timing);
    CHECK_EQ(timing.binitval, static_cast<u32>(0));
}

void node_layout() {
    NodeInfo4965 node{};
    CHECK_EQ(build_node(kBssid, kIdBss, node), static_cast<u32>(sizeof(NodeInfo4965)));
    CHECK(std::memcmp(node.macaddr, kBssid, sizeof kBssid) == 0);
    CHECK_EQ(node.control, static_cast<u8>(0));
    CHECK_EQ(node.id, kIdBss);
    CHECK_EQ(node.flags, static_cast<u8>(0));

    NodeInfo4965 broadcast{};
    build_node(kBssid, k4965IdBroadcast, broadcast);
    CHECK_EQ(broadcast.id, static_cast<u8>(31));
}

void link_quality_layout() {
    LinkQuality linkq{};
    CHECK_EQ(build_link_quality(kIdBss, 11, static_cast<u8>(kAntA), linkq),
             static_cast<u32>(sizeof(LinkQuality)));
    CHECK_EQ(linkq.id, kIdBss);
    CHECK_EQ(linkq.antmsk_1stream, static_cast<u8>(1));
    CHECK_EQ(linkq.antmsk_2stream, static_cast<u8>(3));
    CHECK_EQ(linkq.ampdu_max, kAmpduMax);
    CHECK_EQ(linkq.ampdu_threshold, static_cast<u8>(3));
    CHECK_EQ(linkq.ampdu_limit, static_cast<u16>(4000));
    CHECK_EQ(linkq.retry[0].plcp, iwn_rates[11].plcp);
    CHECK_EQ(linkq.retry[0].rflags,
             static_cast<u8>(iwn_rates[11].flags | rflag_ant(static_cast<u8>(kAntA))));
    CHECK_EQ(linkq.retry[1].plcp, iwn_rates[10].plcp);
    CHECK_EQ(linkq.retry[11].plcp, iwn_rates[0].plcp);
    CHECK_EQ(linkq.retry[11].rflags,
             static_cast<u8>(kRflagCck | rflag_ant(static_cast<u8>(kAntA))));
    CHECK_EQ(linkq.retry[15].plcp, iwn_rates[0].plcp);

    LinkQuality broadcast{};
    build_link_quality(k4965IdBroadcast, 0, static_cast<u8>(kAntB), broadcast);
    CHECK_EQ(broadcast.ampdu_max, kAmpduMaxNoAgg);
    CHECK_EQ(broadcast.antmsk_1stream, static_cast<u8>(2));
    CHECK_EQ(broadcast.retry[0].plcp, iwn_rates[0].plcp);
    CHECK_EQ(broadcast.retry[15].plcp, iwn_rates[0].plcp);

    LinkQuality clamped{};
    build_link_quality(kIdBss, 0xFF, static_cast<u8>(kAntA), clamped);
    CHECK_EQ(clamped.retry[0].plcp, iwn_rates[11].plcp);
    CHECK_EQ(clamped.retry[15].plcp, iwn_rates[0].plcp);
}

void scan_layout() {
    wifi::Radio radio{};
    radio.channel_count = 13;
    for (u32 i = 0; i < radio.channel_count; ++i) {
        radio.channels[i].number = static_cast<u8>(i + 1);
        radio.channels[i].active = i < 11;
    }
    wifi::Ssid ssid{};
    ssid.length = 4;
    std::memcpy(ssid.bytes, "test", 4);

    u8 buffer[2048]{};
    const u32 bytes = build_scan(radio, &ssid, kMac, buffer, sizeof buffer);
    CHECK(bytes != 0);
    CHECK(bytes < 2044u);
    CHECK_EQ(le16(buffer), static_cast<u16>(bytes));
    CHECK_EQ(buffer[3], static_cast<u8>(13));
    CHECK_EQ(le16(buffer + 4), static_cast<u16>(10));
    CHECK_EQ(le16(buffer + 6), static_cast<u16>(1));
    CHECK_EQ(le16(buffer + 8), static_cast<u16>(1));
    CHECK_EQ(le16(buffer + 10), static_cast<u16>(0x3FF));
    CHECK_EQ(le32(buffer + 20), static_cast<u32>(kRxon24ghz | kRxonAuto));
    CHECK_EQ(le32(buffer + 24), static_cast<u32>(kFilterMulticast | kFilterBeacon));
    CHECK_EQ(le16(buffer + 28), static_cast<u16>(46));
    CHECK_EQ(le32(buffer + 32), static_cast<u32>(kTxAutoSeq));
    CHECK_EQ(buffer[40], iwn_rates[0].plcp);
    CHECK_EQ(buffer[44], static_cast<u8>(k4965IdBroadcast));
    CHECK_EQ(le32(buffer + 68), static_cast<u32>(kLifetimeInfinite));
    CHECK_EQ(buffer[764], static_cast<u8>(0x40));

    const u8* const active = buffer + 810;
    CHECK_EQ(le32(active), static_cast<u32>(kChanActive | chan_npbreqs(1)));
    CHECK_EQ(le16(active + 4), static_cast<u16>(1));
    CHECK_EQ(active[6], static_cast<u8>(0x28));
    CHECK_EQ(active[7], static_cast<u8>(0x6E));
    CHECK_EQ(le16(active + 8), static_cast<u16>(36));
    CHECK_EQ(le16(active + 10), static_cast<u16>(120));

    const u8* const passive = active + 11 * 12;
    CHECK_EQ(le32(passive), static_cast<u32>(kChanPassive));
    CHECK_EQ(le16(passive + 4), static_cast<u16>(12));
    CHECK_EQ(le16(passive + 8), static_cast<u16>(33));
    CHECK_EQ(le16(passive + 10), static_cast<u16>(120));
    CHECK_EQ(le16(passive + 12 + 4), static_cast<u16>(13));

    CHECK_EQ(build_scan(radio, &ssid, kMac, buffer, 900), static_cast<u32>(0));
    CHECK_EQ(build_scan(radio, &ssid, kMac, nullptr, sizeof buffer), static_cast<u32>(0));
}

void scan_without_active_channels() {
    wifi::Radio radio{};
    radio.channel_count = 2;
    radio.channels[0].number = 1;
    radio.channels[1].number = 2;

    u8 buffer[2048]{};
    const u32 bytes = build_scan(radio, nullptr, kMac, buffer, sizeof buffer);
    CHECK_EQ(bytes, static_cast<u32>(830));
    CHECK_EQ(buffer[3], static_cast<u8>(2));
    CHECK_EQ(le16(buffer + 8), static_cast<u16>(0xFFFF));
    CHECK_EQ(le16(buffer + 28), static_cast<u16>(42));
    CHECK_EQ(le32(buffer + 806), static_cast<u32>(kChanPassive));
    CHECK_EQ(le16(buffer + 806 + 4), static_cast<u16>(1));
}

void tx_layout() {
    u8 frame[40]{};
    frame[0] = 0x88;
    frame[1] = 0x01;
    frame[24] = 5;

    CmdData cmd{};
    const u32 header = build_tx(frame, sizeof frame, false, false, static_cast<u8>(11), 0, cmd);
    CHECK_EQ(header, static_cast<u32>(28));
    CHECK_EQ(cmd.len, static_cast<u16>(40));
    CHECK_EQ(cmd.flags, static_cast<u32>(kTxNeedAck | kTxNeedPadding | kTxLinkq));
    CHECK_EQ(cmd.plcp, iwn_rates[11].plcp);
    CHECK_EQ(cmd.rflags, iwn_rates[11].flags);
    CHECK_EQ(cmd.id, static_cast<u8>(0));
    CHECK_EQ(cmd.security, static_cast<u8>(0));
    CHECK_EQ(cmd.linkq, static_cast<u8>(0));
    CHECK_EQ(cmd.rts_ntries, static_cast<u8>(60));
    CHECK_EQ(cmd.data_ntries, static_cast<u8>(15));
    CHECK_EQ(cmd.tid, static_cast<u8>(5));
    CHECK_EQ(cmd.timeout, static_cast<u16>(0));
    CHECK_EQ(cmd.lifetime, static_cast<u32>(kLifetimeInfinite));

    u8 assoc[28]{};
    assoc[0] = 0x00;
    CHECK_EQ(build_tx(assoc, sizeof assoc, true, false, static_cast<u8>(11), 0, cmd),
             static_cast<u32>(24));
    CHECK_EQ(cmd.flags, static_cast<u32>(kTxNeedAck));
    CHECK_EQ(cmd.id, static_cast<u8>(31));
    CHECK_EQ(cmd.plcp, iwn_rates[0].plcp);
    CHECK_EQ(cmd.timeout, static_cast<u16>(3));
    CHECK_EQ(cmd.tid, static_cast<u8>(8));
    CHECK_EQ(cmd.rflags,
             static_cast<u8>(iwn_rates[0].flags | rflag_ant(static_cast<u8>(kAntA))));

    u8 reassoc[28]{};
    reassoc[0] = 0x20;
    build_tx(reassoc, sizeof reassoc, true, false, static_cast<u8>(11), 0, cmd);
    CHECK_EQ(cmd.timeout, static_cast<u16>(3));

    frame[24] = 0x25;
    build_tx(frame, sizeof frame, false, false, static_cast<u8>(11), 0, cmd);
    CHECK_EQ(cmd.flags, static_cast<u32>(kTxNeedPadding | kTxLinkq));
    CHECK_EQ(cmd.tid, static_cast<u8>(5));

    u8 auth[28]{};
    auth[0] = 0xB0;
    build_tx(auth, sizeof auth, true, false, static_cast<u8>(11), 0, cmd);
    CHECK_EQ(cmd.timeout, static_cast<u16>(2));

    u8 data[30]{};
    data[0] = 0x08;
    build_tx(data, sizeof data, false, true, static_cast<u8>(11), 7, cmd);
    CHECK_EQ(cmd.flags, static_cast<u32>(0));
    CHECK_EQ(cmd.id, static_cast<u8>(31));
    CHECK_EQ(cmd.plcp, iwn_rates[0].plcp);
    CHECK_EQ(cmd.timeout, static_cast<u16>(0));

    CHECK_EQ(build_tx(frame, 10, false, false, static_cast<u8>(11), 0, cmd),
             static_cast<u32>(0));
    CHECK_EQ(cmd.len, static_cast<u16>(0));
    CHECK_EQ(build_tx(nullptr, sizeof frame, false, false, static_cast<u8>(11), 0, cmd),
             static_cast<u32>(0));
}

void sensitivity_layout() {
    SensitivityCmd cmd{};
    CHECK_EQ(build_sensitivity_initial(cmd), static_cast<u32>(sizeof(SensitivityCmd)));
    CHECK_EQ(cmd.which, kSensitivityWorktbl);
    CHECK_EQ(cmd.energy_cck, static_cast<u16>(100));
    CHECK_EQ(cmd.energy_ofdm, static_cast<u16>(100));
    CHECK_EQ(cmd.corr_ofdm_x1, static_cast<u16>(105));
    CHECK_EQ(cmd.corr_ofdm_mrc_x1, static_cast<u16>(220));
    CHECK_EQ(cmd.corr_cck_mrc_x4, static_cast<u16>(200));
    CHECK_EQ(cmd.corr_ofdm_x4, static_cast<u16>(85));
    CHECK_EQ(cmd.corr_ofdm_mrc_x4, static_cast<u16>(170));
    CHECK_EQ(cmd.corr_barker, static_cast<u16>(190));
    CHECK_EQ(cmd.corr_barker_mrc, static_cast<u16>(390));
    CHECK_EQ(cmd.corr_cck_x4, static_cast<u16>(125));
    CHECK_EQ(cmd.energy_ofdm_th, static_cast<u16>(62));
}

void temperature_and_power_layout() {
    CriticalTemp temp{};
    CHECK_EQ(build_critical_temp(temp), static_cast<u32>(sizeof(CriticalTemp)));
    CHECK_EQ(temp.reserved, static_cast<u32>(0));
    CHECK_EQ(temp.tempM, static_cast<u32>(0));
    CHECK_EQ(temp.tempR, static_cast<u32>(383));

    PmgtCmd pmgt{};
    CHECK_EQ(build_power_cam(true, pmgt), static_cast<u32>(sizeof(PmgtCmd)));
    CHECK_EQ(pmgt.flags, static_cast<u16>(0));
    CHECK_EQ(pmgt.keepalive, static_cast<u8>(0));
    CHECK_EQ(pmgt.rxtimeout, static_cast<u32>(0));
    CHECK_EQ(pmgt.txtimeout, static_cast<u32>(0));
    CHECK_EQ(pmgt.intval[4], static_cast<u32>(0));
    build_power_cam(false, pmgt);
    CHECK_EQ(pmgt.flags, kPsPciPmgt);
    CHECK_EQ(pmgt.intval[0], static_cast<u32>(0));

    Bluetooth bt{};
    CHECK_EQ(build_btcoex(bt), static_cast<u32>(sizeof(Bluetooth)));
    CHECK_EQ(bt.flags, static_cast<u8>(kBtCoexChanAnn | kBtCoexBtPrio));
    CHECK_EQ(bt.lead_time, kBtLeadTimeDef);
    CHECK_EQ(bt.max_kill, kBtMaxKillDef);
}

void rx_buffer_layout() {
    // The length counts the four bytes from type to queue: 12 payload bytes.
    alignas(8) u8 buffer[64]{};
    put32(buffer, 16);
    buffer[4] = kRxDone;
    buffer[5] = 0x40;
    buffer[6] = 3;
    buffer[7] = 4;

    RxEvent event{};
    CHECK(parse_rx_buffer(buffer, 20, event));
    CHECK_EQ(event.type, kRxDone);
    CHECK_EQ(event.idx, static_cast<u8>(3));
    CHECK_EQ(event.flags, static_cast<u8>(0x40));
    CHECK_EQ(event.qid, static_cast<u8>(4));
    CHECK(event.is_reply);
    CHECK_EQ(event.bytes, static_cast<u32>(12));
    CHECK(event.data == buffer + 8);

    for (u32 capacity = 0; capacity < 20; ++capacity) {
        CHECK(!parse_rx_buffer(buffer, capacity, event));
    }

    buffer[7] = 0x84;
    CHECK(parse_rx_buffer(buffer, 20, event));
    CHECK(!event.is_reply);
    buffer[7] = 5;
    CHECK(parse_rx_buffer(buffer, 20, event));
    CHECK(!event.is_reply);

    put32(buffer, 17);
    CHECK(!parse_rx_buffer(buffer, 20, event));

    put32(buffer, 0xFFFF);
    CHECK(!parse_rx_buffer(buffer, 64, event));
}

// A reply with nothing after the descriptor, as most commands get, has
// no payload, and neither has a length shorter than the header.
void rx_buffer_without_payload() {
    alignas(8) u8 buffer[16]{};
    buffer[4] = kCmdRxon;
    buffer[7] = 4;
    put32(buffer + 8, 0xDEADBEEF);
    RxEvent event{};
    for (u32 length = 0; length <= 4; ++length) {
        put32(buffer, 0x80000000u | length);
        CHECK(parse_rx_buffer(buffer, sizeof buffer, event));
        CHECK_EQ(event.bytes, static_cast<u32>(0));
        CHECK_EQ(event.type, kCmdRxon);
        CHECK(event.is_reply);
    }
    put32(buffer, 5);
    CHECK(parse_rx_buffer(buffer, sizeof buffer, event));
    CHECK_EQ(event.bytes, static_cast<u32>(1));
    put32(buffer, 12);
    CHECK(parse_rx_buffer(buffer, sizeof buffer, event));
    CHECK_EQ(event.bytes, static_cast<u32>(8));
    put32(buffer, 13);
    CHECK(!parse_rx_buffer(buffer, sizeof buffer, event));
}

void rx_done_layout() {
    alignas(8) u8 data[128]{};
    const u8 payload[8] = {0x80, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    data[1] = 3;
    put16(data + 56, 8);
    std::memcpy(data + 63, payload, sizeof payload);
    put32(data + 71, kRxNoerror);

    RxEvent event{};
    event.data = data;
    event.bytes = 75;
    const u8* frame = nullptr;
    u32 frame_bytes = 0;
    const RxStat* stat = nullptr;
    CHECK(parse_rx_done(event, frame, frame_bytes, stat));
    CHECK(stat == reinterpret_cast<const RxStat*>(data));
    CHECK(frame == data + 63);
    CHECK_EQ(frame_bytes, static_cast<u32>(8));
    CHECK(std::memcmp(frame, payload, sizeof payload) == 0);

    for (u32 capacity = 0; capacity < 75; ++capacity) {
        event.bytes = capacity;
        CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
        CHECK(frame == nullptr);
        CHECK_EQ(frame_bytes, static_cast<u32>(0));
        CHECK(stat == nullptr);
    }

    event.bytes = 75;
    bool damaged = true;
    CHECK(parse_rx_done(event, frame, frame_bytes, stat, &damaged));
    CHECK(!damaged);
    put32(data + 71, kRxNoCrcErr);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat, &damaged));
    CHECK(damaged);
    put32(data + 71, kRxNoOvflErr);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    put32(data + 71, 0);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat, &damaged));
    CHECK(damaged);
    put32(data + 71, kRxNoerror);

    put16(data + 56, 12);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat, &damaged));
    CHECK(!damaged);
    put16(data + 56, 8);

    data[1] = static_cast<u8>(kStatMaxlen + 1);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    data[1] = 0;
    put32(data + 68, kRxNoerror);
    event.bytes = 72;
    CHECK(parse_rx_done(event, frame, frame_bytes, stat));
    CHECK(frame == data + 60);

    event.bytes = 75;
    event.data = nullptr;
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    CHECK(frame == nullptr);
}

void rx_mpdu_layout() {
    alignas(8) u8 data[32]{};
    const u8 payload[6] = {0x80, 0x00, 0x11, 0x22, 0x33, 0x44};
    put16(data, 6);
    std::memcpy(data + 4, payload, sizeof payload);
    put32(data + 10, kRxNoerror);

    RxEvent event{};
    event.data = data;
    event.bytes = 14;
    const u8* frame = nullptr;
    u32 frame_bytes = 0;
    CHECK(parse_rx_mpdu(event, frame, frame_bytes));
    CHECK(frame == data + 4);
    CHECK_EQ(frame_bytes, static_cast<u32>(6));

    for (u32 capacity = 0; capacity < 14; ++capacity) {
        event.bytes = capacity;
        CHECK(!parse_rx_mpdu(event, frame, frame_bytes));
        CHECK(frame == nullptr);
        CHECK_EQ(frame_bytes, static_cast<u32>(0));
    }

    event.bytes = 14;
    put32(data + 10, kRxNoCrcErr);
    CHECK(!parse_rx_mpdu(event, frame, frame_bytes));
    bool damaged = false;
    CHECK(!parse_rx_mpdu(event, frame, frame_bytes, &damaged));
    CHECK(damaged);
    put32(data + 10, kRxNoerror);
    CHECK(parse_rx_mpdu(event, frame, frame_bytes, &damaged));
    CHECK(!damaged);
    put16(data, 0xFFFF);
    CHECK(!parse_rx_mpdu(event, frame, frame_bytes, &damaged));
    CHECK(!damaged);
    put16(data, 6);
    event.data = nullptr;
    CHECK(!parse_rx_mpdu(event, frame, frame_bytes));
}

void alive_layout() {
    alignas(8) u8 data[sizeof(UcodeInfo) + 8]{};
    data[1] = 2;
    data[13] = kUcodeInit;
    put32(data + 20, 0x00800A00);
    put32(data + 28, 1);
    put32(data + 32, static_cast<u32>(-12));
    put32(data + 60, 0x0012ABCD);

    RxEvent event{};
    event.data = data;
    event.bytes = sizeof data;
    UcodeInfo info{};
    CHECK(parse_alive(event, info));
    CHECK_EQ(info.major, static_cast<u8>(2));
    CHECK_EQ(info.subtype, kUcodeInit);
    CHECK_EQ(info.errptr, static_cast<u32>(0x00800A00));
    CHECK_EQ(info.valid, static_cast<u32>(1));
    CHECK_EQ(info.volt, -12);
    CHECK_EQ(info.temp[3].chan20MHz, 0x0012ABCD);

    // A short event fills what it holds and leaves the rest zero.
    event.bytes = 32;
    CHECK(parse_alive(event, info));
    CHECK_EQ(info.valid, static_cast<u32>(1));
    CHECK_EQ(info.volt, 0);
    CHECK_EQ(info.temp[3].chan20MHz, 0);

    event.bytes = 31;
    CHECK(!parse_alive(event, info));
    CHECK_EQ(info.valid, static_cast<u32>(0));
    event.bytes = sizeof data;
    event.data = nullptr;
    CHECK(!parse_alive(event, info));
}

void statistics_layout() {
    alignas(8) u8 data[sizeof(Stats)]{};
    put32(data, kStatsFlagsBandHt40);
    put32(data + 392, 0x00ABCDEF);

    RxEvent event{};
    event.data = data;
    event.bytes = sizeof data;
    u32 flags = 0;
    u32 rawtemp = 0;
    CHECK(parse_statistics(event, flags, rawtemp));
    CHECK_EQ(flags, kStatsFlagsBandHt40);
    CHECK_EQ(rawtemp, static_cast<u32>(0x00ABCDEF));

    event.bytes = 396;
    CHECK(parse_statistics(event, flags, rawtemp));
    event.bytes = 395;
    CHECK(!parse_statistics(event, flags, rawtemp));
    CHECK_EQ(rawtemp, static_cast<u32>(0));
}

void rx_statistics_layout() {
    alignas(8) u8 data[sizeof(Stats)]{};
    // ofdm.bad_plcp, cck.fa, general.noise[1], general.flags, general.load
    // and general.energy[2], at their offsets from the event's start.
    put32(data + 4 + 8, 11);
    put32(data + 4 + 80 + 28, 22);
    put32(data + 4 + 160 + 40, 0x1234);
    put32(data + 4 + 160 + 48, 1);
    put32(data + 4 + 160 + 52, 333);
    put32(data + 4 + 160 + 80, 44);

    RxEvent event{};
    event.data = data;
    event.bytes = sizeof data;
    RxStats stats{};
    CHECK(parse_rx_stats(event, stats));
    CHECK_EQ(stats.ofdm.bad_plcp, static_cast<u32>(11));
    CHECK_EQ(stats.cck.fa, static_cast<u32>(22));
    CHECK_EQ(stats.general.noise[1], static_cast<u32>(0x1234));
    CHECK_EQ(stats.general.flags, static_cast<u32>(1));
    CHECK_EQ(stats.general.load, static_cast<u32>(333));
    CHECK_EQ(stats.general.energy[2], static_cast<u32>(44));

    event.bytes = 4 + sizeof(RxStats);
    CHECK(parse_rx_stats(event, stats));
    event.bytes = 3 + sizeof(RxStats);
    CHECK(!parse_rx_stats(event, stats));
    event.bytes = sizeof data;
    event.data = nullptr;
    CHECK(!parse_rx_stats(event, stats));
}

void error_log_bounds() {
    CHECK(!error_log_in_range(0));
    CHECK(!error_log_in_range(kFwDataBase - 4));
    CHECK(error_log_in_range(kFwDataBase));
    CHECK(error_log_in_range(kFwDataBase + k4965FwDataMaxsz - sizeof(FwDump)));
    CHECK(!error_log_in_range(kFwDataBase + k4965FwDataMaxsz - sizeof(FwDump) + 4));
    CHECK(!error_log_in_range(0xFFFFFFF0u));

    CHECK(std::strcmp(fw_error_name(0), "OK") == 0);
    CHECK(std::strcmp(fw_error_name(5), "SYSASSERT") == 0);
    CHECK(std::strcmp(fw_error_name(28), "ADVANCED_SYSASSERT") == 0);
    CHECK(std::strcmp(fw_error_name(29), "UNKNOWN") == 0);
    CHECK(std::strcmp(fw_error_name(0xFFFFFFFFu), "UNKNOWN") == 0);
}

void command_script_order() {
    CommandScript script;
    CHECK(script.front() == nullptr);
    const u8 one[3] = {1, 2, 3};
    CHECK(script.push(kCmdRxon, one, sizeof one));
    CHECK(script.push(kCmdScanAbort, nullptr, 0));
    CHECK(script.push_large(kCmdScan, 1200));
    CHECK(!script.push_large(kCmdScan, 1200));
    CHECK(script.has_large());
    CHECK_EQ(script.count(), static_cast<u32>(3));

    CHECK_EQ(script.front()->code, kCmdRxon);
    CHECK_EQ(script.front()->bytes, static_cast<u16>(3));
    CHECK(std::memcmp(script.front()->data, one, sizeof one) == 0);
    script.pop();
    CHECK_EQ(script.front()->code, kCmdScanAbort);
    CHECK_EQ(script.front()->bytes, static_cast<u16>(0));
    script.pop();
    CHECK(script.front()->large);
    CHECK_EQ(script.front()->bytes, static_cast<u16>(1200));
    script.pop();
    CHECK(script.front() == nullptr);
    CHECK(!script.has_large());
    script.pop();
    CHECK_EQ(script.count(), static_cast<u32>(0));
}

void command_script_limits() {
    CommandScript script;
    u8 big[CommandScript::kSlotBytes + 1]{};
    CHECK(!script.push(kCmdTxpower, big, sizeof big));
    CHECK(script.push(kCmdTxpower, big, CommandScript::kSlotBytes));
    CHECK(!script.push(kCmdTxpower, nullptr, 4));
    script.clear();
    for (u32 i = 0; i < CommandScript::kCapacity; ++i) {
        CHECK(script.push(static_cast<u8>(i), nullptr, 0));
    }
    CHECK(!script.push(kCmdRxon, nullptr, 0));
    CHECK(!script.push_large(kCmdScan, 100));
    // The ring wraps: pop two, push two, and the order holds.
    script.pop();
    script.pop();
    CHECK(script.push(100, nullptr, 0));
    CHECK(script.push_large(101, 10));
    for (u32 i = 2; i < CommandScript::kCapacity; ++i) {
        CHECK_EQ(script.front()->code, static_cast<u8>(i));
        script.pop();
    }
    CHECK_EQ(script.front()->code, static_cast<u8>(100));
    script.pop();
    CHECK_EQ(script.front()->code, static_cast<u8>(101));
    script.clear();
    CHECK_EQ(script.count(), static_cast<u32>(0));
    CHECK(script.front() == nullptr);
}

// Golden values: the commands OpenBSD's if_iwn.c 1.264 sends for three
// BSSes, an 11g one with protection on channel 6, an 11b one on channel 1
// and one with OFDM basic rates only on channel 11. They were made by
// compiling iwn_auth(), iwn_run(), iwn_set_link_quality(), iwn_tx() and
// the RXON of iwn_newstate() for the host against a minimal softc and
// net80211, with the BSS rates sorted as ieee80211_fix_rate() keeps them,
// the lowest basic rate as ieee80211_min_basic_rate() finds it, frames
// handed to iwn_tx() already encrypted as a software cipher leaves them,
// and iwn_cmd() capturing each buffer. "top linkq" is iwn_set_link_quality()
// with ni_txrate at the BSS's highest rate, where the driver starts; iwn_tx()
// ran with that rate too. The station's address is 00:11:22:33:44:55, the
// access point's 02:aa:bb:cc:dd:ee, the beacon's timestamp 0x1234567890 and
// the association id 0xc005; each frame went into the next slot of queue 0,
// whose commands lie 140 bytes apart from 0x10000000.
constexpr u8 kGoldenOwn[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
constexpr u8 kGoldenAp[6] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
constexpr u64 kGoldenTsf = 0x1234567890ull;
constexpr u64 kGoldenSlots = 0x10000000;

struct GoldenFrame {
    const char* kind;
    u32 command_bytes;   // the first DMA segment
    u32 body_bytes;      // the second
    u16 sched;           // the scheduler's entry
    const char* command;
};

struct GoldenBss {
    const char* name;
    u8 channel;
    u8 rates[12];
    u8 rate_count;
    bool protection;
    bool short_slot;
    bool short_preamble;
    const char* auth_rxon;
    const char* broadcast_node;
    const char* broadcast_linkq;
    const char* timing;
    const char* run_rxon;
    const char* bss_node;
    const char* run_linkq;
    const char* sensitivity;
    const char* gains;
    const char* top_linkq;
    const char* leave_rxon;
    GoldenFrame frames[7];
};

constexpr GoldenBss kGoldenBss[] = {
    {"g", 6, {0x8B, 0x96, 0x82, 0x84, 0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C}, 12,
     true, true, true,
     // auth rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f00003d800040"
     "040000000600ffff",
     // broadcast node
     "00000000ffffffffffff00001f0000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // broadcast linkq
     "1f0000000000010300000000a00f0301000000000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // timing
     "907856341200000064000000706700000a000000",
     // run rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f05003d800040"
     "240000000600ffff",
     // bss node
     "0000000002aabbccddee0000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // run linkq
     "000000000000010300000000a00f033f000000000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // sensitivity
     "0100640064006900dc00c8005500aa00be0086017d003e00",
     // gains
     "0700000000000000",
     // top linkq
     "000000000000010300000000a00f033f0000000003400000014000000b40000009400000"
     "07400000054000006e4200000f4000000d40000037420000144200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // leave rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f00003d800040"
     "040000000600ffff",
     {
         {"auth", 84, 6, 38,
          "1c0000001e00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff0c000010003c0f0802000000b000000002aabbccddee0011"
          "2233445502aabbccddee1000"},
         {"assoc", 84, 36, 68,
          "1c0001003c00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff98000010003c0f08030000000000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"data", 84, 116, 148,
          "1c0002008c0000009c000000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffff24010010003c0f08000000000841000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"eapol", 84, 107, 139,
          "1c000300830000009c000000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffffb0010010003c0f08000000000801000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"group", 84, 40, 72,
          "1c0004004000000000000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff3c020010003c0f080000000008410000ffffffffffff0011"
          "2233445502aabbccddee0000"},
         {"qos", 88, 50, 84,
          "1c0005004c0000009c001000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffffc8020010003c0f06000000008801000002aabbccddee0011"
          "2233445502aabbccddee000006000000"},
         {"deauth", 84, 2, 34,
          "1c0006001a00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff54030010003c0f0802000000c000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
     }},
    {"b", 1, {0x82, 0x84, 0x0B, 0x16}, 4, false, false, false,
     // auth rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f000005800040"
     "040000000100ffff",
     // broadcast node
     "00000000ffffffffffff00001f0000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // broadcast linkq
     "1f0000000000010300000000a00f0301000000000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // timing
     "907856341200000064000000706700000a000000",
     // run rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c0003050005800040"
     "240000000100ffff",
     // bss node
     "0000000002aabbccddee0000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // run linkq
     "000000000000010300000000a00f033f000000000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // sensitivity
     "0100640064006900dc00c8005500aa00be0086017d003e00",
     // gains
     "0700000000000000",
     // top linkq
     "000000000000010300000000a00f033f000000006e42000037420000144200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // leave rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c0003000005800040"
     "040000000100ffff",
     {
         {"auth", 84, 6, 38,
          "1c0000001e00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff0c000010003c0f0802000000b000000002aabbccddee0011"
          "2233445502aabbccddee1000"},
         {"assoc", 84, 36, 68,
          "1c0001003c00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff98000010003c0f08030000000000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"data", 84, 116, 148,
          "1c0002008c00000018000000000000006e02000000000000000000000000000000000000"
          "0000000000000000ffffffff24010010003c0f08000000000841000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"eapol", 84, 107, 139,
          "1c0003008300000018000000000000006e02000000000000000000000000000000000000"
          "0000000000000000ffffffffb0010010003c0f08000000000801000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"group", 84, 40, 72,
          "1c0004004000000000000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff3c020010003c0f080000000008410000ffffffffffff0011"
          "2233445502aabbccddee0000"},
         {"qos", 88, 50, 84,
          "1c0005004c00000018001000000000006e02000000000000000000000000000000000000"
          "0000000000000000ffffffffc8020010003c0f06000000008801000002aabbccddee0011"
          "2233445502aabbccddee000006000000"},
         {"deauth", 84, 2, 34,
          "1c0006001a00000008000000000000000a4200001f000000000000000000000000000000"
          "0000000000000000ffffffff54030010003c0f0802000000c000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
     }},
    {"gonly", 11, {0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C}, 8, false, true, false,
     // auth rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f000015800040"
     "040000000b00ffff",
     // broadcast node
     "00000000ffffffffffff00001f0000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // broadcast linkq
     "1f0000000000010300000000a00f0301000000000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a4200000a4200000a4200000a4200000a4200000a4200000a420000"
     "0a4200000a4200000a42000000000000",
     // timing
     "907856341200000064000000706700000a000000",
     // run rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f050015800040"
     "240000000b00ffff",
     // bss node
     "0000000002aabbccddee0000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     // run linkq
     "000000000000010300000000a00f033f000000000d4000000d4000000d4000000d400000"
     "0d4000000d4000000d4000000d4000000d4000000d4000000d4000000d4000000d400000"
     "0d4000000d4000000d40000000000000",
     // sensitivity
     "0100640064006900dc00c8005500aa00be0086017d003e00",
     // gains
     "0700000000000000",
     // top linkq
     "000000000000010300000000a00f033f0000000003400000014000000b40000009400000"
     "07400000054000000f4000000d4000000d4000000d4000000d4000000d4000000d400000"
     "0d4000000d4000000d40000000000000",
     // leave rxon
     "001122334455000002aabbccddee0000001122334455000003000e3c150f000015800040"
     "040000000b00ffff",
     {
         {"auth", 84, 6, 38,
          "1c0000001e00000008000000000000000d4000001f000000000000000000000000000000"
          "0000000000000000ffffffff0c000010003c0f0802000000b000000002aabbccddee0011"
          "2233445502aabbccddee1000"},
         {"assoc", 84, 36, 68,
          "1c0001003c00000008000000000000000d4000001f000000000000000000000000000000"
          "0000000000000000ffffffff98000010003c0f08030000000000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"data", 84, 116, 148,
          "1c0002008c00000018000000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffff24010010003c0f08000000000841000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"eapol", 84, 107, 139,
          "1c0003008300000018000000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffffb0010010003c0f08000000000801000002aabbccddee0011"
          "2233445502aabbccddee0000"},
         {"group", 84, 40, 72,
          "1c0004004000000000000000000000000d4000001f000000000000000000000000000000"
          "0000000000000000ffffffff3c020010003c0f080000000008410000ffffffffffff0011"
          "2233445502aabbccddee0000"},
         {"qos", 88, 50, 84,
          "1c0005004c00000018001000000000000300000000000000000000000000000000000000"
          "0000000000000000ffffffffc8020010003c0f06000000008801000002aabbccddee0011"
          "2233445502aabbccddee000006000000"},
         {"deauth", 84, 2, 34,
          "1c0006001a00000008000000000000000d4000001f000000000000000000000000000000"
          "0000000000000000ffffffff54030010003c0f0802000000c000000002aabbccddee0011"
          "2233445502aabbccddee0000"},
     }},
};

// Whether bytes, as lowercase hex, are text.
bool same_hex(const void* data, u32 bytes, const char* text) {
    const u8* const at = static_cast<const u8*>(data);
    for (u32 i = 0; i < bytes; ++i) {
        if (text[2 * i] == '\0' || text[2 * i + 1] == '\0') {
            return false;
        }
        const char digits[] = "0123456789abcdef";
        if (text[2 * i] != digits[at[i] >> 4] || text[2 * i + 1] != digits[at[i] & 0xF]) {
            return false;
        }
    }
    return text[2 * bytes] == '\0';
}

// The frames iwn_tx() was given, by kind; length 0 for an unknown kind.
u32 golden_frame(const char* kind, u8 (&out)[160]) {
    std::memset(out, 0, sizeof out);
    const auto addresses = [&out](const u8 (&a1)[6]) {
        std::memcpy(out + 4, a1, 6);
        std::memcpy(out + 10, kGoldenOwn, 6);
        std::memcpy(out + 16, kGoldenAp, 6);
    };
    if (std::strcmp(kind, "auth") == 0) {
        out[0] = 0xB0;
        addresses(kGoldenAp);
        out[22] = 0x10;
        out[26] = 1;
        return 30;
    }
    if (std::strcmp(kind, "assoc") == 0) {
        addresses(kGoldenAp);
        return 60;
    }
    if (std::strcmp(kind, "data") == 0) {
        out[0] = 0x08;
        out[1] = 0x41;
        addresses(kGoldenAp);
        for (u32 i = 24; i < 140; ++i) {
            out[i] = static_cast<u8>(i);
        }
        return 140;
    }
    if (std::strcmp(kind, "eapol") == 0) {
        out[0] = 0x08;
        out[1] = 0x01;
        addresses(kGoldenAp);
        const u8 snap[] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
        std::memcpy(out + 24, snap, sizeof snap);
        return 131;
    }
    if (std::strcmp(kind, "group") == 0) {
        out[0] = 0x08;
        out[1] = 0x41;
        const u8 everyone[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        addresses(everyone);
        return 64;
    }
    if (std::strcmp(kind, "qos") == 0) {
        out[0] = 0x88;
        out[1] = 0x01;
        addresses(kGoldenAp);
        out[24] = 0x06;
        return 76;
    }
    if (std::strcmp(kind, "deauth") == 0) {
        out[0] = 0xC0;
        addresses(kGoldenAp);
        out[24] = 3;
        return 26;
    }
    return 0;
}

wifi::JoinParams golden_join(const GoldenBss& bss) {
    wifi::JoinParams join{};
    std::memcpy(join.bssid, kGoldenAp, sizeof kGoldenAp);
    join.channel = bss.channel;
    std::memcpy(join.rates, bss.rates, bss.rate_count);
    join.rate_count = bss.rate_count;
    join.protection = bss.protection;
    join.short_slot = bss.short_slot;
    join.short_preamble = bss.short_preamble;
    join.beacon_interval = 100;
    join.aid = 0xC005;
    return join;
}

// iwn_auth: RXON, TX power, the broadcast node and its rates.
void golden_join_commands() {
    for (const GoldenBss& bss : kGoldenBss) {
        const wifi::JoinParams join = golden_join(bss);
        Rxon config{};
        build_rxon_config(kGoldenOwn, 1, config);
        Rxon auth{};
        CHECK(same_hex(&auth, build_rxon_auth(config, join, auth), bss.auth_rxon));
        NodeInfo4965 node{};
        const u8 everyone[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        CHECK(same_hex(&node, build_node(everyone, k4965IdBroadcast, node), bss.broadcast_node));
        LinkQuality linkq{};
        CHECK(same_hex(&linkq,
                       build_link_quality(k4965IdBroadcast, static_cast<u8>(kRidxCck1),
                                          static_cast<u8>(kAntA), linkq),
                       bss.broadcast_linkq));
    }
}

// iwn_run: timing, RXON, TX power, the BSS node and its rates, and the
// initial sensitivity and gains; then the RXON that ends the association.
void golden_associate_commands() {
    for (const GoldenBss& bss : kGoldenBss) {
        const wifi::JoinParams join = golden_join(bss);
        Rxon config{};
        build_rxon_config(kGoldenOwn, 1, config);
        Rxon auth{};
        build_rxon_auth(config, join, auth);

        CmdTiming timing{};
        CHECK(same_hex(&timing, build_timing(join, kGoldenTsf, timing), bss.timing));
        Rxon run{};
        CHECK(same_hex(&run, build_rxon_run(auth, join, run), bss.run_rxon));
        NodeInfo4965 node{};
        CHECK(same_hex(&node, build_node(kGoldenAp, kIdBss, node), bss.bss_node));
        LinkQuality linkq{};
        CHECK(same_hex(&linkq,
                       build_link_quality_bss(kIdBss, bss.rates, bss.rate_count, 0,
                                              static_cast<u8>(kAntA), linkq),
                       bss.run_linkq));
        CHECK(same_hex(&linkq,
                       build_link_quality_bss(kIdBss, bss.rates, bss.rate_count, 99,
                                              static_cast<u8>(kAntA), linkq),
                       bss.top_linkq));
        SensitivityCmd table{};
        CHECK(same_hex(&table, build_sensitivity_initial(table), bss.sensitivity));
        Sensitivity sensitivity(static_cast<u8>(kAntAbc), static_cast<u8>(kAntAb));
        const PhyCalibGain gains = sensitivity.init(table);
        CHECK(same_hex(&table, sizeof table, bss.sensitivity));
        CHECK(same_hex(&gains, sizeof gains, bss.gains));

        Rxon leave{};
        CHECK(same_hex(&leave, build_rxon_leave(run, leave), bss.leave_rxon));
    }
}

// iwn_tx for management, EAPOL, data, group and QoS frames.
void golden_tx_commands() {
    for (const GoldenBss& bss : kGoldenBss) {
        TxRates rates{};
        rates.data_ridx = highest_ridx(bss.rates, bss.rate_count);
        rates.basic_ridx = min_basic_ridx(bss.rates, bss.rate_count);
        rates.protection = bss.protection;
        u16 sched[k4965Ntxqueues * k4965SchedCount]{};
        for (u32 idx = 0; idx < 7; ++idx) {
            const GoldenFrame& golden = bss.frames[idx];
            u8 frame[160];
            const u32 bytes = golden_frame(golden.kind, frame);
            CHECK(bytes != 0);
            TxCmd slot{};
            u32 body = 0;
            const u32 command = build_tx_frame(frame, bytes, rates, 0, static_cast<u8>(idx),
                                               kGoldenSlots + idx * sizeof(TxCmd), slot, body);
            CHECK_EQ(command, golden.command_bytes);
            CHECK_EQ(bytes - body, golden.body_bytes);
            CHECK(same_hex(&slot, command, golden.command));
            update_sched(sched, 0, idx, bytes);
            CHECK_EQ(sched[idx], golden.sched);
        }
    }
}

void bss_rates() {
    const u8 g[] = {0x8B, 0x96, 0x82, 0x84, 0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C};
    CHECK_EQ(highest_ridx(g, sizeof g), static_cast<u8>(11));
    CHECK_EQ(min_basic_ridx(g, sizeof g), static_cast<u8>(kRidxCck1));
    const u8 ofdm_basic[] = {0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C};
    CHECK_EQ(min_basic_ridx(ofdm_basic, sizeof ofdm_basic), static_cast<u8>(kRidxOfdm6));
    // A BSS membership selector and rates the card lacks count for nothing.
    const u8 odd[] = {0xFF, 0x80 | 3, 0x96, 0x16};
    CHECK_EQ(min_basic_ridx(odd, sizeof odd), static_cast<u8>(3));
    CHECK_EQ(highest_ridx(odd, sizeof odd), static_cast<u8>(3));
    CHECK_EQ(highest_ridx(nullptr, 4), static_cast<u8>(kRidxCck1));
    CHECK_EQ(min_basic_ridx(nullptr, 4), static_cast<u8>(kRidxCck1));

    // Each rate once, however often the BSS names it; the rest is CCK1.
    LinkQuality linkq{};
    build_link_quality_bss(kIdBss, odd, sizeof odd, 99, static_cast<u8>(kAntA), linkq);
    CHECK_EQ(linkq.retry[0].plcp, iwn_rates[3].plcp);
    CHECK_EQ(linkq.retry[1].plcp, iwn_rates[3].plcp);
    CHECK_EQ(linkq.retry[1].rflags, linkq.retry[0].rflags);
    CHECK_EQ(linkq.retry[15].plcp, iwn_rates[3].plcp);
    build_link_quality_bss(kIdBss, nullptr, 0, 0, static_cast<u8>(kAntA), linkq);
    CHECK_EQ(linkq.retry[0].plcp, iwn_rates[0].plcp);
}

void tx_frame_refusals() {
    TxRates rates{};
    TxCmd slot{};
    u32 body = 7;
    u8 frame[64]{};
    frame[0] = 0xD4;   // an ACK, a control frame
    CHECK_EQ(build_tx_frame(frame, sizeof frame, rates, 0, 0, 0, slot, body), 0u);
    CHECK_EQ(body, 0u);
    frame[0] = 0x08;
    CHECK_EQ(build_tx_frame(frame, 23, rates, 0, 0, 0, slot, body), 0u);
    CHECK_EQ(build_tx_frame(nullptr, 30, rates, 0, 0, 0, slot, body), 0u);
    // Both DS bits and QoS: a 32-byte header with padding still fits.
    frame[0] = 0x88;
    frame[1] = 0x03;
    CHECK_EQ(build_tx_frame(frame, sizeof frame, rates, 0, 5, 0x1234, slot, body), 4u + 56u + 32u);
    CHECK_EQ(body, 32u);
    CHECK_EQ(slot.idx, static_cast<u8>(5));
    CHECK_EQ(le32(slot.data + 44), static_cast<u32>(0x1234 + 12));
}

void tx_done_layout() {
    u8 buffer[64]{};
    buffer[0] = 1;      // nframes
    buffer[2] = 4;      // rtsfailcnt
    buffer[3] = 9;      // ackfailcnt
    buffer[4] = 0x0D;   // rate
    put32(buffer + 20, 0x00000082);
    RxEvent event{};
    event.type = kTxDone;
    event.data = buffer;
    event.bytes = 24;
    TxDone done{};
    CHECK(parse_tx_done(event, done));
    CHECK_EQ(done.ackfailcnt, static_cast<u8>(9));
    CHECK_EQ(done.rtsfailcnt, static_cast<u8>(4));
    CHECK_EQ(done.rate, static_cast<u8>(0x0D));
    CHECK_EQ(done.status, static_cast<u8>(0x82));
    CHECK(!tx_status_ok(done.status));
    CHECK(std::strcmp(tx_status_name(done.status), "no ack, short limit") == 0);
    CHECK(tx_status_ok(1));
    CHECK(tx_status_ok(2));
    CHECK(std::strcmp(tx_status_name(0x7F), "unknown") == 0);

    for (u32 bytes = 0; bytes < 24; ++bytes) {
        event.bytes = bytes;
        CHECK(!parse_tx_done(event, done));
    }
    event.bytes = 24;
    buffer[0] = 2;
    CHECK(!parse_tx_done(event, done));
    buffer[0] = 0;
    CHECK(!parse_tx_done(event, done));
    event.data = nullptr;
    CHECK(!parse_tx_done(event, done));
}

void beacon_timestamp() {
    u8 beacon[40]{};
    beacon[0] = 0x80;
    std::memcpy(beacon + 10, kBssid, 6);
    std::memcpy(beacon + 16, kBssid, 6);
    for (u32 i = 0; i < 8; ++i) {
        beacon[24 + i] = static_cast<u8>(0x10 + i);
    }
    u64 tsf = 0;
    CHECK(frame_tsf(beacon, sizeof beacon, kBssid, tsf));
    CHECK_EQ(tsf, static_cast<u64>(0x1716151413121110ull));
    beacon[0] = 0x50;
    CHECK(frame_tsf(beacon, 32, kBssid, tsf));
    CHECK(!frame_tsf(beacon, 31, kBssid, tsf));
    CHECK_EQ(tsf, static_cast<u64>(0));
    CHECK(!frame_tsf(beacon, sizeof beacon, kMac, tsf));
    beacon[16] = 0x77;
    CHECK(!frame_tsf(beacon, sizeof beacon, kBssid, tsf));
    beacon[16] = kBssid[0];
    beacon[0] = 0x40;   // a probe request
    CHECK(!frame_tsf(beacon, sizeof beacon, kBssid, tsf));
    CHECK(!frame_tsf(nullptr, sizeof beacon, kBssid, tsf));
}

void eapol_detection() {
    u8 frame[24 + 8 + 99]{};
    frame[0] = 0x08;
    frame[1] = 0x02;
    const u8 snap[] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    std::memcpy(frame + 24, snap, sizeof snap);
    frame[32] = 2;      // version
    frame[33] = 3;      // EAPOL-Key
    frame[37] = 0x00;
    frame[38] = 0x8A;   // key information: pairwise, ACK, version 2
    u16 info = 0;
    CHECK(eapol_key_info(frame, sizeof frame, info));
    CHECK_EQ(info, static_cast<u16>(0x008A));
    CHECK(eapol_key_info(frame, 24 + 8 + 7, info));
    CHECK(!eapol_key_info(frame, 24 + 8 + 6, info));
    CHECK_EQ(info, static_cast<u16>(0));
    frame[33] = 0;      // EAP itself
    CHECK(!eapol_key_info(frame, sizeof frame, info));
    frame[33] = 3;
    frame[1] = 0x42;    // protected
    CHECK(!eapol_key_info(frame, sizeof frame, info));
    frame[1] = 0x02;
    frame[31] = 0x00;   // IPv4
    frame[30] = 0x08;
    CHECK(!eapol_key_info(frame, sizeof frame, info));
    frame[30] = 0x88;
    frame[31] = 0x8E;
    frame[0] = 0x48;    // null data
    CHECK(!eapol_key_info(frame, sizeof frame, info));
    frame[0] = 0xB0;    // authentication
    CHECK(!eapol_key_info(frame, sizeof frame, info));
    CHECK(!eapol_key_info(nullptr, sizeof frame, info));
}

void rxon_run_rates() {
    Rxon base{};
    build_rxon_config(kMac, 1, base);
    wifi::JoinParams join = join_params();
    const u8 b[] = {0x82, 0x84, 0x8B, 0x96};
    std::memcpy(join.rates, b, sizeof b);
    join.rate_count = sizeof b;
    join.short_slot = false;
    Rxon auth{};
    build_rxon_auth(base, join, auth);
    Rxon run{};
    build_rxon_run(auth, join, run);
    CHECK_EQ(run.cck_mask, static_cast<u8>(0x03));
    CHECK_EQ(run.ofdm_mask, static_cast<u8>(0));
    CHECK_EQ(run.flags & kRxonShslot, 0u);
    CHECK((run.flags & kRxonShpreamble) != 0);
    join.rate_count = 0xFF;   // more than the array holds
    build_rxon_run(auth, join, run);
    CHECK_EQ(run.cck_mask, static_cast<u8>(0x03));
    join.five_ghz = true;
    build_rxon_run(auth, join, run);
    CHECK_EQ(run.cck_mask, static_cast<u8>(0));
    CHECK_EQ(run.ofdm_mask, static_cast<u8>(0x15));

    Rxon leave{};
    build_rxon_leave(run, leave);
    CHECK_EQ(leave.associd, static_cast<u16>(0));
    CHECK_EQ(leave.filter, static_cast<u32>(kFilterMulticast));
    CHECK(std::memcmp(leave.bssid, kBssid, sizeof kBssid) == 0);
    CHECK_EQ(leave.chan, run.chan);
}

void sched_and_pointer() {
    u16 sched[k4965Ntxqueues * k4965SchedCount]{};
    update_sched(sched, 2, 10, 100);
    CHECK_EQ(sched[2 * k4965SchedCount + 10], static_cast<u16>(108));
    CHECK_EQ(sched[2 * k4965SchedCount + 10 + kTxRingCount], static_cast<u16>(108));

    update_sched(sched, 0, 70, 100);
    CHECK_EQ(sched[70], static_cast<u16>(108));
    CHECK_EQ(sched[70 + kTxRingCount], static_cast<u16>(0));

    update_sched(sched, 0, 63, 8);
    CHECK_EQ(sched[63 + kTxRingCount], static_cast<u16>(16));

    update_sched(nullptr, 0, 0, 8);
    update_sched(sched, k4965Ntxqueues, 0, 8);
    update_sched(sched, 0, k4965SchedCount, 8);
    CHECK_EQ(sched[0], static_cast<u16>(0));
    CHECK_EQ(sched[kTxRingCount], static_cast<u16>(0));
    CHECK_EQ(sched[k4965SchedCount], static_cast<u16>(0));

    CHECK_EQ(rx_write_pointer(0), static_cast<u32>(56));
    CHECK_EQ(rx_write_pointer(9), static_cast<u32>(8));
    CHECK_EQ(rx_write_pointer(8), static_cast<u32>(0));
}

}

int main() {
    rxon_config_layout();
    rxon_auth_layout();
    rxon_run_layout();
    timing_layout();
    node_layout();
    link_quality_layout();
    scan_layout();
    scan_without_active_channels();
    tx_layout();
    sensitivity_layout();
    temperature_and_power_layout();
    rx_buffer_layout();
    rx_buffer_without_payload();
    rx_done_layout();
    rx_mpdu_layout();
    alive_layout();
    statistics_layout();
    rx_statistics_layout();
    error_log_bounds();
    command_script_order();
    command_script_limits();
    sched_and_pointer();
    golden_join_commands();
    golden_associate_commands();
    golden_tx_commands();
    bss_rates();
    tx_frame_refusals();
    tx_done_layout();
    beacon_timestamp();
    eapol_detection();
    rxon_run_rates();
    return check::finish("test_iwn4965_cmds");
}
