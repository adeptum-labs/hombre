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

#include "../archive_mounts.hpp"
#include "../boot_disk.hpp"
#include "../devlink.hpp"
#include "../devlink_input.hpp"
#include "run.hpp"
#include "../hda.hpp"
#include "../monitor.hpp"
#include "../monitor_store.hpp"
#include "../splash.hpp"

#include "../../common/audio_stats.hpp"
#include "../../common/chip_keyboard.hpp"
#include "../../common/chipset_stats.hpp"
#include "../../common/console_keys.hpp"
#include "../../common/dos_date.hpp"
#include "../../common/format.hpp"
#include "../../common/hardware/amiga_hardware.hpp"
#include "../../common/hardware/bus_share.hpp"
#include "../../common/hardware/copper.hpp"
#include "../../common/hardware/moving_registers.hpp"
#include "../../common/hardware/rom_image.hpp"
#include "../../common/idle_pace.hpp"
#include "../../common/key_repeat.hpp"
#include "../../common/libs/audio_device/audio_device.hpp"
#include "../../common/libs/battclock_resource/battclock_resource.hpp"
#include "../../common/libs/cia_resource/cia_resource.hpp"
#include "../../common/libs/clicktab/clicktab.hpp"
#include "../../common/libs/cybergraphics/cybergraphics.hpp"
#include "../../common/libs/display_modes.hpp"
#include "../../common/libs/scsi_device/scsi_device.hpp"
#include "../../common/libs/con_handler.hpp"
#include "../../common/libs/console_device/console_device.hpp"
#include "../../common/libs/datatype_descriptors.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/libs/exec/exec.hpp"
#include "../../common/libs/graphics/graphics.hpp"
#include "../../common/libs/gadtools/gadtools.hpp"
#include "../../common/libs/icon/icon.hpp"
#include "../../common/libs/image_dt/image_dt.hpp"
#include "../../common/libs/input_device/input_device.hpp"
#include "../../common/libs/keymap_library/keymap_library.hpp"
#include "../../common/libs/layers/layers.hpp"
#include "../../common/libs/expansion_library/expansion_library.hpp"
#include "../../common/libs/mathieeesingbas_library/mathieeesingbas_library.hpp"
#include "../../common/libs/version_library/version_library.hpp"
#include "../../common/libs/bsdsocket/bsdsocket.hpp"
#include "../../common/libs/intuition/intuition.hpp"
#include "../../common/libs/native.hpp"
#include "../../common/libs/picture_dt/picture_dt.hpp"
#include "../../common/libs/timer_device/timer_device.hpp"
#include "../../common/libs/utility/utility.hpp"
#include "../../common/libs/workbench/workbench.hpp"
#include "../../common/m68k/decode.hpp"
#include "../../common/m68k/jit.hpp"
#include "../../common/machine_choice.hpp"
#include "../../common/monitor_prefs.hpp"
#include "../net.hpp"
#include "../../common/pointer_trace.hpp"
#include "../../common/printable.hpp"
#include "../../common/sched_watchdog.hpp"
#include "../../common/hid_keyboard.hpp"
#include "../../common/hid_mouse.hpp"
#include "../../common/hid_rawkey.hpp"
#include "../../common/irq_ring.hpp"
#include "../../common/mouse_feed.hpp"
#include "../../common/serial.hpp"
#include "../../common/shell.hpp"
#include "../../common/shell_commands.hpp"
#include "../../common/shell_script.hpp"
#include "../../common/shell_window.hpp"
#include "../amiga_display.hpp"
#include "../bochs_vga.hpp"
#include "../apic.hpp"
#include "../boot_framebuffer.hpp"
#include "../boot_log.hpp"
#include "../g80/g80_display_api.hpp"
#include "../gfx_select.hpp"
#include "../hard_disks.hpp"
#include "../guest_map.hpp"
#include "../high_memory.hpp"
#include "../private_map.hpp"
#include "../clock.hpp"
#include "../code_region.hpp"
#include "../kheap.hpp"
#include "../failsafe.hpp"
#include "../panic.hpp"
#include "../fault_test.hpp"
#include "../percpu.hpp"
#include "../smp.hpp"
#include "../rtc.hpp"
#include "../task_cores.hpp"
#include "../task_switch.hpp"
#include "../usb_keyboard.hpp"
#include "../vram_window.hpp"

#include <new>

namespace hombre {

// With the chip set's display, further down.
void give_back_standard_soon();
// Whether a program has the copper on a list of its own.
bool program_copper_running();

namespace {

using m68k::ExitReason;

// The task whose 68000 code runs on this processor; 0 for none.
u32 running_task();

void monitor_pen_watch(void*, const u32* pen_rgb);

constexpr u64 page_size = 4096;
// Generated code; the translator starts over when it is full.
constexpr u64 code_region_bytes = 2ull << 20;
// Guest memory reaches far above 16 MiB, so addresses are 32 bits wide, as
// on a 68020 or later Amiga.
constexpr u32 address_mask = 0xFFFFFFFF;
// Physical memory the kernel keeps when the guest takes the rest, besides
// the display's shadow: the translator's code, task stacks, device buffers,
// disk images and the heap's growth come from it. It stays below 4 GiB,
// where some controllers need their buffers.
constexpr u64 kernel_reserve_bytes = 64ull << 20;
constexpr u64 kGuestAlignPages = (2ull << 20) / page_size;
static_assert((m68k::kChipBytes | m68k::kFastBytes) % (2u << 20) == 0);
// The guest is laid over at most this many runs of physical memory.
constexpr u32 kGuestRunCapacity = 32;
constexpr u64 kFourGiBPage = (4ull << 30) / page_size;
// The stack exec and dos start on; commands run on a stack dos allocates.
constexpr u32 boot_stack = 0x8000;
// A program owns the first megabyte, as a boot block's does: exec's memory
// begins above it, out of the way of a program that reads or writes low
// memory.
constexpr u32 free_start = 0x100000;

enum class BootMode : u8 { Command, BootBlock };
// A command runs as long as it needs, as a task does: one that runs on and
// on, as a demo does until a click, is ended from the system monitor.
constexpr u64 block_budget = ~0ull;

// The keyboard's usage codes that Ctrl turns into a control character.
constexpr u8 usage_key_c = 0x06;
constexpr u8 usage_key_d = 0x07;
constexpr u8 usage_key_backslash_us = 0x31;
constexpr u8 usage_key_backslash_iso = 0x32;
// The byte Ctrl+Backslash types, which ends a console's input.
constexpr u8 ctrl_backslash = 0x1C;
// The signals Ctrl+C and Ctrl+D send.
constexpr u32 sigbreakf_ctrl_c = 1u << 12;
constexpr u32 sigbreakf_ctrl_d = 1u << 13;
// The raw key codes NewMouse gives a notch of the wheel.
constexpr u8 kWheelUpCode = 0x7A;
constexpr u8 kWheelDownCode = 0x7B;
// The reports one poll takes from the keyboard or the mouse at most.
constexpr u32 poll_budget = 64;
// The keys a console holds until its reader takes them.
constexpr u32 key_queue_cap = 64;

// All the state is constant initialised, so it sits in .bss (or .data)
// without a constructor run.
//
// The machine programs run on, its translator and its chips.
constinit m68k::Machine machine{};
constinit m68k::Jit jit{};
constinit AmigaHardware amiga_hardware{};
// The kernel's memory.
constinit PhysAllocator* page_allocator = nullptr;

// The libraries and devices only start() sets up.
constinit TimerDevice timer_device{};
constinit ScsiDevice scsi_device{};
constinit ScsiDevice trackdisk_device{};
constinit CyberGraphics cybergraphics{};
constinit Utility utility{};
constinit GadTools gadtools{};
constinit ClickTab clicktab{};
constinit PictureDataType picture_datatype{};
constinit ImageDataType image_datatype{};
constinit Layers layers{};
constinit VersionLibrary version_library{};
constinit MathIeeeSingBasLibrary mathieeesingbas_library{};
constinit ExpansionLibrary expansion_library{};
constinit BattClockResource battclock{};
constinit KeymapLibrary keymap_library{};
constinit ConsoleDevice console_device{};
constinit Icon icon{};

// The libraries, devices and resources that other code calls too.
constinit Exec exec{};
constinit Dos dos{};
constinit Graphics graphics{};
constinit Intuition intuition{};
constinit Workbench workbench{};
constinit AudioDevice audio_device{};
constinit InputDevice input_device{};
constinit CiaResource cia_resource{};
constinit BsdSocket bsdsocket{};
constinit ConHandler con_handler{};

// The stacks of exec's tasks.
constinit TaskStacks task_stacks{};

// The front screen as graphics.library shows it, the display that draws it,
// and the pointer on it.
constinit DisplayState display{};
constinit AmigaDisplay amiga_display{};
constinit PointerState pointer{};
// The default Amiga screen; 0 until it is open.
constinit u32 amiga_screen = 0;
// Whether the Amiga display is up.
constinit volatile bool amiga_display_ready = false;
// The libraries and the boot shell's screen are up, so the boot task's end
// need not stop the machine.
constinit bool system_started = false;
// The machine is set up and the floppy model holds the drive images.
constinit bool floppy_model_live = false;
// A boot block is running and the host's keyboard and mouse drive the chips.
constinit bool boot_input_live = false;

// The mouse reports between the USB driver and poll_mouse, and the pointer
// as the monitor shows it: see MouseFeed for who owns what.
constinit MouseFeed<> mouse_feed{};
// The mouse buttons the last mouse report held.
constinit u8 raw_mouse_buttons = 0;
// The key slots of the last keyboard report seen.
constinit u8 prev_key_slots[KeyDecoder::kKeySlots]{};
// The one keyboard's decoder.
constinit KeyDecoder typed_decoder{};
// The same reports as Amiga raw key events, for windows that read keys.
constinit RawKeyTracker raw_tracker{};
// The same reports again, for the key that repeats while it is held.
constinit KeyRepeat key_repeat{};

// The polls the tasks have made, for the system monitor.
constinit volatile u32 task_polls = 0;

// The monitor's requests to suspend, resume or end tasks, and to have one
// processor or all run them, which the timer interrupt queues and exec takes
// one at a time.
constinit IrqRing<MonitorRequest, 4> rescue_requests{};
constinit SchedWatchdog watchdog{};
// A theme picked in the monitor, for the task side to apply through
// intuition. The interrupt only stores these; the boot store saves it from
// monitor_store.
constinit u8 theme_pending = 0;
constinit bool theme_requested = false;
// dos and intuition are up, so a requested theme can be applied.
constinit bool theme_system_ready = false;

// The chip set's display: the copper's last whole frame, the frame it was
// run for and its standard; which frame the drawing follows, the one the
// copper runs through or that last whole one, with the rows it has still to
// look at, and when the frame drawn came; and whether the window is the
// overscan one. The tick of the boot processor alone touches these. The
// frames and the tracker, too large for the kernel image, come from the heap
// with the Amiga display; without them nothing is shown.
constinit CopperFrame* copper_frame = nullptr;
constinit CopperFrame* copper_next = nullptr;
constinit WindowTracker* copper_window = nullptr;
constinit u64 copper_frame_number = ~0ull;
constinit VideoStandard copper_standard = VideoStandard::Pal;
constinit FrameDraw copper_draw{};
constinit u64 copper_frame_ready_us = 0;
constinit bool copper_overscan = false;
constinit u32 copper_overscan_program = 0;  // the program shown last
// Whether the display shows the chip set's picture. The boot processor's
// tick alone writes it.
constinit bool chipset_shown = false;
// What the chip set's display costs. The tick of the boot processor alone
// touches the meter, its counts for any processor aside.
constinit ChipsetMeter chipset_meter{};
// The span the meter counts: when it began, 0 for none, whether the monitor
// covered the display during it, and the core the program's task was last
// seen on; and whether the figures stand beside the picture. The same tick
// alone touches these.
constinit u64 chipset_span_start_us = 0;
constinit bool chipset_span_covered = false;
constinit i32 chipset_core = -1;
constinit bool chipset_note_shown = false;
// The figures of the last whole span shown, and whether there are any.
constinit ChipsetFigures chipset_figures{};
constinit bool chipset_figures_known = false;
// The frame the copper runs through now, with its number.
constinit CopperBeam copper_beam{};
constinit u64 copper_beam_frame = ~0ull;
// The standard of the frame the copper runs through now.
constinit VideoStandard copper_beam_standard = VideoStandard::Pal;
// The frame and line a processor last brought the copper up to, under the
// copper's lock.
constinit u64 caught_up_frame = ~0ull;
constinit u32 caught_up_line = 0;
// When the copper began to wait at a request a handler serves
// (CopperBeam::held), 0 while it runs; when the beam the handlers read
// began to lag (AmigaHardware::beam_lag_us), 0 while it does not; and the
// last frame whose vertical blank servers have begun. Under the copper's
// lock.
constinit u64 copper_held_since_us = 0;
constinit u64 beam_lag_since_us = 0;
constinit u64 vertb_served_frame = 0;
// The level of the program's handler the copper waits for, 0 while none.
// Under the copper's lock.
constinit u32 program_handler_level = 0;
// The processor that runs the handlers exec serves, ~0 while none runs;
// how the handler polls the beam; and when on the clock the copper began
// to wait for its next read, 0 while it does not (see
// follow_handler_read). Under the copper's lock.
constexpr u32 kNoHandlerCpu = ~0u;
constinit u32 handler_cpu = kNoHandlerCpu;
constinit BeamPoll handler_poll{};
constinit u64 handler_read_us = 0;
// Held around the copper's run through its frame and its passage to the
// next: the tick runs it on as the beam moves, and a processor that starts
// a blit or reads the beam position brings it up to the beam first
// (catch_up_beam).
constinit IrqSpinLock<> copper_beam_lock{};
// The lines whose collisions CLXDAT has had of the frame run_static_copper
// made, while that frame is the one drawn (static_frame_live). The beam's
// frames keep their own. Under the copper's lock.
constinit FrameCollisions static_collisions{};
constinit bool static_frame_live = false;
// The processor's blits as the copper's bitplane fetches see them run, in
// buffers from the heap: kBlitShadowWords words, as many as a processor's
// write runs at once (kWriteBlitWords), the largest blit BLTSIZE asks for,
// and room for kBlitShadowBlits blits, some frames' worth of a game's. An
// ECS Agnus's bigger blits run on in memory a tick at a time, which the
// fetches see as they go; the shadow keeps none of them
// (BlitShadow::record), which keeps the buffer at a size worth holding.
constexpr u32 kBlitShadowWords = kWriteBlitWords;
constexpr u32 kBlitShadowBlits = 512;
constinit BlitShadow blit_shadow{};
// A boot-block program owns the machine: its chip set picture stays shown
// even when it turns the copper off.
constinit bool machine_owns_display = false;
// Whether the running program's code is paced to the processor's clock:
// false while the processor is ticked for maximum speed, and the monitor
// may flip it while programs run.
constinit bool pacing_on = false;
// The program the pacing policy logged last, so that each is logged once.
// Written on several processors and zeroed from the interrupt; a lost
// update only logs a line twice.
constinit u32 last_paced_program = 0;
// The task that last wrote the copper's location or DMA registers, which
// gets them back from Hombre when it ends without giving them back itself.
constinit volatile u32 copper_owner = 0;
// The task whose View LoadView shows, 0 while the screens are shown. It
// gives the display back when it ends, as copper_owner does, but it leaves
// the chips to the system and so runs at full speed.
constinit volatile u32 view_owner = 0;
// The task that last wrote INTENA. While it runs, the interrupts it enabled
// there go to the handlers it put at the autovectors, until it ends.
constinit volatile u32 interrupt_owner = 0;
// The task that last wrote Paula's registers or DMACON's audio bits, whose
// sound stops when it ends.
constinit volatile u32 audio_owner = 0;
// INTENA as it was before a program first took the interrupts, which a
// program that ends with the interrupts gives back.
constinit volatile u16 system_intena = 0;
// The level 2 and 3 autovectors as the system keeps them, given back the
// same way.
constinit u32 system_level2_vector = 0;
constinit u32 system_level3_vector = 0;
// The same of levels 4 and 6.
constinit u32 system_level4_vector = 0;
constinit u32 system_level6_vector = 0;
// The processor's writes to INTENA and INTREQ, counted for exec, which
// calls a handler SetIntVector put in place again only after one when the
// handler left its request.
constinit u32 interrupt_writes = 0;
// Where the autovectors of the levels lie.
constexpr u32 kLevel2Vector = 0x68;
constexpr u32 kLevel3Vector = 0x6C;
constexpr u32 kLevel4Vector = 0x70;
constexpr u32 kLevel6Vector = 0x78;
constexpr u32 kAutovectorBase = 0x60;

// The sound counters of the span being counted, and when it began.
constinit AudioMeter audio_meter{};
constinit u64 audio_span_start_us = 0;
// The sound counters of the last full second, for the F11 figures.
constinit AudioFigures audio_figures{};
constinit bool audio_figures_known = false;
// Plays what programs have Paula's channels play, beside audio.device.
constinit PaulaMixer hardware_mixer{};

struct Console;

// What a shell's line editor callbacks look up from their context.
struct TypedShell {
    Console* console = nullptr;
};

bool run_in_new_shell(void* ctx, const char* command);
bool open_new_shell(void* ctx);

// One shell: its window, its console callbacks and buffers, its command
// process, and the line editor and builtins that run on it.
struct Console {
    ShellWindow shell;
    CsiFilter filter;
    u8 key_queue[key_queue_cap]{};
    u32 key_head = 0;
    u32 key_count = 0;
    bool mid_line = false;
    bool command_running = false;
    bool line_mode = false;
    bool input_wait = false;
    bool open = false;
    // The system monitor ended the shell at its prompt: it ends as EndCLI.
    bool end_requested = false;
    u8 index = 0;
    u32 process = 0;
    u32 cli = 0;
    Shell line_editor;
    // A command line the shell runs as it starts, as if typed.
    char first_line[Workbench::kMaxCommand]{};
    ShellCommands commands;
    TypedShell typed{};
    ShellHost host{};      // what its lines and scripts run through
    bool break_script = false;  // Ctrl+D asks a running script to stop
    // The system monitor ended a command of the script that runs: the
    // whole script stops.
    bool stop_script = false;
    // Where the next command's input and output go, from <, > and >>.
    char redirect_in[Shell::kMaxLine + 1]{};
    char redirect_out[Shell::kMaxLine + 1]{};
    bool redirect_append = false;
    u32 out_handle = 0;      // where builtins print, when not the console
    u32 capture_handle = 0;  // where a backquoted command's output goes
};

// The shells, too large for the kernel image, which must fit below the first
// memory the firmware keeps: start() puts them in pages. Empty until then.
struct Consoles {
    Console* at = nullptr;

    Console& operator[](u32 index) const { return at[index]; }
    Console* begin() const { return at; }
    Console* end() const { return at == nullptr ? at : at + Dos::kMaxConsoles; }
};

constinit Consoles consoles{};

// Puts the consoles in pages of their own. False without memory for them.
bool make_consoles(PhysAllocator& pages) {
    constexpr u64 count = (Dos::kMaxConsoles * sizeof(Console) + page_size - 1) / page_size;
    const u64 first = pages.alloc_pages(count);
    if (first == 0) {
        return false;
    }
    Console* const at = reinterpret_cast<Console*>(pages.to_ptr(first));
    for (u32 i = 0; i < Dos::kMaxConsoles; ++i) {
        new (at + i) Console{};
    }
    consoles.at = at;
    return true;
}

// The console the last keyboard report went to.
constinit u8 last_active_console = 0;

// A task that waits for what its console brings, as its shell at the prompt
// or as a reader of its input. It lies on that task's stack while the task
// waits, linked to the others.
struct ConsoleWaiter {
    u32 slot = 0;
    u32 task = 0;
    const Console* console = nullptr;
    bool prompt = false;
    ConsoleWaiter* next = nullptr;
};

constinit ConsoleWaiter* console_waiters = nullptr;
// Counts the waiters taken off the list.
constinit u64 console_waiters_gone = 0;

// Takes the waiters in [from, to) off the list.
void unlink_console_waiters(u64 from, u64 to) {
    for (ConsoleWaiter** link = &console_waiters; *link != nullptr;) {
        const u64 at = reinterpret_cast<u64>(*link);
        if (at >= from && at < to) {
            *link = (*link)->next;
            ++console_waiters_gone;
        } else {
            link = &(*link)->next;
        }
    }
}

// Whether what reached the serial log so far ends a line.
constinit bool serial_at_line_start = true;

void write_filtered(const char* text) {
    for (; *text != '\0'; ++text) {
        serial::write_char(printable_char(static_cast<u8>(*text)));
    }
}

// The native libraries' diagnostics, one line each. They can carry names
// from the guest, so they go through the printable filter.
void log_line(const char* line) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    write_filtered(line);
    serial::write_char('\n');
}

// Reads the keyboard and gives what it decodes to the console of the active
// window.
void poll_keys();

// Tells the program that owns INTENA at once that the hardware asks for an
// interrupt, instead of at the next tick.
void post_program_interrupt();

// The INTREQ lines, the vertical blank aside, whose handlers the program
// that owns INTENA takes itself; see program_handled_lines.
u16 program_handled_lines(u64 now_us);

// The keyboard, mouse and joystick reach the chips while a boot block has
// them, or a normal program has taken the display or the level 2 vector.
bool chip_input_wanted() {
    if (boot_input_live || cia_resource.keyboard_taken()) {
        return true;
    }
    u32 handler = 0;
    if (machine.mem.read32(kLevel2Vector, handler) && handler != 0 &&
        handler != system_level2_vector && handler != kSystemHandler) {
        return true;
    }
    return program_copper_running();
}

// Whether the system still takes the interrupts of the level whose
// autovector is at vector, system the system's own handler there: no
// program put its own handler there, took every interrupt with INTENA's
// master bit or holds them off with a lasting Disable.
bool system_keeps_level(u32 vector, u32 system) {
    u32 handler = 0;
    if (machine.mem.read32(vector, handler) && handler != 0 && handler != system &&
        handler != kSystemHandler) {
        return false;
    }
    if (interrupt_owner != 0 &&
        (amiga_hardware.custom().intena() & CustomChips::kMasterEnable) == 0) {
        return false;
    }
    return !exec.interrupts_held_off(clock_us());
}

// Whether the system's keyboard reads the keys the chips get as well: on an
// Amiga keyboard.device takes them from CIA-A's serial port for input.device,
// its handlers, Intuition and the shells, while a program that shows its own
// copper list leaves the keyboard's interrupt to it. A program that takes
// that interrupt from ciaa.resource, the level 2 autovector, or every
// interrupt with INTENA's master bit has the keys alone, as has a boot
// block, which has no system to read them.
bool system_reads_chip_keys() {
    if (boot_input_live || cia_resource.keyboard_taken()) {
        return false;
    }
    return system_keeps_level(kLevel2Vector, system_level2_vector);
}

// Whether the system's input.device reads the mouse the chips get as well:
// on an Amiga its vertical blank interrupt takes the moves from JOY0DAT's
// counters and the buttons from CIA-A and POTGO for its handlers and
// Intuition, while a program that shows its own copper list and reads
// JOY0DAT itself leaves that interrupt to the system. A program that takes
// the level 3 autovector or every interrupt has the mouse alone, as has a
// boot block, which has no system to read it.
bool system_reads_chip_mouse() {
    return !boot_input_live && system_keeps_level(kLevel3Vector, system_level3_vector);
}

// Brings the chips' input in line with what the programs now own: a program
// that gives the display and the level 2 vector back hands the keyboard,
// mouse and joystick to intuition again, with the stick released.
void follow_chip_input() {
    const bool live = chip_input_wanted();
    if (!live) {
        amiga_hardware.set_joystick(false, false, false, false);
        amiga_hardware.set_joystick_fire(false);
    }
    amiga_hardware.set_chip_input(live);
}

// What a program writes to a console. Newlines and tabs are kept.
void console_write(void* ctx, const u8* data, u32 bytes) {
    Console& c = *static_cast<Console*>(ctx);
    for (u32 i = 0; i < bytes; ++i) {
        const u8 ch = data[i];
        serial::write_char(ch == '\n' || ch == '\t' ? static_cast<char>(ch) : printable_char(ch));
        serial_at_line_start = ch == '\n';
        c.mid_line = ch != '\n';
    }
    if (c.shell.is_open()) {
        c.shell.write(data, bytes);
    }
    if (c.command_running) {
        poll_keys();
    }
}

void fail(const char* reason) {
    serial::write("m68k: ");
    serial::write(reason);
    serial::write("\n");
}

// Notes the autovectors as the system has them, which a program that takes
// the interrupts gives back.
void keep_system_vectors() {
    native::Bus bus(machine);
    system_level2_vector = bus.r32(kLevel2Vector);
    system_level3_vector = bus.r32(kLevel3Vector);
    system_level4_vector = bus.r32(kLevel4Vector);
    system_level6_vector = bus.r32(kLevel6Vector);
}

// Points one of the copper's location registers, high being its first word,
// at list, whole: a frame that begins meanwhile takes no half of it.
void point_copper(u32 high, u32 list) {
    CustomChips& chips = amiga_hardware.custom();
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    chips.write_word(high, static_cast<u16>(list >> 16));
    chips.write_word(high + 2, static_cast<u16>(list));
    copper_beam_lock.unlock(saved);
}

// COP1LC at the system's list and COP2LC at the empty one it jumps to.
void point_copper_at_system() {
    point_copper(CustomChips::COP1LCH, graphics.system_copper_list());
    point_copper(CustomChips::COP2LCH, graphics.system_view_list());
}

// The sprite pointers as the system's list loads them each frame.
void point_sprites_at_blank() {
    const u32 blank = graphics.system_blank_sprite();
    if (blank == 0) {
        return;
    }
    for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
        amiga_hardware.custom().set_sprpt(sprite, blank);
    }
}

// The sprites once a program has left the display: none armed, as the
// system's sprite DMA leaves them within a frame.
void put_sprites_away() {
    for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
        amiga_hardware.custom().write_word(CustomChips::SPR0CTL + sprite * 8, 0);
    }
    point_sprites_at_blank();
}

// The registers a View or a program sets for its own mode, back as they are
// from reset: a program that takes the display later may count on them.
void put_modes_away() {
    CustomChips& chips = amiga_hardware.custom();
    chips.write_word(CustomChips::FMODE, 0);
    chips.write_word(CustomChips::BPLCON2, 0x0024);
    chips.write_word(CustomChips::BPLCON3, 0x0C00);
    chips.write_word(CustomChips::BPLCON4, 0x0011);
}

// LoadView: COP2LC follows the view, to the copper list of a program's or
// to the system's end, and with that the system's standard comes back if
// the program has no list left. A program that shows a view for every frame
// changes only the list.
void view_loaded(void*, u32 list) {
    const u32 view = list != 0 ? list : graphics.system_view_list();
    if (view == 0) {
        return;
    }
    view_owner = list != 0 ? running_task() : 0;
    if (amiga_hardware.custom().cop2lc() == view) {
        return;
    }
    point_copper(CustomChips::COP2LCH, view);
    give_back_standard_soon();
    follow_chip_input();
}

// WaitBlit: whether a big blit a processor started still has rows for the
// tick to run.
bool blit_rows_left(void*) {
    return amiga_hardware.custom().processor_blit_running();
}

// The copper and DMA as the system has them on an Amiga: the system's list
// at COP1LC and the display's DMA on.
void start_system_copper() {
    constexpr u16 kBitplaneDma = 0x0100;
    constexpr u16 kBlitterDma = 0x0040;
    constexpr u16 kSystemDma = CustomChips::kSetClear | CustomChips::kDmaEnable |
                               CustomChips::kCopperDma | kBitplaneDma | kBlitterDma |
                               CustomChips::kSpriteDma;
    point_copper_at_system();
    point_sprites_at_blank();
    amiga_hardware.custom().write_word(CustomChips::DMACON, kSystemDma);
}

