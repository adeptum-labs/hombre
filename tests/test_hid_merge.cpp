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
#include "hid_merge.hpp"

using namespace hombre;

namespace {

void expect_bytes(const u8* got, const u8* want, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        CHECK_EQ(got[i], want[i]);
    }
}

void one_source_passes_through() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 report[8] = {0x02, 0x7F, 0x04, 0x05, 0, 0, 0, 0};
    const u8 expected[8] = {0x02, 0, 0x04, 0x05, 0, 0, 0, 0};
    merge.update(1, report, out);
    expect_bytes(out, expected, 8);
}

void two_sources_hold_keys_together() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 a_down[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 b_down[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    const u8 both[8] = {0, 0, 0x04, 0x05, 0, 0, 0, 0};
    merge.update(1, a_down, out);
    merge.update(2, b_down, out);
    expect_bytes(out, both, 8);

    const u8 a_up[8] = {};
    const u8 only_b[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    merge.update(1, a_up, out);
    expect_bytes(out, only_b, 8);
}

void modifiers_are_ored() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 left_shift[8] = {0x02, 0, 0, 0, 0, 0, 0, 0};
    const u8 left_ctrl[8] = {0x10, 0, 0, 0, 0, 0, 0, 0};
    merge.update(1, left_shift, out);
    merge.update(2, left_ctrl, out);
    CHECK_EQ(out[0], 0x12);
    CHECK_EQ(out[1], 0);
}

void a_key_held_twice_shows_once() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 a[8] = {0, 0, 0x04, 0x08, 0, 0, 0, 0};
    const u8 b[8] = {0, 0, 0x08, 0x09, 0, 0, 0, 0};
    const u8 expected[8] = {0, 0, 0x04, 0x08, 0x09, 0, 0, 0};
    merge.update(1, a, out);
    merge.update(2, b, out);
    expect_bytes(out, expected, 8);
}

