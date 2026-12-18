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
constexpr u8 kUsageF = 0x09;
constexpr u8 kUsageJ = 0x0D;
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

bool shows_text_part(const MonitorView& view, const char* text, const Rect& box, bool right) {
    for (u32 i = 0; i < view.count; ++i) {
        const MonitorPart& part = view.parts[i];
        if (part.kind == MonitorPartKind::Text && std::string(part.text) == text &&
            part.box.x0 == box.x0 && part.box.y0 == box.y0 && part.box.x1 == box.x1 &&
            part.box.y1 == box.y1 && !part.warning && (part.align != 0) == right) {
            return true;
        }
    }
    return false;
}

// A snapshot that has not chosen a floppy speed has turbo, and one that has
// not chosen a joystick choice has it on.
void check_request(const MonitorRequest& request, u32 cpu, u32 chipset, u32 floppy = 1,
                   u32 joystick = 1) {
    CHECK(request.op == MonitorOp::SetHardware);
    CHECK_EQ(static_cast<u32>(request.cpu), cpu);
    CHECK_EQ(static_cast<u32>(request.chipset), chipset);
    CHECK_EQ(static_cast<u32>(request.floppy), floppy);
    CHECK_EQ(static_cast<u32>(request.joystick), joystick);
}

void four_opens_the_hardware_tab() {
    Rig rig;
    rig.open_hardware();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Hardware);
    const Rect boxes[5] = {{199, 12, 321, 24}, {322, 12, 405, 24}, {406, 12, 481, 24},
                           {482, 12, 565, 24}, {566, 12, 626, 24}};
    const char* texts[5] = {"System Monitor", "Settings", "Network", "Hardware", "Disks"};
    for (u32 i = 0; i < 5; ++i) {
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
    CHECK(rig.view.find(MonitorAction::Tab, 5) == nullptr);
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
    const char* speeds[2] = {"Normal", "Turbo"};
    for (u32 i = 0; i < 2; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::HardwareFloppy, i);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK(std::string(part->text) == speeds[i]);
            CHECK_EQ(part->box.x0, lefts[i]);
            CHECK_EQ(part->box.y0, 219);
            CHECK_EQ(part->box.x1, lefts[i] + 93);
            CHECK_EQ(part->box.y1, 236);
            CHECK_EQ(part->selected, i == 1);
            CHECK(!part->disabled);
        }
    }
    CHECK(rig.view.find(MonitorAction::HardwareFloppy, 2) == nullptr);
    CHECK(rig.view.find(MonitorAction::HardwareJoystick, 2) == nullptr);
    CHECK(shows_text_part(rig.view, "The floppy drives turn a disk several times",
                          Rect{232, 218, 613, 227}, false));
    CHECK(shows_text_part(rig.view, "faster: loaders finish sooner.", Rect{232, 228, 613, 237},
                          false));
    CHECK(!shows(rig.view,
                 "The floppy drives turn a disk several times faster: loaders finish sooner."));
    CHECK(shows(rig.view, "Takes effect with the next disk started, or after a reboot."));
    CHECK(shows(rig.view, "Next start: Auto, ECS, Turbo"));
    CHECK(shows(rig.view,
                "Amiga display modes keep to what these chips show; HOMBRE modes do not."));
    rig.snapshot.hardware_started = true;
    rig.snapshot.running_cpu = 2;
    rig.snapshot.running_auto = true;
    rig.snapshot.running_chipset = 1;
    rig.snapshot.running_floppy = 0;
    rig.snapshot.chipset_choice = 3;
    rig.snapshot.floppy_choice = 0;
    rig.layout();
    CHECK(shows(rig.view, "Takes effect after a reboot: R on the System Monitor tab restarts."));
    CHECK(shows(rig.view, "Running now: 68020 (Auto), ECS, Normal"));
    CHECK(shows(rig.view, "Next start: Auto, Hombre, Normal"));
    CHECK(!shows(rig.view, "The floppy drives turn a disk as fast as a real drive does."));
    CHECK(shows_text_part(rig.view, "The floppy drives turn a disk as fast as a",
                          Rect{232, 218, 613, 227}, false));
    CHECK(shows_text_part(rig.view, "real drive does.", Rect{232, 228, 613, 237}, false));
    CHECK(shows(rig.view,
                "AGA registers, 256 colours, 8 bitplanes, HAM8, wide sprites are emulated."));
}

const MonitorPart* find_text(const MonitorView& view, const char* text) {
    for (u32 i = 0; i < view.count; ++i) {
        if (std::string(view.parts[i].text) == text) {
            return &view.parts[i];
        }
    }
    return nullptr;
}

void the_save_status_line_has_its_three_texts() {
    Rig rig;
    rig.open_hardware();
    CHECK(shows(rig.view, "Settings last until the machine is switched off."));
    CHECK(!shows(rig.view, "Settings are kept on the boot medium."));

    rig.snapshot.network.saved_on_boot_volume = true;
    rig.layout();
    CHECK(shows(rig.view, "Settings are kept on the boot medium."));
    CHECK(!shows(rig.view, "Settings last until the machine is switched off."));

    rig.snapshot.network.saved_on_boot_volume = false;
    rig.snapshot.network.save_failures = 1;
    rig.layout();
    const MonitorPart* failed =
        find_text(rig.view, "Saving the settings on the boot medium failed.");
    CHECK(failed != nullptr);
    if (failed != nullptr) {
        CHECK(failed->warning);
        CHECK(failed->kind == MonitorPartKind::Text);
    }
    CHECK(!shows(rig.view, "Settings last until the machine is switched off."));
}

