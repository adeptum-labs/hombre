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
#include "devlink/input_player.hpp"

#include <array>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::devlink;

namespace {

using KeyBytes = std::array<u8, 8>;
using MouseBytes = std::array<u8, 4>;

template <usize N>
std::array<u8, N> as_array(const u8 (&raw)[N]) {
    std::array<u8, N> out{};
    for (usize i = 0; i < N; ++i) {
        out[i] = raw[i];
    }
    return out;
}

u8 signed_byte(i32 value) { return static_cast<u8>(static_cast<i8>(value)); }

KeyBytes key_report(u8 b0, u8 b1, u8 b2, u8 b3, u8 b4, u8 b5, u8 b6, u8 b7) {
    return KeyBytes{b0, b1, b2, b3, b4, b5, b6, b7};
}

MouseBytes mouse_report(u8 b0, u8 b1, u8 b2, u8 b3) {
    return MouseBytes{b0, b1, b2, b3};
}

class FakeSink : public InputSink {
public:
    bool key(const u8 (&report)[8]) override {
        ++key_calls;
        if (!admit(pass_key, refuse_key)) {
            return false;
        }
        keys.push_back(as_array(report));
        order.push_back('k');
        return true;
    }

    bool mouse(const u8 (&report)[4]) override {
        ++mouse_calls;
        if (!admit(pass_mouse, refuse_mouse)) {
            return false;
        }
        mice.push_back(as_array(report));
        order.push_back('m');
        return true;
    }

    void frame(u32& width, u32& height) override {
        ++frame_calls;
        width = frame_width;
        height = frame_height;
    }

    bool forget_keys() override {
        ++forget_keys_calls;
        if (forget_keys_refusals > 0) {
            --forget_keys_refusals;
            return false;
        }
        return true;
    }

    bool forget_buttons() override {
        ++forget_buttons_calls;
        if (forget_buttons_refusals > 0) {
            --forget_buttons_refusals;
            return false;
        }
        return true;
    }

    int pass_key = 0;
    int refuse_key = 0;
    int pass_mouse = 0;
    int refuse_mouse = 0;
    int forget_keys_refusals = 0;
    int forget_buttons_refusals = 0;
    u32 frame_width = 640;
    u32 frame_height = 400;
    int key_calls = 0;
    int mouse_calls = 0;
    int frame_calls = 0;
    int forget_keys_calls = 0;
    int forget_buttons_calls = 0;
    std::vector<KeyBytes> keys;
    std::vector<MouseBytes> mice;
    std::vector<char> order;

private:
    static bool admit(int& pass, int& refuse) {
        if (pass > 0) {
            --pass;
            return true;
        }
        if (refuse > 0) {
            --refuse;
            return false;
        }
        return true;
    }
};

InputEvent ev(InputKind kind, u8 code = 0, i16 x = 0, i16 y = 0, u16 after_ms = 0) {
    InputEvent event;
    event.after_ms = after_ms;
    event.kind = kind;
    event.code = code;
    event.x = x;
    event.y = y;
    return event;
}

template <usize N>
bool play(InputPlayer& player, const InputEvent (&events)[N], FakeSink& sink, u64 now_us = 0) {
    player.start(events, N, now_us);
    return player.step(now_us, sink);
}

KeyBytes held(const InputPlayer& player) {
    u8 report[8];
    player.held_report(report);
    return as_array(report);
}

const KeyBytes kZeroKey{0, 0, 0, 0, 0, 0, 0, 0};

void key_down_and_up_send_exact_reports() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyDown, 0xe0),
        ev(InputKind::KeyDown, 0x05),
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyUp, 0x1f),
        ev(InputKind::KeyUp, 0x05),
        ev(InputKind::KeyUp, 0xe0),
        ev(InputKind::KeyUp, 0x04),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.keys.size(), 6u);
    CHECK(sink.keys[0] == key_report(0, 0, 0x04, 0, 0, 0, 0, 0));
    CHECK(sink.keys[1] == key_report(1, 0, 0x04, 0, 0, 0, 0, 0));
    CHECK(sink.keys[2] == key_report(1, 0, 0x04, 0x05, 0, 0, 0, 0));
    CHECK(sink.keys[3] == key_report(1, 0, 0x04, 0, 0, 0, 0, 0));
    CHECK(sink.keys[4] == key_report(0, 0, 0x04, 0, 0, 0, 0, 0));
    CHECK(sink.keys[5] == kZeroKey);
    CHECK_EQ(player.played(), 8u);
    CHECK(!player.holds());
    CHECK(held(player) == kZeroKey);
}

