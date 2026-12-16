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
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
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

#include "iwx_core.hpp"

#include "iwx_core_detail.hpp"
#include "iwx_scan.hpp"
#include "iwx_tx.hpp"

#include <cstddef>
#include <cstring>

namespace hombre::net::iwx {

namespace {

constexpr u64 kScanTimeoutUs = 10000000;
constexpr u64 kTxStallUs = 15000000;
constexpr u64 kDrainUs = 100000;
constexpr u64 kSessionWaitUs = 500000;
constexpr u8 kBeaconFc = 0x80;
constexpr u32 kLeaveStages = 9;

u16 le16(const u8* at) {
    return static_cast<u16>(static_cast<u32>(at[0]) |
                            (static_cast<u32>(at[1]) << 8));
}

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

}

bool Core::is_link_command(u32 id) const {
    const u8 group = static_cast<u8>((id >> 8) & 0xffu);
    const u8 opcode = static_cast<u8>(id & 0xffu);
    if (group == kLongGroup) {
        return opcode == kScanReqUmac || opcode == kScanAbortUmac ||
               opcode == kPhyContextCmd || opcode == kMacContextCmd ||
               opcode == kBindingContextCmd || opcode == kAddSta ||
               opcode == kRemoveSta;
    }
    if (group == kDataPathGroup) {
        return opcode == kRlcConfigCmd || opcode == kScdQueueConfigCmd ||
               opcode == kTlcMngConfigCmd;
    }
    if (group == kMacConfGroup) {
        return opcode == kSessionProtectionCmd;
    }
    if (group == kLegacyGroup) {
        return opcode == kStatisticsCmd || opcode == kReplySfCfgCmd ||
               opcode == kMcastFilterCmd || opcode == kMacPmPowerTable ||
               opcode == kTxpathFlush;
    }
    return false;
}

void Core::reset_rx_queue() {
    frame_head_ = 0;
    frame_count_ = 0;
    rx_resume_ = 0;
    std::memset(frame_bytes_, 0, sizeof frame_bytes_);
    std::memset(frame_signal_, 0, sizeof frame_signal_);
    std::memset(frame_channel_, 0, sizeof frame_channel_);
}

void Core::tx_reset_ring() {
    tx_cur_ = 0;
    tx_tail_ = 0;
    tx_queued_ = 0;
    tx_full_ = false;
    if (rings_.virt == nullptr || layout_.pages == 0) {
        return;
    }
    std::memset(rings_.virt + layout_.queue1_tfd, 0,
                kTxRingCount * sizeof(tfh_tfd));
    std::memset(rings_.virt + layout_.queue1_bc, 0, sizeof(agn_scd_bc_tbl));
}

bool Core::tx_advance(u32 ssn) {
    if (ssn >= kTxRingCount) {
        return false;
    }
    const u32 advance = (ssn + kTxRingCount - tx_tail_) & (kTxRingCount - 1u);
    if (advance > tx_queued_) {
        return false;
    }
    tx_tail_ = ssn;
    tx_queued_ -= advance;
    if (tx_queued_ < kTxRingLomark) {
        tx_full_ = false;
    }
    return true;
}

void Core::reset_link_state() {
    scan_active_ = false;
    scan_started_us_ = 0;
    link_op_ = LinkOp::None;
    leave_pending_ = false;
    timing_stale_ = false;
    drain_since_us_ = 0;
    link_stage_ = 0;
    link_wait_started_us_ = 0;
    join_notif_seen_ = false;
    joined_ = false;
    associated_ = false;
    phy_active_ = false;
    mac_active_ = false;
    binding_active_ = false;
    sta_active_ = false;
    queue_active_ = false;
    session_active_ = false;
    sf_on_ = false;
    beacon_seen_ = false;
    have_target_ = false;
    dtim_count_ = 0;
    dtim_period_ = 1;
    beacon_tsf_ = 0;
    beacon_gp2_ = 0;
    missed_beacons_ = 0;
    sta_ = StaParams{};
    reset_rx_queue();
    tx_reset_ring();
}

void Core::update_sta(const wifi::JoinParams& params) {
    std::memcpy(sta_.bssid, params.bssid, sizeof sta_.bssid);
    std::memcpy(sta_.mac, mac_, sizeof sta_.mac);
    sta_.channel = params.channel;
    sta_.five_ghz = params.five_ghz;
    const u32 rate_count =
        params.rate_count < sizeof sta_.rates
            ? params.rate_count
            : static_cast<u32>(sizeof sta_.rates);
    std::memset(sta_.rates, 0, sizeof sta_.rates);
    if (rate_count != 0) {
        std::memcpy(sta_.rates, params.rates, rate_count);
    }
    sta_.rate_count = static_cast<u8>(rate_count);
    sta_.basic_rates = 0;
    for (u32 i = 0; i < rate_count; ++i) {
        if ((sta_.rates[i] & 0x80u) != 0) {
            sta_.basic_rates =
                static_cast<u16>(sta_.basic_rates | (1u << i));
        }
    }
    sta_.short_preamble = params.short_preamble;
    sta_.short_slot = params.short_slot;
    sta_.protection = params.protection;
    sta_.beacon_interval = params.beacon_interval;
    sta_.aid = params.aid;
    sta_.valid_rx_ant = static_cast<u8>(fw_valid_rx_ant());
    sta_.dtim_period = dtim_period_;
    sta_.dtim_count = dtim_count_;
    sta_.beacon_tsf = beacon_tsf_;
    sta_.beacon_gp2 = beacon_gp2_;
    sta_.associated = associated_;
}

u32 Core::lowest_basic_rate() const {
    u32 lowest = 0x100;
    for (u32 i = 0; i < sta_.rate_count && i < sizeof sta_.rates; ++i) {
        if ((sta_.rates[i] & 0x80u) == 0) {
            continue;
        }
        const u32 value = sta_.rates[i] & 0x7fu;
        if (value != 0 && value < lowest) {
            lowest = value;
        }
    }
    return lowest == 0x100 ? 0u : lowest;
}

bool Core::busy() const {
    return scan_active_ || leave_pending_ || link_op_ != LinkOp::None;
}

bool Core::scan(const wifi::Ssid* ssid) {
    if (!attached_ || state_ != wifi::RadioState::Ready || busy() || joined_ ||
        have_target_ || phy_active_ || mac_active_ || binding_active_ ||
        sta_active_ || queue_active_ || session_active_ || !commands_idle() ||
        rings_.virt == nullptr || layout_.pages == 0 ||
        channel_count_ == 0) {
        return false;
    }
    u8* const out = rings_.virt + layout_.large_command;
    const u32 capacity =
        kPageBytes - static_cast<u32>(sizeof(cmd_header_wide));
    const u32 bytes =
        build_scan(out, capacity, mac_, channels_, channel_count_, ssid,
                   static_cast<u8>(fw_valid_tx_ant()),
                   static_cast<u8>(fw_valid_rx_ant()));
    if (bytes == 0) {
        return false;
    }
    if (!script_.push_large(wide_id(kLongGroup, kScanReqUmac), bytes)) {
        return false;
    }
    scan_active_ = true;
    scan_started_us_ = now_us();
    return true;
}

bool Core::handle_rx_mpdu(const Packet& packet, u64 now) {
    (void)now;
    if (frame_count_ >= kFrameQueueSlots) {
        return false;
    }
    if (rings_.virt == nullptr || layout_.pages == 0) {
        return true;
    }
    const u32 slot = (frame_head_ + frame_count_) % kFrameQueueSlots;
    u8* const frame =
        rings_.virt + layout_.frame_queue +
        static_cast<u64>(slot) * static_cast<u64>(kTxPayloadBytes);
    MpduInfo info{};
    info.frame = frame;
    info.capacity = kTxPayloadBytes;
    if (!parse_mpdu(packet, info) || info.bytes > kTxPayloadBytes) {
        return true;
    }
    last_gp2_ = info.gp2;
    if (have_target_ && info.bytes >= 24 && frame[0] == kBeaconFc &&
        std::memcmp(frame + 10, sta_.bssid, sizeof sta_.bssid) == 0 &&
        std::memcmp(frame + 16, sta_.bssid, sizeof sta_.bssid) == 0) {
        beacon_seen_ = true;
        beacon_tsf_ = info.tsf;
        beacon_gp2_ = info.gp2;
        missed_beacons_ = 0;
        u8 count = dtim_count_;
        u8 period = dtim_period_;
        if (beacon_timing(frame, info.bytes, count, period)) {
            dtim_count_ = count;
            if (period != 0) {
                dtim_period_ = period;
            }
        }
        sta_.dtim_count = dtim_count_;
        sta_.dtim_period = dtim_period_;
        sta_.beacon_tsf = beacon_tsf_;
        sta_.beacon_gp2 = beacon_gp2_;
    }
    frame_bytes_[slot] = static_cast<u16>(info.bytes);
    frame_signal_[slot] = info.signal_dbm;
    frame_channel_[slot] = info.channel;
    ++frame_count_;
    return true;
}

u32 Core::receive(u8* out, u32 capacity, wifi::RxInfo& info) {
    if (frame_count_ == 0) {
        return 0;
    }
    const u32 slot = frame_head_;
    const u32 bytes = frame_bytes_[slot];
    info.signal_dbm = frame_signal_[slot];
    info.channel = frame_channel_[slot];
    const u8* const frame =
        rings_.virt + layout_.frame_queue +
        static_cast<u64>(slot) * static_cast<u64>(kTxPayloadBytes);
    frame_head_ = (frame_head_ + 1) % kFrameQueueSlots;
    --frame_count_;
    if (out == nullptr || capacity < bytes || bytes == 0 ||
        bytes > kTxPayloadBytes) {
        return 0;
    }
    std::memcpy(out, frame, bytes);
    return bytes;
}

u32 Core::missed_beacons() const {
    return missed_beacons_;
}

void Core::handle_tx_cmd(const Packet& packet, u64 now) {
    if ((packet.qid & 0x7fu) != kDqaMgmtQueue) {
        return;
    }
    u8 status = 0;
    u32 ssn = 0;
    if (!parse_tx_resp(packet.payload, packet.bytes, status, ssn)) {
        log("iwx: short TX_CMD notification");
        return;
    }
    if (status != kTxStatusSuccess && status != kTxStatusDirectDone) {
        log(Line().text("iwx: TX failed, status ").hex(status).finish());
    }
    if (!tx_advance(ssn)) {
        log("iwx: TX completion outside queued slots");
        return;
    }
    tx_progress_us_ = now;
}

bool Core::handle_link_notification(const Packet& packet, u64 now) {
    if (packet.code == kTxCmd) {
        handle_tx_cmd(packet, now);
        return true;
    }
    if (packet.code == kScanCompleteUmac) {
        umac_scan_complete out{};
        if (!parse_scan_complete(packet.payload, packet.bytes, out)) {
            log("iwx: short SCAN_COMPLETE_UMAC");
        } else {
            log("iwx: scan complete");
        }
        scan_active_ = false;
        return true;
    }
    if (packet.code == kScanIterationCompleteUmac) {
        umac_scan_iter_complete_notif out{};
        if (!parse_scan_iteration(packet.payload, packet.bytes, out)) {
            log("iwx: short SCAN_ITERATION_COMPLETE_UMAC");
        } else {
            log("iwx: scan iteration complete");
        }
        return true;
    }
    if (packet.code == kSessionProtectionNotif &&
        packet.group == kMacConfGroup) {
        session_prot_notif out{};
        if (!parse_session_notif(packet.payload, packet.bytes, out)) {
            log("iwx: short SESSION_PROTECTION_NOTIF");
            return true;
        }
        if (out.status == 1 && out.start == 1 &&
            out.conf_id == kSessionProtectConfAssoc) {
            join_notif_seen_ = true;
            log("iwx: session protection started");
        } else if (out.status == 1 && out.start == 0 &&
                   out.conf_id == kSessionProtectConfAssoc) {
            session_active_ = false;
        }
        return true;
    }
    if (packet.code == kMissedBeaconsNotification ||
        (packet.group == kMacConfGroup &&
         packet.code == kMissedBeaconsNotif)) {
        u32 missed = 0;
        if (parse_missed_beacons(packet.payload, packet.bytes, missed)) {
            missed_beacons_ = missed;
        }
        return true;
    }
    if (packet.code == kMccChubUpdateCmd) {
        const u32 mcc = packet.bytes >= 2 ? le16(packet.payload) : 0;
        log(Line().text("iwx: MCC_CHUB_UPDATE_CMD ").hex(mcc).finish());
        return true;
    }
    if (packet.code == kReplyError) {
        error_resp out{};
        if (parse_error_resp(packet.payload, packet.bytes, out)) {
            log(Line().text("iwx: REPLY_ERROR type ").hex(out.error_type)
                    .text(" cmd ")
                    .hex(out.cmd_id)
                    .finish());
        } else {
            log("iwx: REPLY_ERROR");
        }
        return true;
    }
    if (packet.code == kDtsMeasurementNotification ||
        (packet.group == kPhyOpsGroup &&
         packet.code == kDtsMeasurementNotifWide)) {
        log("iwx: DTS_MEASUREMENT_NOTIFICATION");
        return true;
    }
    if (packet.group == kPhyOpsGroup && packet.code == kCtKillNotification) {
        log("iwx: CT_KILL_NOTIFICATION");
        stop_for_good("critical temperature");
        return true;
    }
    if (packet.group == kDataPathGroup && packet.code == kTlcMngUpdateNotif) {
        log("iwx: TLC_MNG_UPDATE_NOTIF");
        return true;
    }
    return false;
}

u32 Core::build_join_step(u32 step, u32& id, u8* payload) {
    switch (step) {
    case 0: {
        phy_context_cmd_uhb cmd{};
        const u32 size = phy_context(sta_, kFwCtxtActionAdd, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kPhyContextCmd);
        return size;
    }
    case 1: {
        rlc_config_cmd cmd{};
        const u32 size = rlc_config(sta_, cmd);
        std::memcpy(payload, &cmd, size);
        id = versioned_id(kDataPathGroup, kRlcConfigCmd, 2);
        return size;
    }
    case 2: {
        mac_ctx_cmd cmd{};
        const u32 size = mac_context(sta_, kFwCtxtActionAdd, false, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kMacContextCmd);
        return size;
    }
    case 3: {
        binding_cmd cmd{};
        const u32 size = binding(sta_, kFwCtxtActionAdd, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kBindingContextCmd);
        return size;
    }
    case 4: {
        add_sta_cmd cmd{};
        const u32 size = add_sta(sta_, false, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kAddSta);
        return size;
    }
    case 5: {
        scd_queue_cfg_cmd cmd{};
        const u32 size =
            queue_config(true, kDqaMgmtQueue, kMgmtTid, kTxRingCount,
                         rings_.phys + layout_.queue1_tfd,
                         rings_.phys + layout_.queue1_bc, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kDataPathGroup, kScdQueueConfigCmd);
        return size;
    }
    case 6: {
        statistics_cmd cmd{};
        const u32 size = statistics_clear(cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLegacyGroup, kStatisticsCmd);
        return size;
    }
    case 7: {
        session_prot_cmd cmd{};
        const u32 size =
            session_protection(true, session_duration_tu(sta_.beacon_interval),
                               cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kMacConfGroup, kSessionProtectionCmd);
        return size;
    }
    default:
        return 0;
    }
}

u32 Core::build_associate_step(u32 step, u32& id, u8* payload) {
    switch (step) {
    case 0: {
        add_sta_cmd cmd{};
        const u32 size = add_sta(sta_, true, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kAddSta);
        return size;
    }
    case 1: {
        mac_ctx_cmd cmd{};
        const u32 size = mac_context(sta_, kFwCtxtActionModify, true, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLongGroup, kMacContextCmd);
        return size;
    }
    case 2: {
        sf_cfg_cmd cmd{};
        const u32 size = sf_config(true, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLegacyGroup, kReplySfCfgCmd);
        return size;
    }
    case 3: {
        mcast_filter_cmd cmd{};
        const u32 size = mcast_pass_all(sta_, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLegacyGroup, kMcastFilterCmd);
        return size;
    }
    case 4: {
        mac_power_cmd cmd{};
        const u32 size = mac_power_cam(sta_, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kLegacyGroup, kMacPmPowerTable);
        return size;
    }
    case 5: {
        tlc_config_cmd_v4 cmd{};
        const u32 size = tlc_non_ht(sta_, cmd);
        std::memcpy(payload, &cmd, size);
        id = wide_id(kDataPathGroup, kTlcMngConfigCmd);
        return size;
    }
    default:
        return 0;
    }
}

bool Core::build_leave_step(u32 step, u32& id, u8* payload, u32& bytes) {
    switch (step) {
    case 0: {
        if (!sta_active_) {
            return false;
        }
        tx_path_flush_cmd cmd{};
        bytes = flush_sta(cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLegacyGroup, kTxpathFlush);
        return true;
    }
    case 1: {
        if (!sf_on_) {
            return false;
        }
        sf_cfg_cmd cmd{};
        bytes = sf_config(false, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLegacyGroup, kReplySfCfgCmd);
        return true;
    }
    case 2: {
        if (!associated_) {
            return false;
        }
        mac_ctx_cmd cmd{};
        bytes = mac_context(sta_, kFwCtxtActionModify, false, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLongGroup, kMacContextCmd);
        return true;
    }
    case 3: {
        if (!session_active_) {
            return false;
        }
        session_prot_cmd cmd{};
        bytes = session_protection(false, 0, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kMacConfGroup, kSessionProtectionCmd);
        return true;
    }
    case 4: {
        if (!queue_active_) {
            return false;
        }
        scd_queue_cfg_cmd cmd{};
        bytes = queue_config(false, kDqaMgmtQueue, kMgmtTid, kTxRingCount,
                             rings_.phys + layout_.queue1_tfd,
                             rings_.phys + layout_.queue1_bc, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kDataPathGroup, kScdQueueConfigCmd);
        return true;
    }
    case 5: {
        if (!sta_active_) {
            return false;
        }
        rm_sta_cmd cmd{};
        bytes = remove_sta(cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLongGroup, kRemoveSta);
        return true;
    }
    case 6: {
        if (!binding_active_) {
            return false;
        }
        binding_cmd cmd{};
        bytes = binding(sta_, kFwCtxtActionRemove, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLongGroup, kBindingContextCmd);
        return true;
    }
    case 7: {
        if (!mac_active_) {
            return false;
        }
        mac_ctx_cmd cmd{};
        bytes = mac_context(sta_, kFwCtxtActionRemove, false, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLongGroup, kMacContextCmd);
        return true;
    }
    case 8: {
        if (!phy_active_) {
            return false;
        }
        phy_context_cmd_uhb cmd{};
        bytes = phy_context(sta_, kFwCtxtActionRemove, cmd);
        std::memcpy(payload, &cmd, bytes);
        id = wide_id(kLongGroup, kPhyContextCmd);
        return true;
    }
    default:
        return false;
    }
}

bool Core::join(const wifi::JoinParams& params) {
    if (!attached_ || state_ != wifi::RadioState::Ready || busy() || joined_ ||
        have_target_ || !commands_idle() || rings_.virt == nullptr ||
        layout_.pages == 0 || params.channel == 0) {
        return false;
    }
    if (phy_active_ || mac_active_ || binding_active_ || sta_active_ ||
        queue_active_ || session_active_ || associated_ || sf_on_) {
        return false;
    }
    link_op_ = LinkOp::Join;
    link_stage_ = 0;
    link_wait_started_us_ = 0;
    join_notif_seen_ = false;
    joined_ = false;
    associated_ = false;
    sf_on_ = false;
    beacon_seen_ = false;
    dtim_count_ = 0;
    dtim_period_ = 1;
    beacon_tsf_ = 0;
    beacon_gp2_ = last_gp2_;
    missed_beacons_ = 0;
    have_target_ = true;
    update_sta(params);
    tx_reset_ring();
    return true;
}

bool Core::associate(const wifi::JoinParams& params) {
    if (!attached_ || state_ != wifi::RadioState::Ready || busy() || !joined_ ||
        !have_target_ || rings_.virt == nullptr || layout_.pages == 0) {
        return false;
    }
    update_sta(params);
    timing_stale_ = !beacon_seen_;
    if (!beacon_seen_) {
        beacon_gp2_ = last_gp2_;
        sta_.beacon_gp2 = beacon_gp2_;
    }
    associated_ = false;
    sf_on_ = false;
    link_op_ = LinkOp::Associate;
    link_stage_ = 0;
    return true;
}

bool Core::leave() {
    if (!attached_) {
        return false;
    }
    if (state_ != wifi::RadioState::Ready) {
        reset_link_state();
        return true;
    }
    if (scan_active_) {
        return false;
    }
    // A command of an operation is still out: undo what there is once it has
    // been answered.
    if (link_op_ == LinkOp::Join || link_op_ == LinkOp::Associate ||
        link_op_ == LinkOp::Timing) {
        leave_pending_ = true;
        joined_ = false;
        return true;
    }
    if (link_op_ == LinkOp::Leave) {
        return true;
    }
    joined_ = false;
    if (!have_target_ && !phy_active_ && !mac_active_ && !binding_active_ &&
        !sta_active_ && !queue_active_ && !session_active_ && !associated_ &&
        !sf_on_) {
        tx_reset_ring();
        return true;
    }
    link_op_ = LinkOp::Leave;
    link_stage_ = 0;
    drain_since_us_ = 0;
    return true;
}

bool Core::send(const u8* frame, u32 bytes) {
    if (!attached_ || state_ != wifi::RadioState::Ready || !joined_ ||
        !queue_active_ || frame == nullptr || bytes == 0 || tx_full_ ||
        tx_queued_ >= kTxRingHimark || rings_.virt == nullptr ||
        layout_.pages == 0) {
        return false;
    }
    const u32 slot = tx_cur_;
    const u64 slot_offset =
        static_cast<u64>(slot) * static_cast<u64>(sizeof(device_cmd));
    const u64 payload_offset =
        static_cast<u64>(slot) * static_cast<u64>(kTxPayloadBytes);
    u8* const slot_ptr = rings_.virt + layout_.queue1_slots + slot_offset;
    u8* const payload_ptr = rings_.virt + layout_.queue1_payload + payload_offset;
    const u64 slot_phys = rings_.phys + layout_.queue1_slots + slot_offset;
    const u64 payload_phys = rings_.phys + layout_.queue1_payload + payload_offset;
    tfh_tfd tfd{};
    u16 bc = 0;
    if (!build_tx(frame, bytes, kDqaMgmtQueue, static_cast<u8>(slot),
                  static_cast<u8>(lowest_basic_rate()), sta_.five_ghz,
                  slot_ptr, slot_phys, payload_ptr, payload_phys, tfd, bc)) {
        return false;
    }
    const u64 tfd_offset =
        static_cast<u64>(slot) * static_cast<u64>(sizeof(tfh_tfd));
    std::memcpy(rings_.virt + layout_.queue1_tfd + tfd_offset, &tfd, sizeof tfd);
    u8* const bc_at = rings_.virt + layout_.queue1_bc + slot * sizeof(u16);
    bc_at[0] = static_cast<u8>(bc);
    bc_at[1] = static_cast<u8>(bc >> 8);
    const u32 next = (slot + 1u) & (kTxRingCount - 1u);
    tx_cur_ = next;
    if (tx_queued_ == 0) {
        tx_progress_us_ = now_us();
    }
    ++tx_queued_;
    if (tx_queued_ >= kTxRingHimark) {
        tx_full_ = true;
    }
    doorbell_write(kHbusTargWrptr,
                   (static_cast<u32>(kDqaMgmtQueue) << kHbusTargWrptrQShift) |
                       next);
    return true;
}

void Core::finish_join(u64 now) {
    (void)now;
    joined_ = true;
    link_op_ = LinkOp::None;
    link_stage_ = 0;
    join_notif_seen_ = false;
    log("iwx: join complete");
}

void Core::fail_link(const char* name, const char* status) {
    log(Line().text("iwx: outbound ").text(name).text(" ").text(status).finish());
    link_op_ = LinkOp::None;
    link_stage_ = 0;
    join_notif_seen_ = false;
}

const char* Core::link_command_done(u32 id, bool ok, const u8* data, u32 bytes,
                                    u64 now) {
    const u8 group = static_cast<u8>((id >> 8) & 0xffu);
    const u8 opcode = static_cast<u8>(id & 0xffu);
    if (group == kLongGroup && opcode == kScanReqUmac) {
        if (!ok) {
            scan_active_ = false;
        }
        return ok ? nullptr : "failed";
    }
    if (group == kLongGroup && opcode == kScanAbortUmac) {
        return ok ? nullptr : "failed";
    }
    if (link_op_ == LinkOp::None) {
        return ok ? nullptr : "failed";
    }
    // Leaving goes on past a refused removal: stopping there would leave the
    // radio unable to scan or join again.
    if (link_op_ == LinkOp::Leave) {
        leave_stage_done(ok, data, bytes);
        ++link_stage_;
        return ok ? nullptr : "failed";
    }
    if (!ok) {
        if (link_op_ == LinkOp::Join) {
            joined_ = false;
        }
        link_op_ = LinkOp::None;
        link_stage_ = 0;
        return "failed";
    }
    if (link_op_ == LinkOp::Timing) {
        link_op_ = LinkOp::None;
        return nullptr;
    }
    if (link_op_ == LinkOp::Join) {
        switch (link_stage_) {
        case 0:
            phy_active_ = true;
            break;
        case 1:
            break;
        case 2:
            mac_active_ = true;
            break;
        case 3:
            if (bytes < sizeof(u32) || le32(data) != 0) {
                fail_link("BINDING", "failed, status binding");
                return "failed, status binding";
            }
            binding_active_ = true;
            break;
        case 4:
            if (bytes < sizeof(u32) ||
                (le32(data) & kAddStaStatusMask) != kAddStaSuccess) {
                fail_link("ADD_STA", "failed, status station");
                return "failed, status station";
            }
            sta_active_ = true;
            break;
        case 5: {
            if (bytes < sizeof(tx_queue_cfg_rsp)) {
                fail_link("SCD_QUEUE_CONFIG", "failed, status queue");
                return "failed, status queue";
            }
            const u16 queue = le16(data);
            const u16 flags = le16(data + 2);
            const u16 write = le16(data + 4);
            if (queue != kDqaMgmtQueue || flags != 0 || write != 0) {
                fail_link("SCD_QUEUE_CONFIG", "failed, status queue");
                return "failed, status queue";
            }
            queue_active_ = true;
            break;
        }
        case 6:
            break;
        case 7:
            session_active_ = true;
            link_stage_ = 8;
            link_wait_started_us_ = now;
            return nullptr;
        default:
            return nullptr;
        }
        ++link_stage_;
        return nullptr;
    }
    if (link_op_ == LinkOp::Associate) {
        switch (link_stage_) {
        case 0:
            if (bytes < sizeof(u32) ||
                (le32(data) & kAddStaStatusMask) != kAddStaSuccess) {
                fail_link("ADD_STA", "failed, status station");
                return "failed, status station";
            }
            break;
        case 1:
            associated_ = true;
            sta_.associated = true;
            break;
        case 2:
            sf_on_ = true;
            break;
        case 3:
        case 4:
            break;
        case 5:
            link_op_ = LinkOp::None;
            link_stage_ = 0;
            log("iwx: associated");
            return nullptr;
        default:
            return nullptr;
        }
        ++link_stage_;
        return nullptr;
    }
    return nullptr;
}

void Core::leave_stage_done(bool ok, const u8* data, u32 bytes) {
    const bool refused = ok && bytes >= sizeof(u32) && le32(data) != 0;
    switch (link_stage_) {
    case 0:
        tx_reset_ring();
        break;
    case 1:
        sf_on_ = false;
        break;
    case 2:
        associated_ = false;
        sta_.associated = false;
        break;
    case 3:
        session_active_ = false;
        break;
    case 4:
        queue_active_ = false;
        break;
    case 5:
        sta_active_ = false;
        break;
    case 6:
        binding_active_ = false;
        if (refused) {
            log("iwx: BINDING removal refused");
        }
        break;
    case 7:
        mac_active_ = false;
        break;
    case 8:
        phy_active_ = false;
        break;
    default:
        break;
    }
}

void Core::push_link_step(u64 now) {
    (void)now;
    for (;;) {
        if (link_op_ == LinkOp::Join) {
            if (link_stage_ >= 8) {
                return;
            }
            u8 payload[kDefCmdPayloadSize]{};
            u32 id = 0;
            const u32 bytes = build_join_step(link_stage_, id, payload);
            if (bytes == 0) {
                fail_link("join", "failed, status build");
                return;
            }
            if (!script_.push(id, payload, bytes)) {
                fail_link("join", "failed, status queue full");
            }
            return;
        }
        if (link_op_ == LinkOp::Associate) {
            if (link_stage_ >= 6) {
                link_op_ = LinkOp::None;
                link_stage_ = 0;
                log("iwx: associated");
                return;
            }
            u8 payload[kDefCmdPayloadSize]{};
            u32 id = 0;
            const u32 bytes = build_associate_step(link_stage_, id, payload);
            if (bytes == 0) {
                fail_link("associate", "failed, status build");
                return;
            }
            if (!script_.push(id, payload, bytes)) {
                fail_link("associate", "failed, status queue full");
            }
            return;
        }
        if (link_op_ == LinkOp::Leave) {
            if (link_stage_ >= kLeaveStages) {
                link_op_ = LinkOp::None;
                link_stage_ = 0;
                have_target_ = false;
                beacon_seen_ = false;
                missed_beacons_ = 0;
                sta_ = StaParams{};
                dtim_count_ = 0;
                dtim_period_ = 1;
                beacon_tsf_ = 0;
                beacon_gp2_ = 0;
                tx_reset_ring();
                log("iwx: left");
                return;
            }
            u8 payload[kDefCmdPayloadSize]{};
            u32 id = 0;
            u32 bytes = 0;
            if (!build_leave_step(link_stage_, id, payload, bytes)) {
                ++link_stage_;
                continue;
            }
            if (!script_.push(id, payload, bytes)) {
                fail_link("leave", "failed, status queue full");
            }
            return;
        }
        return;
    }
}

void Core::service_link(u64 now) {
    if (tx_queued_ != 0 && now >= tx_progress_us_ &&
        now - tx_progress_us_ >= kTxStallUs) {
        error_restart(now, "transmit queue stuck");
        return;
    }
    if (leave_pending_ && commands_idle()) {
        leave_pending_ = false;
        joined_ = false;
        link_op_ = LinkOp::Leave;
        link_stage_ = 0;
        drain_since_us_ = 0;
    }
    // The goodbye the station has just queued goes out before the flush.
    if (link_op_ == LinkOp::Leave && link_stage_ == 0 && tx_queued_ != 0) {
        if (drain_since_us_ == 0) {
            drain_since_us_ = now;
        }
        if (now - drain_since_us_ < kDrainUs) {
            return;
        }
    }
    // Associated before any beacon was heard: the first one carries the
    // timing the firmware could not be given.
    if (timing_stale_ && beacon_seen_ && associated_ &&
        link_op_ == LinkOp::None && commands_idle()) {
        mac_ctx_cmd cmd{};
        const u32 size = mac_context(sta_, kFwCtxtActionModify, true, cmd);
        if (script_.push(wide_id(kLongGroup, kMacContextCmd), &cmd, size)) {
            timing_stale_ = false;
            link_op_ = LinkOp::Timing;
        }
        return;
    }
    if (scan_active_ && now >= scan_started_us_ &&
        now - scan_started_us_ >= kScanTimeoutUs) {
        if (commands_idle()) {
            umac_scan_abort abort{};
            const u32 bytes = scan_abort(abort);
            if (script_.push(wide_id(kLongGroup, kScanAbortUmac), &abort,
                             bytes)) {
                log("iwx: scan timeout, sending SCAN_ABORT_UMAC");
                scan_active_ = false;
            }
        }
    }
    if (link_op_ == LinkOp::Join && link_stage_ >= 8) {
        const bool notified = join_notif_seen_;
        const bool timed_out =
            now >= link_wait_started_us_ &&
            now - link_wait_started_us_ >= kSessionWaitUs;
        if (notified || timed_out) {
            if (!notified) {
                log("iwx: SESSION_PROTECTION notification timeout");
            }
            finish_join(now);
        }
        return;
    }
    if (link_op_ != LinkOp::None && commands_idle()) {
        push_link_step(now);
    }
}

}

