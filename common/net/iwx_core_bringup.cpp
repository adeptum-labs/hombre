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

#include "iwx_core.hpp"

#include "iwx_core_detail.hpp"

#include <cstring>

namespace hombre::net::iwx {

namespace {

constexpr u32 kCopyChunkBytes = 131072;
constexpr u32 kRxBuffersPerTick = 64;
constexpr u32 kMacShadowRegCtrlBits = 0x800fffffu;
constexpr u32 kCapaCtkillByFw = 74;
constexpr u32 kRuntimeLockUs = 150000;
constexpr u64 kCommandUs = 1000000;
constexpr u64 kInitCompleteUs = 2000000;
constexpr u64 kWaitedUs = 1000000;

}

void Core::log_step(Step step) {
    log(Line().text("iwx: step ").text(step_name(step)).finish());
}

void Core::fail_step(const char* step, const char* why) {
    log(Line().text("iwx: ").text(step).text(" failed: ").text(why).finish());
    if (nic_locked_) {
        nic_unlock();
    }
    in_flight_ = false;
    state_ = wifi::RadioState::Failed;
    step_ = Step::Failed;
    phase_ = 0;
}

void Core::log_command(u32 id, const char* status) {
    log(Line().text("iwx: command ")
            .text(command_name(id))
            .text(" ")
            .text(status)
            .finish());
}

void Core::fail_command(const char* name, const char* status) {
    log(Line().text("iwx: command ")
            .text(name != nullptr ? name : command_name(cmd_wide_id_))
            .text(" ")
            .text(status)
            .finish());
    if (nic_locked_) {
        nic_unlock();
    }
    in_flight_ = false;
    script_.clear();
    state_ = wifi::RadioState::Failed;
    step_ = Step::Failed;
    phase_ = 0;
}

const char* Core::command_name(u32 id) const {
    const u8 group = static_cast<u8>((id >> 8) & 0xffu);
    const u8 opcode = static_cast<u8>(id & 0xffu);
    if (group == kRegulatoryAndNvmGroup) {
        if (opcode == kNvmAccessComplete) {
            return "NVM_ACCESS_COMPLETE";
        }
        if (opcode == kNvmGetInfo) {
            return "NVM_GET_INFO";
        }
    }
    if (group == kSystemGroup) {
        if (opcode == kInitExtendedCfgCmd) {
            return "INIT_EXTENDED_CFG";
        }
        if (opcode == kSocConfigurationCmd) {
            return "SOC_CONFIGURATION";
        }
    }
    if (group == kDataPathGroup) {
        if (opcode == kRlcConfigCmd) {
            return "RLC_CONFIG";
        }
        if (opcode == kScdQueueConfigCmd) {
            return "SCD_QUEUE_CONFIG";
        }
        if (opcode == kTlcMngConfigCmd) {
            return "TLC_MNG_CONFIG";
        }
        if (opcode == kDqaEnableCmd) {
            return "DQA_ENABLE";
        }
    }
    if (group == kPhyOpsGroup && opcode == kTempReportingThresholdsCmd) {
        return "TEMP_REPORTING_THRESHOLDS";
    }
    if (group == kMacConfGroup && opcode == kSessionProtectionCmd) {
        return "SESSION_PROTECTION";
    }
    if (group == kLongGroup && opcode == kScanCfgCmd) {
        return "SCAN_CFG";
    }
    switch (opcode) {
    case kTxAntConfigurationCmd: return "TX_ANT_CONFIG";
    case kBtConfig: return "BT_CONFIG";
    case kLtrConfig: return "LTR_CONFIG";
    case kPowerTableCmd: return "POWER_TABLE";
    case kMccUpdateCmd: return "MCC_UPDATE";
    case kReplyBeaconFilteringCmd: return "BEACON_FILTER";
    case kPhyConfigurationCmd: return "PHY_CONFIGURATION";
    case kScanReqUmac: return "SCAN_REQ_UMAC";
    case kScanAbortUmac: return "SCAN_ABORT_UMAC";
    case kPhyContextCmd: return "PHY_CONTEXT";
    case kMacContextCmd: return "MAC_CONTEXT";
    case kBindingContextCmd: return "BINDING";
    case kAddSta: return "ADD_STA";
    case kRemoveSta: return "REMOVE_STA";
    case kTxpathFlush: return "TX_PATH_FLUSH";
    case kMcastFilterCmd: return "MCAST_FILTER";
    case kMacPmPowerTable: return "MAC_PM_POWER_TABLE";
    case kReplySfCfgCmd: return "SF_CFG";
    case kStatisticsCmd: return "STATISTICS_CMD";
    default: return "command";
    }
}

u32 Core::fw_valid_tx_ant() const {
    u32 ant = (fw_info_.phy_sku & kFwPhyCfgTxChain) >> kFwPhyCfgTxChainPos;
    if (nvm_.valid_tx_ant != 0) {
        ant &= nvm_.valid_tx_ant;
    }
    return ant;
}

u32 Core::fw_valid_rx_ant() const {
    u32 ant = (fw_info_.phy_sku & kFwPhyCfgRxChain) >> kFwPhyCfgRxChainPos;
    if (nvm_.valid_rx_ant != 0) {
        ant &= nvm_.valid_rx_ant;
    }
    return ant;
}

void Core::reset_software() {
    nic_locked_ = false;
    alive_seen_ = false;
    alive_notif_ = false;
    alive_ = AliveInfo{};
    rate_n_flags_version_ = 1;
    init_complete_ = false;
    nvm_ = NvmInfo{};
    channel_count_ = 0;
    if (rings_.virt != nullptr && layout_.pages != 0) {
        std::memset(rings_.virt + layout_.rx_used_ring + kRxStatusOffset, 0,
                    sizeof(rb_status));
    }
    rx_cur_ = 0;
    script_.clear();
    cmd_cur_ = 0;
    cmd_slot_ = 0;
    in_flight_ = false;
    cmd_started_us_ = 0;
    cmd_wide_id_ = 0;
    std::memset(cmd_narrow_, 0, sizeof cmd_narrow_);
    last_reply_wide_ = 0;
    reply_len_ = 0;
    fw_copied_ = 0;
    phase_ = 0;
    attempts_ = 0;
    reset_link_state();
    quiesced_ = false;
}

void Core::enter(Step next, u64 now) {
    step_ = next;
    step_since_us_ = now;
    phase_since_us_ = now;
    phase_ = 0;
    attempts_ = 0;
    log_step(next);
}

void Core::begin_bringup(u64 now) {
    reset_software();
    state_ = wifi::RadioState::Starting;
    enter(Step::Prepare, now);
}

bool Core::timed_out(u64 now) const {
    const u64 limit = step_limit(step_);
    return limit != 0 && now >= step_since_us_ && now - step_since_us_ >= limit;
}

u64 Core::step_limit(Step step) const {
    switch (step) {
    case Step::Prepare: return 5000000;
    case Step::PersistenceBit: return 500000;
    case Step::SwReset: return 100000;
    case Step::ApmInit: return 500000;
    case Step::ClockWait: return 25000;
    case Step::MsiMode: return kRuntimeLockUs;
    case Step::RfKillCheck: return 500000;
    case Step::CopySections: return 5000000;
    case Step::NicInit: return 1000000;
    case Step::ContextInfo: return 500000;
    case Step::WaitAlive: return kWaitedUs;
    case Step::FillRx: return 500000;
    case Step::WaitAliveNotif: return kWaitedUs;
    case Step::PostAlive: return 500000;
    case Step::InitConfig: return 500000;
    case Step::WaitInitComplete: return kInitCompleteUs;
    case Step::NvmGetInfo: return 5000000;
    case Step::Runtime: return 20000000;
    default: return 0;
    }
}

bool Core::commands_idle() const {
    return !in_flight_ && script_.count() == 0;
}

bool Core::push_command(u32 id, const void* payload, u32 bytes) {
    if (!script_.push(id, payload, bytes)) {
        fail_step(step_name(step_), "command queue full");
        return false;
    }
    return true;
}

void Core::submit_command(u64 now) {
    if (in_flight_ || script_.count() == 0) {
        return;
    }
    const CommandScript::Entry* const entry = script_.front();
    if (entry == nullptr) {
        return;
    }
    const u32 id = entry->wide_id;
    const u32 bytes = entry->bytes;
    const u32 slot = cmd_cur_;
    bool narrow = false;
    u32 total = 0;
    u64 slot_phys = 0;
    if (entry->large) {
        if (bytes > kRbufSize - sizeof(cmd_header_wide)) {
            fail_command(command_name(id), "failed, status bad length");
            return;
        }
        u8* const large = rings_.virt + layout_.large_command;
        for (u32 i = bytes; i > 0; --i) {
            large[sizeof(cmd_header_wide) + i - 1] = large[i - 1];
        }
        cmd_header_wide header{};
        const u8 original_group = static_cast<u8>((id >> 8) & 0xffu);
        header.opcode = static_cast<u8>(id & 0xffu);
        narrow = original_group == kLegacyGroup;
        header.group_id = narrow ? kLongGroup : original_group;
        header.idx = static_cast<u8>(slot);
        header.qid = kDqaCmdQueue;
        header.length = static_cast<u16>(bytes);
        header.reserved = 0;
        header.version = static_cast<u8>(id >> 16);
        std::memcpy(large, &header, sizeof header);
        total = static_cast<u32>(sizeof header) + bytes;
        slot_phys = rings_.phys + layout_.large_command;
    } else {
        if (bytes > kDefCmdPayloadSize) {
            fail_command(command_name(id), "failed, status bad length");
            return;
        }
        const u64 offset =
            static_cast<u64>(slot) * static_cast<u64>(sizeof(device_cmd));
        u8* const slot_buf = rings_.virt + layout_.queue0_slots + offset;
        slot_phys = rings_.phys + layout_.queue0_slots + offset;
        total = frame_command(slot_buf, id, kDqaCmdQueue,
                              static_cast<u8>(slot), entry->payload, bytes,
                              narrow);
    }
    if (total == 0) {
        fail_command(command_name(id), "failed, status frame");
        return;
    }
    tfh_tfd tfd{};
    command_tbs(tfd, slot_phys, total);
    const u64 tfd_offset =
        static_cast<u64>(slot) * static_cast<u64>(sizeof(tfh_tfd));
    std::memcpy(rings_.virt + layout_.queue0_tfd + tfd_offset, &tfd, sizeof tfd);
    cmd_narrow_[slot] = narrow;
    cmd_slot_ = slot;
    cmd_wide_id_ = id;
    in_flight_ = true;
    cmd_started_us_ = now;
    last_reply_wide_ = 0;
    reply_len_ = 0;
    script_.pop();
    cmd_cur_ = (slot + 1u) & (kTxRingCount - 1u);
    doorbell_write(kHbusTargWrptr,
                   (static_cast<u32>(kDqaCmdQueue) << kHbusTargWrptrQShift) |
                       cmd_cur_);
}

void Core::run_commands(u64 now) {
    if (state_ == wifi::RadioState::Failed ||
        state_ == wifi::RadioState::SwitchedOff) {
        return;
    }
    if (in_flight_) {
        if (now >= cmd_started_us_ && now - cmd_started_us_ >= kCommandUs) {
            // A card that stops answering once it runs is started again; one
            // that never came up is not.
            if (state_ == wifi::RadioState::Ready) {
                log_command(cmd_wide_id_, "timed out, status timeout");
                error_restart(now, "command timed out");
            } else {
                fail_command(command_name(cmd_wide_id_),
                             "timed out, status timeout");
            }
        }
        return;
    }
    submit_command(now);
}

void Core::handle_command_reply(const Packet& packet, u64 now) {
    if (!in_flight_) {
        log("iwx: ignored reply without a command");
        return;
    }
    if (packet.idx != static_cast<u8>(cmd_slot_)) {
        log("iwx: ignored reply with the wrong index");
        return;
    }
    const u32 done_id = cmd_wide_id_;
    const char* const name = command_name(done_id);
    const bool link = is_link_command(done_id);
    if ((packet.group & kCmdFailedMsk) != 0) {
        if (link) {
            in_flight_ = false;
            link_command_done(done_id, false, nullptr, 0, now);
            log_command(done_id, "failed, status 0x40");
            return;
        }
        fail_command(name, "failed, status 0x40");
        return;
    }
    if (packet.bytes > sizeof reply_) {
        if (link) {
            in_flight_ = false;
            link_command_done(done_id, false, nullptr, 0, now);
            log_command(done_id, "failed, status bad length");
            return;
        }
        fail_command(name, "failed, status bad length");
        return;
    }
    if (packet.bytes != 0 && packet.payload != nullptr) {
        std::memcpy(reply_, packet.payload, packet.bytes);
    }
    reply_len_ = packet.bytes;
    last_reply_wide_ = done_id;
    in_flight_ = false;
    // With LAR the firmware's regulatory answer, not the NVM, says which
    // channels may be used.
    if (done_id == wide_id(kLegacyGroup, kMccUpdateCmd) &&
        !apply_mcc_response(reply_, reply_len_, nvm_)) {
        log("iwx: MCC_UPDATE reply not understood");
    }
    if (link) {
        const char* const status =
            link_command_done(done_id, true, reply_, reply_len_, now);
        log_command(done_id, status != nullptr ? status : "ok");
        return;
    }
    log_command(done_id, "ok");
}

void Core::handle_notification(const Packet& packet, u64 now) {
    if (packet.code == kAlive && packet.group == kLegacyGroup) {
        AliveInfo info{};
        if (!parse_alive(packet.payload, packet.bytes, info)) {
            fail_step(step_name(step_), "short ALIVE notification");
            return;
        }
        if (info.status != kAliveStatusOk) {
            fail_step(step_name(step_), "ALIVE status");
            return;
        }
        alive_ = info;
        alive_notif_ = true;
        log(Line().text("iwx: ALIVE notification, error tables ")
                .hex(info.lmac_error_table[0])
                .text(" ")
                .hex(info.umac_error_table)
                .finish());
        return;
    }
    if (packet.code == kInitCompleteNotif && packet.group == kLegacyGroup) {
        if (!parse_init_complete(packet.payload, packet.bytes)) {
            fail_step(step_name(step_), "short INIT_COMPLETE_NOTIF");
            return;
        }
        init_complete_ = true;
        log("iwx: notification INIT_COMPLETE_NOTIF");
        return;
    }
    if (handle_link_notification(packet, now)) {
        return;
    }
    log(Line().text("iwx: notification ")
            .hex(packet.code)
            .text("/")
            .hex(packet.group)
            .finish());
}

bool Core::handle_packet(const Packet& packet, u64 now) {
    if (state_ == wifi::RadioState::Failed) {
        return true;
    }
    if (packet.qid == kDqaCmdQueue) {
        handle_command_reply(packet, now);
        return true;
    }
    if (packet.code == kReplyRxMpduCmd) {
        return handle_rx_mpdu(packet, now);
    }
    handle_notification(packet, now);
    return true;
}

bool Core::process_rx(u64 now) {
    const u8* const status_at =
        rings_.virt + layout_.rx_used_ring + kRxStatusOffset;
    const volatile u16* const closed_at =
        reinterpret_cast<const volatile u16*>(status_at);
    const u32 closed =
        static_cast<u32>(*closed_at) & 0xfffu & (kRxMqRingCount - 1u);
    if (closed == rx_cur_) {
        return true;
    }
    u32 processed = 0;
    while (rx_cur_ != closed && processed < kRxBuffersPerTick) {
        const u8* const buffer =
            rings_.virt + layout_.rx_buffers +
            static_cast<u64>(rx_cur_) * static_cast<u64>(kRbufSize);
        const volatile u8* const source = buffer;
        for (u32 i = 0; i < kRbufSize; ++i) {
            rx_scratch_[i] = source[i];
        }
        compiler_barrier();
        const u32 skip = rx_resume_;
        u32 index = 0;
        u32 next = skip;
        bool stalled = false;
        bool failed = false;
        walk_buffer(rx_scratch_, cmd_narrow_,
                    [&](const Packet& packet) {
                        const u32 at = index++;
                        if (stalled || failed) {
                            return;
                        }
                        if (at < skip) {
                            return;
                        }
                        if (!handle_packet(packet, now)) {
                            stalled = true;
                            return;
                        }
                        if (state_ == wifi::RadioState::Failed) {
                            failed = true;
                            return;
                        }
                        next = at + 1u;
                    });
        if (failed || state_ == wifi::RadioState::Failed) {
            return false;
        }
        if (stalled) {
            rx_resume_ = next;
            break;
        }
        rx_resume_ = 0;
        rx_cur_ = (rx_cur_ + 1u) & (kRxMqRingCount - 1u);
        ++processed;
    }
    if (processed != 0) {
        doorbell_write(kRfhQ0FrbdcbWidxTrg, widx_after(rx_cur_));
    }
    return true;
}

bool Core::check_interrupts(u64 now) {
    const u32 causes = read(kCsrInt);
    if (causes == 0xffffffffu ||
        (causes & 0xfffffff0u) == 0xa5a5a5a0u) {
        log("iwx: card gone");
        if (nic_locked_) {
            nic_locked_ = false;
        }
        in_flight_ = false;
        state_ = wifi::RadioState::Failed;
        step_ = Step::Failed;
        return false;
    }
    const u32 fh = read(kCsrFhIntStatus);
    write(kCsrInt, causes);
    write(kCsrFhIntStatus, fh);
    if ((causes & kCsrIntBitAlive) != 0) {
        alive_seen_ = true;
    }
    if ((causes & kCsrIntBitRfKill) != 0) {
        const u32 gp = read(kCsrGpCntrl);
        if ((gp & kCsrGpCntrlRegFlagHwRfKillSw) == 0) {
            switch_off(now);
            return false;
        }
    }
    if ((causes & kCsrIntBitSwErr) != 0) {
        log("iwx: firmware error");
        error_restart(now, "firmware error");
        return false;
    }
    if ((causes & kCsrIntBitHwErr) != 0) {
        stop_for_good("hardware error");
        return false;
    }
    return process_rx(now);
}

void Core::switch_off(u64 now) {
    log("iwx: radio switched off by its switch");
    switch_on_ = false;
    stop_device_sync();
    reset_software();
    // The reset drops the enable that lets the switch still be read.
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagRfkillWakeL1aEn);
    state_ = wifi::RadioState::SwitchedOff;
    step_ = Step::SwitchedOff;
    phase_ = 0;
    step_since_us_ = now;
    phase_since_us_ = now;
}

