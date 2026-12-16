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
#include "net/iwx_cmds.hpp"

#include <cstddef>
#include <cstring>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

constexpr u8 kMac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kBssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};

constexpr u8 u8v(u32 value) {
    return static_cast<u8>(value);
}

constexpr u16 u16v(u32 value) {
    return static_cast<u16>(value);
}

void put_le16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

void put_le32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
    at[2] = static_cast<u8>(value >> 16);
    at[3] = static_cast<u8>(value >> 24);
}

void frames_commands() {
    u8 slot[sizeof(cmd_header_wide) + 4]{};
    const u8 payload[4] = {1, 2, 3, 4};
    bool narrow = false;
    const u32 total =
        frame_command(slot, kTxAntConfigurationCmd, 0, 7, payload, sizeof payload, narrow);
    CHECK_EQ(total, 12u);
    CHECK(narrow);
    cmd_header_wide header{};
    std::memcpy(&header, slot, sizeof header);
    CHECK_EQ(header.opcode, u8v(0x98));
    CHECK_EQ(header.group_id, kLongGroup);
    CHECK_EQ(header.idx, u8v(7));
    CHECK_EQ(header.qid, u8v(0));
    CHECK_EQ(header.length, u16v(4));
    CHECK_EQ(header.reserved, u8v(0));
    CHECK_EQ(header.version, u8v(0));
    CHECK(std::memcmp(slot + sizeof header, payload, sizeof payload) == 0);

    u8 scan_slot[sizeof(cmd_header_wide) + 4]{};
    const u32 scan_total = frame_command(scan_slot, wide_id(kLongGroup, kScanCfgCmd), 0, 1,
                                         payload, sizeof payload, narrow);
    CHECK_EQ(scan_total, 12u);
    CHECK(!narrow);
    std::memcpy(&header, scan_slot, sizeof header);
    CHECK_EQ(header.opcode, u8v(0x0c));
    CHECK_EQ(header.group_id, kLongGroup);
    CHECK_EQ(header.idx, u8v(1));

    frame_command(scan_slot, versioned_id(kDataPathGroup, kRlcConfigCmd, 2), 0, 2,
                  payload, sizeof payload, narrow);
    std::memcpy(&header, scan_slot, sizeof header);
    CHECK_EQ(header.group_id, kDataPathGroup);
    CHECK_EQ(header.version, u8v(2));
}

void splits_command_tbs() {
    u8 payload[320]{};
    for (u32 i = 0; i < sizeof payload; ++i) {
        payload[i] = static_cast<u8>(i);
    }
    const u32 sizes[] = {4, 12, 13, 320};
    const u32 totals[] = {12, 20, 21, 328};
    for (u32 i = 0; i < 4; ++i) {
        u8 slot[sizeof(cmd_header_wide) + sizeof payload]{};
        bool narrow = false;
        const u32 total = frame_command(slot, wide_id(kLongGroup, kScanCfgCmd), 0, 0,
                                        payload, sizes[i], narrow);
        CHECK_EQ(total, totals[i]);
        tfh_tfd tfd{};
        command_tbs(tfd, 0x10000000ull, total);
        const u32 first = total < kFirstTbSize ? total : kFirstTbSize;
        CHECK_EQ(tfd.tbs[0].tb_len, u16v(first));
        CHECK_EQ(tfd.tbs[0].addr, 0x10000000ull);
        if (total > kFirstTbSize) {
            CHECK_EQ(tfd.num_tbs, u16v(2));
            CHECK_EQ(tfd.tbs[1].tb_len, u16v(total - kFirstTbSize));
            CHECK_EQ(tfd.tbs[1].addr, 0x10000000ull + kFirstTbSize);
        } else {
            CHECK_EQ(tfd.num_tbs, u16v(1));
        }
    }
}

