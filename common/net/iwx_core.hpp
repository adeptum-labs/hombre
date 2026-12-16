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

#pragma once

#include "../types.hpp"
#include "iwx_bus.hpp"
#include "iwx_cmds.hpp"
#include "iwx_dma.hpp"
#include "iwx_fw.hpp"
#include "iwx_regs.hpp"
#include "iwx_rx.hpp"
#include "wifi_radio.hpp"

namespace hombre::net::iwx {

enum class Step : u8 {
    Idle,
    SwitchedOff,
    Restart,
    Prepare,
    PersistenceBit,
    SwReset,
    ApmInit,
    ClockWait,
    MsiMode,
    RfKillCheck,
    CopySections,
    NicInit,
    ContextInfo,
    WaitAlive,
    FillRx,
    WaitAliveNotif,
    PostAlive,
    InitConfig,
    WaitInitComplete,
    NvmGetInfo,
    Runtime,
    Ready,
    Failed,
};

const char* step_name(Step step);

class Core {
public:
    Core() = default;

    bool attach(const Bus& bus, const PciFacts& pci, DmaBlock rings);
    FwError take_firmware(const u8* file, u32 bytes, DmaBlock fw);
    wifi::Radio radio();
    bool quiesce();
    bool mac_ready() const { return mac_known_; }
    bool attached() const { return attached_; }
    Step step() const { return step_; }

private:
    static constexpr u32 kCommandResponseBytes = 1024;
    static constexpr u32 kRestartWindowUs = 60000000;
    static constexpr u32 kMaxRestarts = 3;

    enum class LinkOp : u8 { None, Join, Associate, Leave, Timing };

    static wifi::RadioState service_entry(void* ctx);
    static bool busy_entry(void* ctx);
    static bool scan_entry(void* ctx, const wifi::Ssid* ssid);
    static bool join_entry(void* ctx, const wifi::JoinParams& params);
    static bool associate_entry(void* ctx, const wifi::JoinParams& params);
    static bool leave_entry(void* ctx);
    static bool send_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity, wifi::RxInfo& info);
    static u32 missed_beacons_entry(void* ctx);
    static void refresh_entry(void* ctx, wifi::Radio& out);
    void copy_identity(wifi::Radio& out) const;

    u32 read(u32 reg);
    void write(u32 reg, u32 value);
    void set_bits(u32 reg, u32 bits);
    void clear_bits(u32 reg, u32 bits);
    u32 read_prph(u32 addr);
    void write_prph(u32 addr, u32 value);
    u32 read_mem(u32 addr);
    void write_mem32(u32 addr, u32 value);
    u64 now_us();
    void wait_us(u32 us);
    void compiler_barrier();
    void doorbell_write(u32 reg, u32 value);
    bool wait_bit(u32 reg, u32 bits, u32 mask, u64 timeout_us);
    bool quick_bit(u32 reg, u32 bits, u32 mask);

    bool prepare_sync();
    bool set_hw_ready_sync();
    bool apm_init_sync();
    bool clock_ready_sync();
    bool nic_lock_sync();
    bool nic_lock_quick();
    void nic_unlock();
    void apm_config();
    bool read_csr_mac();
    void fill_radio_channels();
    bool stop_device_sync();

    void log(const char* text);
    void log_step(Step step);
    void fail_step(const char* step, const char* why);
    void fail_command(const char* name, const char* status);

    void reset_software();
    void begin_bringup(u64 now);
    void enter(Step next, u64 now);
    bool timed_out(u64 now) const;
    u64 step_limit(Step step) const;
    wifi::RadioState service(u64 now);
    void run_step(u64 now);
    void step_prepare(u64 now);
    bool try_hw_ready(u64 now);
    void prepared(u64 now);
    void step_persistence(u64 now);
    void step_sw_reset(u64 now);
    void step_apm_init(u64 now);
    void step_clock_wait(u64 now);
    void step_msi_mode(u64 now);
    void step_rfkill(u64 now);
    void step_copy_sections(u64 now);
    void step_nic_init(u64 now);
    void step_context_info(u64 now);
    void step_wait_alive(u64 now);
    void step_fill_rx(u64 now);
    void step_wait_alive_notif(u64 now);
    void step_post_alive(u64 now);
    void step_init_config(u64 now);
    void step_wait_init_complete(u64 now);
    void step_nvm_get_info(u64 now);
    void step_runtime(u64 now);
    void finish_ready(u64 now);

    bool check_interrupts(u64 now);
    bool process_rx(u64 now);
    bool handle_packet(const Packet& packet, u64 now);
    void handle_notification(const Packet& packet, u64 now);
    void handle_command_reply(const Packet& packet, u64 now);
    bool handle_rx_mpdu(const Packet& packet, u64 now);
    void handle_tx_cmd(const Packet& packet, u64 now);
    void switch_off(u64 now);
    void poll_switch(u64 now);
    void log_error_tables();
    void error_restart(u64 now, const char* why);
    void stop_for_good(const char* why);

