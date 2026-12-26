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

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <utility>

using namespace hombre;

namespace {

constexpr u8 kEnter = 0x28;
constexpr u8 kEscape = 0x29;
constexpr u8 kBackspace = 0x2A;
constexpr u8 kTab = 0x2B;
constexpr u8 kRight = 0x4F;
constexpr u8 kLeft = 0x50;
constexpr u8 kDown = 0x51;
constexpr u8 kC = 0x06;
constexpr u8 kE = 0x08;
constexpr u8 kK = 0x0E;
constexpr u8 kN = 0x11;
constexpr u8 kR = 0x15;
constexpr u8 kS = 0x16;
constexpr u8 kY = 0x1C;
constexpr u8 kM = 0x10;
// The Swedish layout's plus and minus keys and those of the keypad.
constexpr u8 kPlus = 0x2D;
constexpr u8 kMinus = 0x38;
constexpr u8 kPadMinus = 0x56;
constexpr u8 kPadPlus = 0x57;

std::array<u8, 8> report(u8 usage) {
    std::array<u8, 8> bytes{};
    bytes[2] = usage;
    return bytes;
}

MonitorRequest press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage) {
    const std::array<u8, 8> down = report(usage);
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

// The key with left Shift held.
MonitorRequest press_shifted(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage) {
    std::array<u8, 8> down = report(usage);
    down[0] = 0x02;
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

template <usize N>
void set_text(char (&destination)[N], const char* text) {
    usize i = 0;
    for (; i + 1 < N && text[i] != '\0'; ++i) {
        destination[i] = text[i];
    }
    destination[i] = '\0';
}

std::string trimmed_text(const char* text) {
    std::string trimmed(text);
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.pop_back();
    }
    return trimmed;
}

u32 parts_with_text(const MonitorView& view, const char* text) {
    const std::string wanted = trimmed_text(text);
    u32 found = 0;
    for (u32 i = 0; i < view.count; ++i) {
        if (trimmed_text(view.parts[i].text) == wanted) {
            ++found;
        }
    }
    return found;
}

const MonitorPart* find_kind(const MonitorView& view, MonitorPartKind kind) {
    for (u32 i = 0; i < view.count; ++i) {
        if (view.parts[i].kind == kind) {
            return &view.parts[i];
        }
    }
    return nullptr;
}

u32 kinds(const MonitorView& view, MonitorPartKind kind) {
    u32 found = 0;
    for (u32 i = 0; i < view.count; ++i) {
        found += view.parts[i].kind == kind;
    }
    return found;
}

bool overlap(const Rect& a, const Rect& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

MonitorSnapshot sample_snapshot() {
    MonitorSnapshot snapshot;
    CHECK(snapshot.cpus.reserve(32));
    snapshot.uptime_us = 761000000;
    snapshot.cpu_count = 4;
    snapshot.cpus[0] = MonitorCpu{0, true, 684};
    snapshot.cpus[1] = MonitorCpu{1, false, 0};
    snapshot.cpus[2] = MonitorCpu{2, false, 0};
    snapshot.cpus[3] = MonitorCpu{3, false, 0};

    snapshot.chip_free = 12u << 20;
    snapshot.chip_total = 64u << 20;
    snapshot.fast_free = 40u << 20;
    snapshot.fast_total = 512u << 20;
    snapshot.heap_used = 3u << 20;
    snapshot.heap_size = 8u << 20;
    snapshot.physical_free = 2254857830ull;
    snapshot.physical_total = 8ull << 30;
    snapshot.code_used = 4096;
    snapshot.code_total = 65536;

    snapshot.task_count = 2;
    snapshot.tasks[0] =
        MonitorTask{0, 0x1000, "Clock", TaskState::Running, false, 0, 630, false, false, 0, 0};
    snapshot.tasks[1] = MonitorTask{1,     0x2000, "Workbench", TaskState::Waiting, false, 1, 4,
                                    false, false,  -1,          0};

    snapshot.drives[0] = MonitorDrive{true, "Workbench3.1"};
    snapshot.drives[1] = MonitorDrive{true, "Extras3.1"};

    set_text(snapshot.status, "monitor ready");
    return snapshot;
}

void main_window_shows_cpu_memory_lists_and_drives() {
    const MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK_EQ(parts_with_text(view, "System"), 1u);
    CHECK_EQ(parts_with_text(view, "System Monitor"), 1u);
    CHECK_EQ(parts_with_text(view, "up 00:12:41"), 1u);
    CHECK_EQ(parts_with_text(view, "CPU"), 1u);
    CHECK_EQ(parts_with_text(view, "MEM"), 1u);
    CHECK_EQ(parts_with_text(view, "chip 12/64 MiB   fast 40/512 MiB"), 1u);
    CHECK_EQ(parts_with_text(view, "kernel 3 MiB/8 MiB     free 2.1 GiB     code 4/64 KiB"), 1u);
    CHECK_EQ(parts_with_text(view, "TASKS                 flags state  pri  core  cpu%"), 1u);

    const MonitorPart* gauge = find_kind(view, MonitorPartKind::Gauge);
    CHECK(gauge != nullptr);
    CHECK_EQ(gauge->permille, 684u);
    CHECK_EQ(parts_with_text(view, "68%"), 1u);
    CHECK_EQ(parts_with_text(view, "off"), 3u);

    const MonitorPart* clock = view.find(MonitorAction::SelectTask, 0);
    const MonitorPart* workbench = view.find(MonitorAction::SelectTask, 1);
    CHECK(clock != nullptr);
    CHECK(workbench != nullptr);
    CHECK(clock->selected);
    CHECK(!workbench->selected);
    CHECK(trimmed_text(clock->text) == "  Clock                     run      0     0   63.0");
    CHECK(trimmed_text(workbench->text) == "  Workbench                 wait     1   (0)    0.4");
    CHECK(view.find(MonitorAction::SelectTask, 2) == nullptr);

    const MonitorPart* df0 = view.find(MonitorAction::SelectDrive, 0);
    const MonitorPart* df1 = view.find(MonitorAction::SelectDrive, 1);
    const MonitorPart* df2 = view.find(MonitorAction::SelectDrive, 2);
    const MonitorPart* df3 = view.find(MonitorAction::SelectDrive, 3);
    CHECK(df0 != nullptr);
    CHECK(df1 != nullptr);
    CHECK(df2 != nullptr);
    CHECK(df3 != nullptr);
    CHECK(df0->selected);
    CHECK(std::string(df0->text) == "DF0 Workbench3.1");
    CHECK(std::string(df1->text) == "DF1 Extras3.1");
    CHECK(std::string(df2->text) == "DF2 (empty)");
    CHECK(std::string(df3->text) == "DF3 (empty)");

    CHECK_EQ(parts_with_text(view, "monitor ready"), 1u);
}

// Past 32 processors a gauge stands for each, or for as many neighbours as it
// takes to show them all in four rows; the numbers in front say where a row
// starts.
void more_than_32_cores_share_the_gauges() {
    struct Case {
        u32 cores, gauges, off, rows, second_row;
    };
    for (const Case& c : {Case{33, 32, 1, 3, 16}, Case{64, 63, 1, 4, 16}, Case{65, 33, 0, 3, 32},
                          Case{100, 50, 0, 4, 32}, Case{300, 60, 0, 4, 80},
                          Case{65536, 64, 0, 4, 16384}}) {
        MonitorSnapshot snapshot = sample_snapshot();
        CHECK(snapshot.cpus.reserve(c.cores));
        snapshot.cpu_count = c.cores;
        snapshot.task_cores = c.cores;
        for (u32 i = 0; i < c.cores; ++i) {
            // One is off, and one is all there is to do.
            snapshot.cpus[i] = MonitorCpu{i, i != 20, i == c.cores - 1 ? 1000u : 0u};
        }
        snapshot.task_count = MonitorSnapshot::kMaxRows;
        MonitorView view;
        MonitorUi ui;
        ui.reset();
        ui.layout(snapshot, view);

        CHECK(view.count < MonitorView::kMaxParts);
        CHECK_EQ(kinds(view, MonitorPartKind::Gauge), c.gauges);
        CHECK_EQ(parts_with_text(view, "off"), c.off);
        CHECK_EQ(parts_with_text(view, "    0"), 1u);
        std::string second = std::to_string(c.second_row);
        second.insert(0, 5 - second.size(), ' ');
        CHECK_EQ(parts_with_text(view, second.c_str()), 1u);
        const MonitorPart* group = find_kind(view, MonitorPartKind::Group);
        CHECK(group != nullptr);
        u32 busy = 0;
        i32 lowest = 0;
        for (u32 i = 0; i < view.count; ++i) {
            const MonitorPart& a = view.parts[i];
            if (a.kind != MonitorPartKind::Gauge) {
                continue;
            }
            busy += a.permille != 0;
            lowest = std::max(lowest, a.box.y0);
            CHECK(a.box.x0 >= group->box.x0 + 4 && a.box.x1 <= group->box.x1 - 4);
            CHECK(a.box.y0 > group->box.y0 && a.box.y1 < group->box.y1);
            for (u32 j = 0; j < view.count; ++j) {
                const MonitorPart& b = view.parts[j];
                const Rect near{a.box.x0 - 1, a.box.y0, a.box.x1 + 1, a.box.y1};
                CHECK(i == j || b.kind == MonitorPartKind::Window ||
                      b.kind == MonitorPartKind::Group || !overlap(near, b.box));
            }
        }
        CHECK_EQ(busy, c.cores == 65536 ? 0u : 1u);
        CHECK_EQ(lowest, group->box.y0 + 16 + static_cast<i32>(c.rows - 1) * 12);
        CHECK(view.find(MonitorAction::SelectTask, 11) != nullptr);
    }
}


// The core column holds the processor that runs the task, in brackets the one
// it last ran on, and a dash for a task that never ran, each ending where the
// others do.
void core_column_says_where_each_task_runs_or_last_ran() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.task_count = 5;
    const auto task = [&](u32 slot, TaskState state, i32 core, i32 last_core, u32 permille) {
        snapshot.tasks[slot] = MonitorTask{slot, 0x1000 * (slot + 1), "t", state, false, 0,
                                           permille, false, false, core, last_core};
    };
    task(0, TaskState::Running, 2, 2, 961);
    task(1, TaskState::Waiting, -1, 31, 3);
    task(2, TaskState::Ready, -1, -1, 0);
    task(3, TaskState::Running, 31, 31, 1000);
    task(4, TaskState::Waiting, -1, 7, 0);
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    const char* rows[] = {"  t                         run      0     2   96.1",
                          "  t                         wait     0  (31)    0.3",
                          "  t                         ready    0     -    0.0",
                          "  t                         run      0    31  100.0",
                          "  t                         wait     0   (7)    0.0"};
    for (u32 i = 0; i < 5; ++i) {
        const MonitorPart* row = view.find(MonitorAction::SelectTask, i);
        CHECK(row != nullptr);
        CHECK(trimmed_text(row->text) == rows[i]);
    }
    char text[kMonitorCoreText];
    monitor_core_text(snapshot.tasks[1], text);
    CHECK(std::string(text) == "(31)");
    monitor_core_text(snapshot.tasks[2], text);
    CHECK(std::string(text) == "-");
    task(1, TaskState::Waiting, -1, 65535, 3);
    monitor_core_text(snapshot.tasks[1], text);
    CHECK(std::string(text) == "(65535)");
}

// From 1 to 32 processors each has a cell of its own: its number, a gauge and
// its load, inside the group, clear of every other part, with the task list
// below.
void every_core_count_up_to_32_shows_each_core() {
    for (u32 cores = 1; cores <= 32; ++cores) {
        MonitorSnapshot snapshot = sample_snapshot();
        snapshot.task_cores = cores;
        snapshot.cpu_count = cores;
        for (u32 i = 0; i < cores; ++i) {
            snapshot.cpus[i] = MonitorCpu{i, true, i % 2 == 0 ? 1000u : 10 * i};
        }
        snapshot.task_count = MonitorSnapshot::kMaxRows;
        for (u32 i = 0; i < MonitorSnapshot::kMaxRows; ++i) {
            snapshot.tasks[i].task_addr = 0x1000 + i * 0x100;
        }
        MonitorView view;
        MonitorUi ui;
        ui.reset();
        ui.layout(snapshot, view);

        CHECK(view.count < MonitorView::kMaxParts);
        CHECK_EQ(kinds(view, MonitorPartKind::Gauge), cores);
        const MonitorPart* group = find_kind(view, MonitorPartKind::Group);
        CHECK(group != nullptr);
        for (u32 i = 0; i < cores; ++i) {
            const std::string number = std::to_string(i);
            u32 named = 0;
            for (u32 p = 0; p < view.count; ++p) {
                const MonitorPart& part = view.parts[p];
                const std::string text(part.text);
                named += overlap(part.box, group->box) && text.find_first_not_of(' ') !=
                             std::string::npos &&
                         text.substr(text.find_first_not_of(' ')) == number;
            }
            CHECK_EQ(named, 1u);
        }
        CHECK_EQ(parts_with_text(view, "100%"), (cores + 1) / 2);
        for (u32 i = 0; i < view.count; ++i) {
            const MonitorPart& a = view.parts[i];
            if (a.kind == MonitorPartKind::Window || a.kind == MonitorPartKind::Group ||
                !overlap(a.box, group->box)) {
                continue;
            }
            CHECK(a.box.x0 >= group->box.x0 + 4 && a.box.x1 <= group->box.x1 - 4);
            CHECK(a.box.y0 > group->box.y0 && a.box.y1 < group->box.y1);
            if (a.kind == MonitorPartKind::Text) {
                CHECK(static_cast<i32>(std::string(a.text).size()) * 8 <=
                      a.box.x1 - a.box.x0 + 1);
                CHECK(a.box.y1 - a.box.y0 + 1 >= 8);
            }
            for (u32 j = 0; j < view.count; ++j) {
                const MonitorPart& b = view.parts[j];
                if (i == j || b.kind == MonitorPartKind::Window ||
                    b.kind == MonitorPartKind::Group) {
                    continue;
                }
                const Rect near{a.box.x0 - 1, a.box.y0, a.box.x1 + 1, a.box.y1};
                CHECK(!overlap(near, b.box));
            }
        }
        // Still a list to work with.
        CHECK(view.find(MonitorAction::SelectTask, 11) != nullptr);
    }
}

// The list shows as many rows as the processors leave room for, and keys keep
// the selection among them.
void the_selection_stays_in_view_below_many_cores() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.cpu_count = 32;
    for (u32 i = 0; i < 32; ++i) {
        snapshot.cpus[i] = MonitorCpu{i, true, 0};
    }
    snapshot.task_count = MonitorSnapshot::kMaxRows;
    for (u32 i = 0; i < MonitorSnapshot::kMaxRows; ++i) {
        snapshot.tasks[i].task_addr = 0x1000 + i * 0x100;
        snapshot.tasks[i].slot = i;
    }
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);
    for (u32 i = 1; i < MonitorSnapshot::kMaxRows; ++i) {
        CHECK(press(ui, snapshot, kDown).op == MonitorOp::None);
        ui.layout(snapshot, view);
        const MonitorPart* row = view.find(MonitorAction::SelectTask, i);
        CHECK(row != nullptr);
        CHECK(row->selected);
        const MonitorPart* scroller = view.find(MonitorAction::Scroll);
        CHECK(row->box.y0 >= scroller->box.y0 && row->box.y1 <= scroller->box.y1);
    }
}

