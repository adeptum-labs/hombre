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
#include "fake_private.hpp"
#include "failing_memory.hpp"
#include "private_spaces.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace hombre;
using fake_private::FakeMmu;

namespace {

constexpr u32 kMiB = 1u << 20;
constexpr u64 kBlock0 = FakeMmu::kFirstPhys;
constexpr u64 kBlock1 = FakeMmu::kFirstPhys + kPrivateUnit;

void memory_starts_at_the_window() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    CHECK(s.enabled());
    CHECK_EQ(s.alloc(7, 1, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.phys_at(0, 0), kBlock0);
    CHECK(mmu.calls == std::vector<std::string>{"create 0"});
    CHECK_EQ(s.spaces(), 1u);
    CHECK_EQ(s.figures(7).program_units, 1u);
}

void allocations_follow_each_other() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    CHECK_EQ(s.alloc(7, 3 * kMiB, 0), kPrivateWindowStart);
    CHECK_EQ(s.alloc(7, 1, 0), kPrivateWindowStart + 2 * kPrivateUnit);
    CHECK_EQ(mmu.taken(), 3u);
}

void a_freed_range_is_used_again() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    const u32 a = s.alloc(7, 4 * kMiB, 0);
    CHECK_EQ(s.alloc(7, 2 * kMiB, 0), kPrivateWindowStart + 2 * kPrivateUnit);
    s.free(7, a);
    CHECK(mmu.calls.back() == "unmap 0 0 2");
    CHECK_EQ(mmu.taken(), 1u);
    CHECK_EQ(s.alloc(7, 2 * kMiB, 0), kPrivateWindowStart);
    // One unit free before the second block, so four MiB go after it.
    CHECK_EQ(s.alloc(7, 4 * kMiB, 0), kPrivateWindowStart + 3 * kPrivateUnit);
    // Not the start of an allocation, and nothing there: both ignored.
    s.free(7, kPrivateWindowStart + 4 * kPrivateUnit);
    s.free(7, kPrivateWindowStart + 100 * kPrivateUnit);
    CHECK_EQ(mmu.taken(), 4u);
}

void flags_and_sizes_are_checked() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    CHECK_EQ(s.alloc(7, 0, 0), 0u);
    CHECK_EQ(s.alloc(7, 1, 1), 0u);
    CHECK_EQ(s.alloc(7, 0xFFFFFFFFu, 0), 0u);
    CHECK_EQ(s.create_store(7, 0, 0), 0u);
    CHECK_EQ(s.create_store(7, 1, 4), 0u);
    CHECK(mmu.calls.empty());
    CHECK_EQ(mmu.taken(), 0u);
}

void the_pool_running_out_takes_nothing() {
    FakeMmu mmu(3, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 16);
    CHECK_EQ(s.alloc(7, 8 * kMiB, 0), 0u);
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(s.alloc(7, 6 * kMiB, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.taken(), 3u);
}

void a_key_stops_at_its_limit() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 2);
    CHECK_EQ(s.alloc(1, 4 * kMiB, 0), kPrivateWindowStart);
    CHECK_EQ(s.alloc(1, 2 * kMiB, 0), 0u);
    CHECK_EQ(s.alloc(2, 2 * kMiB, 0), kPrivateWindowStart);
    CHECK(mmu.calls.back() == "create 1");
}