void key_up_compacts_the_slots() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyDown, 0x06),
        ev(InputKind::KeyDown, 0x07),
        ev(InputKind::KeyUp, 0x06),
        ev(InputKind::KeyDown, 0x08),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.keys.size(), 5u);
    CHECK(sink.keys[2] == key_report(0, 0, 0x04, 0x06, 0x07, 0, 0, 0));
    CHECK(sink.keys[3] == key_report(0, 0, 0x04, 0x07, 0, 0, 0, 0));
    CHECK(sink.keys[4] == key_report(0, 0, 0x04, 0x07, 0x08, 0, 0, 0));
    CHECK(held(player) == key_report(0, 0, 0x04, 0x07, 0x08, 0, 0, 0));
}

void a_chord_sends_one_report_per_key() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0xe0),
        ev(InputKind::KeyDown, 0xe2),
        ev(InputKind::KeyDown, 0x1f),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.keys.size(), 3u);
    CHECK(sink.keys[0] == key_report(1, 0, 0, 0, 0, 0, 0, 0));
    CHECK(sink.keys[1] == key_report(5, 0, 0, 0, 0, 0, 0, 0));
    CHECK(sink.keys[2] == key_report(5, 0, 0x1f, 0, 0, 0, 0, 0));
}

void refusal_counts_only_non_modifier_keys() {
    u8 empty[8] = {};
    const InputEvent seven[] = {
        ev(InputKind::KeyDown, 0x04), ev(InputKind::KeyDown, 0x05),
        ev(InputKind::KeyDown, 0x06), ev(InputKind::KeyDown, 0x07),
        ev(InputKind::KeyDown, 0x08), ev(InputKind::KeyDown, 0x09),
        ev(InputKind::KeyDown, 0x0a),
    };
    const char* why = InputPlayer::refusal(empty, seven, 7);
    CHECK(why != nullptr);
    CHECK(std::string(why) == "more than six keys down");

    const InputEvent with_modifiers[] = {
        ev(InputKind::KeyDown, 0xe0), ev(InputKind::KeyDown, 0xe1),
        ev(InputKind::KeyDown, 0x04), ev(InputKind::KeyDown, 0x05),
        ev(InputKind::KeyDown, 0x06), ev(InputKind::KeyDown, 0x07),
        ev(InputKind::KeyDown, 0x08), ev(InputKind::KeyDown, 0x09),
    };
    CHECK(InputPlayer::refusal(empty, with_modifiers, 8) == nullptr);

    const InputEvent repeated[] = {
        ev(InputKind::KeyDown, 0x04), ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyDown, 0x05), ev(InputKind::KeyDown, 0x06),
        ev(InputKind::KeyDown, 0x07), ev(InputKind::KeyDown, 0x08),
        ev(InputKind::KeyDown, 0x09),
    };
    CHECK(InputPlayer::refusal(empty, repeated, 7) == nullptr);

    const InputEvent held_then_seventh[] = {ev(InputKind::KeyDown, 0x0a)};
    u8 six_held[8] = {0, 0, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    CHECK(InputPlayer::refusal(six_held, held_then_seventh, 1) != nullptr);
    const InputEvent modifier[] = {ev(InputKind::KeyDown, 0xe0)};
    CHECK(InputPlayer::refusal(six_held, modifier, 1) == nullptr);
    const InputEvent already_held[] = {ev(InputKind::KeyDown, 0x04)};
    CHECK(InputPlayer::refusal(six_held, already_held, 1) == nullptr);

    const InputEvent freed_by_up[] = {
        ev(InputKind::KeyDown, 0x04), ev(InputKind::KeyDown, 0x05),
        ev(InputKind::KeyDown, 0x06), ev(InputKind::KeyDown, 0x07),
        ev(InputKind::KeyDown, 0x08), ev(InputKind::KeyDown, 0x09),
        ev(InputKind::KeyUp, 0x05), ev(InputKind::KeyDown, 0x0a),
    };
    CHECK(InputPlayer::refusal(empty, freed_by_up, 8) == nullptr);
    const InputEvent freed_by_held_up[] = {
        ev(InputKind::KeyUp, 0x04),
        ev(InputKind::KeyDown, 0x0a),
    };
    CHECK(InputPlayer::refusal(six_held, freed_by_held_up, 2) == nullptr);
    const InputEvent freed_by_release[] = {
        ev(InputKind::Release),
        ev(InputKind::KeyDown, 0x0a),
    };
    CHECK(InputPlayer::refusal(six_held, freed_by_release, 2) == nullptr);
}

