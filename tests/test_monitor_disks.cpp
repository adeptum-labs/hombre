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

constexpr u8 kUsageE = 0x08;
constexpr u8 kUsageFive = 0x22;
constexpr u8 kUsageEnter = 0x28;
constexpr u8 kUsageEscape = 0x29;
constexpr u8 kUsageInsert = 0x49;
constexpr u8 kUsageHome = 0x4A;
constexpr u8 kUsageEnd = 0x4D;
constexpr u8 kUsagePageUp = 0x4B;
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
    CHECK(rig.row(5) == nullptr && rig.row(4) != nullptr);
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
    CHECK(rig.row(3)->selected);
    rig.key(kUsageUp);
    CHECK(rig.row(2)->selected);
    rig.key(kUsageHome);
    CHECK(rig.row(0)->selected);
    rig.key(kUsageEnd);
    // With no archive mounted the last row is the one that mounts.
    CHECK(rig.row(4)->selected);
    rig.key(kUsageDown);
    CHECK(rig.row(4)->selected);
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

// Gives the snapshot the window of kernel rows that starts where the page
// asked: the monitor does it between layouts.
void archives(Rig& rig, u32 total) {
    MonitorSnapshot& snapshot = rig.snapshot;
    const u32 first = rig.ui.archive_first();
    snapshot.archive_total = total;
    snapshot.archive_first = first;
    snapshot.archive_count = 0;
    for (u32 i = 0; first + i < total && i < MonitorSnapshot::kArchiveRows; ++i) {
        MonitorArchive& archive = snapshot.archives[i];
        archive = MonitorArchive{};
        const u32 n = first + i;
        const char kind = n % 2 == 0 ? 'H' : 'Z';
        archive.device[0] = 'L';
        archive.device[1] = kind;
        archive.device[2] = static_cast<char>('0' + n % 10);
        const std::string name = "Vol" + std::to_string(n);
        const std::string source = "BOOT:ARCHIVES/LH" + std::to_string(n) + "/a.lha";
        for (u32 j = 0; j <= name.size(); ++j) {
            archive.volume[j] = name.c_str()[j];
        }
        for (u32 j = 0; j <= source.size(); ++j) {
            archive.source[j] = source.c_str()[j];
        }
        archive.files = n * 7;
        ++snapshot.archive_count;
    }
    rig.layout();
}

void archives_follow_the_drives_and_end_with_the_mount_row() {
    Rig rig;
    rig.open_disks();
    archives(rig, 0);
    CHECK(std::string(rig.row(4)->text) == "<mount an archive>");
    CHECK(rig.row(5) == nullptr);
    archives(rig, 2);
    CHECK(std::string(rig.row(4)->text) ==
          "LH0:  " + std::string("Vol0").append(16, ' ') + " " + std::string("ok").append(6, ' ') +
              "     0  BOOT:ARCHIVES/LH0/a.lha");
    CHECK(std::string(rig.row(5)->text).find("LZ1:  Vol1") == 0);
    CHECK(std::string(rig.row(5)->text).find("  7  BOOT:ARCHIVES/LH1/a.lha") != std::string::npos);
    CHECK(std::string(rig.row(6)->text) == "<mount an archive>");
    CHECK(rig.row(7) == nullptr);
    CHECK(!rig.row(4)->warning);
}

void states_other_than_ok_are_warnings() {
    Rig rig;
    rig.open_disks();
    archives(rig, 3);
    rig.snapshot.archives[0].state = MonitorArchiveState::SourceGone;
    rig.snapshot.archives[1].state = MonitorArchiveState::Waiting;
    rig.snapshot.archives[2].state = MonitorArchiveState::Damaged;
    rig.layout();
    const char* words[3] = {"gone", "waiting", "damaged"};
    for (u32 i = 0; i < 3; ++i) {
        CHECK(rig.row(4 + i)->warning);
        CHECK(std::string(rig.row(4 + i)->text).find(words[i]) != std::string::npos);
    }
}

