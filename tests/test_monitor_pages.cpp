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
#include "monitor/bitmap_surface.hpp"
#include "monitor/monitor_snapshot.hpp"
#include "monitor/monitor_ui.hpp"

#include <array>
#include <cstring>

using namespace hombre;

namespace {

constexpr u8 kUsage2 = 0x1F;
constexpr u8 kUsageT = 0x17;
constexpr u8 kShift = 0x02;
constexpr u8 kRight = 0x4F;

MonitorRequest key_press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage,
                         u8 modifiers = 0) {
    std::array<u8, 8> down{};
    down[0] = modifiers;
    down[2] = usage;
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

struct Rig {
    MonitorSnapshot snapshot;
    MonitorView view;
    MonitorUi ui;
    u64 now = 1000000;

    explicit Rig(u32 themes) {
        snapshot.uptime_us = 1000000;
        snapshot.cpu_count = 1;
        snapshot.cpus[0] = MonitorCpu{0, true, 0};
        snapshot.task_cores = 1;
        ui.reset();
        ui.set_theme_count(themes);
        key_press(ui, snapshot, kUsage2);
        layout();
    }

    void layout() { ui.layout(snapshot, view); }

    MonitorRequest click(i32 x, i32 y) {
        layout();
        now += 1000000;
        ui.mouse(MonitorMouse{x, y, 1, 0, now}, snapshot, view);
        return ui.mouse(MonitorMouse{x, y, 0, 0, now}, snapshot, view);
    }

    MonitorRequest wheel(i32 x, i32 y, i32 notches) {
        layout();
        now += 1000000;
        return ui.mouse(MonitorMouse{x, y, 0, notches, now}, snapshot, view);
    }

    u32 previews() const {
        u32 n = 0;
        for (u32 i = 0; i < view.count; ++i) {
            n += view.parts[i].kind == MonitorPartKind::Preview ? 1 : 0;
        }
        return n;
    }

    bool has_text(const char* text) const {
        for (u32 i = 0; i < view.count; ++i) {
            if (view.parts[i].kind == MonitorPartKind::Text &&
                std::strcmp(view.parts[i].text, text) == 0) {
                return true;
            }
        }
        return false;
    }

    const MonitorPart* page_button(u32 index) const {
        return view.find(MonitorAction::PreviewPage, index);
    }
};

// Where the preview of a slot is, and a point inside it.
constexpr i32 slot_x(u32 slot) { return 26 + 152 * static_cast<i32>(slot) + 60; }
constexpr i32 kPreviewY = 51 + 40;

void the_pages_are_counted_from_the_theme_count() {
    constexpr PreviewPages one{1};
    constexpr PreviewPages four{4};
    constexpr PreviewPages five{5};
    constexpr PreviewPages seven{7};
    constexpr PreviewPages eight{8};
    constexpr PreviewPages nine{9};
    CHECK(!one.paged());
    CHECK(!four.paged());
    CHECK(five.paged() && seven.paged() && eight.paged() && nine.paged());
    CHECK_EQ(four.pages(), 1u);
    CHECK_EQ(five.pages(), 2u);
    CHECK_EQ(eight.pages(), 2u);
    CHECK_EQ(nine.pages(), 3u);
    CHECK_EQ(one.shown(0), 1u);
    CHECK_EQ(seven.shown(0), 4u);
    CHECK_EQ(seven.shown(4), 3u);
    CHECK_EQ(eight.shown(4), 4u);
    CHECK_EQ(nine.shown(8), 1u);
    for (u32 theme = 0; theme < 7; ++theme) {
        CHECK_EQ(seven.first_of(theme), theme < 4 ? 0u : 4u);
    }
    CHECK_EQ(seven.next(0), 4u);
    CHECK_EQ(seven.next(4), 0u);
    CHECK_EQ(seven.previous(4), 0u);
    CHECK_EQ(seven.previous(0), 4u);
    CHECK_EQ(nine.previous(0), 8u);
    CHECK_EQ(nine.next(8), 0u);
    CHECK_EQ(seven.step(6, true), 0u);
    CHECK_EQ(seven.step(0, false), 6u);
    CHECK_EQ(seven.step(3, true), 4u);
    CHECK_EQ(seven.number(4), 2u);
}

void a_short_list_has_no_page_controls() {
    Rig rig(kPreviewsPerPage);
    CHECK(!rig.view.find(MonitorAction::PreviewPage, 0));
    CHECK(!rig.view.find(MonitorAction::PreviewPage, 1));
    CHECK_EQ(rig.previews(), kPreviewsPerPage);
    CHECK_EQ(static_cast<u32>(rig.view.preview_first), 0u);
    CHECK(rig.wheel(100, 100, -1).op == MonitorOp::None);
    CHECK(rig.wheel(100, 100, 1).op == MonitorOp::None);
}

// The list the build has pages when it holds more than a page of themes,
// and shows a full first page then.
void the_built_list_is_paged_when_it_is_longer_than_a_page() {
    Rig rig(chrome::kThemeCount);
    const bool paged = chrome::kThemeCount > kPreviewsPerPage;
    CHECK_EQ(rig.page_button(0) != nullptr, paged);
    CHECK_EQ(rig.page_button(1) != nullptr, paged);
    CHECK_EQ(rig.previews(), paged ? kPreviewsPerPage : chrome::kThemeCount);
    CHECK_EQ(rig.has_text("1/1"), false);
}

void a_long_list_shows_a_page_of_four_and_its_controls() {
    Rig rig(7);
    CHECK_EQ(rig.previews(), 4u);
    CHECK(rig.has_text("1/2"));
    CHECK(rig.page_button(0) != nullptr);
    CHECK(rig.page_button(1) != nullptr);
    for (u32 slot = 0; slot < 4; ++slot) {
        const MonitorPart* part = rig.view.at(slot_x(slot), kPreviewY);
        CHECK(part != nullptr && part->action == MonitorAction::Theme);
        CHECK_EQ(part->index, slot);
    }
}

void the_page_buttons_move_only_the_page() {
    Rig rig(7);
    const MonitorTheme theme = rig.ui.theme();
    MonitorRequest request =
        rig.click(rig.page_button(1)->box.x0 + 3, rig.page_button(1)->box.y0 + 3);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK(rig.ui.theme() == theme);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    rig.layout();
    CHECK_EQ(rig.previews(), 3u);
    CHECK(rig.has_text("2/2"));
    CHECK_EQ(static_cast<u32>(rig.view.preview_first), 4u);
    // Slot 1 of the second page is theme 5.
    const MonitorPart* part = rig.view.at(slot_x(1), kPreviewY);
    CHECK(part != nullptr && part->action == MonitorAction::Theme);
    CHECK_EQ(part->index, 5u);
    CHECK(rig.view.at(slot_x(3), kPreviewY) == nullptr ||
          rig.view.at(slot_x(3), kPreviewY)->action != MonitorAction::Theme);
    // On wraps to the first page, back wraps to the last.
    request = rig.click(rig.page_button(1)->box.x0 + 3, rig.page_button(1)->box.y0 + 3);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK_EQ(rig.ui.preview_first(), 0u);
    request = rig.click(rig.page_button(0)->box.x0 + 3, rig.page_button(0)->box.y0 + 3);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    CHECK(rig.ui.theme() == theme);
}

void a_click_on_the_second_page_picks_that_theme() {
    Rig rig(7);
    rig.click(rig.page_button(1)->box.x0 + 3, rig.page_button(1)->box.y0 + 3);
    const MonitorRequest request = rig.click(slot_x(2), kPreviewY);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 6);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Theme, 6)->selected);
}

