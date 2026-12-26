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

#include "core_set.hpp"
#include "types.hpp"

namespace hombre {

// One turn of a wait for a lock.
struct SpinPause {
    static void wait() { asm volatile("pause" : : : "memory"); }
};

// How an interrupt handler that only looks at what a lock guards, and asks
// things of its holder, was let in.
enum class LockEntry : u8 {
    Busy,   // not at all: another processor holds the lock
    Taken,  // it took the lock, and has to drop it
    Held,   // its processor holds the lock already, in what it interrupted
};

// The lock that lets one processor at a time into the system's own code. A
// processor, named by its number, holds it; it is not recursive. Before
// processors past the first 64 use it, reserve() makes room for them.
//
// The holder may claim it and so become its owner: until the owner gives
// that up, no other processor takes the lock, also while the owner does not
// hold it. try_lock_past_owner is the one way round.
//
// Taking it leaves interrupts as they are. A waiting processor tries only
// once it may take the lock, and there is no queue that all stand in: a
// processor the owner keeps out is never in front of the owner. A waiting
// processor that is to halt notes itself first, and the release that finds
// it noted names it, to be woken. One that has waited long can be given a
// turn: until each with a turn has had the lock, nobody else takes it but
// the owner.
//
// The noted processors, and those with a turn, may take several words to
// hold, which others change while they are looked through. No wake is lost by
// it. A processor notes itself, or gives itself a turn, before it looks at the
// lock, and a release drops the lock before it looks at them: each processor
// is thus seen by the release, or sees the lock free, whatever became of the
// others meanwhile. One that keeps from a free lock saw the turn of another,
// which has yet to take the lock and to drop it, and that release comes after
// the first one's note. A look may at worst find no turn as one passes from
// one processor to another, and let one in without; the lock itself is still
// only one's to take.
template <typename Pause = SpinPause>
class LibraryLock {
public:
    // What owner() answers when there is none.
    static constexpr u32 kNobody = CoreSet::kNone;

    // Makes room for the processors below count. False when there is no
    // memory. While no other processor uses the lock.
    bool reserve(u32 count) { return noted_.reserve(count) && turns_.reserve(count); }

    // Waits until the processor may take the lock, and takes it.
    void lock(u32 core) {
        while (!try_lock(core)) {
            while (!may_take(load(), core)) {
                Pause::wait();
            }
        }
    }

    // lock, if it needs no wait. The processor is noted no more, and its
    // turn is used up.
    bool try_lock(u32 core) {
        const u64 seen = load();
        if (!may_take(seen, core) || !take(seen, core)) {
            return false;
        }
        (void)noted_.remove(core);
        if (turns_.remove(core)) {
            __atomic_store_n(&served_, core, __ATOMIC_RELAXED);
        }
        return true;
    }

    // For an interrupt handler, which must not wait: takes the lock if no
    // processor holds it, whoever owns it or has a turn.
    bool try_lock_past_owner(u32 core) {
        const u64 seen = load();
        return holder_of(seen) == kNone && take(seen, core);
    }

    // try_lock_past_owner, but let in as well where the processor holds the
    // lock itself, and then what the lock guards may be half changed.
    LockEntry enter_from_interrupt(u32 core) {
        if (held_by(core)) {
            return LockEntry::Held;
        }
        return try_lock_past_owner(core) ? LockEntry::Taken : LockEntry::Busy;
    }

    // Drops the lock; an owner stays one. Only for the holder. The noted
    // processor to wake, which is noted no more: the owner if there is one,
    // else the one whose turn it is if any has a turn, else the next after
    // the holder. kNobody if that one is not noted: it looks by itself.
    u32 unlock() {
        // Nobody else writes the word of a lock that is held. The store comes
        // before the look at who is noted, as note_waiter notes before it
        // looks at the word: one of the two sees the other.
        const u64 seen = load();
        __atomic_store_n(&word_, seen & ~kHolderMask, __ATOMIC_SEQ_CST);
        if (!noted_.any()) {
            return kNobody;
        }
        u32 next = owner_of(seen) != kNone ? owner_of(seen) - 1 : turns_.next_after(served());
        if (next == kNobody) {
            next = noted_.next_after(holder_of(seen) - 1);
        }
        return next != kNobody && noted_.remove(next) ? next : kNobody;
    }