void Core::poll_switch(u64 now) {
    const u32 gp = read(kCsrGpCntrl);
    if (gp == 0xffffffffu) {
        fail_step("SwitchedOff", "card gone");
        return;
    }
    if ((gp & kCsrGpCntrlRegFlagHwRfKillSw) != 0) {
        log("iwx: radio switch on");
        switch_on_ = true;
        begin_bringup(now);
    }
}

void Core::step_prepare(u64 now) {
    if (timed_out(now)) {
        fail_step("Prepare", "timed out");
        return;
    }
    if (phase_ == 0) {
        phase_ = 1;
        phase_since_us_ = now;
        set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady);
        if (quick_bit(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady,
                      kCsrHwIfConfigRegBitNicReady)) {
            set_bits(kCsrMboxSetReg, kCsrMboxSetRegOsAlive);
            prepared(now);
            return;
        }
        set_bits(kCsrDbgLinkPwrMgmtReg, kCsrResetLinkPwrMgmtDisabled);
        return;
    }
    if (phase_ == 1) {
        if (now < phase_since_us_ || now - phase_since_us_ < kPrepareDelayUs) {
            return;
        }
        attempts_ = 0;
        phase_ = 2;
        phase_since_us_ = now;
        set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegPrepare);
        try_hw_ready(now);
        return;
    }
    if (phase_ == 2) {
        if (try_hw_ready(now)) {
            return;
        }
        if (now >= phase_since_us_ &&
            now - phase_since_us_ >= kPrepareAttemptUs) {
            if (attempts_ + 1 >= kPrepareAttempts) {
                fail_step("Prepare", "timed out");
                return;
            }
            phase_ = 3;
            phase_since_us_ = now;
        }
        return;
    }
    if (phase_ == 3) {
        if (now < phase_since_us_ || now - phase_since_us_ < kPrepareRetryDelayUs) {
            return;
        }
        ++attempts_;
        phase_ = 2;
        phase_since_us_ = now;
        set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegPrepare);
        try_hw_ready(now);
    }
}

