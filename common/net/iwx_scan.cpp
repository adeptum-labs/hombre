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

#include "iwx_scan.hpp"

#include <cstddef>
#include <cstring>

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwx;

constexpr u32 kProbeHeaderBytes = 26;
constexpr u8 kFcProbeRequest = 0x40;
constexpr u8 kElementSsid = 0;
constexpr u8 kElementRates = 1;
constexpr u8 kElementDs = 3;
constexpr u8 kElementExtendedRates = 50;
constexpr u8 kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
constexpr u8 kRates24[] = {0x02, 0x04, 0x0b, 0x16, 0x0c, 0x12, 0x18, 0x24};
constexpr u8 kExtendedRates24[] = {0x30, 0x48, 0x60, 0x6c};
constexpr u8 kRates5[] = {0x0c, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6c};

constexpr u8 kScanDwellActive = 10;
constexpr u8 kScanDwellPassive = 110;
constexpr u16 kAdwellMaxBudgetFull = 300;
constexpr u8 kAdwellDefault2g = 2;
constexpr u8 kAdwellDefault5g = 8;
constexpr u8 kAdwellDefaultSocial = 10;
constexpr u8 kNapsGoFriendly = 10;
constexpr u8 kNapsSocialChs = 2;
constexpr u32 kBand0Bytes = 19;
constexpr u32 kBand1Bytes = 10;
constexpr u32 kSsidBytes = 32;

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

bool fill_probe_req(const u8 mac[6], scan_probe_req& preq) {
    preq = scan_probe_req{};
    u8* const buf = preq.buf;
    u32 at = 0;
    buf[at++] = kFcProbeRequest;
    buf[at++] = 0;
    buf[at++] = 0;
    buf[at++] = 0;
    std::memcpy(buf + at, kBroadcast, 6);
    at += 6;
    std::memcpy(buf + at, mac, 6);
    at += 6;
    std::memcpy(buf + at, kBroadcast, 6);
    at += 6;
    buf[at++] = 0;
    buf[at++] = 0;
    buf[at++] = kElementSsid;
    buf[at++] = 0;
    if (at != kProbeHeaderBytes) {
        return false;
    }
    preq.mac_header.offset = 0;
    preq.mac_header.len = static_cast<u16>(at);

    const u32 band0 = at;
    preq.band_data[0].offset = static_cast<u16>(at);
    buf[at++] = kElementRates;
    buf[at++] = static_cast<u8>(sizeof kRates24);
    std::memcpy(buf + at, kRates24, sizeof kRates24);
    at += sizeof kRates24;
    buf[at++] = kElementExtendedRates;
    buf[at++] = static_cast<u8>(sizeof kExtendedRates24);
    std::memcpy(buf + at, kExtendedRates24, sizeof kExtendedRates24);
    at += sizeof kExtendedRates24;
    buf[at++] = kElementDs;
    buf[at++] = 1;
    buf[at++] = 0;
    preq.band_data[0].len = static_cast<u16>(at - band0);
    if (at - band0 != kBand0Bytes) {
        return false;
    }

    const u32 band1 = at;
    preq.band_data[1].offset = static_cast<u16>(at);
    buf[at++] = kElementRates;
    buf[at++] = static_cast<u8>(sizeof kRates5);
    std::memcpy(buf + at, kRates5, sizeof kRates5);
    at += sizeof kRates5;
    preq.band_data[1].len = static_cast<u16>(at - band1);
    if (at - band1 != kBand1Bytes) {
        return false;
    }

    preq.common_data.offset = static_cast<u16>(at);
    preq.common_data.len = 0;
    return at <= sizeof preq.buf;
}

}

