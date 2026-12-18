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

constexpr u8 kUsageE = 0x08;
constexpr u8 kUsageFive = 0x22;
constexpr u8 kUsageEnter = 0x28;
constexpr u8 kUsageEscape = 0x29;
constexpr u8 kUsageInsert = 0x49;
constexpr u8 kUsageHome = 0x4A;
constexpr u8 kUsageEnd = 0x4D;
constexpr u8 kUsageDown = 0x51;
constexpr u8 kUsageUp = 0x52;

MonitorRequest press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage) {
    std::array<u8, 8> down{};
    down[2] = usage;
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

struct Rig {
    MonitorSnapshot snapshot{};
    MonitorView view;
    MonitorUi ui;
    u64 now_us = 1000000;

    Rig() {
        ui.reset();
        snapshot.task_cores = 1;
        snapshot.drives[0].inserted = true;
        copy("Workbench", snapshot.drives[0].volume);
        snapshot.drives[2].inserted = true;
        copy("Data", snapshot.drives[2].volume);
    }
    static void copy(const char* text, char (&out)[32]) {
        u32 i = 0;
        for (; text[i] != '\0'; ++i) {
            out[i] = text[i];
        }
        out[i] = '\0';
    }
    void layout() { ui.layout(snapshot, view); }
    MonitorRequest key(u8 usage) {
        const MonitorRequest request = press(ui, snapshot, usage);
        layout();
        return request;
    }
    void open_disks() {
        CHECK(key(kUsageFive).op == MonitorOp::None);
        CHECK(ui.tab() == MonitorUi::Tab::Disks);
    }
    const MonitorPart* row(u32 index) const {
        return view.find(MonitorAction::SelectDisk, index);
    }
    MonitorRequest click_at(i32 x, i32 y) {
        const MonitorRequest pressed =
            ui.mouse(MonitorMouse{x, y, 1, 0, now_us}, snapshot, view);
        const MonitorRequest released =
            ui.mouse(MonitorMouse{x, y, 0, 0, now_us + 1}, snapshot, view);
        now_us += 100000;
        layout();
        return pressed.op != MonitorOp::None ? pressed : released;
    }
    MonitorRequest click_row(u32 index) {
        layout();
        const MonitorPart* part = row(index);
        CHECK(part != nullptr);
        if (part == nullptr) {
            return MonitorRequest{};
        }
        return click_at((part->box.x0 + part->box.x1) / 2, (part->box.y0 + part->box.y1) / 2);
    }
};

void five_opens_the_disks_tab_and_lists_the_drives() {
    Rig rig;
    rig.layout();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    rig.open_disks();
    CHECK_EQ(kMonitorTabCount, 5u);
    const MonitorPart* tab = rig.view.find(MonitorAction::Tab, 4);
    CHECK(tab != nullptr);
    if (tab != nullptr) {
        CHECK(std::string(tab->text) == "Disks");
        CHECK(tab->selected);
        CHECK_EQ(tab->box.x0, 566);
        CHECK_EQ(tab->box.x1, 626);
    }
    for (u32 i = 0; i < 4; ++i) {
        const MonitorPart* part = rig.row(i);
        CHECK(part != nullptr);
        CHECK(rig.view.find(MonitorAction::Tab, i)->selected == false);
    }
    CHECK(std::string(rig.row(0)->text) == "DF0:  Workbench");
    CHECK(std::string(rig.row(1)->text) == "DF1:  (empty)");
    CHECK(std::string(rig.row(2)->text) == "DF2:  Data");
    CHECK(std::string(rig.row(3)->text) == "DF3:  (empty)");
    CHECK(rig.row(0)->selected && !rig.row(1)->selected);
    CHECK(rig.row(4) == nullptr);
}

void the_title_tabs_do_not_overlap() {
    Rig rig;
    rig.open_disks();
    i32 previous = 0;
    for (u32 i = 0; i < 5; ++i) {
        const MonitorPart* tab = rig.view.find(MonitorAction::Tab, i);
        CHECK(tab != nullptr);
        if (tab == nullptr) {
            continue;
        }
        CHECK(tab->box.x0 > previous);
        CHECK(tab->box.x1 >= tab->box.x0);
        previous = tab->box.x1;
    }
}

void keys_move_the_selection() {
    Rig rig;
    rig.open_disks();
    rig.key(kUsageDown);
    CHECK(rig.row(1)->selected);
    rig.key(kUsageDown);
    rig.key(kUsageDown);
    rig.key(kUsageDown);
    CHECK(rig.row(3)->selected);
    rig.key(kUsageUp);
    CHECK(rig.row(2)->selected);
    rig.key(kUsageHome);
    CHECK(rig.row(0)->selected);
    rig.key(kUsageEnd);
    CHECK(rig.row(3)->selected);
}

void enter_and_insert_open_the_floppy_browser() {
    Rig rig;
    rig.open_disks();
    rig.key(kUsageDown);
    const MonitorRequest request = rig.key(kUsageEnter);
    CHECK(request.op == MonitorOp::ListDirectory);
    CHECK_EQ(request.drive, 1u);
    CHECK(std::string(request.path).empty());
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    // Cancelling the browser returns to the Disks tab.
    const MonitorPart* cancel = rig.view.find(MonitorAction::Cancel);
    CHECK(cancel != nullptr);
    if (cancel != nullptr) {
        rig.click_at((cancel->box.x0 + cancel->box.x1) / 2, (cancel->box.y0 + cancel->box.y1) / 2);
    }
    CHECK(rig.ui.tab() == MonitorUi::Tab::Disks);
    CHECK(rig.row(1)->selected);
    const MonitorRequest again = rig.key(kUsageInsert);
    CHECK(again.op == MonitorOp::ListDirectory);
    CHECK_EQ(again.drive, 1u);
}

void a_file_picked_in_the_browser_comes_back_to_the_tab() {
    Rig rig;
    rig.open_disks();
    rig.key(kUsageDown);
    CHECK(rig.key(kUsageEnter).op == MonitorOp::ListDirectory);
    rig.snapshot.listing.count = 1;
    Rig::copy("disk.adf", rig.snapshot.listing.entries[0].name);
    rig.layout();
    const MonitorRequest picked = rig.key(kUsageEnter);
    CHECK(picked.op == MonitorOp::Insert);
    CHECK_EQ(picked.drive, 1u);
    CHECK(std::string(picked.path) == "disk.adf");
    CHECK(rig.ui.tab() == MonitorUi::Tab::Disks);
}

void e_ejects_a_disk_and_asks_before_df0() {
    Rig rig;
    rig.open_disks();
    CHECK(rig.key(kUsageE).op == MonitorOp::None);
    // DF0 asks first: the dialog is on the tab, and Y answers it.
    CHECK(rig.view.find(MonitorAction::Confirm) != nullptr);
    std::array<u8, 8> y{};
    y[2] = 0x1C;
    const MonitorRequest eject = rig.ui.key_report(y.data(), rig.snapshot);
    CHECK(eject.op == MonitorOp::Eject);
    CHECK_EQ(eject.drive, 0u);
    rig.key(kUsageDown);
    rig.key(kUsageE);
    CHECK(rig.view.find(MonitorAction::Confirm) == nullptr);
    rig.key(kUsageDown);
    const MonitorRequest direct = rig.key(kUsageE);
    CHECK(direct.op == MonitorOp::Eject);
    CHECK_EQ(direct.drive, 2u);
}

void a_click_selects_and_a_double_click_opens() {
    Rig rig;
    rig.open_disks();
    CHECK(rig.click_row(2).op == MonitorOp::None);
    CHECK(rig.row(2)->selected);
    const MonitorRequest open = rig.click_row(2);
    CHECK(open.op == MonitorOp::ListDirectory);
    CHECK_EQ(open.drive, 2u);
}

void escape_leaves_and_the_tab_button_returns() {
    Rig rig;
    rig.open_disks();
    rig.key(kUsageEscape);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    rig.layout();
    const MonitorPart* tab = rig.view.find(MonitorAction::Tab, 4);
    CHECK(tab != nullptr);
    if (tab != nullptr) {
        rig.click_at((tab->box.x0 + tab->box.x1) / 2, (tab->box.y0 + tab->box.y1) / 2);
    }
    CHECK(rig.ui.tab() == MonitorUi::Tab::Disks);
}

void the_status_line_shows_the_published_status() {
    Rig rig;
    rig.open_disks();
    const char text[] = "insert: no such file";
    for (u32 i = 0; i < sizeof text; ++i) {
        rig.snapshot.status[i] = text[i];
    }
    rig.layout();
    bool shown = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        shown = shown || std::string(rig.view.parts[i].text) == "insert: no such file";
    }
    CHECK(shown);
}

}

int main() {
    five_opens_the_disks_tab_and_lists_the_drives();
    the_title_tabs_do_not_overlap();
    keys_move_the_selection();
    enter_and_insert_open_the_floppy_browser();
    a_file_picked_in_the_browser_comes_back_to_the_tab();
    e_ejects_a_disk_and_asks_before_df0();
    a_click_selects_and_a_double_click_opens();
    escape_leaves_and_the_tab_button_returns();
    the_status_line_shows_the_published_status();
    return check::finish("test_monitor_disks");
}