void scripts_commands() {
    CommandScript script;
    CHECK_EQ(script.count(), 0u);
    CHECK(script.front() == nullptr);
    u8 payload[4] = {0xaa, 0xbb, 0xcc, 0xdd};
    for (u32 i = 0; i < kCommandScriptCapacity; ++i) {
        CHECK(script.push(wide_id(kLongGroup, kScanCfgCmd), payload, sizeof payload));
    }
    CHECK_EQ(script.count(), kCommandScriptCapacity);
    CHECK(!script.push(wide_id(kLongGroup, kScanCfgCmd), payload, sizeof payload));
    CHECK(script.front() != nullptr);
    CHECK_EQ(script.front()->wide_id, wide_id(kLongGroup, kScanCfgCmd));
    CHECK_EQ(script.front()->bytes, 4u);
    CHECK(!script.front()->large);
    CHECK(std::memcmp(script.front()->payload, payload, sizeof payload) == 0);
    script.pop();
    CHECK_EQ(script.count(), kCommandScriptCapacity - 1);
    script.clear();
    CHECK_EQ(script.count(), 0u);
    CHECK(script.front() == nullptr);
    CHECK(script.push_large(wide_id(kLongGroup, kScanReqUmac), 1940));
    CHECK(script.front() != nullptr);
    CHECK(script.front()->large);
    CHECK_EQ(script.front()->bytes, 1940u);
    CHECK(!script.push(wide_id(kLongGroup, kScanCfgCmd), payload, 321));
}

void builds_bring_up_commands() {
    init_extended_cfg_cmd init{};
    CHECK_EQ(init_extended_cfg(init), 4u);
    CHECK_EQ(init.init_flags, kInitNvm);

    nvm_access_complete_cmd complete{};
    CHECK_EQ(nvm_access_complete(complete), 4u);
    CHECK_EQ(complete.reserved, 0u);

    struct nvm_get_info get_info{};
    CHECK_EQ(nvm_get_info(get_info), 4u);
    CHECK_EQ(get_info.reserved, 0u);

    tx_ant_cfg_cmd ant{};
    CHECK_EQ(tx_ant_config(3, ant), 4u);
    CHECK_EQ(ant.valid, 3u);

    bt_coex_cmd bt{};
    CHECK_EQ(bt_config(bt), 8u);
    CHECK_EQ(bt.mode, kBtCoexWifi);
    CHECK_EQ(bt.enabled_modules, 0u);

    soc_configuration_cmd soc{};
    CHECK_EQ(soc_configuration(soc), 8u);
    CHECK_EQ(soc.flags, kSocConfigCmdFlagsDiscrete);
    CHECK_EQ(soc.latency, 0u);
    const u8* soc_bytes = reinterpret_cast<const u8*>(&soc);
    CHECK_EQ(soc_bytes[0], u8v(1));
    for (u32 i = 1; i < sizeof soc; ++i) {
        CHECK_EQ(soc_bytes[i], u8v(0));
    }

    ltr_config_cmd ltr{};
    CHECK_EQ(ltr_config(ltr), 32u);
    CHECK_EQ(ltr.flags, kLtrCfgFlagFeatureEnable);
    CHECK_EQ(ltr.static_long, 0u);
    CHECK_EQ(ltr.static_short, 0u);
    CHECK_EQ(ltr.ltr_short_idle_timeout, 0u);

    temp_report_ths_cmd temp{};
    CHECK_EQ(temp_report_ths(temp), 20u);
    CHECK_EQ(temp.num_temps, 0u);
    const u8* temp_bytes = reinterpret_cast<const u8*>(&temp);
    for (u32 i = 0; i < sizeof temp; ++i) {
        CHECK_EQ(temp_bytes[i], u8v(0));
    }

    device_power_cmd power{};
    CHECK_EQ(device_power(power), 4u);
    const u8* power_bytes = reinterpret_cast<const u8*>(&power);
    for (u32 i = 0; i < sizeof power; ++i) {
        CHECK_EQ(power_bytes[i], u8v(0));
    }

    mcc_update_cmd mcc{};
    const char country[2] = {'Z', 'Z'};
    CHECK_EQ(mcc_update(country, mcc), 28u);
    CHECK_EQ(mcc.mcc, u16v(0x5a5a));
    CHECK_EQ(mcc.source_id, u8v(kMccSourceGetCurrent));
    const u8* mcc_bytes = reinterpret_cast<const u8*>(&mcc);
    CHECK_EQ(mcc_bytes[0], u8v(0x5a));
    CHECK_EQ(mcc_bytes[1], u8v(0x5a));
    CHECK_EQ(mcc_bytes[2], u8v(0x10));
    for (u32 i = 3; i < sizeof mcc; ++i) {
        CHECK_EQ(mcc_bytes[i], u8v(0));
    }

    scan_config scan{};
    CHECK_EQ(scan_config_reduced(kMac, 3, 3, scan), 12u);
    CHECK_EQ(scan.tx_chains, 3u);
    CHECK_EQ(scan.rx_chains, 3u);
    CHECK_EQ(scan.bcast_sta_id, u8v(0));
    CHECK_EQ(scan.reserved, u8v(0));
    CHECK_EQ(scan_config_reduced(nullptr, 3, 3, scan), 0u);

    beacon_filter_cmd filter{};
    CHECK_EQ(beacon_filter_disabled(filter), 60u);
    const u8* filter_bytes = reinterpret_cast<const u8*>(&filter);
    for (u32 i = 0; i < sizeof filter; ++i) {
        CHECK_EQ(filter_bytes[i], u8v(0));
    }
}

