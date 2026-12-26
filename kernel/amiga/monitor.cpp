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

#include "monitor.hpp"

#include "chipset.hpp"
#include "input.hpp"
#include "machine.hpp"
#include "run.hpp"
#include "sound.hpp"
#include "tasks.hpp"

#include "../boot_disk.hpp"
#include "../code_region.hpp"
#include "../hda.hpp"
#include "../kheap.hpp"
#include "../monitor_store.hpp"
#include "../net.hpp"
#include "../percpu.hpp"
#include "../task_cores.hpp"

#include "../../common/irq_ring.hpp"
#include "../../common/monitor/machine_choice.hpp"
#include "../../common/sched_watchdog.hpp"

namespace hombre {

namespace amiga {

namespace {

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

bool monitor_show_panel(const u8* pens, u32 width, u32 height, u32 stride, const u32* colours) {
    return amiga_display_ready &&
           amiga_display.show_panel_if_idle(width, height, [=](u32 y, u32* pixels) {
               for (u32 x = 0; x < width; ++x) {
                   pixels[x] = colours[pens[y * stride + x]];
               }
           });
}

bool monitor_hide_panel() {
    bool redraw = false;
    if (!amiga_display.hide_panel_if_idle(redraw)) {
        return false;
    }
    if (redraw) {
        display.palette_dirty = true;
    }
    return true;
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
    const Volume volume = current_volume();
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
        if (at.rip - kCodeExecBase < jit.code_total() && !jit.between_blocks(at.rip)) {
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

void monitor_disk(const MonitorRequest& request) {
    boot_disk_request(request);
}

}

constinit bool theme_system_ready = false;

void monitor_pen_watch(void*, const u32* pen_rgb) {
    monitor_set_pens(pen_rgb);
}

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

void take_rescue_request(void*) {
    MonitorRequest request;
    if (!rescue_requests.pop(request)) {
        return;
    }
    exec.request_rescue(rescue_of(request.op), request.slot, request.task_addr);
}

MonitorHost monitor_host() {
    return MonitorHost{&monitor_current_task, &monitor_enter, &monitor_leave,
                       &monitor_lock_stats, &monitor_stranded, &monitor_take_screen,
                       &monitor_give_screen, &monitor_refresh_screen, &monitor_polls,
                       &monitor_pointer, &monitor_snapshot, &monitor_tasks,
                       &monitor_inspect, &monitor_rescue, &monitor_disk,
                       &monitor_volume, &monitor_theme, &net_request,
                       &monitor_hardware, &monitor_cycles,
                       &monitor_half_line_us, &monitor_show_panel,
                       &monitor_hide_panel};
}

}

void press_volume_key(VolumeKey key) {
    const Volume next = volume_after(amiga::current_volume(), key);
    amiga::monitor_volume(next.level, next.muted);
    monitor_show_volume(amiga::current_volume());
}

}
