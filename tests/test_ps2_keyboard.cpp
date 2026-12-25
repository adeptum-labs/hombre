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
#include "hid_keyboard.hpp"
#include "hid_rawkey.hpp"
#include "ps2_keyboard.hpp"

using namespace hombre;

namespace {

struct Keys {
    Ps2KeyDecoder decoder;
    u8 last[8] = {};

    // Feeds the bytes and returns how many reports came out; last is the
    // final one.
    u32 feed(const u8* bytes, usize count) {
        u32 reports = 0;
        for (usize i = 0; i < count; ++i) {
            if (decoder.feed(bytes[i])) {
                decoder.report(last);
                ++reports;
            }
        }
        return reports;
    }
    u32 feed(u8 byte) { return feed(&byte, 1); }
};

void a_letter_goes_down_and_up() {
    Keys k;
    CHECK_EQ(k.feed(0x1E), 1u);
    CHECK_EQ(k.last[0], 0);
    CHECK_EQ(k.last[2], 0x04);
    CHECK_EQ(k.last[3], 0);
    CHECK_EQ(k.feed(0x9E), 1u);
    CHECK_EQ(k.last[2], 0);
}

void the_report_ends_in_the_amiga_key_the_usb_path_gives() {
    Keys k;
    k.feed(0x1E);
    CHECK_EQ(hid_to_amiga(k.last[2]), 0x20);
    RawKeyTracker tracker;
    RawKeyEvent events[RawKeyTracker::kMaxEvents];
    CHECK_EQ(tracker.feed(k.last, events, RawKeyTracker::kMaxEvents), 1u);
    CHECK_EQ(events[0].code, 0x20);
    k.feed(0x9E);
    CHECK_EQ(tracker.feed(k.last, events, RawKeyTracker::kMaxEvents), 1u);
    CHECK_EQ(events[0].code, 0x20 | kAmigaKeyUp);
}

void set_1_codes_give_the_usages_of_their_keys() {
    struct Row {
        u8 code;
        u8 usage;
    };
    static constexpr Row rows[] = {
        {0x01, 0x29}, {0x02, 0x1E}, {0x0B, 0x27}, {0x0C, 0x2D}, {0x0D, 0x2E},
        {0x0E, 0x2A}, {0x0F, 0x2B}, {0x10, 0x14}, {0x19, 0x13}, {0x1A, 0x2F},
        {0x1B, 0x30}, {0x1C, 0x28}, {0x1E, 0x04}, {0x26, 0x0F}, {0x27, 0x33},
        {0x28, 0x34}, {0x29, 0x35}, {0x2B, 0x31}, {0x2C, 0x1D}, {0x32, 0x10},
        {0x33, 0x36}, {0x34, 0x37}, {0x35, 0x38}, {0x37, 0x55}, {0x39, 0x2C},
        {0x3A, 0x39}, {0x3B, 0x3A}, {0x44, 0x43}, {0x45, 0x53}, {0x46, 0x47},
        {0x47, 0x5F}, {0x4A, 0x56}, {0x4E, 0x57}, {0x52, 0x62}, {0x53, 0x63},
        {0x56, 0x64}, {0x57, 0x44}, {0x58, 0x45},
    };
    for (const Row& row : rows) {
        Keys k;
        CHECK_EQ(k.feed(row.code), 1u);
        CHECK_EQ(k.last[2], row.usage);
        CHECK_EQ(k.feed(static_cast<u8>(row.code | 0x80)), 1u);
        CHECK_EQ(k.last[2], 0);
    }
}

void every_letter_matches_its_usb_amiga_key() {
    // The letters of the three rows in set 1 order, with their HID usages.
    static constexpr u8 codes[26] = {
        0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,
    };
    for (u8 i = 0; i < 26; ++i) {
        Keys k;
        k.feed(codes[i]);
        CHECK_EQ(k.last[2], 0x04 + i);
    }
}

void modifiers_set_and_clear_their_bits() {
    Keys k;
    CHECK_EQ(k.feed(0x2A), 1u);
    CHECK_EQ(k.last[0], kModLShift);
    CHECK_EQ(k.feed(0x36), 1u);
    CHECK_EQ(k.last[0], kModLShift | kModRShift);
    CHECK_EQ(k.feed(0x1D), 1u);
    CHECK_EQ(k.last[0], kModLShift | kModRShift | kModLCtrl);
    CHECK_EQ(k.feed(0x38), 1u);
    const u8 rctrl_altgr[] = {0xE0, 0x1D, 0xE0, 0x38, 0xE0, 0x5B, 0xE0, 0x5C};
    CHECK_EQ(k.feed(rctrl_altgr, sizeof rctrl_altgr), 4u);
    CHECK_EQ(k.last[0], 0xFF);
    const u8 release[] = {0xAA, 0xB6, 0x9D, 0xB8, 0xE0, 0x9D, 0xE0, 0xB8, 0xE0, 0xDB, 0xE0, 0xDC};
    CHECK_EQ(k.feed(release, sizeof release), 8u);
    CHECK_EQ(k.last[0], 0);
}

void a_held_modifier_is_not_reported_twice() {
    Keys k;
    CHECK_EQ(k.feed(0x2A), 1u);
    CHECK_EQ(k.feed(0x2A), 0u);
    CHECK_EQ(k.feed(0xAA), 1u);
    CHECK_EQ(k.feed(0xAA), 0u);
}

void shifted_letter_types_a_capital_through_the_usb_decoder() {
    Keys k;
    KeyDecoder typed;
    u8 chars[32];
    k.feed(0x2A);
    CHECK_EQ(typed.feed(k.last, chars, sizeof chars), 0u);
    k.feed(0x1E);
    CHECK_EQ(typed.feed(k.last, chars, sizeof chars), 1u);
    CHECK_EQ(chars[0], 'A');
}

void caps_lock_toggles_through_the_usb_decoder() {
    Keys k;
    KeyDecoder typed;
    u8 chars[32];
    k.feed(0x3A);
    CHECK_EQ(k.last[2], kUsageCapsLock);
    CHECK_EQ(typed.feed(k.last, chars, sizeof chars), 0u);
    k.feed(0xBA);
    typed.feed(k.last, chars, sizeof chars);
    k.feed(0x1E);
    CHECK_EQ(typed.feed(k.last, chars, sizeof chars), 1u);
    CHECK_EQ(chars[0], 'A');
}

void extended_keys_give_their_own_usages() {
    struct Row {
        u8 code;
        u8 usage;
    };
    static constexpr Row rows[] = {
        {0x1C, 0x58}, {0x35, 0x54}, {0x37, 0x46}, {0x46, 0x48}, {0x47, 0x4A},
        {0x48, 0x52}, {0x49, 0x4B}, {0x4B, 0x50}, {0x4D, 0x4F}, {0x4F, 0x4D},
        {0x50, 0x51}, {0x51, 0x4E}, {0x52, 0x49}, {0x53, 0x4C}, {0x5D, 0x65},
    };
    for (const Row& row : rows) {
        Keys k;
        const u8 down[] = {0xE0, row.code};
        const u8 up[] = {0xE0, static_cast<u8>(row.code | 0x80)};
        CHECK_EQ(k.feed(down, 2), 1u);
        CHECK_EQ(k.last[2], row.usage);
        CHECK_EQ(k.feed(up, 2), 1u);
        CHECK_EQ(k.last[2], 0);
    }
}

void an_arrow_types_the_cursor_sequence_through_the_usb_decoder() {
    Keys k;
    KeyDecoder typed;
    u8 chars[32];
    const u8 up[] = {0xE0, 0x48};
    k.feed(up, 2);
    CHECK_EQ(typed.feed(k.last, chars, sizeof chars), 2u);
    CHECK_EQ(chars[0], 0x9B);
    CHECK_EQ(chars[1], 'A');
}

void the_function_keys_reach_their_amiga_keys() {
    for (u8 n = 0; n < 10; ++n) {
        Keys k;
        k.feed(static_cast<u8>(0x3B + n));
        CHECK_EQ(hid_to_amiga(k.last[2]), 0x50 + n);
    }
}

void keypad_enter_differs_from_return() {
    Keys k;
    k.feed(0x1C);
    CHECK_EQ(hid_to_amiga(k.last[2]), 0x44);
    k.feed(0x9C);
    const u8 pad[] = {0xE0, 0x1C};
    k.feed(pad, 2);
    CHECK_EQ(hid_to_amiga(k.last[2]), 0x43);
}

void the_fake_shifts_of_the_cursor_block_change_nothing() {
    Keys k;
    // Num Lock on: Insert comes as E0 2A E0 52, and goes as E0 D2 E0 AA.
    const u8 down[] = {0xE0, 0x2A, 0xE0, 0x52};
    CHECK_EQ(k.feed(down, sizeof down), 1u);
    CHECK_EQ(k.last[0], 0);
    CHECK_EQ(k.last[2], 0x49);
    const u8 up[] = {0xE0, 0xD2, 0xE0, 0xAA};
    CHECK_EQ(k.feed(up, sizeof up), 1u);
    CHECK_EQ(k.last[2], 0);
    const u8 print[] = {0xE0, 0xB6};
    CHECK_EQ(k.feed(print, 2), 0u);
}

void pause_is_one_key_that_comes_and_goes() {
    Keys k;
    const u8 make[] = {0xE1, 0x1D, 0x45};
    CHECK_EQ(k.feed(make, sizeof make), 1u);
    CHECK_EQ(k.last[2], kUsagePause);
    CHECK_EQ(k.last[0], 0);
    const u8 brk[] = {0xE1, 0x9D, 0xC5};
    CHECK_EQ(k.feed(brk, sizeof brk), 1u);
    CHECK_EQ(k.last[2], 0);
    // The sequence leaves the decoder where it was: an A still types.
    CHECK_EQ(k.feed(0x1E), 1u);
    CHECK_EQ(k.last[2], 0x04);
}

void a_broken_pause_sequence_does_not_stick() {
    Keys k;
    const u8 bad[] = {0xE1, 0x12, 0x1E};
    CHECK_EQ(k.feed(bad, sizeof bad), 1u);
    CHECK_EQ(k.last[2], 0x04);
    const u8 wrong[] = {0xE1, 0x1D, 0x46};
    CHECK_EQ(k.feed(wrong, sizeof wrong), 0u);
}

void the_typematic_repeat_changes_nothing() {
    Keys k;
    CHECK_EQ(k.feed(0x1E), 1u);
    CHECK_EQ(k.feed(0x1E), 0u);
    CHECK_EQ(k.feed(0x1E), 0u);
    CHECK_EQ(k.feed(0x9E), 1u);
    CHECK_EQ(k.feed(0x9E), 0u);
}

void keys_fill_the_slots_in_order_and_close_up() {
    Keys k;
    k.feed(0x1E);
    k.feed(0x30);
    k.feed(0x2E);
    CHECK_EQ(k.last[2], 0x04);
    CHECK_EQ(k.last[3], 0x05);
    CHECK_EQ(k.last[4], 0x06);
    CHECK_EQ(k.last[5], 0);
    k.feed(0xB0);
    CHECK_EQ(k.last[2], 0x04);
    CHECK_EQ(k.last[3], 0x06);
    CHECK_EQ(k.last[4], 0);
}

void a_seventh_key_is_not_tracked_and_its_release_is_quiet() {
    Keys k;
    for (u8 code = 0x02; code <= 0x07; ++code) {
        CHECK_EQ(k.feed(code), 1u);
    }
    CHECK_EQ(k.feed(0x08), 0u);
    CHECK_EQ(k.feed(0x88), 0u);
    CHECK_EQ(k.last[7], 0x23);
}

// F12 after six keys that never came up again is lost, as a modifier is
// not: the decoder says which code it could not hold, and why.
void an_unheld_make_code_is_told() {
    Keys k;
    Ps2KeyDecoder::Unheld unheld{};
    CHECK(!k.decoder.take_unheld(unheld));
    for (u8 code = 0x02; code <= 0x07; ++code) {
        k.feed(code);
    }
    CHECK(!k.decoder.take_unheld(unheld));
    CHECK_EQ(k.feed(0x58), 0u);
    CHECK(k.decoder.take_unheld(unheld));
    CHECK_EQ(unheld.code, 0x58);
    CHECK(!unheld.extended);
    CHECK(unheld.full);
    CHECK(!k.decoder.take_unheld(unheld));
    CHECK_EQ(k.feed(0x2A), 1u);
    CHECK_EQ(k.last[0], kModLShift);

    // A code no key has, plain or extended.
    Keys other;
    CHECK_EQ(other.feed(0x59), 0u);
    CHECK(other.decoder.take_unheld(unheld));
    CHECK_EQ(unheld.code, 0x59);
    CHECK(!unheld.full);
    const u8 extended[] = {0xE0, 0x6D};
    CHECK_EQ(other.feed(extended, 2), 0u);
    CHECK(other.decoder.take_unheld(unheld));
    CHECK_EQ(unheld.code, 0x6D);
    CHECK(unheld.extended);
}

// The volume keys are told apart from the keys of the report. Down and up
// step again with the typematic repeat, a mute held does not.
void the_volume_keys_are_no_keys_of_the_report() {
    Keys k;
    Ps2KeyDecoder::Unheld unheld{};
    const auto press = [&](u8 code) {
        const u8 make[] = {0xE0, code};
        CHECK_EQ(k.feed(make, 2), 0u);
        return k.decoder.take_volume_key();
    };
    CHECK(k.decoder.take_volume_key() == VolumeKey::None);
    CHECK(press(0x2E) == VolumeKey::Down);
    CHECK(k.decoder.take_volume_key() == VolumeKey::None);
    CHECK(press(0x2E) == VolumeKey::Down);
    CHECK(press(0xAE) == VolumeKey::None);
    CHECK(press(0x30) == VolumeKey::Up);
    CHECK(press(0xB0) == VolumeKey::None);
    CHECK(press(0x20) == VolumeKey::Mute);
    CHECK(press(0x20) == VolumeKey::None);
    CHECK(press(0xA0) == VolumeKey::None);
    CHECK(press(0x20) == VolumeKey::Mute);
    CHECK(!k.decoder.take_unheld(unheld));
    // Without E0 the codes are D, C and B.
    CHECK_EQ(k.feed(0x2E), 1u);
    CHECK_EQ(k.last[2], 0x06);
    CHECK(k.decoder.take_volume_key() == VolumeKey::None);
}

void the_volume_steps_and_ends_a_mute() {
    const auto after = [](Volume volume, VolumeKey key) {
        const Volume next = volume_after(volume, key);
        return static_cast<i32>(next.level) * (next.muted ? -1 : 1);
    };
    CHECK_EQ(after({40, false}, VolumeKey::Up), 50);
    CHECK_EQ(after({43, false}, VolumeKey::Up), 50);
    CHECK_EQ(after({100, true}, VolumeKey::Up), 100);
    CHECK_EQ(after({43, false}, VolumeKey::Down), 40);
    CHECK_EQ(after({40, true}, VolumeKey::Down), 30);
    CHECK_EQ(after({0, false}, VolumeKey::Down), 0);
    CHECK_EQ(after({40, false}, VolumeKey::Mute), -40);
    CHECK_EQ(after({40, true}, VolumeKey::Mute), 40);
}

// A typematic repeat, a release, a command reply and the fake shifts of the
// cursor block are no unheld keys.
void repeats_and_replies_are_not_unheld() {
    Keys k;
    Ps2KeyDecoder::Unheld unheld{};
    k.feed(0x1E);
    k.feed(0x1E);
    k.feed(0x2A);
    k.feed(0x2A);
    k.feed(0x9F);
    k.feed(0xFA);
    const u8 fake_shift[] = {0xE0, 0x2A, 0xE0, 0x48};
    k.feed(fake_shift, 4);
    CHECK(!k.decoder.take_unheld(unheld));
}

void command_replies_and_overruns_are_not_keys() {
    Keys k;
    CHECK_EQ(k.feed(0xFA), 0u);
    CHECK_EQ(k.feed(0xFE), 0u);
    CHECK_EQ(k.feed(0x00), 0u);
    CHECK_EQ(k.feed(0xFF), 0u);
    // Codes no key has make nothing.
    CHECK_EQ(k.feed(0x54), 0u);
    CHECK_EQ(k.feed(0x59), 0u);
    CHECK_EQ(k.feed(0x7F), 0u);
}

void a_release_of_a_key_never_pressed_is_quiet() {
    Keys k;
    CHECK_EQ(k.feed(0x9E), 0u);
    const u8 arrow[] = {0xE0, 0xC8};
    CHECK_EQ(k.feed(arrow, 2), 0u);
}

void reset_forgets_the_keys_and_a_half_read_prefix() {
    Keys k;
    k.feed(0x1E);
    k.feed(0x2A);
    k.feed(0xE0);
    CHECK(k.decoder.reset());
    // The E0 is gone: 0x48 is keypad 8 again.
    CHECK_EQ(k.feed(0x48), 1u);
    CHECK_EQ(k.last[2], 0x60);
    CHECK_EQ(k.last[0], 0);
    CHECK(k.decoder.reset());
    CHECK(!k.decoder.reset());
}

void a_prefix_repeated_does_not_wedge_the_decoder() {
    Keys k;
    const u8 odd[] = {0xE0, 0xE0, 0x48};
    CHECK_EQ(k.feed(odd, sizeof odd), 1u);
    CHECK_EQ(k.last[2], 0x52);
}

}

