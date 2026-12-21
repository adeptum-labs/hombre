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

#include "../stick_bits.hpp"
#include "../types.hpp"
#include "wire.hpp"

namespace hombre::devlink {

// What the player reports to. A call that returns false is offered again
// later; forget_keys and forget_buttons bypass the kernel's filters.
struct InputSink {
    virtual bool key(const u8 (&report)[8]) = 0;
    virtual bool mouse(const u8 (&report)[4]) = 0;
    virtual void frame(u32& width, u32& height) = 0;
    virtual bool forget_keys() = 0;
    virtual bool forget_buttons() = 0;
};

// Plays a list of INPUT events as boot keyboard and mouse reports. Reports
// go to the sink as the events are due, measured from when the previous
// event actually finished playing.
class InputPlayer {
public:
    // Replays the events over the held key report; a seventh non-modifier
    // key down returns the refusal, otherwise nullptr.
    static const char* refusal(const u8 (&held)[8], const InputEvent* events, usize count);
    void start(const InputEvent* events, usize count, u64 now_us);
    bool step(u64 now_us, InputSink& sink);
    bool release(InputSink& sink);
    u8 stick(u32 port) const;
    bool holds() const;
    u32 played() const;
    void held_report(u8 (&out)[8]) const;

private:
    enum class Stage : u8 { Start, Move, Wheel, Home, Target, Keys, Buttons };

    bool play(const InputEvent& event, InputSink& sink);
    bool play_key(const InputEvent& event, InputSink& sink);
    bool play_button(const InputEvent& event, InputSink& sink);
    bool play_move(const InputEvent& event, InputSink& sink);
    bool play_move_to(const InputEvent& event, InputSink& sink);
    void begin_move_to(const InputEvent& event, InputSink& sink);
    bool play_wheel(const InputEvent& event, InputSink& sink);
    bool play_release(InputSink& sink);
    bool send_move(InputSink& sink);
    void apply_stick(const InputEvent& event);
    void reset_progress();

    const InputEvent* events_ = nullptr;
    usize count_ = 0;
    usize index_ = 0;
    u32 played_ = 0;
    u64 last_us_ = 0;
    u8 keys_[8] = {};
    u8 buttons_ = 0;
    u8 stick1_ = 0;
    u8 stick2_ = 0;
    Stage stage_ = Stage::Start;
    i32 rem_x_ = 0;
    i32 rem_y_ = 0;
    i32 target_x_ = 0;
    i32 target_y_ = 0;
    bool forgot_keys_ = false;
    bool forgot_buttons_ = false;
};

}
