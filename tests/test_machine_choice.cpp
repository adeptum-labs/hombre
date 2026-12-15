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

#include "check.hpp"
#include "machine_choice.hpp"

using namespace hombre;
using monitor_prefs::ChipsetChoice;
using monitor_prefs::CpuChoice;
using monitor_prefs::FloppyChoice;
using monitor_prefs::Hardware;
using monitor_prefs::JoystickChoice;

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
    CHECK_EQ(choice.failures(), 0u);
}

void a_pick_stays_unsaved_until_taken() {
    MachineChoice choice;
    choice.pick(1, 0, 0);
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
    choice.pick(7, 9, 5);
    CHECK(choice.chosen() == Hardware{});
    choice.pick(1, 0, 0, 0);
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                    JoystickChoice::Off}));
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
    choice.pick(0, 3, 1);
    choice.set_saved({CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal});
    CHECK(choice.chosen() ==
          (Hardware{CpuChoice::Auto, ChipsetChoice::Hombre, FloppyChoice::Turbo}));
}

void a_carried_choice_keeps_whether_it_was_saved() {
    MachineChoice unsaved;
    unsaved.carry({CpuChoice::M68000, ChipsetChoice::Hombre, FloppyChoice::Normal}, true);
    CHECK(unsaved.chosen() ==
          (Hardware{CpuChoice::M68000, ChipsetChoice::Hombre, FloppyChoice::Normal}));
    CHECK(!unsaved.picked());
    CHECK(unsaved.unsaved());
    MachineChoice saved;
    saved.carry({CpuChoice::M68020, ChipsetChoice::Ocs, FloppyChoice::Turbo,
                 JoystickChoice::Off},
                false);
    Hardware owned;
    CHECK(saved.owned(owned));
    CHECK(owned.joystick == JoystickChoice::Off);
    CHECK(!saved.unsaved());
}

void the_running_session_and_the_failures_are_told() {
    MachineChoice choice;
    choice.set_running(CpuChoice::M68020, true, ChipsetChoice::Ecs, FloppyChoice::Normal);
    MachineChoice::Running running;
    CHECK(choice.running(running));
    CHECK(running.cpu == CpuChoice::M68020);
    CHECK(running.automatic);
    CHECK(running.chipset == ChipsetChoice::Ecs);
    CHECK(running.floppy == FloppyChoice::Normal);
    choice.count_failure();
    choice.count_failure();
    CHECK_EQ(choice.failures(), 2u);
}

void the_choices_name_the_machine() {
    CHECK(resolve_cpu(CpuChoice::Auto, true) == CpuChoice::M68000);
    CHECK(resolve_cpu(CpuChoice::Auto, false) == CpuChoice::M68020);
    CHECK(resolve_cpu(CpuChoice::M68000, false) == CpuChoice::M68000);
    CHECK(resolve_cpu(CpuChoice::M68020, true) == CpuChoice::M68020);
    CHECK(hardware_chipset(ChipsetChoice::Ocs) == Chipset::Ocs);
    CHECK(hardware_chipset(ChipsetChoice::Ecs) == Chipset::Ecs);
    CHECK(hardware_chipset(ChipsetChoice::Aga) == Chipset::Aga);
    CHECK(hardware_chipset(ChipsetChoice::Hombre) == Chipset::Aga);
    CHECK(chip_limit_of(ChipsetChoice::Ocs) == display_modes::ChipLimit::Ocs);
    CHECK(chip_limit_of(ChipsetChoice::Ecs) == display_modes::ChipLimit::Ecs);
    CHECK(chip_limit_of(ChipsetChoice::Aga) == display_modes::ChipLimit::Aa);
    CHECK(chip_limit_of(ChipsetChoice::Hombre) == display_modes::ChipLimit::Aa);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Ocs))), 0u);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Ecs))), 3u);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(hardware_chipset(ChipsetChoice::Hombre))), 0xFu);
}

void describe_fills_the_snapshot() {
    MachineChoice choice;
    choice.pick(2, 0, 0, 0);
    choice.set_running(CpuChoice::M68000, false, ChipsetChoice::Ecs, FloppyChoice::Turbo);
    choice.count_failure();
    static MonitorSnapshot snapshot{};
    describe(choice, snapshot);
    CHECK_EQ(static_cast<u32>(snapshot.cpu_choice), 2u);
    CHECK_EQ(static_cast<u32>(snapshot.chipset_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.floppy_choice), 0u);
    CHECK_EQ(static_cast<u32>(snapshot.joystick_choice), 0u);
    CHECK(snapshot.hardware_started);
    CHECK_EQ(static_cast<u32>(snapshot.running_cpu), 1u);
    CHECK(!snapshot.running_auto);
    CHECK_EQ(static_cast<u32>(snapshot.running_chipset), 1u);
    CHECK_EQ(static_cast<u32>(snapshot.running_floppy), 1u);
    CHECK_EQ(snapshot.hardware_failures, 1u);
}

}

int main() {
    a_new_choice_is_auto_ecs_and_turbo();
    a_pick_stays_unsaved_until_taken();
    a_saved_choice_does_not_replace_a_pick();
    a_carried_choice_keeps_whether_it_was_saved();
    the_running_session_and_the_failures_are_told();
    the_choices_name_the_machine();
    describe_fills_the_snapshot();
    return check::finish("test_machine_choice");
}