// Tasks past the rows the list can hold are counted above it.
void further_tasks_are_counted_above_the_list() {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    snapshot.tasks_total = snapshot.task_count;
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "TASKS                 flags state  pri  core  cpu%"), 1u);
    snapshot.tasks_total = snapshot.task_count + 388;
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "TASKS  +388 more      flags state  pri  core  cpu%"), 1u);
}

// With several processors a button, and the C key, ask for one of them alone
// or for all again, as the line beside it says things are.
void the_core_toggle_asks_for_one_core_or_all() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.task_cores = 4;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);
    const MonitorPart* toggle = view.find(MonitorAction::Cores);
    CHECK(toggle != nullptr);
    CHECK(std::string(toggle->text) == "One core");
    CHECK_EQ(parts_with_text(view, "tasks on all cores"), 1u);

    const auto click = [&] {
        const i32 x = (toggle->box.x0 + toggle->box.x1) / 2;
        const i32 y = (toggle->box.y0 + toggle->box.y1) / 2;
        CHECK(ui.mouse(MonitorMouse{x, y, 1, 0, 0}, snapshot, view).op == MonitorOp::None);
        return ui.mouse(MonitorMouse{x, y, 0, 0, 1}, snapshot, view).op;
    };
    CHECK(click() == MonitorOp::OneCore);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::OneCore);

    snapshot.one_core = true;
    ui.layout(snapshot, view);
    toggle = view.find(MonitorAction::Cores);
    CHECK(std::string(toggle->text) == "All cores");
    CHECK_EQ(parts_with_text(view, "tasks on core 0 only"), 1u);
    CHECK(click() == MonitorOp::AllCores);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::AllCores);

    // It is there beside the list of drives, the registers and the files too.
    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::AllCores);
    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::ListDirectory);
    ui.layout(snapshot, view);
    CHECK(view.find(MonitorAction::Cores) != nullptr);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::AllCores);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::Inspect);
    ui.layout(snapshot, view);
    CHECK(view.find(MonitorAction::Cores) != nullptr);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::AllCores);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    // A question under way takes the key as a no.
    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kY).op == MonitorOp::None);
}