void parses_alive() {
    alive_resp_v6 reply{};
    reply.status = kAliveStatusOk;
    reply.lmac_data[0].dbg_ptrs.error_event_table_ptr = 0x11112222;
    reply.lmac_data[1].dbg_ptrs.error_event_table_ptr = 0x33334444;
    reply.umac_data.dbg_ptrs.error_info_addr = 0x55556666;
    reply.sku_id.data[0] = 0x10101010;
    reply.sku_id.data[1] = 0x20202020;
    reply.sku_id.data[2] = 0x30303030;
    AliveInfo info{};
    CHECK(parse_alive(reinterpret_cast<const u8*>(&reply), sizeof reply, info));
    CHECK_EQ(info.status, kAliveStatusOk);
    CHECK_EQ(info.lmac_error_table[0], 0x11112222u);
    CHECK_EQ(info.lmac_error_table[1], 0x33334444u);
    CHECK_EQ(info.umac_error_table, 0x55556666u);
    CHECK_EQ(info.sku_id[0], 0x10101010u);
    CHECK_EQ(info.sku_id[1], 0x20202020u);
    CHECK_EQ(info.sku_id[2], 0x30303030u);
    CHECK(!parse_alive(reinterpret_cast<const u8*>(&reply), sizeof reply - 1, info));
}

void parses_nvm_information() {
    nvm_get_info_rsp rsp{};
    rsp.mac_sku.mac_sku_flags = kNvmMacSkuFlagsBand24Enabled;
    rsp.phy_sku.tx_chains = 3;
    rsp.phy_sku.rx_chains = 3;
    rsp.regulatory.lar_enabled = 1;
    const u32 valid_active = kNvmChannelValid | kNvmChannelActive;
    rsp.regulatory.channel_profile[0] = valid_active;
    rsp.regulatory.channel_profile[5] = valid_active;
    rsp.regulatory.channel_profile[10] = valid_active;
    rsp.regulatory.channel_profile[14] = valid_active;
    rsp.regulatory.channel_profile[18] = valid_active | kNvmChannelRadar;

    NvmInfo nvm{};
    CHECK(parse_nvm_info(reinterpret_cast<const u8*>(&rsp), sizeof rsp, nvm));
    CHECK(nvm.band_24);
    CHECK(!nvm.band_52);
    CHECK_EQ(nvm.valid_tx_ant, u8v(3));
    CHECK_EQ(nvm.valid_rx_ant, u8v(3));
    CHECK(nvm.lar_enabled);
    CHECK_EQ(nvm.channels[0].number, u8v(1));
    CHECK(!nvm.channels[0].five_ghz);
    CHECK_EQ(nvm.channels[14].number, u8v(36));
    CHECK(nvm.channels[14].five_ghz);
    CHECK_EQ(nvm.channels[18].number, u8v(52));
    CHECK(nvm.channels[18].radar);

    RadioChannel allowed[kMaxChannels]{};
    CHECK_EQ(allowed_channels(nvm, allowed), 3u);
    CHECK_EQ(allowed[0].number, u8v(1));
    CHECK_EQ(allowed[1].number, u8v(6));
    CHECK_EQ(allowed[2].number, u8v(11));
    CHECK(!allowed[0].five_ghz);
    CHECK(allowed[0].active);

    rsp.mac_sku.mac_sku_flags =
        kNvmMacSkuFlagsBand24Enabled | kNvmMacSkuFlagsBand52Enabled;
    CHECK(parse_nvm_info(reinterpret_cast<const u8*>(&rsp), sizeof rsp, nvm));
    CHECK(nvm.band_52);
    CHECK_EQ(allowed_channels(nvm, allowed), 5u);
    CHECK_EQ(allowed[3].number, u8v(36));
    CHECK(allowed[3].five_ghz);
    CHECK_EQ(allowed[4].number, u8v(52));
    CHECK(allowed[4].radar);

    CHECK(!parse_nvm_info(reinterpret_cast<const u8*>(&rsp), sizeof rsp - 1, nvm));
}

