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

#include "iwx_rx.hpp"

#include <cstddef>
#include <cstring>

namespace hombre::net::iwx {

namespace {

constexpr u32 kFrameHeaderBytes = 24;
constexpr u32 kControlHeaderBytes = 10;
constexpr u32 kFourAddressBytes = 6;
constexpr u32 kQosHeaderBytes = 2;
constexpr u32 kHtControlBytes = 4;
constexpr u32 kCcmpHeaderBytes = 8;
constexpr u32 kFrameTypeMask = 3;
constexpr u32 kFrameTypeShift = 2;
constexpr u32 kFrameTypeManagement = 0;
constexpr u32 kFrameTypeControl = 1;
constexpr u32 kFrameTypeData = 2;
constexpr u8 kQosBit = 0x80;
constexpr u8 kOrderBit = 0x80;
constexpr u8 kBothDsBits = 0x03;

u16 le16(const u8* at) {
    return static_cast<u16>(static_cast<u32>(at[0]) |
                            (static_cast<u32>(at[1]) << 8));
}

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

u64 le64(const u8* at) {
    return static_cast<u64>(le32(at)) |
           (static_cast<u64>(le32(at + sizeof(u32))) << 32);
}

u32 pad_header_length(const u8* frame, u32 bytes, bool ccm) {
    const u32 type = (frame[0] >> kFrameTypeShift) & kFrameTypeMask;
    u32 hdrlen;
    if (type == kFrameTypeManagement) {
        hdrlen = kFrameHeaderBytes;
    } else if (type == kFrameTypeData) {
        hdrlen = kFrameHeaderBytes;
        if ((frame[1] & kBothDsBits) == kBothDsBits) {
            hdrlen += kFourAddressBytes;
        }
        if ((frame[0] & kQosBit) != 0) {
            hdrlen += kQosHeaderBytes;
            if ((frame[1] & kOrderBit) != 0) {
                hdrlen += kHtControlBytes;
            }
        }
    } else if (type == kFrameTypeControl) {
        hdrlen = kControlHeaderBytes;
    } else {
        return 0;
    }
    if (ccm) {
        hdrlen += kCcmpHeaderBytes;
    }
    return hdrlen <= bytes ? hdrlen : 0;
}

i8 signal_from_energy(u8 energy_a, u8 energy_b) {
    i32 signal = 0;
    if (energy_a != 0) {
        signal = -static_cast<i32>(energy_a);
    }
    if (energy_b != 0) {
        const i32 other = -static_cast<i32>(energy_b);
        if (signal == 0 || other > signal) {
            signal = other;
        }
    }
    if (signal < -128) {
        signal = -128;
    } else if (signal > 127) {
        signal = 127;
    }
    return static_cast<i8>(signal);
}

}

bool parse_mpdu(const Packet& packet, MpduInfo& info) {
    info.bytes = 0;
    info.signal_dbm = 0;
    info.channel = 0;
    info.gp2 = 0;
    info.tsf = 0;
    if (packet.payload == nullptr || packet.bytes < kRxDescSizeV1) {
        return false;
    }
    const u8* const desc = packet.payload;
    const u32 status = le32(desc + offsetof(rx_mpdu_desc, status));
    if ((status & kRxMpduResStatusCrcOk) == 0 ||
        (status & kRxMpduResStatusOverrunOk) == 0) {
        return false;
    }
    const u32 len = le16(desc + offsetof(rx_mpdu_desc, mpdu_len));
    if (len < kFrameHeaderBytes || len > packet.bytes - kRxDescSizeV1) {
        return false;
    }
    const u8* const frame = desc + kRxDescSizeV1;
    const bool ccm =
        (status & kRxMpduResStatusSecEncMsk) == kRxMpduResStatusSecCcmEnc;
    const bool padded =
        (desc[offsetof(rx_mpdu_desc, mac_flags2)] & kRxMpduMflg2Pad) != 0;
    u32 hdrlen = 0;
    u32 out_bytes = len;
    if (padded) {
        hdrlen = pad_header_length(frame, len, ccm);
        if (hdrlen == 0 || hdrlen + 2 > len) {
            return false;
        }
        out_bytes = len - 2;
    }
    if (info.frame == nullptr || info.capacity < out_bytes) {
        return false;
    }
    if (padded) {
        std::memcpy(info.frame, frame, hdrlen);
        std::memcpy(info.frame + hdrlen, frame + hdrlen + 2, len - hdrlen - 2);
    } else {
        std::memcpy(info.frame, frame, len);
    }
    const u8* const v1 = desc + offsetof(rx_mpdu_desc, v1);
    info.signal_dbm = signal_from_energy(
        v1[offsetof(rx_mpdu_desc_v1, energy_a)],
        v1[offsetof(rx_mpdu_desc_v1, energy_b)]);
    info.channel = v1[offsetof(rx_mpdu_desc_v1, channel)];
    info.gp2 = le32(v1 + offsetof(rx_mpdu_desc_v1, gp2_on_air_rise));
    const u64 low = le32(v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise0));
    const u64 high = le32(v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise1));
    info.tsf = low | (high << 32);
    info.bytes = out_bytes;
    return true;
}

