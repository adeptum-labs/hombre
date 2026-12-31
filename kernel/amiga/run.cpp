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
#include "console_scripts.hpp"
#include "consoles.hpp"
#include "input.hpp"
#include "machine.hpp"
#include "monitor.hpp"
#include "sound.hpp"
#include "tasks.hpp"

#include "../archive_mounts.hpp"
#include "../bochs_vga.hpp"
#include "../boot_disk.hpp"
#include "../boot_framebuffer.hpp"
#include "../boot_log.hpp"
#include "../clock.hpp"
#include "../code_region.hpp"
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
#include "../../common/hardware/rom_image.hpp"
#include "../../common/libs/battclock_resource/battclock_resource.hpp"
#include "../../common/libs/sombrero/reaction/reaction.hpp"
#include "../../common/libs/console_device/console_device.hpp"
#include "../../common/libs/cybergraphics/cybergraphics.hpp"
#include "../../common/libs/diskfont/diskfont.hpp"
#include "../../common/libs/display_modes.hpp"
#include "../../common/libs/dos/datatype_descriptors.hpp"
#include "../../common/libs/expansion_library/expansion_library.hpp"
#include "../../common/libs/gadtools/gadtools.hpp"
#include "../../common/libs/icon/icon.hpp"
#include "../../common/libs/image_dt/image_dt.hpp"
#include "../../common/libs/keymap_library/keymap_library.hpp"
#include "../../common/libs/layers/layers.hpp"
#include "../../common/libs/mathffp_library/mathffp_library.hpp"
#include "../../common/libs/mathieeesingbas_library/mathieeesingbas_library.hpp"
#include "../../common/libs/native.hpp"
#include "../../common/libs/picasso96/picasso96.hpp"
#include "../../common/libs/picture_dt/picture_dt.hpp"
#include "../../common/libs/potgo_resource/potgo_resource.hpp"
#include "../../common/libs/scsi_device/scsi_device.hpp"
#include "../../common/libs/timer_device/timer_device.hpp"
#include "../../common/libs/utility/utility.hpp"
#include "../../common/libs/version_library/version_library.hpp"
#include "../../common/m68k/decode.hpp"
#include "../../common/monitor/machine_choice.hpp"
#include "../../common/serial.hpp"

#include <new>