// Opens the default Amiga screen, when there is a framebuffer. Nothing is
// drawn yet: a failure is logged and leaves the kernel's text console as the
// display.
void open_amiga_screen(const BootInfo& info) {
    if (info.fb.phys == 0) {
        return;
    }
    // The HOMBRE modes fit this framebuffer and the fast memory there is.
    display_modes::configure_hombre(static_cast<u32>(info.fb.width),
                                    static_cast<u32>(info.fb.height),
                                    machine.mem.ram_size > m68k::kChipBytes
                                        ? machine.mem.ram_size - m68k::kChipBytes
                                        : 0);
    if (!graphics.init(machine, exec, display) ||
        !intuition.init(machine, exec, graphics, display) ||
        !gadtools.init(machine, exec, graphics) ||
        !cybergraphics.init(machine, exec, graphics)) {
        fail("graphics init failed");
        return;
    }
    theme_system_ready = true;
    graphics.set_video_memory(vram_video_memory());
    graphics.set_view_loaded(&view_loaded, nullptr);
    graphics.set_blitter_busy(&blit_rows_left, nullptr);
    // datatypes/picture.datatype, unless the disk has a newer one.
    if (!picture_datatype.init(machine, exec, graphics, intuition)) {
        fail("picture.datatype failed");
    }
    // png.datatype, jpeg.datatype and ilbm24.datatype, the picture
    // subclasses of the disk's MultiView.
    if (!image_datatype.init(machine, exec, intuition, dos)) {
        fail("image datatypes failed");
    }
    start_system_copper();
    layers.set_graphics(graphics);
    console_device.set_display(graphics, intuition);
    con_handler.init(machine, exec, intuition, console_device, keymap_library);
    dos.set_con_handler(&con_handler);
    intuition.set_clock(&clock_us);
    intuition.set_keymap_library(&keymap_library);
    splash_progress(8, kSplashKernelSteps);
    intuition.set_gadget_renderer(&GadTools::render_gadget, &gadtools);
    intuition.set_gadget_release(&GadTools::release_gadget);
    intuition.set_gadget_press(&GadTools::press_gadget);
    intuition.set_gadget_prop_code(&GadTools::prop_gadget_moved);
    intuition.set_gadget_wheel(&GadTools::wheel_gadget);
    intuition.set_pen_watch(&monitor_pen_watch, nullptr);
    gadtools.set_intuition(&intuition);
    if (!clicktab.init(machine, exec, intuition, graphics)) {
        fail("clicktab.gadget init failed");
        return;
    }
    constexpr char title[] = "Hombre Workbench";
    const u32 new_screen = exec.alloc_mem(ndk::NewScreen_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 title_at = exec.alloc_mem(sizeof(title), ndk::MEMF_PUBLIC);
    if (new_screen == 0 || title_at == 0) {
        fail("no memory for the screen");
        return;
    }
    native::Bus bus(machine);
    for (u32 i = 0; i < sizeof(title); ++i) {
        bus.w8(title_at + i, static_cast<u8>(title[i]));
    }
    // The standard size: the mode's own, 640x512 on the PAL machine.
    bus.w16(new_screen + ndk::ns_Width, 0xFFFF);
    bus.w16(new_screen + ndk::ns_Height, 0xFFFF);
    bus.w16(new_screen + ndk::ns_Depth, 8);
    bus.w16(new_screen + ndk::ns_Type, ndk::CUSTOMSCREEN);
    bus.w32(new_screen + ndk::ns_DefaultTitle, title_at);
    amiga_screen = bus.ok() ? intuition.open_screen(new_screen, 0) : 0;
    exec.free_mem(new_screen, ndk::NewScreen_SIZEOF);
    exec.free_mem(title_at, sizeof(title));
    if (amiga_screen == 0) {
        fail("could not open the screen");
        return;
    }
    intuition.set_default_screen(amiga_screen);
    serial::write("intuition: screen opened ");
    serial::write_dec(bus.r16(amiga_screen + ndk::sc_Width));
    serial::write("x");
    serial::write_dec(bus.r16(amiga_screen + ndk::sc_Height));
    serial::write("\n");
    splash_progress(9, kSplashKernelSteps);
}

// The pointer in pixels of the front screen, whatever size its mode has.
i32 pointer_screen_x() {
    return pointer.screen_x(display.mode_width);
}

i32 pointer_screen_y() {
    return pointer.screen_y(display.mode_height);
}

// The feed learns the pointer as Intuition knows it, and whether the shown
// pointer may run ahead of it: not while input handlers see the mouse.
void follow_pointer() {
    mouse_feed.follow(this_cpu().cpu_id, pointer, !input_device.chain_active());
}

// Where the pointer shows, in pixels of the front screen.
AmigaDisplay::PointerAt shown_pointer_at() {
    const MouseFeed<>::Position shown = mouse_feed.shown();
    const PointerState at(pointer.width(), pointer.height(), shown.x, shown.y);
    return AmigaDisplay::PointerAt{at.screen_x(display.mode_width),
                                   at.screen_y(display.mode_height)};
}

// The copy of the front screen's planes, to find what programs write into
// them: a 640 by 512 screen of six planes fits.
constexpr u64 kPlaneCopyBytes = 256 * 1024;

// The kernel's own screens follow the scan-out: a failure's boot log or
// the sad disk drawn in the loader's mode would not match what the panel
// shows once a program has changed the mode.
void follow_scanout(const Framebuffer& fb) {
    set_scanout_framebuffer(fb);
    boot_log::set_screen(fb);
}

bool g84_set_mode(u32 width, u32 height, Framebuffer& out) {
    if (!g80::g80_display_set_mode(width, height, out)) {
        return false;
    }
    follow_scanout(out);
    return true;
}

bool bochs_set_mode(u32 width, u32 height, Framebuffer& out) {
    if (!bochs_vga_set_mode(width, height, out)) {
        return false;
    }
    follow_scanout(out);
    return true;
}

// The memory the chip set's display draws from.
void make_chipset_frames() {
    copper_frame = new (std::nothrow) CopperFrame{};
    copper_next = new (std::nothrow) CopperFrame{};
    copper_window = new (std::nothrow) WindowTracker{};
    blit_shadow.set_buffer(new (std::nothrow) u16[kBlitShadowWords], kBlitShadowWords,
                           new (std::nothrow) BlitShadow::Blit[kBlitShadowBlits],
                           kBlitShadowBlits);
}

// Hands the framebuffer to the Amiga display: the boot log stops drawing,
// though its ring keeps recording, and the screen, when there is one, is
// painted in full. Without a screen the system's view stays blank until a
// program takes the copper.
void start_amiga_display(const BootInfo& info, u32 screen) {
    boot_log::stop_drawing();
    splash_progress(kSplashKernelSteps, kSplashKernelSteps);
    splash_end();
    Framebuffer fb = make_framebuffer(info);
    const bool native_display = gfx_select::take_over_display(make_framebuffer(info), fb);
    if (native_display) {
        follow_scanout(fb);
    }
    // The shadow lets the pointer move without redrawing the screen under
    // it, and holds the chip set's picture until it is presented; the dirty
    // bytes mark the rows it changed. A larger mode an adapter switches to
    // goes without it.
    const u64 shadow_pixels = u64{fb.width()} * fb.height();
    const u64 shadow_rows = fb.height();
    amiga_display.set_shadow(new (std::nothrow) u32[shadow_pixels], shadow_pixels,
                             new (std::nothrow) u8[shadow_rows], shadow_rows);
    amiga_display.init(fb);
    amiga_display.set_plane_copy(new (std::nothrow) u8[kPlaneCopyBytes], kPlaneCopyBytes);
    make_chipset_frames();
    if (native_display) {
        amiga_display.set_mode_switch(&g84_set_mode);
    } else if (bochs_vga_present()) {
        amiga_display.set_mode_switch(&bochs_set_mode);
    }
    pointer.init(kPointerGridWidth, kPointerGridHeight, kPointerGridWidth / 2,
                 kPointerGridHeight / 2);
    follow_pointer();
    if (screen != 0) {
        amiga_display.move_pointer_to(machine, screen, &shown_pointer_at);
    }
    display.sink = amiga_display.sink();
    display.plane_hold = amiga_display.plane_hold();
    amiga_display.follow_pointer_shape(display);
    if (screen != 0) {
        intuition.screen_to_front(screen);
    }
    amiga_display_ready = true;
    if (screen != 0 && usb_mouse_present()) {
        amiga_display.set_pointer_visible(machine, screen, true);
    }
}

void show_amiga_screen(const BootInfo& info) {
    start_amiga_display(info, amiga_screen);
}

void log_mouse_buttons(const char* prefix, u8 mask, i32 x, i32 y) {
    for (u32 bit = 0; bit < 3; ++bit) {
        if ((mask & (1u << bit)) == 0) {
            continue;
        }
        serial::write(prefix);
        serial::write_dec(bit + 1);
        serial::write(" at ");
        serial::write_dec(static_cast<u64>(x));
        serial::write(",");
        serial::write_dec(static_cast<u64>(y));
        serial::write("\n");
    }
}

// The draw times and poll intervals of a kernel built with HOMBRE_TRACE_POINTER.
PointerTrace pointer_trace;

void draw_moved_pointer() {
    const u64 start_us = kPointerTrace ? clock_us() : 0;
    amiga_display.move_pointer_to(machine, intuition.front_screen(), &shown_pointer_at);
    if constexpr (kPointerTrace) {
        if (pointer_trace.moved(clock_us() - start_us)) {
            char line[PointerTrace::kLineBytes];
            pointer_trace.take_line(line, sizeof(line));
            serial::write(line);
        }
    }
}

void flush_mouse_move() {
    draw_moved_pointer();
    intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(), 0, 0, true);
}

// Logs what part of its text a shell's window shows.
void on_shell_view(void*, u32 view) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: view ");
    serial::write_dec(view);
    serial::write("\n");
}

// The AmigaDOS time: the real-time clock read once, advanced by the TSC
// clock. Without a readable clock DateStamp stays at the start of 1978.
u64 dos_now_ticks() {
    return timer_device.sys_time_us() / 20000;
}

void start_dos_clock() {
    CivilTime now{};
    if (!rtc_read(now)) {
        serial::write("clock: no real-time clock\n");
        return;
    }
    const DosStamp stamp = dos_stamp_from_civil(now);
    const u64 boot_dos_ticks =
        (static_cast<u64>(stamp.days) * 1440 + stamp.minutes) * 3000 + stamp.ticks;
    const u64 boot_clock_us = clock_us();
    timer_device.set_sys_time_us(boot_dos_ticks * 20000, boot_clock_us);
    battclock.set_time(static_cast<u32>(boot_dos_ticks / 50));
    dos.set_clock(&dos_now_ticks);
    serial::write("clock: ");
    serial::write_dec(now.year);
    serial::write("-");
    serial::write_dec(now.month);
    serial::write("-");
    serial::write_dec(now.day);
    serial::write(" ");
    serial::write_dec(now.hour);
    serial::write(":");
    serial::write_dec(now.minute);
    serial::write("\n");
}

void flush_wheel(i32 wheel) {
    if (wheel == 0) {
        return;
    }
    const u32 win = intuition.window_under(pointer_screen_x(), pointer_screen_y());
    for (Console& c : consoles) {
        if (win != 0 && c.open && c.shell.is_open() && c.shell.window() == win) {
            c.shell.scroll_by(3 * wheel);
            return;
        }
    }
    intuition.wheel_event(wheel);
}

// The qualifier bits of the mouse buttons held.
u16 button_qualifier(u8 buttons) {
    u16 q = 0;
    q |= (buttons & kMouseLeft) != 0 ? ndk::IEQUALIFIER_LEFTBUTTON : 0;
    q |= (buttons & kMouseRight) != 0 ? ndk::IEQUALIFIER_RBUTTON : 0;
    q |= (buttons & kMouseMiddle) != 0 ? ndk::IEQUALIFIER_MIDBUTTON : 0;
    return q;
}

// What PeekQualifier reports: the keyboard and the mouse as they are.
void update_peek_qualifier() {
    input_device.set_qualifier(raw_tracker.qualifier() | button_qualifier(raw_mouse_buttons));
}

// A mouse report as input.device's events: a move, each button that
// changed, then the wheel as the raw keys NewMouse gives it, a notch each.
void submit_mouse_sample(const MouseSample& sample) {
    const u16 keys = raw_tracker.qualifier();
    u8 buttons = raw_mouse_buttons;
    if (sample.dx != 0 || sample.dy != 0) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWMOUSE;
        e.code = ndk::IECODE_NOBUTTON;
        e.qualifier = keys | button_qualifier(buttons) | ndk::IEQUALIFIER_RELATIVEMOUSE;
        e.x = static_cast<i16>(sample.dx);
        e.y = static_cast<i16>(sample.dy);
        input_device.submit(e);
    }
    constexpr struct {
        u8 bit;
        u16 code;
    } kButtons[] = {{kMouseLeft, ndk::IECODE_LBUTTON},
                    {kMouseRight, ndk::IECODE_RBUTTON},
                    {kMouseMiddle, ndk::IECODE_MBUTTON}};
    for (const auto& button : kButtons) {
        if (((sample.buttons ^ buttons) & button.bit) == 0) {
            continue;
        }
        buttons ^= button.bit;
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWMOUSE;
        e.code = static_cast<u16>(button.code |
                                  ((buttons & button.bit) == 0 ? ndk::IECODE_UP_PREFIX : 0));
        e.qualifier = keys | button_qualifier(buttons) | ndk::IEQUALIFIER_RELATIVEMOUSE;
        input_device.submit(e);
    }
    for (i32 n = sample.wheel; n != 0; n += n > 0 ? -1 : 1) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = n > 0 ? kWheelUpCode : kWheelDownCode;
        e.qualifier = keys | button_qualifier(buttons);
        input_device.submit(e);
    }
}

void poll_mouse() {
    if constexpr (kPointerTrace) {
        pointer_trace.poll(clock_us());
    }
    follow_chip_input();
    usb_mouse_service();
    MouseSample samples[poll_budget];
    const u32 count = mouse_feed.take(this_cpu().cpu_id, &usb_mouse_take, samples, poll_budget);
    const bool chip_input = chip_input_wanted();
    const bool system_reads = !chip_input || system_reads_chip_mouse();
    bool moved = false;
    i32 wheel = 0;
    for (u32 i = 0; i < count; ++i) {
        MouseSample sample = samples[i];
        if (chip_input) {
            amiga_hardware.move_mouse(sample.dx, sample.dy);
        }
        if (!system_reads) {
            // Only the buttons the system has down that went up reach it,
            // so that none stays down for it.
            const u8 held = raw_mouse_buttons;
            sample = MouseSample{};
            sample.buttons = static_cast<u8>(held & samples[i].buttons);
            if (sample.buttons == held) {
                continue;
            }
        }
        if (input_device.chain_active()) {
            submit_mouse_sample(sample);
            raw_mouse_buttons = sample.buttons;
            update_peek_qualifier();
            continue;
        }
        raw_mouse_buttons = sample.buttons;
        update_peek_qualifier();
        const PointerState::Update update = pointer.apply(sample);
        if (update.moved) {
            moved = true;
        }
        wheel += update.wheel;
        if (update.pressed != 0 || update.released != 0) {
            if (moved) {
                flush_mouse_move();
                moved = false;
            }
            if (wheel != 0) {
                flush_wheel(wheel);
                wheel = 0;
            }
            intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(),
                                    update.pressed, update.released, false);
            log_mouse_buttons("mouse: down ", update.pressed, pointer_screen_x(),
                              pointer_screen_y());
            log_mouse_buttons("mouse: up ", update.released, pointer_screen_x(),
                              pointer_screen_y());
        }
    }
    follow_pointer();
    if (moved) {
        flush_mouse_move();
    }
    if (wheel != 0) {
        flush_wheel(wheel);
    }
}

// The console of the active window: its shell's console, or the console
// whose process opened the window; the last console keys went to when there
// is no such console.
Console& active_console() {
    const u32 window = intuition.active_window();
    if (window != 0) {
        for (Console& c : consoles) {
            if (c.open && c.shell.window() == window) {
                return c;
            }
        }
        const u32 owner = intuition.window_owner(window);
        for (Console& c : consoles) {
            if (owner != 0 && c.open && c.process == owner) {
                return c;
            }
        }
    }
    Console& last = consoles[last_active_console];
    return last.open ? last : consoles[0];
}

// True when a Ready task wants the CPU rather than a key. With several
// processors only a task this one may take counts: another's runs only once
// this one lets the lock go, as it does when it halts.
bool other_task_ready() {
    const Scheduler& sched = exec.scheduler();
    return sched.find_ready([&](u32 id, const Scheduler::Slot& slot) {
        if (exec.multiprocessor() && !sched.may_take_now(static_cast<i32>(id))) {
            return false;
        }
        for (const Console& c : consoles) {
            if (c.open && (c.line_mode || c.input_wait) && slot.task_addr == c.process) {
                return false;  // it waits for a key
            }
        }
        return true;
    }) >= 0;
}

constinit bool made_room = false;

// Whether the boot shell is to move out of the Workbench's way.
bool wants_room(const Console& c) {
    return !made_room && c.index == 0 && workbench.desktop_open() && c.shell.is_open();
}

// The boot shell opens over the whole screen. Once the Workbench desktop
// is up, it moves to the lower part of the screen, so the volume icons and
// drawer windows are in view.
void make_room_for_workbench(Console& c) {
    if (!wants_room(c)) {
        return;
    }
    made_room = true;
    const u32 window = c.shell.window();
    native::Bus bus(machine);
    const u32 screen = intuition.window_screen(window);
    if (screen == 0) {
        return;
    }
    const i32 width = static_cast<i32>(bus.r16(screen + ndk::sc_Width));
    const i32 height = static_cast<i32>(bus.r16(screen + ndk::sc_Height));
    const i32 shell_height = height / 3;
    intuition.size_window_to(window, width - 80, shell_height);
    intuition.move_window_to(window, 0, height - shell_height);
}

// Halts the processor until an interrupt. With several processors the lock is
// dropped meanwhile.
void wait_for_interrupt() {
    if (!exec.idle_unlocked()) {
        idle_wait();
    }
}

// The close gadget of its window, or an End from the system monitor while
// it waits at its prompt, ends a shell as EndCLI does. A command that runs
// finishes first.
bool shell_closing(const Console& c) {
    return c.end_requested || c.shell.close_requested();
}

// Whether a task that waits on the console has something to go on with: keys,
// or no keyboard can come, and for the shell at its prompt its end or a
// move of its window.
bool console_has_news(const Console& c, bool prompt) {
    if (c.key_count > 0 || !usb_keyboard_possible()) {
        return true;
    }
    return prompt && (shell_closing(c) || (c.index != 0 && !c.shell.is_open()) ||
                      wants_room(c));
}

// Signals each task whose wait on its console is over.
void wake_console_waiters() {
    for (ConsoleWaiter* waiter = console_waiters; waiter != nullptr; waiter = waiter->next) {
        const Scheduler::Slot& s = exec.scheduler().slot(waiter->slot);
        // A task removed while it waited stays listed until its stack goes.
        if (s.task_addr != waiter->task || s.state == TaskState::Removed ||
            !console_has_news(*waiter->console, waiter->prompt)) {
            continue;
        }
        const u64 gone = console_waiters_gone;
        exec.signal_task(waiter->task, ndk::SIGF_SINGLE);
        // A patch of Signal may have ended waits: the next poll sees to the
        // rest.
        if (gone != console_waiters_gone) {
            return;
        }
    }
}

// The wait of a task that cannot block where it is. It gives other tasks the CPU
// while one wants it; with only shells waiting at their prompts left, one yield
// lets another shell run before this task halts, so two idle shells do not
// switch to each other forever.
void yield_for_work(const Console& c) {
    // Waiting for a key is the Wait of an Amiga program, which lets
    // input.device's task run under Forbid too: the keys come through it.
    // A task in the middle of a pass has taken its events off the queue
    // and runs for the rest of the batch, the sink included.
    if ((input_device.has_pending() || input_device.in_pass()) &&
        exec.let_run(input_device.task())) {
        return;
    }
    if (intuition.input_pending() && exec.let_run(intuition.input_task())) {
        return;
    }
    if (exec.yield_in_native() && (c.key_count > 0 || other_task_ready())) {
        return;
    }
    wait_for_interrupt();
}

// Waits, for at most us, until the console has something for the running task:
// prompt for its shell at the prompt. The task blocks as in a Wait, and so
// costs nothing until the first processor's poll signals it.
void wait_for_work(const Console& c, bool prompt, u64 us = ~u64{0}) {
    if (console_has_news(c, prompt)) {
        return;
    }
    const i32 slot = exec.scheduler().current();
    if (slot >= 0) {
        ConsoleWaiter waiter{static_cast<u32>(slot),
                             exec.scheduler().slot(static_cast<u32>(slot)).task_addr, &c, prompt,
                             console_waiters};
        console_waiters = &waiter;
        const bool waited = exec.await_signals(ndk::SIGF_SINGLE, us);
        const u64 at = reinterpret_cast<u64>(&waiter);
        unlink_console_waiters(at, at + 1);
        if (waited) {
            return;
        }
    }
    yield_for_work(c);
}

void key_queue_clear(Console& c) {
    c.key_head = 0;
    c.key_count = 0;
}

void key_queue_push(Console& c, u8 ch) {
    if (c.key_count >= key_queue_cap) {
        return;
    }
    c.key_queue[(c.key_head + c.key_count) % key_queue_cap] = ch;
    ++c.key_count;
}

bool key_queue_pop(Console& c, u8& out) {
    if (c.key_count == 0) {
        return false;
    }
    out = c.key_queue[c.key_head];
    c.key_head = (c.key_head + 1) % key_queue_cap;
    --c.key_count;
    return true;
}

// A filtered keyboard byte: bytes wait in the console's queue for its shell
// loop or its console input, while scrolling and line editing act at once.
void handle_decoded_byte(Console& c, u8 raw) {
    u8 out = 0;
    const ConsoleKey key = c.filter.feed(raw, out);
    switch (key) {
    case ConsoleKey::Byte:
        key_queue_push(c, out);
        break;
    case ConsoleKey::RowUp:
        c.shell.scroll_by(1);
        break;
    case ConsoleKey::RowDown:
        c.shell.scroll_by(-1);
        break;
    case ConsoleKey::PageUp: {
        const u32 rows = c.shell.rows();
        const i32 step = rows > 1 ? static_cast<i32>(rows - 1) : 0;
        c.shell.scroll_by(step);
        break;
    }
    case ConsoleKey::PageDown: {
        const u32 rows = c.shell.rows();
        const i32 step = rows > 1 ? static_cast<i32>(rows - 1) : 0;
        c.shell.scroll_by(-step);
        break;
    }
    case ConsoleKey::Top:
        c.shell.scroll_to_top();
        break;
    case ConsoleKey::Bottom:
        c.shell.scroll_to_bottom();
        break;
    case ConsoleKey::HistoryUp:
        if (c.line_mode) {
            c.line_editor.history_up();
        }
        break;
    case ConsoleKey::HistoryDown:
        if (c.line_mode) {
            c.line_editor.history_down();
        }
        break;
    case ConsoleKey::CursorLeft:
        if (c.line_mode) {
            c.line_editor.cursor_left();
        }
        break;
    case ConsoleKey::CursorRight:
        if (c.line_mode) {
            c.line_editor.cursor_right();
        }
        break;
    case ConsoleKey::None:
    case ConsoleKey::Swallowed:
        break;
    }
}

bool slots_have_key(const u8* slots, u8 usage) {
    for (usize i = 0; i < KeyDecoder::kKeySlots; ++i) {
        if (slots[i] == usage) {
            return true;
        }
    }
    return false;
}

// True when the active window reads its keys as IDCMP messages: it asks for
// them and is not the window of a shell, whose keys go to its console.
bool active_window_reads_keys() {
    const u32 window = intuition.active_window();
    for (const Console& c : consoles) {
        if (c.open && c.shell.window() == window) {
            return false;
        }
    }
    return intuition.wants_keys(window);
}

// A typed byte of a key that is no Ctrl combination: a string gadget being
// edited takes it, else the active console unless its window reads keys as
// IDCMP messages. An active BOOPSI gadget takes the raw key instead, so the
// byte goes nowhere.
void deliver_typed(Console& c, const u8* chars, usize count, bool window_reads_keys) {
    if (intuition.gadget_has_keys()) {
        return;
    }
    if (intuition.string_active()) {
        for (usize k = 0; k < count; ++k) {
            intuition.string_key(chars[k]);
        }
    } else if (!window_reads_keys) {
        for (usize k = 0; k < count; ++k) {
            handle_decoded_byte(c, chars[k]);
        }
    }
}

// A newly pressed key under Ctrl: Ctrl+C signals the console's shell
// process, Ctrl+D asks its script to stop, Ctrl+\ ends its console input.
void ctrl_key(Console& c, u8 usage, u8 modifiers) {
    if (usage == usage_key_c) {
        if (c.command_running) {
            exec.signal_task(c.process, sigbreakf_ctrl_c);
        }
    } else if (usage == usage_key_d) {
        c.break_script = true;
        if (c.command_running) {
            exec.signal_task(c.process, sigbreakf_ctrl_d);
        }
    } else if (usage == usage_key_backslash_us || usage == usage_key_backslash_iso ||
               keymap_se(usage, modifiers, false) == '\\') {
        key_queue_push(c, ctrl_backslash);
    }
}

// The keys of a report as input.device's events: the raw key events, then
// each new key the Amiga keyboard has no code for, which only types bytes.
void submit_keys(const u8* report, const RawKeyEvent* events, usize event_count) {
    for (usize k = 0; k < event_count; ++k) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = events[k].code;
        e.qualifier = events[k].qualifier | button_qualifier(raw_mouse_buttons);
        input_device.submit(e);
    }
    const u8* slots = report + 2;
    for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
        const u8 usage = slots[s];
        if (usage <= 1 || hid_to_amiga(usage) != kNoAmigaKey ||
            slots_have_key(prev_key_slots, usage)) {
            continue;
        }
        u8 seq[KeyDecoder::kMaxBytesPerKey];
        if (KeyDecoder::decode(usage, report[0], false, seq) != 0) {
            input_device.submit_host_key(usage, report[0]);
        }
    }
}

