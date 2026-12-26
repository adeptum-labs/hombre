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
#include "monitor/monitor_snapshot.hpp"
#include "monitor/monitor_ui.hpp"

#include <array>
#include <string>

using namespace hombre;

namespace {

constexpr u8 kUsageC = 0x06;
constexpr u8 kUsageF = 0x09;
constexpr u8 kUsageJ = 0x0D;
constexpr u8 kUsageP = 0x13;
constexpr u8 kUsageS = 0x16;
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

bool shows_part_containing(const MonitorView& view, const char* text) {
    for (u32 i = 0; i < view.count; ++i) {
        if (std::string(view.parts[i].text).find(text) != std::string::npos) {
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

const MonitorPart* find_group(const MonitorView& view, const char* title) {
    for (u32 i = 0; i < view.count; ++i) {
        const MonitorPart& part = view.parts[i];
        if (part.kind == MonitorPartKind::Group && std::string(part.text) == title) {
            return &part;
        }
    }
    return nullptr;
}

// A snapshot that has not chosen a floppy speed has turbo, and one that has
// not chosen a joystick choice has it on; the maximum speed tick is not set.
void check_request(const MonitorRequest& request, u32 cpu, u32 chipset, u32 floppy = 1,
                   u32 joystick = 1, u32 max_speed = 0) {
    CHECK(request.op == MonitorOp::SetHardware);
    CHECK_EQ(static_cast<u32>(request.cpu), cpu);
    CHECK_EQ(static_cast<u32>(request.chipset), chipset);
    CHECK_EQ(static_cast<u32>(request.floppy), floppy);
    CHECK_EQ(static_cast<u32>(request.joystick), joystick);
    CHECK_EQ(static_cast<u32>(request.max_speed), max_speed);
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
    const char* cpus[4] = {"Auto", "68000", "68020", "68040"};
    const i32 lefts[4] = {26, 126, 226, 326};
    for (u32 i = 0; i < 4; ++i) {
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
            CHECK_EQ(part->box.y0, 136);
            CHECK_EQ(part->box.y1, 153);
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
            CHECK_EQ(part->box.y0, 231);
            CHECK_EQ(part->box.x1, lefts[i] + 93);
            CHECK_EQ(part->box.y1, 248);
            CHECK_EQ(part->selected, i == 1);
            CHECK(!part->disabled);
        }
    }
    CHECK(rig.view.find(MonitorAction::HardwareFloppy, 2) == nullptr);
    CHECK(rig.view.find(MonitorAction::HardwareJoystick, 2) == nullptr);
    CHECK(shows_text_part(rig.view, "The floppy drives turn a disk several times",
                          Rect{232, 230, 613, 239}, false));
    CHECK(shows_text_part(rig.view, "faster: loaders finish sooner.", Rect{232, 240, 613, 249},
                          false));
    CHECK(!shows(rig.view,
                 "The floppy drives turn a disk several times faster: loaders finish sooner."));
    CHECK(shows(rig.view, "Takes effect with the next disk started, or after a reboot."));
    CHECK(shows(rig.view, "Next start: Auto, ECS, Turbo"));
    CHECK(shows(rig.view,
                "Amiga display modes keep to what these chips show; HOMBRE modes do not."));
    rig.snapshot.hardware_started = true;
    rig.snapshot.max_speed_live = true;
    rig.snapshot.running_cpu = 2;
    rig.snapshot.running_auto = true;
    rig.snapshot.running_chipset = 1;
    rig.snapshot.running_floppy = 0;
    rig.snapshot.chipset_choice = 3;
    rig.snapshot.floppy_choice = 0;
    rig.layout();
    CHECK(shows(rig.view,
                "Maximum speed: at once. Rest after a reboot: R on the System Monitor tab."));
    CHECK(shows(rig.view, "Running now: 68020 (Auto), ECS, Normal, A1200 speed"));
    CHECK(shows(rig.view, "Next start: Auto, Hombre, Normal"));
    CHECK(!shows(rig.view, "The floppy drives turn a disk as fast as a real drive does."));
    CHECK(shows_text_part(rig.view, "The floppy drives turn a disk as fast as a",
                          Rect{232, 230, 613, 239}, false));
    CHECK(shows_text_part(rig.view, "real drive does.", Rect{232, 240, 613, 249}, false));
    CHECK(shows(rig.view,
                "AGA registers, 256 colours, 8 bitplanes, HAM8, wide sprites are emulated."));
}

void the_groups_and_lines_sit_at_their_rows() {
    Rig rig;
    rig.open_hardware();
    const struct {
        const char* title;
        Rect box;
    } groups[] = {
        {"PROCESSOR", {18, 31, 621, 110}},
        {"CHIP SET", {18, 116, 621, 203}},
        {"FLOPPY SPEED", {18, 211, 621, 256}},
        {"KEYBOARD JOYSTICK", {18, 303, 621, 348}},
    };
    for (const auto& group : groups) {
        const MonitorPart* part = find_group(rig.view, group.title);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK_EQ(part->box.x0, group.box.x0);
            CHECK_EQ(part->box.y0, group.box.y0);
            CHECK_EQ(part->box.x1, group.box.x1);
            CHECK_EQ(part->box.y1, group.box.y1);
        }
    }
    CHECK(shows_text_part(rig.view, "Auto: boot block disks get a 68000, AmigaDOS gets a 68020.",
                          Rect{26, 96, 613, 105}, false));
    CHECK(shows_text_part(rig.view, "The Enhanced Chip Set of the A500+, A600 and A3000.",
                          Rect{26, 161, 613, 170}, false));
    CHECK(shows_text_part(rig.view,
                          "Amiga display modes keep to what these chips show; HOMBRE modes do not.",
                          Rect{26, 172, 613, 181}, false));
    CHECK(shows_text_part(rig.view, "The Workbench screen keeps its colours, as it is Hombre's own.",
                          Rect{26, 183, 613, 192}, false));
    CHECK(shows_text_part(rig.view, "The floppy drives turn a disk several times",
                          Rect{232, 230, 613, 239}, false));
    CHECK(shows_text_part(rig.view, "faster: loaders finish sooner.", Rect{232, 240, 613, 249},
                          false));
    CHECK(shows_text_part(rig.view, "Takes effect with the next disk started, or after a reboot.",
                          Rect{26, 264, 613, 273}, false));
    CHECK(shows_text_part(rig.view, "Next start: Auto, ECS, Turbo", Rect{26, 286, 613, 295},
                          false));
    CHECK(shows_text_part(rig.view, "The cursor keys, Space and Right Ctrl are the",
                          Rect{232, 322, 613, 331}, false));
    CHECK(shows_text_part(rig.view, "joystick in port 2 once a program reads it.",
                          Rect{232, 332, 613, 341}, false));
    CHECK(shows_text_part(rig.view, "Settings last until the machine is switched off.",
                          Rect{26, 356, 613, 365}, false));
    CHECK(shows_text_part(rig.view,
                          "Pick with the mouse, the arrows, or p P c C f j s. Esc goes back.",
                          Rect{26, 372, 613, 381}, false));
}

void the_maximum_speed_row_has_its_tick() {
    Rig rig;
    rig.open_hardware();
    CHECK(shows_text_part(rig.view, "Maximum speed", Rect{448, 55, 563, 64}, false));
    const char* caption[2] = {"Off: A500 (68000), A1200 (68020) or A4000 (68040) speed for programs",
                              "that take over the machine. On: no limit."};
    CHECK(shows_text_part(rig.view, caption[0], Rect{26, 72, 613, 81}, false));
    CHECK(shows_text_part(rig.view, caption[1], Rect{26, 82, 613, 91}, false));
    for (const char* line : caption) {
        const usize pixels = std::string(line).size() * 8;
        CHECK(pixels <= static_cast<usize>(613 - 26 + 1));
    }
    CHECK(!shows(rig.view, "Unticked: games at A500/A1200 speed"));
    const MonitorPart* part = rig.view.find(MonitorAction::HardwareMaxSpeed, 0);
    CHECK(part != nullptr);
    if (part != nullptr) {
        CHECK(part->kind == MonitorPartKind::Tick);
        CHECK_EQ(static_cast<u32>(part->index), 0u);
        CHECK_EQ(part->box.x0, 432);
        CHECK_EQ(part->box.y0, 54);
        CHECK_EQ(part->box.x1, 442);
        CHECK_EQ(part->box.y1, 64);
        CHECK(!part->selected);
        CHECK(!part->disabled);
        CHECK(part->text[0] == '\0');
    }
    CHECK(rig.view.find(MonitorAction::HardwareMaxSpeed, 1) == nullptr);
    u32 ticks = 0;
    for (u32 i = 0; i < rig.view.count; ++i) {
        if (rig.view.parts[i].kind == MonitorPartKind::Tick) {
            ++ticks;
        }
    }
    CHECK_EQ(ticks, 1u);

    rig.snapshot.max_speed_choice = 1;
    rig.layout();
    part = rig.view.find(MonitorAction::HardwareMaxSpeed, 0);
    CHECK(part != nullptr);
    if (part != nullptr) {
        CHECK(part->selected);
    }
    rig.snapshot.max_speed_choice = 0;
    rig.layout();
    part = rig.view.find(MonitorAction::HardwareMaxSpeed, 0);
    CHECK(part != nullptr);
    if (part != nullptr) {
        CHECK(!part->selected);
    }
}

void the_running_speed_is_shown() {
    Rig rig;
    rig.open_hardware();
    rig.snapshot.hardware_started = true;
    rig.snapshot.running_chipset = 1;
    rig.snapshot.running_floppy = 0;
    rig.snapshot.running_cpu = 1;
    rig.snapshot.running_auto = false;
    rig.snapshot.running_max_speed = false;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Running now: 68000, ECS, Normal, A500 speed",
                          Rect{26, 274, 613, 283}, false));

