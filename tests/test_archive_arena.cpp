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

#include "archive/archive_arena.hpp"
#include "check.hpp"
#include "failing_memory.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u64 kBase = 0x100000000ull;
constexpr u64 kBlock = ArchiveArena::kBlockBytes;
constexpr u32 kRun = ArchiveArena::kRunBytes;

// Blocks of fake memory, filled with 0xEE so that memory that should have
// been cleared and was not shows it.
struct FakeSource {
    // One extra run gives at() room to align the blocks, which the host
    // allocator does not guarantee.
    explicit FakeSource(u32 blocks) : memory(blocks * kBlock + kRun, 0xEE) {
        for (u32 i = blocks; i-- > 0;) {
            free.push_back(kBase + i * kBlock);
        }
    }
    std::vector<u8> memory;
    std::vector<u64> free;
    u32 out = 0;
    u64 free_answer = 0;

    static u64 take(void* ctx) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        if (s.free.empty()) {
            return 0;
        }
        const u64 block = s.free.back();
        s.free.pop_back();
        ++s.out;
        return block;
    }
    static void give(void* ctx, u64 phys) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        CHECK(phys >= kBase && (phys - kBase) % kBlock == 0);
        s.free.push_back(phys);
        --s.out;
    }
    static u8* at(void* ctx, u64 phys) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        CHECK(phys >= kBase && phys - kBase < s.memory.size());
        const usize misalign = reinterpret_cast<usize>(s.memory.data()) % kRun;
        const usize align = (kRun - misalign) % kRun;
        return s.memory.data() + align + static_cast<usize>(phys - kBase);
    }
    static u64 free_bytes(void* ctx) {
        return static_cast<FakeSource*>(ctx)->free_answer;
    }
    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, &free_bytes};
    }
};

void a_single_take_and_give() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(arena.held_bytes(), 0u);
    CHECK_EQ(arena.used_bytes(), 0u);
    void* p = arena.take(100);
    CHECK(p != nullptr);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(arena.held_bytes(), kBlock);
    CHECK_EQ(arena.used_bytes(), u64{kRun});
    CHECK_EQ(src.out, 1u);
    arena.give(p);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(arena.held_bytes(), 0u);
    CHECK_EQ(arena.used_bytes(), 0u);
    CHECK_EQ(src.out, 0u);
    arena.give(nullptr);
    CHECK_EQ(arena.blocks_held(), 0u);
}

void contiguity_and_alignment() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    u8* a = static_cast<u8*>(arena.take(5000));  // two runs
    u8* b = static_cast<u8*>(arena.take(1));     // one run
    CHECK(a != nullptr && b != nullptr);
    CHECK(reinterpret_cast<usize>(a) % kRun == 0);
    CHECK(reinterpret_cast<usize>(b) % kRun == 0);
    CHECK_EQ(reinterpret_cast<usize>(b) - reinterpret_cast<usize>(a), kRun * 2);
    CHECK_EQ(arena.blocks_held(), 1u);
    for (u32 i = 0; i < kRun * 2; ++i) {
        a[i] = static_cast<u8>(i);
    }
    CHECK_EQ(a[kRun * 2 - 1], static_cast<u8>(kRun * 2 - 1));
    CHECK_EQ(arena.used_bytes(), u64{3} * kRun);
}

void two_takes_share_a_block() {
    FakeSource src(2);
    ArchiveArena arena(src.source());
    void* a = arena.take(kRun);
    void* b = arena.take(kRun);
    CHECK(a != nullptr && b != nullptr);
    CHECK(a != b);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(src.out, 1u);
    CHECK_EQ(arena.used_bytes(), u64{2} * kRun);
}

void a_take_past_the_free_span_opens_another_block() {
    FakeSource src(2);
    ArchiveArena arena(src.source());
    void* small = arena.take(kRun);
    CHECK(small != nullptr);
    void* whole = arena.take(kBlock);
    CHECK(whole != nullptr);
    CHECK(whole != small);
    CHECK_EQ(arena.blocks_held(), 2u);
    CHECK_EQ(src.out, 2u);
    CHECK_EQ(arena.used_bytes(), kBlock + kRun);
}

void the_last_give_returns_the_block() {
    FakeSource src(2);
    ArchiveArena arena(src.source());
    void* a = arena.take(kRun);
    void* b = arena.take(2 * kRun);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(src.out, 1u);
    arena.give(a);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(src.out, 1u);
    CHECK_EQ(arena.used_bytes(), u64{2} * kRun);
    arena.give(b);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(arena.held_bytes(), 0u);
    CHECK_EQ(arena.used_bytes(), 0u);
    CHECK_EQ(src.out, 0u);
}

void a_whole_block_fits_and_larger_does_not() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    CHECK(arena.take(0) == nullptr);
    CHECK(arena.take(kBlock + 1) == nullptr);
    CHECK(arena.take(~u64{0}) == nullptr);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(src.out, 0u);
    u8* p = static_cast<u8*>(arena.take(kBlock));
    CHECK(p != nullptr);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(arena.held_bytes(), kBlock);
    CHECK_EQ(arena.used_bytes(), kBlock);
    p[0] = 1;
    p[kBlock - 1] = 2;
    CHECK_EQ(p[kBlock - 1], 2u);
    CHECK(arena.take(kRun) == nullptr);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(arena.used_bytes(), kBlock);
    arena.give(p);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(src.out, 0u);
}

