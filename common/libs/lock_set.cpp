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

#include "lock_set.hpp"

#include "graphics/graphics.hpp"

#include <algorithm>

namespace hombre {

void LockSet::add(u32 sem, bool shared) {
    if (sem == 0) {
        return;
    }
    for (u32 i = 0; i < count_; ++i) {
        if (item(i).sem == sem) {
            return;
        }
    }
    const Item added{sem, shared, false, false, false};
    if (count_ < kInline) {
        first_[count_] = added;
    } else {
        more_.push_back(added);
    }
    ++count_;
}

bool LockSet::same_as(const LockSet& other) const {
    if (count_ != other.count_) {
        return false;
    }
    for (u32 i = 0; i < count_; ++i) {
        if (item(i).sem != other.item(i).sem) {
            return false;
        }
    }
    return true;
}

bool LockSet::all_free() const {
    for (u32 i = 0; i < count_; ++i) {
        if (!exec_.semaphore_free(item(i).sem)) {
            return false;
        }
    }
    return true;
}

bool LockSet::holds_any() const {
    for (u32 i = 0; i < count_; ++i) {
        if (exec_.holds_semaphore(item(i).sem)) {
            return true;
        }
    }
    return false;
}

bool LockSet::try_one(Item& it, Wait wait) {
    it.watched = exec_.semaphore_watched(it.sem);
    if (wait == Wait::Call && exec_.this_task() != 0) {
        it.held = exec_.attempt_semaphore(it.sem, it.shared);
        return it.held;
    }
    const SemaphoreTake taken = exec_.try_semaphore(it.sem, it.shared);
    it.held = taken == SemaphoreTake::Held;
    it.open = taken == SemaphoreTake::Open;
    return it.held || it.open;
}

// Each round tries what is not held yet and waits for the first that is busy.
// What is held stays so meanwhile, as long as exec allows: giving it all back
// at every wait would let tasks that take turns at two of them keep the set
// out for good.
bool LockSet::take(Wait wait) {
    vanished_ = false;
    for (;;) {
        u32 busy = 0;
        while (busy < count_ && (item(busy).held || item(busy).open || try_one(item(busy), wait))) {
            ++busy;
        }
        if (busy == count_) {
            return true;
        }
        if (wait == Wait::Never) {
            release();
            return false;
        }
        std::vector<u32> kept;
        for (u32 i = 0; i < count_; ++i) {
            if (item(i).held) {
                kept.push_back(item(i).sem);
            }
        }
        Item& it = item(busy);
        it.watched = exec_.semaphore_watched(it.sem);
        waited_ = true;
        if (wait == Wait::Call) {
            it.held = exec_.obtain_semaphore(it.sem, it.shared, &kept);
        } else {
            const SemaphoreTake taken = exec_.lock_semaphore(it.sem, it.shared, &kept);
            it.held = taken == SemaphoreTake::Held;
            it.open = taken == SemaphoreTake::Open;
        }
        for (u32 i = 0; i < count_; ++i) {
            if (i != busy && item(i).held &&
                std::find(kept.begin(), kept.end(), item(i).sem) == kept.end()) {
                item(i).held = false;
            }
        }
        if (!it.held && !it.open) {
            vanished_ = it.watched && !exec_.semaphore_watched(it.sem);
            release();
            return false;
        }
    }
}

void LockSet::keep() {
    for (u32 i = 0; i < count_; ++i) {
        item(i).held = false;
        item(i).open = false;
    }
}

void LockSet::release() {
    for (u32 i = count_; i > 0; --i) {
        Item& it = item(i - 1);
        // A watched semaphore that went took the holds with it.
        if (it.held && (!it.watched || exec_.semaphore_watched(it.sem))) {
            exec_.release_semaphore(it.sem);
        }
        it.held = false;
        it.open = false;
    }
}

void LockSet::clear() {
    release();
    more_.clear();
    count_ = 0;
}

// Reads that cannot be made take no lock: the drawing that follows faults as
// it would.
void DrawLock::collect(Graphics& graphics, u32 rp, u32 bitmap, LockSet& locks) {
    Exec& exec = graphics.exec();
    const m68k::Machine* m = exec.machine();
    u32 layer = 0;
    if (rp != 0 && m != nullptr) {
        const u32 at = native::guest_address(*m, rp);
        if (m->mem.read32(at + ndk::rp_Layer, layer) && layer != 0 &&
            exec.lockable(layer + ndk::ly_Lock)) {
            locks.add(layer + ndk::ly_Lock);
        }
        if (bitmap == 0 && !m->mem.read32(at + ndk::rp_BitMap, bitmap)) {
            bitmap = 0;
        }
    }
    locks.add(graphics.bitmap_lock(bitmap));
}

DrawLock::DrawLock(Graphics& graphics, u32 rp, u32 bitmap) : locks_(graphics.exec()) {
    LockSet after(graphics.exec());
    for (;;) {
        collect(graphics, rp, bitmap, locks_);
        if (!locks_.acquire()) {
            return;
        }
        if (!locks_.waited()) {
            break;
        }
        after.clear();
        collect(graphics, rp, bitmap, after);
        if (after.same_as(locks_)) {
            break;
        }
        locks_.clear();
    }
    held_ = true;
}

}