    // Notes a processor that is to halt until an unlock names it. False, and
    // nothing noted, if it may take the lock now.
    bool note_waiter(u32 core) {
        noted_.add(core);
        if (!may_take(__atomic_load_n(&word_, __ATOMIC_SEQ_CST), core)) {
            return true;
        }
        (void)noted_.remove(core);
        return false;
    }

    bool noted(u32 core) const { return noted_.has(core); }

    // Gives a processor that waits a turn. Those with one take the lock going
    // round in the order of their numbers. One that has a turn already costs
    // no atomic write, so a waiting processor may ask at every look.
    void give_turn(u32 core) {
        if (!turns_.has(core)) {
            turns_.add(core);
        }
    }

    // Gives one of the noted processors a turn. Only for the holder, whose
    // unlock then looks to it.
    void give_waiter_turn() {
        const u32 next = noted_.next_after(served());
        if (next != kNobody) {
            give_turn(next);
        }
    }

    // Makes the holder the owner. False if the processor does not hold the
    // lock or another one owns it.
    bool claim(u32 core) {
        const u64 seen = load();
        if (holder_of(seen) != core + 1 ||
            (owner_of(seen) != kNone && owner_of(seen) != core + 1)) {
            return false;
        }
        store(seen | u64{core + 1} << kOwnerShift);
        return true;
    }

    // The owner, holding the lock, gives ownership up. False for any other
    // processor, and for an owner that does not hold it.
    bool disclaim(u32 core) {
        const u64 seen = load();
        if (holder_of(seen) != core + 1 || owner_of(seen) != core + 1) {
            return false;
        }
        store(seen & kHolderMask);
        return true;
    }

    // The owner, holding the lock, makes another processor the owner in its
    // place: nobody but that one takes the lock once it is dropped. False,
    // and nothing changed, for any but an owner that holds it.
    bool pass_on(u32 core, u32 to) {
        const u64 seen = load();
        if (holder_of(seen) != core + 1 || owner_of(seen) != core + 1) {
            return false;
        }
        store((seen & kHolderMask) | u64{to + 1} << kOwnerShift);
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

    bool owned_elsewhere(u32 core) const {
        const u32 owner = owner_of(load());
        return owner != kNone && owner != core + 1;
    }

private:
    // The word holds the holder in its low half and the owner in its high
    // half, each as the processor's number plus one, so that one exchange
    // finds the lock free and open.
    static constexpr u32 kNone = 0;
    static constexpr u32 kOwnerShift = 32;
    static constexpr u64 kHolderMask = (u64{1} << kOwnerShift) - 1;

    static u32 holder_of(u64 word) { return static_cast<u32>(word & kHolderMask); }
    static u32 owner_of(u64 word) { return static_cast<u32>(word >> kOwnerShift); }

    u32 served() const { return __atomic_load_n(&served_, __ATOMIC_RELAXED); }

    // Whether the lock is free and neither an owner nor a turn keeps the
    // processor out.
    bool may_take(u64 word, u32 core) const {
        if (holder_of(word) != kNone) {
            return false;
        }
        if (owner_of(word) != kNone) {
            return owner_of(word) == core + 1;
        }
        const u32 next = turns_.next_after(served());
        return next == kNobody || next == core;
    }

    u64 load() const { return __atomic_load_n(&word_, __ATOMIC_ACQUIRE); }
    void store(u64 word) { __atomic_store_n(&word_, word, __ATOMIC_RELEASE); }

    bool take(u64 seen, u32 core) {
        return __atomic_compare_exchange_n(&word_, &seen, seen | (core + 1), false,
                                           __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }

    u64 word_ = 0;
    // The processors that are noted to be woken, and those with a turn, and
    // the one that used up a turn last.
    CoreSet noted_;
    CoreSet turns_;
    u32 served_ = 0;
};

}