bool Core::try_hw_ready(u64 now) {
    set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady);
    if (!quick_bit(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady,
                   kCsrHwIfConfigRegBitNicReady)) {
        return false;
    }
    set_bits(kCsrMboxSetReg, kCsrMboxSetRegOsAlive);
    prepared(now);
    return true;
}

void Core::prepared(u64 now) {
    enter(Step::PersistenceBit, now);
}

void Core::step_persistence(u64 now) {
    (void)now;
    const u32 hpm = read_prph(kHpmDebug);
    if (hpm != 0xa5a5a5a0u && (hpm & kPersistenceBit) != 0) {
        const u32 wprot = read_prph(kPregPrphWprot22000);
        if ((wprot & kPregWfpmAccess) != 0) {
            fail_step("PersistenceBit", "cannot clear");
            return;
        }
        write_prph(kHpmDebug, hpm & ~kPersistenceBit);
    }
    enter(Step::SwReset, now);
}

void Core::step_sw_reset(u64 now) {
    if (phase_ == 0) {
        set_bits(kCsrReset, kCsrResetRegFlagSwReset);
        phase_ = 1;
        phase_since_us_ = now;
        return;
    }
    if (now >= phase_since_us_ && now - phase_since_us_ >= kSwResetUs) {
        enter(Step::ApmInit, now);
    }
}

