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
#include "../page_alloc.hpp"

#include "../../common/hardware/amiga_hardware.hpp"
#include "../../common/hid_mouse.hpp"
#include "../../common/libs/audio_device/audio_device.hpp"
#include "../../common/libs/bsdsocket/bsdsocket.hpp"
#include "../../common/libs/cia_resource/cia_resource.hpp"
#include "../../common/libs/dos/con_handler.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/libs/exec/exec.hpp"
#include "../../common/libs/gfx.hpp"
#include "../../common/libs/graphics/graphics.hpp"
#include "../../common/libs/gameport_device/gameport_device.hpp"
#include "../../common/libs/input_device/input_device.hpp"
#include "../../common/libs/intuition/intuition.hpp"
#include "../../common/libs/keyboard_device/keyboard_device.hpp"
#include "../../common/libs/workbench/workbench.hpp"
#include "../../common/m68k/jit.hpp"

// The machine programs run on: the translator, the chips and the libraries,
// which run.cpp makes and starts and the other sources here share.
namespace hombre::amiga {

inline constexpr u64 page_size = 4096;

// Guest memory reaches far above 16 MiB, so addresses are 32 bits wide, as
// on a 68020 or later Amiga.
inline constexpr u32 address_mask = 0xFFFFFFFF;

// A command runs as long as it needs, as a task does: one that runs on and
// on, as a demo does until a click, is ended from the system monitor.
inline constexpr u64 block_budget = ~0ull;

// The signal Ctrl+C sends.
inline constexpr u32 sigbreakf_ctrl_c = 1u << 12;

// All the state is constant initialised, so it sits in .bss (or .data)
// without a constructor run.
//
// The machine programs run on, its translator and its chips.
extern constinit m68k::Machine machine;
extern constinit m68k::Jit jit;
extern constinit AmigaHardware amiga_hardware;
// The kernel's page allocator; null until the machine is set up.
extern constinit PhysAllocator* page_allocator;

// The libraries, devices and resources that other code calls too.
extern constinit Exec exec;
extern constinit Dos dos;
extern constinit Graphics graphics;
extern constinit Intuition intuition;
extern constinit Workbench workbench;
extern constinit AudioDevice audio_device;
extern constinit InputDevice input_device;
extern constinit GameportDevice gameport_device;
extern constinit KeyboardDevice keyboard_device;
extern constinit CiaResource cia_resource;
extern constinit BsdSocket bsdsocket;
extern constinit ConHandler con_handler;

// The front screen as graphics.library shows it, the display that draws it,
// and the pointer on it.
extern constinit DisplayState display;
extern constinit AmigaDisplay amiga_display;
extern constinit PointerState pointer;
// The default Amiga screen; 0 until it is open.
extern constinit u32 amiga_screen;
// Whether the Amiga display is up.
extern constinit volatile bool amiga_display_ready;
// The libraries and the boot shell's screen are up, so the boot task's end
// need not stop the machine.
extern constinit bool system_started;

// A boot block is running and the host's keyboard and mouse drive the chips.
extern constinit bool boot_input_live;

// Takes back what the program task ran left behind when it ended.
void reclaim_after_program(u32 task);

}
