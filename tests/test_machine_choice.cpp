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

#include "boot_info.hpp"
#include "check.hpp"
#include "monitor/machine_choice.hpp"

using namespace hombre;
using monitor_prefs::ChipsetChoice;
using monitor_prefs::CpuChoice;
using monitor_prefs::FloppyChoice;
using monitor_prefs::Hardware;
using monitor_prefs::JoystickChoice;
using monitor_prefs::MaxSpeedChoice;

namespace {

void a_new_choice_is_auto_ecs_and_turbo() {
    const MachineChoice choice;
    CHECK(choice.chosen() == Hardware{});
    CHECK(choice.chosen().floppy == FloppyChoice::Turbo);
    CHECK(choice.chosen().joystick == JoystickChoice::On);
    Hardware owned{CpuChoice::M68020, ChipsetChoice::Aga, FloppyChoice::Normal};
    CHECK(!choice.owned(owned));
    CHECK(owned == (Hardware{CpuChoice::M68020, ChipsetChoice::Aga, FloppyChoice::Normal}));
    CHECK(!choice.picked());
    CHECK(!choice.unsaved());
    MachineChoice::Running running;
    CHECK(!choice.running(running));
    CHECK(!choice.tick_live());
}

void a_pick_stays_unsaved_until_taken() {
    MachineChoice choice;
    choice.pick(1, 0, 0, 1, 0);
    const Hardware picked{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal};
    CHECK(choice.chosen() == picked);
    CHECK(choice.picked());
    Hardware owned;
    CHECK(choice.owned(owned));
    CHECK(owned == picked);
    CHECK(choice.unsaved());
    CHECK(choice.take_unsaved());
    CHECK(!choice.unsaved());
    CHECK(!choice.take_unsaved());
    choice.pick(7, 9, 5, 1, 0);
    CHECK(choice.chosen() == Hardware{});
    choice.pick(1, 0, 0, 0, 0);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                    JoystickChoice::Off}));
    choice.pick(1, 0, 0, 1, 1);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                    JoystickChoice::On, MaxSpeedChoice::On}));
    choice.pick(2, 1, 1, 0, 1);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68020, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                    JoystickChoice::Off, MaxSpeedChoice::On}));
    choice.pick(0, 0, 0, 0, 0);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::Auto, ChipsetChoice::Ocs, FloppyChoice::Normal,
                    JoystickChoice::Off, MaxSpeedChoice::Off}));
    choice.pick(1, 0, 0, 0, 2);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                    JoystickChoice::Off, MaxSpeedChoice::Off}));
}

void a_saved_choice_does_not_replace_a_pick() {
    MachineChoice choice;
    choice.set_saved({CpuChoice::M68020, ChipsetChoice::Aga, FloppyChoice::Normal});
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68020, ChipsetChoice::Aga, FloppyChoice::Normal}));
    Hardware owned;
    CHECK(choice.owned(owned));
    CHECK(!choice.picked());
    CHECK(!choice.unsaved());
    choice.pick(0, 3, 1, 1, 0);
    choice.set_saved({CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal});
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::Auto, ChipsetChoice::Hombre, FloppyChoice::Turbo}));
}