void after_ms_is_measured_from_the_last_played_event() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04, 0, 0, 0),
        ev(InputKind::KeyUp, 0x04, 0, 0, 50),
        ev(InputKind::KeyDown, 0x05, 0, 0, 50),
        ev(InputKind::KeyUp, 0x05, 0, 0, 50),
    };
    player.start(events, 4, 0);
    CHECK(!player.step(1000, sink));
    CHECK_EQ(sink.keys.size(), 1u);
    CHECK_EQ(player.played(), 1u);
    CHECK(!player.step(40000, sink));
    CHECK_EQ(sink.keys.size(), 1u);
    CHECK(!player.step(51000, sink));
    CHECK_EQ(sink.keys.size(), 2u);
    CHECK_EQ(player.played(), 2u);
    CHECK(sink.keys[1] == kZeroKey);
    CHECK(!player.step(200000, sink));
    CHECK_EQ(sink.keys.size(), 3u);
    CHECK_EQ(player.played(), 3u);
    CHECK(sink.keys[2] == key_report(0, 0, 0x05, 0, 0, 0, 0, 0));
    CHECK(!player.step(249000, sink));
    CHECK_EQ(sink.keys.size(), 3u);
    CHECK(player.step(251000, sink));
    CHECK_EQ(sink.keys.size(), 4u);
    CHECK_EQ(player.played(), 4u);
    CHECK(sink.keys[3] == kZeroKey);
}

void zero_delay_events_all_play_in_one_step() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::Move, 0, 1, 2),
        ev(InputKind::KeyUp, 0x04),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.keys.size(), 2u);
    CHECK_EQ(sink.mice.size(), 1u);
    CHECK(sink.mice[0] == mouse_report(0, 1, 2, 0));
    CHECK_EQ(player.played(), 3u);
}

void buttons_use_left_right_middle_bits() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::ButtonDown, 0),
        ev(InputKind::ButtonDown, 1),
        ev(InputKind::ButtonDown, 2),
        ev(InputKind::ButtonDown, 2),
        ev(InputKind::ButtonUp, 0),
        ev(InputKind::ButtonUp, 1),
        ev(InputKind::ButtonUp, 2),
        ev(InputKind::ButtonUp, 0),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.mice.size(), 6u);
    CHECK(sink.mice[0] == mouse_report(1, 0, 0, 0));
    CHECK(sink.mice[1] == mouse_report(3, 0, 0, 0));
    CHECK(sink.mice[2] == mouse_report(7, 0, 0, 0));
    CHECK(sink.mice[3] == mouse_report(6, 0, 0, 0));
    CHECK(sink.mice[4] == mouse_report(4, 0, 0, 0));
    CHECK(sink.mice[5] == mouse_report(0, 0, 0, 0));
    CHECK_EQ(player.played(), 8u);
    CHECK(!player.holds());
}

void move_splits_into_signed_parts_carrying_buttons() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::ButtonDown, 0),
        ev(InputKind::Move, 0, 300, -300),
        ev(InputKind::Move, 0, -5, 0),
        ev(InputKind::Move, 0, 0, 0),
        ev(InputKind::ButtonUp, 0),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.mice.size(), 6u);
    CHECK(sink.mice[0] == mouse_report(1, 0, 0, 0));
    CHECK(sink.mice[1] == mouse_report(1, 127, signed_byte(-127), 0));
    CHECK(sink.mice[2] == mouse_report(1, 127, signed_byte(-127), 0));
    CHECK(sink.mice[3] == mouse_report(1, 46, signed_byte(-46), 0));
    CHECK(sink.mice[4] == mouse_report(1, signed_byte(-5), 0, 0));
    CHECK(sink.mice[5] == mouse_report(0, 0, 0, 0));
    CHECK_EQ(player.played(), 5u);
}

