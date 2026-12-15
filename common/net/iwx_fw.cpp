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

#include "iwx_fw.hpp"

#include <cstring>

namespace {

using namespace hombre;
using namespace hombre::net::iwx;

constexpr u32 kHeaderBytes = 88;
constexpr u32 kMagicOffset = 4;
constexpr u32 kTlvHeaderBytes = 8;
constexpr u32 kMaxLmacSections = 16;
constexpr u32 kMaxUmacSections = 16;
constexpr u32 kMaxPagingSections = 64;
constexpr u32 kMaxRawSections =
    kMaxLmacSections + kMaxUmacSections + kMaxPagingSections + 2;
constexpr u32 kDefCalibBytes = 12;
constexpr u32 kFwVersionBytes = 12;
constexpr u32 kCmdVersionEntries = 256;

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

FwError parse_tlv(u32 type, const u8* data, u32 length, u32 file_offset, FwInfo& out,
                  FwSection* raw, u32& raw_count) {
    switch (type) {
    case kUcodeTlvProbeMaxLen:
        if (length < sizeof(u32) || le32(data) > kScanOffloadProbeReqSize) {
            return FwError::BadTlv;
        }
        break;
    case kUcodeTlvSecRt:
        if (length < sizeof(u32)) {
            return FwError::BadTlv;
        }
        if (raw_count >= kMaxRawSections) {
            return FwError::TooManySections;
        }
        raw[raw_count++] = FwSection{le32(data),
                                     file_offset + static_cast<u32>(sizeof(u32)),
                                     length - static_cast<u32>(sizeof(u32))};
        break;
    case kUcodeTlvDefCalib:
        if (length != kDefCalibBytes || le32(data) >= 4) {
            return FwError::BadTlv;
        }
        std::memcpy(out.def_calib, data, kDefCalibBytes);
        break;
    case kUcodeTlvPhySku:
        if (length != sizeof(u32)) {
            return FwError::BadTlv;
        }
        out.phy_sku = le32(data);
        break;
    case kUcodeTlvNumOfCpu: {
        if (length != sizeof(u32)) {
            return FwError::BadTlv;
        }
        const u32 cpus = le32(data);
        if (cpus < 1 || cpus > 2) {
            return FwError::BadTlv;
        }
        out.num_cpus = cpus;
        break;
    }
    case kUcodeTlvApiChangesSet: {
        if (length != 2 * sizeof(u32)) {
            return FwError::BadTlv;
        }
        const u32 index = le32(data);
        if (index < 4) {
            out.api[index] |= le32(data + sizeof(u32));
        }
        break;
    }
    case kUcodeTlvEnabledCapabilities: {
        if (length != 2 * sizeof(u32)) {
            return FwError::BadTlv;
        }
        const u32 index = le32(data);
        if (index < 4) {
            out.capa[index] |= le32(data + sizeof(u32));
        }
        break;
    }
    case kUcodeTlvNScanChannels: {
        if (length != sizeof(u32)) {
            return FwError::BadTlv;
        }
        const u32 channels = le32(data);
        if (channels > kMaxScanChannels) {
            return FwError::BadTlv;
        }
        out.n_scan_channels = channels;
        break;
    }
    case kUcodeTlvPaging:
        if (length != sizeof(u32)) {
            return FwError::BadTlv;
        }
        out.paging_mem_size = le32(data);
        break;
    case kUcodeTlvFwVersion:
        if (length != kFwVersionBytes) {
            return FwError::BadTlv;
        }
        out.version_major = le32(data);
        out.version_minor = le32(data + sizeof(u32));
        break;
    case kUcodeTlvCmdVersions: {
        const u32 entries = length / sizeof(fw_cmd_version);
        if (entries > kCmdVersionEntries || out.cmd_version_count != 0) {
            return FwError::BadTlv;
        }
        std::memcpy(out.cmd_versions, data, entries * sizeof(fw_cmd_version));
        out.cmd_version_count = entries;
        break;
    }
    default:
        break;
    }
    return FwError::Ok;
}

bool is_separator(const FwSection& section) {
    return section.dev_offset == kCpu1Cpu2SeparatorSection ||
           section.dev_offset == kPagingSeparatorSection;
}

u32 count_until_separator(const FwSection* raw, u32 raw_count, u32 start) {
    u32 count = 0;
    while (start + count < raw_count && !is_separator(raw[start + count])) {
        ++count;
    }
    return count;
}

}

