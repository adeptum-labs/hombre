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

#include "iwx_tx.hpp"

#include "iwx_cmds.hpp"
#include "iwx_dma.hpp"
#include "wifi_frames.hpp"

#include <cstring>

namespace hombre::net::iwx {

namespace {

constexpr u8 kDataTypeMask = 0x0c;
constexpr u8 kDataType = 0x08;
constexpr u8 kMulticastBit = 0x01;
constexpr u8 kDefaultCckRate = 2;
constexpr u8 kDefaultOfdmRate = 12;
constexpr u8 kNoRate = 0xff;
constexpr u8 kEapolPrefix[8] = {0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8e};

u32 rate_n_flags(u8 lowest_basic_rate, bool five_ghz) {
    u8 rate = lowest_basic_rate & 0x7fu;
    if (rate == 0) {
        rate = five_ghz ? kDefaultOfdmRate : kDefaultCckRate;
    }
    u32 flags = kRateMcsAntAMsk;
    if (five_ghz) {
        const u8 index = fw_ofdm_index(rate);
        const u32 legacy = kRateMcsLegacyOfdmMsk |
                           ((index == kNoRate ? 0u : index) & kRateLegacyRateMsk);
        return flags | legacy;
    }
    const u8 cck = fw_cck_index(rate);
    if (cck != kNoRate) {
        return flags | kRateMcsCckMsk | (cck & kRateLegacyRateMsk);
    }
    const u8 ofdm = fw_ofdm_index(rate);
    if (ofdm != kNoRate) {
        return flags | kRateMcsLegacyOfdmMsk | (ofdm & kRateLegacyRateMsk);
    }
    return flags | kRateMcsCckMsk;
}

}

u32 header_length(const u8* frame, u32 bytes) {
    return wifi::header_length(frame, bytes);
}

bool is_eapol(const u8* frame, u32 bytes) {
    if (frame == nullptr || bytes < 2 || (frame[0] & kDataTypeMask) != kDataType) {
        return false;
    }
    const u32 hdrlen = header_length(frame, bytes);
    if (hdrlen == 0 || bytes - hdrlen < sizeof kEapolPrefix) {
        return false;
    }
    return std::memcmp(frame + hdrlen, kEapolPrefix, sizeof kEapolPrefix) == 0;
}

bool build_tx(const u8* frame, u32 bytes, u8 qid, u8 idx, u8 lowest_basic_rate,
              bool five_ghz, u8* slot, u64 slot_phys, u8* payload,
              u64 payload_phys, tfh_tfd& tfd, u16& bc) {
    if (frame == nullptr || slot == nullptr || payload == nullptr ||
        bytes > kTxPayloadBytes) {
        return false;
    }
    const u32 hdrlen = header_length(frame, bytes);
    if (hdrlen == 0 || hdrlen > bytes) {
        return false;
    }
    const u32 payload_len = bytes - hdrlen;
    const bool data = (frame[0] & kDataTypeMask) == kDataType;
    const bool multicast = (frame[4] & kMulticastBit) != 0;
    u32 flags = kTxFlagsEncryptDis;
    u32 rate = 0;
    if (!data || multicast) {
        flags |= kTxFlagsCmdRate;
        rate = rate_n_flags(lowest_basic_rate, five_ghz);
    }
    if (is_eapol(frame, bytes)) {
        flags |= kTxFlagsHighPri;
    }

    u32 offload = tx_cmd_offld_mh_size((hdrlen / 2u) & kTxCmdOffldMhMask);
    u32 pad = 0;
    if ((hdrlen & 3u) != 0) {
        pad = 4u - (hdrlen & 3u);
        offload |= kTxCmdOffldPad;
    }

    constexpr u32 kTxAt = sizeof(cmd_header);
    const u32 header_at = kTxAt + static_cast<u32>(sizeof(tx_cmd_gen2));
    std::memset(slot, 0, header_at + hdrlen + pad);
    cmd_header header{};
    header.code = kTxCmd;
    header.flags = 0;
    header.idx = idx;
    header.qid = qid;
    std::memcpy(slot, &header, sizeof header);
    tx_cmd_gen2 tx{};
    tx.len = static_cast<u16>(bytes);
    tx.offload_assist = static_cast<u16>(offload);
    tx.flags = flags;
    tx.rate_n_flags = rate;
    std::memcpy(slot + kTxAt, &tx, sizeof tx);
    std::memcpy(slot + header_at, frame, hdrlen);
    if (payload_len != 0) {
        std::memcpy(payload, frame + hdrlen, payload_len);
    }

    // A frame with nothing after its header takes no payload buffer.
    const u32 num_tbs = payload_len != 0 ? 3 : 2;
    tfd = tfh_tfd{};
    tfd.num_tbs = static_cast<u16>(num_tbs);
    const u32 slot_total = header_at + hdrlen + pad;
    set_tb(tfd, 0, slot_phys, static_cast<u16>(kFirstTbSize));
    set_tb(tfd, 1, slot_phys + kFirstTbSize,
           static_cast<u16>(slot_total - kFirstTbSize));
    if (payload_len != 0) {
        set_tb(tfd, 2, payload_phys, static_cast<u16>(payload_len));
    }
    bc = bc_entry(bytes, num_tbs);
    return true;
}

}