void parses_mcc_responses() {
    u8 buffer[sizeof(mcc_update_resp_v4) + 2 * sizeof(u32)]{};
    put_le32(buffer + offsetof(mcc_update_resp_v4, status), 0x1234);
    put_le16(buffer + offsetof(mcc_update_resp_v4, mcc), 0x5a5a);
    put_le32(buffer + offsetof(mcc_update_resp_v4, n_channels), 2);
    McNote note{};
    CHECK(parse_mcc_response(buffer, sizeof buffer, note));
    CHECK_EQ(note.status, 0x1234u);
    CHECK_EQ(note.mcc, u16v(0x5a5a));
    CHECK_EQ(note.n_channels, 2u);

    // The reply's flags replace the NVM's: the first channel is now barred.
    NvmInfo nvm{};
    nvm.channels[0].valid = true;
    put_le32(buffer + sizeof(mcc_update_resp_v4) + sizeof(u32),
             kNvmChannelValid);
    CHECK(apply_mcc_response(buffer, sizeof buffer, nvm));
    CHECK(!nvm.channels[0].valid);
    CHECK(nvm.channels[1].valid);

    put_le32(buffer + offsetof(mcc_update_resp_v4, n_channels), 3);
    CHECK(!parse_mcc_response(buffer, sizeof buffer, note));
    CHECK(!parse_mcc_response(buffer, sizeof(mcc_update_resp_v4) - 1, note));
}

void flips_and_checks_mac_addresses() {
    u8 out[6]{};
    CHECK(mac_from_csr(0x52540012, 0x3456, 0, 0, out));
    CHECK_EQ(out[0], u8v(0x52));
    CHECK_EQ(out[1], u8v(0x54));
    CHECK_EQ(out[2], u8v(0x00));
    CHECK_EQ(out[3], u8v(0x12));
    CHECK_EQ(out[4], u8v(0x34));
    CHECK_EQ(out[5], u8v(0x56));

    CHECK(mac_from_csr(0, 0, 0x52540012, 0x3456, out));
    CHECK_EQ(out[5], u8v(0x56));
    CHECK(!mac_from_csr(0, 0, 0, 0, out));

    CHECK(!mac_from_csr(0x02ccAaff, 0xee00, 0, 0, out));
    CHECK(!mac_from_csr(0x01005e00, 0x0001, 0, 0, out));
}

void checks_legacy_rates() {
    CHECK_EQ(fw_cck_index(2), u8v(0));
    CHECK_EQ(fw_cck_index(4), u8v(1));
    CHECK_EQ(fw_cck_index(11), u8v(2));
    CHECK_EQ(fw_cck_index(22), u8v(3));
    CHECK_EQ(fw_cck_index(0x82), u8v(0));
    CHECK_EQ(fw_cck_index(12), u8v(0xff));
    CHECK_EQ(fw_ofdm_index(12), u8v(0));
    CHECK_EQ(fw_ofdm_index(18), u8v(1));
    CHECK_EQ(fw_ofdm_index(24), u8v(2));
    CHECK_EQ(fw_ofdm_index(36), u8v(3));
    CHECK_EQ(fw_ofdm_index(48), u8v(4));
    CHECK_EQ(fw_ofdm_index(72), u8v(5));
    CHECK_EQ(fw_ofdm_index(96), u8v(6));
    CHECK_EQ(fw_ofdm_index(108), u8v(7));
    CHECK_EQ(fw_ofdm_index(2), u8v(0xff));

    const u8 rates[] = {2, 99, 12};
    CHECK_EQ(tlc_rate_bitmap(rates, 3, false), static_cast<u16>((1u << 0) | (1u << 4)));
    const u8 mixed[] = {2, 12};
    CHECK_EQ(tlc_rate_bitmap(mixed, 2, true), static_cast<u16>(1u << 4));
}

