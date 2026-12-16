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

#include "phys_run.hpp"
#include "types.hpp"

namespace hombre {

// The 2 MiB blocks of the PC's memory that the guest cannot reach, which
// RAM:, the hard disk caches and private memory share. Its users hold the
// library lock or run before tasks start, so it has no lock of its own.
// Blocks are handed out last in, first out, the highest first.
class HighPool {
public:
    static constexpr u64 kBlockBytes = 2ull << 20;

    constexpr HighPool() = default;

    // Takes the whole blocks of the runs, in address order. table has room
    // for capacity addresses and outlives the pool; blocks past capacity
    // stay unused. at gives the kernel's pointer to a physical address.
    void init(const PhysRun* runs, u32 count, u64* table, u32 capacity,
              u8* (*at)(void* ctx, u64 phys), void* ctx) {
        table_ = table;
        at_ = at;
        ctx_ = ctx;
        total_ = 0;
        for (u32 r = 0; r < count; ++r) {
            const u64 blocks = runs[r].pages * 4096 / kBlockBytes;
            for (u64 b = 0; b < blocks && total_ < capacity; ++b) {
                table_[total_++] = runs[r].phys + b * kBlockBytes;
            }
        }
        free_ = total_;
    }

    bool ready() const { return total_ != 0; }
    u32 total_blocks() const { return total_; }
    u32 free_blocks() const { return free_; }

    // A free block, cleared when clear is set; 0 when none is left.
    u64 take(bool clear) {
        if (free_ == 0) {
            return 0;
        }
        const u64 phys = table_[--free_];
        if (clear) {
            __builtin_memset(at_(ctx_, phys), 0, kBlockBytes);
        }
        return phys;
    }

    // A block taken before. One too many is ignored.
    void give(u64 phys) {
        if (phys != 0 && free_ < total_) {
            table_[free_++] = phys;
        }
    }

private:
    u64* table_ = nullptr;
    u8* (*at_)(void* ctx, u64 phys) = nullptr;
    void* ctx_ = nullptr;
    u32 total_ = 0;
    u32 free_ = 0;
};

// The cache memory each of disks hard disks gets from a pool of
// pool_bytes: an eighth of the pool shared out, at most 512 MiB a disk, in
// whole blocks; 0 when that is less than 16 MiB.
inline u64 disk_cache_share(u64 pool_bytes, u32 disks) {
    constexpr u64 kMost = 512ull << 20;
    constexpr u64 kLeast = 16ull << 20;
    if (disks == 0) {
        return 0;
    }
    u64 each = pool_bytes / 8 / disks;
    if (each > kMost) {
        each = kMost;
    }
    each &= ~(HighPool::kBlockBytes - 1);
    return each < kLeast ? 0 : each;
}

}
