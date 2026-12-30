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

#include "../amiga_display.hpp"

#include "../../common/hardware/chip_keyboard.hpp"
#include "../../common/hid_keyboard.hpp"
#include "../../common/libs/input_device/input_device.hpp"
#include "../../common/mouse_feed.hpp"

// The PC's keyboard and mouse, and who gets what they report: the chips of a
// program that took them, or input.device, and with it Intuition and the
// shells.
namespace hombre::amiga {

// The mouse reports between the USB driver and poll_mouse, and the pointer
// as the monitor shows it: see MouseFeed for who owns what.
extern constinit MouseFeed<> mouse_feed;

// Whether the system's keyboard reads the keys the chips get as well: on an
// Amiga keyboard.device takes them from CIA-A's serial port for input.device,
// its handlers, Intuition and the shells, while a program that shows its own
// copper list leaves the keyboard's interrupt to it. A program that takes
// that interrupt from ciaa.resource, the level 2 autovector, or every
// interrupt with INTENA's master bit has the keys alone, unless its handler
// hands the keys on as lowlevel.library's does, as has a boot block, which
// has no system to read them.
bool system_reads_chip_keys();

// Brings the chips' input in line with what the programs now own: a program
// that gives the display and the level 2 vector back hands the keyboard,
// mouse and joystick to intuition again.
void follow_chip_input();

// The feed learns the pointer as Intuition knows it, and whether the shown
// pointer may run ahead of it: not while input handlers see the mouse.
void follow_pointer();

// Where the pointer shows, in pixels of the front screen.
AmigaDisplay::PointerAt shown_pointer_at();

void poll_mouse();

// What reaches the shells and Intuition once input.device's handlers are
// done with an event, as poll_keys and poll_mouse hand it them without
// handlers.
void input_event(void*, const InputEventData& e);

// The keys as a program that has the keyboard's chip gets them, apart from
// those Intuition gets.
extern constinit ChipKeyboard chip_keyboard;
// How many reports of the keyboard the tick has given the chips.
extern constinit u32 chip_key_reports;

// For the boot processor's tick: hands report on to the system's keyboard,
// whole while the system reads the keys, and otherwise only with the keys
// it has down that report still has, so that a key let go meanwhile goes
// up for it too and none it has yet to see goes down.
void give_system_keys(const u8 (&report)[KeyDecoder::kReportBytes], bool reads);

// For the boot processor's tick: while a program has the keyboard's chip,
// its keys go there from here, whatever its tasks do, under Forbid and
// Disable too, as an Amiga's keyboard talks to its CIA whatever the
// processor does. The tasks' polls leave the keys alone meanwhile.
void feed_chip_keys_from_tick();

// For the polls: whether the keys are typed into a window now, which keeps
// them from being the joystick as well.
void follow_typing();

// For the boot processor's tick: port 2 shows the joystick keys held now to
// a program that stays on the system, under Forbid and in a busy loop too.
// The keys stay keys. Off while they are typed into a window, while the
// monitor is open and while the keyboard joystick is off.
void mirror_keyboard_stick();

// keyboard.device's matrix function: the keys held at the last tick, as the
// 16 bytes of the matrix.
void held_key_matrix(void*, u8 (&matrix)[16]);

// For a task's poll: a handler on CIA-A's serial port has a byte to take
// that no timer foretold, so exec's interrupt task is woken for it.
void wake_for_chip_keys();

// Reads the keyboard and gives what it decodes to the console of the active
// window.
void poll_keys();

}