// What reaches the shells and Intuition once input.device's handlers are
// done with an event, as poll_keys and poll_mouse hand it them without
// handlers.
void input_event(void*, const InputEventData& e) {
    // input.device's task never waits here for a lock: input behind this event
    // would wait with it.
    const NoWait no_wait(exec);
    if (e.ie_class == InputDevice::kClassHostKey) {
        Console& c = active_console();
        last_active_console = c.index;
        const u8 usage = static_cast<u8>(e.code);
        const u8 modifiers = static_cast<u8>(e.qualifier);
        if ((modifiers & (kModLCtrl | kModRCtrl)) != 0) {
            return;
        }
        u8 seq[KeyDecoder::kMaxBytesPerKey];
        const usize count = KeyDecoder::decode(usage, modifiers, false, seq);
        deliver_typed(c, seq, count, active_window_reads_keys());
        return;
    }
    if (e.ie_class == ndk::IECLASS_RAWKEY) {
        const u8 code = static_cast<u8>(e.code);
        if (code == kWheelUpCode || code == kWheelDownCode) {
            flush_wheel(code == kWheelUpCode ? 1 : -1);
            return;
        }
        if ((code & kAmigaKeyUp) != 0 &&
            ((code & ~kAmigaKeyUp) == kWheelUpCode || (code & ~kAmigaKeyUp) == kWheelDownCode)) {
            return;
        }
        Console& c = active_console();
        last_active_console = c.index;
        const u16 qualifier = e.qualifier;
        intuition.set_qualifier(qualifier & 0x00FF);
        const bool window_reads_keys = active_window_reads_keys();
        // A menu's command key is Intuition's alone: it types nothing.
        const bool command = intuition.is_command_key(code, qualifier);
        if ((qualifier & kQualControl) != 0 && !command) {
            if ((code & kAmigaKeyUp) == 0 && (qualifier & kQualRepeat) == 0) {
                ctrl_key(c, amiga_to_hid(code), hid_modifiers(qualifier));
            }
        } else if (!command) {
            u8 seq[KeyDecoder::kMaxBytesPerKey];
            const usize count = raw_key_bytes(code, qualifier, seq);
            deliver_typed(c, seq, count, window_reads_keys);
        }
        if (command || intuition.gadget_has_keys() ||
            (window_reads_keys && !intuition.string_active())) {
            intuition.raw_key(code, qualifier);
        }
        return;
    }
    if (e.ie_class != ndk::IECLASS_RAWMOUSE) {
        return;
    }
    u8 buttons = pointer.buttons();
    const u16 code = e.code & ~ndk::IECODE_UP_PREFIX;
    const u8 bit = code == ndk::IECODE_LBUTTON   ? kMouseLeft
                   : code == ndk::IECODE_RBUTTON ? kMouseRight
                   : code == ndk::IECODE_MBUTTON ? kMouseMiddle
                                                 : 0;
    if ((e.code & ndk::IECODE_UP_PREFIX) != 0) {
        buttons &= static_cast<u8>(~bit);
    } else {
        buttons |= bit;
    }
    MouseSample sample{};
    sample.buttons = buttons;
    sample.dx = e.x;
    sample.dy = e.y;
    const PointerState::Update update = pointer.apply(sample);
    follow_pointer();
    if (update.moved) {
        flush_mouse_move();
    }
    if (update.pressed != 0 || update.released != 0) {
        intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(),
                                update.pressed, update.released, false);
        log_mouse_buttons("mouse: down ", update.pressed, pointer_screen_x(), pointer_screen_y());
        log_mouse_buttons("mouse: up ", update.released, pointer_screen_x(), pointer_screen_y());
    }
}

// The keys as a program that has the keyboard's chip gets them, apart from
// those Intuition gets, and how many reports the tick has given the chips.
constinit ChipKeyboard chip_keyboard{};
constinit u32 chip_key_reports = 0;
constinit u32 chip_key_reports_seen = 0;

// Reports the tick gave the chips that the system's keyboard reads too
// (system_reads_chip_keys), for the tasks' polls to hand to input.device;
// the lock keeps the polls of several processors apart.
struct ChipKeyReport {
    u8 bytes[KeyDecoder::kReportBytes];
};
constinit IrqRing<ChipKeyReport, 16> system_key_reports{};
constinit IrqSpinLock<> system_key_takers{};

// For a task's poll: the oldest report the system's keyboard has yet to
// read; false when there is none or another processor takes one.
bool take_system_key_report(u8 (&report)[KeyDecoder::kReportBytes]) {
    u64 saved = 0;
    if (!system_key_takers.try_lock(this_cpu().cpu_id, saved)) {
        return false;
    }
    ChipKeyReport next{};
    const bool taken = system_key_reports.pop(next);
    system_key_takers.unlock(saved);
    if (taken) {
        __builtin_memcpy(report, next.bytes, sizeof next.bytes);
    }
    return taken;
}

// The keys the system's keyboard has down, as the bytes of the last report
// it took or has yet to take from system_key_reports: the boot processor's
// polls and its tick note each they hand it.
static_assert(KeyDecoder::kReportBytes == sizeof(u64));
constinit u64 system_keys = 0;

void note_system_keys(const u8 (&report)[KeyDecoder::kReportBytes]) {
    u64 bits = 0;
    __builtin_memcpy(&bits, report, sizeof bits);
    __atomic_store_n(&system_keys, bits, __ATOMIC_RELAXED);
}

// For a task's poll while no program has the keyboard's chip: the
// keyboard's next report, which the system's keyboard has from then on.
bool poll_system_keys(u8 (&report)[KeyDecoder::kReportBytes]) {
    if (!usb_keyboard_poll(report)) {
        return false;
    }
    note_system_keys(report);
    return true;
}

// For the boot processor's tick: hands report on to the system's keyboard,
// whole while the system reads the keys, and otherwise only with the keys
// it has down that report still has, so that a key let go meanwhile goes
// up for it too and none it has yet to see goes down.
void give_system_keys(const u8 (&report)[KeyDecoder::kReportBytes], bool reads) {
    ChipKeyReport next{};
    if (reads) {
        __builtin_memcpy(next.bytes, report, sizeof next.bytes);
    } else {
        const u64 bits = __atomic_load_n(&system_keys, __ATOMIC_RELAXED);
        ChipKeyReport held{};
        __builtin_memcpy(held.bytes, &bits, sizeof held.bytes);
        next.bytes[0] = held.bytes[0] & report[0];
        for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
            const u8 key = held.bytes[2 + s];
            next.bytes[2 + s] = key != 0 && slots_have_key(report + 2, key) ? key : 0;
        }
        if (__builtin_memcmp(next.bytes, held.bytes, sizeof next.bytes) == 0) {
            return;
        }
    }
    if (system_key_reports.push(next)) {
        note_system_keys(next.bytes);
    }
}

// For the boot processor's tick: while a program has the keyboard's chip,
// its keys go there from here, whatever its tasks do, under Forbid and
// Disable too, as an Amiga's keyboard talks to its CIA whatever the
// processor does. The tasks' polls leave the keys alone meanwhile.
void feed_chip_keys_from_tick() {
    if (!chip_input_wanted()) {
        return;
    }
    const bool system_reads = system_reads_chip_keys();
    u8 report[KeyDecoder::kReportBytes];
    u32 taken = 0;
    for (; taken < poll_budget && usb_keyboard_take_from_interrupt(report); ++taken) {
        u8 keys[KeyDecoder::kReportBytes];
        chip_keyboard.feed(report, amiga_hardware, keys);
        give_system_keys(keys, system_reads);
    }
    if (taken != 0) {
        __atomic_fetch_add(&chip_key_reports, taken, __ATOMIC_RELEASE);
        post_program_interrupt();
    }
}

// For a task's poll: a handler on CIA-A's serial port has a byte to take
// that no timer foretold, so exec's interrupt task is woken for it.
void wake_for_chip_keys() {
    const u32 reports = __atomic_load_n(&chip_key_reports, __ATOMIC_ACQUIRE);
    if (reports == chip_key_reports_seen) {
        return;
    }
    chip_key_reports_seen = reports;
    if (cia_resource.keyboard_taken()) {
        exec.wake_interrupts();
    }
}

// Sends the held key again when its time has come, as input.device's event
// with the repeat qualifier. A repeat waits for the events before it, so
// that a slow handler gets no backlog of them. The monitor's keys do not
// repeat, nor does a key let go while it was open.
void repeat_key() {
    if (monitor_window_open() || !usb_keys_held()) {
        key_repeat.stop();
        return;
    }
    if (input_device.has_pending()) {
        return;
    }
    const u8 usage =
        key_repeat.due(clock_us(), input_device.threshold_us(), input_device.period_us());
    if (usage == 0) {
        return;
    }
    const u8 code = hid_to_amiga(usage);
    if (code != kNoAmigaKey) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = code;
        e.qualifier = static_cast<u16>(raw_tracker.qualifier() | kQualRepeat |
                                       (hid_is_keypad(usage) ? kQualNumericPad : 0) |
                                       button_qualifier(raw_mouse_buttons));
        input_device.submit(e);
        return;
    }
    u8 seq[KeyDecoder::kMaxBytesPerKey];
    if (KeyDecoder::decode(usage, key_repeat.modifiers(), false, seq) != 0) {
        input_device.submit_host_key(usage, key_repeat.modifiers());
    }
}

// Reads the keyboard and routes each decoded byte to the active console:
// Ctrl+C signals that console's shell process, Ctrl+\ ends its console
// input, and every other byte waits for the console's reader or line editor.
// A window that reads keys as IDCMP messages gets raw key events instead of
// the bytes.
void poll_keys() {
    follow_chip_input();
    if (!usb_keyboard_possible()) {
        return;
    }
    // The boot processor's tick takes the keys to the chips meanwhile, and
    // leaves those the system's keyboard reads as well here, before the
    // keyboard's own.
    const bool chip_input = chip_input_wanted();
    u8 report[KeyDecoder::kReportBytes];
    for (u32 i = 0; i < poll_budget && (take_system_key_report(report) ||
                                         (!chip_input && poll_system_keys(report)));
         ++i) {
        Console& c = active_console();
        last_active_console = c.index;
        const bool ctrl = (report[0] & (kModLCtrl | kModRCtrl)) != 0;
        const u8* slots = report + 2;
        u8 chars[KeyDecoder::kKeySlots * KeyDecoder::kMaxBytesPerKey];
        const usize count = typed_decoder.feed(report, chars, sizeof(chars));
        RawKeyEvent events[RawKeyTracker::kMaxEvents];
        const usize event_count = raw_tracker.feed(report, events, RawKeyTracker::kMaxEvents);
        key_repeat.feed(report, clock_us());
        update_peek_qualifier();
        if (input_device.chain_active()) {
            submit_keys(report, events, event_count);
            for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
                prev_key_slots[s] = slots[s];
            }
            continue;
        }
        intuition.set_qualifier(raw_tracker.qualifier());
        const bool window_reads_keys = active_window_reads_keys();
        // A menu's command key is Intuition's alone: it types nothing.
        bool commands[RawKeyTracker::kMaxEvents]{};
        bool command = false;
        for (usize k = 0; k < event_count; ++k) {
            commands[k] = intuition.is_command_key(events[k].code, events[k].qualifier);
            command = command || (commands[k] && (events[k].code & kAmigaKeyUp) == 0);
        }
        if (ctrl && !command) {
            for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
                const u8 usage = slots[s];
                if (usage == 0 || slots_have_key(prev_key_slots, usage)) {
                    continue;
                }
                ctrl_key(c, usage, report[0]);
            }
        } else if (!command) {
            deliver_typed(c, chars, count, window_reads_keys);
        }
        const bool to_window = intuition.gadget_has_keys() ||
                               (window_reads_keys && !intuition.string_active());
        for (usize k = 0; k < event_count; ++k) {
            if (to_window || commands[k]) {
                intuition.raw_key(events[k].code, events[k].qualifier);
            }
        }
        for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
            prev_key_slots[s] = slots[s];
        }
    }
    repeat_key();
}

// A sample byte as Paula fetches it from chip memory.
i8 read_chip_sample(void*, u32 address) {
    const u32 chip_bytes =
        machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
    return address < chip_bytes ? static_cast<i8>(machine.mem.base[address]) : 0;
}

// Whether the hardware still gives sound: a voice plays, or a level held or
// ramping out and the output filter's decay still give sound.
bool hardware_sound_active() {
    if (amiga_hardware.custom().paula().ringing()) {
        return true;
    }
    for (u32 voice = 0; voice < PaulaMixer::kVoices; ++voice) {
        if (hardware_mixer.playing(voice)) {
            return true;
        }
    }
    return false;
}

// Adds the channels' sound to the frames, saturating.
void mix_hardware_sound(i16* out, u32 frames) {
    constexpr u32 kChunk = 256;
    static i16 chunk[kChunk * 2];
    const u64 now = clock_us();
    for (u32 done = 0; done < frames;) {
        const u32 want = frames - done < kChunk ? frames - done : kChunk;
        // The time the chunk's last frame ends at.
        const u64 behind = u64{frames - done - want} * 1000000 / PaulaMixer::kOutputRate;
        amiga_hardware.custom().paula().render(hardware_mixer, chunk, want,
                                               now > behind ? now - behind : 0);
        for (u32 i = 0; i < want * 2; ++i) {
            const i32 sum = i32{out[done * 2 + i]} + chunk[i];
            const i32 kept = sum > 32767 ? 32767 : (sum < -32768 ? -32768 : sum);
            out[done * 2 + i] = static_cast<i16>(kept);
        }
        done += want;
    }
}

// The master volume, 0 to 100, and the mute bit above it, in one word: the
// monitor sets it from the timer interrupt while a fill may be under way.
// Chosen once it is more than the default nobody picked, which a restart
// then hands on.
constexpr u32 kMasterFull = monitor_prefs::kFullVolume;
constexpr u32 kMasterMuted = 1u << 8;
constinit u32 master_volume = monitor_prefs::kDefaultVolume;
constinit bool master_chosen = false;

// The master volume.
monitor_prefs::Volume current_volume() {
    const u32 master = __atomic_load_n(&master_volume, __ATOMIC_RELAXED);
    return {master & ~kMasterMuted, (master & kMasterMuted) != 0};
}

// Scales the frames by the square of the level, which the ear takes for an
// even slope.
void apply_master_volume(i16* out, u32 frames) {
    const u32 master = __atomic_load_n(&master_volume, __ATOMIC_RELAXED);
    if (master == kMasterFull) {
        return;
    }
    const u32 level = (master & kMasterMuted) != 0 ? 0 : master;
    const i32 gain = static_cast<i32>(level * level);
    for (u32 i = 0; i < frames * 2; ++i) {
        out[i] = static_cast<i16>(out[i] * gain / static_cast<i32>(kMasterFull * kMasterFull));
    }
}

u32 mix_sound(i16* out, u32 frames) {
    const u32 filled = audio_device.render(out, frames);
    if (!amiga_hardware.custom().paula().sounding() && !hardware_sound_active()) {
        return filled;
    }
    for (u32 i = filled * 2; i < frames * 2; ++i) {
        out[i] = 0;
    }
    mix_hardware_sound(out, frames);
    return frames;
}

u32 audio_fill(void*, i16* out, u32 frames) {
    const u32 filled = mix_sound(out, frames);
    apply_master_volume(out, filled);
    return filled;
}

void audio_resync(void*) { amiga_hardware.custom().paula().resync(); }

// Whether anything is to be heard: audio.device plays or waits for a
// cycle, or Paula's sound path is still active: a channel's DMA is on, a
// voice plays, is held or ramps out, or the output filter decays.
bool sound_to_play() {
    if (audio_device.active()) {
        return true;
    }
    return amiga_hardware.custom().paula().sounding() || hardware_sound_active();
}

// What the machine looks like to the question whether the boot processor's
// tick may come slow.
IdleQuiet idle_quiet(bool all_idle) {
    IdleQuiet quiet{};
    quiet.all_cores_idle = all_idle;
    quiet.display_taken = m68k_display_taken();
    quiet.sound = sound_to_play() || hda_stream_running();
    quiet.interrupts_owned = __atomic_load_n(&interrupt_owner, __ATOMIC_RELAXED) != 0;
    quiet.monitor_open = monitor_window_open();
    quiet.keys_held = usb_keys_held();
    // In this order, so that input the tick reads meanwhile is not after now.
    quiet.last_input_us = usb_input_last_us();
    quiet.last_network_us = net_last_activity_us();
    quiet.now_us = clock_us();
    quiet.next_deadline_us = exec.next_deadline_us();
    return quiet;
}

// Asked by the first processor before a halt of its own, with the lock held.
bool may_slow_first(void*, bool all_idle) {
    return boot_tick_may_slow(idle_quiet(all_idle));
}

// The sound card asks for frames as it plays them. Without one,
// audio.device still plays in real time, its frames dropped, so programs
// waiting for their sounds to end go on.
void pump_audio() {
    static u64 last_us = 0;
    if (hda_ready()) {
        hda_pump(&audio_fill, nullptr, sound_to_play(), &audio_resync);
        audio_device.deliver();
        return;
    }
    const u64 now = clock_us();
    if (!audio_device.active()) {
        last_us = now;
        return;
    }
    constexpr u64 kRate = 48000;
    const u64 frames = (now - last_us) * kRate / 1000000;
    if (frames != 0) {
        audio_device.pump_discard(static_cast<u32>(frames < 4096 ? frames : 4096));
        last_us = now;
    }
}

#ifdef HOMBRE_PATCH_SELFTEST
u32 self_test_calls = 0;

void count_avail_mem(HombreCall* call, HombreRegs* regs, void*) {
    ++self_test_calls;
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

// An x86-64 patch goes on AvailMem, sees a call Hombre makes and comes off.
void patch_self_test() {
    const HombrePatchApi* api = hombre_patch_api(HOMBRE_PATCH_ABI);
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), exec.exec_base(),
                               -static_cast<i32>(exec_lvo::AvailMem), 0, count_avail_mem,
                               nullptr, "self-test"};
    u32 handle = 0;
    u32 old = 0;
    const u32 plain = exec.avail_mem(0);
    const bool ok = api != nullptr && api->install(&desc, &handle, &old) == HOMBRE_OK &&
                    exec.avail_mem(0) != 0 && self_test_calls == 1 &&
                    api->remove(handle) == HOMBRE_OK && exec.avail_mem(0) != 0 &&
                    self_test_calls == 1 && plain != 0;
    serial::write(ok ? "patch: self-test ok\n" : "patch: self-test failed\n");
}
#endif

// Has the system monitor follow the screen's pens.
void monitor_pen_watch(void*, const u32* pen_rgb) {
    monitor_set_pens(pen_rgb);
}

// The monitor's interrupt side names a theme. A boot block has no intuition,
// so the theme is set at once; otherwise the task side applies it through
// intuition when the system is ready. The boot store saves it from the poll
// either way.
void monitor_theme(chrome::Theme theme) {
    monitor_store_theme(theme);
    if (boot_input_live) {
        chrome::set_theme(theme);
        return;
    }
    __atomic_store_n(&theme_pending, static_cast<u8>(theme), __ATOMIC_RELAXED);
    __atomic_store_n(&theme_requested, true, __ATOMIC_RELEASE);
}

// Applies a theme picked in the monitor, once nothing holds it up.
void poll_theme() {
    if (!__atomic_load_n(&theme_requested, __ATOMIC_ACQUIRE) || !theme_system_ready) {
        return;
    }
    if (exec.forbidden() || !dos.disk_change_possible()) {
        return;
    }
    __atomic_store_n(&theme_requested, false, __ATOMIC_RELAXED);
    const chrome::Theme theme = static_cast<chrome::Theme>(
        __atomic_load_n(&theme_pending, __ATOMIC_RELAXED));
    // Queued for Intuition's input task: this poll runs on whatever task it
    // interrupted, which may be in the middle of drawing with its locks held.
    intuition.set_theme(theme);
}

// Applies the maximum speed tick at once. Runs in the monitor's interrupt,
// so it takes no lock and logs nothing; the monitor logs the new speed.
void apply_max_speed(bool max_speed) {
    const bool paced = !max_speed;
    if (__atomic_exchange_n(&pacing_on, paced, __ATOMIC_SEQ_CST) == paced) {
        return;
    }
    __atomic_store_n(&last_paced_program, 0u, __ATOMIC_RELAXED);
    g_machine_choice.set_running_max_speed(max_speed);
    jit.pacing_changed();
}

// The monitor's interrupt side picks the processor, chip set and floppy speed
// for the next start, and applies the keyboard joystick choice and the
// maximum speed tick at once; the task side saves the choice from monitor_store.
void monitor_hardware(u8 cpu, u8 chipset, u8 floppy, u8 joystick, u8 max_speed) {
    g_machine_choice.pick(cpu, chipset, floppy, joystick, max_speed);
    apply_max_speed(max_speed == static_cast<u8>(monitor_prefs::MaxSpeedChoice::On));
    u8 keys[KeyDecoder::kReportBytes]{};
    if (chip_keyboard.set_joystick_enabled(
            joystick == static_cast<u8>(monitor_prefs::JoystickChoice::On), amiga_hardware,
            keys)) {
        give_system_keys(keys, system_reads_chip_keys());
        __atomic_fetch_add(&chip_key_reports, 1, __ATOMIC_RELEASE);
        post_program_interrupt();
    }
}

// The DevLink task's process, 0 until it runs.
constinit u32 link_process = 0;

// Wakes the DevLink task for a job the dev link posted, and gives the run
// it does Ctrl+C for a BREAK from the PC.
void poll_link_task() {
    if (link_process == 0) {
        return;
    }
    if (devlink_job_posted()) {
        exec.signal_task(link_process, ndk::SIGF_SINGLE);
    }
    if (devlink_break_wanted()) {
        exec.signal_task(link_process, sigbreakf_ctrl_c);
    }
}

// What exec has a task do now and then: the first processor's looks after the
// sound, the input, the disks and the shells' windows.
void task_host_poll(void*) {
    const SchedBusy busy(exec);
    // A request for tasks that all wait is carried out here.
    exec.run_rescue();
    // The devices and the display are the boot processor's to look after.
    if (this_cpu().core != 0) {
        return;
    }
    // The sound goes first, so its replies reach tasks in this poll.
    pump_audio();
    task_polls = task_polls + 1;
    wake_for_chip_keys();
    // A boot block's program has no intuition, console or dos to look after,
    // but its disks can still be changed.
    if (boot_input_live) {
        poll_mouse();
        poll_keys();
        boot_disk_poll_media(nullptr);
        boot_disk_poll(nullptr, exec);
        return;
    }
    poll_theme();
    intuition.flush_palette();
    poll_mouse();
    poll_keys();
    intuition.intui_ticks();
    for (Console& c : consoles) {
        c.shell.refresh();
    }
    wake_console_waiters();
    bsdsocket.poll();
    poll_link_task();
    boot_disk_poll_media(&dos);
    boot_disk_poll(&dos, exec);
}

// A task holding Forbid keeps the polls out, but not its sound.
void task_host_forbidden_poll(void*) {
    pump_audio();
}

// Halts a processor no task wants until an interrupt, after a poll. False
// when nothing could wake a task any more.
bool hook_trampoline(void*) {
    task_host_poll(nullptr);
    // With one processor every task waits in this halt; the tick may come
    // slow when nothing on the machine needs it sooner.
    const bool slow = apic_active() && boot_tick_may_slow(idle_quiet(true));
    if (slow) {
        monitor_core_slowed(true);
        apic_slow_timer_to(kApicIdleTimerHz);
    }
    idle_wait();
    if (slow) {
        apic_resume_timer();
        monitor_core_slowed(false);
    }
    // Without a possible keyboard nothing could stop a blocked program: let
    // the run end.
    return usb_keyboard_possible();
}

void task_entry(void* arg) {
    const u32 id = static_cast<u32>(reinterpret_cast<usize>(arg));
    exec.task_main(id);
}

bool task_host_reserve(void*, u32 id) {
    return task_stacks.reserve(id) && monitor_reserve_task(id);
}

bool task_host_create(void*, u32 id) {
    return task_stacks.create(id, &task_entry, reinterpret_cast<void*>(static_cast<usize>(id)));
}

void task_host_switch(void*, u32 from, u32 to) {
    task_stacks.switch_to(from, to);
}

// What is left below the caller of the task stack it runs on, be it a task's
// or a processor's own; all of it as far as anyone can tell on another stack.
u64 host_stack_left(void*) {
    const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
    const u64 bottom = task_stacks.bottom_holding(here);
    return bottom != 0 ? here - bottom : ~0ull;
}

// What each processor but the boot one runs, on its own stack.
void core_entry(void*) {
    private_map_enter_cpu();
    exec.enter_core();
}

// The end of the machine's work, for the processor that comes to it: the
// others stop, and the monitor stays on F12 with the last line the log held
// before this one as the reason.
[[noreturn]] void halt_system() {
    failsafe_note_reason();
    if (!serial_at_line_start) {
        serial::write_char('\n');
    }
    serial::write("halting\n");
    Failure failure;
    failure.kind = FailureKind::Stopped;
    panic_with(failure);
}

// The boot shell is over, whatever ended it: the boot task sleeps for good,
// and the other tasks, the timer, the network, the dev link and the system
// monitor go on, so F12 still opens the monitor to reboot or change disks.
[[noreturn]] void rest_boot_task(const char* why) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    log_line(why);
    log_line("boot: the system runs on, F12 opens the monitor");
    for (;;) {
        // No signal is waited for, so only a task that cannot wait, which
        // the boot task is not, would come back; it then halts until the
        // next interrupt instead of spinning.
        if (!exec.await_signals(0, ~u64{0})) {
            idle_wait();
        }
    }
}

void task_host_destroy(void*, u32 id) {
    // What the task left on lists from its stack goes before the stack does.
    unlink_console_waiters(task_stacks.stack_bottom(id), task_stacks.stack_top(id));
    task_stacks.destroy(id);
}

bool monitor_current_task(u32 core, i32& slot, u32& task_addr) {
    slot = exec.scheduler().current_of(core);
    task_addr = slot >= 0 ? exec.scheduler().slot(static_cast<u32>(slot)).task_addr : 0;
    const u32 owner = task_cores_lock().owner();
    return !exec.waits_for_lock(core) && (owner == LibraryLock<>::kNobody || owner == core);
}

void monitor_cycles(u32 core, u64& run, u64& paced) {
    run = jit.cycles_run(core);
    paced = jit.cycles_run_paced(core);
}

LockEntry monitor_enter() {
    return exec.multiprocessor() ? task_cores_lock().enter_from_interrupt(this_cpu().core)
                                 : LockEntry::Taken;
}

void monitor_leave() {
    if (exec.multiprocessor()) {
        task_cores_unlock();
    }
}

bool monitor_lock_stats(MonitorLockStats& out) {
    if (!exec.multiprocessor()) {
        return false;
    }
    const Exec::LockStats stats = exec.lock_stats();
    out = {stats.takes, stats.waits, stats.waited_us, stats.longest_us,
           task_cores_parks_with_irqs_off()};
    return true;
}

bool monitor_stranded(u64 now_us, MonitorStranded& out) {
    if (!exec.multiprocessor()) {
        return false;
    }
    const bool held = task_cores_lock().owner() != LibraryLock<>::kNobody;
    SchedWatchdog::Stranded stranded;
    if (!watchdog.look(exec.scheduler(), held, now_us, stranded)) {
        return false;
    }
    TaskInfo info;
    const bool known = exec.task_info(stranded.slot, info);
    __builtin_memcpy(out.name, known ? info.name : "?", known ? sizeof out.name : 2);
    out.core = stranded.core;
    out.waited_us = stranded.waited_us;
    return true;
}

bool monitor_take_screen(Framebuffer& out) {
    if (!amiga_display_ready || amiga_display.switching_mode()) {
        return false;
    }
    amiga_display.set_covered(true);
    out = amiga_display.framebuffer();
    return true;
}

void monitor_give_screen() {
    amiga_display.set_covered(false);
    display.palette_dirty = true;
}

void monitor_refresh_screen() {
    if (!amiga_display.drawing() && display.front_screen != 0) {
        AmigaDisplay::refresh(&amiga_display, machine, display.front_screen,
                              Rect{0, 0, 4095, 4095});
    }
}

u32 monitor_half_line_us() {
    return m68k_display_taken() ? half_line_us(g_video_timing.standard()) : 0;
}

u32 monitor_polls() {
    return task_polls;
}

void monitor_pointer(PointerShape& shape, i32& x, i32& y, u8& buttons) {
    copy_pointer_shape(display.pointer, shape);
    x = pointer.x();
    y = pointer.y();
    buttons = pointer.buttons();
}

void monitor_tasks(MonitorSnapshot& out) {
    out.task_cores = exec.cores();
    out.one_core = exec.one_core();
    out.task_count = 0;
    out.tasks_total = 0;
    const u32 slots = exec.task_slots();
    for (u32 slot = 0; slot < slots; ++slot) {
        TaskInfo info;
        if (!exec.task_info(slot, info)) {
            continue;
        }
        ++out.tasks_total;
        if (out.task_count == MonitorSnapshot::kMaxRows) {
            continue;
        }
        MonitorTask& task = out.tasks[out.task_count++];
        task.slot = slot;
        task.task_addr = info.task_addr;
        task.state = info.state;
        task.priority = info.priority;
        task.forbid = info.forbid;
        task.disable = info.disable;
        task.owns_machine = info.task_addr != 0 &&
                            (info.task_addr == interrupt_owner || info.task_addr == copper_owner) &&
                            program_copper_running();
        task.suspended = info.suspended;
        task.core = info.core;
        task.last_core = info.last_core;
        for (u32 i = 0; i < sizeof info.name; ++i) {
            task.name[i] = info.name[i];
        }
    }
}

