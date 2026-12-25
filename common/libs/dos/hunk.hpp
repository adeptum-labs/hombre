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

#include "../../types.hpp"
#include "../../m68k/cpu.hpp"
#include "../../nothrow_array.hpp"


namespace hombre {

enum class HunkError : u32 {
    Ok,
    BadHeader,
    Truncated,
    UnsupportedHunk,
    BadReloc,
    OutOfMemory
};

struct HunkAllocator {
    // Returns a guest address, 8-byte aligned, or 0 on failure. flags are
    // the memory the hunk asks for, as AllocMem takes them, 0 for any.
    u32 (*alloc)(void* ctx, u32 bytes, u32 flags);
    void* ctx;
};

// The part of an overlaid file to load, and what the loader found. An
// overlaid file has a root, which HUNK_OVERLAY ends, and after it nodes, each
// with a header of its own and ended by HUNK_BREAK. The nodes' hunks are
// numbered on from the root's, and refer to hunks loaded before them through
// a table of the file's segments, BPTRs as in a seglist.
struct HunkNode {
    // Set to load a node: the guest address of the table and its entries.
    // Without a table the root of a file is loaded.
    u32 table = 0;
    u32 table_hunks = 0;

    // The hunks the header has a table for, and those it loads.
    u32 hunks = 0;
    u32 first = 0;
    u32 last = 0;
    // Where the loader stopped reading.
    u64 end = 0;
    // The root of an overlaid file was loaded: where in the file the table of
    // its HUNK_OVERLAY is, and the longwords in it.
    bool overlaid = false;
    u64 overlay_at = 0;
    u32 overlay_longs = 0;
};

namespace hunk_detail {

inline constexpr u32 kHunkName = 1000;
inline constexpr u32 kHunkCode = 1001;
inline constexpr u32 kHunkData = 1002;
inline constexpr u32 kHunkBss = 1003;
inline constexpr u32 kHunkReloc32 = 1004;
inline constexpr u32 kHunkSymbol = 1008;
inline constexpr u32 kHunkDebug = 1009;
inline constexpr u32 kHunkEnd = 1010;
inline constexpr u32 kHunkHeader = 1011;
inline constexpr u32 kHunkOverlay = 1013;
inline constexpr u32 kHunkBreak = 1014;
inline constexpr u32 kHunkReloc32Short = 1020;
inline constexpr u32 kSizeMask = 0x3FFFFFFF;
inline constexpr u32 kSizeFlags = 0xC0000000;
inline constexpr u32 kChipFlag = 0x40000000;
inline constexpr u32 kFastFlag = 0x80000000;
inline constexpr u32 kMemChip = 2;  // MEMF_CHIP
inline constexpr u32 kMemFast = 4;  // MEMF_FAST

// Sequential reader: pos never moves past size, so every subtraction below is
// safe and a short file fails instead of reading beyond it.
struct Reader {
    const u8* data;
    u64 size;
    u64 pos;

    bool read_long(u32& out) {
        if (size - pos < 4) {
            return false;
        }
        out = (static_cast<u32>(data[pos]) << 24) | (static_cast<u32>(data[pos + 1]) << 16) |
              (static_cast<u32>(data[pos + 2]) << 8) | data[pos + 3];
        pos += 4;
        return true;
    }

    bool read_word(u32& out) {
        if (size - pos < 2) {
            return false;
        }
        out = (static_cast<u32>(data[pos]) << 8) | data[pos + 1];
        pos += 2;
        return true;
    }

    bool take(u64 count, const u8*& out) {
        if (size - pos < count) {
            return false;
        }
        out = data + pos;
        pos += count;
        return true;
    }

    bool skip(u64 count) {
        if (size - pos < count) {
            return false;
        }
        pos += count;
        return true;
    }

