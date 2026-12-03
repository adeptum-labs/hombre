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

#include "hid_mouse.hpp"
#include "spin_lock.hpp"
#include "types.hpp"

namespace hombre {

// The mouse reports on their way from the USB driver's queue to the poll
// that hands them to Intuition, and the pointer as the monitor shows it.
//
// Who owns what: the poll owns the pointer as Intuition knows it, its
// position and buttons, and changes it only by the samples it takes from
// the feed, in order, each once. The feed owns the samples not yet taken
// and the shown pointer: the known one with those samples applied. A timer
// interrupt moves reports into the feed between polls, which moves only
// the shown pointer, so that the pointer on the monitor follows the mouse
// whatever the tasks do; buttons, moves and the wheel still reach Intuition
// through the poll alone. While an input handler may change or swallow
// what the mouse does, the shown pointer stays the known one.
//
// The lock is held only to move samples in or out. The interrupt only tries
// it, and leaves the reports in the driver's queue for its next tick when
// the poll holds it.
template <typename Lock = IrqSpinLock<>>
class MouseFeed {
public:
    static constexpr u32 kCapacity = 64;

    struct Position {
        i32 x;
        i32 y;
    };

    // For the interrupt: moves the reports pop gives into the feed. False,
    // taking none, while the poll holds it.
    template <typename Pop>
    bool pump_from_interrupt(u32 cpu, Pop pop) {
        u64 saved = 0;
        if (!lock_.try_lock(cpu, saved)) {
            return false;
        }
        pump(pop);
        lock_.unlock(saved);
        return true;
    }

    // For the poll: moves the reports pop gives into the feed too, then
    // takes up to capacity samples, the oldest first, into out. Returns how
    // many.
    template <typename Pop>
    u32 take(u32 cpu, Pop pop, MouseSample* out, u32 capacity) {
        const u64 saved = lock_.lock(cpu);
        pump(pop);
        u32 count = 0;
        for (; count < capacity && tail_ != head_; ++count) {
            out[count] = queue_[tail_ % kCapacity];
            __atomic_store_n(&tail_, tail_ + 1, __ATOMIC_RELEASE);
        }
        pump(pop);
        lock_.unlock(saved);
        return count;
    }

    // For the poll, once it has applied what it took or the pointer changed
    // otherwise: the pointer as Intuition knows it, and whether the shown
    // pointer may run ahead of it by the samples not yet taken.
    void follow(u32 cpu, const PointerState& known, bool ahead) {
        const u64 saved = lock_.lock(cpu);
        ahead_ = ahead;
        shown_ = known;
        for (u32 i = tail_; ahead && i != head_; ++i) {
            shown_.apply(queue_[i % kCapacity]);
        }
        if (ahead && held_) {
            shown_.apply(held_sample_);
        }
        publish();
        lock_.unlock(saved);
    }

    // Where the pointer shows, on the known pointer's grid. Any processor may
    // ask at any time.
    Position shown() const {
        const u64 packed = __atomic_load_n(&packed_, __ATOMIC_ACQUIRE);
        return Position{static_cast<i32>(static_cast<u32>(packed)),
                        static_cast<i32>(static_cast<u32>(packed >> 32))};
    }

    // The buttons of the newest report taken from the driver, which may not
    // have reached the poll yet. Any processor may ask at any time.
    u8 buttons() const { return __atomic_load_n(&buttons_, __ATOMIC_RELAXED); }

    // Whether samples wait for the poll.
    bool waiting() const {
        return __atomic_load_n(&head_, __ATOMIC_ACQUIRE) !=
                   __atomic_load_n(&tail_, __ATOMIC_ACQUIRE) ||
               __atomic_load_n(&held_, __ATOMIC_ACQUIRE);
    }

private:
    // Takes the reports from pop while there is room. A report that finds
    // no room is held until there is, and taken before any later one. The
    // reports after it still come off the driver's queue, so that the
    // buttons the hardware shows follow the mouse while no poll comes, as
    // under a long Forbid: they wait as one more report behind the held
    // one, with the newest buttons and the moves summed, so that Intuition
    // still sees the held change and where the mouse went after it.
    template <typename Pop>
    void pump(Pop pop) {
        u8 report[4];
        for (;;) {
            if (held_ && place(held_sample_)) {
                if (tail_held_) {
                    held_sample_ = tail_sample_;
                    tail_held_ = false;
                    continue;
                }
                __atomic_store_n(&held_, false, __ATOMIC_RELEASE);
            }
            if (!pop(report)) {
                break;
            }
            MouseSample sample{};
            if (!decode_mouse_report(report, sizeof report, sample)) {
                continue;
            }
            __atomic_store_n(&buttons_, sample.buttons, __ATOMIC_RELAXED);
            if (ahead_) {
                shown_.apply(sample);
            }
            if (!held_) {
                held_sample_ = sample;
                __atomic_store_n(&held_, true, __ATOMIC_RELEASE);
            } else if (!tail_held_) {
                tail_sample_ = sample;
                tail_held_ = true;
            } else {
                fold(tail_sample_, sample);
            }
        }
        publish();
    }

    // Adds sample to into: the moves and the wheel summed as far as they
    // fit, the buttons sample's.
    static void fold(MouseSample& into, const MouseSample& sample) {
        const auto clamp = [](i32 value, i32 low, i32 high) {
            return value < low ? low : (value > high ? high : value);
        };
        into.buttons = sample.buttons;
        into.dx = clamp(into.dx + sample.dx, -32768, 32767);
        into.dy = clamp(into.dy + sample.dy, -32768, 32767);
        into.wheel = static_cast<i8>(clamp(into.wheel + sample.wheel, -128, 127));
    }

    // Puts sample at the end of the feed. A full feed adds a move to its
    // last sample instead, so that the pointer still follows the mouse when
    // the poll does not come. False when neither can be done.
    bool place(const MouseSample& sample) {
        if (head_ - tail_ < kCapacity) {
            queue_[head_ % kCapacity] = sample;
            __atomic_store_n(&head_, head_ + 1, __ATOMIC_RELEASE);
            return true;
        }
        return merge(sample);
    }

    // Adds sample to the last one in the feed, if it holds the same buttons
    // and the sums fit the sample's fields.
    bool merge(const MouseSample& sample) {
        MouseSample& last = queue_[(head_ - 1) % kCapacity];
        const i32 wheel = last.wheel + sample.wheel;
        if (last.buttons != sample.buttons || wheel < -128 || wheel > 127 ||
            !fits_move(last.dx + sample.dx) || !fits_move(last.dy + sample.dy)) {
            return false;
        }
        last.dx += sample.dx;
        last.dy += sample.dy;
        last.wheel = static_cast<i8>(wheel);
        return true;
    }

    // Moves go on to input.device as 16-bit counts.
    static bool fits_move(i32 count) { return count >= -32768 && count <= 32767; }

    void publish() {
        const u64 packed = static_cast<u32>(shown_.x()) |
                           static_cast<u64>(static_cast<u32>(shown_.y())) << 32;
        __atomic_store_n(&packed_, packed, __ATOMIC_RELEASE);
    }

    Lock lock_;
    MouseSample queue_[kCapacity]{};
    u32 head_ = 0;
    u32 tail_ = 0;
    PointerState shown_{};
    // A report that found the feed full.
    MouseSample held_sample_{};
    bool held_ = false;
    // The reports after the held one, folded into one while the feed is
    // full.
    MouseSample tail_sample_{};
    bool tail_held_ = false;
    bool ahead_ = false;
    u8 buttons_ = 0;
    u64 packed_ = 0;
};

}
