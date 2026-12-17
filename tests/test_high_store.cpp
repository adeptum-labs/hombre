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
#include "failing_memory.hpp"
#include "high_store.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u64 kBase = 0x100000000ull;
constexpr u64 kBlock = HighStore::kBlockBytes;

// Blocks of fake memory, filled with 0xEE so that a page that should have
// been cleared and was not sends a walk astray.
struct FakeSource {
    explicit FakeSource(u32 blocks) : memory(blocks * kBlock, 0xEE) {
        for (u32 i = blocks; i-- > 0;) {
            free.push_back(kBase + i * kBlock);
        }
    }
    std::vector<u8> memory;
    std::vector<u64> free;
    u32 out = 0;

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
        return s.memory.data() + (phys - kBase);
    }
    HighBlockSource source() { return HighBlockSource{this, &take, &give, &at}; }
};

u8 pattern(u32 i) {
    return static_cast<u8>(i * 31 + i / 4096);
}

void a_small_object_takes_one_page() {
    FakeSource src(2);
    HighStore store;
    CHECK(store.init(src.source()));
    const u32 h = store.create(100);
    CHECK_EQ(h, 1u);
    CHECK_EQ(store.room(h), 4096u);
    CHECK_EQ(store.pages_used(), 1u);
    CHECK_EQ(store.blocks_held(), 1u);
    CHECK_EQ(src.out, 1u);
}

void objects_share_a_block() {
    FakeSource src(2);
    HighStore store;
    CHECK(store.init(src.source()));
    CHECK(store.create(1) != 0);
    CHECK(store.create(4096) != 0);
    CHECK(store.create(10) != 0);
    CHECK_EQ(store.blocks_held(), 1u);
    CHECK_EQ(store.pages_used(), 3u);
}

void contents_survive_growth_through_two_levels() {
    FakeSource src(4);
    HighStore store;
    CHECK(store.init(src.source()));
    const u32 h = store.create(4096);
    std::vector<u8> data(3u << 20);
    for (u32 i = 0; i < data.size(); ++i) {
        data[i] = pattern(i);
    }
    store.write(h, 0, data.data(), 4096);
    CHECK(store.grow(h, 3u << 20));
    CHECK_EQ(store.room(h), u64{3u << 20});
    // 768 data pages, a root and two pages of addresses under it.
    CHECK_EQ(store.pages_used(), 771u);
    CHECK_EQ(store.blocks_held(), 2u);
    store.write(h, 4096, data.data() + 4096, static_cast<u32>(data.size()) - 4096);
    std::vector<u8> back(data.size());
    for (u32 pos = 0; pos < back.size(); pos += 1000) {
        const u32 n = back.size() - pos < 1000 ? static_cast<u32>(back.size()) - pos : 1000;
        store.read(h, pos, back.data() + pos, n);
    }
    CHECK(back == data);
    store.destroy(h);
    CHECK_EQ(store.pages_used(), 0u);
    CHECK_EQ(store.blocks_held(), 0u);
    CHECK_EQ(src.out, 0u);
}

void a_failed_create_takes_nothing() {
    FakeSource src(1);  // 512 pages
    HighStore store;
    CHECK(store.init(src.source()));
    // 256 data pages and a root each.
    CHECK(store.create(1u << 20) != 0);
    CHECK_EQ(store.pages_used(), 257u);
    CHECK_EQ(store.create(1u << 20), 0u);
    CHECK_EQ(store.pages_used(), 257u);
    CHECK_EQ(src.out, 1u);
}

void a_failed_grow_keeps_the_contents() {
    FakeSource src(1);
    HighStore store;
    CHECK(store.init(src.source()));
    const u32 h = store.create(4);
    store.write(h, 0, reinterpret_cast<const u8*>("abcd"), 4);
    CHECK(!store.grow(h, 4u << 20));
    u8 back[4]{};
    store.read(h, 0, back, 4);
    CHECK(back[0] == 'a' && back[3] == 'd');
    CHECK(store.room(h) >= 4096u);
}

void bad_handles_do_nothing() {
    FakeSource src(1);
    HighStore store;
    CHECK(store.init(src.source()));
    u8 byte = 7;
    store.read(0, 0, &byte, 1);
    store.write(9, 0, &byte, 1);
    CHECK(!store.grow(0, 10));
    store.destroy(5);
    CHECK_EQ(store.room(3), 0u);
    const u32 h = store.create(1);
    store.destroy(h);
    CHECK_EQ(store.room(h), 0u);
    // Past the room nothing is read or written.
    const u32 g = store.create(1);
    store.write(g, 4090, &byte, 7);
    CHECK_EQ(byte, 7u);
}

void the_table_grows() {
    FakeSource src(4);  // 2048 pages
    HighStore store;
    CHECK(store.init(src.source()));
    std::vector<u32> handles;
    for (u32 i = 0; i < 1500; ++i) {
        const u32 h = store.create(1);
        CHECK(h != 0);
        handles.push_back(h);
    }
    CHECK_EQ(store.pages_used(), 1500u);
    for (u32 i = 0; i < 10; ++i) {
        store.destroy(handles[i]);
    }
    for (u32 i = 0; i < 10; ++i) {
        CHECK_EQ(store.create(1), handles[9 - i]);
    }
    CHECK_EQ(store.pages_used(), 1500u);
}

void a_table_that_cannot_grow_takes_nothing() {
    FakeSource src(1);
    HighStore store;
    CHECK(store.init(src.source()));
    for (u32 i = 0; i < 8; ++i) {
        CHECK(store.create(1) != 0);
    }
    const u64 pages = store.pages_used();
    {
        FailingMemory none(0);
        CHECK_EQ(store.create(1), 0u);
    }
    CHECK_EQ(store.pages_used(), pages);
    CHECK_EQ(src.out, 1u);
}

void table_pages_count_as_used() {
    FakeSource src(1);
    HighStore store;
    CHECK(store.init(src.source()));
    const u64 page = store.take_table_page();
    CHECK(page != 0);
    CHECK_EQ(store.pages_used(), 1u);
    CHECK_EQ(store.blocks_held(), 1u);
    const u8* at = store.table_page(page);
    CHECK(at != nullptr);
    bool cleared = true;
    for (u32 i = 0; i < HighStore::kPageBytes; ++i) {
        cleared = cleared && at[i] == 0;
    }
    CHECK(cleared);
    store.give_table_page(page);
    CHECK_EQ(store.pages_used(), 0u);
    CHECK_EQ(store.blocks_held(), 0u);
}

}  // namespace

int main() {
    a_small_object_takes_one_page();
    objects_share_a_block();
    contents_survive_growth_through_two_levels();
    a_failed_create_takes_nothing();
    a_failed_grow_keeps_the_contents();
    bad_handles_do_nothing();
    the_table_grows();
    a_table_that_cannot_grow_takes_nothing();
    table_pages_count_as_used();
    return check::finish("test_high_store");
}