void Core::step_apm_init(u64 now) {
    set_bits(kCsrGioChickenBits, kCsrGioChickenBitsRegBitL1aNoL0sRx);
    set_bits(kCsrDbgHpetMemReg, kCsrDbgHpetMemRegVal);
    set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitHapWakeL1a);
    apm_config();
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagInitDone);
    enter(Step::ClockWait, now);
}

void Core::step_clock_wait(u64 now) {
    if ((read(kCsrGpCntrl) & kCsrGpCntrlRegFlagMacClockReady) != 0) {
        enter(Step::MsiMode, now);
        return;
    }
    if (timed_out(now)) {
        fail_step("ClockWait", "timed out");
    }
}

void Core::step_msi_mode(u64 now) {
    if (!nic_lock_quick()) {
        if (timed_out(now)) {
            fail_step("MsiMode", "no NIC lock");
        }
        return;
    }
    write_prph(kUregChick, kUregChickMsiEnable);
    nic_unlock();
    enter(Step::RfKillCheck, now);
}

void Core::step_rfkill(u64 now) {
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagRfkillWakeL1aEn);
    const u32 gp = read(kCsrGpCntrl);
    switch_on_ = (gp & kCsrGpCntrlRegFlagHwRfKillSw) != 0;
    if (!switch_on_) {
        switch_off(now);
        return;
    }
    enter(Step::CopySections, now);
}