void one_processor_has_no_core_toggle() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.cpu_count = 1;
    snapshot.task_cores = 1;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);
    CHECK(view.find(MonitorAction::Cores) == nullptr);
    CHECK_EQ(parts_with_text(view, "tasks on all cores"), 0u);
    CHECK(press(ui, snapshot, kC).op == MonitorOp::None);
    CHECK_EQ(kinds(view, MonitorPartKind::Gauge), 1u);
    CHECK_EQ(parts_with_text(view, "68%"), 1u);
}

// Every core is named, and nothing in the processor group comes close enough
// to its neighbour to read as one word.
void cores_are_numbered_and_apart() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.cpu_count = 12;
    for (u32 i = 0; i < snapshot.cpu_count; ++i) {
        snapshot.cpus[i] = MonitorCpu{100 + i, i % 2 == 0, 1000};
    }
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK_EQ(parts_with_text(view, "100"), 1u);
    CHECK_EQ(parts_with_text(view, "111"), 1u);
    const MonitorPart* group = find_kind(view, MonitorPartKind::Group);
    CHECK(group != nullptr);
    for (u32 i = 0; i < view.count; ++i) {
        const MonitorPart& a = view.parts[i];
        if (a.box.y0 <= group->box.y0 || a.box.y1 >= group->box.y1) {
            continue;
        }
        CHECK(a.box.x0 >= group->box.x0 + 4);
        CHECK(a.box.x1 <= group->box.x1 - 4);
        const i32 width = static_cast<i32>(std::string(a.text).size()) * 8;
        CHECK(width <= a.box.x1 - a.box.x0 + 1);
        for (u32 j = 0; j < view.count; ++j) {
            const MonitorPart& b = view.parts[j];
            if (i != j && b.box.y0 == a.box.y0 && b.box.x0 >= a.box.x0) {
                CHECK(b.box.x0 > a.box.x1 + 1);
            }
        }
    }
}