void a_store_switches_banks() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    const u32 h = s.create_store(7, 8 * kMiB, 0);
    CHECK(h != 0);
    CHECK_EQ(mmu.taken(), 4u);
    CHECK_EQ(s.map(7, h, 0, 2 * kMiB, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.phys_at(0, 0), kBlock0);
    // The place is taken.
    CHECK_EQ(s.map(7, h, 2 * kMiB, 2 * kMiB, kPrivateWindowStart), 0u);
    CHECK(s.unmap(7, kPrivateWindowStart, 2 * kMiB));
    CHECK(mmu.calls.back() == "unmap 0 0 1");
    CHECK_EQ(mmu.phys_at(0, 0), 0u);
    CHECK_EQ(s.map(7, h, 2 * kMiB, 2 * kMiB, kPrivateWindowStart), kPrivateWindowStart);
    CHECK_EQ(mmu.phys_at(0, 0), kBlock1);
    // That unit already shows; an offset off the unit; past the store.
    CHECK_EQ(s.map(7, h, 2 * kMiB, 2 * kMiB, 0), 0u);
    CHECK_EQ(s.map(7, h, 1, 2 * kMiB, 0), 0u);
    CHECK_EQ(s.map(7, h, 6 * kMiB, 4 * kMiB, 0), 0u);
    s.delete_store(7, h);
    CHECK(mmu.calls.back() == "unmap 0 0 1");
    CHECK_EQ(mmu.taken(), 0u);
}

void allocated_memory_cannot_be_unmapped() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    const u32 a = s.alloc(7, 2 * kMiB, 0);
    CHECK(!s.unmap(7, a, 2 * kMiB));
    CHECK(!s.unmap(7, a + 4096, 2 * kMiB));
    CHECK(s.reaches(7, a, 4));
    CHECK_EQ(mmu.calls.size(), 1u);
}

void another_key_sees_nothing() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    const u32 a = s.alloc(1, 2 * kMiB, 0);
    const u32 h = s.create_store(1, 2 * kMiB, 0);
    CHECK(!s.reaches(2, a, 4));
    s.free(2, a);
    CHECK(s.reaches(1, a, 4));
    CHECK_EQ(s.map(2, h, 0, 2 * kMiB, 0), 0u);
    s.delete_store(2, h);
    CHECK_EQ(mmu.taken(), 2u);
}

void entering_installs_the_space() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    CHECK_EQ(s.enter(5), 0u);
    CHECK(mmu.calls.empty());
    CHECK(s.alloc(5, 1, 0) != 0);
    CHECK_EQ(s.enter(5), kPrivateWindowEnd);
    CHECK(mmu.calls.back() == "install 0");
    const usize before = mmu.calls.size();
    CHECK_EQ(s.enter(6), 0u);
    CHECK_EQ(mmu.calls.size(), before);
}

void ending_a_key_gives_everything_back() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    CHECK(s.alloc(7, 4 * kMiB, 0) != 0);
    CHECK(s.create_store(7, 6 * kMiB, 0) != 0);
    CHECK_EQ(mmu.taken(), 5u);
    CHECK_EQ(s.end(7), 5u);
    CHECK(mmu.calls.back() == "destroy 0");
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(s.spaces(), 0u);
    CHECK_EQ(mmu.live_tables(), 0u);
    CHECK_EQ(s.end(7), 0u);
    CHECK(s.alloc(7, 1, 0) != 0);
    CHECK(mmu.calls.back() == "create 0");
}