    bool push_command(u32 wide_id, const void* payload, u32 bytes);
    void run_commands(u64 now);
    void submit_command(u64 now);
    bool commands_idle() const;
    const char* command_name(u32 wide_id) const;
    void log_command(u32 wide_id, const char* status);
    u32 fw_valid_tx_ant() const;
    u32 fw_valid_rx_ant() const;

    bool busy() const;
    bool scan(const wifi::Ssid* ssid);
    bool join(const wifi::JoinParams& params);
    bool associate(const wifi::JoinParams& params);
    bool leave();
    bool send(const u8* frame, u32 bytes);
    u32 receive(u8* out, u32 capacity, wifi::RxInfo& info);
    u32 missed_beacons() const;

    bool is_link_command(u32 wide_id) const;
    const char* link_command_done(u32 wide_id, bool ok, const u8* data, u32 bytes,
                                  u64 now);
    void update_sta(const wifi::JoinParams& params);
    bool handle_link_notification(const Packet& packet, u64 now);
    void service_link(u64 now);
    void leave_stage_done(bool ok, const u8* data, u32 bytes);
    void push_link_step(u64 now);
    void reset_link_state();
    void reset_rx_queue();
    void finish_join(u64 now);
    void fail_link(const char* name, const char* status);
    bool build_leave_step(u32 step, u32& wide_id, u8* payload, u32& bytes);
    u32 build_join_step(u32 step, u32& wide_id, u8* payload);
    u32 build_associate_step(u32 step, u32& wide_id, u8* payload);
    void tx_reset_ring();
    bool tx_advance(u32 ssn);
    u32 lowest_basic_rate() const;

    Bus bus_{};
    PciFacts pci_{};
    DmaBlock rings_{nullptr, 0, 0};
    RingLayout layout_{};
    bool attached_ = false;
    bool have_firmware_ = false;
    u32 hw_rev_ = 0;
    bool ltr_enabled_ = false;
    bool nic_locked_ = false;
    bool switch_on_ = true;
    wifi::RadioState state_ = wifi::RadioState::NoCard;
    Step step_ = Step::Idle;
    u64 step_since_us_ = 0;
    u64 phase_since_us_ = 0;
    u32 phase_ = 0;
    u32 attempts_ = 0;

    const u8* fw_file_ = nullptr;
    u32 fw_bytes_ = 0;
    DmaBlock fw_{nullptr, 0, 0};
    FwInfo fw_info_{};
    FwLayout fw_layout_{};
    u32 fw_total_ = 0;
    u32 fw_copied_ = 0;
    bool alive_seen_ = false;
    bool alive_notif_ = false;
    AliveInfo alive_{};
    u32 rate_n_flags_version_ = 1;
    bool init_complete_ = false;
    NvmInfo nvm_{};

    u8 mac_[6]{};
    bool mac_known_ = false;
    wifi::RadioChannel channels_[wifi::kMaxChannels]{};
    u32 channel_count_ = 0;

    u32 rx_cur_ = 0;
    u8 rx_scratch_[kRbufSize]{};

    CommandScript script_{};
    u32 cmd_cur_ = 0;
    u32 cmd_slot_ = 0;
    bool in_flight_ = false;
    u64 cmd_started_us_ = 0;
    u32 cmd_wide_id_ = 0;
    bool cmd_narrow_[kTxRingCount]{};
    u32 last_reply_wide_ = 0;
    u32 reply_len_ = 0;
    u8 reply_[kCommandResponseBytes]{};

    bool quiesced_ = false;
    bool leave_pending_ = false;
    bool timing_stale_ = false;
    u32 last_gp2_ = 0;
    u64 drain_since_us_ = 0;
    u64 tx_progress_us_ = 0;
    u64 restarts_[3]{};
    u32 restart_count_ = 0;

    u32 rx_resume_ = 0;
    u16 frame_bytes_[kFrameQueueSlots]{};
    i8 frame_signal_[kFrameQueueSlots]{};
    u8 frame_channel_[kFrameQueueSlots]{};
    u32 frame_head_ = 0;
    u32 frame_count_ = 0;

    u32 tx_cur_ = 0;
    u32 tx_tail_ = 0;
    u32 tx_queued_ = 0;
    bool tx_full_ = false;

    bool scan_active_ = false;
    u64 scan_started_us_ = 0;
    LinkOp link_op_ = LinkOp::None;
    u32 link_stage_ = 0;
    u64 link_wait_started_us_ = 0;
    bool join_notif_seen_ = false;
    bool joined_ = false;
    bool associated_ = false;
    bool phy_active_ = false;
    bool mac_active_ = false;
    bool binding_active_ = false;
    bool sta_active_ = false;
    bool queue_active_ = false;
    bool session_active_ = false;
    bool sf_on_ = false;
    bool beacon_seen_ = false;
    bool have_target_ = false;
    u8 dtim_count_ = 0;
    u8 dtim_period_ = 1;
    u64 beacon_tsf_ = 0;
    u32 beacon_gp2_ = 0;
    u32 missed_beacons_ = 0;
    StaParams sta_{};
};

}
