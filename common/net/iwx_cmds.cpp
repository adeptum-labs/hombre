/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC AND BSD-3-Clause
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

/*
 * Ported from OpenBSD sys/dev/pci/if_iwx.c 1.230, if_iwxreg.h 1.75 and
 * if_iwxvar.h 1.50.
 *
 * Copyright (c) 2014, 2016 genua gmbh <info@genua.de>
 *   Author: Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2014 Fixup Software Ltd.
 * Copyright (c) 2017, 2019, 2020 Stefan Sperling <stsp@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * Based on BSD-licensed source modules in the Linux iwlwifi driver,
 * which were used as the reference documentation for this implementation.
 *
 ******************************************************************************
 *
 * This file is provided under a dual BSD/GPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 *
 * GPL LICENSE SUMMARY
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of version 2 of the GNU General Public License as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * BSD LICENSE
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *  * Neither the name Intel Corporation nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *****************************************************************************
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "iwx_cmds.hpp"

#include <cstddef>
#include <cstring>

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwx;

constexpr u32 kTuUs = 1024;
constexpr u32 kMaxMpduLen = 2346;
constexpr u32 kKeepAliveMsec = 25 * 1000;
constexpr u32 kAidMask = 0x3fff;
constexpr u8 kNoRateIndex = 0xff;

constexpr u8 kCckRateValues[] = {2, 4, 11, 22};
constexpr u8 kOfdmRateValues[] = {12, 18, 24, 36, 48, 72, 96, 108};
constexpr u8 kLegacyRateValues[] = {2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108};

constexpr u8 kNvm5ghzChannels[] = {
    36,  40,  44,  48,  52,  56,  60,  64,  68,  72,  76,  80,  84,  88,
    92,  96,  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165, 169, 173, 177, 181,
};
constexpr u32 kMappedChannels = 14 + sizeof(kNvm5ghzChannels) / sizeof(u8);

constexpr u8 kReservedMac[6] = {0x02, 0xcc, 0xaa, 0xff, 0xee, 0x00};
constexpr u32 kOfdmIndexes[] = {4, 5, 6, 8, 9, 11, 13, 15};

constexpr u32 kSfDefaultTimeouts[5][2] = {
    {kSfSingleUnicastAgingTimerDef, kSfSingleUnicastIdleTimerDef},
    {kSfAggUnicastAgingTimerDef, kSfAggUnicastIdleTimerDef},
    {kSfMcastAgingTimerDef, kSfMcastIdleTimerDef},
    {kSfBaAgingTimerDef, kSfBaIdleTimerDef},
    {kSfTxReAgingTimerDef, kSfTxReIdleTimerDef},
};
constexpr u32 kSfFullTimeouts[5][2] = {
    {kSfSingleUnicastAgingTimer, kSfSingleUnicastIdleTimer},
    {kSfAggUnicastAgingTimer, kSfAggUnicastIdleTimer},
    {kSfMcastAgingTimer, kSfMcastIdleTimer},
    {kSfBaAgingTimer, kSfBaIdleTimer},
    {kSfTxReAgingTimer, kSfTxReIdleTimer},
};

u16 le16(const u8* at) {
    return static_cast<u16>(at[0] | (at[1] << 8));
}

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

bool basic_at(const StaParams& params, u32 i) {
    if (i >= static_cast<u32>(params.rate_count) || i >= 16) {
        return false;
    }
    return ((params.basic_rates >> i) & 1u) != 0 || (params.rates[i] & 0x80) != 0;
}

bool has_basic_rate(const StaParams& params, u8 value) {
    const u32 count = params.rate_count < 16 ? params.rate_count : 16;
    for (u32 i = 0; i < count; ++i) {
        if ((params.rates[i] & 0x7f) == value && basic_at(params, i)) {
            return true;
        }
    }
    return false;
}

void ack_rates(const StaParams& params, u32& cck, u32& ofdm) {
    cck = 0;
    ofdm = 0;
    int lowest_cck = -1;
    int lowest_ofdm = -1;
    if (!params.five_ghz) {
        for (u32 i = 0; i < 4; ++i) {
            if (!has_basic_rate(params, kCckRateValues[i])) {
                continue;
            }
            cck |= 1u << i;
            if (lowest_cck == -1 || lowest_cck > static_cast<int>(i)) {
                lowest_cck = static_cast<int>(i);
            }
        }
    }
    for (u32 i = 0; i < 8; ++i) {
        if (!has_basic_rate(params, kOfdmRateValues[i])) {
            continue;
        }
        const u32 index = kOfdmIndexes[i];
        ofdm |= 1u << (index - 4);
        if (lowest_ofdm == -1 || lowest_ofdm > static_cast<int>(index)) {
            lowest_ofdm = static_cast<int>(index);
        }
    }
    if (9 < lowest_ofdm) {
        ofdm |= 1u << (9 - 4);
    }
    if (6 < lowest_ofdm) {
        ofdm |= 1u << (6 - 4);
    }
    ofdm |= 1u << 0;
    if (3 < lowest_cck) {
        cck |= 1u << 3;
    }
    if (2 < lowest_cck) {
        cck |= 1u << 2;
    }
    if (1 < lowest_cck) {
        cck |= 1u << 1;
    }
    cck |= 1u << 0;
}

bool valid_mac(const u8 addr[6]) {
    bool all_zero = true;
    bool all_ff = true;
    bool reserved = true;
    for (u32 i = 0; i < 6; ++i) {
        all_zero = all_zero && addr[i] == 0;
        all_ff = all_ff && addr[i] == 0xff;
        reserved = reserved && addr[i] == kReservedMac[i];
    }
    return !all_zero && !all_ff && !reserved && (addr[0] & 1u) == 0;
}

void flip_mac(u32 word0, u32 word1, u8 out[6]) {
    out[0] = static_cast<u8>(word0 >> 24);
    out[1] = static_cast<u8>(word0 >> 16);
    out[2] = static_cast<u8>(word0 >> 8);
    out[3] = static_cast<u8>(word0);
    out[4] = static_cast<u8>(word1 >> 8);
    out[5] = static_cast<u8>(word1);
}

struct EdcaDefault {
    u32 fifo;
    u8 ecw_min;
    u8 ecw_max;
    u8 aifsn;
    u16 txop;   // in units of 32 us
};

// The 802.11 defaults of best effort, background, video and voice for an
// OFDM PHY.
constexpr EdcaDefault kEdcaDefaults[] = {
    {kGen2EdcaTxFifoBe, 4, 10, 3, 0},
    {kGen2EdcaTxFifoBk, 4, 10, 7, 0},
    {kGen2EdcaTxFifoVi, 3, 4, 2, 94},
    {kGen2EdcaTxFifoVo, 2, 3, 2, 47},
};

void fill_edca(mac_ctx_cmd& out) {
    for (const EdcaDefault& defaults : kEdcaDefaults) {
        ac_qos& queue = out.ac[defaults.fifo];
        queue.cw_min = static_cast<u16>((1u << defaults.ecw_min) - 1);
        queue.cw_max = static_cast<u16>((1u << defaults.ecw_max) - 1);
        queue.aifsn = defaults.aifsn;
        queue.fifos_mask = static_cast<u8>(1u << defaults.fifo);
        queue.edca_txop = static_cast<u16>(defaults.txop * 32);
    }
}

void fill_probe_params(const StaParams& params, mac_ctx_cmd& out, bool assoc) {
    out.node_addr[0] = params.mac[0];
    out.node_addr[1] = params.mac[1];
    out.node_addr[2] = params.mac[2];
    out.node_addr[3] = params.mac[3];
    out.node_addr[4] = params.mac[4];
    out.node_addr[5] = params.mac[5];
    out.bssid_addr[0] = params.bssid[0];
    out.bssid_addr[1] = params.bssid[1];
    out.bssid_addr[2] = params.bssid[2];
    out.bssid_addr[3] = params.bssid[3];
    out.bssid_addr[4] = params.bssid[4];
    out.bssid_addr[5] = params.bssid[5];
    u32 cck = 0;
    u32 ofdm = 0;
    ack_rates(params, cck, ofdm);
    out.cck_rates = cck & 0xffu;
    out.ofdm_rates = ofdm & 0xffu;
    out.cck_short_preamble = params.short_preamble ? kMacFlgShortPreamble : 0;
    out.short_slot = params.short_slot ? kMacFlgShortSlot : 0;
    out.protection_flags = params.protection ? kMacProtFlgTggProtect : 0;
    fill_edca(out);
    out.filter_flags = kMacFilterAcceptGrp;
    if (!assoc || params.aid == 0 || params.dtim_period == 0) {
        out.filter_flags |= kMacFilterInBeacon;
    }
    out.sta.is_assoc = assoc ? 1u : 0u;
    const u32 dtim_offset = params.dtim_count * params.beacon_interval * kTuUs;
    if (assoc) {
        out.sta.dtim_time = params.beacon_gp2 + dtim_offset;
        out.sta.dtim_tsf = params.beacon_tsf + dtim_offset;
        out.sta.assoc_beacon_arrive_time = params.beacon_gp2;
    }
    out.sta.bi = params.beacon_interval;
    out.sta.dtim_interval = params.beacon_interval * params.dtim_period;
    out.sta.data_policy = 0;
    out.sta.listen_interval = 10;
    out.sta.assoc_id = params.aid & kAidMask;
}

}

namespace hombre::net::iwx {

bool CommandScript::push(u32 wide_id, const void* data, u32 bytes) {
    if (count_ >= kCommandScriptCapacity || bytes > kDefCmdPayloadSize ||
        (bytes != 0 && data == nullptr)) {
        return false;
    }
    Entry& entry = entries_[(head_ + count_) % kCommandScriptCapacity];
    entry = Entry{};
    entry.wide_id = wide_id;
    entry.bytes = bytes;
    if (bytes != 0) {
        std::memcpy(entry.payload, data, bytes);
    }
    ++count_;
    return true;
}

bool CommandScript::push_large(u32 wide_id, u32 bytes) {
    if (count_ >= kCommandScriptCapacity) {
        return false;
    }
    Entry& entry = entries_[(head_ + count_) % kCommandScriptCapacity];
    entry = Entry{};
    entry.wide_id = wide_id;
    entry.bytes = bytes;
    entry.large = true;
    ++count_;
    return true;
}

const CommandScript::Entry* CommandScript::front() const {
    return count_ == 0 ? nullptr : &entries_[head_];
}

CommandScript::Entry* CommandScript::front() {
    return count_ == 0 ? nullptr : &entries_[head_];
}

void CommandScript::pop() {
    if (count_ == 0) {
        return;
    }
    head_ = (head_ + 1) % kCommandScriptCapacity;
    --count_;
}

void CommandScript::clear() {
    head_ = 0;
    count_ = 0;
}

u32 CommandScript::count() const {
    return count_;
}

u32 frame_command(u8* slot, u32 wide_id, u8 qid, u8 idx, const u8* payload, u32 bytes,
                  bool& narrow) {
    if (slot == nullptr || bytes > 0xffffu || (bytes != 0 && payload == nullptr)) {
        narrow = false;
        return 0;
    }
    const u8 original_group = static_cast<u8>((wide_id >> 8) & 0xffu);
    const u8 opcode = static_cast<u8>(wide_id & 0xffu);
    narrow = original_group == kLegacyGroup;
    const u8 group = narrow ? kLongGroup : original_group;
    cmd_header_wide header{};
    header.opcode = opcode;
    header.group_id = group;
    header.idx = idx;
    header.qid = qid;
    header.length = static_cast<u16>(bytes);
    header.reserved = 0;
    header.version = static_cast<u8>(wide_id >> 16);
    std::memcpy(slot, &header, sizeof header);
    if (bytes != 0) {
        std::memcpy(slot + sizeof header, payload, bytes);
    }
    return static_cast<u32>(sizeof header) + bytes;
}

void command_tbs(tfh_tfd& tfd, u64 slot_phys, u32 total) {
    tfd = tfh_tfd{};
    const u32 first = total < kFirstTbSize ? total : kFirstTbSize;
    tfd.tbs[0].tb_len = static_cast<u16>(first);
    tfd.tbs[0].addr = slot_phys;
    if (total > kFirstTbSize) {
        tfd.num_tbs = 2;
        tfd.tbs[1].tb_len = static_cast<u16>(total - kFirstTbSize);
        tfd.tbs[1].addr = slot_phys + kFirstTbSize;
    } else {
        tfd.num_tbs = 1;
    }
}

u32 init_extended_cfg(init_extended_cfg_cmd& out) {
    out = init_extended_cfg_cmd{};
    out.init_flags = kInitNvm;
    return static_cast<u32>(sizeof out);
}

u32 nvm_access_complete(nvm_access_complete_cmd& out) {
    out = nvm_access_complete_cmd{};
    return static_cast<u32>(sizeof out);
}

u32 nvm_get_info(struct nvm_get_info& out) {
    out = {};
    return static_cast<u32>(sizeof out);
}

u32 tx_ant_config(u8 ant, tx_ant_cfg_cmd& out) {
    out = tx_ant_cfg_cmd{};
    out.valid = ant;
    return static_cast<u32>(sizeof out);
}

u32 bt_config(bt_coex_cmd& out) {
    out = bt_coex_cmd{};
    out.mode = kBtCoexWifi;
    return static_cast<u32>(sizeof out);
}

u32 soc_configuration(soc_configuration_cmd& out) {
    out = soc_configuration_cmd{};
    out.flags = kSocConfigCmdFlagsDiscrete;
    return static_cast<u32>(sizeof out);
}

u32 ltr_config(ltr_config_cmd& out) {
    out = ltr_config_cmd{};
    out.flags = kLtrCfgFlagFeatureEnable;
    return static_cast<u32>(sizeof out);
}

u32 temp_report_ths(temp_report_ths_cmd& out) {
    out = temp_report_ths_cmd{};
    return static_cast<u32>(sizeof out);
}

u32 device_power(device_power_cmd& out) {
    out = device_power_cmd{};
    return static_cast<u32>(sizeof out);
}

u32 mcc_update(const char cc[2], mcc_update_cmd& out) {
    out = mcc_update_cmd{};
    if (cc == nullptr) {
        return 0;
    }
    out.mcc = static_cast<u16>((static_cast<u8>(cc[0]) << 8) | static_cast<u8>(cc[1]));
    out.source_id = static_cast<u8>(kMccSourceGetCurrent);
    return static_cast<u32>(sizeof out);
}

u32 scan_config_reduced(const u8 mac[6], u8 tx_ant, u8 rx_ant, scan_config& out) {
    out = scan_config{};
    if (mac == nullptr) {
        return 0;
    }
    out.tx_chains = tx_ant;
    out.rx_chains = rx_ant;
    return static_cast<u32>(sizeof out);
}

u32 beacon_filter_disabled(beacon_filter_cmd& out) {
    out = beacon_filter_cmd{};
    return static_cast<u32>(sizeof out);
}

bool parse_alive(const u8* data, u32 bytes, AliveInfo& out) {
    out = AliveInfo{};
    if (data == nullptr || bytes < sizeof(alive_resp_v6)) {
        return false;
    }
    constexpr u32 kLmacError =
        offsetof(alive_resp_v6, lmac_data) + offsetof(lmac_alive, dbg_ptrs) +
        offsetof(lmac_debug_addrs, error_event_table_ptr);
    constexpr u32 kUmacError =
        offsetof(alive_resp_v6, umac_data) + offsetof(umac_alive, dbg_ptrs) +
        offsetof(umac_debug_addrs, error_info_addr);
    constexpr u32 kSku =
        offsetof(alive_resp_v6, sku_id) + offsetof(alive_sku_id, data);
    out.status = le16(data);
    out.lmac_error_table[0] = le32(data + kLmacError);
    out.lmac_error_table[1] = le32(data + kLmacError + sizeof(lmac_alive));
    out.umac_error_table = le32(data + kUmacError);
    for (u32 i = 0; i < 3; ++i) {
        out.sku_id[i] = le32(data + kSku + i * sizeof(u32));
    }
    return true;
}

static void set_channel_flags(NvmChannel& channel, u32 flags) {
    channel.valid = (flags & kNvmChannelValid) != 0;
    channel.active = (flags & kNvmChannelActive) != 0;
    channel.radar = (flags & kNvmChannelRadar) != 0;
}

bool parse_nvm_info(const u8* data, u32 bytes, NvmInfo& out) {
    out = NvmInfo{};
    if (data == nullptr || bytes < sizeof(nvm_get_info_rsp)) {
        return false;
    }
    const u32 sku_at =
        offsetof(nvm_get_info_rsp, mac_sku) + offsetof(nvm_get_info_sku, mac_sku_flags);
    const u32 mac_flags = le32(data + sku_at);
    out.band_24 = (mac_flags & kNvmMacSkuFlagsBand24Enabled) != 0;
    out.band_52 = (mac_flags & kNvmMacSkuFlagsBand52Enabled) != 0;
    const u32 phy_at = offsetof(nvm_get_info_rsp, phy_sku);
    out.valid_tx_ant =
        static_cast<u8>(le32(data + phy_at + offsetof(nvm_get_info_phy, tx_chains)));
    out.valid_rx_ant =
        static_cast<u8>(le32(data + phy_at + offsetof(nvm_get_info_phy, rx_chains)));
    const u32 regulatory_at = offsetof(nvm_get_info_rsp, regulatory);
    out.lar_enabled =
        le32(data + regulatory_at + offsetof(nvm_get_info_regulatory, lar_enabled)) != 0;
    const u32 profile_at = regulatory_at + offsetof(nvm_get_info_regulatory, channel_profile);
    for (u32 i = 0; i < kMappedChannels && i < kNumChannels; ++i) {
        const u32 flags = le32(data + profile_at + i * sizeof(u32));
        NvmChannel& channel = out.channels[i];
        if (i < 14) {
            channel.number = static_cast<u8>(i + 1);
            channel.five_ghz = false;
        } else {
            channel.number = kNvm5ghzChannels[i - 14];
            channel.five_ghz = true;
        }
        set_channel_flags(channel, flags);
    }
    return true;
}

bool parse_mcc_response(const u8* data, u32 bytes, McNote& out) {
    out = McNote{};
    if (data == nullptr || bytes < sizeof(mcc_update_resp_v4)) {
        return false;
    }
    const u32 n_channels =
        le32(data + offsetof(mcc_update_resp_v4, n_channels));
    const u32 payload = bytes - static_cast<u32>(sizeof(mcc_update_resp_v4));
    if (n_channels > payload / sizeof(u32)) {
        return false;
    }
    out.status = le32(data + offsetof(mcc_update_resp_v4, status));
    out.mcc = le16(data + offsetof(mcc_update_resp_v4, mcc));
    out.n_channels = n_channels;
    return true;
}

bool apply_mcc_response(const u8* data, u32 bytes, NvmInfo& info) {
    McNote note{};
    if (!parse_mcc_response(data, bytes, note)) {
        return false;
    }
    const u8* const flags = data + sizeof(mcc_update_resp_v4);
    for (u32 i = 0; i < note.n_channels && i < kMappedChannels && i < kNumChannels;
         ++i) {
        set_channel_flags(info.channels[i], le32(flags + i * sizeof(u32)));
    }
    return true;
}

bool mac_from_csr(u32 strap0, u32 strap1, u32 otp0, u32 otp1, u8 out[6]) {
    if (out == nullptr) {
        return false;
    }
    flip_mac(strap0, strap1, out);
    if (valid_mac(out)) {
        return true;
    }
    flip_mac(otp0, otp1, out);
    return valid_mac(out);
}

u32 allowed_channels(const NvmInfo& info, RadioChannel out[kMaxChannels]) {
    if (out == nullptr) {
        return 0;
    }
    u32 count = 0;
    for (const RadioChannel& channel : kIwxChannels) {
        if (channel.five_ghz && !info.band_52) {
            continue;
        }
        for (u32 i = 0; i < kNumChannels && count < kMaxChannels; ++i) {
            const NvmChannel& candidate = info.channels[i];
            if (!candidate.valid || candidate.number != channel.number ||
                candidate.five_ghz != channel.five_ghz) {
                continue;
            }
            RadioChannel result{};
            result.number = channel.number;
            result.five_ghz = channel.five_ghz;
            result.active = candidate.active;
            result.radar = candidate.radar;
            out[count++] = result;
            break;
        }
    }
    return count;
}

u32 phy_context(const StaParams& params, u32 action, phy_context_cmd_uhb& out) {
    out = phy_context_cmd_uhb{};
    out.id_and_color = fw_cmd_id_and_color(0, 0);
    out.action = action;
    out.ci.band = static_cast<u8>(params.five_ghz ? kPhyBand5 : kPhyBand24);
    out.ci.channel = params.channel;
    out.ci.width = static_cast<u8>(kPhyVhtChannelMode20);
    out.ci.ctrl_pos = static_cast<u8>(kPhyVhtCtrlPos1Below);
    out.lmac_id = kLmac24gIndex;
    return static_cast<u32>(sizeof out);
}

u32 rlc_config(const StaParams& params, rlc_config_cmd& out) {
    out = rlc_config_cmd{};
    out.phy_id = 0;
    const u32 chains = 1;
    out.rlc.rx_chain_info = (static_cast<u32>(params.valid_rx_ant) << kPhyRxChainValidPos) |
                            (chains << kPhyRxChainCntPos) |
                            (chains << kPhyRxChainMimoCntPos);
    return static_cast<u32>(sizeof out);
}

u32 mac_context(const StaParams& params, u32 action, bool assoc, mac_ctx_cmd& out) {
    out = mac_ctx_cmd{};
    out.id_and_color = fw_cmd_id_and_color(0, 0);
    out.action = action;
    if (action == kFwCtxtActionRemove) {
        return static_cast<u32>(sizeof out);
    }
    out.mac_type = kFwMacTypeBssSta;
    out.tsf_id = kTsfIdA;
    fill_probe_params(params, out, assoc);
    return static_cast<u32>(sizeof out);
}

u32 binding(const StaParams&, u32 action, binding_cmd& out) {
    out = binding_cmd{};
    out.id_and_color = fw_cmd_id_and_color(0, 0);
    out.action = action;
    out.macs[0] = fw_cmd_id_and_color(0, 0);
    for (u32 i = 1; i < kMaxMacsInBinding; ++i) {
        out.macs[i] = kFwCtxtInvalid;
    }
    out.phy = fw_cmd_id_and_color(0, 0);
    out.lmac_id = kLmac24gIndex;
    return static_cast<u32>(sizeof out);
}

u32 add_sta(const StaParams& params, bool update, add_sta_cmd& out) {
    out = add_sta_cmd{};
    out.sta_id = kStationId;
    out.station_type = kStaLink;
    out.mac_id_n_color = fw_cmd_id_and_color(0, 0);
    if (!update) {
        std::memcpy(out.addr, params.bssid, sizeof out.addr);
    }
    out.add_modify = update ? static_cast<u8>(kStaModeModify) : 0;
    out.station_flags_msk = kStaFlgFatEnMsk | kStaFlgMimoEnMsk;
    out.assoc_id = update ? static_cast<u16>(params.aid & kAidMask) : 0;
    return static_cast<u32>(sizeof out);
}

u32 queue_config(bool add, u8 qid, u8 tid, u32 size, u64 tfd_phys, u64 bc_phys,
                 scd_queue_cfg_cmd& out) {
    out = scd_queue_cfg_cmd{};
    if (qid != kDqaMgmtQueue) {
        return 0;
    }
    if (add) {
        out.operation = kScdQueueAdd;
        out.u.add.sta_mask = 1u << kStationId;
        out.u.add.tid = tid;
        out.u.add.flags = 0;
        out.u.add.cb_size = tfd_queue_cb_size(size);
        out.u.add.bc_dram_addr = bc_phys;
        out.u.add.tfdq_dram_addr = tfd_phys;
    } else {
        out.operation = kScdQueueRemove;
        out.u.remove.sta_mask = 1u << kStationId;
        out.u.remove.tid = tid;
    }
    return static_cast<u32>(sizeof out);
}

u32 session_protection(bool add, u32 duration_tu, session_prot_cmd& out) {
    out = session_prot_cmd{};
    out.id_and_color = fw_cmd_id_and_color(0, 0);
    out.action = add ? kFwCtxtActionAdd : kFwCtxtActionRemove;
    out.conf_id = kSessionProtectConfAssoc;
    out.duration_tu = add ? duration_tu : 0;
    return static_cast<u32>(sizeof out);
}

u32 sf_config(bool full_on, sf_cfg_cmd& out) {
    out = sf_cfg_cmd{};
    out.state = full_on ? kSfFullOn : kSfInitOff;
    out.watermark[kSfLongDelayOn] = kSfWMarkScan;
    out.watermark[kSfFullOn] = full_on ? kSfWMarkLegacy : kSfWMarkMimo2;
    for (u32 i = 0; i < kSfNumScenario; ++i) {
        for (u32 j = 0; j < kSfNumTimeoutTypes; ++j) {
            out.long_delay_timeouts[i][j] = kSfLongDelayAgingTimer;
            out.full_on_timeouts[i][j] =
                full_on ? kSfFullTimeouts[i][j] : kSfDefaultTimeouts[i][j];
        }
    }
    return static_cast<u32>(sizeof out);
}

u32 mcast_pass_all(const StaParams& params, mcast_filter_cmd& out) {
    out = mcast_filter_cmd{};
    out.filter_own = 1;
    out.port_id = 0;
    out.count = 0;
    out.pass_all = 1;
    std::memcpy(out.bssid, params.bssid, sizeof out.bssid);
    return static_cast<u32>(sizeof out);
}

u32 mac_power_cam(const StaParams& params, mac_power_cmd& out) {
    out = mac_power_cmd{};
    out.id_and_color = fw_cmd_id_and_color(0, 0);
    const u32 dtim_period = params.dtim_period != 0 ? params.dtim_period : 1;
    const u32 dtim_msec = dtim_period * params.beacon_interval;
    u32 keep_alive = 3 * dtim_msec;
    if (keep_alive < kKeepAliveMsec) {
        keep_alive = kKeepAliveMsec;
    }
    out.keep_alive_seconds = static_cast<u16>((keep_alive + 999) / 1000);
    return static_cast<u32>(sizeof out);
}

u32 tlc_non_ht(const StaParams& params, tlc_config_cmd_v4& out) {
    out = tlc_config_cmd_v4{};
    out.sta_id = kStationId;
    out.max_ch_width = static_cast<u8>(kTlcMngChWidth20mhz);
    out.mode = static_cast<u8>(kTlcMngModeNonHt);
    out.chains = static_cast<u8>(kTlcMngChainAMsk);
    out.non_ht_rates = tlc_rate_bitmap(params.rates, params.rate_count, params.five_ghz);
    out.max_mpdu_len = static_cast<u16>(kMaxMpduLen);
    return static_cast<u32>(sizeof out);
}

u32 flush_sta(tx_path_flush_cmd& out) {
    out = tx_path_flush_cmd{};
    out.sta_id = kStationId;
    out.tid_mask = 0xffff;
    return static_cast<u32>(sizeof out);
}

u32 remove_sta(rm_sta_cmd& out) {
    out = rm_sta_cmd{};
    out.sta_id = kStationId;
    return static_cast<u32>(sizeof out);
}

u32 statistics_clear(statistics_cmd& out) {
    out = statistics_cmd{};
    out.flags = kStatisticsFlgClear;
    return static_cast<u32>(sizeof out);
}

bool beacon_timing(const u8* frame, u32 bytes, u8& dtim_count, u8& dtim_period) {
    constexpr u32 kHeaderBytes = 24;
    constexpr u32 kFixedBytes = 12;
    constexpr u8 kElementTim = 5;
    if (frame == nullptr || bytes < kHeaderBytes + kFixedBytes) {
        return false;
    }
    u32 at = kHeaderBytes + kFixedBytes;
    while (bytes - at >= 2) {
        const u8 id = frame[at];
        const u32 length = frame[at + 1];
        if (length > bytes - at - 2) {
            return false;
        }
        if (id == kElementTim) {
            if (length < 2) {
                return false;
            }
            dtim_count = frame[at + 2];
            dtim_period = frame[at + 3];
            return true;
        }
        at += 2 + length;
    }
    return false;
}

u8 fw_cck_index(u8 rate) {
    const u8 value = rate & 0x7f;
    for (u32 i = 0; i < 4; ++i) {
        if (kCckRateValues[i] == value) {
            return static_cast<u8>(i);
        }
    }
    return kNoRateIndex;
}

u8 fw_ofdm_index(u8 rate) {
    const u8 value = rate & 0x7f;
    for (u32 i = 0; i < 8; ++i) {
        if (kOfdmRateValues[i] == value) {
            return static_cast<u8>(i);
        }
    }
    return kNoRateIndex;
}

u16 tlc_rate_bitmap(const u8* rates, u32 count, bool five_ghz) {
    if (rates == nullptr) {
        return 0;
    }
    u16 bits = 0;
    const u32 limit = count < 16 ? count : 16;
    for (u32 i = 0; i < limit; ++i) {
        const u8 value = rates[i] & 0x7f;
        if (five_ghz && fw_cck_index(value) != kNoRateIndex) {
            continue;
        }
        for (u32 j = 0; j < sizeof(kLegacyRateValues); ++j) {
            if (kLegacyRateValues[j] == value) {
                bits = static_cast<u16>(bits | (1u << j));
                break;
            }
        }
    }
    return bits;
}

u32 session_duration_tu(u16 beacon_interval) {
    return beacon_interval == 0 ? 900u : static_cast<u32>(beacon_interval) * 9u;
}

}