void Core::step_copy_sections(u64 now) {
    if (fw_copied_ >= fw_total_) {
        enter(Step::NicInit, now);
        return;
    }
    if (timed_out(now)) {
        fail_step("CopySections", "timed out");
        return;
    }
    const u32 remaining = fw_total_ - fw_copied_;
    const u32 want =
        remaining < kCopyChunkBytes ? remaining : kCopyChunkBytes;
    const u32 copied = copy_sections(fw_file_, fw_info_, fw_layout_, fw_.virt,
                                     fw_copied_, want);
    if (copied == 0) {
        fail_step("CopySections", "no progress");
        return;
    }
    fw_copied_ += copied;
    log(Line().text("iwx: CopySections ")
            .dec(copied)
            .text(" bytes")
            .finish());
    if (fw_copied_ >= fw_total_) {
        enter(Step::NicInit, now);
    }
}

void Core::step_nic_init(u64 now) {
    write(kCsrInt, 0xffffffffu);
    write(kCsrIntMask, 0);
    write(kCsrInt, 0xffffffffu);
    write(kCsrFhIntStatus, 0xffffffffu);
    write(kCsrUcodeDrvGp1Clr, kCsrUcodeSwBitRfkill);
    write(kCsrUcodeDrvGp1Clr, kCsrUcodeDrvGp1BitCmdBlocked);
    write(kCsrInt, 0xffffffffu);
    set_bits(kCsrGioChickenBits, kCsrGioChickenBitsRegBitL1aNoL0sRx);
    set_bits(kCsrDbgHpetMemReg, kCsrDbgHpetMemRegVal);
    set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitHapWakeL1a);
    apm_config();
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagInitDone);
    if (!quick_bit(kCsrGpCntrl, kCsrGpCntrlRegFlagMacClockReady,
                   kCsrGpCntrlRegFlagMacClockReady)) {
        fail_step("NicInit", "clock not ready");
        return;
    }
    const u32 phy = fw_info_.phy_sku;
    const u32 radio_type = (phy & kFwPhyCfgRadioType) >> kFwPhyCfgRadioTypePos;
    const u32 radio_step = (phy & kFwPhyCfgRadioStep) >> kFwPhyCfgRadioStepPos;
    const u32 radio_dash = (phy & kFwPhyCfgRadioDash) >> kFwPhyCfgRadioDashPos;
    u32 reg_val = 0;
    reg_val |= csr_hw_rev_step(hw_rev_) << kCsrHwIfConfigRegPosMacStep;
    reg_val |= csr_hw_rev_dash(hw_rev_) << kCsrHwIfConfigRegPosMacDash;
    reg_val |= radio_type << kCsrHwIfConfigRegPosPhyType;
    reg_val |= radio_step << kCsrHwIfConfigRegPosPhyStep;
    reg_val |= radio_dash << kCsrHwIfConfigRegPosPhyDash;
    const u32 mask = kCsrHwIfConfigRegMskMacDash |
                     kCsrHwIfConfigRegMskMacStep |
                     kCsrHwIfConfigRegMskPhyStep |
                     kCsrHwIfConfigRegMskPhyDash |
                     kCsrHwIfConfigRegMskPhyType |
                     kCsrHwIfConfigRegBitRadioSi |
                     kCsrHwIfConfigRegBitMacSi;
    u32 val = read(kCsrHwIfConfigReg);
    val &= ~mask;
    val |= reg_val;
    write(kCsrHwIfConfigReg, val);
    write(kCsrIntCoalescing, kHostIntTimeoutDef);
    set_bits(kCsrMacShadowRegCtrl, kMacShadowRegCtrlBits);
    enter(Step::ContextInfo, now);
}

