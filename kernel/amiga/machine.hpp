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
#include "../monitor.hpp"
#include "../page_alloc.hpp"
#include "../task_switch.hpp"

#include "../../common/chip_keyboard.hpp"
#include "../../common/chipset_stats.hpp"
#include "../../common/console_keys.hpp"
#include "../../common/hardware/amiga_hardware.hpp"
#include "../../common/hardware/chipset.hpp"
#include "../../common/hid_keyboard.hpp"
#include "../../common/hid_mouse.hpp"
#include "../../common/libs/audio_device/audio_device.hpp"
#include "../../common/libs/bsdsocket/bsdsocket.hpp"
#include "../../common/libs/cia_resource/cia_resource.hpp"
#include "../../common/libs/con_handler.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/libs/exec/exec.hpp"
#include "../../common/libs/gfx.hpp"
#include "../../common/libs/graphics/graphics.hpp"
#include "../../common/libs/input_device/input_device.hpp"
#include "../../common/libs/intuition/intuition.hpp"
#include "../../common/libs/workbench/workbench.hpp"
#include "../../common/m68k/jit.hpp"
#include "../../common/mouse_feed.hpp"
#include "../../common/shell.hpp"
#include "../../common/shell_commands.hpp"
#include "../../common/shell_window.hpp"

// The machine programs run on: the translator, the chips and the libraries,
// which run.cpp makes and starts and the other sources here share.
namespace hombre::amiga {

// All the state is constant initialised, so it sits in .bss (or .data)
// without a constructor run.
//
// The machine programs run on, its translator and its chips.
extern constinit m68k::Machine machine;
extern constinit AmigaHardware amiga_hardware;

// The libraries, devices and resources that other code calls too.
extern constinit Exec exec;
extern constinit AudioDevice audio_device;

// The task that last wrote INTENA. While it runs, the interrupts it enabled
// there go to the handlers it put at the autovectors, until it ends.
extern constinit volatile u32 interrupt_owner;

}
