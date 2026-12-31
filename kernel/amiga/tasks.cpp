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

#include "tasks.hpp"

#include "chipset.hpp"
#include "consoles.hpp"
#include "input.hpp"
#include "machine.hpp"
#include "monitor.hpp"
#include "run.hpp"
#include "sound.hpp"

#include "../apic.hpp"
#include "../boot_disk.hpp"
#include "../clock.hpp"
#include "../devlink_input.hpp"
#include "../failsafe.hpp"
#include "../hda.hpp"
#include "../monitor.hpp"
#include "../net.hpp"
#include "../panic.hpp"
#include "../percpu.hpp"
#include "../private_map.hpp"
#include "../smp.hpp"
#include "../task_cores.hpp"
#include "../usb_keyboard.hpp"

#include "../../common/hid_mouse.hpp"
#include "../../common/idle_pace.hpp"
#include "../../common/serial.hpp"

namespace hombre {

namespace amiga {

namespace {

// The front screen's planes the tick compares with what was drawn, and the
// host pixels it stores at most for the rows that differ: a 640 by 256
// screen of one plane is looked through in 5 ms, and the framebuffer work
// stays about 128 KiB a tick, however large the framebuffer is.
constexpr u32 kWatchBytesPerTick = 4096;
constexpr u64 kWatchPixelsPerTick = 32768;

// What the machine looks like to the question whether the boot processor's
// tick may come slow.
IdleQuiet idle_quiet(bool all_idle) {
    IdleQuiet quiet{};
    quiet.all_cores_idle = all_idle;
    quiet.display_taken = m68k_display_taken() && !screens_copper_running();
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

// A task holding Forbid keeps the polls out, but not its sound, nor what
// the tick has to know of the active window.
void task_host_forbidden_poll(void*) {
    pump_audio();
    if (this_cpu().core == 0 && !boot_input_live) {
        follow_typing();
    }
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

void task_host_destroy(void*, u32 id) {
    // What the task left on lists from its stack goes before the stack does.
    unlink_console_waiters(task_stacks.stack_bottom(id), task_stacks.stack_top(id));
    task_stacks.destroy(id);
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

}

constinit TaskStacks task_stacks{};
constinit volatile u32 task_polls = 0;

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
    graphics.count_frame();
    intuition.flush_palette();
    poll_mouse();
    poll_keys();
    input_device.tick();
    gameport_device.tick();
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

u64 host_stack_left(void*) {
    const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
    const u64 bottom = task_stacks.bottom_holding(here);
    return bottom != 0 ? here - bottom : ~0ull;
}

void core_entry(void*) {
    private_map_enter_cpu();
    exec.enter_core();
}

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

ForbidWatch forbid_watch() {
    return ForbidWatch{&forbid_gadget_pressed, &forbid_input_waiting, nullptr};
}

u64 task_host_now_us(void*) {
    return clock_us();
}

TaskHost task_host() {
    TaskHost host{&task_host_create,     &task_host_switch, &task_host_destroy,
                  &task_host_slice_over, &task_host_poll,   &hook_trampoline,
                  &task_host_now_us,     nullptr};
    host.reserve = &task_host_reserve;
    host.forbidden_poll = &task_host_forbidden_poll;
    host.may_slow_first = &may_slow_first;
    return host;
}

}

using namespace amiga;

void m68k_timer_wake() {
    raise_program_interrupt();
}

void m68k_timer_tick(const TrapFrame& frame, bool slice_end) {
    task_cores_tick(frame, slice_end, jit);
    raise_program_interrupt();
}

void m68k_pointer_tick() {
    report_audio();
    if (!amiga_display_ready) {
        run_blitter_without_display();
        return;
    }
    follow_chip_input();
    feed_chip_keys_from_tick();
    mirror_keyboard_stick();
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

}