void monitor_snapshot(MonitorSnapshot& out) {
    monitor_tasks(out);
    net_snapshot(out.network);
    out.chip_free = exec.free_bytes(ndk::MEMF_CHIP);
    out.chip_total = exec.total_bytes(ndk::MEMF_CHIP);
    out.fast_free = exec.free_bytes(ndk::MEMF_FAST);
    out.fast_total = exec.total_bytes(ndk::MEMF_FAST);
    out.heap_used = static_cast<u32>(kheap_bytes_in_use());
    out.heap_size = static_cast<u32>(kheap_arena_bytes());
    out.code_used = static_cast<u32>(jit.code_used());
    out.code_total = static_cast<u32>(jit.code_total());
    if (page_allocator != nullptr) {
        out.physical_free = page_allocator->free_page_count() * page_size;
        out.physical_total = page_allocator->managed_page_count() * page_size;
    }

    for (u32 i = 0; i < MonitorSnapshot::kDriveCount; ++i) {
        // A boot block runs without dos: the drives tell what they hold.
        out.drives[i].inserted =
            boot_input_live ? boot_disk_has_image(i) : dos.has_disk(i) || dos.not_dos_disk(i);
        const char* name = !boot_input_live ? (dos.not_dos_disk(i) ? "NDOS" : dos.volume_name(i))
                           : out.drives[i].inserted ? "disk"
                                                    : "";
        u32 j = 0;
        for (; j < sizeof out.drives[i].volume - 1 && name[j] != '\0'; ++j) {
            out.drives[i].volume[j] = name[j];
        }
        out.drives[i].volume[j] = '\0';
    }
    boot_disk_snapshot(out);
    const monitor_prefs::Volume volume = current_volume();
    out.sound_present = hda_ready();
    out.volume = volume.level;
    out.muted = volume.muted;
    out.chipset_shown = chipset_figures_known;
    out.chipset = chipset_figures;
    describe(g_machine_choice, out);
}

void monitor_volume(u32 level, bool muted) {
    set_master_volume({level, muted});
    monitor_store_volume(current_volume());
}

// A running task is where its processor's last tick found it, in translated
// code with the address of its instruction in R15; another is where it last
// gave up the processor. One that runs on another processor without the lock
// has its registers there, as has one whose chain of blocks this processor's
// tick interrupted.
void monitor_inspect(u32 slot, u32 task_addr, const TrapFrame& frame, MonitorInspect& out) {
    out = MonitorInspect{};
    TaskInfo info;
    m68k::CpuState cpu;
    const char* native = nullptr;
    if (!exec.task_info(slot, info) || info.task_addr != task_addr ||
        !exec.task_context(slot, cpu, native)) {
        return;
    }
    const bool running = info.state == TaskState::Running;
    const i32 core = running ? exec.scheduler().slot(slot).core : -1;
    if (core >= 0) {
        (void)jit.chain_registers(static_cast<u32>(core), cpu);
    }
    out.slot = slot;
    out.task_addr = task_addr;
    __builtin_memcpy(out.name, info.name, sizeof out.name);
    for (u32 i = 0; i < 8; ++i) {
        out.d[i] = cpu.d[i];
        out.a[i] = cpu.a[i];
    }
    out.pc = cpu.pc;
    out.sr = static_cast<u16>(cpu.sr);
    for (u32 i = 0; native != nullptr && native[i] != '\0' && i + 1 < sizeof out.native; ++i) {
        out.native[i] = native[i];
    }
    if (running) {
        // The tick interrupted the boot processor; the others tell of theirs.
        CoreSample at{frame.rip, frame.rsp, frame.rflags, frame.r15};
        if (core > 0 && !task_cores_sample(static_cast<u32>(core), at)) {
            out.valid = true;
            return;
        }
        out.has_x86 = true;
        out.rip = at.rip;
        out.rsp = at.rsp;
        out.rflags = at.rflags;
        if (at.rip - kCodeExecBase < jit.code_total()) {
            out.pc = static_cast<u32>(at.r15);
            out.pc_exact = true;
        }
    } else if (const u64 saved = task_stacks.saved_rsp(slot); saved != 0) {
        // The switch left r15, r14, r13, r12, rbp, rbx, rflags and the
        // return address on the task's stack.
        constexpr u32 kFlagsWord = 6;
        constexpr u32 kReturnWord = 7;
        const u64* words = reinterpret_cast<const u64*>(saved);
        out.has_x86 = true;
        out.rip = words[kReturnWord];
        out.rflags = words[kFlagsWord];
        out.rsp = saved + (kReturnWord + 1) * sizeof(u64);
    }
    out.valid = true;
}

// A request the full queue has no room for is dropped: the user asks again.
bool monitor_rescue(const MonitorRequest& request) {
    const bool queued = rescue_requests.push(request);
    jit.raise_attention();
    return queued;
}

Rescue rescue_of(MonitorOp op) {
    switch (op) {
    case MonitorOp::Suspend:
        return Rescue::Suspend;
    case MonitorOp::Resume:
        return Rescue::Resume;
    case MonitorOp::End:
        return Rescue::End;
    case MonitorOp::OneCore:
        return Rescue::OneCore;
    case MonitorOp::AllCores:
        return Rescue::AllCores;
    default:
        return Rescue::None;
    }
}

// What exec calls, with the lock held, for the next request the monitor made
// of a task.
void take_rescue_request(void*) {
    MonitorRequest request;
    if (!rescue_requests.pop(request)) {
        return;
    }
    exec.request_rescue(rescue_of(request.op), request.slot, request.task_addr);
}

void monitor_disk(const MonitorRequest& request) {
    boot_disk_request(request);
}

// What the system monitor shows and does of the running system.
MonitorHost monitor_host() {
    return MonitorHost{&monitor_current_task, &monitor_enter, &monitor_leave,
                       &monitor_lock_stats, &monitor_stranded, &monitor_take_screen,
                       &monitor_give_screen, &monitor_refresh_screen, &monitor_polls,
                       &monitor_pointer, &monitor_snapshot, &monitor_tasks,
                       &monitor_inspect, &monitor_rescue, &monitor_disk,
                       &monitor_volume, &monitor_theme, &net_request,
                       &monitor_hardware, &monitor_cycles,
                       &monitor_half_line_us};
}

bool task_host_slice_over(void*) {
    return take_need_resched();
}

bool forbid_gadget_pressed(void*, u32 task) {
    return intuition.gadget_held_by(task);
}

bool forbid_input_waiting(void*) {
    return usb_mouse_waiting() || mouse_feed.waiting();
}

// What ends a Forbid that a program keeps while the user waits for it.
ForbidWatch forbid_watch() {
    return ForbidWatch{&forbid_gadget_pressed, &forbid_input_waiting, nullptr};
}

// The clock exec, the chips and the libraries run by.
u64 task_host_now_us(void*) {
    return clock_us();
}

// What exec's tasks run on: their stacks, the clock, and the polls between
// their blocks.
TaskHost task_host() {
    TaskHost host{&task_host_create,     &task_host_switch, &task_host_destroy,
                  &task_host_slice_over, &task_host_poll,   &hook_trampoline,
                  &task_host_now_us,     nullptr};
    host.reserve = &task_host_reserve;
    host.forbidden_poll = &task_host_forbidden_poll;
    host.may_slow_first = &may_slow_first;
    return host;
}

// The longest a late handler's beam lags: a frame of the slower standard.
constexpr u64 kBeamLagLimitUs = 1000000 / 50;

// The moment whose beam the processors read at now: now, or as long before
// as a late handler's beam lags.
u64 processor_beam_us(u64 now) {
    const u64 lag = amiga_hardware.beam_lag_us();
    return lag < now ? now - lag : now;
}

u64 processor_beam_us() {
    return processor_beam_us(clock_us());
}

// Under the copper's lock, after it ran: when it began to wait at a
// request, if it does, telling the program that owns INTENA at once so
// that its processor takes the request.
void note_copper_hold() {
    if (copper_beam.held() == 0) {
        copper_held_since_us = 0;
    } else if (copper_held_since_us == 0) {
        copper_held_since_us = clock_us();
        post_program_interrupt();
    }
}

// Under the copper's lock: the handlers' reads of the beam no longer hold
// the copper back.
void end_handler_wait() {
    handler_read_us = 0;
    copper_beam.uncap();
}

// The longest the copper waits for a handler's next read of the beam.
constexpr u64 kHandlerReadWaitUs = 2000;
// The most the short pauses of one handler's reads add to the lag of the
// beam, all told: the other processors wait while it runs, and the whole
// machine loses what the beam stands still for. The tick's work takes a
// processor for less at a time (kChipsetDrawPace); a longer pause, of the
// processor taken away whole, lags the beam in full (BeamPoll).
constexpr u64 kHandlerLagUs = 1000;

// Under the copper's lock: a handler that has not read the beam for a
// while does not hold the copper back any longer.
void end_stale_handler_wait(u64 now_us) {
    if (handler_read_us != 0 && now_us - handler_read_us >= kHandlerReadWaitUs) {
        end_handler_wait();
    }
}

// Under the copper's lock: the beam the processors read is the beam again.
void end_beam_lag() {
    amiga_hardware.set_beam_lag_us(0);
    beam_lag_since_us = 0;
    end_handler_wait();
}

// Brings the copper and the bitplane fetches up to the beam, now, under
// the copper's lock: the lines the beam has passed then show chip memory as
// it was when the beam passed them, as on the chips, and not as a processor
// leaves it after; the tick alone fetches them up to a millisecond, some 16
// lines, late. A frame the beam has left is run to its end; the tick makes
// it the one to draw and starts the next, whose lines before now it fetches
// as they were. True when the copper runs with the beam, and now says
// where the beam is. With asked_us, the beam is where it was then.
bool catch_up_beam_locked(VideoNow& now, u64 asked_us = 0) {
    const u64 beam_us = processor_beam_us(asked_us != 0 ? asked_us : clock_us());
    if (!copper_beam.started() || !program_copper_running() ||
        !g_video_timing.try_at(beam_us, now) || now.standard != copper_beam_standard ||
        now.frames < copper_beam_frame) {
        return false;
    }
    const u32 line = now.frames == copper_beam_frame ? now.line : kCopperMaxLines;
    const u64 now_us = clock_us();
    end_stale_handler_wait(now_us);
    copper_beam.hold_at_requests(static_cast<u16>(exec.served_vector_lines(now_us) |
                                                   program_handled_lines(now_us)));
    // Only a step to another line has work worth timing: a program polls the
    // beam far more often than that.
    if (line == caught_up_line && copper_beam_frame == caught_up_frame) {
        copper_beam.run_to_line(line);
        note_copper_hold();
        return true;
    }
    caught_up_line = line;
    caught_up_frame = copper_beam_frame;
    const u64 from = __builtin_ia32_rdtsc();
    copper_beam.beam_at(now.frames, now.line);
    copper_beam.run_to_line(line);
    note_copper_hold();
    chipset_meter.copper_took(__builtin_ia32_rdtsc() - from);
    return true;
}

// Before a processor acts on the beam position it reads; with asked_us,
// the beam where it was then.
void catch_up_beam(u64 asked_us = 0) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    (void)catch_up_beam_locked(now, asked_us);
    copper_beam_lock.unlock(saved);
}

// A processor's strobe of COPJMP1 or COPJMP2: the copper, brought up to the
// beam, goes on from COP1LC or COP2LC there, as the chips restart it at once
// (CopperBeam::jump). A program turns copper DMA off around the strobe as a
// rule; the write that did so brought the copper to the beam, and it takes
// the new list once DMA is on again. A frame the copper has yet to start
// starts at COP1LC.
void jump_copper(u32 strobe) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    const bool placed =
        catch_up_beam_locked(now) ||
        (copper_beam.started() && g_video_timing.try_at(processor_beam_us(clock_us()), now) &&
         now.standard == copper_beam_standard);
    if (placed && now.frames == copper_beam_frame) {
        CustomChips& chips = amiga_hardware.custom();
        copper_beam.jump(strobe == CustomChips::COPJMP1 ? chips.cop1lc() : chips.cop2lc(),
                         now.line);
    }
    copper_beam_lock.unlock(saved);
}

// Before a processor's BLTSIZE write of size runs its blit, whole unless it
// is bigger than kWriteBlitWords: the beam comes up to now, and the bitplane
// fetches see the blit run from now on, after the ones before it, as the
// chips would run it (BlitShadow). While the chip set's picture is not the
// copper's, they see memory as it is.
void begin_processor_blit(const BlitSize& size) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    if (catch_up_beam_locked(now)) {
        const u32 chip_bytes =
            machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
        const u64 from = __builtin_ia32_rdtsc();
        blit_shadow.record(machine.mem.base, chip_bytes, amiga_hardware.custom().blit_writes(size),
                           beam_clock(timing_of(now.standard), now.frames, now.line, now.hpos));
        // What the fetches need of the blit is part of its cost.
        chipset_meter.blit_ran(0, __builtin_ia32_rdtsc() - from);
    } else {
        blit_shadow.clear();
    }
    copper_beam_lock.unlock(saved);
}

// The collisions of the lines of a static frame the beam has passed, while
// it is the frame of now; under the copper's lock. Its lines were fetched
// as the frame began.
void collide_static_frame() {
    VideoNow now{};
    if (!static_frame_live || !g_video_timing.try_at(clock_us(), now) ||
        now.frames != copper_frame_number || now.standard != copper_standard) {
        return;
    }
    static_collisions.run_to(copper_frame->bitplanes, copper_frame->sprites, now.line,
                             amiga_hardware.custom());
}

// A static frame that stops being drawn has the collisions of its lines
// the beam has not been brought to yet; under the copper's lock.
void finish_static_collisions() {
    if (!static_frame_live) {
        return;
    }
    static_frame_live = false;
    static_collisions.run_to(copper_frame->bitplanes, copper_frame->sprites, copper_frame->lines,
                             amiga_hardware.custom());
}

// Under the copper's lock: CLXDAT gets the collisions of every line the beam
// has passed, of the copper's frame or a static one.
void collide_to_beam_locked() {
    VideoNow now{};
    if (!catch_up_beam_locked(now)) {
        collide_static_frame();
    }
}

// Before CLXCON changes, the lines the beam has passed collide as it was.
void collide_to_beam() {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    collide_to_beam_locked();
    copper_beam_lock.unlock(saved);
}

// A read of CLXDAT: the collisions of the lines the beam has passed, found
// now if the drawing has not looked at them, and read under the copper's
// lock, so that no line found meanwhile is lost to the read's clearing.
// The first read has them looked for from then on (CustomChips).
u32 read_collisions(AmigaHardware& hardware, u32 address, u32 bytes) {
    hardware.custom().want_collisions();
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return hardware.read(address, bytes);
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    collide_to_beam_locked();
    const u32 value = hardware.read(address, bytes);
    copper_beam_lock.unlock(saved);
    return value;
}

// CLXDAT, the collisions.
constexpr u32 kCollisionsStart = 0xDFF00E;
constexpr u32 kCollisionsEnd = 0xDFF010;

// The processor's accesses to the CIAs, a cycle of the E clock apart at
// least (CiaAccessPace). Its wait is for a single cycle at most, should
// the processors' counters differ.
constinit CiaAccessPace cia_pace{};

void wait_for_cia(u32 address) {
    if (address < kHardwareStart || address >= kCiaEnd) {
        return;
    }
    const u64 per_ms = clock_ticks_per_ms();
    if (per_ms == 0) {
        return;
    }
    const u64 cycle = per_ms * 1000 / eclock_hz(g_video_timing.standard());
    const u64 now = __builtin_ia32_rdtsc();
    const u64 at = cia_pace.access_at(now, cycle);
    const u64 wait = at - now < cycle ? at - now : cycle;
    while (__builtin_ia32_rdtsc() - now < wait) {
        asm volatile("pause");
    }
}

// The CIA resources' way to the chips. A unit's line is the system's to
// serve while its level's autovector is the system's own: a program that
// put its own handler there takes the chip's requests itself.
u32 cia_register(u32 unit, u32 reg) {
    return (unit == 0 ? CiaResource::kCiaA : CiaResource::kCiaB) + (reg << 8);
}

u8 cia_host_read(void*, u32 unit, u32 reg) {
    return static_cast<u8>(amiga_hardware.read(cia_register(unit, reg), 1));
}

void cia_host_write(void*, u32 unit, u32 reg, u8 value) {
    amiga_hardware.write(cia_register(unit, reg), 1, value);
}

u64 cia_host_due_us(void*, u32 unit) {
    u32 handler = 0;
    const u32 vector = unit == 0 ? kLevel2Vector : kLevel6Vector;
    const u32 system = unit == 0 ? system_level2_vector : system_level6_vector;
    if (!machine.mem.read32(vector, handler) || handler != system) {
        return ~0ull;
    }
    return amiga_hardware.cia_line_due_us(g_video_timing.at(clock_us()), unit);
}

// What the CIA resources reach the chips through.
CiaResource::Host cia_host() {
    return CiaResource::Host{&cia_host_read, &cia_host_write, &cia_host_due_us, nullptr};
}

// exec's way to the chips' lines, for the handlers SetIntVector puts in
// place.
u16 chip_line_requests(void*) {
    return amiga_hardware.interrupt_requests(g_video_timing.at(clock_us()));
}

u64 chip_lines_due_us(void*, u16 lines) {
    return amiga_hardware.lines_due_us(g_video_timing.at(clock_us()), lines);
}

// As the processor taking the interrupt: a blit that has ended and an audio
// block that has started show their requests in INTREQ, and the frame's vertical blank counts as taken.
u16 enter_chip_lines(void*, u16 lines) {
    const VideoNow now = g_video_timing.at(clock_us());
    const u16 requests = amiga_hardware.interrupt_requests(now);
    if ((lines & CustomChips::kBlitterInterrupt) != 0) {
        amiga_hardware.custom().poll_blit(now.now_us);
    }
    if ((lines & CustomChips::kAudioInterrupts) != 0) {
        amiga_hardware.custom().poll_audio(now.now_us);
    }
    if ((lines & requests & CustomChips::kVerticalBlank) != 0) {
        amiga_hardware.custom().take_vertical_blank(now.frames);
    }
    return requests;
}

u32 chip_line_writes(void*) {
    return __atomic_load_n(&interrupt_writes, __ATOMIC_ACQUIRE);
}

// exec is about to call the handlers of lines, or, with 0, they returned.
// A copper that waits at one of their requests runs on, and the handlers
// read the beam from there on, as if they had come as soon as the chips'
// processor would, at once: the registers they change then change the
// lines after the request, wherever the beam is meanwhile. The vertical
// blank servers read it from the start of their frame while the copper
// waits there or has yet to start the frame (CopperBeam::serve). The
// copper follows the reads of the beam their processor makes while they
// poll it (follow_handler_read).
void chip_lines_serving(void*, u16 lines) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    const u64 now_us = clock_us();
    if (lines == 0) {
        end_beam_lag();
        if (handler_cpu == this_cpu().cpu_id) {
            handler_cpu = kNoHandlerCpu;
        }
    } else {
        end_handler_wait();
        handler_cpu = this_cpu().cpu_id;
        handler_poll.begin(timing_of(copper_beam_standard).colour_clock_hz * kHandlerLagUs /
                           1000000);
    }
    if (lines != 0 && g_video_timing.try_at(now_us, now)) {
        if ((lines & CustomChips::kVerticalBlank) != 0 && now.frames > vertb_served_frame) {
            vertb_served_frame = now.frames;
        }
        if (now.standard == copper_beam_standard) {
            const StandardTiming& timing = timing_of(now.standard);
            const u64 from = copper_beam.serve(lines, now.frames);
            if (copper_beam.held() == 0) {
                copper_held_since_us = 0;
            }
            const u64 at = beam_clock(timing, now.frames, now.line, now.hpos);
            const u64 behind = from < at ? (at - from) * 1000000 / timing.colour_clock_hz : 0;
            if (behind != 0 && behind < 1000000 / timing.vblank_hz) {
                amiga_hardware.set_beam_lag_us(behind);
                beam_lag_since_us = now_us;
            }
        }
    }
    copper_beam_lock.unlock(saved);
}

// The chips' interrupt requests as exec serves them.
Exec::ChipLines chip_lines() {
    return Exec::ChipLines{&chip_line_requests, &chip_lines_due_us, &enter_chip_lines,
                           &chip_line_writes,   nullptr,            &chip_lines_serving};
}

// A read of the beam by the processor that runs the handlers, begun at
// asked_us: one that polls the beam has the copper wait for its next read,
// and a read after it lost its processor for a while sees the beam where
// the handler would have, as BeamPoll has it, until the handlers return.
// A read that waited long for the copper sees the beam where it was as it
// began. The short pauses of one handler add kHandlerLagUs to the lag at
// most, and the lag stays under a frame. Gives the moment on the clock to
// read the beam registers as at, so that the read sees the beam where the
// copper waits whatever holds its processor up on the way, 0 for a read
// outside the handlers.
u64 follow_handler_read(u64 asked_us) {
    const u32 cpu = this_cpu().cpu_id;
    if (__atomic_load_n(&handler_cpu, __ATOMIC_RELAXED) != cpu) {
        return 0;
    }
    const u64 saved = copper_beam_lock.lock(cpu);
    const u64 now_us = clock_us();
    const u64 lag = amiga_hardware.beam_lag_us();
    VideoNow beam{};
    if (handler_cpu != cpu || lag >= asked_us || !g_video_timing.try_at(asked_us - lag, beam) ||
        beam.standard != copper_beam_standard || beam.frames != copper_beam_frame) {
        if (handler_cpu == cpu) {
            end_handler_wait();
        }
        copper_beam_lock.unlock(saved);
        return 0;
    }
    end_stale_handler_wait(asked_us);
    const StandardTiming& timing = timing_of(beam.standard);
    const u64 frame_us = 1000000 / timing.vblank_hz;
    u64 waited = now_us - asked_us;
    if (waited <= BeamPoll::kPollUs || lag + waited + 1 >= frame_us) {
        waited = 0;
    }
    waited = handler_poll.hold(waited * timing.colour_clock_hz / 1000000) * 1000000 /
             timing.colour_clock_hz;
    const u64 read = beam_clock(timing, beam.frames, beam.line, beam.hpos);
    const u64 room = lag + waited + 1 < frame_us ? frame_us - 1 - lag - waited : 0;
    const u64 at = handler_poll.read(asked_us, read, jit.blocks_entered(), copper_beam.capped(),
                                     room * timing.colour_clock_hz / 1000000, jit.pace_halts());
    const u64 shift = waited + (read - at) * 1000000 / timing.colour_clock_hz;
    if (shift != 0) {
        amiga_hardware.set_beam_lag_us(lag + shift);
        if (beam_lag_since_us == 0) {
            beam_lag_since_us = now_us;
        }
    }
    if (handler_poll.polls()) {
        copper_beam.cap_at(at);
    } else {
        copper_beam.uncap();
    }
    handler_read_us = copper_beam.capped() ? now_us : 0;
    copper_beam_lock.unlock(saved);
    return asked_us + waited;
}

u32 hardware_read(void* ctx, u32 address, u32 bytes) {
    jit.pace_point(reads_a_counter(address, bytes));
    wait_for_cia(address);
    if (address >= kBeamRegistersStart && address < kBeamRegistersEnd) {
        chipset_meter.beam_read();
        // Where the beam was as the read began: waiting for the copper
        // takes no time on the chips.
        const u64 asked_us = clock_us();
        catch_up_beam(asked_us);
        const u64 read_us = follow_handler_read(asked_us);
        if (read_us != 0) {
            return static_cast<AmigaHardware*>(ctx)->read_at(address, bytes, read_us);
        }
    }
    if (address < kCollisionsEnd && address + bytes > kCollisionsStart) {
        return read_collisions(*static_cast<AmigaHardware*>(ctx), address, bytes);
    }
    return static_cast<AmigaHardware*>(ctx)->read(address, bytes);
}

// The task on this processor, as the scheduler has it: exec's own idea of
// the running task holds only under the library lock.
u32 running_task() {
    u32 core = 0;
    if (!task_cores_self(core)) {
        return 0;
    }
    const i32 slot = exec.scheduler().current_of(core);
    return slot >= 0 ? exec.scheduler().slot(static_cast<u32>(slot)).task_addr : 0;
}

// Logs a newly paced program, named after the task that runs it, once.
void note_paced(u32 id, u32 task) {
    if (id == 0 || id == __atomic_load_n(&last_paced_program, __ATOMIC_RELAXED)) {
        return;
    }
    __atomic_store_n(&last_paced_program, id, __ATOMIC_RELAXED);
    for (u32 slot = 0; slot < exec.task_slots(); ++slot) {
        TaskInfo info;
        if (exec.task_info(slot, info) && info.task_addr == task) {
            LogLine().text("m68k: paced ").text(info.name).send();
            return;
        }
    }
}

// Whether the running task's code runs at the processor's clock: every task
// of a boot block's machine, and on AmigaDOS those of the program that has
// taken the copper or the interrupts, unless the processor is ticked for
// maximum speed.
bool pace_running_task(void*) {
    if (!__atomic_load_n(&pacing_on, __ATOMIC_RELAXED)) {
        return false;
    }
    if (machine_owns_display) {
        const u32 owner = exec.machine_owner();
        note_paced(owner, owner);
        return true;
    }
    const u32 task = running_task();
    if (task == 0) {
        return false;
    }
    const u32 copper = copper_owner;
    const u32 interrupts = interrupt_owner;
    const u32 program = exec.program_of(task);
    const bool paced =
        program == 0 ? task == copper || task == interrupts
                     : (copper != 0 && exec.program_of(copper) == program) ||
                           (interrupts != 0 && exec.program_of(interrupts) == program);
    if (paced) {
        note_paced(program != 0 ? program : task, task);
    }
    return paced;
}

constexpr u32 kCustomBase = 0xDFF000;

// What the chips say of a wait loop's read; see AmigaHardware::steady_while.
u64 hardware_steady_while(void* ctx, u32 address, u32 bytes, const m68k::IdleKeep& keep) {
    return static_cast<AmigaHardware*>(ctx)->steady_while(address, bytes, keep, keep.bits);
}

bool hardware_is_interrupt_enables(void*, u32 address) {
    return address == kCustomBase + CustomChips::INTENA;
}

// The level the running program holds interrupts off up to.
u32 program_interrupt_mask() {
    return (machine.cpu.sr >> 8) & 7;
}

// A loop that writes INTENA has the program take an interrupt the moment it
// is due: one that comes by time is due no sooner than this.
u64 hardware_quiet_until(void*, const u16* values, u32 count) {
    const u64 now_us = clock_us();
    VideoNow now{};
    if (!g_video_timing.try_at(now_us, now)) {
        return 0;
    }
    return amiga_hardware.next_timed_request_us(now, values, count, program_interrupt_mask());
}

// The longest a vertical blank waits for the copper to start its frame: a
// little over the tick's period, in which the tick starts it. A handler
// kept longer would come too late for the first lines its frame shows.
constexpr u64 kCopperStartWaitUs = 1250;

// Whether the vertical blank of the frame now waits for the copper to
// start that frame. On the chips the copper restarts at its list as each
// frame begins and runs the moves at its top within a few colour clocks,
// long before the processor takes the vertical blank raised at the same
// moment, so a handler that rewrites the list, or the registers its top
// loads, always acts after the copper read them. Here the tick starts the
// frame, up to a millisecond after the beam did, and posts the interrupt
// as it does.
bool copper_frame_due(const VideoNow& now) {
    const u64 frame = __atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED);
    if (!program_copper_running() || frame == ~0ull || frame >= now.frames) {
        return false;
    }
    const StandardTiming& timing = timing_of(now.standard);
    return u64{now.line} * timing.line_pair_clocks * 1000000 <
           kCopperStartWaitUs * 2 * timing.colour_clock_hz;
}