void set_entries(MonitorSnapshot& snapshot, const char* path,
                 std::initializer_list<std::pair<const char*, bool>> entries) {
    set_text(snapshot.listing.path, path);
    snapshot.listing.count = 0;
    for (const auto& entry : entries) {
        MonitorEntry& out = snapshot.listing.entries[snapshot.listing.count++];
        set_text(out.name, entry.first);
        out.is_dir = entry.second;
    }
    snapshot.listing.loading = false;
    snapshot.listing.error[0] = '\0';
}

void held_keys_act_once() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.tasks[2] =
        MonitorTask{2, 0x3000, "Shell", TaskState::Ready, false, -1, 120, true, false};
    snapshot.task_count = 3;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    const std::array<u8, 8> down = report(kDown);
    CHECK(ui.key_report(down.data(), snapshot).op == MonitorOp::None);
    CHECK(ui.key_report(down.data(), snapshot).op == MonitorOp::None);

    std::array<u8, 8> enter_while_down{};
    enter_while_down[2] = kDown;
    enter_while_down[3] = kEnter;
    const MonitorRequest request = ui.key_report(enter_while_down.data(), snapshot);
    CHECK(request.op == MonitorOp::Inspect);
    CHECK_EQ(request.slot, 1u);
    CHECK_EQ(request.task_addr, 0x2000u);
}

