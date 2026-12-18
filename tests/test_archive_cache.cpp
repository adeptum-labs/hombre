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

#include "archive/archive_cache.hpp"
#include "check.hpp"
#include "failing_memory.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u64 kBase = 0x100000000ull;
constexpr u64 kBlock = ArchiveArena::kBlockBytes;
constexpr u32 kRun = ArchiveArena::kRunBytes;
constexpr u32 kPage = ArchiveCache::kPageBytes;
constexpr u32 kNoItem = ArchiveCache::kNoItem;
using Kind = ArchiveCache::Kind;
using Key = ArchiveCache::Key;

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
    bool refuse = false;

    static u64 take(void* ctx) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        if (s.refuse || s.free.empty()) {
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

Key page_key(u32 volume, u32 stream, u64 offset) {
    return Key{volume, stream, Kind::Page, offset};
}

struct Tracked {
    u32 id;
    bool destroyed = false;
};

u32 destroy_calls = 0;
ArchiveArena* expected_arena = nullptr;

void destroy_tracked(void* object, ArchiveArena& arena) {
    Tracked* tracked = static_cast<Tracked*>(object);
    CHECK(!tracked->destroyed);
    tracked->destroyed = true;
    ++destroy_calls;
    CHECK(&arena == expected_arena);
}

void budget_follows_free_plus_held_and_working_set() {
    constexpr u64 mib = 1ull << 20;
    CHECK_EQ(ArchiveCache::budget(0, 0, 100), 100ull);
    CHECK_EQ(ArchiveCache::budget(800 * mib, 0, 0), 100 * mib);
    CHECK_EQ(ArchiveCache::budget(0, 800 * mib, 0), 100 * mib);
    CHECK_EQ(ArchiveCache::budget(400 * mib, 400 * mib, 0), 100 * mib);
    CHECK_EQ(ArchiveCache::budget(800 * mib, 0, 200 * mib), 200 * mib);
    CHECK_EQ(ArchiveCache::budget(800 * mib, 0, 50 * mib), 100 * mib);
}

void spacing_rounds_to_a_page_and_eight_states() {
    CHECK_EQ(ArchiveCache::spacing(0), 65536u);
    CHECK_EQ(ArchiveCache::spacing(1), 65536u);
    CHECK_EQ(ArchiveCache::spacing(16384), 131072u);
    CHECK_EQ(ArchiveCache::spacing(65536), 524288u);
    CHECK_EQ(ArchiveCache::spacing(70000), 589824u);
}

void find_add_data_and_pins_round_trip() {
    FakeSource src(2);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(4 * kPage);
        const Key key = page_key(1, 2, 0);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(cache.find(key), kNoItem);

        const u32 item = cache.add(key, kPage);
        CHECK(item != kNoItem);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.total_bytes(), u64{kPage});
        CHECK_EQ(cache.offset(item), 0ull);
        CHECK_EQ(cache.bytes(item), u64{kPage});
        CHECK(cache.object(item) == nullptr);
        u8* p = cache.data(item);
        CHECK(p != nullptr);
        p[0] = 0x5A;
        p[kPage - 1] = 0xA5;
        CHECK_EQ(p[0], u8{0x5A});
        CHECK_EQ(p[kPage - 1], u8{0xA5});

        cache.unpin(item);
        const u32 found = cache.find(key);
        CHECK_EQ(found, item);
        CHECK(cache.data(found) == p);
        cache.unpin(found);
        CHECK_EQ(cache.find(page_key(1, 2, 1)), kNoItem);

        cache.remove(item);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(cache.find(key), kNoItem);
        CHECK(cache.data(item) == nullptr);
    }
    CHECK_EQ(src.out, 0u);
}

