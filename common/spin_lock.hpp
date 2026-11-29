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

private:
    static constexpr u32 kFree = ~u32{0};

    static void pause() {
        asm volatile("pause" : : : "memory");
    }

    u32 owner_ = kFree;
};

}