// Whether the program's next interrupt is a vertical blank that waits
// for the copper to start its frame: level 3 is the highest of the
// requests above the mask, and the vertical blank is among them.
bool vertical_blank_waits(const VideoNow& now, u16 requests, u32 mask) {
    return CustomChips::highest_interrupt_level(requests, mask) == 3 &&
           (requests & CustomChips::kVerticalBlank) != 0 && copper_frame_due(now);
}

// The moment the running task's own next interrupt can come due by time
// alone: ~0 for a task that takes none, 0 when one is due now. While the
// vertical blank waits for the copper to start its frame, the next request
// a higher level could take by time is reported instead, level 3 and below
// held as the vertical blank is.
u64 hardware_interrupt_due(void*) {
    if (running_task() != interrupt_owner) {
        return ~0ull;
    }
    const u64 now_us = clock_us();
    VideoNow now{};
    if (!g_video_timing.try_at(now_us, now)) {
        return 0;
    }
    const u64 due = amiga_hardware.next_timed_request_us(now, nullptr, 0,
                                                           program_interrupt_mask());
    if (due == 0 &&
        vertical_blank_waits(now, amiga_hardware.interrupt_requests(now),
                             program_interrupt_mask())) {
        return amiga_hardware.next_timed_request_us(now, nullptr, 0, 3);
    }
    return due;
}

bool takes_the_copper(u32 address) {
    const u32 reg = address - kCustomBase;
    return (reg >= CustomChips::COP1LCH && reg <= CustomChips::COPJMP2) ||
           reg == CustomChips::DMACON;
}

// The core that runs task, -1 for none. Asked without the lock, from a
// hardware write of any processor.
i32 core_running(u32 task) {
    const u32 cores = task_cores_count();
    for (u32 core = 0; core < cores; ++core) {
        const i32 slot = exec.scheduler().current_of(core);
        if (slot >= 0 && exec.scheduler().slot(static_cast<u32>(slot)).task_addr == task) {
            return static_cast<i32>(core);
        }
    }
    return -1;
}

// Wakes exec's interrupt task for a request that a handler SetIntVector put
// in place waits for, one that the copper, a key or a write raised. Safe
// with no lock held, as post_program_interrupt.
void post_vector_interrupt() {
    const u16 lines = exec.vector_lines();
    VideoNow now{};
    if (lines == 0 || !g_video_timing.try_at(clock_us(), now) ||
        (amiga_hardware.interrupt_requests(now) & lines) == 0) {
        return;
    }
    exec.ask_interrupts();
}

// Tells the program that owns INTENA that the hardware asks for an
// interrupt, so that it takes it between two blocks instead of at the next
// tick. Safe with no lock held, as translated code and the tick call it: it
// reads the chips, the video timing and the scheduler without taking a lock
// and only posts the translator's event.
void post_program_interrupt() {
    post_vector_interrupt();
    const u32 owner = interrupt_owner;
    if (owner == 0) {
        return;
    }
    u32 core = 0;
    if (!task_cores_self(core) || running_task() != owner) {
        const i32 at = core_running(owner);
        if (at < 0) {
            return;
        }
        core = static_cast<u32>(at);
    }
    VideoNow now{};
    if (!g_video_timing.try_at(clock_us(), now) ||
        amiga_hardware.interrupt_requests(now) == 0) {
        return;
    }
    jit.raise_interrupt(core);
}

// A write that has a processor's blit of size run, timed: the words of it
// the write runs, kWriteBlitWords at most; run_blit counts the rest.
void write_blit_size(void* ctx, u32 address, u32 bytes, u32 value, const BlitSize& size) {
    const u64 from = __builtin_ia32_rdtsc();
    static_cast<AmigaHardware*>(ctx)->write(address, bytes, value);
    const u64 words = u64{size.words} * size.rows;
    chipset_meter.blit_ran(words < kWriteBlitWords ? words : kWriteBlitWords,
                           __builtin_ia32_rdtsc() - from);
}

// Whether the program that owns INTENA has its own handler at the level 4
// autovector: exec serves the audio lines otherwise.
bool program_handles_audio() {
    u32 handler = 0;
    return machine.mem.read32(kLevel4Vector, handler) && handler != 0 &&
           handler != system_level4_vector &&
           (handler < kSystemHandler || handler >= kSystemHandlersEnd);
}

// Whether the program that owns INTENA takes the vertical blank with a
// handler of its own at the level 3 autovector.
bool program_takes_vertical_blank(u64 now_us) {
    u32 handler = 0;
    const bool own = machine.mem.read32(kLevel3Vector, handler) && handler != 0 &&
                     handler != system_level3_vector &&
                     (handler < kSystemHandler || handler >= kSystemHandlersEnd);
    return program_serves_vertical_blank(interrupt_owner != 0, amiga_hardware.custom().intena(),
                                         own, exec.interrupts_held_off(now_us));
}

// The INTREQ lines, the vertical blank aside, whose handlers the program
// that owns INTENA takes: its master bit is on, the interrupts are not
// held off, and the line's level autovector holds a handler of the
// program's own, not the system's saved vector nor one of its handlers.
u16 program_handled_lines(u64 now_us) {
    if (interrupt_owner == 0 || exec.interrupts_held_off(now_us)) {
        return 0;
    }
    const u16 intena = amiga_hardware.custom().intena();
    if ((intena & CustomChips::kMasterEnable) == 0) {
        return 0;
    }
    // Levels 1 and 5 have no system handler saved.
    const u32 system_vectors[] = {0, 0, system_level2_vector, system_level3_vector,
                                  system_level4_vector, 0, system_level6_vector};
    u16 lines = 0;
    for (u32 level = 1; level <= 6; ++level) {
        u32 handler = 0;
        if (!machine.mem.read32(kAutovectorBase + 4 * level, handler) || handler == 0 ||
            (handler & 1) != 0 || handler == system_vectors[level] ||
            (handler >= kSystemHandler && handler < kSystemHandlersEnd)) {
            continue;
        }
        lines = static_cast<u16>(lines | (CustomChips::level_requests(level) & intena));
    }
    return static_cast<u16>(lines & ~CustomChips::kVerticalBlank);
}

// Has this processor's timer come when the next audio request of the program
// that owns INTENA is due, so that its level 4 handler is entered as the
// block starts rather than at the next tick. With interrupts off, on the
// processor that runs the owner.
void wake_for_audio(const VideoNow& now) {
    if (!program_handles_audio()) {
        return;
    }
    const u64 due = amiga_hardware.lines_due_us(now, CustomChips::kAudioInterrupts);
    if (due != ~0ull && due > now.now_us) {
        (void)apic_wake_within_us(due - now.now_us);
    }
}

// After a write of the owner's that can move its next audio request.
void wake_owner_for_audio() {
    if (interrupt_owner == 0 || running_task() != interrupt_owner) {
        return;
    }
    const u64 flags = irq_save();
    VideoNow now{};
    if (g_video_timing.try_at(clock_us(), now)) {
        wake_for_audio(now);
    }
    irq_restore(flags);
}

// Whether a write can move an audio request: a channel's DMA going on or
// off, a period, or a word to play.
bool moves_audio_requests(u32 reg, u32 bytes, u32 value) {
    const u32 dmacon = bytes == 4 ? value >> 16 : value;
    return (reg == CustomChips::DMACON &&
            (dmacon & (Paula::kAudioDma | Paula::kDmaEnable)) != 0) ||
           Paula::moves_requests(reg) || (bytes == 4 && Paula::moves_requests(reg + 2));
}

// The register a write starts a blit at, BLTSIZE or BLTSIZH, and the word it
// writes there. A byte reaches its word with the byte in both halves, as on
// the 68000's bus; a long write reaches two words, second after the first.
struct BlitStart {
    bool starts;
    bool second;
    u32 reg;
    u16 value;
};

BlitStart blit_start_of(CustomChips& chips, u32 reg, u32 bytes, u32 value) {
    if (bytes == 1) {
        const u32 word = reg & ~1u;
        if (chips.starts_blit(word)) {
            return BlitStart{true, false, word, static_cast<u16>((value & 0xFF) * 0x0101)};
        }
        return BlitStart{false, false, 0, 0};
    }
    if (chips.starts_blit(reg)) {
        return BlitStart{true, false, reg, static_cast<u16>(bytes == 4 ? value >> 16 : value)};
    }
    if (bytes == 4 && chips.starts_blit(reg + 2)) {
        return BlitStart{true, true, reg + 2, static_cast<u16>(value)};
    }
    return BlitStart{false, false, 0, 0};
}

void hardware_write(void* ctx, u32 address, u32 bytes, u32 value) {
    jit.pace_point();
    wait_for_cia(address);
    const u32 reg = address - kCustomBase;
    CustomChips& chips = amiga_hardware.custom();
    const BlitStart blit = blit_start_of(chips, reg, bytes, value);
    if (blit.starts && blit.second) {
        // BLTDPTL and BLTSIZE, or BLTSIZV and BLTSIZH, in one write: the
        // first word goes in before the blit starts and takes its size.
        static_cast<AmigaHardware*>(ctx)->write(address, 2, value >> 16);
        const BlitSize size = chips.blit_size_of(blit.reg, blit.value);
        begin_processor_blit(size);
        write_blit_size(ctx, address + 2, 2, value & 0xFFFF, size);
        if (exec.vector_lines() != 0) {
            exec.ask_interrupts();
        }
        post_program_interrupt();
        return;
    }
    BlitSize size{0, 0};
    if (blit.starts) {
        size = chips.blit_size_of(blit.reg, blit.value);
        begin_processor_blit(size);
    }
    if (reg == CustomChips::INTENA && interrupt_owner == 0) {
        system_intena = amiga_hardware.custom().intena();
    }
    if (reg <= CustomChips::INTREQ && reg + bytes > CustomChips::INTENA) {
        __atomic_fetch_add(&interrupt_writes, 1u, __ATOMIC_RELEASE);
    }
    if (CustomChips::changes_collisions(reg, bytes) &&
        amiga_hardware.custom().collisions_wanted()) {
        collide_to_beam();
    }
    // The lines the beam has passed fetch from the pointers as they were:
    // a frame the beam has left is done before a handler at the vertical
    // blank loads the next frame's. They show the colours and the display
    // as they were too: a handler that waits for a line and changes the
    // colours changes that line and the ones after, not one it found
    // passed, whether or not a read of the beam brought the copper to it.
    if (CustomChips::moves_with_the_beam(reg, bytes) ||
        CustomChips::shows_from_the_beam(reg, bytes) ||
        CustomChips::steers_the_copper(reg, bytes) ||
        CustomChips::stops_the_copper(reg, bytes, value)) {
        catch_up_beam();
    }
    if (blit.starts) {
        write_blit_size(ctx, address, bytes, value, size);
    } else {
        static_cast<AmigaHardware*>(ctx)->write(address, bytes, value);
    }
    if (const u32 strobe = CustomChips::copper_strobe(reg, bytes); strobe != 0) {
        jump_copper(strobe);
    }
    if (takes_the_copper(address)) {
        copper_owner = running_task();
        give_back_standard_soon();
        follow_chip_input();
    }
    if (reg == CustomChips::INTENA) {
        interrupt_owner = running_task();
    }
    if ((reg >= Paula::AUD0LCH && reg <= Paula::kLastRegister) ||
        (reg == CustomChips::DMACON && (value & Paula::kAudioDma) != 0)) {
        audio_owner = running_task();
    }
    const bool audio = moves_audio_requests(reg, bytes, value);
    if (audio && (exec.vector_lines() & CustomChips::kAudioInterrupts) != 0) {
        exec.ask_interrupts();
    }
    // A handler's acknowledge, a new enable or a block: the next request may
    // come sooner than the next tick.
    if (audio || reg == CustomChips::INTENA || reg == CustomChips::INTREQ) {
        wake_owner_for_audio();
    }
    // A write that enables, sets or completes a request: INTREQ's own, a
    // blit's, or a channel's, which is due at once when a word or a block
    // starts.
    if (reg == CustomChips::INTENA || reg == CustomChips::INTREQ ||
        blit.starts || audio) {
        post_program_interrupt();
    }
    // A timer started, a mask or INTENA changed: a handler the CIA
    // resources run may be due sooner than exec's interrupt task waits for.
    // Translated code may write without the lock, so exec is only asked.
    if ((reg == CustomChips::INTENA || (address >= kHardwareStart && address < kCiaEnd)) &&
        cia_resource.has_handlers()) {
        exec.ask_interrupts();
    }
    // The same for the handlers SetIntVector put in place: a request, an
    // enable, a blit or a disk read that starts, whose request comes later.
    if ((reg <= CustomChips::INTREQ && reg + bytes > CustomChips::INTENA) ||
        blit.starts || reg == CustomChips::DSKLEN) {
        if (exec.vector_lines() != 0) {
            exec.ask_interrupts();
        }
    }
}

// The chips' registers as translated code reaches them.
m68k::HardwareHooks hardware_hooks() {
    m68k::HardwareHooks hooks{&hardware_read, &hardware_write, &amiga_hardware, kHardwareStart,
                              kHardwareEnd};
    hooks.steady_while = &hardware_steady_while;
    hooks.is_interrupt_enables = &hardware_is_interrupt_enables;
    hooks.quiet_until = &hardware_quiet_until;
    hooks.interrupt_due = &hardware_interrupt_due;
    return hooks;
}

// For the tick and the early wake of each processor: the processor running
// the task that enabled the interrupt takes it before its next block, and
// wakes for that task's next audio request. Raised every tick while
// requested, so one lost to a task switch comes again.
void raise_program_interrupt() {
    const u32 owner = interrupt_owner;
    u32 core = 0;
    VideoNow now{};
    if (owner == 0 || !task_cores_self(core) || running_task() != owner ||
        !g_video_timing.try_at(clock_us(), now)) {
        return;
    }
    if (amiga_hardware.interrupt_requests(now) != 0) {
        jit.raise_interrupt(core);
    }
    wake_for_audio(now);
}

// The program's handler takes the vertical blank of the frame now: the
// copper that waited at the top of the frame runs on, but no further than
// that line until the handler has had its time, as it is for the handlers
// exec calls. The cap ends at the tick that finds the handler's wait
// stale (end_stale_handler_wait), or at the handler's next read of the
// beam.
void serve_program_vertical_blank(const VideoNow& now) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    if (now.frames > vertb_served_frame) {
        vertb_served_frame = now.frames;
    }
    if (now.standard == copper_beam_standard) {
        const u64 from = copper_beam.serve(CustomChips::kVerticalBlank, now.frames);
        if (copper_beam.held() == 0) {
            copper_held_since_us = 0;
        }
        if (from != ~0ull) {
            copper_beam.cap_at(from);
            handler_read_us = copper_beam.capped() ? clock_us() : 0;
        }
    }
    copper_beam_lock.unlock(saved);
}

// The translator's interrupt hook, with the lock held between two blocks:
// the highest enabled request above the task's mask enters its autovector,
// unless the program has not taken it from the system. A vertical blank
// waits until the copper has started its frame, so that its handler acts
// after the copper read the top of its list, as on the chips. The vertical
// blank counts as taken only when its request was among those delivered.
void take_program_interrupt(void*) {
    const u32 owner = interrupt_owner;
    if (owner == 0 || running_task() != owner || exec.this_task() != owner) {
        return;
    }
    if (const u32 handler_level = program_handler_level; handler_level != 0) {
        // The handler's mask is back below its level once its RTE has run.
        if (program_interrupt_mask() < handler_level) {
            const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
            if (program_handler_level == handler_level) {
                copper_beam.release();
                copper_held_since_us = 0;
                program_handler_level = 0;
            }
            copper_beam_lock.unlock(saved);
        } else {
            // Still in the handler: the hook runs again to see it return.
            u32 core = 0;
            if (task_cores_self(core)) {
                jit.raise_interrupt(core);
            }
        }
    }
    const VideoNow now = g_video_timing.at(clock_us());
    const u16 requests = amiga_hardware.interrupt_requests(now);
    if (requests == 0) {
        return;
    }
    const u32 mask = program_interrupt_mask();
    if (vertical_blank_waits(now, requests, mask)) {
        return;
    }
    for (u32 level = CustomChips::highest_interrupt_level(requests, mask); level >= 1;
         --level) {
        if (level <= mask || (requests & CustomChips::level_requests(level)) == 0) {
            continue;
        }
        if (exec.enter_interrupt(level)) {
            if (level == 3 && (requests & CustomChips::kVerticalBlank) != 0) {
                amiga_hardware.custom().take_vertical_blank(now.frames);
                serve_program_vertical_blank(now);
            }
            if (level == 3) {
                // The handler sees the blit's request it was entered for.
                amiga_hardware.custom().poll_blit(now.now_us);
            }
            if (level == 4) {
                // The handler sees the requests of the blocks that started.
                amiga_hardware.custom().poll_audio(now.now_us);
            }
            bool waiting = false;
            const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
            if ((CustomChips::level_requests(level) & copper_beam.held()) != 0) {
                program_handler_level = level;
                waiting = true;
            }
            copper_beam_lock.unlock(saved);
            if (waiting) {
                // The hook runs again at the handler's end, to let the
                // copper go on.
                u32 core = 0;
                if (task_cores_self(core)) {
                    jit.raise_interrupt(core);
                }
            }
            return;
        }
    }
}

// A program that ended, or was ended, with the interrupts still its own
// takes no more, and the hardware is left as the system had it: INTENA as
// before the program wrote it, CIA-B quiet and the level 2, 3, 4 and 6
// autovectors back, so that a program that writes INTENA next does not
// reach a handler in memory freed with this one. The program's exception
// vectors go back too, unless it handed its code to tasks through
// cli_Module that outlive it.
void give_back_interrupts_of(u32 task) {
    if (task == 0) {
        return;
    }
    cia_resource.give_back_of(task);
    exec.give_back_vectors_of(task);
    if (task == interrupt_owner) {
        interrupt_owner = 0;
        const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
        program_handler_level = 0;
        copper_beam_lock.unlock(saved);
        amiga_hardware.give_back_interrupts(system_intena);
        native::Bus bus(machine);
        bus.w32(kLevel2Vector, system_level2_vector);
        bus.w32(kLevel3Vector, system_level3_vector);
        bus.w32(kLevel4Vector, system_level4_vector);
        bus.w32(kLevel6Vector, system_level6_vector);
        log_line("interrupts: given back for an ended program");
    }
    // Not while another program holds the interrupts: the autovectors in
    // the table are its own.
    if (interrupt_owner == 0 && exec.task_ends_program(task)) {
        (void)install_system_vectors(machine.mem);
    }
    follow_chip_input();
}

// A program that ended, or was ended, with Paula's channels playing: they
// stop, as its own end would have stopped them.
void give_back_audio_of(u32 task) {
    if (task == 0 || task != audio_owner) {
        return;
    }
    audio_owner = 0;
    CustomChips& chips = amiga_hardware.custom();
    if ((chips.dmacon() & Paula::kAudioDma) != 0) {
        chips.write_word(CustomChips::DMACON, Paula::kAudioDma);
        log_line("audio: channels stopped for an ended program");
    }
}

// A program that took the copper over, or showed a View, and ended gives
// the display back to the front screen, whether or not it pointed the
// copper back itself, and the Workbench screen is drawn again where the
// program's writes damaged it.
void give_back_copper_of(u32 task) {
    if (task == 0 || (task != copper_owner && task != view_owner)) {
        return;
    }
    if (task == copper_owner) {
        copper_owner = 0;
    }
    if (task == view_owner) {
        view_owner = 0;
    }
    CustomChips& chips = amiga_hardware.custom();
    if (graphics.system_copper_list() == 0) {
        return;
    }
    const bool held = chips.cop1lc() != graphics.system_copper_list() ||
                      chips.cop2lc() != graphics.system_view_list();
    if (graphics.program_view_shown()) {
        graphics.show_system_view();
    }
    if (held) {
        point_copper_at_system();
        log_line("display: copper given back for an ended program");
    }
    follow_chip_input();
    intuition.redraw_workbench_screen();
}

constexpr bool is_console_printable(u8 c) {
    return (c >= 0x20 && c <= 0x7e) || c >= 0xa0;
}

u32 console_read(void* ctx, u8* buf, u32 size) {
    Console& c = *static_cast<Console*>(ctx);
    if (buf == nullptr || size == 0) {
        return 0;
    }
    c.shell.begin_input();
    u32 len = 0;
    for (;;) {
        // The system monitor ended the program that reads: the line ends.
        if (jit.stop_requested()) {
            if (len > 0) {
                c.shell.end_line();
            }
            return 0;
        }
        u8 ch = 0;
        if (!key_queue_pop(c, ch)) {
            if (!usb_keyboard_possible()) {
                if (len > 0) {
                    c.shell.end_line();
                }
                return 0;
            }
            task_host_poll(nullptr);
            c.input_wait = true;
            wait_for_work(c, false);
            c.input_wait = false;
            continue;
        }
        if (ch == ctrl_backslash) {
            c.shell.end_line();
            return 0;
        }
        if (ch == '\n') {
            c.shell.end_line();
            buf[len++] = '\n';
            return len;
        }
        if (ch == '\b') {
            c.shell.scroll_to_bottom();
            if (len > 0) {
                --len;
                c.shell.erase_last();
            }
            continue;
        }
        if (is_console_printable(ch)) {
            c.shell.scroll_to_bottom();
            if (len + 1 < size && len < Shell::kMaxLine) {
                buf[len++] = ch;
                c.shell.echo(ch);
            }
        }
    }
}

bool console_ready(void* ctx, u32 timeout_us) {
    Console& c = *static_cast<Console*>(ctx);
    if (c.key_count > 0) {
        return true;
    }
    if (!usb_keyboard_possible()) {
        return false;
    }
    poll_mouse();
    poll_keys();
    if (c.key_count > 0) {
        return true;
    }
    if (timeout_us == 0 || clock_us() == 0) {
        return false;
    }
    const u64 until = clock_us() + timeout_us;
    for (u64 now = clock_us(); now < until; now = clock_us()) {
        task_host_poll(nullptr);
        if (c.key_count > 0) {
            return true;
        }
        if (jit.stop_requested()) {
            return false;
        }
        if (!usb_keyboard_possible()) {
            return false;
        }
        c.input_wait = true;
        wait_for_work(c, false, until - now);
        c.input_wait = false;
    }
    return false;
}

// Registers a console's output and input with dos.
void register_console(u8 index) {
    dos.set_console(index, &console_write, &console_read, &console_ready, &consoles[index]);
}

// The dev link's console: what its programs write goes to the PC, and their
// input is empty.
void link_write(void*, const u8* data, u32 bytes) { devlink_output(data, bytes); }

u32 link_read(void*, u8*, u32) { return 0; }

bool link_ready(void*, u32) { return false; }

void link_task(void* arg);

// Starts the DevLink task, which does the dev link's dos work in a process
// of its own on the link console. Without it the link answers such
// requests with "not ready".
void start_link_task() {
    dos.set_console(static_cast<u8>(Dos::kLinkConsole), &link_write, &link_read, &link_ready,
                    nullptr);
    u32 process = 0;
    if (!dos.create_link_process(process)) {
        log_line("devlink: no process for the DevLink task");
        return;
    }
    if (exec.spawn_native(process, &link_task, nullptr, 0, true) == 0) {
        log_line("devlink: cannot start the DevLink task");
        return;
    }
    link_process = process;
    devlink_task_started();
}

// The system's own windows on the screen a redraw of the Workbench reaches:
// a shell's text, and the CON: and RAW: windows' terminals.
void redraw_system_windows(void*, u32 screen) {
    for (Console& c : consoles) {
        if (c.shell.is_open() && intuition.window_screen(c.shell.window()) == screen) {
            c.shell.redraw();
        }
    }
    con_handler.redraw_windows(screen);
}

void reclaim_after_task(void* ctx, u32 task);
bool end_shell_of(void* ctx, u32 task);

// A 68000 runs at twice the colour clock of the video standard and a 68020
// at four times it.
u32 cpu_clock_for(VideoStandard standard) {
    return timing_of(standard).colour_clock_hz *
           (jit.cpu_model() == m68k::CpuModel::M68000 ? 2u : 4u);
}

