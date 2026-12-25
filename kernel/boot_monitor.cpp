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

#include "boot_monitor.hpp"
#include "apic.hpp"
#include "boot_disk.hpp"
#include "net.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "hda.hpp"
#include "amiga/run.hpp"
#include "monitor.hpp"
#include "monitor_store.hpp"
#include "panel_place.hpp"

#include "../common/libs/chrome_theme.hpp"
#include "../common/monitor/machine_choice.hpp"
#include "../common/monitor/monitor_snapshot.hpp"
#include "../common/serial.hpp"

#include <new>

namespace hombre::boot_monitor {

namespace {

constinit const BootInfo* screen_info = nullptr;
constinit volatile bool screen_taken = false;
constinit volatile u32 poll_count = 0;
// Where a panel lies on the screen; it does not fit while there is none.
constinit PanelPlace panel{};
// The user picked a theme or the volume at the sad disk: a disk mounted
// later does not replace it with the value it saved.
constinit volatile bool picked = false;
constinit volatile bool volume_chosen = false;

// No task runs while the sad disk is on screen.
bool current_task(u32, i32& slot, u32& task_addr) {
    slot = -1;
    task_addr = 0;
    return false;
}

// One processor: there is no lock to take.
LockEntry enter() {
    return LockEntry::Taken;
}

bool take_screen(Framebuffer& out) {
    if (screen_info == nullptr || screen_info->fb.phys == 0) {
        return false;
    }
    out = make_framebuffer(*screen_info);
    screen_taken = true;
    panel = PanelPlace{};
    return true;
}

// Puts back what the window covered: the boot log when Shift showed it, and
// otherwise the black the sad disk is drawn on.
void give_screen() {
    if (boot_log::shown()) {
        boot_log::show();
    } else if (screen_info != nullptr && screen_info->fb.phys != 0) {
        make_framebuffer(*screen_info).fill(0x000000);
    }
    screen_taken = false;
}

void refresh_screen() {}

// The panel lies below the sad disk, whose frames never reach it.
bool show_panel(const u8* pens, u32 width, u32 height, u32 stride, const u32* colours) {
    if (screen_taken || screen_info == nullptr || screen_info->fb.phys == 0) {
        return false;
    }
    Framebuffer fb = make_framebuffer(*screen_info);
    const PanelPlace place = panel_place(fb.width(), fb.height(), width, height);
    if (!place.fits) {
        return false;
    }
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            fb.fill_rect(place.left + x * place.scale, place.top + y * place.scale, place.scale,
                         place.scale, colours[pens[y * stride + x]]);
        }
    }
    Framebuffer::flush();
    panel = place;
    return true;
}

bool hide_panel() {
    if (panel.fits && !screen_taken) {
        if (boot_log::shown()) {
            boot_log::redraw();
        } else {
            make_framebuffer(*screen_info)
                .fill_rect(panel.left, panel.top, panel.width, panel.height, 0x000000);
            Framebuffer::flush();
        }
    }
    panel = PanelPlace{};
    return true;
}

u32 polls() {
    return poll_count;
}

// Only the drives have anything to say yet. Clearing in place keeps a
// snapshot of this size off the interrupt stack.
void snapshot(MonitorSnapshot& out) {
    new (&out) MonitorSnapshot{};
    out.task_cores = 1;
    for (u32 i = 0; i < MonitorSnapshot::kDriveCount; ++i) {
        out.drives[i].inserted = boot_disk_has_image(i);
        if (out.drives[i].inserted) {
            __builtin_memcpy(out.drives[i].volume, "disk", 5);
        }
    }
    boot_disk_snapshot(out);
    net_snapshot(out.network);
    Volume volume;
    (void)chosen_master_volume(volume);
    out.volume = volume.level;
    out.muted = volume.muted;
    out.sound_present = hda_ready();
    describe(g_machine_choice, out);
}

void tasks(MonitorSnapshot& out) {
    out.task_count = 0;
    out.tasks_total = 0;
}

void disk(const MonitorRequest& request) {
    boot_disk_request(request);
}

// Nothing but the boot runs yet, so the theme the system starts with is
// set at once; the boot store saves the pick.
void theme(chrome::Theme chosen) {
    chrome::set_theme(chosen);
    picked = true;
    monitor_store_theme(chosen);
}

// Nothing has started: the pick is for the disk that starts next, saved from
// the next poll.
void hardware(u8 cpu, u8 chipset, u8 floppy, u8 joystick, u8 max_speed) {
    g_machine_choice.pick(cpu, chipset, floppy, joystick, max_speed);
}

void volume(u32 level, bool muted) {
    set_master_volume({level, muted});
    volume_chosen = true;
    monitor_store_volume({level, muted});
}

MonitorHost host() {
    MonitorHost host{};
    host.current_task = &current_task;
    host.enter = &enter;
    host.take_screen = &take_screen;
    host.give_screen = &give_screen;
    host.refresh_screen = &refresh_screen;
    host.polls = &polls;
    host.snapshot = &snapshot;
    host.tasks = &tasks;
    host.disk = &disk;
    host.theme = &theme;
    host.volume = &volume;
    host.network = &net_request;
    host.hardware = &hardware;
    host.show_panel = &show_panel;
    host.hide_panel = &hide_panel;
    return host;
}

}

void start(const BootInfo& info) {
    screen_info = &info;
    monitor_set_host(host());
    // The window runs from the timer interrupt, which also hands it F12.
    if (!apic_active()) {
        serial::write("monitor: no timer runs, so F12 opens nothing\n");
    }
}

void stop() {
    // A window that opened since the boot's last look keeps the host until
    // the machine's own takes over: its close must reach a host.
    if (screen_taken) {
        return;
    }
    monitor_set_host({});
    (void)hide_panel();
}

bool covered() {
    return screen_taken;
}

void poll() {
    poll_count = poll_count + 1;
}

bool theme_picked() {
    return picked;
}

bool volume_picked() {
    return volume_chosen;
}

}