    bool skip_longs(u32 longs) {
        return skip(static_cast<u64>(longs) * 4);
    }
};

struct SegmentSlot {
    u32 flags;
    u32 data_addr;
    u32 data_bytes;
};

inline bool read_be32(const m68k::GuestMemory& mem, u32 addr, u32& out) {
    if (!mem.range_ok(addr, 4)) {
        return false;
    }
    out = (static_cast<u32>(mem.base[addr]) << 24) | (static_cast<u32>(mem.base[addr + 1]) << 16) |
          (static_cast<u32>(mem.base[addr + 2]) << 8) | mem.base[addr + 3];
    return true;
}

inline bool write_be32(m68k::GuestMemory& mem, u32 addr, u32 value) {
    if (!mem.range_ok(addr, 4)) {
        return false;
    }
    mem.base[addr] = static_cast<u8>(value >> 24);
    mem.base[addr + 1] = static_cast<u8>(value >> 16);
    mem.base[addr + 2] = static_cast<u8>(value >> 8);
    mem.base[addr + 3] = static_cast<u8>(value);
    return true;
}

inline bool zero_fill(m68k::GuestMemory& mem, u32 addr, u32 bytes) {
    if (!mem.range_ok(addr, bytes)) {
        return false;
    }
    for (u32 i = 0; i < bytes; ++i) {
        mem.base[addr + i] = 0;
    }
    return true;
}

inline bool copy_in(m68k::GuestMemory& mem, u32 addr, const u8* src, u32 bytes) {
    if (!mem.range_ok(addr, bytes)) {
        return false;
    }
    for (u32 i = 0; i < bytes; ++i) {
        mem.base[addr + i] = src[i];
    }
    return true;
}

inline bool relocate(m68k::GuestMemory& mem, const SegmentSlot& current, u32 offset,
                     u32 target_addr) {
    if (static_cast<u64>(offset) + 4 > current.data_bytes) {
        return false;
    }
    const u32 addr = current.data_addr + offset;
    u32 value = 0;
    if (!read_be32(mem, addr, value)) {
        return false;
    }
    return write_be32(mem, addr, value + target_addr);
}

inline HunkError apply_reloc32(Reader& reader, m68k::GuestMemory& mem, const SegmentSlot* segments,
                               u32 hunk_count, u32 current) {
    for (;;) {
        u32 groups = 0;
        if (!reader.read_long(groups)) {
            return HunkError::Truncated;
        }
        if (groups == 0) {
            return HunkError::Ok;
        }
        u32 target = 0;
        if (!reader.read_long(target)) {
            return HunkError::Truncated;
        }
        if (target >= hunk_count || segments[target].data_addr == 0) {
            return HunkError::BadReloc;
        }
        for (u32 i = 0; i < groups; ++i) {
            u32 offset = 0;
            if (!reader.read_long(offset)) {
                return HunkError::Truncated;
            }
            if (!relocate(mem, segments[current], offset, segments[target].data_addr)) {
                return HunkError::BadReloc;
            }
        }
    }
}

inline HunkError apply_reloc32_short(Reader& reader, m68k::GuestMemory& mem,
                                     const SegmentSlot* segments, u32 hunk_count, u32 current) {
    for (;;) {
        u32 groups = 0;
        if (!reader.read_word(groups)) {
            return HunkError::Truncated;
        }
        if (groups == 0) {
            break;
        }
        u32 target = 0;
        if (!reader.read_word(target)) {
            return HunkError::Truncated;
        }
        if (target >= hunk_count || segments[target].data_addr == 0) {
            return HunkError::BadReloc;
        }
        for (u32 i = 0; i < groups; ++i) {
            u32 offset = 0;
            if (!reader.read_word(offset)) {
                return HunkError::Truncated;
            }
            if (!relocate(mem, segments[current], offset, segments[target].data_addr)) {
                return HunkError::BadReloc;
            }
        }
    }
    const u64 aligned = (reader.pos + 3) & ~static_cast<u64>(3);
    return reader.skip(aligned - reader.pos) ? HunkError::Ok : HunkError::Truncated;
}

inline HunkError skip_symbol(Reader& reader) {
    for (;;) {
        u32 name_longs = 0;
        if (!reader.read_long(name_longs)) {
            return HunkError::Truncated;
        }
        if (name_longs == 0) {
            return HunkError::Ok;
        }
        if (!reader.skip_longs(name_longs) || !reader.skip_longs(1)) {
            return HunkError::Truncated;
        }
    }
}

// Reads the HUNK_OVERLAY whose type was just read: the number of its last
// longword, and the longwords.
inline HunkError read_overlay(Reader& reader, HunkNode& node) {
    u32 last = 0;
    if (!reader.read_long(last) || last == 0xFFFFFFFF) {
        return HunkError::Truncated;
    }
    node.overlaid = true;
    node.overlay_at = reader.pos;
    node.overlay_longs = last + 1;
    return reader.skip_longs(node.overlay_longs) ? HunkError::Ok : HunkError::Truncated;
}

}

// Loads an AmigaOS hunk executable image held in file[0, bytes) into guest
// memory and builds the LoadSeg seglist. Every file read and guest write is
// bounds checked; sizes are computed in u64 so hostile values cannot wrap.
// After an error seglist_bptr still has the segments allocated so far, each
// with its size and link, for the caller to free; 0 if there are none. node
// says which part of an overlaid file to load; its table is only read.
inline HunkError hunk_load(const u8* file, usize bytes, m68k::GuestMemory& mem,
                           const HunkAllocator& allocator, u32& seglist_bptr, HunkNode& node) {
    using namespace hunk_detail;

    seglist_bptr = 0;
    Reader reader{file, static_cast<u64>(bytes), 0};

    u32 magic = 0;
    if (!reader.read_long(magic) || magic != kHunkHeader) {
        return HunkError::BadHeader;
    }

    for (;;) {
        u32 name_longs = 0;
        if (!reader.read_long(name_longs)) {
            return HunkError::Truncated;
        }
        if (name_longs == 0) {
            break;
        }
        if (!reader.skip_longs(name_longs)) {
            return HunkError::Truncated;
        }
    }

    u32 table_size = 0;
    u32 first_hunk = 0;
    u32 last_hunk = 0;
    if (!reader.read_long(table_size) || !reader.read_long(first_hunk) ||
        !reader.read_long(last_hunk)) {
        return HunkError::Truncated;
    }
    if (last_hunk < first_hunk || table_size <= last_hunk) {
        return HunkError::BadHeader;
    }
    if (node.table == 0 ? first_hunk != 0 : last_hunk >= node.table_hunks) {
        return HunkError::BadHeader;
    }
    node.hunks = table_size;
    node.first = first_hunk;
    node.last = last_hunk;
    const u32 hunk_count = last_hunk + 1;
    // Each hunk has a size of at least 4 bytes in the file.
    if (last_hunk - first_hunk >= (reader.size - reader.pos) / 4) {
        return HunkError::Truncated;
    }

    // Every hunk takes at least its 8 byte header of memory, so a count that
    // cannot fit is refused before anything is allocated for it.
    if (static_cast<u64>(hunk_count) * 8 > mem.ram_size) {
        return HunkError::OutOfMemory;
    }
    NothrowArray<SegmentSlot> segments;
    if (!segments.resize(hunk_count, SegmentSlot{})) {
        return HunkError::OutOfMemory;
    }
    for (u32 i = 0; i < first_hunk; ++i) {
        u32 bptr = 0;
        if (!read_be32(mem, node.table + i * 4, bptr)) {
            return HunkError::BadHeader;
        }
        segments[i].data_addr = bptr != 0 ? (bptr << 2) + 4 : 0;
    }
    u64 total_bytes = 0;
    for (u32 i = first_hunk; i < hunk_count; ++i) {
        u32 raw = 0;
        if (!reader.read_long(raw)) {
            return HunkError::Truncated;
        }
        // A size with both memory flags has the AllocMem flags after it.
        if ((raw & kSizeFlags) == kSizeFlags) {
            if (!reader.read_long(segments[i].flags)) {
                return HunkError::Truncated;
            }
        } else if ((raw & kChipFlag) != 0) {
            segments[i].flags = kMemChip;
        } else if ((raw & kFastFlag) != 0) {
            segments[i].flags = kMemFast;
        }
        const u64 data_bytes = static_cast<u64>(raw & kSizeMask) * 4;
        segments[i].data_bytes = static_cast<u32>(data_bytes);
        total_bytes += data_bytes + 8;
    }
    if (total_bytes > mem.ram_size) {
        return HunkError::OutOfMemory;
    }

    u32 previous_segment = 0;
    for (u32 i = first_hunk; i < hunk_count; ++i) {
        // total_bytes already proved every segment fits in mem, so this
        // addition cannot overflow.
        const u32 total = segments[i].data_bytes + 8;
        const u32 segment = allocator.alloc(allocator.ctx, total, segments[i].flags);
        if (segment == 0 || (segment & 3) != 0 || !mem.range_ok(segment, total)) {
            return HunkError::OutOfMemory;
        }
        if (!zero_fill(mem, segment + 8, segments[i].data_bytes) ||
            !mem.write32(segment, total) || !mem.write32(segment + 4, 0)) {
            return HunkError::OutOfMemory;
        }
        if (previous_segment == 0) {
            seglist_bptr = (segment + 4) >> 2;
        } else if (!mem.write32(previous_segment + 4, (segment + 4) >> 2)) {
            return HunkError::OutOfMemory;
        }
        previous_segment = segment;
        segments[i].data_addr = segment + 8;
    }

    u32 current = first_hunk;
    while (current < hunk_count) {
        u32 type = 0;
        if (!reader.read_long(type)) {
            return HunkError::Truncated;
        }
        // A hunk's type word may carry the memory flags its size word in
        // the header has, as a HUNK_DATA marked for chip memory does.
        type &= kSizeMask;
        // Some linkers end a hunk twice: LoadSeg passes over the spare one.
        if (type == kHunkEnd) {
            continue;
        }
        // The end of the root or of a node, which may come before all of its
        // hunks did: the others stay empty.
        if (type == kHunkOverlay || type == kHunkBreak) {
            reader.pos -= 4;
            break;
        }
        if (type == kHunkCode || type == kHunkData) {
            u32 raw = 0;
            if (!reader.read_long(raw)) {
                return HunkError::Truncated;
            }
            const u64 data_bytes = static_cast<u64>(raw & kSizeMask) * 4;
            if (data_bytes > segments[current].data_bytes) {
                return HunkError::BadHeader;
            }
            const u8* data = nullptr;
            if (!reader.take(data_bytes, data)) {
                return HunkError::Truncated;
            }
            if (!copy_in(mem, segments[current].data_addr, data, static_cast<u32>(data_bytes))) {
                return HunkError::BadHeader;
            }
        } else if (type == kHunkBss) {
            if (!reader.skip(4)) {
                return HunkError::Truncated;
            }
        } else {
            return HunkError::UnsupportedHunk;
        }

        for (;;) {
            u32 block = 0;
            if (!reader.read_long(block)) {
                return HunkError::Truncated;
            }
            if (block == kHunkEnd) {
                break;
            }
            // The next hunk's CODE, DATA or BSS ends this one without a
            // HUNK_END, as LoadSeg accepts: it is read again as the type
            // of the next.
            const u32 next_type = block & kSizeMask;
            if (next_type == kHunkCode || next_type == kHunkData || next_type == kHunkBss ||
                next_type == kHunkOverlay || next_type == kHunkBreak) {
                reader.pos -= 4;
                break;
            }
            HunkError error = HunkError::Ok;
            if (block == kHunkReloc32) {
                error = apply_reloc32(reader, mem, segments.begin(), hunk_count, current);
            } else if (block == kHunkReloc32Short) {
                error = apply_reloc32_short(reader, mem, segments.begin(), hunk_count, current);
            } else if (block == kHunkSymbol) {
                error = skip_symbol(reader);
            } else if (block == kHunkDebug || block == kHunkName) {
                u32 longs = 0;
                error = reader.read_long(longs) && reader.skip_longs(longs) ? HunkError::Ok
                                                                            : HunkError::Truncated;
            } else {
                return HunkError::UnsupportedHunk;
            }
            if (error != HunkError::Ok) {
                return error;
            }
        }
        ++current;
    }
    // What follows the last hunk says whether this was a root.
    const u64 after = reader.pos;
    u32 type = 0;
    if (node.table == 0 && reader.read_long(type) && type == kHunkOverlay) {
        const HunkError error = read_overlay(reader, node);
        node.end = reader.pos;
        return error;
    }
    node.end = after;
    return HunkError::Ok;
}

// The same for a file, or the root of an overlaid one.
inline HunkError hunk_load(const u8* file, usize bytes, m68k::GuestMemory& mem,
                           const HunkAllocator& allocator, u32& seglist_bptr) {
    HunkNode root{};
    return hunk_load(file, bytes, mem, allocator, seglist_bptr, root);
}

}
