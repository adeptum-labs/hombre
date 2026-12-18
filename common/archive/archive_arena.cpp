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

#include "archive_arena.hpp"

namespace hombre {

namespace {

// Safe as a global because all decoding runs under the library lock.
ArchiveArena* current_arena = nullptr;

}  // namespace

ArchiveArena::ArchiveArena(const HighBlockSource& source) : source_(source) {}

ArchiveArena::~ArchiveArena() {
    for (const Block& b : blocks_) {
        source_.give(source_.ctx, b.phys);
    }
}

// The first run of a free span of the given length, or kRunCount when there is none.
u32 ArchiveArena::first_fit(const Block& b, u32 runs) {
    u32 start = 0;
    u32 found = 0;
    for (u32 r = 0; r < kRunCount; ++r) {
        if ((b.taken[r / 64] >> (r % 64)) & 1) {
            start = r + 1;
            found = 0;
        } else if (++found == runs) {
            return start;
        }
    }
    return kRunCount;
}

void ArchiveArena::mark(Block& b, u32 start, u32 runs) {
    for (u32 r = start; r < start + runs; ++r) {
        b.taken[r / 64] |= u64{1} << (r % 64);
    }
    b.length[start] = static_cast<u16>(runs);
    b.used += runs;
}

void* ArchiveArena::take(u64 bytes) {
    if (bytes == 0 || bytes > kBlockBytes) {
        return nullptr;
    }
    const u32 runs = static_cast<u32>((bytes + kRunBytes - 1) / kRunBytes);
    for (u32 i = 0; i < blocks_.size(); ++i) {
        Block& b = blocks_[i];
        if (b.used + runs > kRunCount) {
            continue;
        }
        const u32 start = first_fit(b, runs);
        if (start < kRunCount) {
            mark(b, start, runs);
            return b.base + usize{start} * kRunBytes;
        }
    }
    if (source_.take == nullptr) {
        return nullptr;
    }
    const u64 phys = source_.take(source_.ctx);
    if (phys == 0) {
        return nullptr;
    }
    u8* base = source_.at != nullptr ? source_.at(source_.ctx, phys) : nullptr;
    if (base == nullptr) {
        source_.give(source_.ctx, phys);
        return nullptr;
    }
    Block fresh{};
    fresh.phys = phys;
    fresh.base = base;
    mark(fresh, 0, runs);
    if (!blocks_.push_back(fresh)) {
        source_.give(source_.ctx, phys);
        return nullptr;
    }
    return base;
}

void ArchiveArena::give(void* p) {
    if (p == nullptr) {
        return;
    }
    const usize address = reinterpret_cast<usize>(p);
    for (u32 i = 0; i < blocks_.size(); ++i) {
        Block& b = blocks_[i];
        const usize base = reinterpret_cast<usize>(b.base);
        if (address < base || address - base >= kBlockBytes) {
            continue;
        }
        const u32 offset = static_cast<u32>(address - base);
        if (offset % kRunBytes != 0) {
            return;
        }
        const u32 start = offset / kRunBytes;
        const u32 runs = b.length[start];
        if (runs == 0) {
            return;
        }
        b.length[start] = 0;
        for (u32 r = start; r < start + runs; ++r) {
            b.taken[r / 64] &= ~(u64{1} << (r % 64));
        }
        b.used -= runs;
        if (b.used == 0) {
            const u64 phys = b.phys;
            source_.give(source_.ctx, phys);
            blocks_.erase(i);
        }
        return;
    }
}

u64 ArchiveArena::used_bytes() const {
    u64 used = 0;
    for (const Block& b : blocks_) {
        used += u64{b.used} * kRunBytes;
    }
    return used;
}

u64 ArchiveArena::source_free_bytes() const {
    return source_.free_bytes != nullptr ? source_.free_bytes(source_.ctx) : 0;
}

ArchiveArena* archive_arena_set_current(ArchiveArena* arena) {
    ArchiveArena* previous = current_arena;
    current_arena = arena;
    return previous;
}

extern "C" void* archive_arena_c_take(usize bytes) {
    if (current_arena == nullptr) {
        return nullptr;
    }
    void* p = current_arena->take(bytes);
    if (p != nullptr) {
        __builtin_memset(p, 0, bytes);
    }
    return p;
}

extern "C" void archive_arena_c_give(void* p) {
    if (current_arena != nullptr) {
        current_arena->give(p);
    }
}

}
