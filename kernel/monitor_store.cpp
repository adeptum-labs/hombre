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

#include "monitor_store.hpp"

#include "../common/monitor/machine_choice.hpp"
#include "../common/serial.hpp"
#include "boot_store.hpp"
#include "clock.hpp"

namespace hombre {

namespace {

constexpr u64 kVolumeSaveDelayUs = 1000000;

constexpr u32 kThemePending = 1u << 8;
constexpr u32 kVolumePending = 1u << 16;
constexpr u32 kVolumeMuted = 1u << 8;

// Pending picks, each in one word so an interrupt can replace it without a
// lock: the theme's code and flag, and the volume's level, mute bit and flag.
constinit u32 pending_theme = 0;
constinit u32 pending_volume = 0;
// When the volume last changed; read with pending_volume.
constinit u64 volume_changed_us = 0;

struct Save {
    bool theme = false;
    chrome::Theme theme_value = chrome::kDefaultTheme;
    bool volume = false;
    monitor_prefs::Volume volume_value{};
    bool hardware = false;
    monitor_prefs::Hardware hardware_value{};
};

bool take_volume(monitor_prefs::Volume& out) {
    for (;;) {
        const u32 state = __atomic_load_n(&pending_volume, __ATOMIC_ACQUIRE);
        if ((state & kVolumePending) == 0) {
            return false;
        }
        const u64 changed = __atomic_load_n(&volume_changed_us, __ATOMIC_RELAXED);
        const u64 now = clock_us();
        if (now - changed < kVolumeSaveDelayUs) {
            return false;
        }
        u32 expected = state;
        if (__atomic_compare_exchange_n(&pending_volume, &expected, 0, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            out = monitor_prefs::Volume{state & 0xFF, (state & kVolumeMuted) != 0};
            return true;
        }
    }
}

Save take_pending() {
    Save due;
    const u32 theme = __atomic_exchange_n(&pending_theme, 0, __ATOMIC_ACQ_REL);
    if ((theme & kThemePending) != 0) {
        due.theme = true;
        due.theme_value = static_cast<chrome::Theme>(theme & 0xFF);
    }
    due.volume = take_volume(due.volume_value);
    if (g_machine_choice.take_unsaved()) {
        due.hardware = true;
        due.hardware_value = g_machine_choice.chosen();
    }
    return due;
}

void save_one(const Save& due) {
    if (!due.theme && !due.volume && !due.hardware) {
        return;
    }
    if (boot_store_state() != BootStoreState::Volume) {
        return;
    }
    settings::Text& text = boot_store_text();
    char theme_line[40]{};
    char volume_line[32]{};
    char hardware_line[96]{};
    bool theme_saved = false;
    bool volume_saved = false;
    bool hardware_saved = false;
    if (due.theme) {
        theme_saved = monitor_store::store_theme(due.theme_value, text) &&
                      monitor_prefs::format_theme(due.theme_value, theme_line,
                                                  sizeof theme_line) != 0;
    }
    if (due.volume) {
        volume_saved = monitor_store::store_volume(due.volume_value, text) &&
                       monitor_prefs::format_volume(due.volume_value, volume_line,
                                                    sizeof volume_line) != 0;
    }
    if (due.hardware) {
        hardware_saved =
            monitor_store::store_hardware(due.hardware_value, text) &&
            monitor_prefs::format_hardware(due.hardware_value, hardware_line,
                                           sizeof hardware_line) != 0;
    }
    if (!theme_saved && !volume_saved && !hardware_saved) {
        return;
    }
    if (!boot_store_save(text)) {
        return;
    }
    if (theme_saved) {
        serial::write("monitor: saved ");
        serial::write(theme_line);
    }
    if (volume_saved) {
        serial::write("monitor: saved ");
        serial::write(volume_line);
    }
    if (hardware_saved) {
        serial::write("monitor: saved ");
        serial::write(hardware_line);
    }
}

}

void monitor_store_theme(chrome::Theme theme) {
    __atomic_store_n(&pending_theme,
                     kThemePending | (static_cast<u32>(theme) & 0xFF),
                     __ATOMIC_RELEASE);
}

void monitor_store_volume(const monitor_prefs::Volume& volume, bool rested) {
    const u32 level = volume.level < monitor_prefs::kFullVolume
                          ? volume.level
                          : monitor_prefs::kFullVolume;
    const u64 now = clock_us();
    const u64 changed = rested ? now - kVolumeSaveDelayUs : now;
    __atomic_store_n(&volume_changed_us, changed, __ATOMIC_RELAXED);
    __atomic_store_n(&pending_volume,
                     kVolumePending | level | (volume.muted ? kVolumeMuted : 0),
                     __ATOMIC_RELEASE);
}

void monitor_store_poll() {
    if (boot_store_state() != BootStoreState::Volume) {
        return;
    }
    save_one(take_pending());
}

}