namespace hombre {

namespace amiga {

namespace {

using m68k::ExitReason;

// Generated code; the translator starts over when it is full.
constexpr u64 code_region_bytes = 2ull << 20;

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

// The libraries and devices only start() sets up.
constinit TimerDevice timer_device{};
constinit ScsiDevice scsi_device{};
constinit ScsiDevice trackdisk_device{};
constinit CyberGraphics cybergraphics{};
constinit Picasso96 picasso96{};
constinit Utility utility{};
constinit GadTools gadtools{};
constinit reaction::Reaction reaction_classes{};
constinit PictureDataType picture_datatype{};
constinit ImageDataType image_datatype{};
constinit Layers layers{};
constinit VersionLibrary version_library{};
constinit MathIeeeSingBasLibrary mathieeesingbas_library{};
constinit MathFfpLibrary mathffp_library{};
constinit ExpansionLibrary expansion_library{};
constinit BattClockResource battclock{};
constinit PotgoResource potgo{};
constinit KeymapLibrary keymap_library{};
constinit ConsoleDevice console_device{};
constinit Icon icon{};
constinit DiskFont diskfont{};

// The machine is set up and the floppy model holds the drive images.
constinit bool floppy_model_live = false;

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
    // Picasso96API.library, unless the disk has a newer one.
    if (!picasso96.init(machine, exec, graphics, intuition)) {
        fail("Picasso96API.library failed");
    }
    if (!diskfont.init(machine, exec, dos, graphics)) {
        fail("diskfont init failed");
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
    intuition.set_clock([] { return timer_device.sys_time_us(); });
    intuition.set_keymap_library(&keymap_library);
    splash_progress(8, kSplashKernelSteps);
    intuition.set_gadget_renderer(&GadTools::render_gadget, &gadtools);
    intuition.set_gadget_release(&GadTools::release_gadget);
    intuition.set_gadget_press(&GadTools::press_gadget);
    intuition.set_gadget_arrow(&GadTools::arrow_gadget);
    intuition.set_gadget_prop_code(&GadTools::prop_gadget_moved);
    intuition.set_gadget_wheel(&GadTools::wheel_gadget);
    intuition.set_pen_watch(&monitor_pen_watch, nullptr);
    gadtools.set_intuition(&intuition);
    if (!reaction_classes.init(machine, exec, intuition, graphics, &dos)) {
        fail("ReAction class libraries init failed");
        return;
    }
    constexpr char title[] = "Hombre Workbench";
    const u32 new_screen =
        exec.alloc_mem(ndk::NewScreen_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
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
    display.copper = amiga_display.copper_sink();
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

// The AmigaDOS time: the real-time clock read once, advanced by the TSC
// clock. Without a readable clock DateStamp stays at the start of 1978.
u64 dos_now_ticks() {
    return timer_device.sys_time_us() / 20000;
}

void write_time(const CivilTime& time) {
    serial::write_dec(time.year);
    serial::write("-");
    serial::write_dec(time.month);
    serial::write("-");
    serial::write_dec(time.day);
    serial::write(" ");
    serial::write_dec(time.hour);
    serial::write(":");
    serial::write_dec(time.minute);
    serial::write("\n");
}

// The time a program saves in the battery clock goes to the PC's.
void save_battery_clock(void*, u32 seconds) {
    const CivilTime time =
        dos_civil_from_stamp(DosStamp{seconds / 86400, seconds % 86400 / 60, seconds % 60 * 50});
    serial::write(rtc_write(time) ? "clock: the PC's clock set to " : "clock: cannot be set to ");
    write_time(time);
}

void start_dos_clock() {
    battclock.set_writer(&save_battery_clock, nullptr);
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
    write_time(now);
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

void reclaim_after_task(void* ctx, u32 task);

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
    jit.set_cpu_model(cpu_model_of(cpu));
    // The machine starts as PAL, before g_video_timing is initialised below,
    // and copper_beam_standard holds it.
    jit.set_cpu_clock(cpu_clock_for(copper_beam_standard));
    serial::write("m68k: processor ");
    serial::write(monitor_prefs::cpu_label(cpu));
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
        if (!install_system_vectors(machine.mem, jit.cpu_model())) {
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
    jit.set_chip_data_hook(&chip_data_of_running_task, nullptr);
    jit.set_bus_model(true);
    exec.set_task_host(host);
    exec.set_rescue_source(&take_rescue_request, nullptr);
    exec.set_cold_reboot(&monitor_reboot_soon);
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
    if (!mathffp_library.init(machine, exec)) {
        fail("mathffp init failed");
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
    if (!potgo.init(machine, exec,
                    [](void*, u16 value) { amiga_hardware.write(0xDFF034, 2, value); }, nullptr)) {
        fail("potgo init failed");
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
    if (!keyboard_device.init(machine, exec, &held_key_matrix, nullptr)) {
        fail("keyboard device init failed");
        return false;
    }
    if (!boot_block) {
        cia_resource.set_system_keys(keyboard_device.system_interrupt(),
                                      keyboard_device.passed_flag());
    }
    if (!gameport_device.init(
            machine, exec, [](void*, u32 port) { return amiga_hardware.stick(port); }, nullptr)) {
        fail("gameport device init failed");
        return false;
    }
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
    u32 boot_node = 0;
    i32 boot_priority = 0;
    for (u32 i = 0; dos.boot_list_device(i, boot_node, boot_priority); ++i) {
        if (!expansion_library.add_boot_node(machine, exec, boot_node, boot_priority)) {
            fail("boot node failed");
            return false;
        }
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
    workbench.set_run_command(&run_with_output_window, nullptr);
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
    const bool has_script = dos.examine(kStartupSequence).kind == Dos::TargetKind::File;
    if (amiga_screen != 0) {
        // As on an Amiga, a script that prints nothing shows no window.
        boot.window_waits = has_script;
        if (has_script || open_boot_window(boot)) {
            show_amiga_screen(info);
        } else {
            // The kernel's text console stays as the display.
            fail("could not open the shell window");
            intuition.close_screen(amiga_screen);
            amiga_screen = 0;
        }
    }
    init_console_shell(boot);
    if (has_script) {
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
        const u32 rc = run_script_file(boot, kStartupSequence, true);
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
    (void)reopen_boot_shell(boot);
    need_window(boot);
    if (boot.shell.is_open()) {
        write_shell_prompt(boot);
        if (usb_keyboard_possible()) {
            shell_loop(boot);
        }
        // No keyboard: the window says why, and the boot ends as it always did.
        boot.shell.print_line(usb_keyboard_result().message);
    }
}

}

constinit m68k::Machine machine{};
constinit m68k::Jit jit{};
constinit AmigaHardware amiga_hardware{};
constinit PhysAllocator* page_allocator = nullptr;
constinit Exec exec{};
constinit Dos dos{};
constinit Graphics graphics{};
constinit Intuition intuition{};
constinit Workbench workbench{};
constinit AudioDevice audio_device{};
constinit InputDevice input_device{};
constinit GameportDevice gameport_device{};
constinit KeyboardDevice keyboard_device{};
constinit CiaResource cia_resource{};
constinit BsdSocket bsdsocket{};
constinit ConHandler con_handler{};
constinit DisplayState display{};
constinit AmigaDisplay amiga_display{};
constinit PointerState pointer{};
constinit u32 amiga_screen = 0;
constinit volatile bool amiga_display_ready = false;
constinit bool system_started = false;
constinit bool boot_input_live = false;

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

}

using namespace amiga;

u64 m68k_code_fault_exit(u64 rip) {
    return jit.fault_exit_for(rip);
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