    rig.snapshot.running_cpu = 2;
    rig.snapshot.running_auto = true;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Running now: 68020 (Auto), ECS, Normal, A1200 speed",
                          Rect{26, 274, 613, 283}, false));

    rig.snapshot.running_max_speed = true;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Running now: 68020 (Auto), ECS, Normal, maximum speed",
                          Rect{26, 274, 613, 283}, false));

    rig.snapshot.running_cpu = 3;
    rig.snapshot.running_auto = false;
    rig.snapshot.running_max_speed = false;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Running now: 68040, ECS, Normal, A4000 speed",
                          Rect{26, 274, 613, 283}, false));

    // Without a running processor to name the line keeps its three choices.
    rig.snapshot.running_cpu = 0;
    rig.snapshot.running_auto = false;
    rig.snapshot.running_max_speed = false;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Running now: Auto, ECS, Normal",
                          Rect{26, 274, 613, 283}, false));
}

void the_processor_speed_is_shown() {
    Rig rig;
    rig.open_hardware();
    CHECK(!shows_part_containing(rig.view, "Processor speed"));
    rig.snapshot.hardware_started = true;
    rig.snapshot.running_cpu = 1;
    rig.snapshot.running_speed_tenths = 71;
    rig.layout();
    CHECK(shows_text_part(rig.view, "Processor speed: about 7.1 MHz as a 68000",
                          Rect{26, 284, 613, 293}, false));
    CHECK(shows_text_part(rig.view, "Next start: Auto, ECS, Turbo", Rect{26, 294, 613, 303},
                          false));

    rig.snapshot.running_cpu = 2;
    rig.snapshot.running_speed_tenths = 142;
    rig.layout();
    CHECK(shows(rig.view, "Processor speed: about 14.2 MHz as a 68020"));

    rig.snapshot.running_cpu = 1;
    rig.snapshot.running_speed_tenths = 7094;
    rig.layout();
    CHECK(shows(rig.view, "Processor speed: about 709 MHz as a 68000"));

    rig.snapshot.running_speed_tenths = 0;
    rig.layout();
    CHECK(shows(rig.view, "Processor speed: idle"));

    rig.snapshot.running_speed_tenths = 71;
    rig.snapshot.running_cpu = 0;
    rig.layout();
    CHECK(shows(rig.view, "Processor speed: about 7.1 MHz"));
    CHECK(!shows(rig.view, "Processor speed: about 7.1 MHz as a 68000"));
    CHECK(!shows(rig.view, "Processor speed: about 7.1 MHz as a 68020"));

    rig.snapshot.hardware_started = false;
    rig.layout();
    CHECK(!shows_part_containing(rig.view, "Processor speed"));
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

void the_tags_say_what_applies_at_once() {
    Rig rig;
    rig.open_hardware();
    const i32 tag_rows[3] = {34, 119, 214};
    const char* const note[2] = {
        "Off: A500 (68000), A1200 (68020) or A4000 (68040) speed for programs",
        "that take over the machine. On: no limit."};
    const char* const live_note[2] = {
        "Off: A500 (68000), A1200 (68020) or A4000 (68040) speed for programs",
        "that take over the machine. On: no limit. Takes effect at once."};
    for (const char* text : live_note) {
        const usize pixels = std::string(text).size() * 8;
        CHECK(pixels <= static_cast<usize>(613 - 26 + 1));
    }
    const auto shows_note = [&](const auto& lines) {
        for (u32 i = 0; i < 2; ++i) {
            const i32 top = 72 + static_cast<i32>(i) * 10;
            CHECK(shows_text_part(rig.view, lines[i], Rect{26, top, 613, top + 9}, false));
        }
    };
    for (const i32 row : tag_rows) {
        CHECK(shows_text_part(rig.view, "At the next start", Rect{326, row, 613, row + 9}, true));
    }
    shows_note(note);
    CHECK(shows(rig.view, "Takes effect with the next disk started, or after a reboot."));

    rig.snapshot.hardware_started = true;
    rig.layout();
    for (const i32 row : tag_rows) {
        CHECK(shows_text_part(rig.view, "At the next start", Rect{326, row, 613, row + 9}, true));
    }
    CHECK(shows(rig.view, "Takes effect after a reboot: R on the System Monitor tab restarts."));
    CHECK(!shows_part_containing(rig.view, "Takes effect at once."));
    shows_note(note);

    rig.snapshot.max_speed_live = true;
    rig.layout();
    CHECK(shows_text_part(rig.view, "CPU: next start. Max speed: at once",
                          Rect{326, 34, 613, 43}, true));
    CHECK(!shows_text_part(rig.view, "At the next start", Rect{326, 34, 613, 43}, true));
    CHECK(shows_text_part(rig.view, "At the next start", Rect{326, 119, 613, 128}, true));
    CHECK(shows_text_part(rig.view, "At the next start", Rect{326, 214, 613, 223}, true));
    CHECK(shows(rig.view,
                "Maximum speed: at once. Rest after a reboot: R on the System Monitor tab."));
    shows_note(live_note);
}

void the_joystick_choice_has_its_group_and_tags() {
    Rig rig;
    rig.open_hardware();
    CHECK(shows(rig.view, "KEYBOARD JOYSTICK"));
    const i32 tag_rows[3] = {34, 119, 214};
    for (const i32 row : tag_rows) {
        CHECK(shows_text_part(rig.view, "At the next start", Rect{326, row, 613, row + 9}, true));
    }
    CHECK(shows_text_part(rig.view, "At once", Rect{326, 306, 613, 315}, true));

    const char* labels[2] = {"On", "Off"};
    const u32 codes[2] = {1, 0};
    const i32 lefts[2] = {26, 126};
    for (u32 slot = 0; slot < 2; ++slot) {
        const MonitorPart* part = rig.view.find(MonitorAction::HardwareJoystick, codes[slot]);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK(std::string(part->text) == labels[slot]);
            CHECK_EQ(part->box.x0, lefts[slot]);
            CHECK_EQ(part->box.y0, 323);
            CHECK_EQ(part->box.x1, lefts[slot] + 93);
            CHECK_EQ(part->box.y1, 340);
            CHECK_EQ(part->selected, codes[slot] == 1);
            CHECK(!part->disabled);
        }
    }
    CHECK(shows_text_part(rig.view, "The cursor keys, Space and Right Ctrl are the",
                          Rect{232, 322, 613, 331}, false));
    CHECK(shows_text_part(rig.view, "joystick in port 2 once a program reads it.",
                          Rect{232, 332, 613, 341}, false));
    CHECK(shows(rig.view,
                "Pick with the mouse, the arrows, or p P c C f j s. Esc goes back."));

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
                          Rect{232, 322, 613, 331}, false));
    CHECK(shows_text_part(rig.view, "keys of the keyboard.", Rect{232, 332, 613, 341}, false));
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
    check_request(press(rig.ui, rig.snapshot, kUsageLeft), 3, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageDown), 0, 2);
    check_request(press(rig.ui, rig.snapshot, kUsageUp), 0, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageP), 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageP, kShift), 3, 1);
    // c steps the chip set here, though four processors run tasks.
    check_request(press(rig.ui, rig.snapshot, kUsageC), 0, 2);
    check_request(press(rig.ui, rig.snapshot, kUsageC, kShift), 0, 0);
    rig.snapshot.cpu_choice = 2;
    rig.snapshot.chipset_choice = 3;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 3, 3);
    rig.snapshot.cpu_choice = 3;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 0, 3);
    rig.snapshot.cpu_choice = 2;
    check_request(press(rig.ui, rig.snapshot, kUsageDown), 2, 0);
    // f flips the floppy speed, shift or not, and keeps the others.
    check_request(press(rig.ui, rig.snapshot, kUsageF), 2, 3, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageF, kShift), 2, 3, 0);
    rig.snapshot.floppy_choice = 0;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 3, 3, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageF), 2, 3, 1);
    // j flips the joystick, shift or not, and keeps the others.
    check_request(press(rig.ui, rig.snapshot, kUsageJ), 2, 3, 0, 0);
    check_request(press(rig.ui, rig.snapshot, kUsageJ, kShift), 2, 3, 0, 0);
    rig.snapshot.joystick_choice = 0;
    check_request(press(rig.ui, rig.snapshot, kUsageJ), 2, 3, 0, 1);
    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