void requests_carry_their_fields() {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorUi ui;
    ui.reset();

    MonitorRequest request = press(ui, snapshot, kEscape);
    CHECK(request.op == MonitorOp::Close);

    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::Inspect);
    CHECK_EQ(request.slot, 0u);
    CHECK_EQ(request.task_addr, 0x1000u);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kS).op == MonitorOp::None);
    request = press(ui, snapshot, kY);
    CHECK(request.op == MonitorOp::Suspend);
    CHECK_EQ(request.slot, 0u);
    CHECK_EQ(request.task_addr, 0x1000u);

    snapshot.tasks[0].suspended = true;
    request = press(ui, snapshot, kS);
    CHECK(request.op == MonitorOp::Resume);
    CHECK_EQ(request.slot, 0u);
    CHECK_EQ(request.task_addr, 0x1000u);

    snapshot.tasks[0].suspended = false;
    CHECK(press(ui, snapshot, kK).op == MonitorOp::None);
    request = press(ui, snapshot, kY);
    CHECK(request.op == MonitorOp::End);
    CHECK_EQ(request.slot, 0u);
    CHECK_EQ(request.task_addr, 0x1000u);

    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    request = press(ui, snapshot, kY);
    CHECK(request.op == MonitorOp::Reboot);

    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::ListDirectory);
    CHECK_EQ(request.drive, 0u);
    CHECK_EQ(request.path[0], '\0');
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kRight).op == MonitorOp::None);
    request = press(ui, snapshot, kE);
    CHECK(request.op == MonitorOp::Eject);
    CHECK_EQ(request.drive, 1u);

    CHECK(press(ui, snapshot, kLeft).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kE).op == MonitorOp::None);
    request = press(ui, snapshot, kY);
    CHECK(request.op == MonitorOp::Eject);
    CHECK_EQ(request.drive, 0u);
}

void confirmations_are_accepted_and_refused() {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK(press(ui, snapshot, kS).op == MonitorOp::None);
    ui.layout(snapshot, view);
    const MonitorPart* dialog = find_kind(view, MonitorPartKind::Dialog);
    CHECK(dialog != nullptr);
    CHECK(std::string(dialog->text) == "Confirm suspend of Clock");
    CHECK(press(ui, snapshot, kN).op == MonitorOp::None);
    ui.layout(snapshot, view);
    CHECK(find_kind(view, MonitorPartKind::Dialog) == nullptr);
    CHECK(press(ui, snapshot, kY).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kK).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kDown).op == MonitorOp::None);
    ui.layout(snapshot, view);
    CHECK(view.find(MonitorAction::SelectTask, 0)->selected);
    CHECK(press(ui, snapshot, kY).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    ui.layout(snapshot, view);
    dialog = find_kind(view, MonitorPartKind::Dialog);
    CHECK(dialog != nullptr);
    CHECK(std::string(dialog->text) == "Confirm reboot (Shift+Y resets the machine)");
    CHECK(press(ui, snapshot, kY).op == MonitorOp::Reboot);
    // Shift on the answer resets the machine; any other key refuses both.
    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    CHECK(press_shifted(ui, snapshot, kY).op == MonitorOp::Reset);
    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    CHECK(press_shifted(ui, snapshot, kN).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kS).op == MonitorOp::None);
    snapshot.task_count = 0;
    ui.layout(snapshot, view);
    CHECK(find_kind(view, MonitorPartKind::Dialog) == nullptr);
}