void wheel_splits_and_carries_buttons() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::ButtonDown, 2),
        ev(InputKind::Wheel, 0, 300, 0),
        ev(InputKind::Wheel, 0, -3, 0),
        ev(InputKind::ButtonUp, 2),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.mice.size(), 6u);
    CHECK(sink.mice[0] == mouse_report(4, 0, 0, 0));
    CHECK(sink.mice[1] == mouse_report(4, 0, 0, 127));
    CHECK(sink.mice[2] == mouse_report(4, 0, 0, 127));
    CHECK(sink.mice[3] == mouse_report(4, 0, 0, 46));
    CHECK(sink.mice[4] == mouse_report(4, 0, 0, signed_byte(-3)));
    CHECK(sink.mice[5] == mouse_report(0, 0, 0, 0));
}

void move_to_homes_then_moves_to_the_target() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {ev(InputKind::MoveTo, 0, 363, 18)};
    CHECK(play(player, events, sink));
    CHECK_EQ(sink.frame_calls, 1);
    CHECK_EQ(sink.mice.size(), 9u);
    CHECK(sink.mice[0] == mouse_report(0, signed_byte(-127), signed_byte(-127), 0));
    CHECK(sink.mice[1] == mouse_report(0, signed_byte(-127), signed_byte(-127), 0));
    CHECK(sink.mice[2] == mouse_report(0, signed_byte(-127), signed_byte(-127), 0));
    CHECK(sink.mice[3] == mouse_report(0, signed_byte(-127), signed_byte(-19), 0));
    CHECK(sink.mice[4] == mouse_report(0, signed_byte(-127), 0, 0));
    CHECK(sink.mice[5] == mouse_report(0, signed_byte(-5), 0, 0));
    CHECK(sink.mice[6] == mouse_report(0, 127, 18, 0));
    CHECK(sink.mice[7] == mouse_report(0, 127, 0, 0));
    CHECK(sink.mice[8] == mouse_report(0, 109, 0, 0));
    CHECK_EQ(player.played(), 1u);
}

void move_to_scales_with_the_frame_and_clamps() {
    {
        InputPlayer player;
        FakeSink sink;
        sink.frame_width = 320;
        sink.frame_height = 256;
        const InputEvent events[] = {ev(InputKind::MoveTo, 0, 100, 100)};
        CHECK(play(player, events, sink));
        CHECK_EQ(sink.mice.size(), 8u);
        CHECK(sink.mice[6] == mouse_report(0, 127, 127, 0));
        CHECK(sink.mice[7] == mouse_report(0, 73, 30, 0));
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::MoveTo, 0, 1000, 1000)};
        CHECK(play(player, events, sink));
        CHECK_EQ(sink.mice.size(), 12u);
        CHECK(sink.mice[9] == mouse_report(0, 127, 18, 0));
        CHECK(sink.mice[10] == mouse_report(0, 127, 0, 0));
        CHECK(sink.mice[11] == mouse_report(0, 4, 0, 0));
    }
    {
        InputPlayer player;
        FakeSink sink;
        sink.frame_width = 0;
        sink.frame_height = 0;
        const InputEvent events[] = {ev(InputKind::MoveTo, 0, 1000, 1000)};
        CHECK(play(player, events, sink));
        CHECK_EQ(sink.frame_calls, 1);
        CHECK_EQ(sink.mice.size(), 12u);
        CHECK(sink.mice[11] == mouse_report(0, 4, 0, 0));
    }
}

