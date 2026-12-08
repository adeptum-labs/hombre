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
#include "tick_pace.hpp"

using namespace hombre;

namespace {

constexpr u32 kPeriod = 100;
constexpr u32 kSlowPeriod = 100 * kPeriod;

// A processor's timer, counting down in periods; a tick goes to pace as soon as
// its period runs out, or waits until interrupts come back on.
struct FakeTimer {
    u32 left() const { return current; }
    void periodic(u32 count) { start(count, true); }
    void once(u32 count) { start(count, false); }
    bool pending() const { return waiting != 0; }

    // Lets so many counts pass, and answers how many ticks they brought.
    u32 pass(u32 counts, TickPace& pace) {
        const u32 before = ticks;
        for (u32 i = 0; i < counts; ++i) {
            if (current == 0 || --current != 0) {
                continue;
            }
            current = repeats ? reload : 0;
            if (interrupts_off) {
                ++waiting;
            } else {
                deliver(pace);
            }
        }
        return ticks - before;
    }

    // Delivers each expiry the processor has not taken yet.
    void take_waiting(TickPace& pace) {
        while (waiting != 0) {
            --waiting;
            deliver(pace);
        }
    }

    u32 reload = kPeriod;
    u32 current = kPeriod;
    bool repeats = true;
    bool interrupts_off = false;
    u32 waiting = 0;
    u32 ticks = 0;
    u32 wakes = 0;

private:
    void deliver(TickPace& pace) {
        if (pace.tick(*this, kPeriod)) {
            ++ticks;
        } else {
            ++wakes;
        }
    }

