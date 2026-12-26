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

#include "../hardware/chipset.hpp"
#include "../libs/display_modes.hpp"
#include "../m68k/cpu.hpp"
#include "../types.hpp"
#include "monitor_prefs.hpp"
#include "monitor_snapshot.hpp"

// The processor, chip set, floppy speed, keyboard joystick and maximum speed
// tick chosen on the monitor's Hardware tab, read from the prefs file at
// boot or handed on by a restart. A session reads the processor, chip set
// and floppy speed once, as it starts, and keeps what it found; a choice
// made later is for the next start. The maximum speed tick applies at once
// where the host's hardware callback applies it, and the session's own value
// follows it; the keyboard joystick applies at once too.
//
// The monitor picks from its interrupt, so every field is written and read
// with atomic operations and nothing here takes a lock.

namespace hombre {

class MachineChoice {
public:
    // What the session that started has: the processor Auto resolved to and
    // whether maximum speed is ticked. The processor, chip set and floppy
    // speed were read once as it started; the maximum speed tick applies at
    // once where the host's hardware callback applies it and this value
    // follows it.
    struct Running {
        monitor_prefs::CpuChoice cpu = monitor_prefs::CpuChoice::M68020;
        bool automatic = false;
        monitor_prefs::ChipsetChoice chipset = monitor_prefs::ChipsetChoice::Ecs;
        monitor_prefs::FloppyChoice floppy = monitor_prefs::FloppyChoice::Turbo;
        bool max_speed = false;
    };

    // The choice the next start takes.
    monitor_prefs::Hardware chosen() const {
        const u16 code = __atomic_load_n(&chosen_, __ATOMIC_ACQUIRE);
        return decode(code);
    }

    // True, with the choice, once one was read, handed on or picked: a
    // restart hands it on.
    bool owned(monitor_prefs::Hardware& out) const {
        if (!__atomic_load_n(&owned_, __ATOMIC_ACQUIRE)) {
            return false;
        }
        out = chosen();
        return true;
    }

    // The choice the prefs file holds; a pick made meanwhile stays.
    void set_saved(const monitor_prefs::Hardware& hardware) {
        if (picked()) {
            return;
        }
        store(hardware);
    }

    // The choice a restart handed on, unsaved when the kernel before had
    // not saved it.
    void carry(const monitor_prefs::Hardware& hardware, bool unsaved) {
        store(hardware);
        __atomic_store_n(&unsaved_, unsaved, __ATOMIC_RELEASE);
    }

    // The monitor's pick, from its interrupt: kept and to be saved.
    void pick(u8 cpu, u8 chipset, u8 floppy, u8 joystick, u8 max_speed) {
        store(monitor_prefs::hardware_from_codes(cpu, chipset, floppy, joystick, max_speed));
        __atomic_store_n(&picked_, true, __ATOMIC_RELAXED);
        __atomic_store_n(&unsaved_, true, __ATOMIC_RELEASE);
    }

    bool picked() const { return __atomic_load_n(&picked_, __ATOMIC_ACQUIRE); }

    bool unsaved() const { return __atomic_load_n(&unsaved_, __ATOMIC_ACQUIRE); }

    // Clears the unsaved mark before the save reads the choice, so that a
    // pick made after it is saved again; true when it was set.
    bool take_unsaved() { return __atomic_exchange_n(&unsaved_, false, __ATOMIC_ACQ_REL); }

    // A choice read from an old prefs file, kept in the boot store from the
    // next save.
    void mark_unsaved() { __atomic_store_n(&unsaved_, true, __ATOMIC_RELEASE); }

    // Sets what the session that started has: the processor Auto resolved to
    // and whether maximum speed is ticked. A choice made later is for the
    // next start, except the maximum speed tick, which applies at once where
    // the host's hardware callback applies it.
    void set_running(monitor_prefs::CpuChoice cpu, bool automatic,
                     monitor_prefs::ChipsetChoice chipset, monitor_prefs::FloppyChoice floppy,
                     bool max_speed) {
        __atomic_store_n(&running_, encode({cpu, chipset, floppy}), __ATOMIC_RELAXED);
        __atomic_store_n(&running_auto_, automatic, __ATOMIC_RELAXED);
        __atomic_store_n(&running_max_speed_, max_speed, __ATOMIC_RELAXED);
        __atomic_store_n(&running_known_, true, __ATOMIC_RELEASE);
    }

    // The running session's tick follows the monitor's pick at once.
    void set_running_max_speed(bool max_speed) {
        __atomic_store_n(&running_max_speed_, max_speed, __ATOMIC_RELAXED);
    }

    // Whether the monitor's maximum speed tick applies to the running session
    // at once, which holds only where the host's hardware callback applies it.
    void set_tick_live(bool live) {
        __atomic_store_n(&tick_live_, live, __ATOMIC_RELEASE);
    }

    bool tick_live() const { return __atomic_load_n(&tick_live_, __ATOMIC_ACQUIRE); }