void inspect_view_shows_registers_and_waiting() {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::Inspect);
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "INSPECT  Clock"), 1u);
    CHECK_EQ(parts_with_text(view, "waiting for registers"), 1u);

    snapshot.inspect.valid = true;
    snapshot.inspect.slot = 0;
    snapshot.inspect.task_addr = 0x1000;
    set_text(snapshot.inspect.name, "Clock");
    snapshot.inspect.pc_exact = true;
    snapshot.inspect.d[0] = 0x12345678;
    snapshot.inspect.a[7] = 0x0000ABCD;
    snapshot.inspect.pc = 0x2000;
    snapshot.inspect.sr = 0x0010;
    set_text(snapshot.inspect.native, "dos.library/Open");
    snapshot.inspect.has_x86 = true;
    snapshot.inspect.rip = 0x1122334455667788ull;
    snapshot.inspect.rsp = 0x99AABBCCDDEEFF00ull;
    snapshot.inspect.rflags = 0x202;
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "D0 12345678  D1 00000000  D2 00000000  D3 00000000"), 1u);
    CHECK_EQ(parts_with_text(view, "A0 00000000  A1 00000000  A2 00000000  A3 00000000"), 1u);
    CHECK_EQ(parts_with_text(view, "A4 00000000  A5 00000000  A6 00000000  A7 0000abcd"), 1u);
    CHECK_EQ(parts_with_text(view, "PC 00002000  SR 0010"), 1u);
    CHECK_EQ(parts_with_text(view, "Native: dos.library/Open"), 1u);
    CHECK_EQ(parts_with_text(view, "x86 RIP 1122334455667788  RSP 99aabbccddeeff00"), 1u);
    CHECK_EQ(parts_with_text(view, "    RFLAGS 0000000000000202"), 1u);

    snapshot.task_count = 0;
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "TASKS                 flags state  pri  core  cpu%"), 1u);
    CHECK(view.find(MonitorAction::SelectTask, 0) == nullptr);
}

void selection_follows_task_and_clamps() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.tasks[2] =
        MonitorTask{2, 0x3000, "Shell", TaskState::Ready, false, -1, 120, true, false};
    snapshot.task_count = 3;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK(press(ui, snapshot, kDown).op == MonitorOp::None);
    const MonitorTask clock = snapshot.tasks[0];
    const MonitorTask workbench = snapshot.tasks[1];
    const MonitorTask shell = snapshot.tasks[2];
    snapshot.tasks[0] = shell;
    snapshot.tasks[1] = clock;
    snapshot.tasks[2] = workbench;

    MonitorRequest request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::Inspect);
    CHECK_EQ(request.slot, 1u);
    CHECK_EQ(request.task_addr, 0x2000u);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    snapshot.tasks[0] = clock;
    snapshot.task_count = 1;
    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::Inspect);
    CHECK_EQ(request.slot, 0u);
    CHECK_EQ(request.task_addr, 0x1000u);
}

void browsing_into_and_out_of_directories() {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();

    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    MonitorRequest request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::ListDirectory);
    CHECK_EQ(request.drive, 0u);
    CHECK_EQ(request.path[0], '\0');

    set_entries(snapshot, "", {{"DH0:", true}, {"DH1:", true}});
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "BROWSE  partitions"), 1u);
    const MonitorPart* first = view.find(MonitorAction::SelectEntry, 0);
    const MonitorPart* second = view.find(MonitorAction::SelectEntry, 1);
    CHECK(first != nullptr);
    CHECK(second != nullptr);
    CHECK(std::string(first->text) == "  DH0:");
    CHECK(first->selected);
    CHECK(std::string(second->text) == "  DH1:");
    CHECK(!second->selected);
    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::ListDirectory);
    CHECK(std::string(request.path) == "DH0:");

    set_entries(snapshot, "DH0:", {{"Disks", true}, {"Games", true}, {"Readme", false}});
    request = press(ui, snapshot, kEnter);
    CHECK(std::string(request.path) == "DH0:Disks");

    set_entries(snapshot, "DH0:Disks", {{"Games", true}});
    request = press(ui, snapshot, kEnter);
    CHECK(std::string(request.path) == "DH0:Disks/Games");

    request = press(ui, snapshot, kBackspace);
    CHECK(std::string(request.path) == "DH0:Disks");
    request = press(ui, snapshot, kBackspace);
    CHECK(std::string(request.path) == "DH0:");
    request = press(ui, snapshot, kBackspace);
    CHECK_EQ(request.path[0], '\0');
    CHECK(press(ui, snapshot, kBackspace).op == MonitorOp::None);

    set_entries(snapshot, "", {{"DH0:", true}, {"DH1:", true}});
    request = press(ui, snapshot, kEnter);
    CHECK(std::string(request.path) == "DH0:");
    set_entries(snapshot, "DH0:", {{"Readme", false}});
    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::Insert);
    CHECK_EQ(request.drive, 0u);
    CHECK(std::string(request.path) == "DH0:Readme");

    request = press(ui, snapshot, kEnter);
    CHECK(request.op == MonitorOp::ListDirectory);
    CHECK_EQ(request.path[0], '\0');
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "TASKS                 flags state  pri  core  cpu%"), 1u);
}

MonitorSnapshot sound_snapshot(u32 volume, bool muted) {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.sound_present = true;
    snapshot.volume = volume;
    snapshot.muted = muted;
    return snapshot;
}

