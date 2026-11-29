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
#include "tsc_sync.hpp"

#include <atomic>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

void counters_that_agree_measure_nothing() {
    TscSkew skew;
    CHECK_EQ(skew.ticks(), 0u);
    skew.add(100, 100, 100);
    skew.add(200, 250, 300);
    skew.add(400, 400, 900);
    skew.add(1000, 1900, 1900);
    CHECK_EQ(skew.ticks(), 0u);
}

// The other counter read before the request was sent, or after the answer
// arrived, differs by at least that much, however long the round took.
void a_counter_behind_or_ahead_is_measured() {
    TscSkew behind;
    behind.add(5000, 4200, 5100);
    CHECK_EQ(behind.ticks(), 800u);

    TscSkew ahead;
    ahead.add(5000, 6100, 5100);
    CHECK_EQ(ahead.ticks(), 1000u);
}

void the_largest_difference_is_kept() {
    TscSkew skew;
    skew.add(100, 90, 110);
    skew.add(200, 400, 210);
    skew.add(300, 295, 310);
    skew.add(400, 405, 410);
    CHECK_EQ(skew.ticks(), 190u);
}

void a_reading_never_goes_back() {
    MonotonicReading clock;
    CHECK_EQ(clock.advance(10), 10u);
    CHECK_EQ(clock.advance(5), 10u);
    CHECK_EQ(clock.advance(10), 10u);
    CHECK_EQ(clock.advance(12), 12u);
    CHECK_EQ(clock.advance(0), 12u);
}

// Processors whose counters differ share one reading: none sees it go back,
// and none sees less than its own counter says.
void readings_from_several_threads_never_go_back() {
    constexpr u32 kThreads = 4;
    constexpr u64 kReads = 50000;
    MonotonicReading clock;
    std::atomic<bool> failed{false};
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&clock, &failed, i] {
            const u64 offset = u64{i} * 1000;
            u64 last = 0;
            for (u64 n = 0; n < kReads; ++n) {
                const u64 own = n + offset;
                const u64 seen = clock.advance(own);
                if (seen < last || seen < own) {
                    failed = true;
                }
                last = seen;
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK(!failed);
    CHECK_EQ(clock.advance(0), kReads - 1 + (kThreads - 1) * 1000);
}

}

int main() {
    counters_that_agree_measure_nothing();
    a_counter_behind_or_ahead_is_measured();
    the_largest_difference_is_kept();
    a_reading_never_goes_back();
    readings_from_several_threads_never_go_back();
    return check::finish("test_tsc_sync");
}
