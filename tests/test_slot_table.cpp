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

#include "addr_index.hpp"
#include "check.hpp"
#include "failing_memory.hpp"
#include "guest_chunks.hpp"
#include "nothrow_array.hpp"
#include "slot_table.hpp"

#include <algorithm>
#include <atomic>
#include <map>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kNew = 0xC0FFEE;

struct Record {
    u32 made = kNew;
    u32 value = 0;
    std::vector<u32> owned;
};

constexpr u32 kChunk = SlotTable<Record>::kChunk;

void numbers_exist_once_reserved() {
    SlotTable<Record> table;
    CHECK_EQ(table.size(), 0u);
    CHECK(table.get(0) == nullptr);
    CHECK(table.reserve(2));
    CHECK_EQ(table.size(), 3u);
    for (u32 id = 0; id < 3; ++id) {
        CHECK(table.get(id) == &table[id]);
        CHECK_EQ(table[id].made, kNew);
        CHECK_EQ(table[id].value, 0u);
    }
    CHECK(table.get(3) == nullptr);
    CHECK(table.get(0xFFFFFFFFu) == nullptr);
    // A number that is there already changes nothing.
    table[1].value = 7;
    CHECK(table.reserve(0));
    CHECK_EQ(table.size(), 3u);
    CHECK_EQ(table[1].value, 7u);
}

void records_stay_put_while_the_table_grows() {
    SlotTable<Record> table;
    CHECK(table.reserve(0));
    Record* const first = table.get(0);
    first->value = 1;
    first->owned = {1, 2, 3};
    std::vector<Record*> held;
    for (u32 id = 1; id < 20 * kChunk; ++id) {
        CHECK(table.reserve(id));
        table[id].value = id + 1;
        held.push_back(table.get(id));
    }
    CHECK(table.get(0) == first);
    CHECK((first->owned == std::vector<u32>{1, 2, 3}));
    for (u32 id = 1; id < 20 * kChunk; ++id) {
        CHECK(table.get(id) == held[id - 1]);
        CHECK_EQ(held[id - 1]->value, id + 1);
    }
}

void no_memory_changes_nothing() {
    SlotTable<Record> table;
    {
        const FailingMemory none(0);
        CHECK(!table.reserve(0));
        CHECK_EQ(table.size(), 0u);
        CHECK(table.get(0) == nullptr);
    }
    CHECK(table.reserve(kChunk - 1));
    {
        const FailingMemory none(0);
        // What the chunk there is holds takes nothing.
        CHECK(table.reserve(kChunk - 1));
        CHECK(!table.reserve(kChunk));
        CHECK_EQ(table.size(), kChunk);
    }
    {
        // The second of two chunks cannot be had: neither shows.
        const FailingMemory one(1);
        CHECK(!table.reserve(3 * kChunk - 1));
        CHECK_EQ(table.size(), kChunk);
        CHECK(table.get(kChunk) == nullptr);
    }
    CHECK(table.reserve(3 * kChunk - 1));
    CHECK_EQ(table.size(), 3 * kChunk);
    CHECK_EQ(table[2 * kChunk].made, kNew);
}

void numbers_end_somewhere() {
    SlotTable<u8> table;
    CHECK(!table.reserve(SlotTable<u8>::kMaxIds));
    CHECK_EQ(table.size(), 0u);
    CHECK(table.reserve(SlotTable<u8>::kMaxIds - 1));
    CHECK_EQ(table.size(), SlotTable<u8>::kMaxIds);
}

void clearing_keeps_the_records_and_empties_them() {
    SlotTable<Record> table;
    CHECK(table.reserve(kChunk));
    Record* const far = table.get(kChunk);
    far->value = 3;
    far->owned = {4};
    table.clear();
    CHECK_EQ(table.size(), kChunk + 1);
    CHECK(table.get(kChunk) == far);
    CHECK_EQ(far->value, 0u);
    CHECK(far->owned.empty());
    CHECK_EQ(far->made, kNew);
}

void a_table_given_up_starts_over() {
    SlotTable<Record> table;
    CHECK(table.reserve(2 * kChunk));
    table.reset();
    CHECK_EQ(table.size(), 0u);
    CHECK(table.get(0) == nullptr);
    const FailingMemory none(0);
    CHECK(!table.reserve(0));
}