void a_source_without_blocks_gives_nothing() {
    FakeSource src(0);
    ArchiveArena arena(src.source());
    CHECK(arena.take(kRun) == nullptr);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(arena.held_bytes(), 0u);
    CHECK_EQ(arena.used_bytes(), 0u);
    CHECK_EQ(src.out, 0u);

    FakeSource one(1);
    ArchiveArena other(one.source());
    void* p = other.take(kBlock);
    CHECK(p != nullptr);
    CHECK(other.take(1) == nullptr);
    CHECK_EQ(other.blocks_held(), 1u);
    CHECK_EQ(other.used_bytes(), kBlock);
    CHECK_EQ(one.out, 1u);
}

void a_smaller_take_fills_a_hole() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    u8* a = static_cast<u8*>(arena.take(3 * kRun));
    u8* b = static_cast<u8*>(arena.take(2 * kRun));
    u8* c = static_cast<u8*>(arena.take(kRun));
    CHECK(a != nullptr && b != nullptr && c != nullptr);
    CHECK_EQ(arena.used_bytes(), u64{6} * kRun);
    arena.give(b);
    CHECK_EQ(arena.used_bytes(), u64{4} * kRun);
    CHECK_EQ(arena.blocks_held(), 1u);
    u8* d = static_cast<u8*>(arena.take(kRun));
    CHECK(d == b);
    CHECK_EQ(arena.blocks_held(), 1u);
    CHECK_EQ(src.out, 1u);
    CHECK_EQ(arena.used_bytes(), u64{5} * kRun);
}

void the_c_hooks_use_the_current_arena() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    CHECK(archive_arena_c_take(64) == nullptr);
    archive_arena_c_give(nullptr);
    CHECK(archive_arena_set_current(&arena) == nullptr);
    u8* raw = static_cast<u8*>(arena.take(100));
    CHECK(raw != nullptr);
    for (u32 i = 0; i < 100; ++i) {
        raw[i] = 0xEE;
    }
    arena.give(raw);
    CHECK_EQ(arena.blocks_held(), 0u);
    u8* p = static_cast<u8*>(archive_arena_c_take(100));
    CHECK(p != nullptr);
    CHECK(p == raw);
    bool cleared = true;
    for (u32 i = 0; i < 100; ++i) {
        cleared = cleared && p[i] == 0;
    }
    CHECK(cleared);
    archive_arena_c_give(p);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(src.out, 0u);
    archive_arena_c_give(nullptr);
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK(archive_arena_set_current(nullptr) == &arena);
    CHECK(archive_arena_c_take(64) == nullptr);
}

void the_destructor_returns_every_block() {
    FakeSource src(3);
    {
        ArchiveArena arena(src.source());
        CHECK(arena.take(kRun) != nullptr);
        CHECK(arena.take(kBlock) != nullptr);
        CHECK(arena.take(kBlock) != nullptr);
        CHECK_EQ(arena.blocks_held(), 3u);
        CHECK_EQ(src.out, 3u);
    }
    CHECK_EQ(src.out, 0u);
    CHECK_EQ(src.free.size(), 3u);
}

void source_free_bytes_follows_the_source() {
    FakeSource src(1);
    src.free_answer = 5 * kBlock;
    ArchiveArena arena(src.source());
    CHECK_EQ(arena.source_free_bytes(), 5 * kBlock);
    src.free_answer = kRun;
    CHECK_EQ(arena.source_free_bytes(), u64{kRun});
    HighBlockSource plain = src.source();
    plain.free_bytes = nullptr;
    ArchiveArena bare(plain);
    CHECK_EQ(bare.source_free_bytes(), 0u);
}

void a_block_the_table_cannot_hold_goes_back() {
    FakeSource src(1);
    ArchiveArena arena(src.source());
    {
        FailingMemory none(0);
        CHECK(arena.take(kRun) == nullptr);
    }
    CHECK_EQ(arena.blocks_held(), 0u);
    CHECK_EQ(arena.used_bytes(), 0u);
    CHECK_EQ(src.out, 0u);
    CHECK(arena.take(kRun) != nullptr);
}

}  // namespace

int main() {
    a_single_take_and_give();
    contiguity_and_alignment();
    two_takes_share_a_block();
    a_take_past_the_free_span_opens_another_block();
    the_last_give_returns_the_block();
    a_whole_block_fits_and_larger_does_not();
    a_source_without_blocks_gives_nothing();
    a_smaller_take_fills_a_hole();
    the_c_hooks_use_the_current_arena();
    the_destructor_returns_every_block();
    source_free_bytes_follows_the_source();
    a_block_the_table_cannot_hold_goes_back();
    return check::finish("test_archive_arena");
}
