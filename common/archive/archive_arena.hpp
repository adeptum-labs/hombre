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

#include "../high_store.hpp"
#include "../nothrow_array.hpp"
#include "../types.hpp"

namespace hombre {

// Contiguous runs of 4 KiB inside whole 2 MiB blocks from a block source; a
// block goes back to the source when every run in it is free.
// Not thread safe: its users hold the library lock.
class ArchiveArena {
public:
    static constexpr u32 kRunBytes = 4096;
    static constexpr u64 kBlockBytes = 2ull << 20;  // 512 runs

    explicit ArchiveArena(const HighBlockSource& source);  // takes no memory yet
    ~ArchiveArena();  // gives every block back

    // Bytes (> 0) rounded up to whole runs, contiguous in one block, uncleared
    // and 4096-aligned. nullptr for 0, more than a block or no memory.
    void* take(u64 bytes);
    // nullptr ignored; an emptied block goes back to the source.
    void give(void* p);

    u64 held_bytes() const { return u64{blocks_.size()} * kBlockBytes; }
    // Bytes in live allocations, rounded to whole runs.
    u64 used_bytes() const;
    u32 blocks_held() const { return blocks_.size(); }
    // The source's free_bytes answer, or 0 when it has none.
    u64 source_free_bytes() const;

private:
    static constexpr u32 kRunCount = static_cast<u32>(kBlockBytes / kRunBytes);
    // A block of the source, and which of its runs are taken.
    struct Block {
        u64 phys = 0;
        u8* base = nullptr;
        u64 taken[kRunCount / 64]{};
        u16 length[kRunCount]{};  // runs of the allocation starting here, or 0
        u32 used = 0;             // taken runs
    };

    static u32 first_fit(const Block& b, u32 runs);
    static void mark(Block& b, u32 start, u32 runs);

    HighBlockSource source_{};
    NothrowArray<Block> blocks_;
};

// The arena the lhasa glue allocates from, nullptr outside a decode; returns
// the previous one. Safe as a global because all decoding runs under the
// library lock.
ArchiveArena* archive_arena_set_current(ArchiveArena* arena);
// The C side of the lhasa glue: cleared memory, nullptr without an arena or
// when memory runs out.
extern "C" void* archive_arena_c_take(usize bytes);
extern "C" void archive_arena_c_give(void* p);

}