// Prepares guest memory, the translator, exec, utility and dos. Logs one
// line and returns false when a step fails.
bool start(const BootInfo& info, PhysAllocator& pages, const Drives& drives, BootMode mode) {
    const bool boot_block = mode == BootMode::BootBlock;
    page_allocator = &pages;
    if (!make_consoles(pages)) {
        fail("no memory for the shells");
        return false;
    }
    m68k::CodeRegion region{};
    if (!code_region_create(info, pages, code_region_bytes, region)) {
        fail("no code region");
        return false;
    }
    // The watch on stores to code, sized for the most guest memory there
    // can be.
    constexpr u64 marks_pages = (sizeof(m68k::Jit::CodeMarks) + 4095) / 4096;
    const u64 marks = pages.alloc_pages(marks_pages);
    if (marks == 0) {
        fail("code watch init failed");
        return false;
    }
    // All the memory the PC can spare, up to the guest's limit, in whole
    // 2 MiB blocks from the top down, so the kernel keeps the memory below
    // 4 GiB that some controllers need.
    const u64 shadow_bytes =
        (u64{info.fb.width} * info.fb.height * 4 + (2ull << 20) - 1) & ~((2ull << 20) - 1);
    const u64 keep_pages = (kernel_reserve_bytes + shadow_bytes) / page_size;
    PhysRun guest_runs[kGuestRunCapacity];
    u32 run_count = 0;
    const u64 clear_start = clock_us();
    const u64 guest_pages =
        pages.claim_high_blocks(m68k::kGuestBytes / page_size, kGuestAlignPages, keep_pages,
                                keep_pages, kFourGiBPage, guest_runs, kGuestRunCapacity, run_count);
    const u64 clear_ms = (clock_us() - clear_start) / 1000;
    auto release_guest = [&] {
        for (u32 i = 0; i < run_count; ++i) {
            pages.free_pages(guest_runs[i].phys, guest_runs[i].pages);
        }
    };
    if (guest_pages * page_size < m68k::kChipBytes) {
        release_guest();
        fail("no memory for the guest");
        return false;
    }
    const u32 guest_bytes = static_cast<u32>(guest_pages * page_size);
    const u32 fast_bytes = guest_bytes - m68k::kChipBytes;
    u64 high_bytes = 0;
    for (u32 i = 0; i < run_count; ++i) {
        if (guest_runs[i].phys >= (4ull << 30)) {
            high_bytes += guest_runs[i].pages * page_size;
        }
    }
    serial::write("memory: chip ");
    serial::write_dec(m68k::kChipRamBytes >> 20);
    serial::write(" MiB, fast ");
    serial::write_dec(fast_bytes >> 20);
    serial::write(" MiB\n");
    serial::write("memory: guest in ");
    serial::write_dec(run_count);
    serial::write(run_count == 1 ? " range" : " ranges");
    if (high_bytes != 0) {
        serial::write(", ");
        serial::write_dec(high_bytes >> 20);
        serial::write(" MiB above 4 GiB");
    }
    serial::write("\n");
    serial::write(guest_bytes == m68k::kGuestBytes
                      ? "memory: fast memory at the guest's limit\n"
                      : "memory: fast memory limited by the PC's memory\n");
    serial::write("memory: cleared ");
    serial::write_dec(guest_bytes >> 20);
    serial::write(" MiB in ");
    serial::write_dec(clear_ms);
    serial::write(" ms\n");

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    // The top 2 MiB of fast memory stay unmapped and out of exec's list,
    // inside the bounds translated code checks: C:holetest reads there.
    constexpr u32 kHoleBytes = 2u << 20;
#else
    constexpr u32 kHoleBytes = 0;
#endif
    u8* const guest_base = guest_map(pages, guest_runs, run_count, guest_bytes - kHoleBytes);
    u8* guest_ptr = guest_base;
    if (guest_ptr == nullptr) {
        // The direct map reaches one run as one block, several not.
        if (run_count != 1) {
            release_guest();
            fail("no memory for the guest map");
            return false;
        }
        serial::write("memory: guest left in the direct map\n");
        guest_ptr = pages.to_ptr(guest_runs[0].phys);
    }

    m68k::decode_init();
    machine.cpu = m68k::CpuState{};
    machine.mem = m68k::GuestMemory{guest_ptr, guest_bytes};
    machine.jit = nullptr;
    if (!jit.init(region, machine)) {
        fail("translator init failed");
        return false;
    }
    jit.set_address_mask(address_mask);
    // The processor the monitor's Hardware tab chose; Auto gives a boot
    // block the A500's 68000 it was written for, and AmigaDOS a 68020.
    const monitor_prefs::Hardware chosen = g_machine_choice.chosen();
    const monitor_prefs::CpuChoice cpu = resolve_cpu(chosen.cpu, boot_block);
    const bool auto_cpu = chosen.cpu == monitor_prefs::CpuChoice::Auto;
    jit.set_cpu_model(cpu == monitor_prefs::CpuChoice::M68000 ? m68k::CpuModel::M68000
                                                              : m68k::CpuModel::M68020);
    // The machine starts as PAL, before g_video_timing is initialised below,
    // and copper_beam_standard holds it.
    jit.set_cpu_clock(cpu_clock_for(copper_beam_standard));
    serial::write(cpu == monitor_prefs::CpuChoice::M68000 ? "m68k: processor 68000"
                                                          : "m68k: processor 68020");
    serial::write(auto_cpu ? "\n" : ", as chosen\n");
    const bool max_speed = chosen.max_speed == monitor_prefs::MaxSpeedChoice::On;
    __atomic_store_n(&pacing_on, !max_speed, __ATOMIC_RELAXED);
    serial::write(monitor_prefs::speed_line(max_speed, cpu));
    serial::write("\n");
    vram_window_open(machine, jit, pages, guest_bytes, guest_base != nullptr);
    // What the guest cannot reach goes to RAM:, the disk caches and
    // private memory.
    (void)high_memory_claim(pages, keep_pages);
    if (HighPool* pool = high_pool(); pool != nullptr) {
        hard_disks_use_high_memory(pages, *pool);
    }
    // The machine starts as a PAL one, whatever boots: the default monitor's
    // modes are then PAL's, and so is a program's display until an NTSC
    // screen comes to the front or the program picks NTSC with BEAMCON0.
    g_video_timing.init(&task_host_now_us, nullptr, VideoStandard::Pal);
    serial::write("m68k: video standard PAL\n");
    amiga_hardware.init(g_video_timing, &task_host_now_us, nullptr);
    // The chips programs find, and what the display modes and GfxBase say
    // of them; Hombre's chip set is AGA's to programs.
    const Chipset chips = hardware_chipset(chosen.chipset);
    amiga_hardware.custom().set_chipset(chips);
    display_modes::set_chip_limit(chip_limit_of(chosen.chipset));
    graphics.set_chip_rev_bits(chip_rev_bits(chips));
    serial::write("m68k: chip set ");
    serial::write(monitor_prefs::chipset_label(chosen.chipset));
    serial::write("\n");
    amiga_hardware.set_floppy_turbo(chosen.floppy == monitor_prefs::FloppyChoice::Turbo);
    serial::write("m68k: floppy ");
    serial::write(monitor_prefs::floppy_label(chosen.floppy));
    serial::write("\n");
    chip_keyboard.set_joystick_enabled(chosen.joystick == monitor_prefs::JoystickChoice::On);
    serial::write("m68k: joystick ");
    serial::write(monitor_prefs::joystick_label(chosen.joystick));
    serial::write("\n");
    g_machine_choice.set_running(cpu, auto_cpu, chosen.chipset, chosen.floppy, max_speed);
    amiga_hardware.set_change_hook([](void*) { jit.hardware_changed(); }, nullptr);
    const u32 chip_bytes =
        machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
    amiga_hardware.set_chip_memory(machine.mem.base, chip_bytes);
    hardware_mixer.set_reader(&read_chip_sample, nullptr);
    if (!jit.set_hardware(hardware_hooks())) {
        fail("translator hardware failed");
        return false;
    }
    jit.set_interrupt_hook(&take_program_interrupt, nullptr);
    // A Kickstart machine runs with the system's exception vectors and its
    // interrupts on; a boot block gets the machine as it powers on, with an
    // empty vector table and INTENA clear.
    if (!boot_block) {
        if (!install_system_vectors(machine.mem)) {
            fail("system vectors failed");
            return false;
        }
        amiga_hardware.custom().write_word(
            CustomChips::INTENA,
            static_cast<u16>(CustomChips::kSetClear | AmigaHardware::kKickstartIntena));
    }
    keep_system_vectors();
    g_log = &log_line;
    jit.set_stack_probe(&host_stack_left, nullptr);
    TaskHost host = task_host();
    // With more processors than the boot one, the tasks run on all of them.
    const u32 cores = task_cores_prepare(task_stacks, &core_entry);
    if (cores > 1) {
        task_cores_host(host);
    }
    // A program that waits in a loop halts its processor, one alone too, and
    // one that is paced waits for its clock.
    jit.set_idle_hooks(task_cores_idle_hooks());
    jit.set_pace_hook(&pace_running_task, nullptr);
    jit.set_bus_model(true);
    exec.set_task_host(host);
    exec.set_rescue_source(&take_rescue_request, nullptr);
    if (!exec.init(machine, free_start, m68k::kChipBytes, guest_bytes - kHoleBytes)) {
        fail("exec init failed");
        return false;
    }
    exec.set_high_figures_source(
        HighFiguresSource{nullptr, [](void*, HighFigures& out) { high_memory_figures(out); }});
    // Programs that ask get private memory above 2 GiB, on a machine with
    // memory past the guest whose guest has its own tables.
    if (HighPool* pool = high_pool(); pool != nullptr && guest_base != nullptr &&
                                      private_map_init(pages, *pool)) {
        exec.set_private_host(private_map_host(), pool->total_blocks());
    }
    // Programs look in the ROM for the system's version: the range shows a
    // header and exec's ID string, which now lie there.
    if (install_rom_image(machine.mem, exec.exec_base(), kHombreLibVersion, kExecRevision)) {
        amiga_hardware.set_rom(machine.mem.base + kRomStart);
    }
    exec.set_idle_hook(IdleHook{&hook_trampoline, nullptr});
    exec.set_end_hook(&end_shell_of, nullptr);
    exec.set_forbid_watch(forbid_watch());
#ifdef HOMBRE_PATCH_SELFTEST
    patch_self_test();
#endif
    monitor_set_host(monitor_host());
    // From here the monitor's tick applies at once; a pick made while the
    // machine was starting (the boot monitor only picked it) takes effect now.
    apply_max_speed(g_machine_choice.chosen().max_speed == monitor_prefs::MaxSpeedChoice::On);
    g_machine_choice.set_tick_live(true);
    if (!timer_device.init(machine, exec)) {
        fail("timer init failed");
        return false;
    }
    if (!audio_device.init(machine, exec)) {
        fail("audio device init failed");
        return false;
    }
    if (!scsi_device.init(machine, exec, drives.units)) {
        fail("scsi device init failed");
        return false;
    }
    if (!trackdisk_device.init(machine, exec, drives.floppy_units, "trackdisk.device", true)) {
        fail("trackdisk device init failed");
        return false;
    }
    if (!exec.add_timer_drop_hook(&reclaim_after_task, nullptr)) {
        fail("exec task hook init failed");
        return false;
    }
    if (!utility.init(machine, exec)) {
        fail("utility init failed");
        return false;
    }
    if (!layers.init(machine, exec)) {
        fail("layers init failed");
        return false;
    }
    if (!version_library.init(machine, exec)) {
        fail("version init failed");
        return false;
    }
    if (!mathieeesingbas_library.init(machine, exec)) {
        fail("mathieeesingbas init failed");
        return false;
    }
    if (!bsdsocket.init(machine, exec)) {
        serial::write("bsdsocket: not made\n");
    }
    if (!expansion_library.init(machine, exec)) {
        fail("expansion init failed");
        return false;
    }
    if (!battclock.init(machine, exec, &task_host_now_us, nullptr)) {
        fail("battclock init failed");
        return false;
    }
    if (!cia_resource.init(machine, exec, cia_host())) {
        fail("cia resources init failed");
        return false;
    }
    exec.set_chip_lines(chip_lines());
    if (!keymap_library.init(machine, exec)) {
        fail("keymap init failed");
        return false;
    }
    if (!console_device.init(machine, exec, keymap_library)) {
        fail("console device init failed");
        return false;
    }
    if (!input_device.init(machine, exec)) {
        fail("input device init failed");
        return false;
    }
    input_device.set_sink(&input_event, nullptr);
    intuition.set_key_repeat_hook(
        [](u64 delay_us, u64 period_us) { input_device.set_key_repeat(delay_us, period_us); });
    // Any program may store a branch into its own code and run it in the same
    // block, without a CacheClearU, so stores to code are watched for every
    // program, not only for a boot block.
    if (marks == 0 ||
        !jit.set_code_watch(
            reinterpret_cast<m68k::Jit::CodeMarks*>(page_allocator->to_ptr(marks)))) {
        fail("code watch init failed");
        return false;
    }
    amiga_hardware.set_written_hook(
        [](void*, u32 addr, u32 bytes) { jit.memory_written(addr, bytes); }, nullptr);
    // A program started from AmigaDOS may load by the drive hardware as a
    // boot block does, once it has taken the machine over.
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        if (drives.floppy_image[n] != nullptr) {
            amiga_hardware.set_floppy_image(n, drives.floppy_image[n], drives.floppy_bytes[n]);
            amiga_hardware.set_floppy_writable(n, drives.floppy_writable[n]);
        }
    }
    amiga_hardware.set_floppy_written_hook(
        [](void*, u32 drive, u32 track, u32 mask) { boot_disk_dma_written(drive, track, mask); },
        nullptr);
    floppy_model_live = true;
    if (boot_block) {
        boot_input_live = true;
        amiga_hardware.set_chip_input(true);
        machine_owns_display = true;
        display_modes::configure_hombre(static_cast<u32>(info.fb.width),
                                        static_cast<u32>(info.fb.height),
                                        machine.mem.ram_size > m68k::kChipBytes
                                            ? machine.mem.ram_size - m68k::kChipBytes
                                            : 0);
        if (!graphics.init(machine, exec, display)) {
            fail("graphics init failed");
            return false;
        }
        graphics.set_video_memory(vram_video_memory());
        graphics.set_view_loaded(&view_loaded, nullptr);
        graphics.set_blitter_busy(&blit_rows_left, nullptr);
        start_system_copper();
        start_amiga_display(info, 0);
        return true;
    }
    // A Startup-Sequence makes T: and ENV: itself; make_ram_defaults sees
    // to them once it is over, or when there is none.
    dos.defer_ram_defaults();
    // RAM:'s files go past the guest when the machine has memory there.
    if (HighStore* store = high_memory_ram_store(); store != nullptr) {
        dos.set_high_store(store);
    }
    // The archives' cache and sources take their blocks from the same pool.
    archive_mounts_init(dos, high_pool(), pages);
    if (!dos.init(machine, exec, drives, &console_write, &consoles[0])) {
        fail("dos init failed");
        return false;
    }
    // ARCHIVES/ on the boot volume: the devices exist before the startup
    // sequence runs.
    archive_mounts_boot(dos);
    // DEVS:DataTypes shows the descriptors of the pictures Hombre reads
    // itself, beside those the disk has.
    if (!datatype_descriptors::register_on(dos)) {
        fail("datatype descriptors failed");
        return false;
    }
    if (dos.boot_device_node() != 0 &&
        !expansion_library.add_boot_node(machine, exec, dos.boot_device_node(), 0)) {
        fail("boot node failed");
        return false;
    }
    splash_progress(7, kSplashKernelSteps);
    if (!icon.init(machine, exec, dos)) {
        fail("icon init failed");
        return false;
    }
    icon.set_drawing(&graphics, &intuition);
    if (!workbench.init(machine, exec, dos, graphics, intuition, gadtools, icon)) {
        fail("workbench init failed");
        return false;
    }
    workbench.set_run_command(&run_in_new_shell, nullptr);
    dos.set_new_shell(&open_new_shell, nullptr);
    intuition.set_screen_redraw(&redraw_system_windows, nullptr);
    consoles[0].index = 0;
    consoles[0].process = dos.process();
    consoles[0].cli = 1;
    consoles[0].open = true;
    register_console(0);
    start_link_task();
    start_dos_clock();
    machine.cpu.a[7] = boot_stack;
    open_amiga_screen(info);
    // Intuition takes the pointer, the keys and its ticks in a task of its
    // own, on its own 68000 stack, from here on.
    if (!intuition.start_input_task()) {
        fail("intuition input task failed");
        return false;
    }
    if (exec.multiprocessor()) {
        task_cores_start();
    }
    return true;
}


// What a finished program may have left behind: its windows and screens, the
// messages it never replied to and the signals it allocated. Ending child
// tasks and resetting signals belongs to the boot task; a shell's command
// runs on the shell's own task.
void reclaim_windows_of(u32 task) {
    if (amiga_screen == 0) {
        return;
    }
    u32 keep[Dos::kMaxConsoles]{};
    u32 count = 0;
    for (Console& c : consoles) {
        if (c.shell.is_open()) {
            keep[count++] = c.shell.window();
        }
    }
    intuition.reclaim_owned_by(task, keep, count, amiga_screen);
}

// Takes back what the program task ran left behind when it ended.
void reclaim_after_program(u32 task) {
    if (exec.this_task() == dos.process()) {
        exec.end_child_tasks();
        exec.reset_nest_counts();
        exec.reset_task_signals();
    }
    reclaim_windows_of(task);
    give_back_copper_of(task);
    give_back_interrupts_of(task);
    give_back_audio_of(task);
    bsdsocket.close_left_open(task);
    intuition.reopen_workbench_closed_by(task);
}

// A task exec removes, a program the Workbench started among them, leaves
// its windows, screens and messages behind as well.
void reclaim_after_task(void*, u32 task) {
    if (task != 0) {
        reclaim_windows_of(task);
        give_back_copper_of(task);
        give_back_interrupts_of(task);
        give_back_audio_of(task);
        intuition.reopen_workbench_closed_by(task);
    }
}

// A Ctrl+C pressed at a prompt belongs to no command.
void clear_ctrl_c(u32 process) {
    u32 recvd = 0;
    if (process != 0 && machine.mem.read32(process + ndk::TC_SIGRECVD, recvd)) {
        machine.mem.write32(process + ndk::TC_SIGRECVD, recvd & ~sigbreakf_ctrl_c);
    }
}

bool reopen_boot_shell(Console& boot);

// A program that the processor stopped is reported in the shell it ran
// from as well as on serial, as AmigaOS reports a software failure: the
// boot shell gets its window back first if the program closed it.
void tell_of_failure(Console& c, const char* path, const char* what) {
    if (c.index == 0) {
        (void)reopen_boot_shell(c);
    }
    if (!c.shell.is_open()) {
        return;
    }
    char line[160];
    usize length = 0;
    auto add = [&](const char* text) {
        for (; *text != '\0' && length + 1 < sizeof line; ++text) {
            line[length++] = printable_char(static_cast<u8>(*text));
        }
        line[length] = '\0';
    };
    add(path);
    add(": the program failed: ");
    add(what);
    c.shell.print_line(line);
}

// Runs the command in process, from that process's own task, and reports
// on serial how it went; out says so too. A shell's console notes that a
// command runs, and that the system monitor stopped it.
void execute_in(u32 process, const char* path, const char* args, u32 input, u32 output,
                DevLinkRunResult& out, Console* console = nullptr) {
    out.loaded = true;
    out.stopped = false;
    out.rc = 0;
    out.text[0] = '\0';
    serial::write("m68k: running ");
    write_filtered(path);
    serial::write("\n");

    machine.cpu.exit = ExitReason::None;
    u32 result = 0;
    clear_ctrl_c(process);
    if (console != nullptr) {
        console->command_running = true;
    }
    const bool ok =
        dos.run_command_in(process, path, args, result, block_budget, input, output);
    if (console != nullptr) {
        console->command_running = false;
        console->filter.reset();
        // Only an End from the system monitor stops a command with Stopped.
        if (machine.cpu.exit == ExitReason::Stopped) {
            console->stop_script = true;
        }
    }
    reclaim_after_program(process);
    // Only now, with its windows closed, does what the command left go,
    // when the system monitor ended it.
    exec.end_program(process);
    intuition.flush_palette();
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }

    const m68k::CpuState& cpu = machine.cpu;
    serial::write("m68k: ");
    if (ok) {
        write_filtered(path);
        serial::write(" returned ");
        serial::write_dec(result);
        out.rc = result;
    } else if (cpu.exit == ExitReason::None) {
        // run_command_in fails without running anything only when it cannot
        // load the program.
        serial::write("could not load ");
        write_filtered(path);
        out.loaded = false;
    } else {
        usize length = 0;
        auto add = [&](const char* text) {
            for (; *text != '\0' && length + 1 < sizeof out.text; ++text) {
                out.text[length++] = *text;
            }
            out.text[length] = '\0';
        };
        auto add_hex = [&](u64 value) {
            char digits[17];
            if (format_u64(digits, sizeof digits, value, 16) != 0) {
                add(digits);
            }
        };
        add(cpu.exit == ExitReason::Budget ? "budget exhausted" : m68k::exit_reason_name(cpu.exit));
        add(" at pc=0x");
        add_hex(cpu.pc);
        // An untranslated or illegal opcode, or an A-line call without a
        // native: the word at pc tells them apart.
        u32 op = 0;
        if ((cpu.exit == ExitReason::Unimplemented || cpu.exit == ExitReason::Illegal) &&
            machine.mem.read16(cpu.pc & address_mask, op)) {
            add(" op=0x");
            add_hex(op);
        }
        serial::write(out.text);
        out.stopped = true;
        out.rc = result;
    }
    serial::write("\n");
    serial_at_line_start = true;
    if (out.stopped && console != nullptr) {
        tell_of_failure(*console, path, out.text);
    }
}

// Runs the command in the console's process and reports on serial how it
// went. False when the program cannot be loaded; any other end is reported
// and counts as run.
bool execute(Console& c, const char* path, const char* args, u32 input = 0, u32 output = 0) {
    DevLinkRunResult result{};
    execute_in(c.process, path, args, input, output, result, &c);
    return result.loaded;
}

// The job the DevLink task does, too large for its stack.
constinit DevLinkJob link_job{};

// Writes a file the PC sent. Its bytes stay put until the job is done.
void link_put_file(const DevLinkJob& job) {
    u32 error = 0;
    if (dos.write_file(job.path, job.data, job.bytes, error)) {
        devlink_job_done(true, "");
        return;
    }
    char text[80];
    if (dos.fault(error, text, sizeof text) == 0) {
        char digits[12];
        format_u64(digits, sizeof digits, error, 10);
        u32 at = 0;
        for (const char* p = "dos error "; *p != '\0'; ++p) {
            text[at++] = *p;
        }
        for (const char* p = digits; *p != '\0' && at + 1 < sizeof text; ++p) {
            text[at++] = *p;
        }
        text[at] = '\0';
    }
    devlink_job_done(false, text);
}

// Runs a program for the PC, found as the shell finds commands, with what
// it writes going to the PC and nothing to read.
void link_run(const DevLinkJob& job) {
    char command[Dos::kMaxPath];
    const char* path =
        dos.find_command(job.path, command, sizeof command, link_process) ? command : job.path;
    DevLinkRunResult result{};
    execute_in(link_process, path, job.args, 0, 0, result);
    devlink_job_done_run(result);
}

// The DevLink task: sleeps until the dev link posts a job, then does it.
// It never ends.
void link_task(void*) {
    for (;;) {
        while (devlink_take_job(link_job)) {
            if (link_job.kind == DevLinkJob::PutFile) {
                link_put_file(link_job);
            } else {
                link_run(link_job);
            }
        }
        if (!exec.await_signals(ndk::SIGF_SINGLE, ~u64{0})) {
            wait_for_interrupt();
        }
    }
}

Console& typed_console(void* ctx) { return *static_cast<TypedShell*>(ctx)->console; }

void shell_print(void* ctx, const char* text) {
    if (text == nullptr) {
        return;
    }
    Console& c = typed_console(ctx);
    u32 len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    if (c.out_handle != 0) {
        dos.write_handle(c.out_handle, reinterpret_cast<const u8*>(text), len);
        return;
    }
    console_write(&c, reinterpret_cast<const u8*>(text), len);
}

// The handles a command's < and > name, opened: false, with the reason
// printed, when one cannot be. A backquoted command's output goes to the
// capture file unless it names its own.
bool open_redirections(Console& c, u32& input, u32& output, bool& own_output) {
    input = 0;
    output = 0;
    own_output = false;
    // How the last command ended must not stop dos opening the files.
    machine.cpu.exit = ExitReason::None;
    if (c.redirect_in[0] != '\0') {
        input = dos.open_redirection(c.redirect_in, false, false);
        if (input == 0) {
            shell_print(&c.typed, "Unable to open redirection file ");
            shell_print(&c.typed, c.redirect_in);
            shell_print(&c.typed, "\n");
            dos.set_return_code(20);
            return false;
        }
    }
    if (c.redirect_out[0] != '\0') {
        output = dos.open_redirection(c.redirect_out, true, c.redirect_append);
        if (output == 0) {
            dos.close_redirection(input);
            input = 0;
            shell_print(&c.typed, "Unable to open redirection file ");
            shell_print(&c.typed, c.redirect_out);
            shell_print(&c.typed, "\n");
            dos.set_return_code(20);
            return false;
        }
        own_output = true;
    } else {
        output = c.capture_handle;
    }
    return true;
}

void close_redirections(u32 input, u32 output, bool own_output) {
    dos.close_redirection(input);
    if (own_output) {
        dos.close_redirection(output);
    }
}

void copy_name(char* to, const char* from) {
    u32 n = 0;
    if (from != nullptr) {
        for (; from[n] != '\0' && n < Shell::kMaxLine; ++n) {
            to[n] = from[n];
        }
    }
    to[n] = '\0';
}

void typed_redirect(void* ctx, const char* input, const char* output, bool append) {
    Console& c = typed_console(ctx);
    copy_name(c.redirect_in, input);
    copy_name(c.redirect_out, output);
    c.redirect_append = append;
}

// Prints the prompt of the shell on the console.
void write_shell_prompt(Console& c) {
    char buf[260];
    format_prompt(dos, c.cli, buf, sizeof buf, c.process);
    c.shell.write_prompt_text(buf);
}

void typed_echo(void* ctx, u8 ch) { typed_console(ctx).shell.echo(ch); }
void typed_erase(void* ctx) { typed_console(ctx).shell.erase_last(); }
void typed_cursor_back(void* ctx, u32 back) {
    typed_console(ctx).shell.set_cursor_back(back);
}
void typed_end_line(void* ctx) { typed_console(ctx).shell.end_line(); }
void typed_message(void* ctx, const char* text) { typed_console(ctx).shell.print_line(text); }
void typed_prompt(void* ctx) { write_shell_prompt(typed_console(ctx)); }
void typed_scroll_to_bottom(void* ctx) { typed_console(ctx).shell.scroll_to_bottom(); }
void typed_log(void*, const char* text) {
    write_filtered(text);
    serial::write_char('\n');
}

u32 run_script_file(Console& c, const char* args, bool early_break = false);

