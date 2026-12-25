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

#include "check.hpp"
#include "libs/dos/hunk.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kHeader = 0x3F3;
constexpr u32 kName = 1000;
constexpr u32 kCode = 1001;
constexpr u32 kData = 1002;
constexpr u32 kBss = 1003;
constexpr u32 kReloc32 = 1004;
constexpr u32 kSymbol = 1008;
constexpr u32 kDebug = 1009;
constexpr u32 kEnd = 1010;

struct HunkFile {
    std::vector<u8> bytes;

    void push_long(u32 value) {
        bytes.push_back(static_cast<u8>(value >> 24));
        bytes.push_back(static_cast<u8>(value >> 16));
        bytes.push_back(static_cast<u8>(value >> 8));
        bytes.push_back(static_cast<u8>(value));
    }

    void push_word(u32 value) {
        bytes.push_back(static_cast<u8>(value >> 8));
        bytes.push_back(static_cast<u8>(value));
    }
};

struct BumpAllocator {
    u32 next = 0x1000;
    u32 used = 0;
    u32 fail_after = 0xFFFFFFFF;
    std::vector<u32> flags;  // what each hunk asked for
};

u32 bump_alloc(void* ctx, u32 bytes, u32 flags) {
    auto& allocator = *static_cast<BumpAllocator*>(ctx);
    allocator.flags.push_back(flags);
    if (allocator.used == allocator.fail_after) {
        return 0;
    }
    const u32 address = allocator.next;
    allocator.next = (allocator.next + bytes + 7) & ~7u;
    ++allocator.used;
    return address;
}

struct Fixture {
    u8 memory[64 * 1024] = {};
    GuestMemory mem{memory, 64 * 1024};
    BumpAllocator bump;
};

struct Loaded {
    HunkError error;
    u32 seglist;
};

Loaded load(const std::vector<u8>& bytes, GuestMemory& mem, BumpAllocator& bump) {
    const HunkAllocator allocator{bump_alloc, &bump};
    u32 seglist = 0;
    const HunkError error = hunk_load(bytes.data(), bytes.size(), mem, allocator, seglist);
    return {error, seglist};
}

void put_header(HunkFile& file, const std::vector<u32>& size_longs) {
    file.push_long(kHeader);
    file.push_long(0);
    file.push_long(static_cast<u32>(size_longs.size()));
    file.push_long(0);
    file.push_long(static_cast<u32>(size_longs.size()) - 1);
    for (u32 size : size_longs) {
        file.push_long(size);
    }
}

u32 read_long(const GuestMemory& mem, u32 addr) {
    u32 value = 0;
    CHECK(mem.read32(addr, value));
    return value;
}

// The root of an overlaid file ends at HUNK_OVERLAY, here before its second
// hunk came, and its table is found. A node's hunks are numbered on from the
// root's, whose addresses its relocations take from the hunk table.
void an_overlaid_file_loads_in_parts() {
    HunkFile file;
    for (u32 v : {kHeader, 0u, 3u, 0u, 1u, 1u, 0u, kCode, 1u, 0x4E714E75u, kEnd, 1013u, 1u, 0xAAu,
                  0xBBu, 1014u}) {
        file.push_long(v);
    }
    const u64 node_at = file.bytes.size();
    for (u32 v : {kHeader, 0u, 3u, 2u, 2u, 2u, kCode, 2u, 0u, 4u, 1004u, 1u, 0u, 0u, 1u, 2u, 4u, 0u,
                  kEnd, 1014u, 0x12345678u}) {
        file.push_long(v);
    }
    Fixture fixture;
    const HunkAllocator allocator{bump_alloc, &fixture.bump};
    u32 root = 0;
    HunkNode part{};
    CHECK(hunk_load(file.bytes.data(), file.bytes.size(), fixture.mem, allocator, root, part) ==
          HunkError::Ok);
    CHECK(part.overlaid);
    CHECK_EQ(part.hunks, 3u);
    CHECK_EQ(part.last, 1u);
    CHECK_EQ(part.overlay_longs, 2u);
    CHECK_EQ(part.overlay_at, 13u * 4);
    CHECK_EQ(part.end, node_at - 4);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x4E714E75u);

    constexpr u32 kTable = 0x100;
    CHECK(fixture.mem.write32(kTable, root));
    HunkNode node{};
    node.table = kTable;
    node.table_hunks = 3;
    u32 seglist = 0;
    CHECK(hunk_load(file.bytes.data() + node_at, file.bytes.size() - node_at, fixture.mem,
                    allocator, seglist, node) == HunkError::Ok);
    CHECK(!node.overlaid);
    CHECK_EQ(node.first, 2u);
    CHECK_EQ(node.last, 2u);
    CHECK_EQ(node.end, 19u * 4);
    const u32 data = (seglist << 2) + 4;
    CHECK_EQ(read_long(fixture.mem, data), (root << 2) + 4);
    CHECK_EQ(read_long(fixture.mem, data + 4), data + 4);

    // A hunk the table has no room for, and one not loaded.
    node.table_hunks = 2;
    CHECK(hunk_load(file.bytes.data() + node_at, file.bytes.size() - node_at, fixture.mem,
                    allocator, seglist, node) == HunkError::BadHeader);
    node.table_hunks = 3;
    CHECK(fixture.mem.write32(kTable, 0));
    CHECK(hunk_load(file.bytes.data() + node_at, file.bytes.size() - node_at, fixture.mem,
                    allocator, seglist, node) == HunkError::BadReloc);
    // A table that the file ends in.
    HunkNode cut{};
    CHECK(hunk_load(file.bytes.data(), 14 * 4, fixture.mem, allocator, root, cut) ==
          HunkError::Truncated);
}

