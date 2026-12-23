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
#include "key_repeat.hpp"

using namespace hombre;

namespace {

constexpr u8 kUsageA = 0x04;
constexpr u8 kUsageB = 0x05;
constexpr u8 kLShiftBit = 0x02;
constexpr u64 kThreshold = 500000;
constexpr u64 kPeriod = 40000;

void feed(KeyRepeat& repeat, u64 now, u8 modifiers, u8 k0 = 0, u8 k1 = 0) {
    const u8 report[KeyRepeat::kReportBytes] = {modifiers, 0, k0, k1};
    repeat.feed(report, now);
}

u8 due(KeyRepeat& repeat, u64 now) { return repeat.due(now, kThreshold, kPeriod); }

void a_held_key_repeats_after_the_threshold() {
    KeyRepeat repeat;
    CHECK_EQ(due(repeat, 5000000), 0);
    feed(repeat, 1000, 0, kUsageA);
    CHECK_EQ(due(repeat, 1000 + kThreshold - 1), 0);
    CHECK_EQ(due(repeat, 1000 + kThreshold), kUsageA);
    CHECK_EQ(due(repeat, 1000 + kThreshold + kPeriod - 1), 0);
    CHECK_EQ(due(repeat, 1000 + kThreshold + kPeriod), kUsageA);
    feed(repeat, 600000, 0);
    CHECK_EQ(due(repeat, 9000000), 0);
}

void the_key_pressed_last_repeats() {
    KeyRepeat repeat;
    feed(repeat, 0, 0, kUsageA);
    CHECK_EQ(due(repeat, kThreshold), kUsageA);
    feed(repeat, kThreshold, 0, kUsageA, kUsageB);
    CHECK_EQ(due(repeat, kThreshold + kPeriod), 0);
    CHECK_EQ(due(repeat, 2 * kThreshold), kUsageB);
    // Letting the first go leaves the second; the first does not come back.
    feed(repeat, 2 * kThreshold, 0, kUsageB);
    CHECK_EQ(due(repeat, 2 * kThreshold + kPeriod), kUsageB);
    feed(repeat, 2 * kThreshold + kPeriod, 0, kUsageA, kUsageB);
    feed(repeat, 2 * kThreshold + kPeriod, 0, kUsageB);
    CHECK_EQ(due(repeat, 9000000), 0);
}

void modifiers_do_not_repeat_or_end_a_repeat() {
    KeyRepeat repeat;
    feed(repeat, 0, kLShiftBit, kUsageCapsLock);
    CHECK_EQ(due(repeat, 9000000), 0);
    feed(repeat, 9000000, 0, kUsageA);
    CHECK_EQ(due(repeat, 9000000 + kThreshold), kUsageA);
    feed(repeat, 9000000 + kThreshold, kLShiftBit, kUsageA);
    CHECK_EQ(due(repeat, 9000000 + kThreshold + kPeriod), kUsageA);
    CHECK_EQ(repeat.modifiers(), kLShiftBit);
}

void a_late_question_gives_one_repeat() {
    KeyRepeat repeat;
    feed(repeat, 0, 0, kUsageA);
    CHECK_EQ(due(repeat, 7000000), kUsageA);
    CHECK_EQ(due(repeat, 7000001), 0);
    CHECK_EQ(due(repeat, 7000000 + kPeriod), kUsageA);
}

void a_stopped_key_waits_for_a_new_press() {
    KeyRepeat repeat;
    feed(repeat, 0, 0, kUsageA);
    repeat.stop();
    CHECK_EQ(due(repeat, 9000000), 0);
    feed(repeat, 9000000, kLShiftBit, kUsageA);  // still the same press
    CHECK_EQ(due(repeat, 18000000), 0);
    feed(repeat, 18000000, 0);
    feed(repeat, 18000000, 0, kUsageA);
    CHECK_EQ(due(repeat, 18000000 + kThreshold), kUsageA);
}

void a_rollover_report_changes_nothing() {
    KeyRepeat repeat;
    feed(repeat, 0, 0, kUsageA);
    const u8 rollover[KeyRepeat::kReportBytes] = {0, 0, 1, 1, 1, 1, 1, 1};
    repeat.feed(rollover, 1000);
    CHECK_EQ(due(repeat, kThreshold), kUsageA);
}

void a_period_of_nothing_is_kept_to_the_shortest() {
    KeyRepeat repeat;
    feed(repeat, 0, 0, kUsageA);
    CHECK_EQ(repeat.due(0, 0, 0), kUsageA);
    CHECK_EQ(repeat.due(KeyRepeat::kShortestPeriodUs - 1, 0, 0), 0);
    CHECK_EQ(repeat.due(KeyRepeat::kShortestPeriodUs, 0, 0), kUsageA);
}

}

int main() {
    a_held_key_repeats_after_the_threshold();
    the_key_pressed_last_repeats();
    modifiers_do_not_repeat_or_end_a_repeat();
    a_late_question_gives_one_repeat();
    a_stopped_key_waits_for_a_new_press();
    a_rollover_report_changes_nothing();
    a_period_of_nothing_is_kept_to_the_shortest();
    return check::finish("test_key_repeat");
}
