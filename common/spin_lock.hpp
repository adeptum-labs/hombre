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

#pragma once

#include "types.hpp"

namespace hombre {

// A test-and-test-and-set lock. The owner is the CPU number its holder gave
// lock or try_lock, so a dump can tell who holds it.
class SpinLock {
public:
    void lock(u32 cpu) {
        while (!try_lock(cpu)) {
            while (__atomic_load_n(&owner_, __ATOMIC_RELAXED) != kFree) {
                pause();
            }
        }
    }

    bool try_lock(u32 cpu) {
        u32 expected = kFree;
        return __atomic_compare_exchange_n(&owner_, &expected, cpu, false, __ATOMIC_ACQUIRE,
                                           __ATOMIC_RELAXED);
    }

    void unlock() {
        __atomic_store_n(&owner_, kFree, __ATOMIC_RELEASE);
    }

    bool held_by(u32 cpu) const {
        return __atomic_load_n(&owner_, __ATOMIC_ACQUIRE) == cpu;
    }

    bool held() const {
        return __atomic_load_n(&owner_, __ATOMIC_RELAXED) != kFree;
    }

private:
    static constexpr u32 kFree = ~u32{0};

    static void pause() {
        asm volatile("pause" : : : "memory");
    }

    u32 owner_ = kFree;
};

// The interrupt flag of the calling CPU. Ring 0 only.
struct CpuInterrupts {
    // Turns interrupts off and returns what restore needs to put them back.
    static u64 save() {
        u64 flags;
        asm volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
        return flags;
    }

    static void restore(u64 flags) {
        if (enabled_in(flags)) {
            asm volatile("sti" : : : "memory");
        }
    }

    static bool enabled() {
        u64 flags;
        asm volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
        return enabled_in(flags);
    }

    // One turn of a wait for a lock.
    static void wait() {
        asm volatile("pause" : : : "memory");
    }

private:
    static bool enabled_in(u64 flags) { return (flags & (1ull << 9)) != 0; }
};

// A SpinLock its holder keeps with interrupts off, so an interrupt on the
// same CPU never finds it taken by the code it interrupted. A CPU waits for
// it with interrupts as it had them, and turns them off only once the lock is
// its own. Interrupt handlers do not wait: they use try_lock.
template <typename Interrupts = CpuInterrupts>
class IrqSpinLock {
public:
    // Returns what unlock needs.
    u64 lock(u32 cpu) {
        u64 saved = 0;
        while (!try_lock(cpu, saved)) {
            while (lock_.held()) {
                Interrupts::wait();
            }
        }
        return saved;
    }

    // Takes the lock if it is free. Otherwise returns false and leaves both
    // saved and the interrupt flag as they were.
    bool try_lock(u32 cpu, u64& saved) {
        const u64 flags = Interrupts::save();
        if (lock_.try_lock(cpu)) {
            saved = flags;
            return true;
        }
        Interrupts::restore(flags);
        return false;
    }

    void unlock(u64 saved) {
        lock_.unlock();
        Interrupts::restore(saved);
    }

    // Frees the lock whoever holds it. Only for a CPU that reports a fatal
    // error, whose holder may never run again.
    void break_lock() { lock_.unlock(); }

    bool held() const { return lock_.held(); }

private:
    SpinLock lock_;
};

}