void the_page_follows_the_theme() {
    Rig rig(7);
    for (u32 expected = 1; expected < 7; ++expected) {
        const MonitorRequest request = key_press(rig.ui, rig.snapshot, kUsageT);
        CHECK(request.op == MonitorOp::SetTheme);
        CHECK_EQ(request.theme, expected);
        CHECK_EQ(rig.ui.preview_first(), expected < 4 ? 0u : 4u);
        rig.layout();
        CHECK(rig.has_text(expected < 4 ? "1/2" : "2/2"));
    }
    // t wraps from the last theme to the first, T back again.
    MonitorRequest request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK_EQ(request.theme, 0);
    CHECK_EQ(rig.ui.preview_first(), 0u);
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK_EQ(request.theme, 6);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    request = key_press(rig.ui, rig.snapshot, kRight);
    CHECK_EQ(request.theme, 0);
    CHECK_EQ(rig.ui.preview_first(), 0u);
    rig.ui.set_theme(static_cast<MonitorTheme>(5));
    CHECK_EQ(rig.ui.preview_first(), 4u);
}

// The monitor reopens on the page of the theme in force, not on the page it
// was left at.
void reopening_the_monitor_shows_the_page_of_the_theme() {
    Rig rig(7);
    rig.ui.set_theme(static_cast<MonitorTheme>(5));
    CHECK_EQ(rig.ui.preview_first(), 4u);
    rig.click(rig.page_button(1)->box.x0 + 3, rig.page_button(1)->box.y0 + 3);
    CHECK_EQ(rig.ui.preview_first(), 0u);
    rig.ui.reset();
    CHECK(rig.ui.theme() == static_cast<MonitorTheme>(5));
    CHECK_EQ(rig.ui.preview_first(), 4u);
    key_press(rig.ui, rig.snapshot, kUsage2);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Theme, 5)->selected);
    // And the first page for a theme of the first page.
    rig.ui.set_theme(static_cast<MonitorTheme>(1));
    rig.click(rig.page_button(1)->box.x0 + 3, rig.page_button(1)->box.y0 + 3);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    rig.ui.reset();
    CHECK_EQ(rig.ui.preview_first(), 0u);
}

