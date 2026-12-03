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
#include "mouse_feed.hpp"

#include <deque>
#include <vector>

using namespace hombre;

namespace {

// The interrupt flag of a processor that is never interrupted.
struct NoInterrupts {
    static u64 save() { return 0; }
    static void restore(u64) {}
    static void wait() {}
};

using Feed = MouseFeed<IrqSpinLock<NoInterrupts>>;

// The USB driver's queue of mouse reports.
class Ring {
public:
    void push(u8 buttons, i8 dx, i8 dy, i8 wheel = 0) {
        reports_.push_back({buttons, static_cast<u8>(dx), static_cast<u8>(dy),
                            static_cast<u8>(wheel)});
    }

    bool pop(u8 (&report)[4]) {
        if (reports_.empty()) {
            return false;
        }
        for (u32 i = 0; i < 4; ++i) {
            report[i] = reports_.front()[i];
        }
        reports_.pop_front();
        return true;
    }

    usize size() const { return reports_.size(); }

    auto popper() {
        return [this](u8* report) {
            u8 (&bytes)[4] = *reinterpret_cast<u8 (*)[4]>(report);
            return pop(bytes);
        };
    }

private:
    std::deque<std::vector<u8>> reports_;
};

std::vector<MouseSample> take_all(Feed& feed, Ring& ring) {
    std::vector<MouseSample> out;
    MouseSample samples[8];
    for (u32 count; (count = feed.take(0, ring.popper(), samples, 8)) != 0;) {
        out.insert(out.end(), samples, samples + count);
    }
    return out;
}

// Reports the interrupt and the poll move in turn come out of the poll each
// once, in the order the mouse sent them, buttons and all, as long as the
// poll comes before the feed fills.
void every_report_is_taken_once_and_in_order() {
    Feed feed;
    Ring ring;
    std::vector<MouseSample> sent;
    std::vector<MouseSample> taken;
    u32 seed = 7;
    for (u32 round = 0; round < 200; ++round) {
        seed = seed * 1103515245u + 12345u;
        const u32 reports = seed >> 28;
        for (u32 i = 0; i < reports; ++i) {
            const u8 buttons = static_cast<u8>((seed >> (i % 8)) & 7);
            const i8 dx = static_cast<i8>(sent.size() % 120);
            const i8 dy = static_cast<i8>(-static_cast<i32>(round % 100));
            ring.push(buttons, dx, dy, static_cast<i8>(i % 3) - 1);
            sent.push_back(MouseSample{buttons, dx, dy, static_cast<i8>(static_cast<i32>(i % 3) - 1)});
        }
        // The poll comes before the feed fills, which would add moves up.
        if ((seed & 0x100) != 0 && round % 4 != 3) {
            CHECK(feed.pump_from_interrupt(0, ring.popper()));
        } else {
            MouseSample samples[Feed::kCapacity];
            const u32 count = feed.take(0, ring.popper(), samples, Feed::kCapacity);
            taken.insert(taken.end(), samples, samples + count);
        }
    }
    const std::vector<MouseSample> rest = take_all(feed, ring);
    taken.insert(taken.end(), rest.begin(), rest.end());
    CHECK_EQ(taken.size(), sent.size());
    bool same = taken.size() == sent.size();
    for (usize i = 0; same && i < sent.size(); ++i) {
        same = taken[i].buttons == sent[i].buttons && taken[i].dx == sent[i].dx &&
               taken[i].dy == sent[i].dy && taken[i].wheel == sent[i].wheel;
    }
    CHECK(same);
    CHECK(!feed.waiting());
}

// While the poll holds the feed, as on another processor, the interrupt
// takes nothing and leaves the report for later.
void the_interrupt_leaves_reports_while_the_poll_holds_the_feed() {
    Feed feed;
    Ring ring;
    ring.push(1, 3, 4);
    bool interrupt_took = true;
    Ring late;
    late.push(0, 5, 6);
    MouseSample samples[4];
    const u32 count = feed.take(
        0,
        [&](u8* report) {
            interrupt_took = feed.pump_from_interrupt(1, late.popper());
            return ring.popper()(report);
        },
        samples, 4);
    CHECK(!interrupt_took);
    CHECK_EQ(late.size(), 1u);
    CHECK_EQ(count, 1u);
    CHECK_EQ(samples[0].buttons, 1);
    CHECK(feed.pump_from_interrupt(1, late.popper()));
    CHECK_EQ(late.size(), 0u);
    CHECK(feed.waiting());
    CHECK_EQ(feed.take(0, ring.popper(), samples, 4), 1u);
    CHECK_EQ(samples[0].dx, 5);
}

// The shown pointer is the known one with the samples not yet taken
// applied, clamped as the known one is; without leave to run ahead, as
// while an input handler may change the moves, it is the known one.
void the_shown_pointer_runs_ahead_by_the_samples_waiting() {
    Feed feed;
    Ring ring;
    PointerState known(kPointerGridWidth, kPointerGridHeight, 100, 100);
    feed.follow(0, known, true);
    CHECK_EQ(feed.shown().x, 100);
    ring.push(0, 10, -5);
    ring.push(1, 10, -100);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.shown().x, 100 + 20 * kPointerUnitsPerCount);
    CHECK_EQ(feed.shown().y, 0);

