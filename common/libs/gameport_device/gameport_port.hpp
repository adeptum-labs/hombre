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

#include "../../stick_bits.hpp"
#include "../../types.hpp"

// One game port's controller type, trigger and event queue, with nothing of
// the machine around it: no guest memory, no exec. gameport.device turns the
// stick bits of a port and the frame number into the events this keeps, and
// turns those events into InputEvents for a program to read.
//
// Two of the controller types make events here, the relative and the
// absolute stick. They differ in what a held stick does.
//
// An absolute stick reports where the stick is. One event comes when its
// position differs from the position the last event reported by at least the
// delta of that axis, so going back to the centre is an event of its own.
//
// A relative stick reports how far the stick has been held. While it is held
// off centre one unit adds up each frame; at the delta an event is made and
// the sum starts over, so holding the stick on keeps making events. The
// centre makes no event.
//
// Every condition of the trigger stands on its own: a button going down, a
// button coming up, the timeout and a move each make their own event, and a
// frame that satisfies two of them makes two events. A button event already
// carries the position of the stick, so on an absolute stick a move in the
// same frame as a button makes no second event.

namespace hombre {

// What a port reports on. keys holds the buttons the port watches, bit 0 for
// a button going down and bit 1 for one coming up. timeout is the number of
// frames since the last event after which the port reports on its own, 0
// for never. x_delta and y_delta are how far the stick must move for an
// event; on a relative stick 0 counts as 1.
struct GamePortTrigger {
    u16 keys = 0;
    u16 timeout = 0;
    u16 x_delta = 0;
    u16 y_delta = 0;
};

// One thing a port has to report. code is a button code, 0x68 for fire and
// 0x69 for the second button, with 0x80 added when the button came up, or
// 0xFF when no button changed. qualifier holds 0x4000 while fire is held and
// 0x2000 while the second button is, and 0x8000 on a relative stick. x and
// y are -1, 0 or 1, up being y -1 and right being x +1. frames is how many
// frames passed since the event before it.
struct GamePortEvent {
    u16 code = 0;
    u16 qualifier = 0;
    i16 x = 0;
    i16 y = 0;
    u32 frames = 0;
};

class GamePort {
public:
    // The controller types a port holds. Only the two sticks make events.
    static constexpr u8 kAllocated = 0xFF;
    static constexpr u8 kNone = 0;
    static constexpr u8 kMouse = 1;
    static constexpr u8 kRelativeStick = 2;
    static constexpr u8 kAbsoluteStick = 3;
    // Events that may wait to be read. Nobody may read them all, so the
    // oldest is dropped when the queue is full.
    static constexpr u32 kEvents = 32;

    // True for a type a port may be set to.
    static bool is_type(u8 type) { return type <= kAbsoluteStick || type == kAllocated; }

    // The controller type the port holds now.
    u8 type() const { return type_; }

    // The trigger the port reports on.
    const GamePortTrigger& trigger() const { return trigger_; }

    // How many events wait to be read.
    u32 count() const { return count_; }

    // Sets the trigger. Every condition stands on its own.
    void set_trigger(const GamePortTrigger& t) { trigger_ = t; }

    // Drops the events that wait.
    void clear() {
        count_ = 0;
        first_ = 0;
    }

    // Sets the controller type and takes the stick as it is now, so that the
    // port reports from here on and not from where the last type left off.
    void set_type(u8 type, u8 stick) {
        clear();
        type_ = type;
        last_ = stick;
        reported_x_ = axis(stick, kStickLeft, kStickRight);
        reported_y_ = axis(stick, kStickUp, kStickDown);
        sum_x_ = 0;
        sum_y_ = 0;
        elapsed_ = 0;
        sampled_ = false;
    }

    // Hands the stick bits and the frame number of one look at the port. A
    // frame is counted once: a second sample of the same frame does nothing.
    // The first sample counts no frames, so a port that has just been set
    // starts its clock where it is called.
    void sample(u8 stick, u64 frame) {
        if (!sampled_) {
            sampled_ = true;
            frame_ = frame;
        } else if (frame == frame_) {
            return;
        }
        const u64 gap = frame > frame_ ? frame - frame_ : 0;
        frame_ = frame;
        const u32 passed = gap > 0xFFFF ? 0xFFFFu : static_cast<u32>(gap);
        elapsed_ = saturating_add(elapsed_, passed);

        if (type_ != kRelativeStick && type_ != kAbsoluteStick) {
            last_ = stick;
            return;
        }

        const i16 x = axis(stick, kStickLeft, kStickRight);
        const i16 y = axis(stick, kStickUp, kStickDown);

        const u8 changed = static_cast<u8>(stick ^ last_);
        last_ = stick;
        button(changed, stick, kStickFire, kCodeFire, x, y);
        button(changed, stick, kStickFire2, kCodeFire2, x, y);

        bool moved = false;
        if (type_ == kAbsoluteStick) {
            // A button event above has already taken this position, so a move
            // in the same frame is not a second event.
            moved = beyond(static_cast<i32>(x) - reported_x_, trigger_.x_delta) ||
                    beyond(static_cast<i32>(y) - reported_y_, trigger_.y_delta);
        } else {
            sum_x_ = x == 0 ? 0 : sum_x_ + static_cast<i32>(x) * static_cast<i32>(passed);
            sum_y_ = y == 0 ? 0 : sum_y_ + static_cast<i32>(y) * static_cast<i32>(passed);
            moved = due(sum_x_, trigger_.x_delta) || due(sum_y_, trigger_.y_delta);
        }
        const bool timed = trigger_.timeout != 0 && elapsed_ >= trigger_.timeout;
        if (moved || timed) {
            report(kCodeNoButton, stick, x, y);
        }
    }

