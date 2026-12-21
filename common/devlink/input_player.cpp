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

#include "input_player.hpp"

#include "../hid_mouse.hpp"

namespace hombre::devlink {
namespace {

enum class KeyChange : u8 { Unchanged, Changed, Full };

constexpr usize kMissingSlot = 8;
constexpr u8 kSwitchMask =
    kStickUp | kStickDown | kStickLeft | kStickRight | kStickFire | kStickFire2;
constexpr i32 kHomeDx = -static_cast<i32>(kPointerGridWidth) / kPointerUnitsPerCount;
constexpr i32 kHomeDy = -static_cast<i32>(kPointerGridHeight) / kPointerUnitsPerCount;
constexpr u32 kFallbackWidth = 640;
constexpr u32 kFallbackHeight = 400;
constexpr u8 kButtonBits[] = {kMouseLeft, kMouseRight, kMouseMiddle};

void copy_report(u8 (&out)[8], const u8 (&in)[8]) {
    for (usize i = 0; i < 8; ++i) {
        out[i] = in[i];
    }
}

void zero_report(u8 (&report)[8]) {
    for (usize i = 0; i < 8; ++i) {
        report[i] = 0;
    }
}

bool any_key(const u8 (&report)[8]) {
    for (usize i = 0; i < 8; ++i) {
        if (report[i] != 0) {
            return true;
        }
    }
    return false;
}

KeyChange apply_modifier(u8 (&report)[8], bool down, u8 usage) {
    const u8 bit = static_cast<u8>(1u << (usage - 0xe0));
    const bool held = (report[0] & bit) != 0;
    if (down == held) {
        return KeyChange::Unchanged;
    }
    report[0] = static_cast<u8>(down ? report[0] | bit : report[0] & ~bit);
    return KeyChange::Changed;
}

usize find_usage(const u8 (&report)[8], u8 usage) {
    for (usize i = 2; i < 8; ++i) {
        if (report[i] == usage) {
            return i;
        }
    }
    return kMissingSlot;
}

KeyChange apply_key(u8 (&report)[8], InputKind kind, u8 usage) {
    const bool down = kind == InputKind::KeyDown;
    if (usage >= 0xe0 && usage <= 0xe7) {
        return apply_modifier(report, down, usage);
    }
    const usize slot = find_usage(report, usage);
    if (down) {
        if (slot != kMissingSlot) {
            return KeyChange::Unchanged;
        }
        for (usize i = 2; i < 8; ++i) {
            if (report[i] == 0) {
                report[i] = usage;
                return KeyChange::Changed;
            }
        }
        return KeyChange::Full;
    }
    if (slot == kMissingSlot) {
        return KeyChange::Unchanged;
    }
    for (usize i = slot; i < 7; ++i) {
        report[i] = report[i + 1];
    }
    report[7] = 0;
    return KeyChange::Changed;
}

i32 move_part(i32 remaining) {
    if (remaining > 127) {
        return 127;
    }
    if (remaining < -127) {
        return -127;
    }
    return remaining;
}

u64 scaled_counts(u64 position, u32 grid, u32 side) {
    const u64 numerator = position * grid;
    const u64 denominator = static_cast<u64>(kPointerUnitsPerCount) * side;
    return (numerator + denominator - 1) / denominator;
}

u64 clamp_position(i16 position, u32 side) {
    const u64 limit = static_cast<u64>(side) - 1;
    const u64 value = static_cast<u64>(position);
    return value < limit ? value : limit;
}

u8 switch_bit(u8 sw) {
    switch (sw) {
    case 0: return kStickUp;
    case 1: return kStickDown;
    case 2: return kStickLeft;
    case 3: return kStickRight;
    case 4: return kStickFire;
    case 5: return kStickFire2;
    default: return 0;
    }
}

}

const char* InputPlayer::refusal(const u8 (&held)[8], const InputEvent* events, usize count) {
    u8 report[8];
    copy_report(report, held);
    report[1] = 0;
    for (usize i = 0; i < count; ++i) {
        const InputEvent& event = events[i];
        if (event.kind == InputKind::KeyDown || event.kind == InputKind::KeyUp) {
            if (apply_key(report, event.kind, event.code) == KeyChange::Full) {
                return "more than six keys down";
            }
        } else if (event.kind == InputKind::Release) {
            zero_report(report);
        }
    }
    return nullptr;
}

void InputPlayer::start(const InputEvent* events, usize count, u64 now_us) {
    events_ = events;
    count_ = count;
    index_ = 0;
    played_ = 0;
    last_us_ = now_us;
    reset_progress();
    forgot_keys_ = false;
    forgot_buttons_ = false;
}

bool InputPlayer::step(u64 now_us, InputSink& sink) {
    while (index_ < count_) {
        const InputEvent& event = events_[index_];
        if (now_us < last_us_ + static_cast<u64>(event.after_ms) * 1000u) {
            return false;
        }
        if (!play(event, sink)) {
            return false;
        }
        last_us_ = now_us;
        ++index_;
        ++played_;
    }
    return true;
}

bool InputPlayer::release(InputSink& sink) {
    index_ = count_;
    reset_progress();
    if (!forgot_keys_) {
        if (!sink.forget_keys()) {
            return false;
        }
        forgot_keys_ = true;
    }
    if (!forgot_buttons_) {
        if (!sink.forget_buttons()) {
            return false;
        }
        forgot_buttons_ = true;
    }
    zero_report(keys_);
    buttons_ = 0;
    stick1_ = 0;
    stick2_ = 0;
    return true;
}

u8 InputPlayer::stick(u32 port) const {
    if (port == 1) {
        return stick1_;
    }
    if (port == 2) {
        return stick2_;
    }
    return 0;
}

bool InputPlayer::holds() const {
    if (any_key(keys_) || buttons_ != 0) {
        return true;
    }
    return ((stick1_ | stick2_) & kSwitchMask) != 0;
}

u32 InputPlayer::played() const {
    return played_;
}

void InputPlayer::held_report(u8 (&out)[8]) const {
    copy_report(out, keys_);
}

bool InputPlayer::play(const InputEvent& event, InputSink& sink) {
    switch (event.kind) {
    case InputKind::Wait:
        return true;
    case InputKind::KeyDown:
    case InputKind::KeyUp:
        return play_key(event, sink);
    case InputKind::ButtonDown:
    case InputKind::ButtonUp:
        return play_button(event, sink);
    case InputKind::Move:
        return play_move(event, sink);
    case InputKind::MoveTo:
        return play_move_to(event, sink);
    case InputKind::Wheel:
        return play_wheel(event, sink);
    case InputKind::StickDown:
    case InputKind::StickUp:
        apply_stick(event);
        return true;
    case InputKind::Unplug:
        stick1_ = 0;
        return true;
    case InputKind::Release:
        return play_release(sink);
    }
    return true;
}

bool InputPlayer::play_key(const InputEvent& event, InputSink& sink) {
    u8 report[8];
    copy_report(report, keys_);
    const KeyChange change = apply_key(report, event.kind, event.code);
    if (change != KeyChange::Changed) {
        return true;
    }
    if (!sink.key(report)) {
        return false;
    }
    copy_report(keys_, report);
    return true;
}

bool InputPlayer::play_button(const InputEvent& event, InputSink& sink) {
    if (static_cast<usize>(event.code) >= sizeof kButtonBits) {
        return true;
    }
    const u8 bit = kButtonBits[event.code];
    const u8 buttons = event.kind == InputKind::ButtonDown
                           ? static_cast<u8>(buttons_ | bit)
                           : static_cast<u8>(buttons_ & ~bit);
    if (buttons == buttons_) {
        return true;
    }
    const u8 report[4] = {buttons, 0, 0, 0};
    if (!sink.mouse(report)) {
        return false;
    }
    buttons_ = buttons;
    return true;
}

bool InputPlayer::play_move(const InputEvent& event, InputSink& sink) {
    if (stage_ == Stage::Start) {
        rem_x_ = event.x;
        rem_y_ = event.y;
        stage_ = Stage::Move;
    }
    if (!send_move(sink)) {
        return false;
    }
    stage_ = Stage::Start;
    return true;
}

bool InputPlayer::play_move_to(const InputEvent& event, InputSink& sink) {
    if (stage_ == Stage::Start) {
        begin_move_to(event, sink);
    }
    if (stage_ == Stage::Home) {
        if (!send_move(sink)) {
            return false;
        }
        rem_x_ = target_x_;
        rem_y_ = target_y_;
        stage_ = Stage::Target;
    }
    if (!send_move(sink)) {
        return false;
    }
    stage_ = Stage::Start;
    return true;
}

void InputPlayer::begin_move_to(const InputEvent& event, InputSink& sink) {
    u32 width = 0;
    u32 height = 0;
    sink.frame(width, height);
    if (width == 0 || height == 0) {
        width = kFallbackWidth;
        height = kFallbackHeight;
    }
    target_x_ =
        static_cast<i32>(scaled_counts(clamp_position(event.x, width), kPointerGridWidth, width));
    target_y_ =
        static_cast<i32>(scaled_counts(clamp_position(event.y, height), kPointerGridHeight, height));
    rem_x_ = kHomeDx;
    rem_y_ = kHomeDy;
    stage_ = Stage::Home;
}

bool InputPlayer::play_wheel(const InputEvent& event, InputSink& sink) {
    if (stage_ == Stage::Start) {
        rem_x_ = event.x;
        stage_ = Stage::Wheel;
    }
    while (rem_x_ != 0) {
        const i32 notches = move_part(rem_x_);
        const u8 report[4] = {buttons_, 0, 0, static_cast<u8>(notches)};
        if (!sink.mouse(report)) {
            return false;
        }
        rem_x_ -= notches;
    }
    stage_ = Stage::Start;
    return true;
}

bool InputPlayer::play_release(InputSink& sink) {
    if (stage_ == Stage::Start) {
        stage_ = Stage::Keys;
    }
    if (stage_ == Stage::Keys) {
        if (any_key(keys_)) {
            const u8 zero[8] = {};
            if (!sink.key(zero)) {
                return false;
            }
            zero_report(keys_);
        }
        stage_ = Stage::Buttons;
    }
    if (stage_ == Stage::Buttons) {
        if (buttons_ != 0) {
            const u8 zero[4] = {};
            if (!sink.mouse(zero)) {
                return false;
            }
            buttons_ = 0;
        }
        stage_ = Stage::Start;
    }
    stick1_ = static_cast<u8>(stick1_ & kStickPlugged);
    stick2_ = 0;
    return true;
}

bool InputPlayer::send_move(InputSink& sink) {
    while (rem_x_ != 0 || rem_y_ != 0) {
        const i32 dx = move_part(rem_x_);
        const i32 dy = move_part(rem_y_);
        const u8 report[4] = {buttons_, static_cast<u8>(dx), static_cast<u8>(dy), 0};
        if (!sink.mouse(report)) {
            return false;
        }
        rem_x_ -= dx;
        rem_y_ -= dy;
    }
    return true;
}

void InputPlayer::apply_stick(const InputEvent& event) {
    const u32 port = event.code >> 4;
    const u8 bit = switch_bit(static_cast<u8>(event.code & 0x0f));
    if (bit == 0 || (port != 1u && port != 2u)) {
        return;
    }
    u8& bits = port == 1 ? stick1_ : stick2_;
    if (event.kind == InputKind::StickDown) {
        bits = static_cast<u8>(bits | bit);
        if (port == 1) {
            bits = static_cast<u8>(bits | kStickPlugged);
        }
    } else {
        bits = static_cast<u8>(bits & ~bit);
    }
}

void InputPlayer::reset_progress() {
    stage_ = Stage::Start;
    rem_x_ = 0;
    rem_y_ = 0;
    target_x_ = 0;
    target_y_ = 0;
}

}