    bool running(Running& out) const {
        if (!__atomic_load_n(&running_known_, __ATOMIC_ACQUIRE)) {
            return false;
        }
        const monitor_prefs::Hardware hardware =
            decode(__atomic_load_n(&running_, __ATOMIC_RELAXED));
        out = Running{hardware.cpu, __atomic_load_n(&running_auto_, __ATOMIC_RELAXED),
                      hardware.chipset, hardware.floppy,
                      __atomic_load_n(&running_max_speed_, __ATOMIC_RELAXED)};
        return true;
    }

private:
    static constexpr u16 encode(const monitor_prefs::Hardware& hardware) {
        return static_cast<u16>(static_cast<u32>(hardware.cpu) |
                                static_cast<u32>(hardware.chipset) << 4 |
                                static_cast<u32>(hardware.floppy) << 8 |
                                static_cast<u32>(hardware.joystick) << 12 |
                                static_cast<u32>(hardware.max_speed) << 13);
    }

    static constexpr monitor_prefs::Hardware decode(u16 code) {
        return monitor_prefs::hardware_from_codes(code & 0xF, code >> 4 & 0xF, code >> 8 & 0xF,
                                                  code >> 12 & 1, code >> 13 & 1);
    }

    void store(const monitor_prefs::Hardware& hardware) {
        __atomic_store_n(&chosen_, encode(hardware), __ATOMIC_RELEASE);
        __atomic_store_n(&owned_, true, __ATOMIC_RELEASE);
    }

    // The processor's code in bits 0 to 3, the chip set's in 4 to 7, the
    // floppy speed's in 8 to 11, the keyboard joystick's in bit 12 and the
    // maximum speed tick in bit 13; bit 14 is unused.
    u16 chosen_ = encode({});
    bool owned_ = false;
    bool picked_ = false;
    bool unsaved_ = false;
    u16 running_ = encode({});
    bool running_auto_ = false;
    bool running_max_speed_ = false;
    bool running_known_ = false;
    bool tick_live_ = false;
};

inline constinit MachineChoice g_machine_choice{};

// The processor a session gets: Auto gives a boot block the A500's 68000 it
// was written for, and AmigaDOS a 68020.
constexpr monitor_prefs::CpuChoice resolve_cpu(monitor_prefs::CpuChoice choice,
                                               bool boot_block) {
    if (choice != monitor_prefs::CpuChoice::Auto) {
        return choice;
    }
    return boot_block ? monitor_prefs::CpuChoice::M68000 : monitor_prefs::CpuChoice::M68020;
}

// The translator's name for the processor a session has.
constexpr m68k::CpuModel cpu_model_of(monitor_prefs::CpuChoice cpu) {
    switch (cpu) {
    case monitor_prefs::CpuChoice::M68000:
        return m68k::CpuModel::M68000;
    case monitor_prefs::CpuChoice::M68040:
        return m68k::CpuModel::M68040;
    default:
        return m68k::CpuModel::M68020;
    }
}

// The chips programs find: Hombre's chips are AGA's to programs, plus more.
constexpr Chipset hardware_chipset(monitor_prefs::ChipsetChoice choice) {
    switch (choice) {
    case monitor_prefs::ChipsetChoice::Ocs:
        return Chipset::Ocs;
    case monitor_prefs::ChipsetChoice::Aga:
        return Chipset::Aga;
    case monitor_prefs::ChipsetChoice::Hombre:
        return Chipset::Hombre;
    default:
        return Chipset::Ecs;
    }
}

constexpr display_modes::ChipLimit chip_limit_of(monitor_prefs::ChipsetChoice choice) {
    switch (choice) {
    case monitor_prefs::ChipsetChoice::Ocs:
        return display_modes::ChipLimit::Ocs;
    case monitor_prefs::ChipsetChoice::Aga:
    case monitor_prefs::ChipsetChoice::Hombre:
        return display_modes::ChipLimit::Aa;
    default:
        return display_modes::ChipLimit::Ecs;
    }
}

// What the monitor's Hardware tab shows.
inline void describe(const MachineChoice& choice, MonitorSnapshot& out) {
    const monitor_prefs::Hardware chosen = choice.chosen();
    out.cpu_choice = static_cast<u8>(chosen.cpu);
    out.chipset_choice = static_cast<u8>(chosen.chipset);
    out.floppy_choice = static_cast<u8>(chosen.floppy);
    out.joystick_choice = static_cast<u8>(chosen.joystick);
    out.max_speed_choice = static_cast<u8>(chosen.max_speed);
    MachineChoice::Running running;
    out.hardware_started = choice.running(running);
    out.running_cpu = static_cast<u8>(running.cpu);
    out.running_auto = running.automatic;
    out.running_chipset = static_cast<u8>(running.chipset);
    out.running_floppy = static_cast<u8>(running.floppy);
    out.running_max_speed = running.max_speed;
    out.max_speed_live = out.hardware_started && choice.tick_live();
}

}