void end_all_ends_every_key() {
    FakeMmu mmu(8, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    CHECK(s.alloc(1, 1, 0) != 0);
    CHECK(s.alloc(2, 1, 0) != 0);
    s.end_all();
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(s.spaces(), 0u);
}

void a_refused_space_takes_nothing() {
    FakeMmu mmu(4, nullptr);
    mmu.refuse_create = true;
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    CHECK_EQ(s.alloc(7, 1, 0), 0u);
    CHECK_EQ(s.create_store(7, 1, 0), 0u);
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(s.spaces(), 0u);
    CHECK_EQ(mmu.live_tables(), 0u);
}

void figures_tell_the_window_and_the_pool() {
    FakeMmu mmu(10, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    const u32 a = s.alloc(7, 4 * kMiB, 0);
    CHECK(s.alloc(7, 2 * kMiB, 0) != 0);
    s.free(7, a);
    const PrivateFigures f = s.figures(7);
    CHECK_EQ(f.window_units, kPrivateUnits);
    CHECK_EQ(f.free_window_units, kPrivateUnits - 1);
    CHECK_EQ(f.largest_free_run, kPrivateUnits - 3);
    CHECK_EQ(f.pool_units, 9u);
    CHECK_EQ(f.program_units, 1u);
    CHECK_EQ(f.program_limit, 8u);
    const PrivateFigures none = s.figures(8);
    CHECK_EQ(none.free_window_units, kPrivateUnits);
    CHECK_EQ(none.largest_free_run, kPrivateUnits);
    CHECK_EQ(none.program_units, 0u);
}

void units_held_counts_every_key() {
    FakeMmu mmu(16, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 8);
    CHECK(s.alloc(1, 5 * kMiB, 0) != 0);
    CHECK(s.create_store(2, 10 * kMiB, 0) != 0);
    CHECK_EQ(s.units_held(), 8u);
    CHECK_EQ(s.end(1), 3u);
    CHECK_EQ(s.units_held(), 5u);
    s.end_all();
    CHECK_EQ(s.units_held(), 0u);
}

void reaches_checks_every_unit() {
    FakeMmu mmu(4, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 4);
    CHECK(s.alloc(7, 2 * kMiB, 0) != 0);
    CHECK(s.reaches(7, kPrivateWindowStart + kPrivateUnit - 4, 4));
    CHECK(!s.reaches(7, kPrivateWindowStart + kPrivateUnit - 2, 4));
    CHECK(!s.reaches(7, kPrivateWindowStart - 4, 4));
    CHECK(!s.reaches(7, kPrivateWindowEnd - 2, 4));
}

void without_a_host_nothing_is_given() {
    PrivateSpaces s;
    CHECK(!s.enabled());
    CHECK_EQ(s.alloc(7, 1, 0), 0u);
    CHECK_EQ(s.create_store(7, 1, 0), 0u);
    CHECK_EQ(s.enter(7), 0u);
}

// More keys than a fixed table would hold, made in no order: each finds
// its own space, with memory at the start of its own window.
void spaces_are_not_bounded() {
    constexpr u32 kKeys = 200;
    FakeMmu mmu(kKeys + 1, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), 1);
    // 37 and 200 share no factor, so these are the keys 1 to 200 shuffled.
    const auto key_of = [](u32 i) { return u64{(i * 37) % kKeys + 1}; };
    for (u32 i = 0; i < kKeys; ++i) {
        CHECK_EQ(s.alloc(key_of(i), 1, 0), kPrivateWindowStart);
    }
    CHECK_EQ(s.spaces(), kKeys);
    CHECK_EQ(mmu.live_tables(), kKeys);
    CHECK_EQ(mmu.taken(), kKeys);
    for (u32 i = 0; i < kKeys; ++i) {
        CHECK_EQ(s.enter(key_of(i)), kPrivateWindowEnd);
        CHECK(mmu.calls.back() == "install " + std::to_string(i));
        CHECK_EQ(s.figures(key_of(i)).program_units, 1u);
    }
    CHECK_EQ(s.enter(kKeys + 1), 0u);
    // Ending one in the middle leaves the others as they were.
    CHECK_EQ(s.end(key_of(100)), 1u);
    CHECK(mmu.calls.back() == "destroy 100");
    CHECK_EQ(s.spaces(), kKeys - 1);
    CHECK(!s.reaches(key_of(100), kPrivateWindowStart, 4));
    CHECK(s.reaches(key_of(99), kPrivateWindowStart, 4));
    CHECK(s.reaches(key_of(101), kPrivateWindowStart, 4));
    CHECK_EQ(s.alloc(kKeys + 1, 1, 0), kPrivateWindowStart);
    CHECK_EQ(s.spaces(), kKeys);
    s.end_all();
    CHECK_EQ(s.spaces(), 0u);
    CHECK_EQ(mmu.live_tables(), 0u);
    CHECK_EQ(mmu.taken(), 0u);
}

// More stores than a fixed table would hold, in one key, until the pool
// runs out; each keeps a handle of its own.
void stores_are_not_bounded() {
    constexpr u32 kStores = 5000;
    FakeMmu mmu(kStores, nullptr);
    PrivateSpaces s;
    s.reset(mmu.host(), kStores + 1);
    std::vector<u32> handles;
    for (u32 i = 0; i < kStores; ++i) {
        const u32 h = s.create_store(7, 1, 0);
        CHECK(h != 0);
        handles.push_back(h);
    }
    CHECK_EQ(mmu.taken(), kStores);
    CHECK_EQ(s.figures(7).program_units, kStores);
    // The pool is empty: the next store fails and takes nothing.
    CHECK_EQ(s.create_store(7, 1, 0), 0u);
    CHECK_EQ(mmu.taken(), kStores);
    std::vector<u32> sorted = handles;
    std::sort(sorted.begin(), sorted.end());
    CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
    // The last store shows its own block.
    CHECK_EQ(s.map(7, handles.back(), 0, kPrivateUnit, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.phys_at(0, 0), FakeMmu::kFirstPhys + u64{kStores - 1} * kPrivateUnit);
    CHECK(s.unmap(7, kPrivateWindowStart, kPrivateUnit));
    CHECK(mmu.calls.back() == "unmap 0 0 1");
    for (u32 i = 0; i < kStores; i += 2) {
        s.delete_store(7, handles[i]);
    }
    CHECK_EQ(mmu.taken(), kStores / 2);
    // A deleted handle is gone; its neighbour is not.
    CHECK_EQ(s.map(7, handles[0], 0, kPrivateUnit, 0), 0u);
    CHECK_EQ(s.map(7, handles[1], 0, kPrivateUnit, 0), kPrivateWindowStart);
    CHECK_EQ(s.end(7), kStores / 2);
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(mmu.live_tables(), 0u);
}

// The books take memory four times for a key's first memory and once for
// each store after that: the room for another space, the space, the room
// for its stores, then each store. Whatever runs out, the call answers 0,
// takes no block, and the key works once there is memory again.
void running_out_of_table_memory_fails_cleanly() {
    for (u32 allowed = 0; allowed <= 5; ++allowed) {
        FakeMmu mmu(8, nullptr);
        PrivateSpaces s;
        s.reset(mmu.host(), 8);
        u32 a = 0;
        u32 h = 0;
        {
            const FailingMemory memory(allowed);
            a = s.alloc(7, 4 * kMiB, 0);
            h = s.create_store(7, 2 * kMiB, 0);
            CHECK_EQ(FailingMemory::refused() > 0, allowed < 5);
        }
        CHECK_EQ(a != 0, allowed >= 4);
        CHECK_EQ(h != 0, allowed >= 5);
        CHECK_EQ(mmu.taken(), (a != 0 ? 2u : 0u) + (h != 0 ? 1u : 0u));
        CHECK_EQ(s.figures(7).program_units, mmu.taken());
        // The space stays once its tables are made, as after any failed
        // call, until the key ends.
        CHECK_EQ(s.spaces(), allowed >= 2 ? 1u : 0u);
        CHECK_EQ(mmu.live_tables(), s.spaces());
        if (allowed < 2) {
            CHECK(mmu.calls.empty());
        }
        CHECK(s.alloc(7, 2 * kMiB, 0) != 0);
        s.end_all();
        CHECK_EQ(mmu.taken(), 0u);
        CHECK_EQ(mmu.live_tables(), 0u);
    }
}

}  // namespace

int main() {
    memory_starts_at_the_window();
    allocations_follow_each_other();
    a_freed_range_is_used_again();
    flags_and_sizes_are_checked();
    the_pool_running_out_takes_nothing();
    a_key_stops_at_its_limit();
    a_store_switches_banks();
    allocated_memory_cannot_be_unmapped();
    another_key_sees_nothing();
    entering_installs_the_space();
    ending_a_key_gives_everything_back();
    end_all_ends_every_key();
    a_refused_space_takes_nothing();
    spaces_are_not_bounded();
    stores_are_not_bounded();
    running_out_of_table_memory_fails_cleanly();
    figures_tell_the_window_and_the_pool();
    units_held_counts_every_key();
    reaches_checks_every_unit();
    without_a_host_nothing_is_given();
    return check::finish("test_private_spaces");
}