void volume_controls_stand_on_the_status_line() {
    const MonitorSnapshot snapshot = sound_snapshot(70, false);
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    const MonitorPart* speaker = view.find(MonitorAction::Mute, 1);
    CHECK(speaker != nullptr);
    CHECK(speaker->kind == MonitorPartKind::Speaker);
    CHECK(speaker->box.x0 == 320 && speaker->box.x1 == 330);
    CHECK(speaker->box.y0 == 371 && speaker->box.y1 == 383);
    CHECK(!speaker->selected && !speaker->disabled);
    CHECK_EQ(speaker->permille, 700u);

    const MonitorPart* slider = view.find(MonitorAction::Volume, 0);
    CHECK(slider != nullptr);
    CHECK(slider->kind == MonitorPartKind::Slider);
    CHECK(slider->box.x0 == 336 && slider->box.x1 == 431);
    CHECK(slider->box.y0 == 371 && slider->box.y1 == 383);
    CHECK(slider->knob.x0 == 336 + 58 && slider->knob.x1 == 336 + 58 + 11);
    CHECK_EQ(slider->permille, 700u);

    const MonitorPart* mute = view.find(MonitorAction::Mute, 0);
    CHECK(mute != nullptr);
    CHECK(mute->box.x0 == 478 && mute->box.x1 == 525);
    CHECK(std::string(mute->text) == "Mute");
    CHECK(!mute->selected);
    CHECK_EQ(parts_with_text(view, " 70%"), 1u);

    bool status_found = false;
    for (u32 i = 0; i < view.count; ++i) {
        if (std::string(view.parts[i].text) == "monitor ready") {
            CHECK_EQ(view.parts[i].box.x1, 313);
            status_found = true;
        }
    }
    CHECK(status_found);

    ui.layout(sound_snapshot(70, true), view);
    CHECK_EQ(parts_with_text(view, "mute"), 1u);
    CHECK(view.find(MonitorAction::Mute, 0)->selected);
    CHECK(view.find(MonitorAction::Mute, 1)->selected);
    CHECK_EQ(view.find(MonitorAction::Volume, 0)->permille, 0u);
    CHECK_EQ(view.find(MonitorAction::Volume, 0)->knob.x0, 336 + 58);
}

void without_a_sound_card_there_is_nothing_to_turn() {
    const MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK_EQ(parts_with_text(view, "no sound card"), 1u);
    CHECK(view.find(MonitorAction::Volume, 0) == nullptr);
    CHECK(view.find(MonitorAction::Mute, 0) == nullptr);
    const MonitorPart* speaker = view.find(MonitorAction::Mute, 1);
    CHECK(speaker != nullptr);
    CHECK(speaker->disabled);
    CHECK(press(ui, snapshot, kPlus).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kMinus).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kM).op == MonitorOp::None);
}

void keys_step_the_volume_to_the_tens() {
    MonitorUi ui;
    ui.reset();
    const auto asked = [&](u32 volume, u8 usage) {
        const MonitorRequest request = press(ui, sound_snapshot(volume, false), usage);
        CHECK(request.op == MonitorOp::SetVolume);
        CHECK(!request.muted);
        return request.volume;
    };
    CHECK_EQ(asked(70, kPlus), 80u);
    CHECK_EQ(asked(75, kPadPlus), 80u);
    CHECK_EQ(asked(95, kPlus), 100u);
    CHECK_EQ(asked(0, kPlus), 10u);
    CHECK_EQ(asked(70, kMinus), 60u);
    CHECK_EQ(asked(75, kPadMinus), 70u);
    CHECK_EQ(asked(5, kMinus), 0u);
    CHECK(press(ui, sound_snapshot(100, false), kPlus).op == MonitorOp::None);
    CHECK(press(ui, sound_snapshot(0, false), kMinus).op == MonitorOp::None);

    // A new level ends a mute, and a mute keeps the level.
    MonitorRequest request = press(ui, sound_snapshot(70, true), kPlus);
    CHECK(request.volume == 80 && !request.muted);
    request = press(ui, sound_snapshot(70, false), kM);
    CHECK(request.op == MonitorOp::SetVolume && request.volume == 70 && request.muted);
    request = press(ui, sound_snapshot(70, true), kM);
    CHECK(request.op == MonitorOp::SetVolume && request.volume == 70 && !request.muted);
}

// The volume keys work in every view; an open question takes any of them as
// no.
void volume_keys_work_in_every_view_but_not_under_a_question() {
    const MonitorSnapshot snapshot = sound_snapshot(50, false);
    MonitorUi ui;
    ui.reset();
    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::ListDirectory);
    CHECK(press(ui, snapshot, kMinus).op == MonitorOp::SetVolume);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::Inspect);
    CHECK(press(ui, snapshot, kM).op == MonitorOp::SetVolume);
    CHECK(press(ui, snapshot, kEscape).op == MonitorOp::None);

    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kPlus).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kY).op == MonitorOp::None);
}

}