void a_carried_choice_keeps_whether_it_was_saved() {
    MachineChoice unsaved;
    unsaved.carry({CpuChoice::M68000, ChipsetChoice::Hombre, FloppyChoice::Normal,
                   JoystickChoice::On, MaxSpeedChoice::On},
                  true);
    CHECK(unsaved.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Hombre, FloppyChoice::Normal,
                    JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(!unsaved.picked());
    CHECK(unsaved.unsaved());
    MachineChoice saved;
    saved.carry({CpuChoice::M68020, ChipsetChoice::Ocs, FloppyChoice::Turbo,
                 JoystickChoice::Off, MaxSpeedChoice::On},
                false);
    Hardware owned;
    CHECK(saved.owned(owned));
    CHECK(owned.joystick == JoystickChoice::Off);
    CHECK(owned.max_speed == MaxSpeedChoice::On);
    CHECK(!saved.unsaved());
}

void the_running_session_is_told() {
    MachineChoice choice;
    choice.set_running(CpuChoice::M68020, true, ChipsetChoice::Ecs, FloppyChoice::Normal, true);
    MachineChoice::Running running;
    CHECK(choice.running(running));
    CHECK(running.cpu == CpuChoice::M68020);
    CHECK(running.automatic);
    CHECK(running.chipset == ChipsetChoice::Ecs);
    CHECK(running.floppy == FloppyChoice::Normal);
    CHECK(running.max_speed);
    choice.set_running(CpuChoice::M68000, false, ChipsetChoice::Ocs, FloppyChoice::Turbo, false);
    CHECK(choice.running(running));
    CHECK(running.cpu == CpuChoice::M68000);
    CHECK(!running.automatic);
    CHECK(!running.max_speed);
}

void the_choices_name_the_machine() {
    CHECK(resolve_cpu(CpuChoice::Auto, true) == CpuChoice::M68000);
    CHECK(resolve_cpu(CpuChoice::Auto, false) == CpuChoice::M68020);
    CHECK(resolve_cpu(CpuChoice::M68000, false) == CpuChoice::M68000);
    CHECK(resolve_cpu(CpuChoice::M68020, true) == CpuChoice::M68020);
    CHECK(resolve_cpu(CpuChoice::M68040, false) == CpuChoice::M68040);
    CHECK(cpu_model_of(CpuChoice::M68000) == m68k::CpuModel::M68000);
    CHECK(cpu_model_of(CpuChoice::M68020) == m68k::CpuModel::M68020);
    CHECK(cpu_model_of(CpuChoice::M68040) == m68k::CpuModel::M68040);
    CHECK(hardware_chipset(ChipsetChoice::Ocs) == Chipset::Ocs);
    CHECK(hardware_chipset(ChipsetChoice::Ecs) == Chipset::Ecs);
    CHECK(hardware_chipset(ChipsetChoice::Aga) == Chipset::Aga);
    CHECK(hardware_chipset(ChipsetChoice::Hombre) == Chipset::Hombre);
    CHECK(chipset_at_least(hardware_chipset(ChipsetChoice::Hombre), Chipset::Aga));
    CHECK(chip_limit_of(ChipsetChoice::Ocs) == display_modes::ChipLimit::Ocs);
    CHECK(chip_limit_of(ChipsetChoice::Ecs) == display_modes::ChipLimit::Ecs);
    CHECK(chip_limit_of(ChipsetChoice::Aga) == display_modes::ChipLimit::Aa);
    CHECK(chip_limit_of(ChipsetChoice::Hombre) == display_modes::ChipLimit::Aa);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Ocs))), 0u);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Ecs))), 3u);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Hombre))), 0xFu);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Aga))), 0xFu);
}

void describe_fills_the_snapshot() {
    MachineChoice choice;
    choice.pick(2, 0, 0, 0, 1);
    choice.set_running(CpuChoice::M68000, false, ChipsetChoice::Ecs, FloppyChoice::Turbo, true);
    static MonitorSnapshot snapshot{};
    describe(choice, snapshot);
    CHECK_EQ(static_cast<u32>(snapshot.cpu_choice), 2u);
    CHECK_EQ(static_cast<u32>(snapshot.chipset_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.floppy_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.joystick_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.max_speed_choice), 1u);
    CHECK(snapshot.hardware_started);
    CHECK_EQ(static_cast<u32>(snapshot.running_cpu), 1u);
    CHECK(!snapshot.running_auto);
    CHECK_EQ(static_cast<u32>(snapshot.running_chipset), 1u);
    CHECK_EQ(static_cast<u32>(snapshot.running_floppy), 1u);
    CHECK(snapshot.running_max_speed);
}

void the_maximum_speed_tick_is_live_only_with_a_running_session() {
    MachineChoice choice;
    static MonitorSnapshot snapshot{};
    describe(choice, snapshot);
    CHECK(!snapshot.hardware_started);
    CHECK(!snapshot.max_speed_live);
    choice.set_running(CpuChoice::M68000, false, ChipsetChoice::Ecs, FloppyChoice::Turbo, false);
    describe(choice, snapshot);
    CHECK(snapshot.hardware_started);
    CHECK(!snapshot.max_speed_live);
    choice.set_tick_live(true);
    CHECK(choice.tick_live());
    describe(choice, snapshot);
    CHECK(snapshot.hardware_started);
    CHECK(snapshot.max_speed_live);
    choice.set_tick_live(false);
    CHECK(!choice.tick_live());
    describe(choice, snapshot);
    CHECK(snapshot.hardware_started);
    CHECK(!snapshot.max_speed_live);
}

