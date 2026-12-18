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

#include "../dos_date.hpp"
#include "../nothrow_array.hpp"
#include "../ram_fs.hpp"
#include "../types.hpp"
#include "archive_item.hpp"
#include "archive_reader.hpp"

namespace hombre {

// One finished log line, without a newline.
using ArchiveLog = void (*)(void* ctx, const char* line);

struct ArchiveBuildResult {
    ArchiveError error = ArchiveError::None;
    ArchiveFormat format = ArchiveFormat::None;
    u32 files = 0;           // file nodes in the tree
    u32 directories = 0;     // directory nodes except the root
    bool damaged = false;    // headers ended early
    u32 damaged_after = 0;   // entries before the damage (index.damaged_after)
};

// An archive mounted as a RamFs tree whose files read from the archive
// through an ArchiveReader and the shared cache.
class ArchiveVolume {
public:
    // Takes ownership of source (deleted with the volume).
    ArchiveVolume(ArchiveCache& cache, u32 cache_volume, ArchiveSource* source);
    ~ArchiveVolume();
    ArchiveVolume(const ArchiveVolume&) = delete;
    ArchiveVolume& operator=(const ArchiveVolume&) = delete;

    // Sniffs the source, parses it (lha_parse or lzx_parse) and builds the
    // tree on top of store's write layer; the volume provides the backed-file
    // read hook itself. device names log lines; log may be null.
    ArchiveBuildResult build(const RamFs::Store& store, const char* file_name,
                             const char* device, const DosStamp& volume_date, ArchiveLog log,
                             void* log_ctx);

    RamFs& fs();
    const RamFs& fs() const;
    ArchiveSource& source();
    ArchiveReader& reader();
    ArchiveFormat format() const;
    u32 files() const;
    u32 cache_volume() const;
    // The RamFs read_source hook: the item's bytes [pos, pos + n);
    // ERROR_NOT_A_DOS_DISK when the reader gave fewer than n without an error.
    static u32 read_source(void* source_ctx, u32 source, u32 pos, u8* dst, u32 n);
    // The tree path of the node an item was put in ("dir/sub/name"), "" when
    // the item has no node any more (deleted, replaced).
    u32 item_path(u32 item, char* out, u32 cap) const;
    // Pending reader events with the path text and, when the item has a
    // stream, the name of its method ("-lh2-"): false when none.
    bool take_event(ArchiveEvent& kind, char* path, u32 cap, char* method = nullptr,
                    u32 method_cap = 0);
    // Whether take_event would give one.
    bool has_event() const;

private:
    ArchiveCache& cache_;
    u32 cache_volume_;
    ArchiveIndex index_;
    ArchiveReader* reader_ = nullptr;
    NothrowArray<u32> item_nodes_;
    RamFs fs_;
    ArchiveSource* source_;
    u32 files_ = 0;
};

}

