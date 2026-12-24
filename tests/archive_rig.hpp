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

#include "archive/archive_arena.hpp"
#include "check.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

// What the tests that read archives from the fixtures share.
namespace archive_rig {

using namespace hombre;

inline std::vector<u8> load(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (f == nullptr) {
        return {};
    }
    CHECK(std::fseek(f, 0, SEEK_END) == 0);
    const long end = std::ftell(f);
    CHECK(end >= 0);
    std::rewind(f);
    const usize size = end > 0 ? static_cast<usize>(end) : 0;
    std::vector<u8> data(size);
    if (size > 0) {
        CHECK(std::fread(data.data(), 1, size, f) == size);
    }
    std::fclose(f);
    return data;
}

// The blocks of an ArchiveArena, from the heap.
struct HeapBlocks {
    bool allow = true;
    u32 out = 0;
    u64 free_answer = 0;

    static u64 take(void* ctx) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        if (!blocks.allow) {
            return 0;
        }
        void* block = std::aligned_alloc(static_cast<usize>(ArchiveArena::kRunBytes),
                                         static_cast<usize>(ArchiveArena::kBlockBytes));
        if (block == nullptr) {
            return 0;
        }
        ++blocks.out;
        return static_cast<u64>(reinterpret_cast<usize>(block));
    }
    static void give(void* ctx, u64 phys) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        CHECK(phys != 0);
        std::free(reinterpret_cast<void*>(static_cast<usize>(phys)));
        --blocks.out;
    }
    static u8* at(void*, u64 phys) {
        return reinterpret_cast<u8*>(static_cast<usize>(phys));
    }
    static u64 free_bytes(void* ctx) {
        return static_cast<HeapBlocks*>(ctx)->free_answer;
    }
    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, &free_bytes};
    }
};

}  // namespace archive_rig
