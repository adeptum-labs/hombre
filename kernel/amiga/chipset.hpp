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

#include "../../common/chipset_stats.hpp"
#include "../../common/hardware/chipset.hpp"
#include "../../common/libs/cia_resource/cia_resource.hpp"
#include "../../common/libs/exec/exec.hpp"
#include "../../common/m68k/jit.hpp"

// The Amiga's chips as programs use them: their registers, the copper, the
// beam and the blitter in time with the PC's clock, the interrupts a program
// takes, and the picture shown of it all.
namespace hombre::amiga {

// Whether the display shows the chip set's picture. The boot processor's
// tick alone writes it.
extern constinit bool chipset_shown;
// What the chip set's display costs. The tick of the boot processor alone
// touches the meter, its counts for any processor aside.
extern constinit ChipsetMeter chipset_meter;

// The figures of the last whole span shown, and whether there are any.
extern constinit ChipsetFigures chipset_figures;
extern constinit bool chipset_figures_known;

// The standard of the frame the copper runs through now.
extern constinit VideoStandard copper_beam_standard;

// A boot-block program owns the machine: its chip set picture stays shown
// even when it turns the copper off.
extern constinit bool machine_owns_display;
// Whether the running program's code is paced to the processor's clock:
// false while the processor is ticked for maximum speed, and the monitor
// may flip it while programs run.
extern constinit bool pacing_on;

// The task that last wrote the copper's location or DMA registers, which
// gets them back from Hombre when it ends without giving them back itself.
extern constinit volatile u32 copper_owner;

// The task that last wrote INTENA. While it runs, the interrupts it enabled
// there go to the handlers it put at the autovectors, until it ends.
extern constinit volatile u32 interrupt_owner;

// The level 2 and 3 autovectors as the system keeps them, given back when a
// program that took the interrupts ends.
extern constinit u32 system_level2_vector;
extern constinit u32 system_level3_vector;

// Where the autovectors of levels 2 and 3 lie.
inline constexpr u32 kLevel2Vector = 0x68;
inline constexpr u32 kLevel3Vector = 0x6C;

// Notes the autovectors as the system has them, which a program that takes
// the interrupts gives back.
void keep_system_vectors();

// LoadView: COP2LC follows the view, to the copper list of a program's or
// to the system's end, and with that the system's standard comes back if
// the program has no list left. A program that shows a view for every frame
// changes only the list.
void view_loaded(void*, u32 list);

// WaitBlit: whether a big blit a processor started still has rows for the
// tick to run.
bool blit_rows_left(void*);

// The copper and DMA as the system has them on an Amiga: the system's list
// at COP1LC and the display's DMA on.
void start_system_copper();

// The memory the chip set's display draws from.
void make_chipset_frames();

// Applies the maximum speed tick at once. Runs in the monitor's interrupt,
// so it takes no lock and logs nothing; the monitor logs the new speed.
void apply_max_speed(bool max_speed);

// What the CIA resources reach the chips through.
CiaResource::Host cia_host();

// The chips' interrupt requests as exec serves them.
Exec::ChipLines chip_lines();

// Whether the running task's code runs at the processor's clock: every task
// of a boot block's machine, and on AmigaDOS those of the program that has
// taken the copper or the interrupts, unless the processor is ticked for
// maximum speed.
bool pace_running_task(void*);

// Whether the running task's code in fast memory waits for the chip bus where
// it reaches chip memory, at maximum speed: that of a program that has taken
// the display over.
bool chip_data_of_running_task(void*);

// Tells the program that owns INTENA at once that the hardware asks for an
// interrupt, instead of at the next tick.
void post_program_interrupt();

// The chips' registers as translated code reaches them.
m68k::HardwareHooks hardware_hooks();

// For the tick and the early wake of each processor: the processor running
// the task that enabled the interrupt takes it before its next block, and
// wakes for that task's next audio request. Raised every tick while
// requested, so one lost to a task switch comes again.
void raise_program_interrupt();

// The translator's interrupt hook, with the lock held between two blocks:
// the highest enabled request above the task's mask enters its autovector,
// unless the program has not taken it from the system. A vertical blank
// waits until the copper has started its frame, so that its handler acts
// after the copper read the top of its list, as on the chips. The vertical
// blank counts as taken only when its request was among those delivered.
void take_program_interrupt(void*);

// A program that ended, or was ended, with the interrupts still its own
// takes no more, and the hardware is left as the system had it: INTENA as
// before the program wrote it, CIA-B quiet and the level 2, 3, 4 and 6
// autovectors back, so that a program that writes INTENA next does not
// reach a handler in memory freed with this one. The program's exception
// vectors go back too, unless it handed its code to tasks through
// cli_Module that outlive it.
void give_back_interrupts_of(u32 task);

// A program that ended, or was ended, with Paula's channels playing: they
// stop, as its own end would have stopped them.
void give_back_audio_of(u32 task);

// A program that took the copper over, or showed a View, and ended gives
// the display back to the front screen, whether or not it pointed the
// copper back itself, and the Workbench screen is drawn again where the
// program's writes damaged it.
void give_back_copper_of(u32 task);

// A 68000 runs at twice the colour clock of the video standard, a 68020 at
// four times it, and a 68040 at a clock of its own.
u32 cpu_clock_for(VideoStandard standard);

// Whether the copper has a program's list to run, its DMA on or off.
bool program_list_in_place();

// Whether the copper runs a program's list.
bool program_copper_running();

// Whether the copper runs the screens' list as the system's display.
bool screens_copper_running();

// The chip set's display, from the boot processor's tick, which comes under
// Forbid too: shown while a program has the copper, the front screen again
// once it gives it back.
void chipset_tick();

// Ends a span of the chip set's display about once a second: its figures go
// to the serial log, to the system monitor and, when asked for, beside the
// picture. A span the monitor covered any of is dropped, so the monitor shows
// the last second the program had the screen to itself.
void report_chipset();

// The blitter's tick while no chip set display runs it: a blit a processor
// or the copper started still ends, as on the chips, and one that ends asks
// for level 3.
void run_blitter_without_display();

}