void find_pins_and_unpin_never_goes_below_zero() {
    FakeSource src(1);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(kPage);
        const Key key = page_key(1, 1, 0);
        const u32 item = cache.add(key, kPage);
        CHECK(item != kNoItem);
        CHECK(!cache.evict_one());
        cache.unpin(item);
        const u32 second = cache.find(key);
        CHECK_EQ(second, item);
        cache.unpin(item);
        cache.unpin(item);
        CHECK(cache.evict_one());
        CHECK_EQ(cache.count(), 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void find_floor_selects_greatest_offset_in_volume_stream_kind() {
    FakeSource src(1);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(16 * kPage);
        const u32 a = cache.add(page_key(1, 1, 0), kPage);
        const u32 b = cache.add(page_key(1, 1, 65536), kPage);
        const u32 c = cache.add(page_key(1, 1, 131072), kPage);
        const u32 other_stream = cache.add(page_key(1, 2, 50000), kPage);
        const u32 other_kind = cache.add(Key{1, 1, Kind::Checkpoint, 50000}, kPage);
        const u32 other_volume = cache.add(page_key(2, 1, 50000), kPage);
        CHECK(a != kNoItem && b != kNoItem && c != kNoItem);
        CHECK(other_stream != kNoItem && other_kind != kNoItem && other_volume != kNoItem);
        cache.unpin_all();

        CHECK_EQ(cache.find_floor(page_key(1, 1, 100000)), b);
        cache.unpin(b);
        CHECK_EQ(cache.find_floor(page_key(1, 1, 65536)), b);
        cache.unpin(b);
        CHECK_EQ(cache.find_floor(page_key(1, 1, 131072)), c);
        cache.unpin(c);
        CHECK_EQ(cache.find_floor(page_key(1, 1, 500)), a);
        cache.unpin(a);
        CHECK_EQ(cache.find_floor(page_key(1, 1, 0)), a);
        cache.unpin(a);
        CHECK_EQ(cache.find_floor(Key{1, 1, Kind::Checkpoint, 49999}), kNoItem);
        CHECK_EQ(cache.find_floor(Key{1, 1, Kind::Checkpoint, 50000}), other_kind);
        cache.unpin(other_kind);
        CHECK_EQ(cache.find_floor(Key{1, 1, Kind::Checkpoint, 60000}), other_kind);
        cache.unpin(other_kind);
        CHECK_EQ(cache.find_floor(page_key(1, 2, 100000)), other_stream);
        cache.unpin(other_stream);
        CHECK_EQ(cache.find_floor(page_key(2, 1, 60000)), other_volume);
        cache.unpin(other_volume);
        CHECK_EQ(cache.find_floor(page_key(3, 1, 100)), kNoItem);
        CHECK_EQ(cache.find_floor(page_key(1, 2, 49999)), kNoItem);
    }
    CHECK_EQ(src.out, 0u);
}

void adding_an_existing_key_replaces_it() {
    FakeSource src(1);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(4 * kPage);
        const Key key = page_key(1, 1, 0);
        const u32 first = cache.add(key, kPage);
        CHECK(first != kNoItem);
        CHECK(cache.data(first) != nullptr);
        CHECK_EQ(cache.find_floor(key), first);

        const u32 second = cache.add(key, 2 * kPage);
        CHECK(second != kNoItem);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.total_bytes(), u64{2 * kPage});
        CHECK_EQ(cache.bytes(second), u64{2 * kPage});
        CHECK_EQ(cache.offset(second), 0ull);
        cache.unpin(second);
        CHECK(cache.evict_one());
        CHECK_EQ(cache.count(), 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void least_recently_used_unpinned_page_is_evicted_first() {
    FakeSource src(2);
    src.free_answer = 0;
    {
        ArchiveCache cache(src.source());
        const u32 first = cache.add(page_key(1, 1, 0 * kPage), kPage);
        CHECK(first != kNoItem);
        cache.unpin(first);
        const u32 second = cache.add(page_key(1, 1, 1 * kPage), kPage);
        CHECK(second != kNoItem);
        cache.unpin(second);
        const u32 third = cache.add(page_key(1, 1, 2 * kPage), kPage);
        CHECK(third != kNoItem);
        cache.unpin(third);
        const u32 fourth = cache.add(page_key(1, 1, 3 * kPage), kPage);
        CHECK(fourth != kNoItem);
        cache.unpin(fourth);
        CHECK_EQ(cache.count(), 4u);
        CHECK_EQ(cache.total_bytes(), u64{4} * kPage);
        CHECK_EQ(cache.current_budget(), u64{4} * kPage);

        const u32 fifth = cache.add(page_key(1, 1, 4 * kPage), kPage);
        CHECK(fifth != kNoItem);
        cache.unpin(fifth);
        CHECK_EQ(cache.count(), 4u);
        CHECK_EQ(cache.find(page_key(1, 1, 0 * kPage)), kNoItem);

        const u32 touched = cache.find(page_key(1, 1, 1 * kPage));
        CHECK_EQ(touched, second);
        cache.unpin(touched);
        const u32 sixth = cache.add(page_key(1, 1, 5 * kPage), kPage);
        CHECK(sixth != kNoItem);
        cache.unpin(sixth);
        CHECK_EQ(cache.count(), 4u);
        CHECK_EQ(cache.find(page_key(1, 1, 2 * kPage)), kNoItem);
        const u32 survived = cache.find(page_key(1, 1, 1 * kPage));
        CHECK_EQ(survived, second);
        cache.unpin(survived);
        CHECK_EQ(cache.arena().blocks_held(), 1u);
    }
    CHECK_EQ(src.out, 0u);
}

void pinned_items_are_never_evicted_even_over_budget() {
    FakeSource src(2);
    src.free_answer = 0;
    {
        ArchiveCache cache(src.source());
        u32 items[5]{};
        for (u32 i = 0; i < 5; ++i) {
            items[i] = cache.add(page_key(1, 1, u64{i} * kPage), kPage);
            CHECK(items[i] != kNoItem);
        }
        CHECK_EQ(cache.count(), 5u);
        CHECK(cache.total_bytes() > cache.current_budget());
        CHECK(!cache.evict_one());
        cache.unpin(items[0]);
        CHECK(cache.evict_one());
        CHECK_EQ(cache.count(), 4u);
        CHECK_EQ(cache.find(page_key(1, 1, 0)), kNoItem);
        cache.unpin_all();
        for (u32 i = 0; i < 4; ++i) {
            CHECK(cache.evict_one());
        }
        CHECK(!cache.evict_one());
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(src.out, 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void add_object_destroys_its_object_exactly_once() {
    FakeSource src(1);
    src.free_answer = 0;
    destroy_calls = 0;
    Tracked late{5};
    {
        ArchiveCache cache(src.source());
        expected_arena = &cache.arena();
        cache.set_working_set(100);

        Tracked first{1};
        const u32 a = cache.add_object(Key{1, 1, Kind::Decoder, 0}, &first, 60, &destroy_tracked);
        CHECK(a != kNoItem);
        CHECK(cache.object(a) == &first);
        CHECK(cache.data(a) == nullptr);
        CHECK_EQ(cache.bytes(a), 60ull);
        CHECK_EQ(cache.total_bytes(), 60ull);
        CHECK_EQ(cache.count(), 1u);
        cache.unpin(a);

        Tracked second{2};
        const u32 b = cache.add_object(Key{1, 2, Kind::Decoder, 0}, &second, 60, &destroy_tracked);
        CHECK(b != kNoItem);
        CHECK_EQ(destroy_calls, 1u);
        CHECK(first.destroyed);
        CHECK(!second.destroyed);
        CHECK_EQ(cache.total_bytes(), 60ull);
        CHECK_EQ(cache.count(), 1u);
        cache.unpin(b);

        cache.remove(b);
        CHECK_EQ(destroy_calls, 2u);
        CHECK(second.destroyed);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);

        Tracked v1{3};
        Tracked v2{4};
        const u32 p = cache.add_object(Key{2, 1, Kind::Decoder, 0}, &v1, 10, &destroy_tracked);
        const u32 q = cache.add_object(Key{3, 1, Kind::Decoder, 0}, &v2, 10, &destroy_tracked);
        CHECK(p != kNoItem && q != kNoItem);
        cache.drop_volume(2);
        CHECK_EQ(destroy_calls, 3u);
        CHECK(v1.destroyed);
        CHECK(!v2.destroyed);
        CHECK_EQ(cache.count(), 1u);
        cache.drop_stream(3, 1);
        CHECK_EQ(destroy_calls, 4u);
        CHECK(v2.destroyed);
        CHECK_EQ(cache.count(), 0u);

        Tracked r1{6};
        Tracked r2{7};
        const u32 rep1 = cache.add_object(Key{6, 1, Kind::Decoder, 0}, &r1, 10, &destroy_tracked);
        CHECK(rep1 != kNoItem);
        const u32 rep2 = cache.add_object(Key{6, 1, Kind::Decoder, 0}, &r2, 10, &destroy_tracked);
        CHECK(rep2 != kNoItem);
        CHECK_EQ(destroy_calls, 5u);
        CHECK(r1.destroyed);
        CHECK(!r2.destroyed);
        cache.remove(rep2);
        CHECK_EQ(destroy_calls, 6u);
        CHECK(r2.destroyed);

        u8 dummy = 0;
        const u32 plain = cache.add_object(Key{7, 1, Kind::Decoder, 0}, &dummy, 5, nullptr);
        CHECK(plain != kNoItem);
        CHECK(cache.object(plain) == &dummy);
        cache.remove(plain);
        CHECK_EQ(destroy_calls, 6u);
        CHECK_EQ(cache.count(), 0u);

        const u32 last = cache.add_object(Key{8, 1, Kind::Decoder, 0}, &late, 10, &destroy_tracked);
        CHECK(last != kNoItem);
        CHECK(!late.destroyed);
    }
    CHECK(late.destroyed);
    CHECK_EQ(destroy_calls, 7u);
    CHECK_EQ(src.out, 0u);
}

void trim_returns_whole_blocks() {
    FakeSource src(2);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(8 * kBlock);
        const u64 half = kBlock / 2;
        const u32 a = cache.add(page_key(1, 1, 0), half);
        const u32 b = cache.add(page_key(1, 1, half), half);
        CHECK(a != kNoItem && b != kNoItem);
        cache.unpin_all();
        CHECK_EQ(cache.arena().blocks_held(), 1u);
        CHECK_EQ(src.out, 1u);
        CHECK_EQ(cache.trim(0), 0ull);
        CHECK_EQ(cache.count(), 2u);
        CHECK_EQ(cache.trim(1), kBlock);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(cache.trim(1), 0ull);

        const u32 c = cache.add(page_key(1, 1, 0), half);
        const u32 d = cache.add(page_key(1, 1, half), half);
        CHECK(c != kNoItem && d != kNoItem);
        cache.unpin_all();
        cache.pin(c);
        CHECK_EQ(cache.trim(1), 0ull);
        CHECK_EQ(cache.arena().blocks_held(), 1u);
        CHECK_EQ(src.out, 1u);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.find(page_key(1, 1, half)), kNoItem);
        const u32 found = cache.find(page_key(1, 1, 0));
        CHECK_EQ(found, c);
        cache.unpin(c);
        cache.unpin(c);
        CHECK_EQ(cache.arena().blocks_held(), 1u);
        CHECK_EQ(cache.trim(1), kBlock);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        CHECK_EQ(cache.count(), 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void drop_volume_and_drop_stream_remove_matching_items() {
    FakeSource src(2);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(8 * kBlock);
        u8 dummy = 0;
        const u32 a = cache.add(page_key(1, 1, 0), kPage);
        const u32 b = cache.add(page_key(1, 2, 0), kPage);
        const u32 kept = cache.add_object(Key{2, 1, Kind::Decoder, 0}, &dummy, 10, nullptr);
        CHECK(a != kNoItem && b != kNoItem && kept != kNoItem);
        cache.unpin_all();
        CHECK_EQ(cache.arena().blocks_held(), 1u);
        CHECK_EQ(src.out, 1u);

        cache.drop_volume(1);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        CHECK_EQ(cache.find(page_key(1, 1, 0)), kNoItem);
        CHECK_EQ(cache.find(page_key(1, 2, 0)), kNoItem);
        const u32 still = cache.find(Key{2, 1, Kind::Decoder, 0});
        CHECK_EQ(still, kept);
        cache.unpin(still);
        cache.drop_volume(2);
        CHECK_EQ(cache.count(), 0u);

        const u32 p = cache.add(page_key(4, 1, 0), kPage);
        const u32 q = cache.add(page_key(4, 2, 0), kPage);
        const u32 other = cache.add_object(Key{4, 3, Kind::Decoder, 0}, &dummy, 10, nullptr);
        CHECK(p != kNoItem && q != kNoItem && other != kNoItem);
        cache.unpin_all();
        CHECK_EQ(src.out, 1u);
        cache.drop_stream(4, 1);
        CHECK_EQ(cache.count(), 2u);
        CHECK_EQ(cache.arena().blocks_held(), 1u);
        CHECK_EQ(cache.find(page_key(4, 1, 0)), kNoItem);
        cache.drop_stream(4, 2);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        const u32 left = cache.find(Key{4, 3, Kind::Decoder, 0});
        CHECK_EQ(left, other);
        cache.unpin(left);
        cache.drop_stream(4, 3);
        CHECK_EQ(cache.count(), 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void refused_blocks_and_oversized_items_refuse_the_add() {
    FakeSource src(1);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(4 * kBlock);
        src.refuse = true;
        CHECK_EQ(cache.add(page_key(1, 1, 0), kPage), kNoItem);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        src.refuse = false;
        const u32 ok = cache.add(page_key(1, 1, 0), kPage);
        CHECK(ok != kNoItem);
        cache.unpin(ok);
        cache.remove(ok);
        CHECK_EQ(src.out, 0u);

        const u32 whole = cache.add(page_key(1, 1, 0), kBlock);
        CHECK(whole != kNoItem);
        CHECK_EQ(cache.add(page_key(1, 1, kPage), kPage), kNoItem);
        CHECK_EQ(cache.count(), 1u);
        CHECK_EQ(cache.total_bytes(), kBlock);
        cache.unpin(whole);
        const u32 again = cache.add(page_key(1, 1, kPage), kPage);
        CHECK(again != kNoItem);
        cache.unpin(again);
        CHECK_EQ(cache.find(page_key(1, 1, 0)), kNoItem);
        cache.remove(again);
        CHECK_EQ(src.out, 0u);

        CHECK_EQ(cache.add(page_key(2, 1, 0), 3 * kBlock), kNoItem);
        CHECK_EQ(cache.add(page_key(2, 1, 0), kBlock + 1), kNoItem);
        CHECK_EQ(cache.add(page_key(2, 1, 0), 0), kNoItem);
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
    }
    CHECK_EQ(src.out, 0u);
}

void table_failure_returns_the_block_to_the_source() {
    FakeSource src(1);
    {
        ArchiveCache cache(src.source());
        cache.set_working_set(4 * kPage);
        {
            FailingMemory memory(1);
            CHECK_EQ(cache.add(page_key(1, 1, 0), kPage), kNoItem);
            CHECK(FailingMemory::refused() > 0);
        }
        CHECK_EQ(cache.count(), 0u);
        CHECK_EQ(cache.total_bytes(), 0ull);
        CHECK_EQ(cache.arena().blocks_held(), 0u);
        CHECK_EQ(src.out, 0u);
        const u32 ok = cache.add(page_key(1, 1, 0), kPage);
        CHECK(ok != kNoItem);
        cache.unpin(ok);
        cache.remove(ok);
        CHECK_EQ(src.out, 0u);
    }
    CHECK_EQ(src.out, 0u);
}

}  // namespace

int main() {
    budget_follows_free_plus_held_and_working_set();
    spacing_rounds_to_a_page_and_eight_states();
    find_add_data_and_pins_round_trip();
    find_pins_and_unpin_never_goes_below_zero();
    find_floor_selects_greatest_offset_in_volume_stream_kind();
    adding_an_existing_key_replaces_it();
    least_recently_used_unpinned_page_is_evicted_first();
    pinned_items_are_never_evicted_even_over_budget();
    add_object_destroys_its_object_exactly_once();
    trim_returns_whole_blocks();
    drop_volume_and_drop_stream_remove_matching_items();
    refused_blocks_and_oversized_items_refuse_the_add();
    table_failure_returns_the_block_to_the_source();
    return check::finish("test_archive_cache");
}