StaParams base_params() {
    StaParams params{};
    std::memcpy(params.mac, kMac, sizeof params.mac);
    std::memcpy(params.bssid, kBssid, sizeof params.bssid);
    params.beacon_interval = 100;
    params.aid = 0x1234;
    params.dtim_period = 3;
    params.dtim_count = 2;
    params.beacon_tsf = 0x1122334455667788ull;
    params.beacon_gp2 = 0x99aabbccu;
    return params;
}

void builds_station_builders() {
    StaParams params = base_params();
    params.channel = 6;
    params.five_ghz = false;
    phy_context_cmd_uhb phy{};
    CHECK_EQ(phy_context(params, kFwCtxtActionAdd, phy), 32u);
    CHECK_EQ(phy.ci.band, u8v(kPhyBand24));
    CHECK_EQ(phy.ci.channel, 6u);
    CHECK_EQ(phy.ci.width, u8v(kPhyVhtChannelMode20));
    CHECK_EQ(phy.action, kFwCtxtActionAdd);
    CHECK_EQ(phy.lmac_id, kLmac24gIndex);

    params.channel = 36;
    params.five_ghz = true;
    CHECK_EQ(phy_context(params, kFwCtxtActionModify, phy), 32u);
    CHECK_EQ(phy.ci.band, u8v(kPhyBand5));
    CHECK_EQ(phy.ci.channel, 36u);
    CHECK_EQ(phy.ci.width, u8v(kPhyVhtChannelMode20));

    rlc_config_cmd rlc{};
    CHECK_EQ(rlc_config(params, rlc), 32u);
    CHECK_EQ(rlc.phy_id, 0u);
    CHECK((rlc.rlc.rx_chain_info & (1u << kPhyRxChainCntPos)) != 0);

    mac_ctx_cmd mac{};
    CHECK_EQ(mac_context(params, kFwCtxtActionAdd, false, mac), 148u);
    CHECK_EQ(mac.action, kFwCtxtActionAdd);
    // Best effort and voice in their transmit queues.
    CHECK_EQ(mac.ac[kGen2EdcaTxFifoBe].cw_max, 1023u);
    CHECK_EQ(mac.ac[kGen2EdcaTxFifoVo].cw_min, 3u);
    CHECK_EQ(mac.ac[kGen2EdcaTxFifoVo].edca_txop, 1504u);
    CHECK((mac.filter_flags & kMacFilterInBeacon) != 0);
    CHECK((mac.filter_flags & kMacFilterAcceptGrp) != 0);
    CHECK_EQ(mac.mac_type, kFwMacTypeBssSta);
    CHECK_EQ(mac.sta.is_assoc, 0u);
    CHECK(std::memcmp(mac.node_addr, kMac, sizeof mac.node_addr) == 0);
    CHECK(std::memcmp(mac.bssid_addr, kBssid, sizeof mac.bssid_addr) == 0);

    CHECK_EQ(mac_context(params, kFwCtxtActionModify, true, mac), 148u);
    CHECK_EQ(mac.filter_flags & kMacFilterInBeacon, 0u);
    CHECK_EQ(mac.sta.is_assoc, 1u);
    CHECK_EQ(mac.sta.assoc_id, 0x1234u);
    CHECK_EQ(mac.sta.bi, 100u);
    CHECK_EQ(mac.sta.dtim_interval, 300u);
    CHECK_EQ(mac.sta.listen_interval, 10u);
    const u32 dtim_offset = 2u * 100u * 1024u;
    CHECK_EQ(mac.sta.dtim_time, params.beacon_gp2 + dtim_offset);
    CHECK_EQ(mac.sta.dtim_tsf, params.beacon_tsf + dtim_offset);
    CHECK_EQ(mac.sta.assoc_beacon_arrive_time, params.beacon_gp2);

    CHECK_EQ(mac_context(params, kFwCtxtActionRemove, false, mac), 148u);
    CHECK_EQ(mac.action, kFwCtxtActionRemove);
    CHECK_EQ(mac.mac_type, 0u);

    binding_cmd binding_cmd_out{};
    CHECK_EQ(binding(params, kFwCtxtActionAdd, binding_cmd_out), 28u);
    CHECK_EQ(binding_cmd_out.action, kFwCtxtActionAdd);
    CHECK_EQ(binding_cmd_out.macs[0], 0u);
    CHECK_EQ(binding_cmd_out.macs[1], kFwCtxtInvalid);
    CHECK_EQ(binding_cmd_out.lmac_id, kLmac24gIndex);

    add_sta_cmd sta{};
    CHECK_EQ(add_sta(params, false, sta), 48u);
    CHECK_EQ(sta.sta_id, kStationId);
    CHECK_EQ(sta.station_type, u8v(kStaLink));
    CHECK_EQ(sta.add_modify, u8v(0));
    CHECK_EQ(sta.station_flags_msk, kStaFlgFatEnMsk | kStaFlgMimoEnMsk);
    CHECK(std::memcmp(sta.addr, params.bssid, sizeof sta.addr) == 0);
    CHECK_EQ(add_sta(params, true, sta), 48u);
    CHECK_EQ(sta.add_modify, u8v(kStaModeModify));
    CHECK_EQ(sta.assoc_id, u16v(0x1234));
    for (u32 i = 0; i < sizeof sta.addr; ++i) {
        CHECK_EQ(sta.addr[i], u8v(0));
    }

    scd_queue_cfg_cmd queue{};
    CHECK_EQ(queue_config(true, kDqaMgmtQueue, kMgmtTid, kTxRingCount, 0x20000000ull,
                          0x20010000ull, queue),
             36u);
    CHECK_EQ(queue.operation, kScdQueueAdd);
    CHECK_EQ(queue.u.add.sta_mask, 1u);
    CHECK_EQ(queue.u.add.tid, u8v(kMgmtTid));
    CHECK_EQ(queue.u.add.cb_size, tfd_queue_cb_size(kTxRingCount));
    CHECK_EQ(queue.u.add.tfdq_dram_addr, 0x20000000ull);
    CHECK_EQ(queue.u.add.bc_dram_addr, 0x20010000ull);
    CHECK_EQ(queue_config(false, kDqaMgmtQueue, kMgmtTid, kTxRingCount, 0, 0, queue), 36u);
    CHECK_EQ(queue.operation, kScdQueueRemove);
    CHECK_EQ(queue.u.remove.sta_mask, 1u);
    CHECK_EQ(queue.u.remove.tid, kMgmtTid);
    CHECK_EQ(queue_config(true, kDqaCmdQueue, kMgmtTid, kTxRingCount, 0, 0, queue), 0u);

    CHECK_EQ(session_duration_tu(100), 900u);
    CHECK_EQ(session_duration_tu(0), 900u);
    session_prot_cmd session{};
    CHECK_EQ(session_protection(true, session_duration_tu(100), session), 24u);
    CHECK_EQ(session.action, kFwCtxtActionAdd);
    CHECK_EQ(session.conf_id, kSessionProtectConfAssoc);
    CHECK_EQ(session.duration_tu, 900u);
    CHECK_EQ(session_protection(false, 900, session), 24u);
    CHECK_EQ(session.action, kFwCtxtActionRemove);
    CHECK_EQ(session.duration_tu, 0u);

    sf_cfg_cmd sf{};
    CHECK_EQ(sf_config(true, sf), 92u);
    CHECK_EQ(sf.state, kSfFullOn);
    CHECK_EQ(sf.watermark[kSfLongDelayOn], kSfWMarkScan);
    CHECK_EQ(sf.watermark[kSfFullOn], kSfWMarkLegacy);
    CHECK_EQ(sf.long_delay_timeouts[0][0], kSfLongDelayAgingTimer);
    CHECK_EQ(sf.full_on_timeouts[0][0], kSfSingleUnicastAgingTimer);
    CHECK_EQ(sf.full_on_timeouts[0][1], kSfSingleUnicastIdleTimer);
    CHECK_EQ(sf.full_on_timeouts[2][0], kSfMcastAgingTimer);
    CHECK_EQ(sf_config(false, sf), 92u);
    CHECK_EQ(sf.state, kSfInitOff);
    CHECK_EQ(sf.watermark[kSfFullOn], kSfWMarkMimo2);
    CHECK_EQ(sf.full_on_timeouts[0][0], kSfSingleUnicastAgingTimerDef);

    mcast_filter_cmd mcast{};
    CHECK_EQ(mcast_pass_all(params, mcast), 12u);
    CHECK_EQ(mcast.filter_own, u8v(1));
    CHECK_EQ(mcast.pass_all, u8v(1));
    CHECK_EQ(mcast.count, u8v(0));
    CHECK(std::memcmp(mcast.bssid, kBssid, sizeof mcast.bssid) == 0);

    mac_power_cmd power{};
    CHECK_EQ(mac_power_cam(params, power), 40u);
    CHECK_EQ(power.id_and_color, 0u);
    CHECK_EQ(power.flags, u16v(0));
    CHECK_EQ(power.keep_alive_seconds, u16v(25));

    tlc_config_cmd_v4 tlc{};
    params.five_ghz = false;
    const u8 rates24[] = {2, 4, 11, 22, 12, 24, 48, 108};
    std::memcpy(params.rates, rates24, sizeof rates24);
    params.rate_count = sizeof rates24;
    CHECK_EQ(tlc_non_ht(params, tlc), 28u);
    CHECK_EQ(tlc.sta_id, kStationId);
    CHECK_EQ(tlc.max_ch_width, u8v(kTlcMngChWidth20mhz));
    CHECK_EQ(tlc.mode, u8v(kTlcMngModeNonHt));
    CHECK_EQ(tlc.chains, u8v(kTlcMngChainAMsk));
    CHECK_EQ(tlc.max_mpdu_len, u16v(2346));
    CHECK_EQ(tlc.non_ht_rates, static_cast<u16>(0x095fu));

    params.five_ghz = true;
    const u8 rates5[] = {12, 18, 24, 36, 48, 72, 96, 108};
    std::memcpy(params.rates, rates5, sizeof rates5);
    params.rate_count = sizeof rates5;
    CHECK_EQ(tlc_non_ht(params, tlc), 28u);
    CHECK_EQ(tlc.non_ht_rates, static_cast<u16>(0x0ff0u));
    CHECK_EQ(tlc.non_ht_rates & 0x000fu, 0u);

    tx_path_flush_cmd flush{};
    CHECK_EQ(flush_sta(flush), 8u);
    CHECK_EQ(flush.sta_id, static_cast<u32>(kStationId));
    CHECK_EQ(flush.tid_mask, u16v(0xffff));

    rm_sta_cmd remove{};
    CHECK_EQ(remove_sta(remove), 4u);
    CHECK_EQ(remove.sta_id, kStationId);

    statistics_cmd stats{};
    CHECK_EQ(statistics_clear(stats), 4u);
    CHECK_EQ(stats.flags, kStatisticsFlgClear);
}

