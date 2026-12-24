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

#include "run.hpp"

#include "chipset.hpp"
#include "input.hpp"
#include "machine.hpp"
#include "monitor.hpp"
#include "sound.hpp"
#include "tasks.hpp"

#include "../apic.hpp"
#include "../archive_mounts.hpp"
#include "../bochs_vga.hpp"
#include "../boot_disk.hpp"
#include "../boot_framebuffer.hpp"
#include "../boot_log.hpp"
#include "../clock.hpp"
#include "../code_region.hpp"
#include "../devlink.hpp"
#include "../devlink_input.hpp"
#include "../fault_test.hpp"
#include "../g80/g80_display_api.hpp"
#include "../gfx_select.hpp"
#include "../guest_map.hpp"
#include "../hard_disks.hpp"
#include "../high_memory.hpp"
#include "../percpu.hpp"
#include "../private_map.hpp"
#include "../rtc.hpp"
#include "../splash.hpp"
#include "../task_cores.hpp"
#include "../usb_keyboard.hpp"
#include "../vram_window.hpp"

#include "../../common/dos_date.hpp"
#include "../../common/format.hpp"
#include "../../common/hardware/rom_image.hpp"
#include "../../common/libs/battclock_resource/battclock_resource.hpp"
#include "../../common/libs/clicktab/clicktab.hpp"
#include "../../common/libs/console_device/console_device.hpp"
#include "../../common/libs/cybergraphics/cybergraphics.hpp"
#include "../../common/libs/datatype_descriptors.hpp"
#include "../../common/libs/display_modes.hpp"
#include "../../common/libs/expansion_library/expansion_library.hpp"
#include "../../common/libs/gadtools/gadtools.hpp"
#include "../../common/libs/icon/icon.hpp"
#include "../../common/libs/image_dt/image_dt.hpp"
#include "../../common/libs/keymap_library/keymap_library.hpp"
#include "../../common/libs/layers/layers.hpp"
#include "../../common/libs/mathieeesingbas_library/mathieeesingbas_library.hpp"
#include "../../common/libs/native.hpp"
#include "../../common/libs/picture_dt/picture_dt.hpp"
#include "../../common/libs/scsi_device/scsi_device.hpp"
#include "../../common/libs/timer_device/timer_device.hpp"
#include "../../common/libs/utility/utility.hpp"
#include "../../common/libs/version_library/version_library.hpp"
#include "../../common/m68k/decode.hpp"
#include "../../common/machine_choice.hpp"
#include "../../common/printable.hpp"
#include "../../common/serial.hpp"
#include "../../common/shell_script.hpp"

#include <new>

namespace hombre {

namespace amiga {

namespace {

using m68k::ExitReason;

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
constinit Workbench workbench{};
constinit ConHandler con_handler{};

// The default Amiga screen; 0 until it is open.
constinit u32 amiga_screen = 0;

// The machine is set up and the floppy model holds the drive images.
constinit bool floppy_model_live = false;

bool run_in_new_shell(void* ctx, const char* command);

bool open_new_shell(void* ctx);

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

void write_filtered(const char* text) {
    for (; *text != '\0'; ++text) {
        serial::write_char(printable_char(static_cast<u8>(*text)));
    }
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

bool key_queue_pop(Console& c, u8& out) {
    if (c.key_count == 0) {
        return false;
    }
    out = c.key_queue[c.key_head];
    c.key_head = (c.key_head + 1) % key_queue_cap;
    --c.key_count;
    return true;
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

// The DevLink task's process, 0 until it runs.
constinit u32 link_process = 0;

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

// The front screen's planes the tick compares with what was drawn, and the
// host pixels it stores at most for the rows that differ: a 640 by 256
// screen of one plane is looked through in 5 ms, and the framebuffer work
// stays about 128 KiB a tick, however large the framebuffer is.
constexpr u32 kWatchBytesPerTick = 4096;
constexpr u64 kWatchPixelsPerTick = 32768;

}

constinit m68k::Machine machine{};
constinit m68k::Jit jit{};
constinit AmigaHardware amiga_hardware{};
constinit PhysAllocator* page_allocator = nullptr;
constinit Exec exec{};
constinit Dos dos{};
constinit Graphics graphics{};
constinit Intuition intuition{};
constinit AudioDevice audio_device{};
constinit InputDevice input_device{};
constinit CiaResource cia_resource{};
constinit BsdSocket bsdsocket{};
constinit DisplayState display{};
constinit AmigaDisplay amiga_display{};
constinit PointerState pointer{};
constinit volatile bool amiga_display_ready = false;
constinit bool system_started = false;
constinit bool boot_input_live = false;
constinit Consoles consoles{};
constinit u8 last_active_console = 0;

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

constinit bool serial_at_line_start = true;

void log_line(const char* line) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    write_filtered(line);
    serial::write_char('\n');
}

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

void key_queue_push(Console& c, u8 ch) {
    if (c.key_count >= key_queue_cap) {
        return;
    }
    c.key_queue[(c.key_head + c.key_count) % key_queue_cap] = ch;
    ++c.key_count;
}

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

}

using namespace amiga;

u64 m68k_code_fault_exit(u64 rip) {
    return jit.fault_exit_for(rip);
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