// A program that took the machine over holds Forbid as such programs do:
// its row shows H and is not drawn in the warning colour, while a task that
// holds Forbid alone still is.
void a_program_that_owns_the_machine_is_not_warned_of() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.tasks[0].forbid = true;
    snapshot.tasks[0].owns_machine = true;
    snapshot.tasks[1].forbid = true;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);
    const MonitorPart* owner = view.find(MonitorAction::SelectTask, 0);
    const MonitorPart* other = view.find(MonitorAction::SelectTask, 1);
    CHECK(owner != nullptr);
    CHECK(other != nullptr);
    CHECK(!owner->warning);
    CHECK(other->warning);
    const std::string owner_text = trimmed_text(owner->text);
    const std::string other_text = trimmed_text(other->text);
    CHECK(owner_text.find("FH") != std::string::npos);
    CHECK(other_text.find("F ") != std::string::npos);
    CHECK(other_text.find('H') == std::string::npos);
}

// The flags have a column of their own, left-aligned and separate from the
// state: the state starts at the same place whatever flags are set.
void the_task_flags_stand_in_their_own_column() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.tasks[0].forbid = true;
    snapshot.tasks[0].owns_machine = true;
    snapshot.tasks[1].disable = true;
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);
    const std::string first = view.find(MonitorAction::SelectTask, 0)->text;
    const std::string second = view.find(MonitorAction::SelectTask, 1)->text;
    CHECK(first.substr(22, 5) == "FH   ");
    CHECK(second.substr(22, 5) == "D    ");
    CHECK(first.substr(28, 3) == "run");
    CHECK(second.substr(28, 4) == "wait");
}

// After a failure the window lists what failed in place of the tasks, and
// only Reboot is left among the buttons.
void a_stopped_machine_shows_what_failed() {
    MonitorSnapshot snapshot = sample_snapshot();
    snapshot.task_count = 0;
    snapshot.drives[0] = MonitorDrive{};
    snapshot.drives[1] = MonitorDrive{};
    snapshot.failure_lines = 2;
    set_text(snapshot.failure[0], "Page fault (#PF) on cpu 1");
    set_text(snapshot.failure[1], "rip ffffffff80012345  address 0000000000001000");
    set_text(snapshot.status, "The system stopped: press R to reboot");
    MonitorView view;
    MonitorUi ui;
    ui.reset();
    ui.layout(snapshot, view);

    CHECK_EQ(parts_with_text(view, "STOPPED"), 1u);
    CHECK_EQ(parts_with_text(view, "TASKS                 flags state  pri  core  cpu%"), 0u);
    u32 warnings = 0;
    for (u32 i = 0; i < view.count; ++i) {
        const std::string text = trimmed_text(view.parts[i].text);
        if (text == "Page fault (#PF) on cpu 1" ||
            text == "rip ffffffff80012345  address 0000000000001000" ||
            text == "The system stopped: press R to reboot") {
            CHECK(view.parts[i].warning);
            ++warnings;
        }
    }
    CHECK_EQ(warnings, 3u);
    CHECK(view.find(MonitorAction::SelectTask, 0) == nullptr);
    for (const MonitorAction action :
         {MonitorAction::Inspect, MonitorAction::Suspend, MonitorAction::End,
          MonitorAction::Insert, MonitorAction::Eject}) {
        const MonitorPart* button = view.find(action, 0);
        CHECK(button != nullptr);
        CHECK(button->disabled);
    }
    const MonitorPart* reboot = view.find(MonitorAction::Reboot, 0);
    CHECK(reboot != nullptr);
    CHECK(!reboot->disabled);

    // No disk can be put in a drive: that needs the tasks.
    CHECK(press(ui, snapshot, kTab).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kEnter).op == MonitorOp::None);
    ui.layout(snapshot, view);
    CHECK_EQ(parts_with_text(view, "STOPPED"), 1u);
    CHECK(press(ui, snapshot, kR).op == MonitorOp::None);
    CHECK(press(ui, snapshot, kY).op == MonitorOp::Reboot);
}

int main() {
    further_tasks_are_counted_above_the_list();
    main_window_shows_cpu_memory_lists_and_drives();
    more_than_32_cores_share_the_gauges();
    cores_are_numbered_and_apart();
    core_column_says_where_each_task_runs_or_last_ran();
    every_core_count_up_to_32_shows_each_core();
    the_selection_stays_in_view_below_many_cores();
    the_core_toggle_asks_for_one_core_or_all();
    one_processor_has_no_core_toggle();
    held_keys_act_once();
    requests_carry_their_fields();
    confirmations_are_accepted_and_refused();
    inspect_view_shows_registers_and_waiting();
    selection_follows_task_and_clamps();
    browsing_into_and_out_of_directories();
    volume_controls_stand_on_the_status_line();
    without_a_sound_card_there_is_nothing_to_turn();
    keys_step_the_volume_to_the_tens();
    volume_keys_work_in_every_view_but_not_under_a_question();
    a_stopped_machine_shows_what_failed();
    a_program_that_owns_the_machine_is_not_warned_of();
    the_task_flags_stand_in_their_own_column();
    return check::finish("test_monitor_ui");
}