void a_click_on_a_tick_flips_it() {
    Rig rig;
    rig.open_hardware();
    rig.snapshot.cpu_choice = 2;
    rig.snapshot.chipset_choice = 3;
    rig.snapshot.floppy_choice = 0;
    rig.snapshot.joystick_choice = 0;
    rig.snapshot.max_speed_choice = 1;
    check_request(click(rig, MonitorAction::HardwareMaxSpeed, 0), 2, 3, 0, 0, 0);
    rig.snapshot.max_speed_choice = 0;
    check_request(click(rig, MonitorAction::HardwareMaxSpeed, 0), 2, 3, 0, 0, 1);
    // The choice buttons keep the tick.
    rig.snapshot.cpu_choice = 0;
    rig.snapshot.max_speed_choice = 1;
    check_request(click(rig, MonitorAction::HardwareCpu, 1), 1, 3, 0, 0, 1);
    check_request(click(rig, MonitorAction::HardwareChipset, 0), 0, 0, 0, 0, 1);
    check_request(click(rig, MonitorAction::HardwareFloppy, 1), 0, 3, 1, 0, 1);
    check_request(click(rig, MonitorAction::HardwareJoystick, 1), 0, 3, 0, 1, 1);
}

void s_flips_the_tick_and_S_does_not() {
    Rig rig;
    rig.open_hardware();
    check_request(press(rig.ui, rig.snapshot, kUsageS), 0, 1, 1, 1, 1);
    CHECK(press(rig.ui, rig.snapshot, kUsageS, kShift).op == MonitorOp::None);
    rig.snapshot.cpu_choice = 2;
    rig.snapshot.chipset_choice = 3;
    rig.snapshot.floppy_choice = 0;
    rig.snapshot.joystick_choice = 0;
    rig.snapshot.max_speed_choice = 1;
    check_request(press(rig.ui, rig.snapshot, kUsageS), 2, 3, 0, 0, 0);
    CHECK(press(rig.ui, rig.snapshot, kUsageS, kShift).op == MonitorOp::None);
}