void keys_move_through_both_groups_and_scroll_the_list() {
    Rig rig;
    rig.open_disks();
    archives(rig, 40);
    CHECK(rig.ui.archive_first() == 0);
    rig.key(kUsageEnd);
    archives(rig, 40);
    // 40 archives and the mount row: the last row is shown at the bottom.
    CHECK_EQ(rig.ui.archive_first(), 41u - MonitorSnapshot::kArchiveRows);
    CHECK(rig.row(44)->selected);
    CHECK(std::string(rig.row(44)->text) == "<mount an archive>");
    CHECK(rig.row(4 + rig.ui.archive_first() - 1) == nullptr);
    // A floppy row selected leaves the list where it was.
    rig.key(kUsageHome);
    archives(rig, 40);
    CHECK_EQ(rig.ui.archive_first(), 41u - MonitorSnapshot::kArchiveRows);
    CHECK(rig.row(0)->selected);
    for (u32 i = 0; i < 4; ++i) {
        rig.key(kUsageDown);
    }
    archives(rig, 40);
    CHECK_EQ(rig.ui.archive_first(), 0u);
    CHECK(rig.row(4)->selected);
    for (u32 i = 0; i < MonitorSnapshot::kArchiveRows; ++i) {
        rig.key(kUsageDown);
    }
    archives(rig, 40);
    CHECK_EQ(rig.ui.archive_first(), 1u);
    CHECK(rig.row(4 + MonitorSnapshot::kArchiveRows)->selected);
    rig.key(kUsagePageUp);
    archives(rig, 40);
    CHECK_EQ(rig.ui.archive_first(), 0u);
    CHECK(rig.row(4)->selected);
}

void rows_the_snapshot_has_not_reached_yet_show_dots() {
    Rig rig;
    rig.open_disks();
    archives(rig, 40);
    rig.key(kUsageEnd);
    // The window still starts at 0 until the monitor takes the next snapshot.
    rig.layout();
    CHECK(std::string(rig.row(4 + 30)->text) == "...");
}

void the_scroller_follows_a_drag_and_the_wheel() {
    Rig rig;
    rig.open_disks();
    archives(rig, 60);
    const MonitorPart* scroller = rig.view.find(MonitorAction::Scroll);
    CHECK(scroller != nullptr);
    if (scroller == nullptr) {
        return;
    }
    CHECK(scroller->knob.y0 == scroller->box.y0);
    const MonitorMouse wheel{300, 150, 0, -1, 1};
    rig.ui.mouse(wheel, rig.snapshot, rig.view);
    CHECK_EQ(rig.ui.archive_first(), 3u);
    // A click below the knob scrolls a page.
    const i32 x = (scroller->box.x0 + scroller->box.x1) / 2;
    rig.click_at(x, scroller->box.y1 - 1);
    CHECK_EQ(rig.ui.archive_first(), 3u + MonitorSnapshot::kArchiveRows);
    // Dragging the knob to the bottom reaches the end.
    archives(rig, 60);
    scroller = rig.view.find(MonitorAction::Scroll);
    const i32 knob_y = (scroller->knob.y0 + scroller->knob.y1) / 2;
    rig.ui.mouse(MonitorMouse{x, knob_y, 1, 0, 5}, rig.snapshot, rig.view);
    rig.ui.mouse(MonitorMouse{x, scroller->box.y1, 1, 0, 6}, rig.snapshot, rig.view);
    rig.ui.mouse(MonitorMouse{x, scroller->box.y1, 0, 0, 7}, rig.snapshot, rig.view);
    CHECK_EQ(rig.ui.archive_first(), 61u - MonitorSnapshot::kArchiveRows);
}

void a_click_selects_an_archive_row() {
    Rig rig;
    rig.open_disks();
    archives(rig, 2);
    CHECK(rig.click_row(5).op == MonitorOp::None);
    CHECK(rig.row(5)->selected);
}
void set_entry(Rig& rig, u32 index, const char* name, bool dir) {
    MonitorEntry& entry = rig.snapshot.listing.entries[index];
    entry = MonitorEntry{};
    Rig::copy(name, entry.name);
    entry.is_dir = dir;
}

