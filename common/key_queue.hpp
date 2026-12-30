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

#include "nothrow_array.hpp"
#include "types.hpp"

#include <algorithm>

namespace hombre {

// The bytes a console holds until its reader takes them: a ring that grows as
// they come. A held key repeats for as long as nobody reads, so it stops at
// kMaxSize, more than anybody types ahead. A push fails when memory runs out
// or the ring is full, keeping what is queued and dropping the newest.
class KeyQueue {
public:
    static constexpr u32 kMaxSize = 64 * 1024;

    bool push(u8 ch) {
        if (size_ == room_ && !grow()) {
            return false;
        }
        ring_[(head_ + size_) % room_] = ch;
        ++size_;
        return true;
    }

    bool pop(u8& out) {
        if (size_ == 0) {
            return false;
        }
        out = ring_[head_];
        head_ = (head_ + 1) % room_;
        --size_;
        if (size_ == 0) {
            head_ = 0;
        }
        return true;
    }

    // Empties the queue; the room it has for keys stays with it.
    void clear() {
        head_ = 0;
        size_ = 0;
    }

    bool empty() const { return size_ == 0; }
    u32 size() const { return size_; }

private:
    // Growing changes the ring's length, so the live keys are turned back to
    // the start of the ring in order. False when memory runs out, with the
    // keys untouched.
    bool grow() {
        if (room_ == kMaxSize) {
            return false;
        }
        const u32 grown = room_ == 0 ? 1 : room_ * 2;
        if (!ring_.resize(grown, 0)) {
            return false;
        }
        if (head_ != 0) {
            std::rotate(ring_.begin(), ring_.begin() + head_, ring_.begin() + room_);
            head_ = 0;
        }
        room_ = grown;
        return true;
    }

    NothrowArray<u8> ring_;
    u32 room_ = 0;
    u32 head_ = 0;
    u32 size_ = 0;
};

}
