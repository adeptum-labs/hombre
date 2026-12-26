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
#include <condition_variable>
#include <csignal>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kThreads = 4;

// As CHECK, from any thread: nothing is counted.
#define CHECK_FROM_THREAD(expr)                    \
    do {                                           \
        if (!(expr)) {                             \
            check::fail(__FILE__, __LINE__, #expr); \
        }                                          \
    } while (false)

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
    // Any number is a processor's.
    for (const u32 core : {31u, 63u, 64u, 65535u, 100000u}) {
        lock.lock(core);
        CHECK(lock.held_by(core));
        CHECK(!lock.held_by(core & 15));
        CHECK(lock.claim(core));
        CHECK_EQ(lock.owner(), core);
        CHECK(lock.owned_elsewhere(core - 1));
        CHECK(lock.disclaim(core));
        lock.unlock();
    }
}

// An owner makes another processor the owner in its place, and nobody else
// gets the lock on the way.
void an_owner_passes_the_lock_on() {
    Lock lock;
    CHECK(!lock.pass_on(0, 1));  // not holding
    lock.lock(0);
    CHECK(!lock.pass_on(0, 1));  // no owner
    CHECK(lock.claim(0));
    CHECK(!lock.pass_on(1, 2));
    CHECK(lock.pass_on(0, 1));
    CHECK(lock.held_by(0));
    CHECK(lock.owned_by(1));
    CHECK(!lock.disclaim(0));
    CHECK(lock.note_waiter(1));
    CHECK(lock.note_waiter(2));
    CHECK_EQ(lock.unlock(), 1u);
    CHECK(!lock.try_lock(0));
    CHECK(!lock.try_lock(2));
    CHECK(lock.try_lock(1));
    CHECK(lock.disclaim(1));
    CHECK_EQ(lock.unlock(), 2u);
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

void a_release_names_a_noted_processor_once() {
    Lock lock;
    lock.lock(0);
    CHECK(lock.note_waiter(2));
    CHECK(lock.note_waiter(1));
    CHECK(lock.noted(1) && lock.noted(2));
    CHECK_EQ(lock.unlock(), 1u);
    CHECK(!lock.noted(1));
    CHECK(lock.noted(2));
    // A free lock is nothing to halt for.
    CHECK(!lock.note_waiter(3));
    CHECK(!lock.noted(3));
    lock.lock(1);
    CHECK_EQ(lock.unlock(), 2u);
    lock.lock(3);
    CHECK_EQ(lock.unlock(), Lock::kNobody);
}

// The noted processors are woken going round from the one that lets go, also
// past the last there is.
void releases_wake_the_noted_processors_going_round() {
    Lock lock;
    lock.lock(2);
    CHECK(lock.note_waiter(0));
    CHECK(lock.note_waiter(31));
    CHECK_EQ(lock.unlock(), 31u);
    lock.lock(31);
    CHECK(lock.note_waiter(1));
    CHECK_EQ(lock.unlock(), 0u);
    lock.lock(0);
    CHECK_EQ(lock.unlock(), 1u);
}

// The same with processors past the first 64, in the same word of the set and
// in others.
void the_order_goes_on_past_64_processors() {
    Lock lock;
    CHECK(lock.reserve(200));
    lock.lock(63);
    for (const u32 core : {5u, 62u, 64u, 127u, 128u, 199u}) {
        CHECK(lock.note_waiter(core));
        CHECK(lock.noted(core));
    }
    CHECK(!lock.noted(63));
    u32 holder = 63;
    for (const u32 next : {64u, 127u, 128u, 199u, 5u, 62u}) {
        CHECK_EQ(lock.unlock(), next);
        CHECK(!lock.noted(next));
        lock.lock(next);
        holder = next;
    }
    CHECK_EQ(holder, 62u);
    CHECK_EQ(lock.unlock(), Lock::kNobody);

    lock.lock(0);
    for (const u32 core : {130u, 64u, 63u, 1u}) {
        CHECK(lock.note_waiter(core));
        lock.give_turn(core);
    }
    CHECK_EQ(lock.unlock(), 1u);
    CHECK(!lock.try_lock(130));
    CHECK(!lock.try_lock(63));
    for (const u32 next : {1u, 63u, 64u, 130u}) {
        CHECK(!lock.try_lock(2));
        CHECK(lock.try_lock(next));
        (void)lock.unlock();
    }
    CHECK(lock.try_lock(2));
    (void)lock.unlock();

    lock.lock(199);
    CHECK(lock.note_waiter(70));
    lock.give_waiter_turn();
    CHECK_EQ(lock.unlock(), 70u);
    CHECK(!lock.try_lock(199));
    CHECK(lock.try_lock(70));
    (void)lock.unlock();
}

void a_processor_that_takes_the_lock_is_noted_no_more() {
    Lock lock;
    lock.lock(0);
    CHECK(lock.note_waiter(1));
    CHECK(lock.note_waiter(2));
    CHECK_EQ(lock.unlock(), 1u);
    CHECK(lock.try_lock(2));  // before the one woken
    CHECK(!lock.noted(2));
    CHECK_EQ(lock.unlock(), Lock::kNobody);
}

void only_the_owner_is_woken_while_there_is_one() {
    Lock lock;
    lock.lock(1);
    CHECK(lock.claim(1));
    CHECK(lock.owned_elsewhere(2));
    CHECK(!lock.owned_elsewhere(1));
    CHECK(lock.note_waiter(2));
    CHECK_EQ(lock.unlock(), Lock::kNobody);
    CHECK(lock.noted(2));
    // The owner waits only for an interrupt handler that got past it.
    CHECK(lock.try_lock_past_owner(0));
    CHECK(lock.note_waiter(1));
    CHECK_EQ(lock.unlock(), 1u);
    lock.lock(1);
    CHECK(lock.disclaim(1));
    CHECK(!lock.owned_elsewhere(2));
    CHECK_EQ(lock.unlock(), 2u);
}

void a_processor_with_a_turn_goes_next() {
    Lock lock;
    lock.lock(0);
    CHECK(lock.note_waiter(1));
    CHECK(lock.note_waiter(2));
    lock.give_turn(2);
    CHECK_EQ(lock.unlock(), 2u);
    CHECK(!lock.try_lock(0));
    CHECK(!lock.try_lock(1));
    // Free, but nothing for it to take yet.
    CHECK(lock.note_waiter(1));
    CHECK(!lock.note_waiter(2));
    CHECK(lock.try_lock(2));
    CHECK_EQ(lock.unlock(), 1u);
    CHECK(lock.try_lock(0));  // the turn is used up
    lock.unlock();
}

// Turns go round in the order of the processors' numbers, so that one given a
// turn again waits behind the others that have one.
void turns_go_round() {
    Lock lock;
    lock.lock(0);
    lock.give_turn(3);
    lock.give_turn(1);
    lock.give_turn(2);
    lock.unlock();
    CHECK(!lock.try_lock(2));
    CHECK(!lock.try_lock(3));
    CHECK(lock.try_lock(1));
    lock.give_turn(1);
    lock.unlock();
    CHECK(!lock.try_lock(1));
    CHECK(!lock.try_lock(3));
    CHECK(lock.try_lock(2));
    lock.unlock();
    CHECK(!lock.try_lock(1));
    CHECK(lock.try_lock(3));
    lock.unlock();
    CHECK(lock.try_lock(1));
    lock.unlock();
    CHECK(lock.try_lock(0));
    lock.unlock();
}

void nothing_stands_in_front_of_the_owner() {
    Lock lock;
    lock.lock(1);
    CHECK(lock.claim(1));
    lock.give_turn(2);
    lock.unlock();
    CHECK(!lock.try_lock(2));
    CHECK(lock.note_waiter(2));
    CHECK(!lock.note_waiter(1));
    CHECK(lock.try_lock(1));
    CHECK_EQ(lock.unlock(), Lock::kNobody);
    CHECK(lock.try_lock_past_owner(0));  // whoever has a turn
    lock.unlock();
    CHECK(lock.try_lock(1));
    CHECK(lock.disclaim(1));
    CHECK_EQ(lock.unlock(), 2u);
    CHECK(!lock.try_lock(1));
    CHECK(lock.try_lock(2));
    lock.unlock();
    // An interrupt handler gets past a turn and leaves it to be had.
    lock.give_turn(3);
    CHECK(lock.try_lock_past_owner(0));
    lock.unlock();
    CHECK(!lock.try_lock(0));
    CHECK(lock.try_lock(3));
    lock.unlock();
}

// An interrupt handler takes a free lock, also past an owner, is let in
// without a take where its own processor holds the lock, and stays out where
// another does.
void an_interrupt_is_let_in_past_its_own_processors_hold() {
    Lock lock;
    CHECK_EQ(lock.enter_from_interrupt(0), LockEntry::Taken);
    CHECK(lock.held_by(0));
    CHECK_EQ(lock.enter_from_interrupt(0), LockEntry::Held);
    CHECK(lock.held_by(0));
    lock.unlock();
    lock.lock(1);
    CHECK_EQ(lock.enter_from_interrupt(0), LockEntry::Busy);
    CHECK(lock.held_by(1));
    CHECK(lock.claim(1));
    CHECK_EQ(lock.enter_from_interrupt(0), LockEntry::Busy);
    lock.unlock();
    CHECK_EQ(lock.enter_from_interrupt(0), LockEntry::Taken);
    lock.unlock();
    CHECK(lock.owned_by(1));
}

void the_holder_gives_a_noted_processor_its_turn() {
    Lock lock;
    lock.lock(0);
    lock.give_waiter_turn();  // nobody is noted
    CHECK_EQ(lock.unlock(), Lock::kNobody);
    lock.lock(0);
    CHECK(lock.note_waiter(2));
    lock.give_waiter_turn();
    CHECK_EQ(lock.unlock(), 2u);
    CHECK(!lock.try_lock(0));
    CHECK(lock.try_lock(2));
    lock.unlock();
}

// Processors that halt until a release names them, with no tick to wake them
// otherwise: a wake that is lost, or a turn nobody takes, leaves the test
// stuck. Thread n is the processor numbered n times apart, so that they lie in
// one word of a set or in several.
void halting_waiters_lose_no_wake(u32 apart) {
    constexpr u32 kRounds = 4000;
    struct Halt {
        std::mutex mutex;
        std::condition_variable woken;
    };
    Lock lock;
    CHECK(lock.reserve(kThreads * apart));
    Halt halts[kThreads];
    u64 counter = 0;
    u32 last = Lock::kNobody;
    std::atomic<u32> intruded{0};
    std::atomic<u64> halted{0};
    const auto release = [&] {
        const u32 next = lock.unlock();
        if (next != Lock::kNobody) {
            { const std::lock_guard held(halts[next / apart].mutex); }
            halts[next / apart].woken.notify_all();
        }
    };
    const auto acquire = [&](u32 i) {
        const u32 core = i * apart;
        for (u32 failed = 1; !lock.try_lock(core); ++failed) {
            if (failed % 3 == 0) {
                lock.give_turn(core);
            }
            if (lock.note_waiter(core)) {
                ++halted;
                std::unique_lock held(halts[i].mutex);
                halts[i].woken.wait(held, [&] { return !lock.noted(core); });
            }
        }
    };
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            CountingPause::thread = i;
            for (u32 n = 0; n < kRounds; ++n) {
                acquire(i);
                ++counter;
                if (n % 5 == i) {
                    CHECK_FROM_THREAD(lock.claim(i * apart));
                    last = i;
                    release();
                    std::this_thread::yield();
                    acquire(i);
                    intruded += last != i;
                    CHECK_FROM_THREAD(lock.disclaim(i * apart));
                } else if (n % 7 == i) {
                    lock.give_waiter_turn();
                }
                release();
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(counter, u64{kThreads} * kRounds);
    CHECK_EQ(intruded.load(), 0u);
    CHECK(halted.load() > 0);
    for (u32 i = 0; i < kThreads; ++i) {
        CHECK(!lock.noted(i * apart));
        CHECK(lock.try_lock(i * apart));  // no turn is left over
        lock.unlock();
    }
}

void stuck(int) {
    static constexpr char kText[] = "test_library_lock: a processor was never woken\n";
    (void)!write(STDERR_FILENO, kText, sizeof kText - 1);
    _exit(1);
}

}

int main() {
    std::signal(SIGALRM, stuck);
    alarm(120);
    one_processor_holds_it_at_a_time();
    only_the_holder_becomes_the_owner();
    an_owner_passes_the_lock_on();
    an_owned_lock_refuses_every_other_processor();
    a_release_names_a_noted_processor_once();
    releases_wake_the_noted_processors_going_round();
    the_order_goes_on_past_64_processors();
    a_processor_that_takes_the_lock_is_noted_no_more();
    only_the_owner_is_woken_while_there_is_one();
    a_processor_with_a_turn_goes_next();
    turns_go_round();
    nothing_stands_in_front_of_the_owner();
    the_holder_gives_a_noted_processor_its_turn();
    an_interrupt_is_let_in_past_its_own_processors_hold();
    threads_count_under_contention();
    waiters_stay_out_between_the_owners_holds();
    ownership_passes_between_contending_threads();
    halting_waiters_lose_no_wake(1);
    halting_waiters_lose_no_wake(40);
    halting_waiters_lose_no_wake(64);
    return check::finish("test_library_lock");
}