// Structures lie in a first block and in chunks added wherever there was
// room, below or above the earlier ones.
void guest_structures_are_found_by_their_addresses() {
    GuestChunks chunks;
    chunks.reset(0x1000, 3, 44);
    CHECK_EQ(chunks.count(), 3u);
    const u32 added[] = {0x9000, 0x4000, 0x20000, 0x6000};
    for (u32 at : added) {
        CHECK(chunks.reserve());
        chunks.add(at);
    }
    CHECK_EQ(chunks.count(), 3 + 4 * GuestChunks::kPerChunk);
    CHECK_EQ(chunks.chunk_bytes(), GuestChunks::kPerChunk * 44);
    for (u32 number = 0; number < chunks.count(); ++number) {
        const u32 at = chunks.address(number);
        CHECK_EQ(chunks.number_at(at), static_cast<i64>(number));
        CHECK_EQ(chunks.number_at(at + 4), -1);
    }
    CHECK_EQ(chunks.address(3), 0x9000u);
    CHECK_EQ(chunks.address(3 + GuestChunks::kPerChunk), 0x4000u);
    CHECK_EQ(chunks.number_at(0xFFC), -1);
    CHECK_EQ(chunks.number_at(0x1000 + 3 * 44), -1);
    CHECK_EQ(chunks.number_at(0x4000 - 44), -1);
    CHECK_EQ(chunks.number_at(0x4000 + chunks.chunk_bytes()), -1);
    CHECK_EQ(chunks.number_at(u64{1} << 32), -1);
    chunks.reset(0x2000, 1, 8);
    CHECK_EQ(chunks.count(), 1u);
    CHECK_EQ(chunks.number_at(0x9000), -1);
    const FailingMemory none(0);
    // The room of the chunks before stays.
    CHECK(chunks.reserve());
}

void a_moved_table_keeps_its_records() {
    SlotTable<Record> from;
    CHECK(from.reserve(1));
    Record* const second = from.get(1);
    SlotTable<Record> to = std::move(from);
    CHECK(to.get(1) == second);
    CHECK_EQ(from.size(), 0u);
    CHECK(from.reserve(0));
    from = std::move(to);
    CHECK(from.get(1) == second);
}

// A reader that takes no lock finds every record whole that it finds at all.
void readers_see_only_whole_records_while_the_table_grows() {
    constexpr u32 kIds = 300 * kChunk;
    SlotTable<Record> table;
    std::atomic<bool> grown{false};
    std::atomic<u32> torn{0};
    std::atomic<u32> looks{0};
    std::vector<std::thread> readers;
    for (u32 r = 0; r < 3; ++r) {
        readers.emplace_back([&] {
            u32 checked = 0;
            while (!grown.load() || checked < kIds) {
                const u32 size = table.size();
                for (u32 id = checked; id < size; ++id) {
                    const Record* record = table.get(id);
                    if (record == nullptr || record->made != kNew) {
                        torn.fetch_add(1);
                    }
                }
                checked = size;
                // A number past the end is no record, whatever grows.
                if (table.get(kIds) != nullptr) {
                    torn.fetch_add(1);
                }
                looks.fetch_add(1);
            }
        });
    }
    for (u32 id = 0; id < kIds; ++id) {
        CHECK(table.reserve(id));
    }
    grown.store(true);
    for (std::thread& reader : readers) {
        reader.join();
    }
    CHECK_EQ(torn.load(), 0u);
    CHECK(looks.load() >= 3);
}

void addresses_find_their_numbers() {
    AddrIndex index;
    CHECK_EQ(index.find(0x1000), -1);
    index.erase(0x1000, 0);
    CHECK(index.add(0x1000, 0));
    CHECK(index.add(0x2000, 1));
    CHECK(index.add(0, 2));
    CHECK_EQ(index.find(0x1000), 0);
    CHECK_EQ(index.find(0x2000), 1);
    CHECK_EQ(index.find(0), 2);
    CHECK_EQ(index.find(0x3000), -1);
    // The lowest number of an address answers for it.
    CHECK(index.add(0x2000, 7));
    CHECK(index.add(0x2000, 5));
    CHECK_EQ(index.find(0x2000), 1);
    index.erase(0x2000, 1);
    CHECK_EQ(index.find(0x2000), 5);
    index.erase(0x2000, 9);
    CHECK_EQ(index.find(0x2000), 5);
    index.erase(0x2000, 5);
    index.erase(0x2000, 7);
    CHECK_EQ(index.find(0x2000), -1);
    CHECK_EQ(index.size(), 2u);
    index.clear();
    CHECK_EQ(index.find(0x1000), -1);
    CHECK_EQ(index.size(), 0u);
}

