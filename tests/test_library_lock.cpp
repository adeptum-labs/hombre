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

#include "library_lock.hpp"
#include "check.hpp"

#include <atomic>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kThreads = 4;

// A wait that lets another thread run, and counts each thread's turns.
struct CountingPause {
    static inline std::atomic<u64> waits[kThreads]{};
    static inline thread_local u32 thread = 0;

    static void wait() {
        ++waits[thread];
        std::this_thread::yield();
    }
};

using Lock = LibraryLock<CountingPause>;

void one_processor_holds_it_at_a_time() {
    Lock lock;
    CHECK(!lock.held_by(0));
    CHECK(!lock.held());
    CHECK(lock.try_lock(3));
    CHECK(lock.held());
    CHECK(lock.held_by(3));
    CHECK(!lock.held_by(2));
    // An owner that does not hold it leaves it not held.
    CHECK(lock.claim(3));
    lock.unlock();
    CHECK(!lock.held());
    CHECK(lock.try_lock(3));
    CHECK(lock.disclaim(3));
    CHECK(!lock.try_lock(2));
    CHECK(!lock.try_lock(3));  // it is not recursive
    CHECK(!lock.try_lock_past_owner(2));
    CHECK(lock.held_by(3));
    lock.unlock();
    CHECK(!lock.held_by(3));
    lock.lock(0);
    CHECK(lock.held_by(0));
    CHECK(!lock.held_by(3));
    lock.unlock();
    // The last processor the system can have.
    lock.lock(31);
    CHECK(lock.held_by(31));
    CHECK(!lock.held_by(15));
    lock.unlock();
}

void only_the_holder_becomes_the_owner() {
    Lock lock;
    CHECK_EQ(lock.owner(), Lock::kNobody);
    CHECK(!lock.claim(1));  // not holding
    lock.lock(1);
    CHECK(!lock.claim(2));
    CHECK_EQ(lock.owner(), Lock::kNobody);
    CHECK(lock.claim(1));
    CHECK(lock.claim(1));  // already
    CHECK(lock.owned_by(1));
    CHECK(!lock.owned_by(0));
    CHECK_EQ(lock.owner(), 1u);
    CHECK(lock.held_by(1));
    CHECK(!lock.disclaim(2));
    CHECK(lock.owned_by(1));
    lock.unlock();
    CHECK(lock.owned_by(1));  // ownership outlives the hold
    CHECK(!lock.disclaim(1));  // not holding
    lock.lock(1);
    CHECK(lock.disclaim(1));
    CHECK(!lock.disclaim(1));
    CHECK(!lock.owned_by(1));
    CHECK_EQ(lock.owner(), Lock::kNobody);
    CHECK(lock.held_by(1));
    lock.unlock();
    // Processor 0 owns it as any other does.
    lock.lock(0);
    CHECK(lock.claim(0));
    CHECK(lock.owned_by(0));
    CHECK_EQ(lock.owner(), 0u);
    CHECK(lock.disclaim(0));
    lock.unlock();
}

void an_owned_lock_refuses_every_other_processor() {
    Lock lock;
    lock.lock(1);
    CHECK(lock.claim(1));
    lock.unlock();
    CHECK(!lock.held_by(1));
    CHECK(!lock.try_lock(0));
    CHECK(!lock.try_lock(2));
    CHECK(!lock.held_by(0));
    CHECK(!lock.held_by(2));
    CHECK(lock.try_lock(1));
    lock.unlock();

    // An interrupt handler gets past the owner, and takes nothing from it.
    CHECK(lock.try_lock_past_owner(0));
    CHECK(lock.held_by(0));
    CHECK(lock.owned_by(1));
    CHECK(!lock.claim(0));
    CHECK(!lock.disclaim(0));
    CHECK(!lock.try_lock(1));  // held
    CHECK(!lock.try_lock_past_owner(1));
    CHECK(!lock.try_lock_past_owner(0));  // never a second time
    lock.unlock();
    CHECK(lock.owned_by(1));
    CHECK(!lock.try_lock(2));

    lock.lock(1);
    CHECK(lock.disclaim(1));
    lock.unlock();
    CHECK(lock.try_lock(2));
    lock.unlock();
}

void threads_count_under_contention() {
    constexpr u32 kIncrements = 25000;
    Lock lock;
    u64 counter = 0;
    std::atomic<u32> strangers{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            CountingPause::thread = i;
            for (u32 n = 0; n < kIncrements; ++n) {
                lock.lock(i);
                strangers += !lock.held_by(i);
                ++counter;
                lock.unlock();
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(counter, u64{kThreads} * kIncrements);
    CHECK_EQ(strangers.load(), 0u);
}

// The owner drops the lock and takes it again many times, each time only
// after every waiter has had turns at the free lock. None of them gets in
// before the owner gives ownership up.
void waiters_stay_out_between_the_owners_holds() {
    constexpr u32 kHolds = 200;
    Lock lock;
    CountingPause::thread = 0;
    lock.lock(0);
    CHECK(lock.claim(0));
    std::atomic<u32> entered{0};
    std::vector<std::thread> threads;
    for (u32 i = 1; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            CountingPause::thread = i;
            lock.lock(i);
            ++entered;
            lock.unlock();
        });
    }
    u32 early = 0;
    for (u32 n = 0; n < kHolds; ++n) {
        lock.unlock();
        for (u32 i = 1; i < kThreads; ++i) {
            const u64 seen = CountingPause::waits[i];
            while (CountingPause::waits[i] < seen + 2) {
                std::this_thread::yield();
            }
        }
        lock.lock(0);
        early += entered;
    }
    CHECK_EQ(early, 0u);
    CHECK(lock.disclaim(0));
    lock.unlock();
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(entered.load(), kThreads - 1);
}

// Each thread in turn owns the lock across two holds: nobody else may have
// been in between them.
void ownership_passes_between_contending_threads() {
    constexpr u32 kRounds = 3000;
    Lock lock;
    u32 last = Lock::kNobody;
    std::atomic<u32> refused{0};
    std::atomic<u32> intruded{0};
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            CountingPause::thread = i;
            for (u32 n = 0; n < kRounds; ++n) {
                lock.lock(i);
                refused += !lock.claim(i);
                last = i;
                lock.unlock();
                if (n % 16 == 0) {
                    std::this_thread::yield();
                }
                lock.lock(i);
                intruded += last != i;
                refused += !lock.disclaim(i);
                lock.unlock();
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(refused.load(), 0u);
    CHECK_EQ(intruded.load(), 0u);
    CHECK_EQ(lock.owner(), Lock::kNobody);
}

}

int main() {
    one_processor_holds_it_at_a_time();
    only_the_holder_becomes_the_owner();
    an_owned_lock_refuses_every_other_processor();
    threads_count_under_contention();
    waiters_stay_out_between_the_owners_holds();
    ownership_passes_between_contending_threads();
    return check::finish("test_library_lock");
}
