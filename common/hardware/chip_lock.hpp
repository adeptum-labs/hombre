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

#include "../spin_lock.hpp"
#include "../types.hpp"

// The lock of one chip, held for a register access or another short step, and
// never around another lock: the library lock's holder may take it, its
// holder takes nothing. audio.device keeps one too. Zero is free and there is
// no constructor, so a device that holds one stays constant initialised, as
// with Relaxed; the device's reset frees it, for one that is not.
//
// Its holder keeps interrupts off, as with IrqSpinLock: a timer interrupt
// whose copper writes the chip's registers then never finds the lock taken
// by the task it interrupted on the same processor, only by another
// processor's, which lets it go soon. A processor waits for it with
// interrupts as it had them. The host's tests have no interrupt flag.

namespace hombre {

// The interrupt flag of a host program: there is none.
struct NoChipInterrupts {
    static u64 save() { return 0; }
    static void restore(u64) {}
    static void wait() { asm volatile("pause" : : : "memory"); }
};

#if __STDC_HOSTED__
using ChipInterrupts = NoChipInterrupts;
#else
using ChipInterrupts = CpuInterrupts;
#endif

template <typename Interrupts = ChipInterrupts>
class BasicChipLock {
public:
    void lock() {
        for (;;) {
            const u64 flags = Interrupts::save();
            if (__atomic_exchange_n(&held_, 1u, __ATOMIC_ACQUIRE) == 0) {
                saved_ = flags;
                return;
            }
            Interrupts::restore(flags);
            while (__atomic_load_n(&held_, __ATOMIC_RELAXED) != 0) {
                Interrupts::wait();
            }
        }
    }

    void unlock() {
        const u64 flags = saved_;
        __atomic_store_n(&held_, 0u, __ATOMIC_RELEASE);
        Interrupts::restore(flags);
    }

    // Frees the lock without touching the interrupt flag, for a reset.
    void free() { __atomic_store_n(&held_, 0u, __ATOMIC_RELEASE); }

    bool held() const { return __atomic_load_n(&held_, __ATOMIC_RELAXED) != 0; }

private:
    u32 held_;
    // The interrupt flag as the holder had it, which unlock puts back.
    u64 saved_;
};

using ChipLock = BasicChipLock<>;

}