void the_mount_row_browses_archives_and_mounts_the_pick() {
    Rig rig;
    rig.open_disks();
    archives(rig, 1);
    rig.key(kUsageEnd);
    const MonitorRequest list = rig.key(kUsageEnter);
    CHECK(list.op == MonitorOp::ListDirectory);
    CHECK_EQ(static_cast<u32>(list.filter), static_cast<u32>(MonitorFilter::Archives));
    CHECK(std::string(list.path).empty());
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    bool header = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        header = header || std::string(rig.view.parts[i].text).find("BROWSE ARCHIVES") == 0;
    }
    CHECK(header);
    // Into a drawer keeps the filter, then the file mounts.
    rig.snapshot.listing.count = 2;
    set_entry(rig, 0, "Demos", true);
    set_entry(rig, 1, "x.lha", false);
    rig.layout();
    const MonitorRequest into = rig.key(kUsageEnter);
    CHECK(into.op == MonitorOp::ListDirectory);
    CHECK(std::string(into.path) == "Demos");
    CHECK_EQ(static_cast<u32>(into.filter), static_cast<u32>(MonitorFilter::Archives));
    rig.snapshot.listing.count = 1;
    set_entry(rig, 0, "x.lha", false);
    rig.layout();
    const MonitorRequest mount = rig.key(kUsageEnter);
    CHECK(mount.op == MonitorOp::MountArchive);
    CHECK(std::string(mount.path) == "Demos/x.lha");
    CHECK(rig.ui.tab() == MonitorUi::Tab::Disks);
}

void an_archive_row_browses_too_and_a_floppy_browse_lists_images() {
    Rig rig;
    rig.open_disks();
    archives(rig, 2);
    for (u32 i = 0; i < 5; ++i) {
        rig.key(kUsageDown);
    }
    CHECK(rig.row(5)->selected);
    const MonitorRequest list = rig.key(kUsageInsert);
    CHECK(list.op == MonitorOp::ListDirectory);
    CHECK_EQ(static_cast<u32>(list.filter), static_cast<u32>(MonitorFilter::Archives));
    // Cancelling comes back; a floppy browse lists images again.
    const MonitorPart* cancel = rig.view.find(MonitorAction::Cancel);
    CHECK(cancel != nullptr);
    if (cancel != nullptr) {
        rig.click_at((cancel->box.x0 + cancel->box.x1) / 2, (cancel->box.y0 + cancel->box.y1) / 2);
    }
    CHECK(rig.ui.tab() == MonitorUi::Tab::Disks);
    rig.key(kUsageHome);
    const MonitorRequest floppy = rig.key(kUsageEnter);
    CHECK(floppy.op == MonitorOp::ListDirectory);
    CHECK_EQ(static_cast<u32>(floppy.filter), static_cast<u32>(MonitorFilter::Images));
}
void e_unmounts_an_archive_and_cancels_a_wait() {
    Rig rig;
    rig.open_disks();
    archives(rig, 2);
    for (u32 i = 0; i < 5; ++i) {
        rig.key(kUsageDown);
    }
    CHECK(rig.row(5)->selected);
    const MonitorRequest unmount = rig.key(kUsageE);
    CHECK(unmount.op == MonitorOp::UnmountArchive);
    CHECK(std::string(unmount.path) == "LZ1");
    // The row of an unmount that waits asks to cancel it.
    rig.snapshot.archives[1].state = MonitorArchiveState::Waiting;
    rig.layout();
    const MonitorRequest cancel = rig.key(kUsageE);
    CHECK(cancel.op == MonitorOp::CancelUnmount);
    CHECK(std::string(cancel.path) == "LZ1");
    // The mount row, and a row the snapshot has not reached, ask for nothing.
    rig.key(kUsageEnd);
    CHECK(rig.key(kUsageE).op == MonitorOp::None);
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
    archives_follow_the_drives_and_end_with_the_mount_row();
    states_other_than_ok_are_warnings();
    keys_move_through_both_groups_and_scroll_the_list();
    rows_the_snapshot_has_not_reached_yet_show_dots();
    the_scroller_follows_a_drag_and_the_wheel();
    a_click_selects_an_archive_row();
    e_unmounts_an_archive_and_cancels_a_wait();
    the_mount_row_browses_archives_and_mounts_the_pick();
    an_archive_row_browses_too_and_a_floppy_browse_lists_images();
    return check::finish("test_monitor_disks");
}
