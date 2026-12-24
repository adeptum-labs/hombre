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

#include "../../types.hpp"
#include "../exec/exec.hpp"

#include <vector>

namespace hombre {

class Graphics;

// The semaphores of the system's libraries one operation takes, all of them
// or none. While it waits for one another task holds, it keeps those it has
// only as long as that task can go on, and gives them back once it waits or is
// suspended, so no order it needs them in can deadlock it with other tasks.
// Locks the task holds already nest. The set gives back what it holds when it
// goes.
class LockSet {
public:
    explicit LockSet(Exec& exec) : exec_(exec) {}
    ~LockSet() { release(); }

    LockSet(const LockSet&) = delete;
    LockSet& operator=(const LockSet&) = delete;

    // Adds the semaphore at sem, taken once however often it is added; 0 is
    // none.
    void add(u32 sem, bool shared = false);

    // Takes them for Hombre's own code, which waits only where exec lets it.
    bool acquire() { return take(Wait::Own); }
    // Takes them for a call a program makes, which waits as ObtainSemaphore
    // does.
    bool obtain() { return take(Wait::Call); }
    // Takes them without waiting.
    bool attempt() { return take(Wait::Never); }

    // Whether the last take failed because a semaphore it waited for went.
    bool vanished() const { return vanished_; }
    // Whether taking them has had to wait, so that what was read before may
    // have changed.
    bool waited() const { return waited_; }
    // Whether both sets name the same semaphores.
    bool same_as(const LockSet& other) const;
    // Whether nobody, the running task included, holds any of them.
    bool all_free() const;
    // Whether the running task holds any of them.
    bool holds_any() const;

    // Leaves what is held with the task, which gives it back itself.
    void keep();
    void release();
    // Releases and forgets the semaphores.
    void clear();

private:
    enum class Wait : u8 { Never, Own, Call };

    struct Item {
        u32 sem = 0;
        bool shared = false;
        bool held = false;
        // Taken for code no task runs, which holds nothing to give back.
        bool open = false;
        bool watched = false;
    };

    static constexpr u32 kInline = 4;

    Item& item(u32 i) { return i < kInline ? first_[i] : more_[i - kInline]; }
    const Item& item(u32 i) const { return i < kInline ? first_[i] : more_[i - kInline]; }
    bool take(Wait wait);
    bool try_one(Item& it, Wait wait);

    Exec& exec_;
    Item first_[kInline]{};
    std::vector<Item> more_;
    u32 count_ = 0;
    bool vanished_ = false;
    bool waited_ = false;
};

// How a change takes its locks: waiting as a task where the running code may,
// only when they can be had at once, or only when nobody holds any of them.
enum class LockWait : u8 { Block, Attempt, WhenFree };

// Takes into locks what collect puts there, collected again after a wait, as
// what it names may have changed meanwhile; one that went while it waited
// is left out. False when they cannot be had in the way asked for.
template <typename Collect>
bool take_locks(Exec& exec, LockSet& locks, LockWait wait, Collect collect) {
    for (;;) {
        collect(locks);
        if (wait == LockWait::WhenFree && !locks.all_free()) {
            return false;
        }
        const bool had = wait == LockWait::Block ? locks.acquire() : locks.attempt();
        if (!had && !locks.vanished()) {
            return false;
        }
        if (had && !locks.waited()) {
            return true;
        }
        LockSet again(exec);
        collect(again);
        if (had && again.same_as(locks)) {
            return true;
        }
        locks.clear();
    }
}

// The locks drawing takes: that of the RastPort's layer, and that of the
// bitmap drawn into, its own or the one given, if a program has locked it.
// What the RastPort names is read again after a wait. False when they cannot
// be had without waiting where none may be, or the layer or bitmap went
// while waiting: nothing is drawn then. A RastPort of 0 takes only the
// bitmap's.
class DrawLock {
public:
    DrawLock(Graphics& graphics, u32 rp, u32 bitmap = 0);
    explicit operator bool() const { return held_; }

private:
    static void collect(Graphics& graphics, u32 rp, u32 bitmap, LockSet& locks);

    LockSet locks_;
    bool held_ = false;
};

}
