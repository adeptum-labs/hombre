/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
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

#pragma once

#include "archive_item.hpp"
#include "../types.hpp"

namespace hombre {

// A level 0/1 header is at most 255 bytes plus its two prefix bytes.
constexpr u32 kArchiveSniffBytes = 512;

inline ArchiveFormat archive_sniff(const u8* head, u32 n) {
    if (head == nullptr) {
        return ArchiveFormat::None;
    }
    if (n >= 10 && head[0] == 'L' && head[1] == 'Z' && head[2] == 'X' && head[3] == 0) {
        return ArchiveFormat::Lzx;
    }
    if (n < 22 || head[2] != '-' || head[6] != '-') {
        return ArchiveFormat::None;
    }
    const bool lha = head[3] == 'l';
    const bool pmm = head[3] == 'p' && head[4] == 'm';
    if ((!lha && !pmm) || head[20] > 3) {
        return ArchiveFormat::None;
    }
    if (head[20] <= 1) {
        const u32 hsize = head[0];
        if (hsize < 22 || n < hsize + 2) {
            return ArchiveFormat::None;
        }
        u32 sum = 0;
        for (u32 i = 2; i < hsize + 2; ++i) {
            sum += head[i];
        }
        return static_cast<u8>(sum) == head[1] ? ArchiveFormat::Lha : ArchiveFormat::None;
    }
    if (head[20] == 2) {
        const u32 total = static_cast<u32>(head[0]) | (static_cast<u32>(head[1]) << 8);
        return total >= 26 ? ArchiveFormat::Lha : ArchiveFormat::None;
    }
    return head[0] == 4 && head[1] == 0 ? ArchiveFormat::Lha : ArchiveFormat::None;
}

}