void Core::step_context_info(u64 now) {
    if (phase_ == 0) {
        context_info ci{};
        fill_context_info(ci, static_cast<u16>(hw_rev_), rings_, layout_, fw_,
                          fw_layout_, fw_info_);
        std::memcpy(rings_.virt + layout_.context_info, &ci, sizeof ci);
        const u64 address = rings_.phys + layout_.context_info;
        write(kCsrCtxtInfoBa, static_cast<u32>(address));
        write(kCsrCtxtInfoBa + 4, static_cast<u32>(address >> 32));
        phase_ = 1;
        return;
    }
    if (!nic_lock_quick()) {
        if (timed_out(now)) {
            fail_step("ContextInfo", "no NIC lock");
        }
        return;
    }
    const u32 ltr_val =
        kCsrLtrLongValAdNoSnoopReq |
        ((kCsrLtrLongValAdScaleUsec << kCsrLtrLongValAdNoSnoopScaleShift) &
         kCsrLtrLongValAdNoSnoopScaleMask) |
        ((250u << kCsrLtrLongValAdNoSnoopValShift) &
         kCsrLtrLongValAdNoSnoopValMask) |
        kCsrLtrLongValAdSnoopReq |
        ((kCsrLtrLongValAdScaleUsec << kCsrLtrLongValAdSnoopScaleShift) &
         kCsrLtrLongValAdSnoopScaleMask) |
        (250u & kCsrLtrLongValAdSnoopVal);
    write(kCsrLtrLongValAd, ltr_val);
    write_prph(kUregCpuInitRun, 1);
    nic_unlock();
    enter(Step::WaitAlive, now);
}

void Core::step_wait_alive(u64 now) {
    if (alive_seen_) {
        enter(Step::FillRx, now);
        return;
    }
    if (timed_out(now)) {
        fail_step("WaitAlive", "timed out");
    }
}