void the_running_maximum_speed_follows_the_tick() {
    MachineChoice choice;
    choice.pick(2, 3, 0, 0, 1);
    const Hardware picked = choice.chosen();
    choice.set_running(CpuChoice::M68000, false, ChipsetChoice::Ecs, FloppyChoice::Turbo, false);
    choice.set_running_max_speed(true);
    MachineChoice::Running running;
    CHECK(choice.running(running));
    CHECK(running.cpu == CpuChoice::M68000);
    CHECK(!running.automatic);
    CHECK(running.chipset == ChipsetChoice::Ecs);
    CHECK(running.floppy == FloppyChoice::Turbo);
    CHECK(running.max_speed);
    CHECK(choice.chosen() == picked);
    static MonitorSnapshot snapshot{};
    describe(choice, snapshot);
    CHECK(snapshot.hardware_started);
    CHECK_EQ(static_cast<u32>(snapshot.running_cpu), 1u);
    CHECK(!snapshot.running_auto);
    CHECK_EQ(static_cast<u32>(snapshot.running_chipset), 1u);
    CHECK_EQ(static_cast<u32>(snapshot.running_floppy), 1u);
    CHECK(snapshot.running_max_speed);
    CHECK_EQ(static_cast<u32>(snapshot.cpu_choice), 2u);
    CHECK_EQ(static_cast<u32>(snapshot.chipset_choice), 3u);
    CHECK_EQ(static_cast<u32>(snapshot.floppy_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.joystick_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.max_speed_choice), 1u);
    choice.set_running_max_speed(false);
    CHECK(choice.running(running));
    CHECK(!running.max_speed);
    CHECK(choice.chosen() == picked);
    describe(choice, snapshot);
    CHECK(!snapshot.running_max_speed);
}

void a_restart_carries_the_maximum_speed_tick() {
    CHECK_EQ(kWarmFlagHardwareSpeed, 0x80u);
    CHECK_EQ(kWarmMaxSpeedShift, 22u);
    const u32 none = warm_hardware_flags(0, 0, 0, 0, 0, false);
    CHECK((none & kWarmFlagHardwareSpeed) != 0);
    CHECK_EQ(none >> kWarmMaxSpeedShift & 1, 0u);
    CHECK_EQ(none >> 23 & 1, 0u);
    const u32 on = warm_hardware_flags(1, 0, 0, 1, 1, false);
    CHECK_EQ(on >> kWarmMaxSpeedShift & 1, 1u);
    CHECK_EQ(on >> 23 & 1, 0u);
    for (u8 max_speed = 0; max_speed < 2; ++max_speed) {
        const u32 flags =
            kWarmFlagRestarted | warm_hardware_flags(1, 2, 0, 1, max_speed, false);
        u8 cpu = 9;
        u8 chipset = 9;
        u8 floppy = 9;
        u8 joystick = 9;
        u8 read_max_speed = 9;
        bool unsaved = true;
        CHECK(warm_hardware(flags, cpu, chipset, floppy, joystick, read_max_speed, unsaved));
        CHECK_EQ(read_max_speed, max_speed);
        CHECK_EQ(flags >> 23 & 1, 0u);
        CHECK(!unsaved);
    }
    const u32 old_flags = kWarmFlagRestarted | kWarmFlagHardware | 1u << kWarmCpuShift |
                          1u << kWarmMaxSpeedShift | 1u << 23;
    u8 cpu = 9;
    u8 chipset = 9;
    u8 floppy = 9;
    u8 joystick = 9;
    u8 max_speed = 9;
    bool unsaved = true;
    CHECK(warm_hardware(old_flags, cpu, chipset, floppy, joystick, max_speed, unsaved));
    CHECK_EQ(max_speed, 0u);
    // Bit 23 is unused: an old restart's second speed bit does not set it.
    const u32 second_bit = kWarmFlagRestarted | kWarmFlagHardware | kWarmFlagHardwareSpeed |
                           1u << kWarmCpuShift | 1u << 23;
    CHECK(warm_hardware(second_bit, cpu, chipset, floppy, joystick, max_speed, unsaved));
    CHECK_EQ(max_speed, 0u);
}

}

int main() {
    a_new_choice_is_auto_ecs_and_turbo();
    a_pick_stays_unsaved_until_taken();
    a_saved_choice_does_not_replace_a_pick();
    a_carried_choice_keeps_whether_it_was_saved();
    the_running_session_is_told();
    the_choices_name_the_machine();
    describe_fills_the_snapshot();
    the_maximum_speed_tick_is_live_only_with_a_running_session();
    the_running_maximum_speed_follows_the_tick();
    a_restart_carries_the_maximum_speed_tick();
    return check::finish("test_machine_choice");
}