void move_to_asks_the_frame_once_and_keeps_its_progress() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {ev(InputKind::MoveTo, 0, 363, 18)};
    sink.pass_mouse = 6;
    sink.refuse_mouse = 1;
    player.start(events, 1, 0);
    CHECK(!player.step(0, sink));
    CHECK_EQ(sink.mice.size(), 6u);
    CHECK_EQ(sink.frame_calls, 1);
    CHECK(player.step(0, sink));
    CHECK_EQ(sink.frame_calls, 1);
    CHECK_EQ(sink.mice.size(), 9u);
    CHECK(sink.mice[6] == mouse_report(0, 127, 18, 0));
    CHECK(sink.mice[7] == mouse_report(0, 127, 0, 0));
    CHECK(sink.mice[8] == mouse_report(0, 109, 0, 0));
    CHECK_EQ(player.played(), 1u);
}

void stick_bits_and_plug() {
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {
            ev(InputKind::StickDown, (2 << 4) | 0),
            ev(InputKind::StickDown, (2 << 4) | 4),
            ev(InputKind::StickDown, (1 << 4) | 1),
            ev(InputKind::StickUp, (1 << 4) | 1),
        };
        CHECK(play(player, events, sink));
        CHECK_EQ(player.stick(2), static_cast<u8>(kStickUp | kStickFire));
        CHECK_EQ(player.stick(1), kStickPlugged);
        CHECK_EQ(player.stick(0), 0);
        CHECK_EQ(player.stick(3), 0);
        CHECK(sink.keys.empty());
        CHECK(sink.mice.empty());
        CHECK(player.holds());
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {
            ev(InputKind::StickDown, 0x10),
            ev(InputKind::StickUp, 0x10),
        };
        CHECK(play(player, events, sink));
        CHECK_EQ(player.stick(1), kStickPlugged);
        CHECK(!player.holds());
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::StickUp, 0x10)};
        CHECK(play(player, events, sink));
        CHECK_EQ(player.stick(1), 0);
        CHECK(!player.holds());
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {
            ev(InputKind::StickDown, 0x10),
            ev(InputKind::StickDown, 0x14),
            ev(InputKind::StickDown, (2 << 4) | 3),
            ev(InputKind::Unplug, 1),
        };
        CHECK(play(player, events, sink));
        CHECK_EQ(player.stick(1), 0);
        CHECK_EQ(player.stick(2), kStickRight);
        CHECK(player.holds());
    }
}

void release_event_lets_go_but_keeps_the_plug() {
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {
            ev(InputKind::KeyDown, 0x04),
            ev(InputKind::ButtonDown, 1),
            ev(InputKind::StickDown, (1 << 4) | 4),
            ev(InputKind::StickDown, (2 << 4) | 2),
            ev(InputKind::Release),
        };
        CHECK(play(player, events, sink));
        CHECK_EQ(sink.keys.size(), 2u);
        CHECK(sink.keys[1] == kZeroKey);
        CHECK_EQ(sink.mice.size(), 2u);
        CHECK(sink.mice[1] == mouse_report(0, 0, 0, 0));
        CHECK(std::string(sink.order.begin(), sink.order.end()) == "kmkm");
        CHECK_EQ(player.stick(1), kStickPlugged);
        CHECK_EQ(player.stick(2), 0);
        CHECK(held(player) == kZeroKey);
        CHECK(!player.holds());
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::Release)};
        CHECK(play(player, events, sink));
        CHECK(sink.keys.empty());
        CHECK(sink.mice.empty());
    }
}

