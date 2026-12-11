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
    alignas(8) u8 buffer[64]{};
    put32(buffer, 12);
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

    put32(buffer, 13);
    CHECK(!parse_rx_buffer(buffer, 20, event));

    put32(buffer, 0xFFFF);
    CHECK(!parse_rx_buffer(buffer, 64, event));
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
    put32(data + 71, kRxNoCrcErr);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    put32(data + 71, kRxNoOvflErr);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    put32(data + 71, 0);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
    put32(data + 71, kRxNoerror);

    put16(data + 56, 12);
    CHECK(!parse_rx_done(event, frame, frame_bytes, stat));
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
    put32(data + 10, kRxNoerror);
    put16(data, 0xFFFF);
    CHECK(!parse_rx_mpdu(event, frame, frame_bytes));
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
    rx_done_layout();
    rx_mpdu_layout();
    alive_layout();
    statistics_layout();
    error_log_bounds();
    command_script_order();
    command_script_limits();
    sched_and_pointer();
    return check::finish("test_iwn4965_cmds");
}