void the_joystick_choice_has_its_group_and_tags() {
    Rig rig;
    rig.open_hardware();
    CHECK(shows(rig.view, "KEYBOARD JOYSTICK"));
    const i32 tag_rows[3] = {34, 107, 202};
    for (const i32 row : tag_rows) {
        CHECK(shows_text_part(rig.view, "At the next start", Rect{326, row, 613, row + 9}, true));
    }
    CHECK(shows_text_part(rig.view, "At once", Rect{326, 294, 613, 303}, true));

    const char* labels[2] = {"On", "Off"};
    const u32 codes[2] = {1, 0};
    const i32 lefts[2] = {26, 126};
    for (u32 slot = 0; slot < 2; ++slot) {
        const MonitorPart* part = rig.view.find(MonitorAction::HardwareJoystick, codes[slot]);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK(std::string(part->text) == labels[slot]);
            CHECK_EQ(part->box.x0, lefts[slot]);
            CHECK_EQ(part->box.y0, 311);
            CHECK_EQ(part->box.x1, lefts[slot] + 93);
            CHECK_EQ(part->box.y1, 328);
            CHECK_EQ(part->selected, codes[slot] == 1);
            CHECK(!part->disabled);
        }
    }
    CHECK(shows_text_part(rig.view, "The cursor keys, Space and Right Ctrl are the",
                          Rect{232, 310, 613, 319}, false));
    CHECK(shows_text_part(rig.view, "joystick in port 2 once a program reads it.",
                          Rect{232, 320, 613, 329}, false));
    CHECK(shows(rig.view, "Pick with the mouse, the arrow keys, or p, P, c, C, f, j. Esc goes back."));

    rig.snapshot.joystick_choice = 0;
    rig.layout();
    const MonitorPart* on = rig.view.find(MonitorAction::HardwareJoystick, 1);
    const MonitorPart* off = rig.view.find(MonitorAction::HardwareJoystick, 0);
    CHECK(on != nullptr && off != nullptr);
    if (on != nullptr && off != nullptr) {
        CHECK(!on->selected);
        CHECK(off->selected);
    }
    CHECK(shows_text_part(rig.view, "The cursor keys, Space and Right Ctrl are only",
                          Rect{232, 310, 613, 319}, false));
    CHECK(shows_text_part(rig.view, "keys of the keyboard.", Rect{232, 320, 613, 329}, false));
    CHECK(shows(rig.view, "Next start: Auto, ECS, Turbo"));
    CHECK(!shows(rig.view, "Next start: Auto, ECS, Turbo, Off"));
}

void a_click_picks_a_choice() {
    Rig rig;
    rig.open_hardware();
    check_request(click(rig, MonitorAction::HardwareCpu, 1), 1, 1);
    check_request(click(rig, MonitorAction::HardwareChipset, 0), 0, 0);
    CHECK(click(rig, MonitorAction::HardwareCpu, 0).op == MonitorOp::None);
    CHECK(click(rig, MonitorAction::HardwareChipset, 1).op == MonitorOp::None);
    // The floppy speed is picked on its own, keeping the others.
    check_request(click(rig, MonitorAction::HardwareFloppy, 0), 0, 1, 0);
    CHECK(click(rig, MonitorAction::HardwareFloppy, 1).op == MonitorOp::None);
    rig.snapshot.floppy_choice = 0;
    rig.snapshot.cpu_choice = 2;
    check_request(click(rig, MonitorAction::HardwareFloppy, 1), 2, 1, 1);
    CHECK(click(rig, MonitorAction::HardwareFloppy, 0).op == MonitorOp::None);
    // The joystick is picked on its own, keeping the others.
    rig.snapshot.chipset_choice = 3;
    rig.snapshot.floppy_choice = 0;
    rig.snapshot.joystick_choice = 1;
    check_request(click(rig, MonitorAction::HardwareJoystick, 0), 2, 3, 0, 0);
    CHECK(click(rig, MonitorAction::HardwareJoystick, 1).op == MonitorOp::None);
    rig.snapshot.joystick_choice = 0;
    check_request(click(rig, MonitorAction::HardwareJoystick, 1), 2, 3, 0, 1);
    CHECK(click(rig, MonitorAction::HardwareJoystick, 0).op == MonitorOp::None);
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
    // f flips the floppy speed, shift or not, and keeps the others.
    check_request(press(rig.ui, rig.snapshot, kUsageF), 2, 3, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageF, kShift), 2, 3, 0);
    rig.snapshot.floppy_choice = 0;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 0, 3, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageF), 2, 3, 1);
    // j flips the joystick, shift or not, and keeps the others.
    check_request(press(rig.ui, rig.snapshot, kUsageJ), 2, 3, 0, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageJ, kShift), 2, 3, 0, 0);
    rig.snapshot.joystick_choice = 0;
    check_request(press(rig.ui, rig.snapshot, kUsageJ), 2, 3, 0, 1);
    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

}

int main() {
    four_opens_the_hardware_tab();
    the_tab_shows_the_choices();
    the_save_status_line_has_its_three_texts();
    the_joystick_choice_has_its_group_and_tags();
    a_click_picks_a_choice();
    keys_step_the_choices();
    return check::finish("test_monitor_hardware");
}