void ring_refusal_retries_without_skipping_or_repeating() {
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::KeyDown, 0x04)};
        player.start(events, 1, 0);
        sink.refuse_key = 2;
        CHECK(!player.step(0, sink));
        CHECK_EQ(sink.keys.size(), 0u);
        CHECK_EQ(sink.key_calls, 1);
        CHECK_EQ(player.played(), 0u);
        CHECK(held(player) == kZeroKey);
        CHECK(!player.holds());
        CHECK(!player.step(0, sink));
        CHECK_EQ(sink.key_calls, 2);
        CHECK_EQ(sink.keys.size(), 0u);
        CHECK(player.step(0, sink));
        CHECK_EQ(sink.key_calls, 3);
        CHECK_EQ(sink.keys.size(), 1u);
        CHECK(sink.keys[0] == key_report(0, 0, 0x04, 0, 0, 0, 0, 0));
        CHECK_EQ(player.played(), 1u);
        CHECK(held(player) == key_report(0, 0, 0x04, 0, 0, 0, 0, 0));
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::ButtonDown, 0)};
        player.start(events, 1, 0);
        sink.refuse_mouse = 1;
        CHECK(!player.step(0, sink));
        CHECK(!player.holds());
        CHECK(player.step(0, sink));
        CHECK(player.holds());
        CHECK_EQ(sink.mice.size(), 1u);
        CHECK(sink.mice[0] == mouse_report(1, 0, 0, 0));
    }
    {
        InputPlayer player;
        FakeSink sink;
        const InputEvent events[] = {ev(InputKind::Move, 0, 300, -300)};
        player.start(events, 1, 0);
        sink.pass_mouse = 1;
        sink.refuse_mouse = 1;
        CHECK(!player.step(0, sink));
        CHECK_EQ(sink.mice.size(), 1u);
        CHECK(sink.mice[0] == mouse_report(0, 127, signed_byte(-127), 0));
        CHECK(player.step(0, sink));
        CHECK_EQ(sink.mice.size(), 3u);
        CHECK(sink.mice[1] == mouse_report(0, 127, signed_byte(-127), 0));
        CHECK(sink.mice[2] == mouse_report(0, 46, signed_byte(-46), 0));
        CHECK_EQ(player.played(), 1u);
    }
}

void release_event_commits_its_parts_separately() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::ButtonDown, 1),
        ev(InputKind::Release),
    };
    player.start(events, 3, 0);
    sink.pass_mouse = 1;
    sink.refuse_mouse = 1;
    CHECK(!player.step(0, sink));
    CHECK_EQ(sink.keys.size(), 2u);
    CHECK(sink.keys[1] == kZeroKey);
    CHECK_EQ(sink.mice.size(), 1u);
    CHECK_EQ(player.played(), 2u);
    CHECK(player.step(0, sink));
    CHECK_EQ(sink.keys.size(), 2u);
    CHECK_EQ(sink.mice.size(), 2u);
    CHECK(sink.mice[1] == mouse_report(0, 0, 0, 0));
    CHECK_EQ(player.played(), 3u);
    CHECK(!player.holds());
}

void cancel_drops_the_rest_and_forgets_everything() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::ButtonDown, 0),
        ev(InputKind::StickDown, (1 << 4) | 4),
        ev(InputKind::StickDown, (2 << 4) | 1),
        ev(InputKind::KeyDown, 0x05, 0, 0, 5000),
    };
    player.start(events, 5, 0);
    CHECK(!player.step(0, sink));
    CHECK_EQ(player.played(), 4u);
    CHECK(player.holds());
    CHECK(player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 1);
    CHECK_EQ(sink.forget_buttons_calls, 1);
    CHECK(held(player) == kZeroKey);
    CHECK_EQ(player.stick(1), 0);
    CHECK_EQ(player.stick(2), 0);
    CHECK(!player.holds());
    const usize keys_before = sink.keys.size();
    CHECK(player.step(10000000, sink));
    CHECK_EQ(sink.keys.size(), keys_before);
    CHECK_EQ(player.played(), 4u);
    CHECK(player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 1);
    CHECK_EQ(sink.forget_buttons_calls, 1);
}

void cancel_retries_what_the_sink_refuses() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::ButtonDown, 0),
        ev(InputKind::StickDown, 0x10),
        ev(InputKind::KeyUp, 0x04, 0, 0, 1000),
    };
    player.start(events, 4, 0);
    CHECK(!player.step(0, sink));
    CHECK_EQ(player.played(), 3u);
    sink.forget_keys_refusals = 1;
    sink.forget_buttons_refusals = 1;
    CHECK(!player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 1);
    CHECK_EQ(sink.forget_buttons_calls, 0);
    CHECK(player.holds());
    CHECK(!player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 2);
    CHECK_EQ(sink.forget_buttons_calls, 1);
    CHECK(player.holds());
    CHECK(player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 2);
    CHECK_EQ(sink.forget_buttons_calls, 2);
    CHECK(!player.holds());
    CHECK(held(player) == kZeroKey);
    CHECK_EQ(player.stick(1), 0);
    CHECK_EQ(player.stick(2), 0);
    CHECK(player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 2);
    CHECK_EQ(sink.forget_buttons_calls, 2);

    InputPlayer idle;
    FakeSink idle_sink;
    idle.start(nullptr, 0, 0);
    CHECK(idle.release(idle_sink));
    CHECK_EQ(idle_sink.forget_keys_calls, 1);
    CHECK_EQ(idle_sink.forget_buttons_calls, 1);
}

