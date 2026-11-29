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

#include "spin_lock.hpp"
#include "check.hpp"

#include <thread>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kThreads = 4;
constexpr u32 kIncrements = 25000;

void threads_count_under_contention() {
    SpinLock lock;
    u64 counter = 0;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&lock, &counter, i] {
            for (u32 n = 0; n < kIncrements; ++n) {
                lock.lock(i);
                ++counter;
                lock.unlock();
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(counter, u64{kThreads} * kIncrements);
}

void try_lock_records_the_owner() {
    SpinLock lock;
    CHECK(!lock.held_by(0));
    CHECK(lock.try_lock(3));
    CHECK(lock.held_by(3));
    CHECK(!lock.held_by(2));
    CHECK(!lock.try_lock(2));
    lock.unlock();
    CHECK(!lock.held_by(3));
    CHECK(lock.try_lock(0));
    CHECK(lock.held_by(0));
    lock.unlock();
}

}

int main() {
    try_lock_records_the_owner();
    threads_count_under_contention();
    return check::finish("test_spin_lock");
}
