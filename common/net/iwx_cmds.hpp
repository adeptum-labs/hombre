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
#include "iwx_regs.hpp"
#include "wifi_radio.hpp"
#include "wifi_types.hpp"

namespace hombre::net::iwx {

using wifi::kMaxChannels;
using wifi::RadioChannel;
using wifi::Ssid;

inline constexpr u32 kCommandScriptCapacity = 24;

constexpr RadioChannel iwx_channel(u8 number, bool five_ghz) {
    return RadioChannel{number, five_ghz, false, false, 0};
}

// The static channel superset the station may offer.
inline constexpr RadioChannel kIwxChannels[] = {
    iwx_channel(1, false),   iwx_channel(2, false),   iwx_channel(3, false),
    iwx_channel(4, false),   iwx_channel(5, false),   iwx_channel(6, false),
    iwx_channel(7, false),   iwx_channel(8, false),   iwx_channel(9, false),
    iwx_channel(10, false),  iwx_channel(11, false),  iwx_channel(12, false),
    iwx_channel(13, false),  iwx_channel(36, true),   iwx_channel(40, true),
    iwx_channel(44, true),   iwx_channel(48, true),   iwx_channel(52, true),
    iwx_channel(56, true),   iwx_channel(60, true),   iwx_channel(64, true),
    iwx_channel(100, true),  iwx_channel(104, true),  iwx_channel(108, true),
    iwx_channel(112, true),  iwx_channel(116, true),  iwx_channel(120, true),
    iwx_channel(124, true),  iwx_channel(128, true),  iwx_channel(132, true),
    iwx_channel(136, true),  iwx_channel(140, true),  iwx_channel(144, true),
    iwx_channel(149, true),  iwx_channel(153, true),  iwx_channel(157, true),
    iwx_channel(161, true),  iwx_channel(165, true),
};

struct CommandScript {
    struct Entry {
        u32 wide_id = 0;
        u32 bytes = 0;
        bool large = false;
        u8 payload[kDefCmdPayloadSize]{};
    };

    bool push(u32 wide_id, const void* data, u32 bytes);
    bool push_large(u32 wide_id, u32 bytes);
    const Entry* front() const;
    Entry* front();
    void pop();
    void clear();
    u32 count() const;

private:
    Entry entries_[kCommandScriptCapacity]{};
    u32 head_ = 0;
    u32 count_ = 0;
};

u32 frame_command(u8* slot, u32 wide_id, u8 qid, u8 idx, const u8* payload, u32 bytes,
                  bool& narrow);
void command_tbs(tfh_tfd& tfd, u64 slot_phys, u32 total);

u32 init_extended_cfg(init_extended_cfg_cmd& out);
u32 nvm_access_complete(nvm_access_complete_cmd& out);
u32 nvm_get_info(struct nvm_get_info& out);
u32 tx_ant_config(u8 ant, tx_ant_cfg_cmd& out);
u32 bt_config(bt_coex_cmd& out);
u32 soc_configuration(soc_configuration_cmd& out);
u32 ltr_config(ltr_config_cmd& out);
u32 temp_report_ths(temp_report_ths_cmd& out);
u32 device_power(device_power_cmd& out);
u32 mcc_update(const char cc[2], mcc_update_cmd& out);
u32 scan_config_reduced(const u8 mac[6], u8 tx_ant, u8 rx_ant, scan_config& out);
u32 beacon_filter_disabled(beacon_filter_cmd& out);

struct AliveInfo {
    u16 status = 0;
    u32 lmac_error_table[2]{};
    u32 umac_error_table = 0;
    u32 sku_id[3]{};
};

struct NvmChannel {
    u8 number = 0;
    bool five_ghz = false;
    bool valid = false;
    bool active = false;
    bool radar = false;
};

struct NvmInfo {
    bool band_24 = false;
    bool band_52 = false;
    u8 valid_tx_ant = 0;
    u8 valid_rx_ant = 0;
    bool lar_enabled = false;
    NvmChannel channels[kNumChannels]{};
};

struct McNote {
    u32 status = 0;
    u16 mcc = 0;
    u32 n_channels = 0;
};

bool parse_alive(const u8* data, u32 bytes, AliveInfo& out);
bool parse_nvm_info(const u8* data, u32 bytes, NvmInfo& out);
bool parse_mcc_response(const u8* data, u32 bytes, McNote& out);
// Replaces the NVM's channel flags with those of an MCC_UPDATE reply.
bool apply_mcc_response(const u8* data, u32 bytes, NvmInfo& info);
bool mac_from_csr(u32 strap0, u32 strap1, u32 otp0, u32 otp1, u8 out[6]);
u32 allowed_channels(const NvmInfo& info, RadioChannel out[kMaxChannels]);

struct StaParams {
    u8 bssid[6]{};
    u8 mac[6]{};
    u8 channel = 0;
    bool five_ghz = false;
    u8 rates[16]{};
    u8 rate_count = 0;
    u16 basic_rates = 0;
    bool short_preamble = false;
    bool short_slot = false;
    bool protection = false;
    u16 beacon_interval = 100;
    u16 aid = 0;
    u8 dtim_period = 1;
    u8 dtim_count = 0;
    u64 beacon_tsf = 0;
    u32 beacon_gp2 = 0;
    bool associated = false;
    u8 valid_rx_ant = 1;
};

u32 phy_context(const StaParams& params, u32 action, phy_context_cmd_uhb& out);
u32 rlc_config(const StaParams& params, rlc_config_cmd& out);
u32 mac_context(const StaParams& params, u32 action, bool assoc, mac_ctx_cmd& out);
u32 binding(const StaParams&, u32 action, binding_cmd& out);
u32 add_sta(const StaParams& params, bool update, add_sta_cmd& out);
u32 queue_config(bool add, u8 qid, u8 tid, u32 size, u64 tfd_phys, u64 bc_phys,
                 scd_queue_cfg_cmd& out);
u32 session_protection(bool add, u32 duration_tu, session_prot_cmd& out);
u32 sf_config(bool full_on, sf_cfg_cmd& out);
u32 mcast_pass_all(const StaParams& params, mcast_filter_cmd& out);
u32 mac_power_cam(const StaParams& params, mac_power_cmd& out);
u32 tlc_non_ht(const StaParams& params, tlc_config_cmd_v4& out);
u32 flush_sta(tx_path_flush_cmd& out);
u32 remove_sta(rm_sta_cmd& out);
u32 statistics_clear(statistics_cmd& out);
bool beacon_timing(const u8* frame, u32 bytes, u8& dtim_count, u8& dtim_period);

u8 fw_cck_index(u8 rate);
u8 fw_ofdm_index(u8 rate);
u16 tlc_rate_bitmap(const u8* rates, u32 count, bool five_ghz);
u32 session_duration_tu(u16 beacon_interval);

}