void Core::step_fill_rx(u64 now) {
    u8* const status_at =
        rings_.virt + layout_.rx_used_ring + kRxStatusOffset;
    std::memset(status_at, 0, sizeof(rb_status));
    volatile u64* const free =
        reinterpret_cast<volatile u64*>(rings_.virt + layout_.rx_free_ring);
    for (u32 i = 0; i < kRxMqRingCount; ++i) {
        const u64 phys =
            rings_.phys + layout_.rx_buffers +
            static_cast<u64>(i) * static_cast<u64>(kRbufSize);
        free[i] = free_rbd(phys, i);
    }
    rx_cur_ = 0;
    doorbell_write(kRfhQ0FrbdcbWidxTrg, 8);
    enter(Step::WaitAliveNotif, now);
}

void Core::step_wait_alive_notif(u64 now) {
    if (alive_notif_) {
        enter(Step::PostAlive, now);
        return;
    }
    if (timed_out(now)) {
        fail_step("WaitAliveNotif", "timed out");
    }
}

void Core::step_post_alive(u64 now) {
    const u8 version = notif_version(fw_info_, kLongGroup, kTxCmd);
    rate_n_flags_version_ =
        version != kCmdVerUnknown && version > 6 ? 2u : 1u;
    log(Line().text("iwx: TX rate flags version ")
            .dec(rate_n_flags_version_)
            .finish());
    enter(Step::InitConfig, now);
}

void Core::step_init_config(u64 now) {
    init_extended_cfg_cmd cfg{};
    const u32 cfg_size = init_extended_cfg(cfg);
    if (!push_command(wide_id(kSystemGroup, kInitExtendedCfgCmd), &cfg,
                      cfg_size)) {
        return;
    }
    nvm_access_complete_cmd nvm_cmd{};
    const u32 nvm_size = nvm_access_complete(nvm_cmd);
    if (!push_command(wide_id(kRegulatoryAndNvmGroup, kNvmAccessComplete),
                      &nvm_cmd, nvm_size)) {
        return;
    }
    init_complete_ = false;
    enter(Step::WaitInitComplete, now);
}

void Core::step_wait_init_complete(u64 now) {
    if (commands_idle()) {
        if (init_complete_) {
            struct nvm_get_info cmd{};
            const u32 size = nvm_get_info(cmd);
            if (!push_command(wide_id(kRegulatoryAndNvmGroup, kNvmGetInfo),
                              &cmd, size)) {
                return;
            }
            enter(Step::NvmGetInfo, now);
            return;
        }
    }
    if (timed_out(now)) {
        fail_step("WaitInitComplete", "timed out");
    }
}

void Core::step_nvm_get_info(u64 now) {
    if (!commands_idle()) {
        if (timed_out(now)) {
            fail_step("NvmGetInfo", "timed out");
        }
        return;
    }
    const u32 id = wide_id(kRegulatoryAndNvmGroup, kNvmGetInfo);
    if (last_reply_wide_ != id) {
        fail_step("NvmGetInfo", "missing reply");
        return;
    }
    if (!parse_nvm_info(reply_, reply_len_, nvm_)) {
        fail_command(command_name(id), "failed, status bad reply");
        return;
    }
    enter(Step::Runtime, now);
}

void Core::step_runtime(u64 now) {
    if (phase_ == 0) {
        if (!nic_lock_quick()) {
            if (now >= step_since_us_ &&
                now - step_since_us_ >= kRuntimeLockUs) {
                fail_step("Runtime", "no NIC lock");
            }
            return;
        }
        phase_ = 1;
        const u8 tx_ant = static_cast<u8>(fw_valid_tx_ant());
        const u8 rx_ant = static_cast<u8>(fw_valid_rx_ant());
        tx_ant_cfg_cmd tx{};
        u32 size = tx_ant_config(tx_ant, tx);
        if (!push_command(wide_id(kLegacyGroup, kTxAntConfigurationCmd), &tx,
                          size)) {
            return;
        }
        bt_coex_cmd bt{};
        size = bt_config(bt);
        if (!push_command(wide_id(kLegacyGroup, kBtConfig), &bt, size)) {
            return;
        }
        soc_configuration_cmd soc{};
        size = soc_configuration(soc);
        if (!push_command(wide_id(kSystemGroup, kSocConfigurationCmd), &soc,
                          size)) {
            return;
        }
        if (ltr_enabled_) {
            ltr_config_cmd ltr{};
            size = ltr_config(ltr);
            if (!push_command(wide_id(kLegacyGroup, kLtrConfig), &ltr, size)) {
                return;
            }
        }
        if (has_capa(fw_info_, kCapaCtkillByFw)) {
            temp_report_ths_cmd temp{};
            size = temp_report_ths(temp);
            if (!push_command(
                    wide_id(kPhyOpsGroup, kTempReportingThresholdsCmd), &temp,
                    size)) {
                return;
            }
        }
        device_power_cmd power{};
        size = device_power(power);
        if (!push_command(wide_id(kLegacyGroup, kPowerTableCmd), &power,
                          size)) {
            return;
        }
        if (nvm_.lar_enabled) {
            mcc_update_cmd mcc{};
            size = mcc_update("ZZ", mcc);
            if (!push_command(wide_id(kLegacyGroup, kMccUpdateCmd), &mcc,
                              size)) {
                return;
            }
        }
        scan_config scan{};
        u8 own[6]{};
        if (mac_known_) {
            std::memcpy(own, mac_, sizeof own);
        }
        size = scan_config_reduced(own, tx_ant, rx_ant, scan);
        if (!push_command(wide_id(kLongGroup, kScanCfgCmd), &scan, size)) {
            return;
        }
        beacon_filter_cmd filter{};
        size = beacon_filter_disabled(filter);
        if (!push_command(wide_id(kLegacyGroup, kReplyBeaconFilteringCmd),
                          &filter, size)) {
            return;
        }
        return;
    }
    if (commands_idle()) {
        finish_ready(now);
        return;
    }
    if (timed_out(now)) {
        fail_step("Runtime", "timed out");
    }
}