bool same_name(const char* a, const char* b) {
    for (; *a != '\0' && *b != '\0'; ++a, ++b) {
        const char x = *a >= 'A' && *a <= 'Z' ? static_cast<char>(*a - 'A' + 'a') : *a;
        const char y = *b >= 'A' && *b <= 'Z' ? static_cast<char>(*b - 'A' + 'a') : *b;
        if (x != y) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

bool typed_builtin(void* ctx, const char* word, const char* args) {
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    if (same_name(word, "fault")) {
        if (same_name(args, "halt")) {
            serial::write("fault test: halt\n");
            halt_system();
        }
        const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
        if (!fault_test_command(args, task_stacks.bottom_holding(here))) {
            serial::write("fault test: no such fault\n");
        }
        return true;
    }
#endif
    Console& c = typed_console(ctx);
    u32 input = 0;
    u32 output = 0;
    bool own_output = false;
    if (same_name(word, "execute")) {
        if (!open_redirections(c, input, output, own_output)) {
            return true;
        }
        c.out_handle = output;
        dos.set_return_code(run_script_file(c, args));
        c.out_handle = 0;
        close_redirections(input, output, own_output);
    } else {
        if (!open_redirections(c, input, output, own_output)) {
            return true;
        }
        c.out_handle = output;
        const bool ran = c.commands.run(word, args);
        c.out_handle = 0;
        close_redirections(input, output, own_output);
        if (!ran) {
            return false;
        }
    }
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: builtin ");
    write_filtered(word);
    serial::write(" returned ");
    serial::write_dec(dos.last_return_code(c.process));
    serial::write("\n");
    return true;
}

// A typed command may fault like any other; the next one starts clean.
// Keys typed while it ran and not read by it stay queued, and the shell
// loop gives them to the line editor afterwards, as type-ahead.
bool typed_run(void* ctx, const char* path, const char* args) {
    Console& c = typed_console(ctx);
    const char* word = path;
    if (word[0] == 'C' && word[1] == ':') {
        word += 2;
    }
    char cmd[Dos::kMaxPath];
    if (!dos.find_command(word, cmd, sizeof cmd, c.process)) {
        dos.set_return_code(20);
        return false;
    }
    u32 input = 0;
    u32 output = 0;
    bool own_output = false;
    if (!open_redirections(c, input, output, own_output)) {
        return true;
    }
    const bool loaded = execute(c, cmd, args, input, output);
    close_redirections(input, output, own_output);
    if (!loaded) {
        dos.set_return_code(20);
    }
    if (loaded && (machine.cpu.exit == ExitReason::None ||
                   machine.cpu.exit == ExitReason::Returned)) {
        const u32 rc = dos.last_return_code(c.process);
        if (rc != 0 && rc >= dos.fail_level(c.process)) {
            if (c.mid_line) {
                console_write(&c, reinterpret_cast<const u8*>("\n"), 1);
            }
            char digits[16];
            format_u64(digits, sizeof digits, rc, 10);
            shell_print(&c.typed, word);
            shell_print(&c.typed, " failed returncode ");
            shell_print(&c.typed, digits);
            shell_print(&c.typed, "\n");
        }
    }
    return loaded;
}

// --- scripts ---------------------------------------------------------------

Console& script_console(void* ctx) { return *static_cast<Console*>(ctx); }

u32 script_run_line(void* ctx, const char* line) {
    Console& c = script_console(ctx);
    run_command_line(c.host, line);
    return dos.last_return_code(c.process);
}

bool script_exists(void*, const char* path) {
    return dos.examine(path).kind != Dos::TargetKind::Missing;
}

bool script_get_var(void*, const char* name, char* out, u32 size) {
    return dos.get_var(name, out, size) >= 0;
}

// Runs line with its output going to a file in T:, then reads it back.
bool script_capture(void* ctx, const char* line, char* out, u32 size) {
    Console& c = script_console(ctx);
    constexpr char kCapture[] = "T:Hombre-Backquote";
    const u32 fh = dos.open_redirection(kCapture, true, false);
    if (fh == 0 || size == 0) {
        return false;
    }
    const u32 outer = c.capture_handle;
    c.capture_handle = fh;
    run_command_line(c.host, line);
    c.capture_handle = outer;
    dos.close_redirection(fh);
    u32 got = 0;
    u32 error = 0;
    const bool ok = dos.read_file(kCapture, reinterpret_cast<u8*>(out), size - 1, got, error);
    out[ok ? got : 0] = '\0';
    dos.delete_file(kCapture, error);
    return ok;
}

// Ctrl+D, an End of one of its commands from the system monitor, or the
// close gadget of the shell's window stops a script before its next line.
bool script_break(void* ctx) {
    Console& c = script_console(ctx);
    poll_keys();
    const bool stop = c.break_script || c.stop_script || shell_closing(c);
    c.break_script = false;
    return stop;
}

u32 script_fail_level(void* ctx) { return dos.fail_level(script_console(ctx).process); }

void script_message(void* ctx, const char* text) {
    shell_print(&script_console(ctx).typed, text);
}

ScriptHost script_host(Console& c) {
    return ScriptHost{&script_run_line, &script_exists,      &script_get_var,
                      &script_capture,  &script_break,       &script_fail_level,
                      &script_message,  &c};
}

bool typed_expand(void* ctx, const char* line, char* out, u32 size) {
    return expand_line(script_host(typed_console(ctx)), line, out, size);
}

// Scripts read whole into one of these, one per level of Execute.
constexpr u32 kScriptBytes = 16 * 1024;
constexpr u32 kScriptDepth = 4;
constinit u8 script_text[kScriptDepth][kScriptBytes]{};
constinit u32 script_depth = 0;

// Execute: runs the script the first word of args names. Its arguments
// are not handed on yet. TODO: handle .KEY and the script's arguments.
// Only with early_break does a Ctrl+D typed before the script starts stop
// it, so one held through the boot skips the Startup-Sequence.
u32 run_script_file(Console& c, const char* args, bool early_break) {
    char name[Dos::kMaxPath];
    u32 n = 0;
    const char* p = args;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    const bool quoted = *p == '"';
    if (quoted) {
        ++p;
    }
    while (*p != '\0' && n + 1 < sizeof name &&
           (quoted ? *p != '"' : (*p != ' ' && *p != '\t'))) {
        name[n++] = *p++;
    }
    name[n] = '\0';
    if (n == 0) {
        shell_print(&c.typed, "Execute: no script given\n");
        return 20;
    }
    if (script_depth == kScriptDepth) {
        shell_print(&c.typed, "Execute: scripts nested too deep\n");
        return 20;
    }
    u8* text = script_text[script_depth];
    u32 got = 0;
    u32 error = 0;
    if (!dos.read_file(name, text, kScriptBytes, got, error)) {
        shell_print(&c.typed, "Execute: cannot read ");
        shell_print(&c.typed, name);
        shell_print(&c.typed, "\n");
        return 20;
    }
    if (script_depth == 0 && !early_break) {
        poll_keys();
        c.break_script = false;
    }
    if (script_depth == 0) {
        c.stop_script = false;
    }
    ++script_depth;
    ScriptRunner runner(script_host(c));
    const u32 rc = runner.run(reinterpret_cast<const char*>(text), got);
    --script_depth;
    if (script_depth == 0) {
        c.break_script = false;
        c.stop_script = false;
    }
    return rc;
}

// The console's line editor and builtins, set up before its first line.
void init_console_shell(Console& c) {
    c.commands.init(dos, &shell_print, &c.typed);
    c.commands.set_process(c.process);
    c.commands.set_new_shell(&open_new_shell, &c);
    c.typed.console = &c;
    c.host = ShellHost{&typed_echo, &typed_erase, &typed_end_line, &typed_run,
                       &typed_message, &typed_prompt, &typed_log, &c.typed,
                       &typed_builtin, &typed_scroll_to_bottom, &typed_cursor_back,
                       &typed_expand, &typed_redirect};
    c.line_editor.init(c.host);
}

constexpr u32 new_shell_width = 480;
constexpr u32 new_shell_height = 240;

void log_new_shell(u32 cli) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: new shell ");
    serial::write_dec(cli);
    serial::write("\n");
}

void shell_loop(Console& c);
void shell_task(void* arg);

// The system monitor's End of a task that runs no 68000 code: a shell's
// ends that shell.
bool end_shell_of(void*, u32 task) {
    for (Console& c : consoles) {
        if (c.open && c.process != 0 && c.process == task) {
            c.end_requested = true;
            return true;
        }
    }
    return false;
}

// Opens the console's window and starts its shell as a native task, which
// runs command first when there is one.
bool open_shell(const char* command) {
    u32 index = Dos::kMaxConsoles;
    for (u32 i = 1; i < Dos::kMaxConsoles; ++i) {
        // A console whose window is still opening or closing is taken.
        if (!consoles[i].open && consoles[i].shell.idle()) {
            index = i;
            break;
        }
    }
    if (index == Dos::kMaxConsoles) {
        return false;
    }
    Console& c = consoles[index];
    c.index = static_cast<u8>(index);
    c.process = 0;
    c.cli = 0;
    c.command_running = false;
    c.line_mode = false;
    c.input_wait = false;
    c.open = false;
    c.end_requested = false;
    c.mid_line = false;
    c.filter.reset();
    key_queue_clear(c);
    u32 length = 0;
    for (; command != nullptr && command[length] != '\0' && length + 1 < sizeof c.first_line;
         ++length) {
        c.first_line[length] = command[length];
    }
    c.first_line[length] = '\0';
    const i32 offset = static_cast<i32>(index - 1) * 20;
    if (!c.shell.open(machine, exec, graphics, intuition, 60 + offset, 60 + offset,
                      new_shell_width, new_shell_height)) {
        return false;
    }
    register_console(static_cast<u8>(index));
    u32 process = 0;
    u32 cli = 0;
    if (!dos.create_shell_process(static_cast<u8>(index), process, cli)) {
        c.shell.close();
        return false;
    }
    c.process = process;
    c.cli = cli;
    c.open = true;
    log_new_shell(cli);
    if (exec.spawn_native(process, &shell_task, &c, 0, true) == 0) {
        c.shell.close();
        c.open = false;
        c.process = 0;
        c.cli = 0;
        log_line("shell: cannot start new shell");
        return false;
    }
    return true;
}

// The shell a NewShell run by System opens.
bool open_new_shell(void* ctx) {
    (void)ctx;
    return open_shell(nullptr);
}

// Execute Command's shell, with command as its first line.
bool run_in_new_shell(void* ctx, const char* command) {
    (void)ctx;
    return open_shell(command);
}

// A program may close the boot shell's window under it, as games that take
// the machine over do with the window they were started from. The shell
// then gets a window again once the program is over, rather than going on
// with no window, or the boot ending. True when it did.
bool reopen_boot_shell(Console& boot) {
    // A window the shell still names but Intuition no longer has.
    if (amiga_screen == 0 || boot.shell.is_open() || boot.shell.window() == 0) {
        return false;
    }
    if (!boot.shell.open(machine, exec, graphics, intuition)) {
        log_line("shell: the boot shell's window could not be opened again");
        return false;
    }
    boot.shell.set_view_listener(&on_shell_view, nullptr);
    log_line("shell: a program closed the boot shell's window, opened again");
    return true;
}

// EndCLI in the boot shell: its window closes and the other windows, the
// Workbench's among them, go on running. Keys reach the console of the
// active window; with no keyboard there is nothing more to run.
void end_boot_shell(Console& boot) {
    boot.shell.close();
    boot.open = false;
    log_line("shell: boot shell ended");
    while (usb_keyboard_possible()) {
        task_host_poll(nullptr);
        key_queue_clear(boot);
        wait_for_work(boot, false);
    }
}

// Reads the keyboard for good: keys go to the line editor, Enter runs the
// line. Console 0 never returns; another console returns when its shell
// ends and leaves its console free for a new shell.
void shell_loop(Console& c) {
    init_console_shell(c);
    if (c.index == 0) {
        serial::write("shell: ready\n");
    } else {
        write_shell_prompt(c);
    }
    c.line_mode = true;
    if (c.first_line[0] != '\0') {
        for (const char* ch = c.first_line; *ch != '\0'; ++ch) {
            c.line_editor.key(static_cast<u8>(*ch));
        }
        c.first_line[0] = '\0';
        c.line_mode = false;
        c.line_editor.key('\n');
        c.line_mode = true;
    }
    while (usb_keyboard_possible() &&
           (c.index == 0 || c.shell.is_open()) && !shell_closing(c)) {
        if (c.index == 0 && reopen_boot_shell(c)) {
            write_shell_prompt(c);
        }
        task_host_poll(nullptr);
        u8 queued = 0;
        while (key_queue_pop(c, queued)) {
            if (queued == ctrl_backslash) {
                continue;
            }
            if (queued == '\n') {
                c.line_mode = false;
                c.line_editor.key(queued);
                c.line_mode = true;
            } else {
                c.line_editor.key(queued);
            }
            if (c.commands.ended() || shell_closing(c)) {
                break;
            }
        }
        if (c.commands.ended() || shell_closing(c)) {
            break;
        }
        make_room_for_workbench(c);
        wait_for_work(c, true);
    }
    c.line_mode = false;
    if (c.index == 0 && (c.commands.ended() || shell_closing(c))) {
        end_boot_shell(c);
    }
    if (c.index == 0 && !usb_keyboard_possible()) {
        c.shell.print_line(usb_keyboard_result().message);
        rest_boot_task("shell: the boot shell has no keyboard");
    }
    c.shell.close();
    c.open = false;
    c.command_running = false;
    c.input_wait = false;
    c.process = 0;
    c.cli = 0;
    c.filter.reset();
    key_queue_clear(c);
}

void shell_task(void* arg) { shell_loop(*static_cast<Console*>(arg)); }

// RAM:'s drawers and assigns that no Startup-Sequence made.
void make_ram_defaults() {
    if (!dos.add_ram_defaults()) {
        log_line("startup: no memory for T: and ENV:");
    }
}

}

constexpr char kAddDataTypes[] = "C:AddDataTypes";
constexpr char kStartupSequence[] = "S:Startup-Sequence";
constexpr u64 kStartupGraceUs = 750000;

// The boot task's host stack, which the Startup-Sequence, the boot shell
// and the commands it runs nest in: larger than a task's, with a guard
// page below it as every task stack has.
constexpr u64 kBootStackBytes = 120 * 1024;

// What the boot task runs, and where the caller's stack was left.
struct BootRun {
    const BootInfo* info;
    PhysAllocator* pages;
    const Drives* drives;
    const char* path;
    const char* args;
    BootMode mode;
    u64 caller_rsp;
};
static constinit BootRun boot_run{};

static void run_boot_command(const BootInfo& info, PhysAllocator& pages,
                             const Drives& drives, const char* path, const char* args,
                             BootMode mode);

static void boot_task_body(void* arg) {
    BootRun& run = *static_cast<BootRun*>(arg);
    run_boot_command(*run.info, *run.pages, *run.drives, run.path, run.args, run.mode);
    if (system_started) {
        rest_boot_task("boot: the boot shell ended");
    }
    // With several processors the boot task ends on whichever runs it, and the
    // caller's stack is the boot processor's: the machine's work ends here.
    if (exec.multiprocessor()) {
        halt_system();
    }
    u64 unused = 0;
    task_switch(&unused, run.caller_rsp);
}

// The program is over: the chip set's picture stops and the sad disk stays.
[[noreturn]] void halt_boot_block(const BootInfo& info) {
    amiga_display_ready = false;
    boot_disk_halt(info);
}

// Says how the boot block's program ended, then halts.
[[noreturn]] void end_boot_block(const BootInfo& info, const m68k::CpuState& cpu,
                                 ExitReason why) {
    serial::write("disk: ");
    if (why == ExitReason::Returned) {
        serial::write(cpu.d[0] == 0 ? "boot block returned\n" : "the boot block failed\n");
    } else if (why == ExitReason::Trap && cpu.trap_number >= 32) {
        serial::write("the program stopped: TRAP #");
        serial::write_dec(cpu.trap_number - 32);
        serial::write(" at pc=0x");
        serial::write_hex(cpu.pc - 2);
        serial::write("\n");
    } else if (why == ExitReason::Reset) {
        serial::write("the program reset the machine\n");
        monitor_reboot();
    } else {
        serial::write("the program stopped: ");
        serial::write(m68k::exit_reason_name(why));
        serial::write(" at pc=0x");
        serial::write_hex(cpu.pc);
        u32 op = 0;
        if (machine.mem.read16(cpu.pc & address_mask, op)) {
            serial::write(" op=0x");
            serial::write_hex(op);
        }
        serial::write("\n");
    }
    halt_boot_block(info);
}

