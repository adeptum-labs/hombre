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

#include "../common/boot_info.hpp"
#include "../common/libs/accel2d.hpp"
#include "framebuffer.hpp"

// The one place that chooses the graphics drivers at boot: the G84's 2D
// engine or the CPU, and the G84's display or the firmware's mode. Everything
// else takes its choice from here.

namespace hombre {

class MmioMapper;

namespace gfx_select {

// Turning this off leaves the 2D engine unused while the display takeover
// stays.
inline constexpr bool kEnable2d = true;

// Finds and maps the G84 once, before anything probes it. With the boot
// flag that forces the firmware mode it maps nothing and chooses no GPU;
// with the careful boot flag the 2D engine stays off.
void start(const BootInfo& info, MmioMapper& mmio);

// Picks the drivers from the probes done so far, prepares the 2D window and
// logs both lines. Call once, after g80_display_probe.
void select(bool display_native);

bool display_native();

// Takes the panel over with the G84's display when select chose it, and
// hands back its framebuffer in fb. A takeover that fails with the
// firmware's mode still on screen shows the boot log and waits for a key,
// so the reason can be read; fb then stays the loader's. A careful boot
// (Ctrl held in the loader) also stops for a key before the takeover and
// keeps the native mode only when a key confirms it within ten seconds.
// Call with the boot log no longer drawing; it leaves it so. Once the panel
// is taken over, a later call hands back the framebuffer it is given.
bool take_over_display(const Framebuffer& firmware, Framebuffer& fb);

// Puts the firmware's mode back on the panel when the G84's display took it
// over, for a warm restart: the next kernel then finds the panel as the
// loader left it and probes it afresh. True when there was nothing to give
// back or the rollback worked; false when the panel's state is unknown, and
// the caller must reset the machine instead. The 2D engine is left as it
// is: its push buffer and its surfaces lie in video memory, which the next
// kernel does not hand out as RAM, and it starts the engine again itself.
//
// The G84 cannot be run under QEMU, so this path has only been reasoned
// about, not tried, on that hardware.
bool give_back_display();

// The guest's window in video memory, when the 2D engine was chosen; bytes
// is 0 without one.
struct G84Window {
    u64 start = 0;
    u64 bytes = 0;
    u64 phys = 0;
};
G84Window window();

// Brings the 2D engine up over the window the guest has mapped. False, with
// the CPU left to draw, when the engine does not come up.
bool start_2d();

// The 2D engine's operations, or nullptr while there is none.
const gfx::Accel2D* accel();

}
}