void other_keys_keep_the_tick() {
    Rig rig;
    rig.open_hardware();
    rig.snapshot.cpu_choice = 0;
    rig.snapshot.chipset_choice = 1;
    rig.snapshot.floppy_choice = 1;
    rig.snapshot.joystick_choice = 1;
    rig.snapshot.max_speed_choice = 1;
    check_request(press(rig.ui, rig.snapshot, kUsageRight), 1, 1, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageLeft), 3, 1, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageDown), 0, 2, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageUp), 0, 0, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageP), 1, 1, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageP, kShift), 3, 1, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageC), 0, 2, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageC, kShift), 0, 0, 1, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageF), 0, 1, 0, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageF, kShift), 0, 1, 0, 1, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageJ), 0, 1, 1, 0, 1);
    check_request(press(rig.ui, rig.snapshot, kUsageJ, kShift), 0, 1, 1, 0, 1);
}

}

int main() {
    four_opens_the_hardware_tab();
    the_tab_shows_the_choices();
    the_groups_and_lines_sit_at_their_rows();
    the_maximum_speed_row_has_its_tick();
    the_running_speed_is_shown();
    the_processor_speed_is_shown();
    the_save_status_line_has_its_three_texts();
    the_tags_say_what_applies_at_once();
    the_joystick_choice_has_its_group_and_tags();
    a_click_picks_a_choice();
    keys_step_the_choices();
    a_click_on_a_tick_flips_it();
    s_flips_the_tick_and_S_does_not();
    other_keys_keep_the_tick();
    return check::finish("test_monitor_hardware");
}