// Opens trackdisk.device unit 0, reads the first two sectors and calls the
// code at offset 12 with A1 at the request and A6 at SysBase, as Kickstart
// hands a boot block the machine.
[[noreturn]] void run_boot_block_program(const BootInfo& info) {
    constexpr u32 kTaskNameBytes = 16;
    constexpr u32 kDeviceNameBytes = 24;
    constexpr u32 kStackBytes = 4096;
    constexpr u32 kSupervisorStackBytes = 8192;
    constexpr u32 kBlockBytes = 1024;
    static constexpr char kTaskName[] = "boot block";
    static constexpr char kDeviceName[] = "trackdisk.device";

    const u32 task = exec.alloc_mem(ndk::TC_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 strings = exec.alloc_mem(kTaskNameBytes + kDeviceNameBytes,
                                       ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 stack =
        exec.alloc_mem(kStackBytes, ndk::MEMF_CHIP | ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 ioreq =
        exec.alloc_mem(ndk::IOSTD_SIZE, ndk::MEMF_CHIP | ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 buffer =
        exec.alloc_mem(kBlockBytes, ndk::MEMF_CHIP | ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 supervisor_stack =
        exec.alloc_mem(kSupervisorStackBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (task == 0 || strings == 0 || stack == 0 || ioreq == 0 || buffer == 0 ||
        supervisor_stack == 0) {
        fail("boot block: no memory");
        halt_boot_block(info);
    }
    const u32 stack_top = stack + kStackBytes;
    const u32 device_name = strings + kTaskNameBytes;
    native::Bus b(machine);
    for (u32 i = 0; i < sizeof kTaskName; ++i) {
        b.w8(strings + i, static_cast<u8>(kTaskName[i]));
    }
    for (u32 i = 0; i < sizeof kDeviceName; ++i) {
        b.w8(device_name + i, static_cast<u8>(kDeviceName[i]));
    }
    b.w8(task + ndk::LN_TYPE, ndk::NT_TASK);
    b.w8(task + ndk::LN_PRI, 0);
    b.w32(task + ndk::LN_NAME, strings);
    b.w32(task + ndk::TC_SIGALLOC, 0x0000FFFF);
    b.w32(task + ndk::TC_SPLOWER, stack);
    b.w32(task + ndk::TC_SPUPPER, stack_top);
    b.w32(task + ndk::TC_SPREG, stack_top);
    if (!b.ok()) {
        fail("boot block: bad memory");
        halt_boot_block(info);
    }
    exec.set_this_task(task);
    exec.set_machine_owner(task);
    exec.set_poll_alone(true);
    if (exec.multiprocessor()) {
        task_cores_start();
    }
    machine.cpu.a[7] = stack_top;
    machine.cpu.sr = 0;
    machine.cpu.exit = ExitReason::None;

    LibraryCall open{};
    open.a[0] = device_name;
    open.a[1] = ioreq;
    u32 result = 0;
    if (!exec.call_library(exec.exec_base(), exec_lvo::OpenDevice, open, result) ||
        result != 0) {
        fail("boot block: trackdisk open failed");
        halt_boot_block(info);
    }

    b.w16(ioreq + ndk::io_Command, ndk::CMD_READ);
    b.w32(ioreq + ndk::io_Data, buffer);
    b.w32(ioreq + ndk::io_Length, kBlockBytes);
    b.w32(ioreq + ndk::io_Offset, 0);
    LibraryCall do_io{};
    do_io.a[1] = ioreq;
    if (!b.ok() || !exec.call_library(exec.exec_base(), exec_lvo::DoIO, do_io, result) ||
        result != 0 || b.r32(ioreq + ndk::io_Actual) != kBlockBytes) {
        fail("boot block: trackdisk read failed");
        halt_boot_block(info);
    }

    for (u32& reg : machine.cpu.d) {
        reg = 0;
    }
    for (u32 i = 0; i < 6; ++i) {
        machine.cpu.a[i] = 0;
    }
    machine.cpu.a[1] = ioreq;
    machine.cpu.a[6] = exec.exec_base();
    machine.cpu.a[7] = stack_top;
    machine.cpu.sr = 0;
    machine.cpu.exit = ExitReason::None;
    // A program that owns the machine has its supervisor stack from the
    // start, allocated before it may take MemList's memory as its own; other
    // tasks get theirs from exec at their first entry into supervisor mode.
    // Its interrupts must not write below its user stack pointer, which it
    // may point at its data.
    machine.cpu.ssp = supervisor_stack + kSupervisorStackBytes;
    machine.cpu.banked = 1;
    // A program written for a machine of its own counts on the blitter's
    // pointers wrapping, as no chip drives more than the 2 MiB they reach.
    amiga_hardware.custom().set_blitter_wrap(2u << 20);
    // The program may take the memory it finds in MemList as its own.
    exec.hide_system_memory();
    ExitReason why = jit.call_guest(buffer + 12, block_budget);
    // A boot block that returns 0 with an address in A0 goes on there.
    if (why == ExitReason::Returned && machine.cpu.d[0] == 0 && machine.cpu.a[0] != 0) {
        machine.cpu.exit = ExitReason::None;
        why = jit.call_guest(machine.cpu.a[0], block_budget);
    }
    end_boot_block(info, machine.cpu, why);
}

static void run_boot_command(const BootInfo& info, PhysAllocator& pages,
                             const Drives& drives, const char* path, const char* args,
                             BootMode mode) {
    if (!start(info, pages, drives, mode)) {
        if (mode == BootMode::BootBlock) {
            halt_boot_block(info);
        }
        return;
    }
    if (mode == BootMode::BootBlock) {
        run_boot_block_program(info);
    }
    system_started = true;
    Console& boot = consoles[0];
    if (amiga_screen != 0) {
        if (boot.shell.open(machine, exec, graphics, intuition)) {
            boot.shell.set_view_listener(&on_shell_view, nullptr);
            serial::write("intuition: window opened HombreShell\n");
            show_amiga_screen(info);
        } else {
            // The kernel's text console stays as the display.
            fail("could not open the shell window");
            intuition.close_screen(amiga_screen);
            amiga_screen = 0;
        }
    }
    init_console_shell(boot);
    if (dos.examine(kStartupSequence).kind == Dos::TargetKind::File) {
        // As an Amiga boots: the disk's script, in the boot shell. Ctrl+D
        // stops it there.
        // Time to type Ctrl+D before the script starts: the boot gets from
        // a ready keyboard to here in a fraction of a second.
        if (usb_keyboard_status() == UsbStatus::Ready && clock_us() != 0) {
            const Deadline deadline = deadline_in_us(kStartupGraceUs);
            while (!expired(deadline) && !boot.break_script) {
                poll_keys();
                wait_for_interrupt();
            }
        }
        log_line("startup: running S:Startup-Sequence");
        char quoted[sizeof kStartupSequence + 2];
        u32 n = 0;
        quoted[n++] = '"';
        for (const char* p = kStartupSequence; *p != '\0'; ++p) {
            quoted[n++] = *p;
        }
        quoted[n++] = '"';
        quoted[n] = '\0';
        const u32 rc = run_script_file(boot, quoted, true);
        if (!serial_at_line_start) {
            serial::write_char('\n');
            serial_at_line_start = true;
        }
        serial::write("startup: ended, returned ");
        serial::write_dec(rc);
        serial::write("\n");
        make_ram_defaults();
        if (boot.commands.ended()) {
            end_boot_shell(boot);
            return;
        }
    } else {
        make_ram_defaults();
        // Without a boot disk there is no command to run.
        if (path[0] != '\0') {
            execute(boot, path, args);
        }
        // The datatypes on the boot disk, as a Startup-Sequence adds them:
        // datatypes.library opens only once they are listed.
        if (dos.examine(kAddDataTypes).kind == Dos::TargetKind::File) {
            execute(boot, kAddDataTypes, "REFRESH QUIET");
        }
    }
    key_queue_clear(boot);
    (void)reopen_boot_shell(boot);
    if (boot.shell.is_open()) {
        write_shell_prompt(boot);
        if (usb_keyboard_possible()) {
            shell_loop(boot);
        }
        // No keyboard: the window says why, and the boot ends as it always did.
        boot.shell.print_line(usb_keyboard_result().message);
    }
}

void m68k_interrupt_took(u64 ticks) {
    chipset_meter.interrupt_took(ticks);
}

void m68k_beam_wake_late(u64 us) {
    chipset_meter.wake_late(us);
}

void m68k_timer_wake() {
    raise_program_interrupt();
}

void m68k_timer_tick(const TrapFrame& frame, bool slice_end) {
    task_cores_tick(frame, slice_end, jit);
    raise_program_interrupt();
}

// Called on any processor's tick with interrupts off, because the boot
// processor's own tick can be held up in a handler for 100 ms and more. A
// pump more than kHdaTickPumpUs late renders the whole mix here: audio.device
// and Paula hold their locks with interrupts off and HdaPumpTurn keeps the
// tick out of a pump it interrupted, so this is safe on one processor too.
// Replies wait for the next poll in task context, and every tick watches the
// stream.
void m68k_audio_tick() {
    if (!hda_ready()) {
        return;
    }
    if (hda_pump_late(clock_us(), hda_last_pump_us())) {
        hda_pump(&audio_fill, nullptr, sound_to_play(), &audio_resync);
    }
    hda_watch(clock_us());
}

// The words of a blit the tick runs at most, one the copper started or the
// rows of a processor's past what its write ran (kWriteBlitWords), about
// half a millisecond's work; a blit of 64 by 1024 words takes 16 ticks, and
// a row of the widest big blit fits one. At 1000 ticks a second that is
// more than twice the words the chips' fastest blit, 2 colour clocks a
// word, gets through, so a processor's rows are done before its BBUSY
// time ends unless ticks are lost. The copper waits for the rest, as for a
// blitter that is still busy.
constexpr u32 kBlitWordsPerTick = 4096;
static_assert(kBlitWordsPerTick >= kLargestBigBlit.words,
              "a tick runs at least a row of the widest blit");

// Whether a program has the copper on a list of its own: in COP1LC, or in
// COP2LC, which the system's list jumps to.
bool program_copper_running() {
    CustomChips& chips = amiga_hardware.custom();
    const u32 list = chips.cop1lc();
    const u32 system = graphics.system_copper_list();
    if (!chips.copper_dma_on() || list == 0) {
        return false;
    }
    return list != system || (chips.cop2lc() != 0 && chips.cop2lc() != graphics.system_view_list());
}

bool m68k_display_taken() {
    return __atomic_load_n(&chipset_shown, __ATOMIC_RELAXED) ||
           program_copper_running();
}

// Whether the chip set's picture is shown. A program that owns the machine
// keeps it, with the registers as they are, whether the copper runs or not.
bool chipset_wanted() {
    if (copper_frame == nullptr || copper_next == nullptr || copper_window == nullptr) {
        return false;
    }
    return machine_owns_display || program_copper_running();
}

// Counts a frame that became the one drawn, and when it did.
void note_frame_change(FrameDraw::Change change) {
    if (change.ready) {
        chipset_meter.frame_ready(change.undrawn);
        copper_frame_ready_us = clock_us();
    }
}

void publish_bus_free(const CopperFrame& frame) {
    jit.set_bus_free(bus_free(frame.taken_even + 2u * frame.instructions, frame.lines));
}

// Makes the frame the copper ran the one to draw. A frame drawn as the beam
// passed goes on as a whole one from the row the beam stopped at, or from
// its top in the overscan window it turned out to need.
void finish_copper_frame() {
    finish_static_collisions();
    if (!copper_beam.started()) {
        return;
    }
    copper_beam.finish();
    CopperFrame* const done = copper_next;
    publish_bus_free(*done);
    copper_next = copper_frame;
    copper_frame = done;
    copper_frame_number = copper_beam_frame;
    const DisplayWindow before = display_window(copper_standard, copper_overscan);
    copper_standard = copper_beam_standard;
    copper_overscan = copper_overscan || needs_overscan(*copper_frame, copper_standard);
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    note_frame_change(copper_draw.finished(window.height, window == before));
}

// The copper goes on through its frame up to the beam, a tick's lines at a
// time, so that it reads the list and the registers about when the chip
// would: a program that changes its list at some line of a frame shows the
// change from the next frame on, or later in the same one, as on an Amiga.
// A frame the beam has left is finished and becomes the one to draw.
//
// A copper that waits at a request a handler serves (CopperBeam::held)
// stays there, its frame too, until the handler comes, whether exec calls
// it or the program that owns INTENA takes the line with a handler of its
// own; at a request a handler of the program takes it stays until that
// handler returns. A frame whose vertical blank servers have yet to run
// waits at its start for them. On the chips the processor takes the
// interrupt at once, so the registers its handler changes change the lines
// after the request; here the handler may come a millisecond or more
// later, at times several. One whose handler has not come, or has not
// returned, in three quarters of a frame is not waited for any longer: the
// copper then runs on to the beam, and a handler that comes later still
// finds the lines before it fetched.
// Nor is one that exec cannot call meanwhile, under a task's lasting
// Disable or for a line whose handler left its request. The copper's blits
// have blit_words, what the tick left of the blitter's words.
void run_copper(const VideoNow& now, u32 blit_words) {
    copper_beam.allow_blit_words(blit_words);
    const u64 now_us = clock_us();
    const u16 served = exec.served_vector_lines(now_us);
    const u16 program = program_handled_lines(now_us);
    copper_beam.hold_at_requests(static_cast<u16>(served | program));
    if (copper_beam.held() != 0) {
        const bool vertb_called =
            exec.calls_vertb_servers(now_us) || program_takes_vertical_blank(now_us);
        const u16 callable = static_cast<u16>(
            served | program | (vertb_called ? CustomChips::kVerticalBlank : 0));
        const u64 limit = 3 * 1000000 / (4 * timing_of(copper_beam_standard).vblank_hz);
        if ((copper_beam.held() & callable) != 0 && now_us - copper_held_since_us < limit) {
            return;
        }
        copper_beam.release();
        copper_held_since_us = 0;
        program_handler_level = 0;
    }
    if (now.frames != copper_beam_frame) {
        copper_beam.beam_at(now.frames, now.line);
        finish_copper_frame();
        const u32 chip_bytes =
            machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
        copper_beam.see_blits(&blit_shadow);
        copper_beam.start(CopperMemory{machine.mem.base, chip_bytes}, amiga_hardware.custom(),
                          timing_of(now.standard), *copper_next, now.frames);
        copper_beam_frame = now.frames;
        copper_beam_standard = now.standard;
        jit.set_cpu_clock(cpu_clock_for(now.standard));
        if (now.frames > vertb_served_frame &&
            (exec.calls_vertb_servers(now_us) || program_takes_vertical_blank(now_us))) {
            copper_beam.hold(CustomChips::kVerticalBlank);
        }
    }
    copper_beam.beam_at(now.frames, now.line);
    copper_beam.run_to_line(now.line);
    note_copper_hold();
}

// Shows the registers as they are when no copper list runs, a frame at a
// time: COLOR00 and the planes bitplane DMA fetches.
void run_static_copper(const VideoNow& now) {
    if (now.frames == copper_beam_frame) {
        return;
    }
    finish_copper_frame();
    const u32 chip_bytes =
        machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
    // A copper that runs here runs the system's list, which loads the
    // sprite pointers every frame.
    if (amiga_hardware.custom().copper_dma_on() && amiga_hardware.custom().cop1lc() != 0) {
        point_sprites_at_blank();
    }
    static_copper_frame(CopperMemory{machine.mem.base, chip_bytes}, amiga_hardware.custom(),
                        timing_of(now.standard), *copper_next);
    publish_bus_free(*copper_next);
    CopperFrame* const done = copper_next;
    copper_next = copper_frame;
    copper_frame = done;
    copper_frame_number = now.frames;
    copper_standard = now.standard;
    static_collisions.restart();
    static_frame_live = true;
    copper_overscan = copper_overscan || needs_overscan(*copper_frame, copper_standard);
    note_frame_change(
        copper_draw.finished(display_window(copper_standard, copper_overscan).height, false));
    copper_beam_frame = now.frames;
    copper_beam_standard = now.standard;
    jit.set_cpu_clock(cpu_clock_for(now.standard));
}

// How long a tick draws the chip set's display. The tick takes the
// processor from the program on it, which may wait for one line of the
// beam, 64 us: the less the tick draws, the fewer of those it misses. The
// floor keeps a tick short. A framebuffer in write-combined memory may take
// 400 MB/s alone, 10 ms for a window of a million host pixels: half of a
// PAL frame of 20 ticks, more than they draw at the floor. A tick behind
// the frame's pace therefore goes on to the ceiling, which still leaves the
// program a quarter of each tick and draws 15 ms of a frame.
constexpr DrawPace kChipsetDrawPace{300, 750};

// Draws the window's lines the frame changed, all of them when whole, as
// long as kChipsetDrawPace lets the tick; the rest of a frame the beam has
// just left is drawn unpaced. While the drawing follows the frame the
// copper runs through, those are the rows of its first beam_lines lines,
// which the beam has left, from its top; otherwise the last whole frame's,
// the sweep going on from the row the last tick, or the last frame, stopped
// at.
template <typename Put>
void draw_copper_lines(Put put, bool whole, u32 beam_lines) {
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    if (whole) {
        copper_window->invalidate();
        copper_draw.redraw(window.height);
    }
    const bool running = copper_draw.source() == FrameDraw::Source::Running;
    // Lines below beam_lines no processor changes any more, though the
    // copper may be run on over the rest meanwhile.
    const CopperFrame& frame = running ? *copper_next : *copper_frame;
    u32 final_rows = window.height;
    u32 due = window.height;
    DrawPace pace = kChipsetDrawPace;
    if (running) {
        // A row is due as soon as the beam has left it.
        const u32 past = beam_lines > window.first_line ? beam_lines - window.first_line : 0;
        final_rows = past < window.height ? past : window.height;
        due = final_rows;
    } else if (copper_draw.rushing()) {
        pace = DrawPace{0, ~0ull};
    } else {
        // The pace has every row looked at by three quarters of the frame:
        // the rows that changed may all come last in the sweep, after rows
        // that cost little, and the ticks left then catch up at the ceiling.
        const u64 now_us = clock_us();
        const u64 elapsed_us =
            now_us > copper_frame_ready_us ? now_us - copper_frame_ready_us : 0;
        due = rows_due(window.height, elapsed_us, 1000000 / kApicTimerHz,
                       750000 / timing_of(copper_standard).vblank_hz);
    }
    // The boot processor's tick alone draws: the row stays off its stack.
    static u32 pixels[kMaxWindowColumns];
    const u64 from = __builtin_ia32_rdtsc();
    u32 row = 0;
    while (keeps_drawing(clock_ticks_to_us(__builtin_ia32_rdtsc() - from), copper_draw.looked(),
                         due, pace) &&
           copper_draw.next(final_rows, row)) {
        const CopperLine& line = frame.line[window.first_line + row];
        const BitplaneLine& planes = frame.bitplanes[window.first_line + row];
        const SpriteLine& sprites = frame.sprites[window.first_line + row];
        if (copper_window->changed(row, line, planes, sprites)) {
            window_row(line, planes, window, pixels, sprites);
            chipset_meter.row_drawn(put(row, pixels));
        }
    }
}

// The video standard BEAMCON0's PAL bit picks while a program has the
// copper, as on an ECS Agnus. The system's display keeps the bit at the
// standard it runs at, as graphics.library does, so that a program that
// leaves BEAMCON0 alone keeps that standard; it changes the bit only when
// its standard changes, so a program's own value stands until then. The
// system's standard comes back with its display. Exec and graphics keep
// theirs throughout: the program changed the chips, not the system.
//
// The tick alone changes these; a program that gives the copper back reads
// them, to give the system's standard back at once (give_back_standard_soon).
// beamcon_standard is the standard whose bit the system last wrote, PAL's as
// the chips of this PAL machine reset. window_took_pal says the program's
// display window, not BEAMCON0's bit, picked PAL. Under the OCS chips there is no BEAMCON0,
// and only a display window can pick PAL.
constinit bool standard_taken = false;
constinit bool window_took_pal = false;
constinit VideoStandard system_standard = VideoStandard::Pal;
constinit VideoStandard beamcon_standard = VideoStandard::Pal;

void write_beamcon_standard(VideoStandard standard) {
    beamcon_standard = standard;
    CustomChips& chips = amiga_hardware.custom();
    const u16 others = chips.beamcon0() & static_cast<u16>(~CustomChips::kBeamconPal);
    chips.write_word(CustomChips::BEAMCON0,
                     standard == VideoStandard::Pal ? others | CustomChips::kBeamconPal : others);
}

// Changes the standard, telling the wait loops that the beam reads it that
// it did.
bool select_standard(VideoStandard standard) {
    const VideoStandard before = g_video_timing.standard();
    if (!g_video_timing.try_select(standard)) {
        return false;
    }
    if (g_video_timing.standard() != before) {
        jit.hardware_changed();
    }
    return true;
}

// The program pointed the copper back at the system's list, or turned it
// off: the system's standard comes back at once, so that a screen it opens
// next is of that standard. The tick finishes the change, and makes it when
// this cannot.
void give_back_standard_soon() {
    if (__atomic_load_n(&standard_taken, __ATOMIC_ACQUIRE) && !chipset_wanted()) {
        (void)select_standard(system_standard);
    }
}

void follow_system_standard() {
    if (standard_taken) {
        if (!select_standard(system_standard)) {
            return;
        }
        __atomic_store_n(&standard_taken, false, __ATOMIC_RELEASE);
        window_took_pal = false;
        monitor_log("display: system video standard back");
    }
    // An original Agnus has no BEAMCON0 to keep in step.
    if (!amiga_hardware.custom().has_beamcon0()) {
        return;
    }
    const VideoStandard standard = g_video_timing.standard();
    const bool pal = (amiga_hardware.custom().beamcon0() & CustomChips::kBeamconPal) != 0;
    if (beamcon_standard != standard || pal != (standard == VideoStandard::Pal)) {
        write_beamcon_standard(standard);
    }
}

// The system's standard may have changed in the tick before the program
// took the copper, or since: a bit the program left as the system wrote it
// follows the system's standard, and only one it changed picks its own.
// A display window that stops below the NTSC frame picks PAL too, on a
// machine an NTSC screen made NTSC.
void follow_program_standard() {
    CustomChips& chips = amiga_hardware.custom();
    const bool beamcon = chips.has_beamcon0();
    const bool pal = beamcon && (chips.beamcon0() & CustomChips::kBeamconPal) != 0;
    const VideoStandard standard = g_video_timing.standard();
    // The program changed the bit from what the system wrote, or picked a
    // standard with it before.
    const bool bit_changed = beamcon &&
        (pal != (beamcon_standard == VideoStandard::Pal) ||
         (standard_taken && !window_took_pal));
    const WindowStep window = program_window_step(chips.window_edges().stop_line, bit_changed,
                                                  window_took_pal, standard);
    if (window == WindowStep::Keep) {
        return;
    }
    if (window == WindowStep::PickPal) {
        if (!standard_taken) {
            system_standard = standard;
        }
        if (select_standard(VideoStandard::Pal)) {
            __atomic_store_n(&standard_taken, true, __ATOMIC_RELEASE);
            window_took_pal = true;
            monitor_log("display: program's window picked PAL");
        }
        return;
    }
    window_took_pal = false;
    // Without BEAMCON0 a program cannot pick a standard.
    if (!beamcon) {
        return;
    }
    const VideoStandard wanted = pal ? VideoStandard::Pal : VideoStandard::Ntsc;
    const StandardStep step = program_standard_step(pal, beamcon_standard, standard_taken,
                                                    standard);
    if (step == StandardStep::FollowSystem) {
        write_beamcon_standard(standard);
        return;
    }
    if (step == StandardStep::Keep) {
        return;
    }
    if (!standard_taken) {
        system_standard = standard;
    }
    if (select_standard(wanted)) {
        __atomic_store_n(&standard_taken, true, __ATOMIC_RELEASE);
        monitor_log(wanted == VideoStandard::Pal ? "display: program picked PAL"
                                                 : "display: program picked NTSC");
    }
}

// The task of the program the chip set's picture is shown for: the one that
// took the copper or shows its View, else a boot block's, which owns the
// machine.
u32 display_task() {
    const u32 copper = copper_owner != 0 ? copper_owner : view_owner;
    return copper != 0 ? copper : machine_owns_display ? exec.machine_owner() : 0;
}

// The boot processor's tick draws the chip set's picture, for up to most of
// a millisecond (kChipsetDrawPace), and a program that runs on that
// processor and waits for a line of the beam may miss the line and wait a
// whole frame. While other processors run tasks too, the program that
// holds the display, task, runs on one of those: exec moves it at its next
// block, even one that never waits, unless it holds Forbid or Disable,
// which keep it where it is until they end. Other tasks still run on the
// boot processor. With task 0 it is placed as any other again. While its
// own copper list runs, as servers says, exec's interrupt and vertical
// blank tasks keep off the boot processor too: a handler there that polls
// the beam for a line would lose its processor to the tick for most of
// each millisecond.
void place_display_task(u32 task, bool servers) {
    if (!exec.multiprocessor() || task_cores_count() < 2 || exec.one_core()) {
        return;
    }
    exec.keep_off_first_core(task);
    exec.keep_servers_off_first_core(servers);
    if (task != 0 && core_running(task) == 0) {
        jit.request_resched(0);
    }
}

// The chip set's display, from the boot processor's tick, which comes under
// Forbid too: shown while a program has the copper, the front screen again
// once it gives it back.
void chipset_tick() {
    // A processor holds the copper's lock only to bring the copper up to
    // the beam, with its interrupts off.
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    // The blitter runs on a tick's words at a time, whatever the copper
    // does: a blit the copper started, or the rows of a processor's left
    // after its write, still ends, as on the chips. The copper has what is
    // left of the words for the blits it starts.
    u32 blit_words = kBlitWordsPerTick;
    (void)amiga_hardware.custom().run_blit(blit_words);
    if (!chipset_wanted()) {
        if (chipset_shown && amiga_display.end_chipset_if_idle()) {
            chipset_shown = false;
            put_sprites_away();
            put_modes_away();
            display.palette_dirty = true;
            monitor_log("display: front screen back");
        }
        if (!chipset_shown) {
            copper_frame_number = ~0ull;
            // Hombre's own screens take no DMA in the model, so the bus is whole.
            jit.set_bus_free(m68k::kBusFreeOne);
            copper_draw.reset();
            static_frame_live = false;
            // A program that reads CLXDAT has the collisions looked for until
            // its chip set display ends.
            amiga_hardware.custom().stop_collisions();
            copper_beam = CopperBeam{};
            copper_held_since_us = 0;
            end_beam_lag();
            blit_shadow.clear();
            copper_beam_frame = ~0ull;
            // A program that goes back and forth between its View and a
            // screen has them in the same place each time.
            copper_overscan = copper_overscan && display.mode_as_view;
        }
        copper_beam_lock.unlock(saved);
        place_display_task(0, false);
        follow_system_standard();
        // A blit that ends asks for level 3.
        post_program_interrupt();
        return;
    }
    follow_program_standard();
    if (copper_frame_number == ~0ull) {
        // The picture begins: a window kept from another program's View is
        // not this one's.
        const u32 program = exec.program_of(display_task());
        copper_overscan = copper_overscan && program == copper_overscan_program;
        copper_overscan_program = program;
    }
    // A lag whose handlers never told of their return, ended or removed on
    // the way, lasts a frame at most.
    if (beam_lag_since_us != 0 && clock_us() - beam_lag_since_us >= kBeamLagLimitUs) {
        end_beam_lag();
    }
    end_stale_handler_wait(clock_us());
    VideoNow now{};
    if (!g_video_timing.try_at(processor_beam_us(), now)) {
        copper_beam_lock.unlock(saved);
        return;
    }
    const u64 copper_from = __builtin_ia32_rdtsc();
    const bool beam = program_copper_running();
    if (beam) {
        run_copper(now, blit_words);
    } else {
        run_static_copper(now);
    }
    // Read under the lock: another processor may run the copper on, but only
    // over later lines. A copper stopped in the middle of its frame leaves
    // the lines it ran final until the frame ends.
    const bool beam_frame = copper_beam.started() && copper_beam_standard == copper_standard;
    const u32 beam_lines = beam_frame ? copper_beam.lines_done() : 0;
    chipset_meter.copper_took(__builtin_ia32_rdtsc() - copper_from);
    copper_beam_lock.unlock(saved);
    // A list that wrote INTREQ reaches the program now, not a tick later.
    post_program_interrupt();
    place_display_task(display_task(), beam);
    if (copper_frame_number == ~0ull) {
        return;
    }
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    // A normal display lies in the middle of the picture, as on a monitor,
    // whichever window shows it.
    const DisplayWindow normal = display_window(copper_standard);
    const WindowFrame frame =
        centred_frame(window.left, window.width, window.first_line, window.height, normal.left,
                      normal.width, normal.first_line, normal.height);
    const auto draw_step = [&window, &frame](u32 beam_lines) {
        const bool drawn_before = copper_draw.drawn();
        const u64 draw_from = __builtin_ia32_rdtsc();
        const bool drew = amiga_display.draw_chipset_if_idle(
            window.columns(), window.height, window.width, frame,
            [beam_lines](auto put, bool whole) { draw_copper_lines(put, whole, beam_lines); });
        if (copper_draw.take_complete()) {
            const u64 present_from = __builtin_ia32_rdtsc();
            const u64 presented = amiga_display.present_chipset_if_idle();
            chipset_meter.present_took(__builtin_ia32_rdtsc() - present_from);
            chipset_meter.pixels_presented(presented);
        }
        chipset_meter.draw_took(__builtin_ia32_rdtsc() - draw_from);
        if (amiga_display.take_unbuffered_note()) {
            monitor_log("display: no back buffer, rows drawn as they come");
        }
        if (!drawn_before && copper_draw.drawn()) {
            chipset_meter.frame_drawn();
        }
        if (drew && !chipset_shown) {
            chipset_shown = true;
            monitor_log("display: chip set shown");
        }
    };
    if (copper_draw.rushing() || copper_draw.complete()) {
        draw_step(beam_lines);
    }
    if (beam && beam_frame) {
        note_frame_change(copper_draw.follow(window.height));
    }
    if (copper_draw.drawn()) {
        return;
    }
    draw_step(beam_lines);
}

constexpr u64 kChipsetSpanUs = 1000000;

constexpr u64 kNoteMargin = 4;
constexpr u32 kNoteFontSize = 8;
constexpr u32 kNotePitch = 10;
constexpr u32 kNoteColour = 0xC0C0C0;

// A line of text on its own black ground, width pixels from left.
void put_note_line(Framebuffer& fb, u64 left, u64 top, u64 width, const char* text, u32 scale) {
    fb.fill_rect(left, top, width, u64{kNotePitch} * scale, 0x000000);
    fb.draw_text(static_cast<u32>(left + kNoteMargin), static_cast<u32>(top), text, kNoteColour,
                 scale);
}

// The columns of chip set and sound figures in the black border right of the
// picture, the sound figures a blank line below the chip set's.
void put_note_beside(Framebuffer& fb, u64 left, u64 width, const ChipsetFigures& figures) {
    if (width <= 2 * kNoteMargin) {
        return;
    }
    const u64 room = width - 2 * kNoteMargin;
    const u32 scale = room >= u64{kChipsetNoteWide} * kNoteFontSize * 2 ? 2 : 1;
    const u32 columns = static_cast<u32>(room / (kNoteFontSize * scale));
    const auto put = [&](u32 index, const char* text) {
        const u64 top = (1 + index * kNotePitch) * scale;
        if (top + kNotePitch * scale > fb.height()) {
            return;
        }
        char shown[kChipsetNoteWide + 1];
        u32 length = 0;
        for (; length < columns && length < kChipsetNoteWide && text[length] != '\0'; ++length) {
            shown[length] = text[length];
        }
        shown[length] = '\0';
        put_note_line(fb, left, top, width, shown, scale);
    };
    const u32 chipset_lines = chipset_note_lines(figures, columns, put);
    if (audio_figures_known) {
        audio_note_lines(audio_figures, columns, [&](u32 index, const char* text) {
            put(chipset_lines + 1 + index, text);
        });
    }
}

// The two lines of chip set figures, and the sound figures' line where there
// is room for a third, in the black border under the picture.
void put_note_below(Framebuffer& fb, u64 top, const ChipsetFigures& figures) {
    constexpr u64 kHeight = 2 * kNotePitch;
    if (top + kHeight > fb.height() ||
        fb.width() < u64{kChipsetDetailColumns} * kNoteFontSize + 2 * kNoteMargin) {
        return;
    }
    char first[kChipsetDetailColumns + 1];
    char second[kChipsetDetailColumns + 1];
    format_chipset_detail(figures, first, second);
    put_note_line(fb, 0, top, fb.width(), first, 1);
    put_note_line(fb, 0, top + kNotePitch, fb.width(), second, 1);
    if (audio_figures_known && top + 3 * kNotePitch <= fb.height()) {
        char line[kAudioDetailColumns + 1];
        format_audio_detail(audio_figures, line);
        put_note_line(fb, 0, top + 2 * kNotePitch, fb.width(), line, 1);
    }
}

// The chip set and sound figures in the black border right of the chip set's
// picture, or under it where that is too narrow, or with none the border blank
// again. A picture that fills the framebuffer leaves them to the system
// monitor. False when the display could not be drawn on, to be tried again.
bool draw_chipset_note(const ChipsetFigures* figures) {
    return amiga_display.chipset_border_if_idle([figures](Framebuffer& fb, const Fit& picture) {
        const u64 right = u64{picture.x} + picture.width;
        const u64 below = u64{picture.y} + picture.height;
        const u64 beside = right < fb.width() ? fb.width() - right : 0;
        if (figures == nullptr) {
            fb.fill_rect(right, 0, beside, fb.height(), 0x000000);
            fb.fill_rect(0, below, fb.width(), fb.height(), 0x000000);
        } else if (beside >= kChipsetNoteNarrow * kNoteFontSize + 2 * kNoteMargin) {
            put_note_beside(fb, right, beside, *figures);
        } else {
            put_note_below(fb, below, *figures);
        }
    });
}

// Ends a span of the chip set's display about once a second: its figures go
// to the serial log, to the system monitor and, when asked for, beside the
// picture. A span the monitor covered any of is dropped, so the monitor shows
// the last second the program had the screen to itself.
void report_chipset() {
    static i32 halt_core = -1;
    static u64 halt_us_seen = 0;
    if (!chipset_shown) {
        chipset_span_start_us = 0;
        chipset_figures_known = false;
        chipset_note_shown = false;
        chipset_core = -1;
        halt_core = -1;
        halt_us_seen = 0;
        return;
    }
    const u32 owner = copper_owner != 0 ? copper_owner
                      : view_owner != 0 ? view_owner
                                        : interrupt_owner;
    const i32 core = owner != 0 ? core_running(owner) : -1;
    if (core >= 0) {
        chipset_core = core;
    }
    chipset_span_covered = chipset_span_covered || amiga_display.covered();
    const u64 now = clock_us();
    const bool first = chipset_span_start_us == 0;
    bool ended = false;
    if (first || now - chipset_span_start_us >= kChipsetSpanUs) {
        const u64 span_us = now - chipset_span_start_us;
        CustomChips& chips = amiga_hardware.custom();
        chipset_meter.cache_totals(jit.flush_count(), jit.cache_clear_count(),
                                   jit.dropped_block_count());
        ChipsetFigures figures =
            chipset_meter.take(span_us, chips.run_blit_words(),
                               chips.run_blit_ticks(), &clock_ticks_to_us);
        chipset_span_start_us = now;
        const u64 halted_us =
            chipset_core >= 0 ? task_cores_halted_us(static_cast<u32>(chipset_core)) : 0;
        u32 halt_percent = 0;
        if (!first && chipset_core >= 0 && chipset_core == halt_core) {
            const u64 halted_delta = halted_us - halt_us_seen;
            halt_percent = span_us == 0 ? 0 : static_cast<u32>(halted_delta * 100 / span_us);
            if (halt_percent > 100) {
                halt_percent = 100;
            }
        }
        halt_core = chipset_core;
        halt_us_seen = halted_us;
        // What was counted before the display was shown is no whole span.
        if (!first && !chipset_span_covered) {
            const DisplayWindow window = display_window(copper_standard, copper_overscan);
            figures.core = chipset_core;
            figures.halt_percent = halt_percent;
            figures.width = window.width;
            figures.height = window.height;
            for (u32 row = 0; row < window.height && !figures.hires; ++row) {
                const BitplaneLine& planes = copper_frame->bitplanes[window.first_line + row];
                figures.hires = planes.planes != 0 && (planes.hires || planes.shres);
            }
            chipset_figures = figures;
            chipset_figures_known = true;
            ended = true;
            char line[kChipsetLineBytes];
            format_chipset_line(figures, line, sizeof line);
            monitor_log(line);
        }
        chipset_span_covered = false;
    }
    const bool wanted = monitor_chipset_figures_wanted();
    if (wanted && chipset_figures_known && (ended || !chipset_note_shown)) {
        chipset_note_shown = draw_chipset_note(&chipset_figures) || chipset_note_shown;
    } else if (!wanted && chipset_note_shown) {
        chipset_note_shown = !draw_chipset_note(nullptr);
    }
}

// The front screen's planes the tick compares with what was drawn, and the
// host pixels it stores at most for the rows that differ: a 640 by 256
// screen of one plane is looked through in 5 ms, and the framebuffer work
// stays about 128 KiB a tick, however large the framebuffer is.
constexpr u32 kWatchBytesPerTick = 4096;
constexpr u64 kWatchPixelsPerTick = 32768;

u64 m68k_code_fault_exit(u64 rip) {
    return jit.fault_exit_for(rip);
}

bool m68k_task_of_cpu(u32 cpu_id, char (&name)[32]) {
    if (!system_started) {
        return false;
    }
    u32 core = 0;
    if (cpu_id != 0) {
        const PerCpu* cpu = smp_cpu(cpu_id);
        if (cpu == nullptr || !exec.multiprocessor()) {
            return false;
        }
        core = cpu->core;
    }
    if (core >= exec.cores()) {
        return false;
    }
    const i32 slot = exec.scheduler().current_of(core);
    TaskInfo info;
    if (slot < 0 || !exec.task_info(static_cast<u32>(slot), info)) {
        return false;
    }
    __builtin_memcpy(name, info.name, sizeof name);
    name[sizeof name - 1] = '\0';
    return true;
}

// The blitter's tick while no chip set display runs it: a blit a processor
// or the copper started still ends, as on the chips, and one that ends asks
// for level 3.
void run_blitter_without_display() {
    if (!amiga_hardware.custom().blitter_busy()) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    u32 blit_words = kBlitWordsPerTick;
    (void)amiga_hardware.custom().run_blit(blit_words);
    copper_beam_lock.unlock(saved);
    post_program_interrupt();
}

// A second of the sound counters goes to the serial log; only a second in
// which something was counted is logged, so a quiet run logs nothing. The
// figures are kept for the F11 figures either way.
void report_audio() {
    if (!hda_ready()) {
        return;
    }
    const u64 now = clock_us();
    if (audio_span_start_us != 0 && now - audio_span_start_us < 1000000) {
        return;
    }
    audio_span_start_us = now;
    audio_figures = audio_meter.take(hda_take_counters(),
                                     amiga_hardware.custom().paula().counters() +
                                         hardware_mixer.counters());
    audio_figures_known = true;
    if (audio_figures_active(audio_figures)) {
        char line[kAudioLineBytes];
        format_audio_line(audio_figures, line, sizeof line);
        monitor_log(line);
    }
}

void m68k_pointer_tick() {
    report_audio();
    if (!amiga_display_ready) {
        run_blitter_without_display();
        return;
    }
    follow_chip_input();
    feed_chip_keys_from_tick();
    (void)mouse_feed.pump_from_interrupt(this_cpu().cpu_id, &usb_mouse_take);
    amiga_hardware.set_left_button((mouse_feed.buttons() & kMouseLeft) != 0);
    amiga_hardware.set_right_button((mouse_feed.buttons() & kMouseRight) != 0);
    amiga_hardware.set_link_stick(1, devlink_input_stick(1));
    amiga_hardware.set_link_stick(2, devlink_input_stick(2));
    const u64 from = __builtin_ia32_rdtsc();
    chipset_tick();
    chipset_meter.tick_took(__builtin_ia32_rdtsc() - from);
    report_chipset();
    if (!chipset_shown) {
        (void)amiga_display.redraw_written_if_idle(machine, display.front_screen,
                                                   kWatchBytesPerTick, kWatchPixelsPerTick);
    }
    (void)amiga_display.move_pointer_if_idle(&shown_pointer_at);
}

// The front screen's mode changes from task context while the pump reads
// it; a relaxed load takes the value last written without a lock.
void m68k_pointer_frame(u32& width, u32& height) {
    if (!__atomic_load_n(&amiga_display_ready, __ATOMIC_RELAXED)) {
        width = 0;
        height = 0;
        return;
    }
    width = __atomic_load_n(&display.mode_width, __ATOMIC_RELAXED);
    height = __atomic_load_n(&display.mode_height, __ATOMIC_RELAXED);
}

void m68k_run_command(const BootInfo& info, PhysAllocator& pages, const Drives& drives,
                      const char* path, const char* args) {
    if (!task_stacks.init_kernel(pages)) {
        fail("task stack window init failed");
        return;
    }
    boot_run = BootRun{&info, &pages, &drives, path, args, BootMode::Command, 0};
    if (!monitor_reserve_task(0) ||
        !task_stacks.create(0, &boot_task_body, &boot_run, kBootStackBytes)) {
        fail("boot task stack failed");
        return;
    }
    task_switch(&boot_run.caller_rsp, task_stacks.saved_rsp(0));
}

void set_master_volume(const monitor_prefs::Volume& volume) {
    const u32 level = volume.level < kMasterFull ? volume.level : kMasterFull;
    __atomic_store_n(&master_volume, level | (volume.muted ? kMasterMuted : 0),
                     __ATOMIC_RELAXED);
    __atomic_store_n(&master_chosen, true, __ATOMIC_RELAXED);
}

bool chosen_master_volume(monitor_prefs::Volume& out) {
    out = current_volume();
    return __atomic_load_n(&master_chosen, __ATOMIC_RELAXED);
}

void set_floppy_model_image(u32 drive, const u8* image, u32 bytes) {
    if (floppy_model_live) {
        amiga_hardware.set_floppy_image(drive, image, bytes);
    }
}

void set_floppy_model_writable(u32 drive, u8* image) {
    if (floppy_model_live) {
        amiga_hardware.set_floppy_writable(drive, image);
    }
}

void floppy_model_written(u32 drive) {
    if (floppy_model_live) {
        amiga_hardware.floppy_written(drive);
    }
}

void m68k_run_boot_block(const BootInfo& info, PhysAllocator& pages, const Drives& drives) {
    if (!task_stacks.init_kernel(pages)) {
        fail("task stack window init failed");
        halt_boot_block(info);
    }
    boot_run = BootRun{&info, &pages, &drives, "", "", BootMode::BootBlock, 0};
    if (!monitor_reserve_task(0) ||
        !task_stacks.create(0, &boot_task_body, &boot_run, kBootStackBytes)) {
        fail("boot task stack failed");
        halt_boot_block(info);
    }
    task_switch(&boot_run.caller_rsp, task_stacks.saved_rsp(0));
    halt_boot_block(info);
}

}
