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
#include "libs/gameport_device/gameport_port.hpp"
#include "stick_bits.hpp"

using namespace hombre;

namespace {

// Takes the event that waits, or fails when none does.
GamePortEvent take_one(GamePort& port) {
    GamePortEvent event{};
    CHECK(port.take(event));
    return event;
}

void no_event(GamePort& port) {
    GamePortEvent event{};
    CHECK(!port.take(event));
}

void an_absolute_stick_reports_each_change() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 10);
    no_event(port);

    port.sample(kStickLeft, 12);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0xFF);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(event.y, 0);
    CHECK_EQ(event.qualifier, 0);
    CHECK_EQ(event.frames, 2u);
    no_event(port);

    port.sample(kStickLeft, 13);
    no_event(port);

    port.sample(kStickLeft | kStickUp, 14);
    event = take_one(port);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(event.y, -1);
    no_event(port);

    port.sample(0, 20);
    event = take_one(port);
    CHECK_EQ(event.x, 0);
    CHECK_EQ(event.y, 0);
    CHECK_EQ(event.frames, 6u);
    no_event(port);
}

void a_relative_stick_repeats() {
    GamePort port;
    port.set_type(GamePort::kRelativeStick, 0);
    GamePortTrigger trigger{};
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 1);
    no_event(port);

    port.sample(kStickRight, 2);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);

    port.sample(kStickRight, 3);
    event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);

    port.sample(0, 4);
    no_event(port);

    // Five frames held make one event, on the fifth.
    port.set_type(GamePort::kRelativeStick, 0);
    trigger.x_delta = 5;
    trigger.y_delta = 5;
    port.set_trigger(trigger);
    port.sample(0, 1);
    no_event(port);
    for (u64 frame = 2; frame <= 5; ++frame) {
        port.sample(kStickRight, frame);
        no_event(port);
    }
    port.sample(kStickRight, 6);
    event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);
}

void buttons_follow_the_trigger_keys() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 1;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickFire, 1);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0x68);
    CHECK_EQ(event.qualifier, 0x4000);
    no_event(port);

    port.sample(0, 2);
    no_event(port);

    port.set_type(GamePort::kAbsoluteStick, 0);
    trigger.keys = 2;
    port.set_trigger(trigger);
    port.sample(kStickFire, 1);
    no_event(port);
    port.sample(0, 2);
    event = take_one(port);
    CHECK_EQ(event.code, 0xE8);
    CHECK_EQ(event.qualifier, 0);
    no_event(port);

    port.set_type(GamePort::kAbsoluteStick, 0);
    trigger.keys = 1;
    port.set_trigger(trigger);
    port.sample(kStickFire2, 1);
    event = take_one(port);
    CHECK_EQ(event.code, 0x69);
    CHECK_EQ(event.qualifier, 0x2000);
    no_event(port);
}

void a_button_and_a_move_in_one_frame_are_one_event() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft | kStickFire, 1);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0x68);
    CHECK_EQ(event.x, -1);
    no_event(port);
}

void the_timeout_reports_without_a_change() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.timeout = 10;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 1);
    for (u64 frame = 2; frame <= 10; ++frame) {
        port.sample(0, frame);
        no_event(port);
    }
    port.sample(0, 11);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0xFF);
    CHECK_EQ(event.frames, 10u);
    no_event(port);
}

void a_sample_counts_once_a_frame() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft, 5);
    CHECK_EQ(port.count(), 1u);
    take_one(port);

    port.sample(kStickLeft, 5);
    CHECK_EQ(port.count(), 0u);

    port.sample(kStickRight, 6);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.frames, 1u);
    no_event(port);
}

void other_types_report_nothing() {
    const u8 types[] = {GamePort::kNone, GamePort::kMouse, GamePort::kAllocated};
    for (u8 type : types) {
        GamePort port;
        port.set_type(type, 0);
        GamePortTrigger trigger{};
        trigger.keys = 3;
        trigger.timeout = 1;
        trigger.x_delta = 1;
        trigger.y_delta = 1;
        port.set_trigger(trigger);
        for (u64 frame = 1; frame <= 20; ++frame) {
            port.sample(kStickLeft | kStickFire, frame);
            no_event(port);
        }
        CHECK_EQ(port.count(), 0u);
    }
}

void the_oldest_event_is_dropped() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    for (u64 frame = 1; frame <= 40; ++frame) {
        port.sample(frame % 2 == 1 ? kStickLeft : kStickRight, frame);
    }
    CHECK_EQ(port.count(), 32u);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(port.count(), 31u);
}

void a_new_type_starts_over() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft, 1);
    CHECK_EQ(port.count(), 1u);

    port.set_type(GamePort::kAbsoluteStick, kStickLeft);
    CHECK_EQ(port.count(), 0u);
    port.sample(kStickLeft, 2);
    no_event(port);
}

}  // namespace

int main() {
    an_absolute_stick_reports_each_change();
    a_relative_stick_repeats();
    buttons_follow_the_trigger_keys();
    a_button_and_a_move_in_one_frame_are_one_event();
    the_timeout_reports_without_a_change();
    a_sample_counts_once_a_frame();
    other_types_report_nothing();
    the_oldest_event_is_dropped();
    a_new_type_starts_over();
    return check::finish("test_gameport_device");
}