void loads_one_code_hunk() {
    HunkFile file;
    put_header(file, {2});
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x11111111);
    file.push_long(0x11111112);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(loaded.seglist, 0x401u);
    CHECK_EQ(read_long(fixture.mem, 0x1000), 16u);
    CHECK_EQ(read_long(fixture.mem, 0x1004), 0u);
    const u8 expected[8] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x12};
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(fixture.memory[0x1008 + i], expected[i]);
    }
}

void reloc32_adds_the_target_data_address() {
    HunkFile file;
    put_header(file, {2, 1});
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x11111111);
    file.push_long(0x10);
    file.push_long(kReloc32);
    file.push_long(1);
    file.push_long(1);
    file.push_long(4);
    file.push_long(0);
    file.push_long(kEnd);
    file.push_long(kData);
    file.push_long(1);
    file.push_long(0x22222222);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(fixture.bump.next, 0x1020u);
    CHECK_EQ(read_long(fixture.mem, 0x100C), 0x1028u);
    CHECK_EQ(read_long(fixture.mem, 0x1018), 0x22222222u);
}

void copies_only_the_body_size_of_a_short_hunk() {
    HunkFile file;
    put_header(file, {4});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0x44444444);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1000), 24u);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x44444444u);
    for (u32 i = 4; i < 16; ++i) {
        CHECK_EQ(fixture.memory[0x1008 + i], 0u);
    }
}

void bss_segment_is_zero_filled() {
    HunkFile file;
    put_header(file, {4});
    file.push_long(kBss);
    file.push_long(4);
    file.push_long(kEnd);

    Fixture fixture;
    for (u32 i = 0x1000; i < 0x1018; ++i) {
        fixture.memory[i] = 0xFF;
    }
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1000), 24u);
    CHECK_EQ(read_long(fixture.mem, 0x1004), 0u);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(fixture.memory[0x1008 + i], 0u);
    }
}

void segment_chain_links_head_to_tail() {
    HunkFile file;
    put_header(file, {1, 1, 1});
    for (u32 i = 0; i < 3; ++i) {
        file.push_long(kData);
        file.push_long(1);
        file.push_long(0x1000u + i);
        file.push_long(kEnd);
    }

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(loaded.seglist, (0x1000u + 4) >> 2);
    CHECK_EQ(read_long(fixture.mem, 0x1004), (0x1010u + 4) >> 2);
    CHECK_EQ(read_long(fixture.mem, 0x1014), (0x1020u + 4) >> 2);
    CHECK_EQ(read_long(fixture.mem, 0x1024), 0u);
}

// As LoadSeg accepts: a hunk without HUNK_END ends where the next one's
// CODE, DATA or BSS begins, its memory flags masked off, and only the last
// hunk has the HUNK_END. An empty chip hunk in the middle, as some packed
// programs have, loads too, and relocations before the next type apply.
void a_following_hunk_ends_one_without_hunk_end() {
    HunkFile file;
    put_header(file, {2, 0 | 0x40000000, 1, 1});
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x11111111);
    file.push_long(0);
    file.push_long(kReloc32);
    file.push_long(1);
    file.push_long(2);
    file.push_long(4);
    file.push_long(0);
    file.push_long(kCode | 0x40000000);
    file.push_long(0);
    file.push_long(kData);
    file.push_long(1);
    file.push_long(0x33333333);
    file.push_long(kBss);
    file.push_long(1);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK(fixture.bump.flags == (std::vector<u32>{0, 2, 0, 0}));
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x11111111u);
    CHECK_EQ(read_long(fixture.mem, 0x100C), 0x1020u);  // hunk 2's data
    CHECK_EQ(read_long(fixture.mem, 0x1020), 0x33333333u);
    CHECK_EQ(read_long(fixture.mem, 0x1030), 0u);

    // The last hunk still needs its end, and a cut file still fails.
    HunkFile cut;
    put_header(cut, {1, 1});
    cut.push_long(kCode);
    cut.push_long(1);
    cut.push_long(0x4E754E75);
    cut.push_long(kCode);
    cut.push_long(1);
    cut.push_long(0x4E754E75);
    Fixture again;
    CHECK(load(cut.bytes, again.mem, again.bump).error == HunkError::Truncated);
}

