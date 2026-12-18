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
#include "archive_source.hpp"

namespace hombre {

// Walks the headers of an Amiga LZX archive and fills `out`. Items hold the
// paths (a trailing '/' marks a directory and stays in the path), sizes,
// protection, dates, notes and data CRC-32 of each entry; streams hold the
// packed range of each stored entry, compressed entry or merged group, with
// `size` the sum of the group's entry sizes and `pack_mode` as stored.
// Items of a merged group share one stream, and `stream_offset` is the sum
// of the sizes before them. An entry without data has stream = kNoStream.
// `fallback_date` replaces an invalid stored date.
ArchiveError lzx_parse(ArchiveSource& source, const DosStamp& fallback_date, ArchiveIndex& out);

// The attribute byte of an entry as AmigaDOS protection bits.
u32 lzx_protection(u8 attribute);

// The packed date word of an entry; `fallback` when a field is invalid.
DosStamp lzx_date(u32 packed, const DosStamp& fallback);

}
