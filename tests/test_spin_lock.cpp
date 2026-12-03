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
#include "hardware/chip_lock.hpp"
#include "check.hpp"

#include <atomic>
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

// An interrupt flag per thread, standing in for a processor's.
struct FakeInterrupts {
    static inline thread_local bool enabled = true;
    static inline std::atomic<u32> waits{0};
    static inline std::atomic<bool> waited_with_interrupts_off{false};

    static u64 save() {
        const bool was = enabled;
        enabled = false;
        return was ? 1 : 0;
    }

    static void restore(u64 saved) { enabled = saved != 0; }

    static void wait() {
        if (!enabled) {
            waited_with_interrupts_off = true;
        }
        ++waits;
        std::this_thread::yield();
    }
};

using FakeLock = IrqSpinLock<FakeInterrupts>;

void holding_the_lock_keeps_interrupts_off() {
    FakeLock lock;
    FakeInterrupts::enabled = true;
    const u64 saved = lock.lock(0);
    CHECK(!FakeInterrupts::enabled);
    CHECK(lock.held());
    lock.unlock(saved);
    CHECK(FakeInterrupts::enabled);
    CHECK(!lock.held());

    FakeInterrupts::enabled = false;
    const u64 again = lock.lock(0);
    lock.unlock(again);
    CHECK(!FakeInterrupts::enabled);
    FakeInterrupts::enabled = true;
}

void try_lock_that_fails_leaves_interrupts_alone() {
    FakeLock lock;
    FakeInterrupts::enabled = true;
    u64 first = 0;
    CHECK(lock.try_lock(1, first));
    CHECK(!FakeInterrupts::enabled);
    FakeInterrupts::enabled = true;
    u64 second = 1234;
    CHECK(!lock.try_lock(2, second));
    CHECK(FakeInterrupts::enabled);
    CHECK_EQ(second, 1234u);
    FakeInterrupts::enabled = false;
    CHECK(!lock.try_lock(2, second));
    CHECK(!FakeInterrupts::enabled);
    lock.unlock(first);
    CHECK(FakeInterrupts::enabled);
}

void a_waiter_spins_with_interrupts_on() {
    FakeLock lock;
    FakeInterrupts::waits = 0;
    FakeInterrupts::waited_with_interrupts_off = false;
    FakeInterrupts::enabled = true;
    const u64 saved = lock.lock(0);
    bool off_while_holding = false;
    bool on_afterwards = false;
    std::thread waiter([&] {
        const u64 mine = lock.lock(1);
        off_while_holding = !FakeInterrupts::enabled;
        lock.unlock(mine);
        on_afterwards = FakeInterrupts::enabled;
    });
    while (FakeInterrupts::waits == 0) {
        std::this_thread::yield();
    }
    lock.unlock(saved);
    waiter.join();
    CHECK(!FakeInterrupts::waited_with_interrupts_off);
    CHECK(off_while_holding);
    CHECK(on_afterwards);
}

void a_broken_lock_is_free_again() {
    FakeLock lock;
    u64 saved = 0;
    CHECK(lock.try_lock(3, saved));
    lock.break_lock();
    CHECK(!lock.held());
    CHECK(lock.try_lock(0, saved));
    lock.unlock(saved);
    FakeInterrupts::enabled = true;
}

void irq_lock_counts_under_contention() {
    FakeLock lock;
    u64 counter = 0;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (u32 i = 0; i < kThreads; ++i) {
        threads.emplace_back([&lock, &counter, i] {
            for (u32 n = 0; n < kIncrements; ++n) {
                const u64 saved = lock.lock(i);
                ++counter;
                lock.unlock(saved);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK_EQ(counter, u64{kThreads} * kIncrements);
}

// A chip's lock keeps interrupts off while held, so a timer interrupt on
// the holder's processor never waits for it, and puts the flag back as the
// holder had it; a reset frees it without touching the flag.
void a_chip_lock_keeps_interrupts_off_while_held() {
    BasicChipLock<FakeInterrupts> lock{};
    FakeInterrupts::enabled = true;
    lock.lock();
    CHECK(lock.held());
    CHECK(!FakeInterrupts::enabled);
    lock.unlock();
    CHECK(!lock.held());
    CHECK(FakeInterrupts::enabled);

    FakeInterrupts::enabled = false;
    lock.lock();
    lock.unlock();
    CHECK(!FakeInterrupts::enabled);

    FakeInterrupts::enabled = true;
    lock.lock();
    lock.free();
    CHECK(!lock.held());
    CHECK(!FakeInterrupts::enabled);
    FakeInterrupts::enabled = true;
}

void a_chip_lock_waiter_spins_with_interrupts_on() {
    BasicChipLock<FakeInterrupts> lock{};
    FakeInterrupts::waits = 0;
    FakeInterrupts::waited_with_interrupts_off = false;
    FakeInterrupts::enabled = true;
    lock.lock();
    bool off_while_holding = false;
    bool on_afterwards = false;
    std::thread waiter([&] {
        lock.lock();
        off_while_holding = !FakeInterrupts::enabled;
        lock.unlock();
        on_afterwards = FakeInterrupts::enabled;
    });
    while (FakeInterrupts::waits == 0) {
        std::this_thread::yield();
    }
    lock.unlock();
    waiter.join();
    CHECK(!FakeInterrupts::waited_with_interrupts_off);
    CHECK(off_while_holding);
    CHECK(on_afterwards);
    CHECK(FakeInterrupts::enabled);
}

}

int main() {
    try_lock_records_the_owner();
    threads_count_under_contention();
    holding_the_lock_keeps_interrupts_off();
    try_lock_that_fails_leaves_interrupts_alone();
    a_waiter_spins_with_interrupts_on();
    a_broken_lock_is_free_again();
    irq_lock_counts_under_contention();
    a_chip_lock_keeps_interrupts_off_while_held();
    a_chip_lock_waiter_spins_with_interrupts_on();
    return check::finish("test_spin_lock");
}