int main() {
    a_letter_goes_down_and_up();
    the_report_ends_in_the_amiga_key_the_usb_path_gives();
    set_1_codes_give_the_usages_of_their_keys();
    every_letter_matches_its_usb_amiga_key();
    modifiers_set_and_clear_their_bits();
    a_held_modifier_is_not_reported_twice();
    shifted_letter_types_a_capital_through_the_usb_decoder();
    caps_lock_toggles_through_the_usb_decoder();
    extended_keys_give_their_own_usages();
    an_arrow_types_the_cursor_sequence_through_the_usb_decoder();
    the_function_keys_reach_their_amiga_keys();
    keypad_enter_differs_from_return();
    the_fake_shifts_of_the_cursor_block_change_nothing();
    pause_is_one_key_that_comes_and_goes();
    a_broken_pause_sequence_does_not_stick();
    the_typematic_repeat_changes_nothing();
    keys_fill_the_slots_in_order_and_close_up();
    a_seventh_key_is_not_tracked_and_its_release_is_quiet();
    an_unheld_make_code_is_told();
    the_volume_keys_are_no_keys_of_the_report();
    the_volume_steps_and_ends_a_mute();
    repeats_and_replies_are_not_unheld();
    command_replies_and_overruns_are_not_keys();
    a_release_of_a_key_never_pressed_is_quiet();
    reset_forgets_the_keys_and_a_half_read_prefix();
    a_prefix_repeated_does_not_wedge_the_decoder();
    return check::finish("test_ps2_keyboard");
}
