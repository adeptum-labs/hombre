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

// The watch of one processor's timer by the others, and what an NMI sent to
// it shows. A processor whose timer stays silent is asked by NMIs, one at a
// time. One that hangs with interrupts off still runs, so it takes each of
// them at once, and a whole row of them taken so proves the hang. One that
// takes an NMI late did not run in the meantime: firmware held it, or a host
// that emulates the machine, which may block a processor for seconds in one
// access to a device. That is no hang, and the row starts again.
//
// The watched processor beats and takes the NMIs; any other may look.
class HangWatch {
public:
    // A silence this long is asked about, and again at this distance.
    static constexpr u64 kSilentUs = 1000000;
    static constexpr u64 kAskUs = 500000;
    // An NMI taken later than this found the processor held.
    static constexpr u64 kLateUs = 100000;
    // The row that proves a hang, 4 seconds from the last beat at the least.
    // Nothing stops the machine sooner.
    static constexpr u32 kRow = 7;
    static constexpr u64 kHungUs = kSilentUs + (kRow - 1) * kAskUs;

    // The first of a row may have come as a host let the whole machine run
    // again, so its interrupts are told of from the second on.
    static constexpr u32 kTellRow = 2;

    enum class Look {
        Nothing,
        Ask,       // send it an NMI now
        Tell,      // it was found with interrupts off, for the first time
        NoAnswer,  // it did not take the last NMI
    };
    enum class Taken {
        NotOurs,
        Seen,
        Tell,     // the processor alone found its interrupts off
        Stalled,  // held with interrupts on
        Held,     // held, whatever its interrupts
        Hung,
    };

    // When a processor was last found held. Another may wait for it with
    // interrupts off, so no row that began before then counts.
    struct Holds {
        u64 last_us = 0;
    };

    // Whether its timer ever ran; one whose timer never did is not watched.
    bool beats() const { return load(beat_us_) != 0; }

    void beat(u64 now) {
        // 0 stays the mark of a timer that never beat.
        store(beat_us_, now != 0 ? now : 1);
        if (load(row_) != 0 || load(told_)) {
            store(row_, 0u);
            store(told_, false);
            store(rip_, u64{0});
        }
    }

    u64 silent_us(u64 now) const { return since(load(beat_us_), now); }

    // Where an NMI last found it with interrupts off in this silence, 0 for
    // nowhere.
    u64 rip() const { return load(rip_); }

    // answer_us is how long an NMI may stay out before NoAnswer, which does
    // not come before a hang could be proven either.
    Look look(u64 now, u64 answer_us, Holds& holds) {
        if (!beats()) {
            return Look::Nothing;
        }
        u64 asked = load(asked_);
        if ((asked & kOut) != 0) {
            const u64 out_us = since(asked >> 1, now);
            if (out_us >= kLateUs) {
                store(holds.last_us, now);
            }
            return out_us >= answer_us && silent_us(now) >= kHungUs ? Look::NoAnswer
                                                                    : Look::Nothing;
        }
        if (silent_us(now) < kSilentUs) {
            return Look::Nothing;
        }
        if (load(row_) >= kTellRow && !__atomic_exchange_n(&told_, true, __ATOMIC_ACQ_REL)) {
            return Look::Tell;
        }
        if (since(asked >> 1, now) < kAskUs ||
            !__atomic_compare_exchange_n(&asked_, &asked, now << 1 | kOut, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return Look::Nothing;
        }
        return Look::Ask;
    }

    // From the NMI on the watched processor.
    Taken nmi(u64 now, bool interrupts_on, u64 rip, Holds& holds) {
        const u64 asked = __atomic_fetch_and(&asked_, ~kOut, __ATOMIC_ACQ_REL);
        if ((asked & kOut) == 0) {
            return Taken::NotOurs;
        }
        const bool late = since(asked >> 1, now) >= kLateUs;
        if (late) {
            store(holds.last_us, now);
        }
        if (silent_us(now) < kSilentUs) {
            return Taken::Seen;  // it beat again before the NMI came
        }
        if (interrupts_on || late) {
            return interrupts_on ? Taken::Stalled : Taken::Held;
        }
        return extend_row(now, rip, holds) >= kRow ? Taken::Hung : Taken::Seen;
    }

    // From an NMI that comes by itself every so many cycles the processor
    // runs, where no other can ask it. A few that found it silent prove that
    // it ran on.
    Taken own_nmi(u64 now, bool interrupts_on, u64 rip) {
        constexpr u32 kOwnRow = 3;
        const u64 silent = silent_us(now);
        if (silent < kSilentUs) {
            return Taken::Seen;
        }
        if (interrupts_on) {
            return Taken::Stalled;
        }
        const Holds none;
        const u32 row = extend_row(now, rip, none);
        if (row >= kOwnRow && silent >= kHungUs) {
            return Taken::Hung;
        }
        if (row >= kTellRow && !__atomic_exchange_n(&told_, true, __ATOMIC_ACQ_REL)) {
            return Taken::Tell;
        }
        return Taken::Seen;
    }

private:
    template <typename T>
    static T load(const T& from) {
        return __atomic_load_n(&from, __ATOMIC_ACQUIRE);
    }
    template <typename T>
    static void store(T& to, T value) {
        __atomic_store_n(&to, value, __ATOMIC_RELEASE);
    }
    static u64 since(u64 then, u64 now) { return now > then ? now - then : 0; }

    u32 extend_row(u64 now, u64 rip, const Holds& holds) {
        if (row_ == 0 || row_us_ <= load(holds.last_us)) {
            store(row_, 0u);
            row_us_ = now;
        }
        store(rip_, rip);
        store(row_, row_ + 1);
        return row_;
    }

    // Set in asked_ while the NMI is out.
    static constexpr u64 kOut = 1;

    u64 beat_us_ = 0;
    // When it was last sent an NMI, above kOut. One word, so that two that
    // look at once never have two NMIs out: the second would be nobody's.
    u64 asked_ = 0;
    // Its interrupts were told of in this silence.
    bool told_ = false;
    // The NMIs in a row taken at once with interrupts off, and when the first
    // of them came. Only the watched processor counts.
    u32 row_ = 0;
    u64 row_us_ = 0;
    u64 rip_ = 0;
};

}