void an_index_agrees_with_a_map() {
    AddrIndex index;
    std::multimap<u32, u32> map;
    u64 state = 0x9E3779B97F4A7C15ull;
    auto below = [&](u32 n) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<u32>(state % n);
    };
    for (u32 step = 0; step < 200000; ++step) {
        // Few addresses, close together, so that they collide and repeat.
        const u32 addr = 0x4000 + below(step % 20000 < 10000 ? 40 : 400) * 0x5C;
        const u32 id = below(64);
        if (below(2) == 0) {
            CHECK(index.add(addr, id));
            map.emplace(addr, id);
        } else {
            index.erase(addr, id);
            for (auto [at, end] = map.equal_range(addr); at != end; ++at) {
                if (at->second == id) {
                    map.erase(at);
                    break;
                }
            }
        }
        const u32 probe = below(2) == 0 ? addr : 0x4000 + below(400) * 0x5C;
        i32 lowest = -1;
        for (auto [at, end] = map.equal_range(probe); at != end; ++at) {
            if (lowest < 0 || static_cast<i32>(at->second) < lowest) {
                lowest = static_cast<i32>(at->second);
            }
        }
        CHECK_EQ(index.find(probe), lowest);
        CHECK_EQ(index.size(), static_cast<u32>(map.size()));
    }
}

void a_reserved_index_adds_without_memory() {
    AddrIndex index;
    {
        const FailingMemory none(0);
        CHECK(!index.reserve(1));
        CHECK(!index.add(0x1000, 0));
        CHECK_EQ(index.find(0x1000), -1);
    }
    CHECK(index.reserve(500));
    const FailingMemory none(0);
    for (u32 i = 0; i < 500; ++i) {
        CHECK(index.add(0x1000 + i * 4, i));
    }
    CHECK_EQ(FailingMemory::refused(), 0u);
    // Full: growing is refused and what is there stays.
    u32 more = 500;
    while (index.add(0x1000 + more * 4, more)) {
        ++more;
    }
    CHECK(FailingMemory::refused() > 0);
    CHECK_EQ(index.size(), more);
    for (u32 i = 0; i < more; ++i) {
        CHECK_EQ(index.find(0x1000 + i * 4), static_cast<i32>(i));
    }
}

void an_array_grows_or_says_no() {
    NothrowArray<u32> array;
    CHECK(array.empty());
    for (u32 i = 0; i < 100; ++i) {
        CHECK(array.push_back(i));
    }
    CHECK(array.insert(0, 1000));
    CHECK(array.insert(50, 2000));
    CHECK_EQ(array.size(), 102u);
    CHECK_EQ(array[0], 1000u);
    CHECK_EQ(array[50], 2000u);
    CHECK_EQ(array[51], 49u);
    CHECK_EQ(array.back(), 99u);
    array.erase(50);
    array.erase(0);
    for (u32 i = 0; i < 100; ++i) {
        CHECK_EQ(array[i], i);
    }
    const FailingMemory none(0);
    // Growing from a value of the array's own.
    u32 held = array.size();
    while (array.push_back(array[0])) {
        ++held;
    }
    CHECK_EQ(array.size(), held);
    CHECK(!array.reserve(10000));
    CHECK(!array.insert(0, 1));
    CHECK(!array.resize(10000, 7));
    CHECK_EQ(array.size(), held);
    CHECK_EQ(array[0], 0u);
    CHECK_EQ(array[99], 99u);
}

void an_array_resizes_with_a_fill() {
    NothrowArray<u8> array;
    CHECK(array.resize(300, 0xA5));
    CHECK_EQ(array.size(), 300u);
    CHECK_EQ(array[0], 0xA5u);
    CHECK_EQ(array[299], 0xA5u);
    array[10] = 1;
    CHECK(array.resize(400, 0));
    CHECK_EQ(array[10], 1u);
    CHECK_EQ(array[350], 0u);
    CHECK(array.resize(5, 9));
    CHECK_EQ(array.size(), 5u);
    CHECK_EQ(array[4], 0xA5u);
}

}  // namespace

int main() {
    numbers_exist_once_reserved();
    records_stay_put_while_the_table_grows();
    no_memory_changes_nothing();
    numbers_end_somewhere();
    clearing_keeps_the_records_and_empties_them();
    a_moved_table_keeps_its_records();
    a_table_given_up_starts_over();
    guest_structures_are_found_by_their_addresses();
    readers_see_only_whole_records_while_the_table_grows();
    addresses_find_their_numbers();
    an_index_agrees_with_a_map();
    a_reserved_index_adds_without_memory();
    an_array_grows_or_says_no();
    an_array_resizes_with_a_fill();
    return check::finish("test_slot_table");
}