bool parse_tx_resp(const u8* data, u32 bytes, u8& status, u32& ssn) {
    status = 0;
    ssn = 0;
    if (data == nullptr || bytes < sizeof(tx_resp) + sizeof(u32)) {
        return false;
    }
    const u8 frame_count = data[offsetof(tx_resp, frame_count)];
    if (frame_count != 1) {
        return false;
    }
    const u32 status_at =
        offsetof(tx_resp, status) + offsetof(agg_tx_status, status);
    const u16 raw = le16(data + status_at);
    status = static_cast<u8>(static_cast<u32>(raw) & kTxStatusMsk);
    const u32 ssn_at = offsetof(tx_resp, status) + sizeof(agg_tx_status);
    if (ssn_at + sizeof(u32) > bytes) {
        return false;
    }
    ssn = le32(data + ssn_at);
    return true;
}

bool parse_missed_beacons(const u8* data, u32 bytes, u32& missed) {
    missed = 0;
    if (data == nullptr || bytes < sizeof(missed_beacons_notif)) {
        return false;
    }
    missed = le32(data +
                  offsetof(missed_beacons_notif, consec_missed_beacons_since_last_rx));
    return true;
}

bool parse_session_notif(const u8* data, u32 bytes, session_prot_notif& out) {
    out = session_prot_notif{};
    if (data == nullptr || bytes < sizeof(session_prot_notif)) {
        return false;
    }
    out.mac_id = le32(data + offsetof(session_prot_notif, mac_id));
    out.status = le32(data + offsetof(session_prot_notif, status));
    out.start = le32(data + offsetof(session_prot_notif, start));
    out.conf_id = le32(data + offsetof(session_prot_notif, conf_id));
    return true;
}

bool parse_error_resp(const u8* data, u32 bytes, error_resp& out) {
    out = error_resp{};
    if (data == nullptr || bytes < sizeof(error_resp)) {
        return false;
    }
    out.error_type = le32(data + offsetof(error_resp, error_type));
    out.cmd_id = data[offsetof(error_resp, cmd_id)];
    out.reserved1 = data[offsetof(error_resp, reserved1)];
    out.bad_cmd_seq_num = le16(data + offsetof(error_resp, bad_cmd_seq_num));
    out.error_service = le32(data + offsetof(error_resp, error_service));
    out.timestamp = le64(data + offsetof(error_resp, timestamp));
    return true;
}

bool parse_init_complete(const u8*, u32) {
    return true;
}

u32 closed_rb(const rb_status& status) {
    return static_cast<u32>(status.closed_rb_num) & 0xfffu & 511u;
}

u32 widx_after(u32 hw) {
    return ((hw == 0) ? 511u : hw - 1u) & ~7u;
}

}