    MouseSample samples[1];
    CHECK_EQ(feed.take(0, ring.popper(), samples, 1), 1u);
    known.apply(samples[0]);
    feed.follow(0, known, true);
    CHECK_EQ(feed.shown().x, 100 + 20 * kPointerUnitsPerCount);
    CHECK_EQ(feed.shown().y, 0);

    feed.follow(0, known, false);
    CHECK_EQ(feed.shown().x, known.x());
    CHECK_EQ(feed.shown().y, known.y());
    ring.push(0, 50, 50);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.shown().x, known.x());
}

// A full feed adds the moves of later reports with the same buttons to its
// last sample, so the shown pointer still follows the mouse, and holds a
// report with other buttons, which is taken after the moves, not lost, and
// the report after it.
void a_full_feed_adds_moves_up_and_holds_a_button_change() {
    Feed feed;
    Ring ring;
    PointerState known(kPointerGridWidth, kPointerGridHeight, 0, 0);
    feed.follow(0, known, true);
    for (u32 i = 0; i < Feed::kCapacity + 10; ++i) {
        ring.push(0, 1, 1);
    }
    ring.push(1, 0, 0);
    ring.push(0, 2, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(feed.shown().x, static_cast<i32>(Feed::kCapacity + 12) * kPointerUnitsPerCount);
    const std::vector<MouseSample> taken = take_all(feed, ring);
    CHECK_EQ(taken.size(), Feed::kCapacity + 2);
    i32 moved = 0;
    for (u32 i = 0; i < Feed::kCapacity; ++i) {
        moved += taken[i].dx;
        CHECK_EQ(taken[i].buttons, 0);
    }
    CHECK_EQ(moved, static_cast<i32>(Feed::kCapacity + 10));
    CHECK_EQ(taken[Feed::kCapacity].buttons, 1);
    CHECK_EQ(taken[Feed::kCapacity + 1].dx, 2);
}

// The buttons of the newest report the feed has decoded, for the hardware
// to show while no poll takes the samples: a click that finds the feed
// full is held, and shows all the same.
void the_newest_buttons_show_while_the_feed_is_full() {
    Feed feed;
    Ring ring;
    CHECK_EQ(feed.buttons(), 0);
    ring.push(1, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 1);
    ring.push(0, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 0);
    for (u32 i = 0; i < Feed::kCapacity + 10; ++i) {
        ring.push(0, 1, 0);
    }
    ring.push(1, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 1);
    take_all(feed, ring);
    CHECK_EQ(feed.buttons(), 1);
}


// While no poll comes, as under a long Forbid, the reports still leave the
// driver's queue, so the buttons the hardware shows follow a press and a
// release however full the feed is. The poll gets the held press, then one
// report with the newest buttons and the moves after it summed.
void the_buttons_follow_a_click_while_no_poll_comes() {
    Feed feed;
    Ring ring;
    for (u32 i = 0; i < Feed::kCapacity; ++i) {
        ring.push(0, 1, 0);
    }
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    ring.push(1, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 1);
    ring.push(1, 3, 0);
    ring.push(0, 0, 0);
    ring.push(0, 2, 1);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(feed.buttons(), 0);
    ring.push(2, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 2);
    ring.push(0, 0, 0);
    CHECK(feed.pump_from_interrupt(0, ring.popper()));
    CHECK_EQ(feed.buttons(), 0);
    const std::vector<MouseSample> taken = take_all(feed, ring);
    CHECK_EQ(taken.size(), Feed::kCapacity + 2);
    CHECK_EQ(taken[Feed::kCapacity].buttons, 1);
    CHECK_EQ(taken[Feed::kCapacity + 1].buttons, 0);
    CHECK_EQ(taken[Feed::kCapacity + 1].dx, 5);
    CHECK_EQ(taken[Feed::kCapacity + 1].dy, 1);

    // With room again, reports go on one by one.
    ring.push(1, 0, 0);
    ring.push(0, 0, 0);
    const std::vector<MouseSample> after = take_all(feed, ring);
    CHECK_EQ(after.size(), 2u);
    CHECK_EQ(after[0].buttons, 1);
    CHECK_EQ(after[1].buttons, 0);
}
}

int main() {
    every_report_is_taken_once_and_in_order();
    the_interrupt_leaves_reports_while_the_poll_holds_the_feed();
    the_shown_pointer_runs_ahead_by_the_samples_waiting();
    a_full_feed_adds_moves_up_and_holds_a_button_change();
    the_newest_buttons_show_while_the_feed_is_full();
    the_buttons_follow_a_click_while_no_poll_comes();
    return check::finish("test_mouse_feed");
}
