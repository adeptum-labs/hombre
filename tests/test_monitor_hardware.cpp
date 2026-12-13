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
#include "monitor_snapshot.hpp"
#include "monitor_ui.hpp"

#include <array>
#include <string>

using namespace hombre;

namespace {

constexpr u8 kUsageC = 0x06;
constexpr u8 kUsageP = 0x13;
constexpr u8 kUsageFour = 0x21;
constexpr u8 kUsageEscape = 0x29;
constexpr u8 kUsageRight = 0x4F;
constexpr u8 kUsageLeft = 0x50;
constexpr u8 kUsageDown = 0x51;
constexpr u8 kUsageUp = 0x52;
constexpr u8 kShift = 0x02;

std::array<u8, 8> report(u8 usage, u8 modifiers = 0) {
    std::array<u8, 8> bytes{};
    bytes[0] = modifiers;
    bytes[2] = usage;
    return bytes;
}

MonitorRequest press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage,
                     u8 modifiers = 0) {
    const std::array<u8, 8> down = report(usage, modifiers);
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

struct Rig {
    MonitorSnapshot snapshot{};
    MonitorView view;
    MonitorUi ui;

    Rig() {
        ui.reset();
        snapshot.task_cores = 4;
    }
    void layout() { ui.layout(snapshot, view); }
    void open_hardware() {
        CHECK(press(ui, snapshot, kUsageFour).op == MonitorOp::None);
        layout();
    }
};

MonitorRequest click(Rig& rig, MonitorAction action, u32 index = 0) {
    rig.layout();
    const MonitorPart* part = rig.view.find(action, index);
    CHECK(part != nullptr);
    if (part == nullptr) {
        return MonitorRequest{};
    }
    const i32 x = (part->box.x0 + part->box.x1) / 2;
    const i32 y = (part->box.y0 + part->box.y1) / 2;
    const MonitorRequest pressed =
        rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    const MonitorRequest released =
        rig.ui.mouse(MonitorMouse{x, y, 0, 0, 1}, rig.snapshot, rig.view);
    return pressed.op != MonitorOp::None ? pressed : released;
}

bool shows(const MonitorView& view, const char* text) {
    for (u32 i = 0; i < view.count; ++i) {
        if (std::string(view.parts[i].text) == text) {
            return true;
        }
    }
    return false;
}

void check_request(const MonitorRequest& request, u32 cpu, u32 chipset) {
    CHECK(request.op == MonitorOp::SetHardware);
    CHECK_EQ(static_cast<u32>(request.cpu), cpu);
    CHECK_EQ(static_cast<u32>(request.chipset), chipset);
}

void four_opens_the_hardware_tab() {
    Rig rig;
    rig.open_hardware();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Hardware);
    const Rect boxes[4] = {{259, 12, 382, 24}, {383, 12, 466, 24}, {467, 12, 542, 24},
                           {543, 12, 626, 24}};
    const char* texts[4] = {"System Monitor", "Settings", "Network", "Hardware"};
    for (u32 i = 0; i < 4; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::Tab, i);
        CHECK(part != nullptr);
        if (part == nullptr) {
            continue;
        }
        CHECK_EQ(part->box.x0, boxes[i].x0);
        CHECK_EQ(part->box.x1, boxes[i].x1);
        CHECK(std::string(part->text) == texts[i]);
        CHECK_EQ(part->selected, i == 3);
    }
    CHECK(rig.view.find(MonitorAction::Tab, 4) == nullptr);
}

void the_tab_shows_the_choices() {
    Rig rig;
    rig.open_hardware();
    const char* cpus[3] = {"Auto", "68000", "68020"};
    const i32 lefts[4] = {26, 126, 226, 326};
    for (u32 i = 0; i < 3; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::HardwareCpu, i);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK(std::string(part->text) == cpus[i]);
            CHECK_EQ(part->box.x0, lefts[i]);
            CHECK_EQ(part->box.y0, 51);
            CHECK_EQ(part->box.x1, lefts[i] + 93);
            CHECK_EQ(part->box.y1, 68);
            CHECK_EQ(part->selected, i == 0);
            CHECK(!part->disabled);
        }
    }
    const char* chipsets[4] = {"OCS", "ECS", "AGA", "Hombre"};
    for (u32 i = 0; i < 4; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::HardwareChipset, i);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK(std::string(part->text) == chipsets[i]);
            CHECK_EQ(part->box.x0, lefts[i]);
            CHECK_EQ(part->box.y0, 124);
            CHECK_EQ(part->box.y1, 141);
            CHECK_EQ(part->selected, i == 1);
            CHECK(!part->disabled);
        }
    }
    CHECK(shows(rig.view, "Takes effect with the next disk started, or after a reboot."));
    CHECK(shows(rig.view, "Next start: Auto, ECS"));
    CHECK(shows(rig.view,
                "Amiga display modes keep to what these chips show; HOMBRE modes do not."));
    rig.snapshot.hardware_started = true;
    rig.snapshot.running_cpu = 2;
    rig.snapshot.running_auto = true;
    rig.snapshot.running_chipset = 1;
    rig.snapshot.chipset_choice = 3;
    rig.layout();
    CHECK(shows(rig.view, "Takes effect after a reboot: R on the System Monitor tab restarts."));
    CHECK(shows(rig.view, "Running now: 68020 (Auto), ECS"));
    CHECK(shows(rig.view, "Next start: Auto, Hombre"));
    CHECK(shows(rig.view,
                "Amiga modes reach 256 colours; AGA's new registers are not emulated yet."));
    CHECK(!shows(rig.view,
                 "Not saved: ENVARC: is not available. A restart with R still keeps it."));
    rig.snapshot.hardware_failures = 1;
    rig.layout();
    CHECK(shows(rig.view, "Not saved: ENVARC: is not available. A restart with R still keeps it."));
}

void a_click_picks_a_choice() {
    Rig rig;
    rig.open_hardware();
    check_request(click(rig, MonitorAction::HardwareCpu, 1), 1, 1);
    check_request(click(rig, MonitorAction::HardwareChipset, 0), 0, 0);
    CHECK(click(rig, MonitorAction::HardwareCpu, 0).op == MonitorOp::None);
    CHECK(click(rig, MonitorAction::HardwareChipset, 1).op == MonitorOp::None);
}

void keys_step_the_choices() {
    Rig rig;
    rig.open_hardware();
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageLeft), 2, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageDown), 0, 2);
    check_request(press(rig.ui, rig.snapshot, kUsageUp), 0, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageP), 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageP, kShift), 2, 1);
    // c steps the chip set here, though four processors run tasks.
    check_request(press(rig.ui, rig.snapshot, kUsageC), 0, 2);
    check_request(press(rig.ui, rig.snapshot, kUsageC, kShift), 0, 0);
    rig.snapshot.cpu_choice = 2;
    rig.snapshot.chipset_choice = 3;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 0, 3);
    check_request(press(rig.ui, rig.snapshot, kUsageDown), 2, 0);
    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

}

int main() {
    four_opens_the_hardware_tab();
    the_tab_shows_the_choices();
    a_click_picks_a_choice();
    keys_step_the_choices();
    return check::finish("test_monitor_hardware");
}
