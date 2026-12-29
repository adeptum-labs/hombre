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

#include "check.hpp"
#include "hang_watch.hpp"

using namespace hombre;

namespace {

using Look = HangWatch::Look;
using Taken = HangWatch::Taken;

constexpr u64 kMs = 1000;
constexpr u64 kStart = 5000 * kMs;
constexpr u64 kRip = 0xffffffff80100123;
constexpr u64 kAnswerUs = 20000 * kMs;
constexpr u64 kTickUs = 10 * kMs;

// One watched processor and the tick of another that looks at it.
struct Rig {
    Rig() { watch.beat(kStart); }

    Look look() {
        const Look seen = watch.look(now, answer_us, holds);
        asked += seen == Look::Ask ? 1 : 0;
        told += seen == Look::Tell ? 1 : 0;
        no_answer |= seen == Look::NoAnswer;
        return seen;
    }

    Taken take(bool interrupts_on = false) { return watch.nmi(now, interrupts_on, kRip, holds); }

    // Ticks until the watched processor hangs or for_us are over. It runs, so
    // it takes each NMI at once.
    bool hangs_within(u64 for_us) {
        for (const u64 end = now + for_us; now < end; now += kTickUs) {
            if (look() == Look::Ask && take() == Taken::Hung) {
                return true;
            }
        }
        return false;
    }

    // Ticks while the watched processor does not run at all.
    void hold(u64 for_us) {
        for (const u64 end = now + for_us; now < end; now += kTickUs) {
            look();
        }
    }

    HangWatch watch;
    HangWatch::Holds holds;
    u64 now = kStart;
    u64 answer_us = kAnswerUs;
    u32 asked = 0;
    u32 told = 0;
    bool no_answer = false;
};

void a_processor_whose_timer_never_ran_is_not_watched() {
    HangWatch watch;
    HangWatch::Holds holds;
    CHECK(watch.look(kStart, kAnswerUs, holds) == Look::Nothing);
}

void a_processor_that_beats_is_not_asked() {
    Rig rig;
    for (u32 i = 0; i < 1000; ++i, rig.now += kTickUs) {
        rig.watch.beat(rig.now);
        CHECK(rig.look() == Look::Nothing);
    }
}

void one_that_runs_with_interrupts_off_hangs_after_four_seconds() {
    Rig rig;
    CHECK(rig.hangs_within(6000 * kMs));
    CHECK(rig.watch.silent_us(rig.now) >= 4000 * kMs);
    CHECK(rig.watch.silent_us(rig.now) <= 4500 * kMs);
    CHECK_EQ(rig.told, 1u);
    CHECK_EQ(rig.watch.rip(), kRip);
    rig.watch.beat(rig.now);
    CHECK_EQ(rig.watch.rip(), 0u);
}

// The write of one character blocks in the host.
void one_held_in_a_device_access_does_not_hang() {
    Rig rig;
    rig.hold(4600 * kMs);
    CHECK_EQ(rig.asked, 1u);
    CHECK(!rig.no_answer);
    CHECK(rig.take() == Taken::Held);
    rig.watch.beat(rig.now);
    CHECK(!rig.hangs_within(900 * kMs));
}

// Several characters block one after the other, all with interrupts off.
void one_held_again_and_again_does_not_hang() {
    Rig rig;
    for (u32 i = 0; i < 20; ++i) {
        rig.hold(1300 * kMs);
        const Taken taken = rig.take();
        CHECK(taken == Taken::Held || taken == Taken::NotOurs);
    }
    CHECK(!rig.no_answer);
}

void one_that_hangs_after_it_was_held_is_found() {
    Rig rig;
    rig.hold(4600 * kMs);
    CHECK(rig.take() == Taken::Held);
    CHECK(rig.hangs_within(6000 * kMs));
}

void one_that_never_takes_the_nmi_gives_no_answer() {
    Rig rig;
    rig.hold(20900 * kMs);
    CHECK(!rig.no_answer);
    rig.hold(200 * kMs);
    CHECK(rig.no_answer);
}

// Firmware or a device that does not answer a read may hold a processor of a
// real machine for a while: that stops the machine no sooner than a hang.
void one_that_takes_no_nmi_is_given_four_seconds() {
    Rig metal;
    metal.answer_us = 500 * kMs;
    metal.hold(3900 * kMs);
    CHECK(!metal.no_answer);
    metal.hold(700 * kMs);
    CHECK(metal.no_answer);
}

// Another processor spins with interrupts off for a lock of the held one.
void one_that_waits_for_a_held_one_does_not_hang() {
    Rig rig;
    HangWatch held;
    held.beat(kStart);
    bool hung = false;
    const u64 end = kStart + 9000 * kMs;
    for (; rig.now < end; rig.now += kTickUs) {
        (void)held.look(rig.now, kAnswerUs, rig.holds);
        hung |= rig.look() == Look::Ask && rig.take() == Taken::Hung;
    }
    CHECK(!hung);
    // The held one runs again but keeps the lock: now it is a hang.
    CHECK(held.nmi(rig.now, false, kRip, rig.holds) == Taken::Held);
    held.beat(rig.now);
    CHECK(rig.hangs_within(6000 * kMs));
}

void one_held_with_interrupts_on_is_told_apart() {
    Rig rig;
    rig.hold(1000 * kMs + kTickUs);
    CHECK(rig.take(true) == Taken::Stalled);
}

// The whole machine stood still: the NMI comes at once, the beat is old.
void a_machine_that_stood_still_does_not_hang() {
    Rig rig;
    rig.now += 60000 * kMs;
    CHECK(rig.look() == Look::Ask);
    CHECK(rig.take() == Taken::Seen);
    CHECK(rig.look() == Look::Nothing);  // it is about to beat
    rig.watch.beat(rig.now);
    CHECK(rig.look() == Look::Nothing);
}

void an_nmi_of_another_source_is_left_alone() {
    Rig rig;
    CHECK(rig.take() == Taken::NotOurs);
}

void one_alone_is_watched_by_the_cycles_it_runs() {
    Rig rig;
    rig.now += 4600 * kMs;  // held, and the count of cycles stood still
    CHECK(rig.watch.own_nmi(rig.now, false, kRip) == Taken::Seen);
    rig.watch.beat(rig.now);
    bool hung = false;
    u32 told = 0;
    const u64 from = rig.now;
    while (!hung && rig.now < from + 10000 * kMs) {
        rig.now += 700 * kMs;
        const Taken taken = rig.watch.own_nmi(rig.now, false, kRip);
        told += taken == Taken::Tell ? 1 : 0;
        hung = taken == Taken::Hung;
    }
    CHECK(hung);
    CHECK_EQ(told, 1u);
    CHECK(rig.now - from >= 4000 * kMs);
    CHECK(rig.now - from <= 5000 * kMs);
}

}

int main() {
    a_processor_whose_timer_never_ran_is_not_watched();
    a_processor_that_beats_is_not_asked();
    one_that_runs_with_interrupts_off_hangs_after_four_seconds();
    one_held_in_a_device_access_does_not_hang();
    one_held_again_and_again_does_not_hang();
    one_that_hangs_after_it_was_held_is_found();
    one_that_never_takes_the_nmi_gives_no_answer();
    one_that_takes_no_nmi_is_given_four_seconds();
    one_that_waits_for_a_held_one_does_not_hang();
    one_held_with_interrupts_on_is_told_apart();
    a_machine_that_stood_still_does_not_hang();
    an_nmi_of_another_source_is_left_alone();
    one_alone_is_watched_by_the_cycles_it_runs();
    return check::finish("test_hang_watch");
}