namespace hombre::net::iwx {

u32 build_scan(u8* out, u32 capacity, const u8 mac[6],
               const wifi::RadioChannel* channels, u32 count, const wifi::Ssid* ssid,
               u8, u8) {
    if (out == nullptr || capacity < sizeof(scan_req_umac_v14) || mac == nullptr ||
        (count != 0 && channels == nullptr)) {
        return 0;
    }
    scan_req_umac_v14& cmd = *reinterpret_cast<scan_req_umac_v14*>(out);
    cmd = scan_req_umac_v14{};
    cmd.uid = 0;
    cmd.ooc_priority = kScanPriorityExt6;
    scan_req_params_v14& scan = cmd.scan_params;
    const bool directed = ssid != nullptr && ssid->length != 0;

    scan_general_params_v10& general = scan.general_params;
    u16 flags = static_cast<u16>(kUmacScanGenFlagsV2PassAll |
                                 kUmacScanGenFlagsV2NtfyIterComplete |
                                 kUmacScanGenFlagsV2AdaptiveDwell);
    if (!directed) {
        flags = static_cast<u16>(flags | kUmacScanGenFlagsV2ForcePassive);
    }
    general.flags = flags;
    general.adwell_default_social_chn = kAdwellDefaultSocial;
    general.adwell_default_2g = kAdwellDefault2g;
    general.adwell_default_5g = kAdwellDefault5g;
    general.adwell_max_budget = kAdwellMaxBudgetFull;
    general.scan_priority = kScanPriorityExt6;
    for (u32 i = 0; i < kScanTwoLmacs; ++i) {
        general.max_out_of_time[i] = 0;
        general.suspend_time[i] = 0;
        general.active_dwell[i] = kScanDwellActive;
        general.passive_dwell[i] = kScanDwellPassive;
    }
    general.scan_start_mac_id = 0;
    if (!fill_probe_req(mac, scan.probe_params.preq)) {
        return 0;
    }
    scan.periodic_params.schedule[0].interval = 0;
    scan.periodic_params.schedule[0].iter_count = 1;

    u32 bitmap_ssid = 0;
    if (directed) {
        const u32 length = static_cast<u32>(ssid->length) < kSsidBytes ? ssid->length
                                                                        : kSsidBytes;
        scan.probe_params.direct_scan[0].id = kElementSsid;
        scan.probe_params.direct_scan[0].len = static_cast<u8>(length);
        std::memcpy(scan.probe_params.direct_scan[0].ssid, ssid->bytes, length);
        bitmap_ssid |= 1u;
    }

    scan_channel_params_v6& channel_params = scan.channel_params;
    channel_params.flags = static_cast<u8>(kScanChannelFlagEnableChanOrder);
    channel_params.n_aps_override[0] = kNapsGoFriendly;
    channel_params.n_aps_override[1] = kNapsSocialChs;
    const u32 limit = count < kMaxScanChannels ? count : kMaxScanChannels;
    u32 filled = 0;
    for (u32 i = 0; i < limit; ++i) {
        const wifi::RadioChannel& channel = channels[i];
        scan_channel_cfg_umac& entry = channel_params.channel_config[filled++];
        entry.flags = bitmap_ssid;
        entry.v2.channel_num = channel.number;
        entry.v2.band = static_cast<u8>(channel.five_ghz ? kPhyBand5 : kPhyBand24);
        entry.v2.iter_count = 1;
        entry.v2.iter_interval = 0;
    }
    channel_params.count = static_cast<u8>(filled);
    return static_cast<u32>(sizeof(scan_req_umac_v14));
}

u32 scan_abort(umac_scan_abort& out) {
    out = umac_scan_abort{};
    return static_cast<u32>(sizeof out);
}

bool parse_scan_complete(const u8* data, u32 bytes, umac_scan_complete& out) {
    out = umac_scan_complete{};
    if (data == nullptr || bytes < sizeof(umac_scan_complete)) {
        return false;
    }
    out.uid = le32(data + offsetof(umac_scan_complete, uid));
    out.last_schedule = data[offsetof(umac_scan_complete, last_schedule)];
    out.last_iter = data[offsetof(umac_scan_complete, last_iter)];
    out.status = data[offsetof(umac_scan_complete, status)];
    out.ebs_status = data[offsetof(umac_scan_complete, ebs_status)];
    out.time_from_last_iter = le32(data + offsetof(umac_scan_complete, time_from_last_iter));
    out.reserved = le32(data + offsetof(umac_scan_complete, reserved));
    return true;
}

bool parse_scan_iteration(const u8* data, u32 bytes, umac_scan_iter_complete_notif& out) {
    if (data == nullptr || bytes < sizeof(umac_scan_iter_complete_notif)) {
        return false;
    }
    out.uid = le32(data + offsetof(umac_scan_iter_complete_notif, uid));
    out.scanned_channels = data[offsetof(umac_scan_iter_complete_notif, scanned_channels)];
    out.status = data[offsetof(umac_scan_iter_complete_notif, status)];
    out.bt_status = data[offsetof(umac_scan_iter_complete_notif, bt_status)];
    out.last_channel = data[offsetof(umac_scan_iter_complete_notif, last_channel)];
    out.tsf_low = le32(data + offsetof(umac_scan_iter_complete_notif, tsf_low));
    out.tsf_high = le32(data + offsetof(umac_scan_iter_complete_notif, tsf_high));
    return true;
}

}