    void start(u32 count, bool again) {
        CHECK(count != 0);  // a count of 0 stops the timer
        reload = count;
        current = count;
        repeats = again;
    }
};

void normal_ticks_leave_the_timer_alone() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(10 * kPeriod, pace), 10u);
    pace.resume(timer);  // never slowed
    CHECK_EQ(timer.pass(kPeriod - 1, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK(timer.repeats);
}

void a_slowed_timer_ticks_a_slow_period_apart() {
    FakeTimer timer;
    TickPace pace;
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.pass(kSlowPeriod - 1, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK_EQ(timer.pass(9 * kSlowPeriod, pace), 9u);
}

void the_period_under_way_goes_on_afterwards() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.pass(5000, pace), 0u);
    pace.resume(timer);
    CHECK_EQ(timer.pass(69, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    // And periods of the normal length after it.
    CHECK_EQ(timer.pass(kPeriod - 1, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK_EQ(timer.pass(5 * kPeriod, pace), 5u);
}

void slowed_again_before_its_tick_keeps_what_is_left() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    pace.resume(timer);
    CHECK_EQ(timer.pass(20, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.pass(400, pace), 0u);
    pace.resume(timer);
    CHECK_EQ(timer.pass(49, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

// A single period that ran out while interrupts were off reads as 0; its tick is
// on the way, and the next is a whole period later.
void a_period_that_ran_out_is_followed_by_a_whole_one() {
    FakeTimer timer;
    TickPace pace;
    timer.once(1);
    timer.current = 0;
    pace.slow(timer, kPeriod, kSlowPeriod);
    pace.tick(timer, kPeriod);  // the tick on the way, taken while slow
    CHECK_EQ(timer.reload, kSlowPeriod);
    pace.resume(timer);
    CHECK_EQ(timer.pass(kPeriod - 1, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

// However short the stretches between slow ones, the normal ticks come once for
// each period spent in them.
void short_stretches_are_counted_in_full() {
    FakeTimer timer;
    TickPace pace;
    u32 ticks = 0;
    for (u32 i = 0; i < 1000; ++i) {
        ticks += timer.pass(7, pace);
        pace.slow(timer, kPeriod, kSlowPeriod);
        timer.pass(50, pace);
        pace.resume(timer);
    }
    CHECK_EQ(ticks, 70u);
}

void slowed_tells_whether_ticks_come_slow() {
    FakeTimer timer;
    TickPace pace;
    CHECK(!pace.slowed());
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK(pace.slowed());
    pace.resume(timer);
    CHECK(!pace.slowed());
}

void slowing_or_resuming_twice_changes_nothing() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.pass(10, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.current, kSlowPeriod - 10);
    pace.resume(timer);
    CHECK_EQ(timer.pass(10, pace), 0u);
    pace.resume(timer);
    CHECK_EQ(timer.pass(59, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

void a_wake_comes_early_and_the_tick_on_time() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK(!timer.repeats);
    CHECK_EQ(timer.current, 20u);
    CHECK_EQ(timer.pass(19, pace), 0u);
    CHECK_EQ(timer.wakes, 0u);
    CHECK_EQ(timer.pass(1, pace), 0u);
    CHECK_EQ(timer.wakes, 1u);
    CHECK_EQ(timer.pass(49, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK_EQ(timer.pass(99, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK(timer.repeats);
}

void a_wake_after_the_tick_changes_nothing() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK(pace.wake_in(timer, 70));
    CHECK(pace.wake_in(timer, 200));
    CHECK(timer.repeats);
    CHECK_EQ(timer.current, 70u);
    CHECK_EQ(timer.pass(70, pace), 1u);
    CHECK_EQ(timer.wakes, 0u);
}

void an_earlier_wake_replaces_a_later_one() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(10, pace), 0u);
    CHECK(pace.wake_in(timer, 50));
    CHECK_EQ(timer.pass(10, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK_EQ(timer.current, 20u);
    CHECK_EQ(timer.pass(20, pace), 0u);
    CHECK_EQ(timer.wakes, 1u);
    CHECK_EQ(timer.pass(59, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

void a_later_wake_leaves_an_earlier_one() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(10, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK(pace.wake_in(timer, 60));
    CHECK_EQ(timer.current, 20u);
    CHECK_EQ(timer.pass(20, pace), 0u);
    CHECK_EQ(timer.wakes, 1u);
    CHECK_EQ(timer.pass(70, pace), 1u);
}

void a_wake_off_puts_the_tick_back() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK_EQ(timer.pass(5, pace), 0u);
    pace.wake_off(timer);
    CHECK(!timer.repeats);
    CHECK_EQ(timer.current, 65u);
    CHECK_EQ(timer.pass(64, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
    CHECK_EQ(timer.wakes, 0u);
    CHECK(timer.repeats);
}

void a_pending_tick_is_not_taken_for_a_wake() {
    FakeTimer timer;
    TickPace pace;
    timer.interrupts_off = true;
    CHECK_EQ(timer.pass(100, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK(timer.repeats);
    CHECK_EQ(timer.current, 100u);
    timer.interrupts_off = false;
    timer.take_waiting(pace);
    CHECK_EQ(timer.ticks, 1u);
    CHECK_EQ(timer.wakes, 0u);
}

// A timer whose period ends between the look for a pending interrupt and the
// read of what is left.
struct WrappingTimer {
    u32 left() const {
        wrapped = true;
        return kPeriod;
    }
    bool pending() const { return wrapped; }
    void periodic(u32) { ++starts; }
    void once(u32) { ++starts; }

    mutable bool wrapped = false;
    u32 starts = 0;
};

void a_tick_that_fires_while_a_wake_is_set_up_stays_a_tick() {
    WrappingTimer timer;
    TickPace pace;
    CHECK(pace.wake_in(timer, 20));
    CHECK_EQ(timer.starts, 0u);
    CHECK(pace.tick(timer, kPeriod));
}

void no_wake_while_slow() {
    FakeTimer timer;
    TickPace pace;
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK(!pace.wake_in(timer, 20));
    CHECK_EQ(timer.reload, kSlowPeriod);
}

void slowing_with_a_wake_armed_keeps_the_tick() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    CHECK_EQ(timer.pass(10, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    CHECK_EQ(timer.pass(5000, pace), 0u);
    pace.resume(timer);
    CHECK_EQ(timer.pass(59, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

void slowing_as_a_wake_fires_owes_it() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK(pace.wake_in(timer, 20));
    timer.interrupts_off = true;
    CHECK_EQ(timer.pass(20, pace), 0u);
    pace.slow(timer, kPeriod, kSlowPeriod);
    timer.interrupts_off = false;
    timer.take_waiting(pace);
    CHECK_EQ(timer.ticks, 0u);
    CHECK_EQ(timer.wakes, 1u);
    pace.resume(timer);
    CHECK_EQ(timer.pass(49, pace), 0u);
    CHECK_EQ(timer.pass(1, pace), 1u);
}

void to_tick_counts_through_a_wake() {
    FakeTimer timer;
    TickPace pace;
    CHECK_EQ(timer.pass(30, pace), 0u);
    CHECK_EQ(pace.to_tick(timer), 70u);
    CHECK(pace.wake_in(timer, 20));
    CHECK_EQ(pace.to_tick(timer), 70u);
    CHECK_EQ(timer.pass(10, pace), 0u);
    CHECK_EQ(pace.to_tick(timer), 60u);
}

void wakes_never_change_the_count_of_ticks() {
    FakeTimer timer;
    TickPace pace;
    u32 ticks = 0;
    u32 total = 0;
    for (u32 i = 0; i < 1000; ++i) {
        ticks += timer.pass(13, pace);
        total += 13;
        CHECK(pace.wake_in(timer, 1 + i % 50));
        const u32 counts = i % 3 == 0 ? 60 : 1;
        ticks += timer.pass(counts, pace);
        total += counts;
        pace.wake_off(timer);
    }
    ticks += timer.pass(200, pace);
    total += 200;
    CHECK_EQ(ticks, total / kPeriod);
}

}  // namespace

int main() {
    normal_ticks_leave_the_timer_alone();
    a_slowed_timer_ticks_a_slow_period_apart();
    the_period_under_way_goes_on_afterwards();
    slowed_again_before_its_tick_keeps_what_is_left();
    a_period_that_ran_out_is_followed_by_a_whole_one();
    short_stretches_are_counted_in_full();
    slowed_tells_whether_ticks_come_slow();
    slowing_or_resuming_twice_changes_nothing();
    a_wake_comes_early_and_the_tick_on_time();
    a_wake_after_the_tick_changes_nothing();
    an_earlier_wake_replaces_a_later_one();
    a_later_wake_leaves_an_earlier_one();
    a_wake_off_puts_the_tick_back();
    a_pending_tick_is_not_taken_for_a_wake();
    a_tick_that_fires_while_a_wake_is_set_up_stays_a_tick();
    no_wake_while_slow();
    slowing_with_a_wake_armed_keeps_the_tick();
    slowing_as_a_wake_fires_owes_it();
    to_tick_counts_through_a_wake();
    wakes_never_change_the_count_of_ticks();
    return check::finish("test_tick_pace");
}