    // Takes the oldest event that waits. False when none does.
    bool take(GamePortEvent& out) {
        if (count_ == 0) {
            return false;
        }
        out = events_[first_];
        first_ = (first_ + 1) % kEvents;
        --count_;
        return true;
    }

private:
    // The codes and qualifiers of an InputEvent, as devices/input.h has them.
    static constexpr u16 kCodeFire = 0x68;
    static constexpr u16 kCodeFire2 = 0x69;
    static constexpr u16 kCodeUp = 0x80;
    static constexpr u16 kCodeNoButton = 0xFF;
    static constexpr u16 kQualifierSecond = 0x2000;
    static constexpr u16 kQualifierFire = 0x4000;
    static constexpr u16 kQualifierRelative = 0x8000;

    // The axis a pair of opposite switches makes: -1 for the first, 1 for the
    // second, and 0 when both are held or neither is.
    static i16 axis(u8 stick, u8 first, u8 second) {
        const bool one = (stick & first) != 0;
        const bool other = (stick & second) != 0;
        if (one == other) {
            return 0;
        }
        return one ? -1 : 1;
    }

    // True when d has moved at least delta away from where it was.
    static bool beyond(i32 d, u16 delta) { return d != 0 && magnitude(d) >= delta; }

    // True when a relative sum has reached the delta, 0 counting as 1.
    static bool due(i32 sum, u16 delta) {
        const i32 need = delta == 0 ? 1 : delta;
        return sum != 0 && magnitude(sum) >= need;
    }

    static i32 magnitude(i32 value) { return value < 0 ? -value : value; }

    static u32 saturating_add(u32 a, u32 b) {
        const u32 sum = a + b;
        return sum < a ? 0xFFFFFFFFu : sum;
    }

    // Reports one of the two buttons when the trigger asks for the way it
    // went. The event carries the position of the stick with it.
    void button(u8 changed, u8 stick, u8 bit, u16 code, i16 x, i16 y) {
        if ((changed & bit) == 0) {
            return;
        }
        const bool down = (stick & bit) != 0;
        if ((trigger_.keys & (down ? 1 : 2)) == 0) {
            return;
        }
        report(down ? code : static_cast<u16>(code | kCodeUp), stick, x, y);
    }

    // Adds an event and takes the position, the sums and the clock as taken,
    // so that the next event counts from here.
    void report(u16 code, u8 stick, i16 x, i16 y) {
        GamePortEvent event;
        event.code = code;
        event.qualifier = 0;
        if ((stick & kStickFire) != 0) {
            event.qualifier |= kQualifierFire;
        }
        if ((stick & kStickFire2) != 0) {
            event.qualifier |= kQualifierSecond;
        }
        if (type_ == kRelativeStick) {
            event.qualifier |= kQualifierRelative;
        }
        event.x = x;
        event.y = y;
        event.frames = elapsed_;
        push(event);
        reported_x_ = x;
        reported_y_ = y;
        sum_x_ = 0;
        sum_y_ = 0;
        elapsed_ = 0;
    }

    void push(const GamePortEvent& event) {
        if (count_ == kEvents) {
            first_ = (first_ + 1) % kEvents;
            --count_;
        }
        events_[(first_ + count_) % kEvents] = event;
        ++count_;
    }

    GamePortTrigger trigger_{};
    u8 type_ = kNone;
    u8 last_ = 0;
    bool sampled_ = false;
    u64 frame_ = 0;
    // Frames since the last event, and the frames of the sample being taken.
    u32 elapsed_ = 0;
    // Where the last event left the stick, and what a held stick has added up.
    i16 reported_x_ = 0;
    i16 reported_y_ = 0;
    i32 sum_x_ = 0;
    i32 sum_y_ = 0;
    GamePortEvent events_[kEvents];
    u32 first_ = 0;
    u32 count_ = 0;
};

}  // namespace hombre