namespace hombre::net::iwx {

FwError parse_firmware(const u8* file, u32 bytes, FwInfo& out) {
    out = FwInfo{};
    if (file == nullptr || bytes < kHeaderBytes) {
        return FwError::TooShort;
    }
    if (le32(file) != 0 || le32(file + kMagicOffset) != kTlvUcodeMagic) {
        return FwError::BadMagic;
    }

    FwSection raw[kMaxRawSections]{};
    u32 raw_count = 0;
    u32 offset = kHeaderBytes;
    while (bytes - offset >= kTlvHeaderBytes) {
        const u32 type = le32(file + offset);
        const u32 length = le32(file + offset + sizeof(u32));
        offset += kTlvHeaderBytes;
        if (length > bytes - offset) {
            return FwError::BadTlv;
        }
        const FwError error = parse_tlv(type, file + offset, length, offset, out, raw, raw_count);
        if (error != FwError::Ok) {
            return error;
        }
        const u32 padding = (4u - (length & 3u)) & 3u;
        if (padding > bytes - offset - length) {
            break;
        }
        offset += length + padding;
    }

    if (raw_count == 0) {
        return FwError::NoSections;
    }
    const u32 lmac_count = count_until_separator(raw, raw_count, 0);
    if (lmac_count >= raw_count ||
        raw[lmac_count].dev_offset != kCpu1Cpu2SeparatorSection) {
        return FwError::BadLayout;
    }
    if (lmac_count > kMaxLmacSections) {
        return FwError::TooManySections;
    }
    const u32 umac_start = lmac_count + 1;
    const u32 umac_count = count_until_separator(raw, raw_count, umac_start);
    if (umac_start + umac_count >= raw_count ||
        raw[umac_start + umac_count].dev_offset != kPagingSeparatorSection) {
        return FwError::BadLayout;
    }
    if (umac_count > kMaxUmacSections) {
        return FwError::TooManySections;
    }
    const u32 paging_start = umac_start + umac_count + 1;
    const u32 paging_count = count_until_separator(raw, raw_count, paging_start);
    if (paging_count > kMaxPagingSections) {
        return FwError::TooManySections;
    }
    if (lmac_count + umac_count + paging_count == 0) {
        return FwError::NoSections;
    }

    out.lmac_count = lmac_count;
    for (u32 i = 0; i < lmac_count; ++i) {
        out.lmac[i] = raw[i];
    }
    out.umac_count = umac_count;
    for (u32 i = 0; i < umac_count; ++i) {
        out.umac[i] = raw[umac_start + i];
    }
    out.paging_count = paging_count;
    for (u32 i = 0; i < paging_count; ++i) {
        out.paging[i] = raw[paging_start + i];
    }
    return FwError::Ok;
}

u8 cmd_version(const FwInfo& info, u8 group, u8 cmd) {
    const u32 count = info.cmd_version_count < kCmdVersionEntries
                          ? info.cmd_version_count
                          : kCmdVersionEntries;
    for (u32 i = 0; i < count; ++i) {
        if (info.cmd_versions[i].group == group && info.cmd_versions[i].cmd == cmd) {
            return info.cmd_versions[i].cmd_ver;
        }
    }
    return kCmdVerUnknown;
}

u8 notif_version(const FwInfo& info, u8 group, u8 cmd) {
    const u32 count = info.cmd_version_count < kCmdVersionEntries
                          ? info.cmd_version_count
                          : kCmdVersionEntries;
    for (u32 i = 0; i < count; ++i) {
        if (info.cmd_versions[i].group == group && info.cmd_versions[i].cmd == cmd) {
            return info.cmd_versions[i].notif_ver;
        }
    }
    return kCmdVerUnknown;
}

}