void seven_keys_roll_over() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 six[8] = {0, 0, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    const u8 seventh[8] = {0, 0, 0x0A, 0, 0, 0, 0, 0};
    const u8 rollover[8] = {0, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    merge.update(1, six, out);
    CHECK_EQ(out[2], 0x04);
    merge.update(2, seventh, out);
    expect_bytes(out, rollover, 8);
}

void a_rollover_report_keeps_the_state() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 held[8] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 rollover[8] = {0x10, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    merge.update(1, held, out);
    merge.update(1, rollover, out);
    expect_bytes(out, held, 8);
}

void forget_releases_a_source() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 a[8] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 b[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    const u8 only_b[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    merge.update(1, a, out);
    merge.update(2, b, out);
    merge.forget(1, out);
    expect_bytes(out, only_b, 8);
}

void mouse_buttons_are_ored_and_motion_passes() {
    hid::MouseMerge merge;
    u8 out[4] = {};
    const u8 button[4] = {1, 0, 0, 0};
    const u8 move[4] = {0, 5, 0, 0};
    const u8 expected[4] = {1, 5, 0, 0};
    merge.update(1, button, out);
    expect_bytes(out, button, 4);
    merge.update(2, move, out);
    expect_bytes(out, expected, 4);
}

void mouse_forget_releases_buttons() {
    hid::MouseMerge merge;
    u8 out[4] = {};
    const u8 left[4] = {1, 0, 0, 0};
    const u8 right_move[4] = {2, 5, 0, 0};
    const u8 both_move[4] = {3, 5, 0, 0};
    const u8 right_only[4] = {2, 0, 0, 0};
    const u8 none[4] = {};
    merge.update(1, left, out);
    merge.update(2, right_move, out);
    expect_bytes(out, both_move, 4);
    merge.forget(1, out);
    expect_bytes(out, right_only, 4);
    merge.forget(2, out);
    expect_bytes(out, none, 4);
}

void out_of_range_source_is_ignored() {
    hid::KeyboardMerge keys;
    u8 key_out[8] = {};
    const u8 key4[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 ignored_key[8] = {0x02, 0, 0x06, 0, 0, 0, 0, 0};
    keys.update(1, key4, key_out);
    keys.update(hid::kMergeSources, ignored_key, key_out);
    expect_bytes(key_out, key4, 8);

    hid::MouseMerge mice;
    u8 mouse_out[4] = {};
    const u8 button[4] = {1, 0, 0, 0};
    const u8 ignored_mouse[4] = {4, 5, 0, 0};
    mice.update(1, button, mouse_out);
    mice.update(hid::kMergeSources, ignored_mouse, mouse_out);
    expect_bytes(mouse_out, button, 4);
}

void link_source_is_its_own() {
    CHECK(hid::kLinkSource != hid::kPs2Source);
    CHECK(hid::kLinkSource < hid::kMergeSources);
}

void holds_tells_whether_a_source_has_keys_or_buttons() {
    hid::KeyboardMerge keys;
    u8 key_out[8] = {};
    const u8 key4[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 left_shift[8] = {0x02, 0, 0, 0, 0, 0, 0, 0};
    CHECK(!keys.holds(hid::kLinkSource));
    keys.update(hid::kLinkSource, key4, key_out);
    CHECK(keys.holds(hid::kLinkSource));
    keys.forget(hid::kLinkSource, key_out);
    CHECK(!keys.holds(hid::kLinkSource));
    keys.update(hid::kLinkSource, left_shift, key_out);
    CHECK(keys.holds(hid::kLinkSource));
    CHECK(!keys.holds(hid::kMergeSources));

    hid::MouseMerge mice;
    u8 mouse_out[4] = {};
    const u8 move[4] = {0, 5, 0, 0};
    const u8 left[4] = {1, 0, 0, 0};
    CHECK(!mice.holds(hid::kLinkSource));
    mice.update(hid::kLinkSource, move, mouse_out);
    CHECK(!mice.holds(hid::kLinkSource));
    mice.update(hid::kLinkSource, left, mouse_out);
    CHECK(mice.holds(hid::kLinkSource));
    CHECK(!mice.holds(hid::kMergeSources));
}

void forgetting_a_copy_leaves_the_keyboard_merge() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    const u8 link[8] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 other[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    const u8 both[8] = {0x02, 0, 0x05, 0x04, 0, 0, 0, 0};
    const u8 other_only[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    merge.update(hid::kLinkSource, link, out);
    merge.update(1, other, out);
    expect_bytes(out, both, 8);

    hid::KeyboardMerge copy = merge;
    u8 released[8] = {};
    copy.forget(hid::kLinkSource, released);
    expect_bytes(released, other_only, 8);
    CHECK(!copy.holds(hid::kLinkSource));
    CHECK(merge.holds(hid::kLinkSource));

    u8 unchanged[8] = {};
    merge.forget(hid::kMergeSources, unchanged);
    expect_bytes(unchanged, both, 8);
}

void forgetting_a_copy_leaves_the_mouse_merge() {
    hid::MouseMerge merge;
    u8 out[4] = {};
    const u8 link[4] = {1, 0, 0, 0};
    const u8 other[4] = {2, 0, 0, 0};
    const u8 both[4] = {3, 0, 0, 0};
    const u8 other_only[4] = {2, 0, 0, 0};
    merge.update(hid::kLinkSource, link, out);
    merge.update(1, other, out);
    expect_bytes(out, both, 4);

    hid::MouseMerge copy = merge;
    u8 released[4] = {};
    copy.forget(hid::kLinkSource, released);
    expect_bytes(released, other_only, 4);
    CHECK(!copy.holds(hid::kLinkSource));
    CHECK(merge.holds(hid::kLinkSource));

    u8 unchanged[4] = {};
    merge.forget(hid::kMergeSources, unchanged);
    expect_bytes(unchanged, both, 4);
}

// What the sources hold together can be read without a new report.
void what_is_held_can_be_asked_for() {
    hid::KeyboardMerge merge;
    u8 out[8] = {};
    u8 held[8] = {};
    const u8 a_down[8] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    const u8 b_down[8] = {0, 0, 0x05, 0, 0, 0, 0, 0};
    merge.update(1, a_down, out);
    merge.update(2, b_down, out);
    merge.held(held);
    expect_bytes(held, out, 8);
    merge.forget(1, out);
    merge.held(held);
    expect_bytes(held, b_down, 8);
}

}

int main() {
    one_source_passes_through();
    two_sources_hold_keys_together();
    modifiers_are_ored();
    a_key_held_twice_shows_once();
    seven_keys_roll_over();
    a_rollover_report_keeps_the_state();
    forget_releases_a_source();
    mouse_buttons_are_ored_and_motion_passes();
    mouse_forget_releases_buttons();
    out_of_range_source_is_ignored();
    link_source_is_its_own();
    holds_tells_whether_a_source_has_keys_or_buttons();
    forgetting_a_copy_leaves_the_keyboard_merge();
    forgetting_a_copy_leaves_the_mouse_merge();
    what_is_held_can_be_asked_for();
    return check::finish("test_hid_merge");
}