void finds_beacon_timing() {
    u8 frame[64]{};
    frame[36] = 0;
    frame[37] = 2;
    frame[38] = 'a';
    frame[39] = 'b';
    frame[40] = 5;
    frame[41] = 4;
    frame[42] = 2;
    frame[43] = 3;
    u8 count = 0;
    u8 period = 0;
    CHECK(beacon_timing(frame, 46, count, period));
    CHECK_EQ(count, u8v(2));
    CHECK_EQ(period, u8v(3));

    frame[36] = 0;
    frame[37] = 2;
    frame[38] = 'a';
    frame[39] = 'b';
    CHECK(!beacon_timing(frame, 40, count, period));

    frame[36] = 5;
    frame[37] = 10;
    frame[38] = 2;
    frame[39] = 3;
    CHECK(!beacon_timing(frame, 40, count, period));
    CHECK(!beacon_timing(frame, 35, count, period));
}

}

int main() {
    frames_commands();
    splits_command_tbs();
    scripts_commands();
    builds_bring_up_commands();
    parses_alive();
    parses_nvm_information();
    parses_mcc_responses();
    flips_and_checks_mac_addresses();
    checks_legacy_rates();
    builds_station_builders();
    finds_beacon_timing();
    return check::finish("test_iwx_cmds");
}