void the_wheel_over_the_theme_group_pages() {
    Rig rig(7);
    MonitorRequest request = rig.wheel(300, 100, -1);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    request = rig.wheel(300, 100, -1);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK_EQ(rig.ui.preview_first(), 0u);
    request = rig.wheel(300, 100, 1);
    CHECK(request.op == MonitorOp::PreviewPage);
    CHECK_EQ(rig.ui.preview_first(), 4u);
    CHECK(rig.ui.theme() == chrome::kDefaultTheme);
    // Outside the group nothing pages.
    CHECK(rig.wheel(300, 300, -1).op == MonitorOp::None);
    CHECK_EQ(rig.ui.preview_first(), 4u);
}

// The pens of a slot hold the colours of the theme it shows, so a page that
// starts at any theme has the pens the page of that theme gave it.
void a_later_page_has_the_pens_of_the_first() {
    for (u32 active = 0; active < chrome::kThemeCount; ++active) {
        for (u32 start = 0; start < chrome::kThemeCount; ++start) {
            u32 paged[256];
            monitor_palette(paged, static_cast<chrome::Theme>(active), nullptr, start);
            const u32 shown = chrome::kThemeCount - start < kPreviewsPerPage
                                  ? chrome::kThemeCount - start
                                  : kPreviewsPerPage;
            for (u32 slot = 0; slot < shown; ++slot) {
                const u32 theme = start + slot;
                const PreviewPages pages{chrome::kThemeCount};
                const u32 own_first = pages.first_of(theme);
                u32 own[256];
                monitor_palette(own, static_cast<chrome::Theme>(active), nullptr, own_first);
                const u32 own_slot = theme - own_first;
                for (u32 pen = 0; pen < kPreviewSlots; ++pen) {
                    CHECK_EQ(paged[kPreviewBase + kPreviewSlots * slot + pen],
                             own[kPreviewBase + kPreviewSlots * own_slot + pen]);
                }
            }
            for (u32 slot = shown; slot < kPreviewsPerPage; ++slot) {
                for (u32 pen = 0; pen < kPreviewSlots; ++pen) {
                    CHECK_EQ(paged[kPreviewBase + kPreviewSlots * slot + pen], 0u);
                }
            }
        }
    }
}

}

int main() {
    the_pages_are_counted_from_the_theme_count();
    a_short_list_has_no_page_controls();
    the_built_list_is_paged_when_it_is_longer_than_a_page();
    a_long_list_shows_a_page_of_four_and_its_controls();
    the_page_buttons_move_only_the_page();
    a_click_on_the_second_page_picks_that_theme();
    the_page_follows_the_theme();
    reopening_the_monitor_shows_the_page_of_the_theme();
    the_wheel_over_the_theme_group_pages();
    a_later_page_has_the_pens_of_the_first();
    return check::finish("test_monitor_pages");
}
