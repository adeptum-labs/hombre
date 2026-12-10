/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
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
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264.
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

#include "iwn4965_fw.hpp"

#include "../format.hpp"
#include "iwn4965_regs.hpp"

namespace {

using namespace hombre;
using namespace hombre::net::iwn;

constexpr u32 kHeaderBytes = 24;
constexpr u32 kHeaderAndBuildBytes = 28;
constexpr u32 kSectionCount = 5;

u32 le32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

}

namespace hombre::net::iwn {

FwError parse_firmware(const u8* file, u32 bytes, FwImage& out) {
    out = FwImage{};
    if (file == nullptr || bytes < sizeof(u32)) {
        return FwError::TooShort;
    }
    const u32 version = le32(file);
    if (version == 0) {
        return FwError::TlvFormat;
    }
    const u32 api = (version >> 8) & 0xFFu;
    if (api <= 1) {
        return FwError::OldApi;
    }
    const u32 header = api >= 3 ? kHeaderAndBuildBytes : kHeaderBytes;
    if (bytes < header) {
        return FwError::TooShort;
    }

    // The five section sizes are the last words of the header.
    const u32 sizes_at = header - kSectionCount * sizeof(u32);
    u32 section[kSectionCount];
    u64 total = header;
    for (u32 i = 0; i < kSectionCount; ++i) {
        section[i] = le32(file + sizes_at + i * sizeof(u32));
        total += section[i];
    }
    if (u64{bytes} < total) {
        return FwError::TooShort;
    }
    if (section[0] > k4965FwTextMaxsz || section[2] > k4965FwTextMaxsz ||
        section[1] > k4965FwDataMaxsz || section[3] > k4965FwDataMaxsz ||
        section[4] > kFwBootTextMaxsz) {
        return FwError::TooLarge;
    }
    if ((section[4] & 3u) != 0) {
        return FwError::BootNotWords;
    }

    out.version = version;
    out.api = api;
    FwSection* const sections[kSectionCount] = {&out.main_text, &out.main_data,
                                                &out.init_text, &out.init_data, &out.boot};
    u32 offset = header;
    for (u32 i = 0; i < kSectionCount; ++i) {
        sections[i]->offset = offset;
        sections[i]->bytes = section[i];
        offset += section[i];
    }
    return FwError::None;
}

const char* fw_error_text(FwError error) {
    switch (error) {
    case FwError::None:
        return "none";
    case FwError::TooShort:
        return "too short";
    case FwError::TlvFormat:
        return "TLV format";
    case FwError::OldApi:
        return "API 1 or older";
    case FwError::TooLarge:
        return "sections too large";
    case FwError::BootNotWords:
        return "boot section not a whole number of words";
    }
    return "unknown";
}

void format_fw_version(u32 version, char (&out)[24]) {
    const u32 part[4] = {version >> 24, (version >> 16) & 0xFFu, (version >> 8) & 0xFFu,
                         version & 0xFFu};
    usize at = 0;
    for (u32 i = 0; i < 4; ++i) {
        if (i != 0) {
            out[at++] = '.';
        }
        at += format_u64(out + at, sizeof out - at, part[i], 10);
    }
}

}
