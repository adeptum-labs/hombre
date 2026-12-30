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

#include "../../latest_events.hpp"
#include "../../types.hpp"
#include "../exec/device_common.hpp"
#include "../exec/exec.hpp"
#include "../exec/pending_reads.hpp"
#include "../input_device/input_device.hpp"
#include "../input_device/input_event_memory.hpp"
#include "../version.hpp"

// keyboard.device implemented as a native Exec device.
//
// lowlevel.library opens it when it starts and reads the keys held now from
// it with KBD_READMATRIX. A program reads the keys as InputEvents with
// KBD_READEVENT, which waits until the machine has a key to tell, as on an
// Amiga; the machine's poll gives each key to the oldest read with key().
//
// Several keys may come at once, and a program that reads them one by one has
// no read waiting for the second. So the keys that come between its reads are
// kept, from its first read until it closes the device or ends; the oldest go
// when it reads none of them. With no program reading, keys are not kept.
//
// The reset handler commands succeed and call nothing: a PC gives no warning
// of a reset.

namespace hombre {

namespace ndk {

// devices/keyboard.h
constexpr u16 KBD_READEVENT = CMD_NONSTD + 0;
constexpr u16 KBD_READMATRIX = CMD_NONSTD + 1;
constexpr u16 KBD_ADDRESETHANDLER = CMD_NONSTD + 2;
constexpr u16 KBD_REMRESETHANDLER = CMD_NONSTD + 3;
constexpr u16 KBD_RESETHANDLERDONE = CMD_NONSTD + 4;

}

class KeyboardDevice {
public:
    // The keys held now, as the 16 bytes of the matrix: key n is bit n & 7 of
    // byte n >> 3, 1 for down.
    using MatrixFn = void (*)(void* ctx, u8 (&matrix)[16]);

    // Creates "keyboard.device" on ExecBase->DeviceList and registers its
    // task-drop hook with exec, which must be initialised.
    bool init(m68k::Machine& m, Exec& exec, MatrixFn matrix, void* ctx);  // helper: sets Hombre up

    u32 device_base() const { return base_; }  // helper: reads the device's state

    // The Interrupt ciaa.resource owns CIA-A's serial port with while no
    // program does, and the byte its code sets when a program's handler calls
    // it. ciaa.resource takes both at init.
    // helper: ciaa.resource's owner of the keyboard's bit
    u32 system_interrupt() const { return system_interrupt_; }
    // helper: the byte the owner's code marks
    u32 passed_flag() const { return passed_flag_; }

    // Gives one key's event to the oldest read that waits, or keeps it for the
    // program that reads the keys. The machine's poll calls it.
    void key(u8 code, u16 qualifier);  // helper: the machine's own feed

    // Forgets the reads the task left waiting, without replying, and the keys
    // kept for it.
    void drop_requests_of(u32 task);  // helper: cleans up after a task or program

private:
    friend struct KeyboardOps;

    static constexpr u32 kUnitSize = 40;
    // Keys kept between two reads. A program that has stopped reading may
    // never take them, so there is an end to it.
    static constexpr u32 kKeys = 32;

    struct KeyEvent {
        u8 code = 0;
        u16 qualifier = 0;
    };

    // Writes the kept keys the read at request has room for into its buffer.
    void fill(native::Bus& b, u32 request);

    // Keeps no more keys for the task, when it is the one that reads them.
    void stop_keeping_for(u32 task);

    m68k::Machine* m_ = nullptr;
    Exec* exec_ = nullptr;
    MatrixFn matrix_ = nullptr;
    void* ctx_ = nullptr;
    u32 base_ = 0;
    u32 units_base_ = 0;
    u32 system_interrupt_ = 0;
    u32 passed_flag_ = 0;
    u32 reader_ = 0;  // the task of the last KBD_READEVENT, 0 for none
    LatestEvents<KeyEvent, kKeys> keys_{};
    PendingReads reads_{};
};

}
