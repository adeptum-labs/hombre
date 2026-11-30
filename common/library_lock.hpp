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

// One turn of a wait for a lock.
struct SpinPause {
    static void wait() { asm volatile("pause" : : : "memory"); }
};

// The lock that lets one processor at a time into the system's own code. A
// processor, named by its number (below 0xFFFF), holds it; it is not
// recursive.
//
// The holder may claim it and so become its owner: until the owner gives
// that up, no other processor takes the lock, also while the owner does not
// hold it. try_lock_past_owner is the one way round.
//
// Taking it leaves interrupts as they are. A waiting processor looks until
// it may take the lock and only then tries: there is no queue, in which a
// processor the owner keeps out would stand in front of the owner.
template <typename Pause = SpinPause>
class LibraryLock {
public:
    // What owner() answers when there is none.
    static constexpr u32 kNobody = ~u32{0};

    // Waits until the lock is free and nobody else owns it, and takes it.
    void lock(u32 core) {
        while (!try_lock(core)) {
            while (!open_to(load(), core)) {
                Pause::wait();
            }
        }
    }

    // lock, if it needs no wait.
    bool try_lock(u32 core) {
        const u32 seen = load();
        return open_to(seen, core) && take(seen, core);
    }

    // For an interrupt handler, which must not wait: takes the lock if no
    // processor holds it, whoever owns it.
    bool try_lock_past_owner(u32 core) {
        const u32 seen = load();
        return holder_of(seen) == kNone && take(seen, core);
    }

    // Drops the lock; an owner stays one. Only for the holder.
    void unlock() {
        // Nobody else writes the word of a lock that is held.
        store(load() & ~kHolderMask);
    }

    // Makes the holder the owner. False if the processor does not hold the
    // lock or another one owns it.
    bool claim(u32 core) {
        const u32 seen = load();
        if (holder_of(seen) != core + 1 ||
            (owner_of(seen) != kNone && owner_of(seen) != core + 1)) {
            return false;
        }
        store(seen | (core + 1) << kOwnerShift);
        return true;
    }

    // The owner, holding the lock, gives ownership up. False for any other
    // processor, and for an owner that does not hold it.
    bool disclaim(u32 core) {
        const u32 seen = load();
        if (holder_of(seen) != core + 1 || owner_of(seen) != core + 1) {
            return false;
        }
        store(seen & kHolderMask);
        return true;
    }

    bool held_by(u32 core) const { return holder_of(load()) == core + 1; }

    // True while any processor holds it.
    bool held() const { return holder_of(load()) != kNone; }

    bool owned_by(u32 core) const { return owner_of(load()) == core + 1; }

    u32 owner() const {
        const u32 owner = owner_of(load());
        return owner == kNone ? kNobody : owner - 1;
    }

private:
    // The word holds the holder in its low half and the owner in its high
    // half, each as the processor's number plus one, so that one exchange
    // finds the lock free and open.
    static constexpr u32 kNone = 0;
    static constexpr u32 kOwnerShift = 16;
    static constexpr u32 kHolderMask = (1u << kOwnerShift) - 1;

    static u32 holder_of(u32 word) { return word & kHolderMask; }
    static u32 owner_of(u32 word) { return word >> kOwnerShift; }

    static bool open_to(u32 word, u32 core) {
        return holder_of(word) == kNone &&
               (owner_of(word) == kNone || owner_of(word) == core + 1);
    }

    u32 load() const { return __atomic_load_n(&word_, __ATOMIC_ACQUIRE); }
    void store(u32 word) { __atomic_store_n(&word_, word, __ATOMIC_RELEASE); }

    bool take(u32 seen, u32 core) {
        return __atomic_compare_exchange_n(&word_, &seen, seen | (core + 1), false,
                                           __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }

    u32 word_ = 0;
};

}