void each_hunk_asks_for_its_memory() {
    HunkFile file;
    put_header(file, {1 | 0x40000000, 1 | 0x80000000, 1, 1 | 0xC0000000});
    file.push_long(0x00000202);  // the long after a size with both flags
    for (u32 i = 0; i < 4; ++i) {
        file.push_long(kCode);
        file.push_long(1);
        file.push_long(0x4E754E75);
        file.push_long(kEnd);
    }
    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::Ok);
    CHECK(fixture.bump.flags == (std::vector<u32>{2, 4, 0, 0x202}));
}

void rejects_bad_magic() {
    HunkFile file;
    file.push_long(0x3F4);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::BadHeader);
}

void rejects_a_file_cut_inside_a_code_hunk() {
    HunkFile file;
    put_header(file, {2});
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x11111111);
    file.push_long(0x11111112);
    file.push_long(kEnd);
    file.bytes.resize(file.bytes.size() - 8);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::Truncated);
}

void rejects_a_reloc_offset_beyond_the_hunk() {
    HunkFile file;
    put_header(file, {1});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0);
    file.push_long(kReloc32);
    file.push_long(1);
    file.push_long(0);
    file.push_long(4);
    file.push_long(0);
    file.push_long(kEnd);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::BadReloc);
}

void rejects_a_reloc_to_a_hunk_that_does_not_exist() {
    HunkFile file;
    put_header(file, {1, 1});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0);
    file.push_long(kReloc32);
    file.push_long(1);
    file.push_long(5);
    file.push_long(0);
    file.push_long(0);
    file.push_long(kEnd);
    file.push_long(kData);
    file.push_long(1);
    file.push_long(0);
    file.push_long(kEnd);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::BadReloc);
}

void rejects_a_huge_declared_size_without_overflow() {
    HunkFile file;
    put_header(file, {0x3FFFFFFF});

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::OutOfMemory);
}

void loads_more_than_64_hunks() {
    constexpr u32 kCount = 200;
    HunkFile file;
    put_header(file, std::vector<u32>(kCount, 1));
    for (u32 i = 0; i < kCount; ++i) {
        file.push_long(kCode);
        file.push_long(1);
        file.push_long(0x70000000 + i);
        file.push_long(kEnd);
    }

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    u32 count = 0;
    for (u32 at = loaded.seglist; at != 0 && count <= kCount; ++count) {
        CHECK_EQ(read_long(fixture.mem, (at << 2) + 4), 0x70000000 + count);
        at = read_long(fixture.mem, at << 2);
    }
    CHECK_EQ(count, kCount);
}

void passes_over_a_spare_hunk_end() {
    HunkFile file;
    put_header(file, {1, 0, 1});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0x4E714E75);
    file.push_long(kEnd);
    file.push_long(kBss);
    file.push_long(0);
    file.push_long(kEnd);
    file.push_long(kEnd);
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0x70014E75);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    const u32 second = read_long(fixture.mem, loaded.seglist << 2);
    const u32 third = read_long(fixture.mem, second << 2);
    CHECK_EQ(read_long(fixture.mem, (third << 2) + 4), 0x70014E75u);
    CHECK_EQ(read_long(fixture.mem, third << 2), 0u);
}

void rejects_more_hunks_than_the_file_has_sizes_for() {
    HunkFile file;
    file.push_long(kHeader);
    file.push_long(0);
    file.push_long(0xFFFFFFFF);
    file.push_long(0);
    file.push_long(0xFFFFFFFE);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::Truncated);
}

void fails_when_the_second_allocation_fails() {
    HunkFile file;
    put_header(file, {1, 1});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0);
    file.push_long(kEnd);
    file.push_long(kData);
    file.push_long(1);
    file.push_long(0);
    file.push_long(kEnd);

    Fixture fixture;
    fixture.bump.fail_after = 1;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::OutOfMemory);
    CHECK_EQ(fixture.bump.used, 1u);
}

void rejects_a_drel32_hunk() {
    HunkFile file;
    put_header(file, {1});
    file.push_long(1015);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::UnsupportedHunk);
}

void rejects_an_unknown_hunk_type() {
    HunkFile file;
    put_header(file, {1});
    file.push_long(0x1234);

    Fixture fixture;
    CHECK(load(file.bytes, fixture.mem, fixture.bump).error == HunkError::UnsupportedHunk);
}

