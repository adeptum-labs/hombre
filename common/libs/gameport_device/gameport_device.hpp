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

#include "../../hardware/video_timing.hpp"
#include "../../types.hpp"
#include "../exec/device_common.hpp"
#include "../exec/exec.hpp"
#include "../exec/pending_reads.hpp"
#include "../input_device/input_device.hpp"
#include "../input_device/input_event_memory.hpp"
#include "../version.hpp"
#include "gameport_port.hpp"

// gameport.device implemented as a native Exec device over two GamePorts.
//
// A program sets the controller type and the trigger of a unit and reads the
// events the port makes as InputEvents. A read with nothing to tell stays
// queued until the port has an event, as on an Amiga; the machine's poll
// samples the sticks and answers what it can.
//
// Unit 0 starts as a mouse and unit 1 as no controller, as input.device
// leaves them. A mouse makes no events here, so its reads stay pending.

namespace hombre {

namespace ndk {

// devices/gameport.h
constexpr u16 GPD_READEVENT = CMD_NONSTD + 0;
constexpr u16 GPD_ASKCTYPE = CMD_NONSTD + 1;
constexpr u16 GPD_SETCTYPE = CMD_NONSTD + 2;
constexpr u16 GPD_ASKTRIGGER = CMD_NONSTD + 3;
constexpr u16 GPD_SETTRIGGER = CMD_NONSTD + 4;

// struct GamePortTrigger
constexpr u32 gpt_Keys = 0;
constexpr u32 gpt_Timeout = 2;
constexpr u32 gpt_XDelta = 4;
constexpr u32 gpt_YDelta = 6;
constexpr u32 GPT_SIZEOF = 8;

// GPD_SETCTYPE with a controller type the port cannot take.
constexpr i8 GPDERR_SETCTYPE = 1;

}

class GameportDevice {
public:
    // The stick bits of a port, port 1 for unit 0.
    using StickFn = u8 (*)(void* ctx, u32 port);

    // Creates "gameport.device" on ExecBase->DeviceList and registers its
    // task-drop hook with exec, which must be initialised.
    bool init(m68k::Machine& m, Exec& exec, StickFn stick, void* ctx);  // helper: sets Hombre up

    u32 device_base() const { return base_; }  // helper: reads the device's state

    // Takes one look at both ports at the present frame and answers the reads
    // that have an event to tell. The machine's poll calls it.
    void tick();  // helper: the machine's own feed

    // Forgets the reads the task left waiting, without replying.
    void drop_requests_of(u32 task);  // helper: cleans up after a task or program

private:
    friend struct GameportOps;

    static constexpr u32 kUnitCount = 2;
    static constexpr u32 kUnitSize = 40;

    // Writes as many events of the unit as io_Length holds into the buffer of
    // the request, and sets io_Actual and io_Error.
    void fill(native::Bus& b, u32 request, u32 unit);

    // Answers the reads of the unit that have an event, oldest first.
    void serve(u32 unit);

    m68k::Machine* m_ = nullptr;
    Exec* exec_ = nullptr;
    StickFn stick_ = nullptr;
    void* ctx_ = nullptr;
    u32 base_ = 0;
    u32 units_base_ = 0;
    GamePort ports_[kUnitCount]{};
    PendingReads reads_{};
};

}  // namespace hombre