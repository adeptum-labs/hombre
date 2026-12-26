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
#include "core_set.hpp"
#include "failing_memory.hpp"
#include "per_core.hpp"

#include <atomic>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

std::vector<u32> members(const CoreSet& set) {
    std::vector<u32> found;
    set.for_each([&](u32 core) { found.push_back(core); });
    return found;
}

void a_set_has_64_processors_without_memory() {
    CoreSet set{0b101};
    const FailingMemory none(0);
    CHECK(set.reserve(64));
    set.add(63);
    CHECK((members(set) == std::vector<u32>{0, 2, 63}));
    CHECK(!set.reserve(65));
    CHECK_EQ(set.words(), 1u);
    // Past its room it holds nothing, and a change is lost.
    set.add(64);
    set.put(64, true);
    CHECK(!set.has(64));
    CHECK(!set.remove(64));
    CHECK_EQ(set.word(1), 0u);
}

void a_set_keeps_its_processors_as_it_grows() {
    CoreSet set;
    set.add(7);
    CHECK(set.reserve(65));
    CHECK_EQ(set.words(), 2u);
    CHECK(set.has(7));
    set.add(64);
    CHECK(set.reserve(300));
    CHECK_EQ(set.words(), 5u);
    CHECK((members(set) == std::vector<u32>{7, 64}));
    // It never shrinks.
    CHECK(set.reserve(1));
    CHECK_EQ(set.words(), 5u);
}

void processors_come_and_go_on_both_sides_of_a_word() {
    CoreSet set;
    CHECK(set.reserve(200));
    for (const u32 core : {0u, 31u, 32u, 63u, 64u, 127u, 128u, 199u}) {
        CHECK(!set.any());
        CHECK(!set.remove(core));
        set.add(core);
        CHECK(set.has(core));
        CHECK(!set.has(core ^ 1));
        CHECK_EQ(set.word(core / 64), u64{1} << core % 64);
        CHECK(set.remove(core));
        CHECK(!set.remove(core));
        set.put(core, true);
        set.put(core, true);
        CHECK(set.any());
        set.put(core, false);
    }
    set.set_word(2, 0b11);
    CHECK((members(set) == std::vector<u32>{128, 129}));
    set.clear();
    CHECK(!set.any());
}

void the_next_is_found_going_round() {
    CoreSet set;
    CHECK(set.reserve(200));
    CHECK_EQ(set.next_after(0), CoreSet::kNone);
    CHECK_EQ(set.next_after(~0u), CoreSet::kNone);
    set.add(64);
    // Itself comes last.
    CHECK_EQ(set.next_after(64), 64u);
    CHECK_EQ(set.next_after(63), 64u);
    CHECK_EQ(set.next_after(65), 64u);
    CHECK_EQ(set.next_after(199), 64u);
    set.add(3);
    set.add(63);
    set.add(130);
    for (const auto& [after, next] : {std::pair{0u, 3u}, {3u, 63u}, {62u, 63u}, {63u, 64u},
                                      {64u, 130u}, {127u, 130u}, {130u, 3u}, {5000u, 3u}}) {
        CHECK_EQ(set.next_after(after), next);
    }
    // Lower in the same word, with others in the words between.
    set.clear();
    set.add(65);
    set.add(70);
    CHECK_EQ(set.next_after(70), 65u);
    set.add(2);
    CHECK_EQ(set.next_after(70), 2u);
}

void all_below_a_count() {
    CoreSet set;
    CHECK(set.has_all_below(0));
    CHECK(!set.has_all_below(1));
    CHECK(set.reserve(130));
    for (u32 core = 0; core < 130; ++core) {
        CHECK(!set.has_all_below(core + 1));
        set.add(core);
        CHECK(set.has_all_below(core + 1));
    }
    CHECK(!set.has_all_below(193));
    (void)set.remove(64);
    CHECK(set.has_all_below(64));
    CHECK(!set.has_all_below(65));
}

// Processors that change their own bits of one set lose none of the others'.
void changes_side_by_side_are_all_kept() {
    constexpr u32 kThreads = 6;
    constexpr u32 kRounds = 20000;
    CoreSet set;
    CHECK(set.reserve(200));
    std::atomic<u32> wrong{0};
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            const u32 core = 61 + i;
            for (u32 round = 0; round < kRounds; ++round) {
                set.add(core);
                wrong += !set.has(core);
                wrong += !set.remove(core);
                wrong += set.has(core);
            }
            set.add(core);
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(wrong.load(), 0u);
    CHECK((members(set) == std::vector<u32>{61, 62, 63, 64, 65, 66}));
}

struct Counted {
    static inline i32 alive = 0;
    Counted() { ++alive; }
    Counted(const Counted&) { ++alive; }
    Counted& operator=(const Counted&) = default;
    ~Counted() { --alive; }
    u32 value = 5;
};

void each_processor_has_a_record() {
    {
        PerCore<Counted> records;
        CHECK_EQ(records.size(), 1u);
        CHECK_EQ(records[0].value, 5u);
        CHECK(records.get(1) == nullptr);
        records[0].value = 9;
        CHECK(records.reserve(200));
        CHECK_EQ(records.size(), 200u);
        CHECK_EQ(Counted::alive, 200);
        // The first keeps its record, which others may be looking at.
        CHECK_EQ(records[0].value, 9u);
        u32 count = 0;
        records.for_each([&](Counted& record) {
            CHECK(record.value == (count == 0 ? 9u : 5u));
            record.value = count++;
        });
        CHECK_EQ(count, 200u);
        CHECK_EQ(records[199].value, 199u);
        CHECK(records.get(199) == &records[199]);
        CHECK(records.get(200) == nullptr);
        CHECK(records.reserve(100));
        CHECK_EQ(records[199].value, 199u);
        records.clear();
        CHECK_EQ(records[0].value, 5u);
        CHECK_EQ(records[199].value, 5u);
        PerCore<Counted> taken = static_cast<PerCore<Counted>&&>(records);
        CHECK_EQ(taken.size(), 200u);
        CHECK_EQ(records.size(), 1u);
    }
    CHECK_EQ(Counted::alive, 0);
}

void records_without_memory_leave_the_first() {
    PerCore<u32> records;
    records[0] = 3;
    const FailingMemory none(0);
    CHECK(records.reserve(1));
    CHECK(!records.reserve(2));
    CHECK_EQ(records.size(), 1u);
    CHECK_EQ(records[0], 3u);
}

void records_keep_their_alignment() {
    struct alignas(64) Line {
        u8 byte = 0;
    };
    for (const u32 count : {2u, 3u, 70u}) {
        PerCore<Line> records;
        CHECK(records.reserve(count));
        for (u32 core = 0; core < count; ++core) {
            CHECK_EQ(reinterpret_cast<usize>(&records[core]) % 64, 0u);
        }
    }
}

}  // namespace

int main() {
    a_set_has_64_processors_without_memory();
    a_set_keeps_its_processors_as_it_grows();
    processors_come_and_go_on_both_sides_of_a_word();
    the_next_is_found_going_round();
    all_below_a_count();
    changes_side_by_side_are_all_kept();
    each_processor_has_a_record();
    records_without_memory_leave_the_first();
    records_keep_their_alignment();
    return check::finish("test_core_set");
}