void start_again_uses_the_new_list_and_keeps_held_keys() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent first[] = {ev(InputKind::KeyDown, 0x04)};
    player.start(first, 1, 0);
    CHECK(player.step(0, sink));
    CHECK(held(player) == key_report(0, 0, 0x04, 0, 0, 0, 0, 0));
    const InputEvent second[] = {
        ev(InputKind::KeyUp, 0x04, 0, 0, 10),
        ev(InputKind::KeyDown, 0x05),
    };
    player.start(second, 2, 5000);
    CHECK_EQ(player.played(), 0u);
    CHECK(!player.step(14999, sink));
    CHECK_EQ(sink.keys.size(), 1u);
    CHECK(player.step(15000, sink));
    CHECK_EQ(sink.keys.size(), 3u);
    CHECK(sink.keys[1] == kZeroKey);
    CHECK(sink.keys[2] == key_report(0, 0, 0x05, 0, 0, 0, 0, 0));
    CHECK_EQ(player.played(), 2u);
    CHECK(held(player) == key_report(0, 0, 0x05, 0, 0, 0, 0, 0));
    CHECK(player.release(sink));
    const InputEvent third[] = {ev(InputKind::KeyDown, 0x06)};
    player.start(third, 1, 0);
    CHECK(player.step(0, sink));
    CHECK(player.release(sink));
    CHECK_EQ(sink.forget_keys_calls, 2);
    CHECK_EQ(sink.forget_buttons_calls, 2);
}

void held_report_tracks_modifiers_and_keys() {
    InputPlayer player;
    FakeSink sink;
    player.start(nullptr, 0, 0);
    CHECK(held(player) == kZeroKey);
    CHECK(player.step(0, sink));
    const InputEvent events[] = {
        ev(InputKind::KeyDown, 0xe2),
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyUp, 0x04),
    };
    CHECK(play(player, events, sink));
    CHECK(held(player) == key_report(4, 0, 0, 0, 0, 0, 0, 0));
    CHECK(player.holds());
}

void played_counts_every_finished_event() {
    InputPlayer player;
    FakeSink sink;
    const InputEvent events[] = {
        ev(InputKind::Wait),
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::KeyDown, 0x04),
        ev(InputKind::Move, 0, 0, 0),
        ev(InputKind::KeyUp, 0x04),
        ev(InputKind::StickDown, (2 << 4) | 0),
        ev(InputKind::Unplug, 1),
    };
    CHECK(play(player, events, sink));
    CHECK_EQ(player.played(), 7u);
    CHECK_EQ(sink.keys.size(), 2u);
    CHECK_EQ(sink.mice.size(), 0u);
    CHECK_EQ(player.stick(2), kStickUp);
}

}

int main() {
    key_down_and_up_send_exact_reports();
    key_up_compacts_the_slots();
    a_chord_sends_one_report_per_key();
    refusal_counts_only_non_modifier_keys();
    after_ms_is_measured_from_the_last_played_event();
    zero_delay_events_all_play_in_one_step();
    buttons_use_left_right_middle_bits();
    move_splits_into_signed_parts_carrying_buttons();
    wheel_splits_and_carries_buttons();
    move_to_homes_then_moves_to_the_target();
    move_to_scales_with_the_frame_and_clamps();
    move_to_asks_the_frame_once_and_keeps_its_progress();
    stick_bits_and_plug();
    release_event_lets_go_but_keeps_the_plug();
    ring_refusal_retries_without_skipping_or_repeating();
    release_event_commits_its_parts_separately();
    cancel_drops_the_rest_and_forgets_everything();
    cancel_retries_what_the_sink_refuses();
    start_again_uses_the_new_list_and_keeps_held_keys();
    held_report_tracks_modifiers_and_keys();
    played_counts_every_finished_event();
    return check::finish("test_devlink_input");
}
