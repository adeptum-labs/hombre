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

#include "usb_keyboard.hpp"

namespace hombre {

struct Ps2Result {
    bool keyboard;
    bool mouse;
};

// Brings up the PC's PS/2 keyboard and mouse through the 8042 controller:
// the controller first, then each device. The PS/2 ports of a machine and
// the USB keyboards and mice its firmware emulates on them answer alike.
// Every stage is written to the serial console as a "ps2: " line, and a
// machine without a controller gets "ps2: no controller" and nothing else.
// No wait lasts longer than a second. Devices that come up are attached to
// the USB input queues (usb_attach_ps2); the controller's interrupts stay
// off, as the timer interrupt polls it through ps2_pump.
Ps2Result ps2_init();

// Moves the bytes the controller holds, 16 at most, through the decoders
// into the keyboard and mouse queues, through the filter as the USB reports
// are. Called from the timer interrupt of the processor that owns the input;
// does nothing before ps2_init finds a device. A report the queue has no
// room for waits for the next call, and no byte is read meanwhile. True when
// a byte was read.
bool ps2_pump(const UsbFilter* filter);

// ps2_pump for the processor that runs a machine stopped by a failure, which
// may have stopped in the middle of a pump. Before ps2_init it reads the
// keyboard as the firmware left it, and the reports go only to the filter
// and the boot log.
void ps2_failsafe_pump(const UsbFilter* filter);

}