void Core::finish_ready(u64 now) {
    if (!mac_known_) {
        read_csr_mac();
    }
    if (nic_locked_) {
        nic_unlock();
    }
    fill_radio_channels();
    state_ = wifi::RadioState::Ready;
    enter(Step::Ready, now);
    log(Line().text("iwx: Ready, ")
            .dec(channel_count_)
            .text(" channels")
            .finish());
}

void Core::run_step(u64 now) {
    switch (step_) {
    case Step::Prepare: step_prepare(now); break;
    case Step::PersistenceBit: step_persistence(now); break;
    case Step::SwReset: step_sw_reset(now); break;
    case Step::ApmInit: step_apm_init(now); break;
    case Step::ClockWait: step_clock_wait(now); break;
    case Step::MsiMode: step_msi_mode(now); break;
    case Step::RfKillCheck: step_rfkill(now); break;
    case Step::CopySections: step_copy_sections(now); break;
    case Step::NicInit: step_nic_init(now); break;
    case Step::ContextInfo: step_context_info(now); break;
    case Step::WaitAlive: step_wait_alive(now); break;
    case Step::FillRx: step_fill_rx(now); break;
    case Step::WaitAliveNotif: step_wait_alive_notif(now); break;
    case Step::PostAlive: step_post_alive(now); break;
    case Step::InitConfig: step_init_config(now); break;
    case Step::WaitInitComplete: step_wait_init_complete(now); break;
    case Step::NvmGetInfo: step_nvm_get_info(now); break;
    case Step::Runtime: step_runtime(now); break;
    default: break;
    }
}

wifi::RadioState Core::service(u64 now) {
    if (!attached_ || !have_firmware_) {
        return state_;
    }
    if (step_ == Step::Failed) {
        return state_;
    }
    if (step_ == Step::SwitchedOff) {
        poll_switch(now);
        return state_;
    }
    if (!check_interrupts(now)) {
        return state_;
    }
    if (step_ == Step::Idle) {
        if (state_ == wifi::RadioState::Starting) {
            begin_bringup(now);
        }
        return state_;
    }
    if (state_ == wifi::RadioState::Failed ||
        state_ == wifi::RadioState::SwitchedOff) {
        return state_;
    }
    run_step(now);
    if (state_ == wifi::RadioState::Failed ||
        state_ == wifi::RadioState::SwitchedOff) {
        return state_;
    }
    if (state_ == wifi::RadioState::Ready) {
        service_link(now);
    }
    run_commands(now);
    return state_;
}

wifi::RadioState Core::service_entry(void* ctx) {
    Core& self = *static_cast<Core*>(ctx);
    if (!self.attached_ || !self.have_firmware_ || self.rings_.virt == nullptr) {
        return self.state_;
    }
    return self.service(self.now_us());
}

bool Core::busy_entry(void* ctx) {
    return static_cast<Core*>(ctx)->busy();
}

bool Core::scan_entry(void* ctx, const wifi::Ssid* ssid) {
    return static_cast<Core*>(ctx)->scan(ssid);
}

bool Core::join_entry(void* ctx, const wifi::JoinParams& params) {
    return static_cast<Core*>(ctx)->join(params);
}

bool Core::associate_entry(void* ctx, const wifi::JoinParams& params) {
    return static_cast<Core*>(ctx)->associate(params);
}

bool Core::leave_entry(void* ctx) {
    return static_cast<Core*>(ctx)->leave();
}

bool Core::send_entry(void* ctx, const u8* frame, u32 bytes) {
    return static_cast<Core*>(ctx)->send(frame, bytes);
}

u32 Core::receive_entry(void* ctx, u8* out, u32 capacity, wifi::RxInfo& info) {
    return static_cast<Core*>(ctx)->receive(out, capacity, info);
}

u32 Core::missed_beacons_entry(void* ctx) {
    return static_cast<Core*>(ctx)->missed_beacons();
}

}