void consumes_the_extra_long_when_both_size_flags_are_set() {
    HunkFile file;
    file.push_long(kHeader);
    file.push_long(0);
    file.push_long(1);
    file.push_long(0);
    file.push_long(0);
    file.push_long(0xC0000002);
    file.push_long(0);
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x11111111);
    file.push_long(0x22222222);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1000), 16u);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x11111111u);
    CHECK_EQ(read_long(fixture.mem, 0x100C), 0x22222222u);
}

void a_single_size_flag_adds_no_extra_long() {
    HunkFile file;
    file.push_long(kHeader);
    file.push_long(0);
    file.push_long(1);
    file.push_long(0);
    file.push_long(0);
    file.push_long(0x80000001);
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0x33333333);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1000), 12u);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x33333333u);
}

void a_hunk_type_marked_for_chip_memory_loads() {
    HunkFile file;
    put_header(file, {0x40000001, 1});
    file.push_long(kCode | 0x40000000);
    file.push_long(1);
    file.push_long(0x44444444);
    file.push_long(kEnd);
    file.push_long(kData | 0x40000000);
    file.push_long(1);
    file.push_long(0x55555555);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x44444444u);
    const u32 next = read_long(fixture.mem, loaded.seglist << 2);
    CHECK_EQ(read_long(fixture.mem, (next << 2) + 4), 0x55555555u);
}

void reloc32short_applies_word_offsets_and_skips_the_padding() {
    HunkFile file;
    put_header(file, {2, 1});
    file.push_long(kCode);
    file.push_long(2);
    file.push_long(0x20);
    file.push_long(0x30);
    file.push_long(1020);
    file.push_word(2);
    file.push_word(1);
    file.push_word(0);
    file.push_word(4);
    file.push_word(0);
    file.push_word(0);
    file.push_long(kEnd);
    file.push_long(kData);
    file.push_long(1);
    file.push_long(0x22222222);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x20u + 0x1018u);
    CHECK_EQ(read_long(fixture.mem, 0x100C), 0x30u + 0x1018u);
}

void symbol_debug_and_name_blocks_are_skipped() {
    HunkFile file;
    put_header(file, {1});
    file.push_long(kCode);
    file.push_long(1);
    file.push_long(0x12345678);
    file.push_long(kSymbol);
    file.push_long(2);
    file.push_long(0x4E414D45);
    file.push_long(0);
    file.push_long(0xDEADBEEF);
    file.push_long(0);
    file.push_long(kDebug);
    file.push_long(1);
    file.push_long(0xCAFEBABE);
    file.push_long(kName);
    file.push_long(1);
    file.push_long(0x11223344);
    file.push_long(kEnd);

    Fixture fixture;
    const Loaded loaded = load(file.bytes, fixture.mem, fixture.bump);
    CHECK(loaded.error == HunkError::Ok);
    CHECK_EQ(read_long(fixture.mem, 0x1008), 0x12345678u);
}

void rejects_a_total_larger_than_guest_memory() {
    HunkFile file;
    put_header(file, {4});
    file.push_long(kCode);
    file.push_long(4);
    for (u32 i = 0; i < 4; ++i) {
        file.push_long(0x1000u + i);
    }
    file.push_long(kEnd);

    u8 memory[16] = {};
    GuestMemory mem{memory, 16};
    BumpAllocator bump;
    CHECK(load(file.bytes, mem, bump).error == HunkError::OutOfMemory);
}

}

int main() {
    a_hunk_type_marked_for_chip_memory_loads();
    loads_one_code_hunk();
    an_overlaid_file_loads_in_parts();
    reloc32_adds_the_target_data_address();
    copies_only_the_body_size_of_a_short_hunk();
    bss_segment_is_zero_filled();
    segment_chain_links_head_to_tail();
    a_following_hunk_ends_one_without_hunk_end();
    each_hunk_asks_for_its_memory();
    rejects_bad_magic();
    rejects_a_file_cut_inside_a_code_hunk();
    rejects_a_reloc_offset_beyond_the_hunk();
    rejects_a_reloc_to_a_hunk_that_does_not_exist();
    rejects_a_huge_declared_size_without_overflow();
    loads_more_than_64_hunks();
    passes_over_a_spare_hunk_end();
    rejects_more_hunks_than_the_file_has_sizes_for();
    fails_when_the_second_allocation_fails();
    rejects_a_drel32_hunk();
    rejects_an_unknown_hunk_type();
    consumes_the_extra_long_when_both_size_flags_are_set();
    a_single_size_flag_adds_no_extra_long();
    reloc32short_applies_word_offsets_and_skips_the_padding();
    symbol_debug_and_name_blocks_are_skipped();
    rejects_a_total_larger_than_guest_memory();
    return check::finish("test_hunk");
}
