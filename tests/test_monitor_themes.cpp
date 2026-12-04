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

#include "bitmap_surface.hpp"
#include "check.hpp"
#include "libs/chrome_paint.hpp"
#include "libs/chrome_skins.hpp"
#include "monitor_paint.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_ui.hpp"

#include <array>
#include <string>
#include <vector>

using namespace hombre;

namespace {

constexpr u8 kUsageA = 0x04;
constexpr u8 kUsageR = 0x15;
constexpr u8 kUsageT = 0x17;
constexpr u8 kShift = 0x02;

std::array<u8, 8> report(u8 usage, u8 modifiers = 0) {
    std::array<u8, 8> bytes{};
    bytes[0] = modifiers;
    bytes[2] = usage;
    return bytes;
}

MonitorRequest key_press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage,
                         u8 modifiers = 0) {
    const std::array<u8, 8> down = report(usage, modifiers);
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

MonitorSnapshot sample_snapshot() {
    MonitorSnapshot snapshot;
    snapshot.uptime_us = 1000000;
    snapshot.cpu_count = 1;
    snapshot.cpus[0] = MonitorCpu{0, true, 0};
    snapshot.task_cores = 1;
    snapshot.task_count = 1;
    snapshot.tasks[0] =
        MonitorTask{0, 0x1000, "Clock", TaskState::Running, false, 0, 0, false, false};
    snapshot.drives[0] = MonitorDrive{true, "Workbench3.1"};
    for (char& c : snapshot.status) {
        c = '\0';
    }
    const char* status = "monitor ready";
    for (u32 i = 0; status[i] != '\0' && i + 1 < sizeof snapshot.status; ++i) {
        snapshot.status[i] = status[i];
    }
    return snapshot;
}

struct Rig {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;

    Rig() { ui.reset(); }

    void layout() { ui.layout(snapshot, view); }

    const MonitorPart* theme_part(u32 index) {
        layout();
        return view.find(MonitorAction::Theme, index);
    }

    const MonitorPart* notice() {
        layout();
        return view.find(MonitorAction::DismissNotice);
    }
};

MonitorRequest click_point(Rig& rig, i32 x, i32 y, u64 now_us) {
    rig.layout();
    const MonitorRequest pressed =
        rig.ui.mouse(MonitorMouse{x, y, 1, 0, now_us}, rig.snapshot, rig.view);
    CHECK(pressed.op == MonitorOp::None);
    return rig.ui.mouse(MonitorMouse{x, y, 0, 0, now_us}, rig.snapshot, rig.view);
}

std::vector<u8> paint(const MonitorView& view) {
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0xAB);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    bitmap.set_theme(view.theme);
    paint_monitor(bitmap.surface(), view);
    return pens;
}

u8 pen_at(const std::vector<u8>& pens, i32 x, i32 y) {
    return pens[static_cast<usize>(y) * kMonitorWidth + static_cast<usize>(x)];
}

const MonitorPart* find_kind(const MonitorView& view, MonitorPartKind kind) {
    for (u32 i = 0; i < view.count && i < MonitorView::kMaxParts; ++i) {
        if (view.parts[i].kind == kind) {
            return &view.parts[i];
        }
    }
    return nullptr;
}

void the_title_bar_carries_four_theme_segments() {
    Rig rig;
    rig.layout();
    CHECK(rig.view.theme == MonitorTheme::Hombre);
    u32 count = 0;
    i32 left = 275;
    constexpr i32 kWidths[4] = {60, 116, 84, 92};
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::Theme, i);
        CHECK(part != nullptr);
        CHECK(part->kind == MonitorPartKind::Theme);
        CHECK_EQ(part->box.x0, left);
        CHECK_EQ(part->box.x1, left + kWidths[i] - 1);
        CHECK_EQ(part->box.y0, 12);
        CHECK_EQ(part->box.y1, 22);
        CHECK(part->selected == (i == 0));
        CHECK(part->text[0] != '\0');
        left += kWidths[i];
    }
    for (u32 i = 0; i < rig.view.count; ++i) {
        count += rig.view.parts[i].kind == MonitorPartKind::Theme;
    }
    CHECK_EQ(count, chrome::kThemeCount);

    rig.ui.set_theme(MonitorTheme::AmigaOS4);
    rig.layout();
    CHECK(rig.view.theme == MonitorTheme::AmigaOS4);
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::Theme, i);
        CHECK(part != nullptr && part->selected == (i == 2));
    }
}

void t_and_T_pick_the_next_and_previous_theme() {
    Rig rig;
    MonitorRequest request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1);
    CHECK(rig.ui.theme() == MonitorTheme::Workbench31);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Theme, 1)->selected);

    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 2);
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1);

    rig.ui.set_theme(MonitorTheme::Hombre);
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 3);

    // The keys pick themes in the browser too, and a dialog still cancels on
    // any key without picking one.
    CHECK(key_press(rig.ui, rig.snapshot, 0x2B).op == MonitorOp::None);
    CHECK(key_press(rig.ui, rig.snapshot, 0x28).op == MonitorOp::ListDirectory);
    rig.ui.set_theme(MonitorTheme::Hombre);
    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1);
    CHECK(key_press(rig.ui, rig.snapshot, 0x29).op == MonitorOp::None);

    rig.ui.set_theme(MonitorTheme::Hombre);
    CHECK(key_press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::None);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Confirm, 0) != nullptr);
    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::None);
    CHECK(rig.ui.theme() == MonitorTheme::Hombre);
}

void a_click_picks_a_theme_and_a_drag_off_does_nothing() {
    Rig rig;
    const MonitorPart* segment = rig.theme_part(2);
    CHECK(segment != nullptr);
    const i32 x = (segment->box.x0 + segment->box.x1) / 2;
    const i32 y = (segment->box.y0 + segment->box.y1) / 2;
    rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Theme, 2)->pressed);
    MonitorRequest request = rig.ui.mouse(MonitorMouse{x, y, 0, 0, 0}, rig.snapshot, rig.view);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 2);
    CHECK(rig.ui.theme() == MonitorTheme::AmigaOS4);

    request = click_point(rig, x, y, 1000);
    CHECK(request.op == MonitorOp::None);

    rig.ui.set_theme(MonitorTheme::Hombre);
    segment = rig.theme_part(1);
    CHECK(segment != nullptr);
    rig.layout();
    rig.ui.mouse(MonitorMouse{(segment->box.x0 + segment->box.x1) / 2,
                             (segment->box.y0 + segment->box.y1) / 2, 1, 0, 2000},
                 rig.snapshot, rig.view);
    rig.ui.mouse(MonitorMouse{600, 100, 0, 0, 2000}, rig.snapshot, rig.view);
    CHECK(rig.ui.theme() == MonitorTheme::Hombre);
}

void a_dialog_hides_the_segments_from_the_pointer() {
    Rig rig;
    CHECK(key_press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::None);
    rig.layout();
    const MonitorPart* segment = rig.view.find(MonitorAction::Theme, 0);
    CHECK(segment != nullptr);
    const MonitorPart* hit =
        rig.view.at((segment->box.x0 + segment->box.x1) / 2,
                    (segment->box.y0 + segment->box.y1) / 2);
    CHECK(hit == nullptr || hit->kind != MonitorPartKind::Theme);
}

void the_warning_shows_after_a_failed_save() {
    Rig rig;
    CHECK(rig.notice() == nullptr);
    rig.snapshot.theme_failures = 1;
    const MonitorPart* notice = rig.notice();
    CHECK(notice != nullptr);
    CHECK(notice->kind == MonitorPartKind::Notice);
    CHECK(notice->action == MonitorAction::DismissNotice);
    CHECK_EQ(notice->box.x0, 110);
    CHECK_EQ(notice->box.y0, 299);
    CHECK_EQ(notice->box.x1, 529);
    CHECK_EQ(notice->box.y1, 319);
    CHECK(std::string(notice->text) ==
          "Theme cannot be saved: ENVARC: is not available");

    const i32 x = (notice->box.x0 + notice->box.x1) / 2;
    const i32 y = (notice->box.y0 + notice->box.y1) / 2;
    CHECK(click_point(rig, x, y, 0).op == MonitorOp::None);
    CHECK(rig.notice() == nullptr);

    // A new failure comes again, and any key puts it away.
    rig.snapshot.theme_failures = 2;
    CHECK(rig.notice() != nullptr);
    CHECK(key_press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    CHECK(rig.notice() == nullptr);

    // It goes away by itself after ten seconds.
    rig.snapshot.theme_failures = 3;
    CHECK(rig.notice() != nullptr);
    rig.snapshot.uptime_us += 9999999;
    CHECK(rig.notice() != nullptr);
    rig.snapshot.uptime_us += 1;
    CHECK(rig.notice() == nullptr);
    rig.layout();
    CHECK(rig.notice() == nullptr);

    // A pick clears it and awaits the new save's result.
    rig.snapshot.theme_failures = 4;
    CHECK(rig.notice() != nullptr);
    CHECK(key_press(rig.ui, rig.snapshot, kUsageT).op == MonitorOp::SetTheme);
    CHECK(rig.notice() == nullptr);
    rig.snapshot.theme_failures = 5;
    CHECK(rig.notice() != nullptr);
}

void a_failure_before_the_monitor_opened_is_not_shown() {
    Rig rig;
    rig.snapshot.theme_failures = 4;
    rig.layout();
    rig.ui.reset();
    rig.layout();
    CHECK(rig.notice() == nullptr);
}

void the_four_themes_paint_their_backdrops_bars_and_segments() {
    const MonitorTheme themes[4] = {MonitorTheme::Hombre, MonitorTheme::Workbench31,
                                    MonitorTheme::AmigaOS4, MonitorTheme::Elementary};
    for (const MonitorTheme theme : themes) {
        Rig rig;
        rig.ui.set_theme(theme);
        rig.layout();
        CHECK(rig.view.theme == theme);
        const std::vector<u8> pens = paint(rig.view);
        const Rect window = rig.view.parts[0].box;
        const u8 backdrop = theme == MonitorTheme::AmigaOS4 ||
                                    theme == MonitorTheme::Elementary
                                ? 4
                                : 0;
        CHECK_EQ(pen_at(pens, 0, 0), backdrop);

        const u8 bar = theme == MonitorTheme::Hombre     ? chrome::kFrameLight
                       : theme == MonitorTheme::Workbench31 ? 3
                       : theme == MonitorTheme::AmigaOS4    ? chrome::os4_bar_pen(0, 13, true)
                                                            : chrome::kFrameLight;
        CHECK_EQ(pen_at(pens, window.x0 + 5, window.y0 + 1), bar);

        const u8 segment = theme == MonitorTheme::Hombre       ? chrome::kActiveBar2
                           : theme == MonitorTheme::Workbench31 ? 3
                           : theme == MonitorTheme::AmigaOS4    ? chrome::kActiveBar4
                                                                : chrome::kInactiveBar5;
        const i32 lefts[4] = {275, 335, 451, 535};
        CHECK_EQ(pen_at(pens, lefts[static_cast<u32>(theme)] + 4, 14), segment);

        const u8 gauge = theme == MonitorTheme::Hombre       ? chrome::kInactiveBar0
                         : theme == MonitorTheme::Workbench31 ? 0
                         : theme == MonitorTheme::AmigaOS4    ? chrome::kKnob0
                                                              : chrome::kInactiveBar4;
        const MonitorPart* part = find_kind(rig.view, MonitorPartKind::Gauge);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK_EQ(pen_at(pens, part->box.x0 + 5, part->box.y0 + 5), gauge);
        }
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

void the_warning_is_painted_in_each_theme() {
    const MonitorTheme themes[4] = {MonitorTheme::Hombre, MonitorTheme::Workbench31,
                                    MonitorTheme::AmigaOS4, MonitorTheme::Elementary};
    for (const MonitorTheme theme : themes) {
        Rig rig;
        rig.ui.set_theme(theme);
        rig.layout();
        rig.snapshot.theme_failures = 1;
        const MonitorPart* notice = rig.notice();
        CHECK(notice != nullptr);
        const std::vector<u8> pens = paint(rig.view);
        const u8 corner = theme == MonitorTheme::Hombre       ? chrome::kFrameLight
                          : theme == MonitorTheme::Workbench31 ? 1
                          : theme == MonitorTheme::AmigaOS4    ? chrome::kFrameDark
                                                               : chrome::kFrameDark;
        CHECK_EQ(pen_at(pens, notice->box.x0 + (theme == MonitorTheme::Elementary ? 4 : 0),
                        notice->box.y0),
                 corner);
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

void every_theme_lays_the_parts_out_alike() {
    const MonitorTheme themes[4] = {MonitorTheme::Hombre, MonitorTheme::Workbench31,
                                    MonitorTheme::AmigaOS4, MonitorTheme::Elementary};
    MonitorView first;
    for (const MonitorTheme theme : themes) {
        Rig rig;
        rig.ui.set_theme(theme);
        rig.layout();
        if (theme == MonitorTheme::Hombre) {
            first = rig.view;
            continue;
        }
        CHECK_EQ(rig.view.count, first.count);
        for (u32 i = 0; i < first.count && i < MonitorView::kMaxParts; ++i) {
            const MonitorPart& a = first.parts[i];
            const MonitorPart& b = rig.view.parts[i];
            CHECK(a.kind == b.kind);
            CHECK(a.action == b.action);
            CHECK_EQ(a.index, b.index);
            CHECK_EQ(a.box.x0, b.box.x0);
            CHECK_EQ(a.box.y0, b.box.y0);
            CHECK_EQ(a.box.x1, b.box.x1);
            CHECK_EQ(a.box.y1, b.box.y1);
            CHECK_EQ(a.knob.x0, b.knob.x0);
            CHECK_EQ(a.knob.y0, b.knob.y0);
            CHECK_EQ(a.knob.x1, b.knob.x1);
            CHECK_EQ(a.knob.y1, b.knob.y1);
            if (a.kind != MonitorPartKind::Theme) {
                CHECK_EQ(a.selected, b.selected);
            }
        }
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

void the_monitor_paint_does_not_follow_the_system_theme() {
    Rig rig;
    rig.layout();
    const std::vector<u8> before = paint(rig.view);
    chrome::set_theme(chrome::Theme::Elementary);
    const std::vector<u8> after = paint(rig.view);
    chrome::set_theme(chrome::Theme::Hombre);
    CHECK(before == after);
}

void font_one_is_six_pixels_wide() {
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    const chrome::Surface surface = bitmap.surface();
    const u8* chars = reinterpret_cast<const u8*>("ABC");
    CHECK_EQ(surface.text_width(surface.ctx, 1, chars, 3), 18);
    CHECK_EQ(surface.text_fit(surface.ctx, 1, chars, 3, 18), 3u);
    CHECK_EQ(surface.text_fit(surface.ctx, 1, chars, 3, 17), 2u);
    CHECK_EQ(surface.text_width(surface.ctx, 0, chars, 3), 24);

    bitmap.set_theme(chrome::Theme::Elementary);
    surface.text(surface.ctx, 1, 10, 20, chrome::kTitleActive, chars, 3);
    u32 inked = 0;
    for (u32 y = 12; y < 21; ++y) {
        for (u32 x = 10; x < 28; ++x) {
            inked += pens[y * kMonitorWidth + x] != 0;
        }
    }
    CHECK(inked != 0);
}

u32 count_pen(const std::vector<u8>& pens, const Rect& box, u8 pen) {
    u32 count = 0;
    for (i32 y = box.y0; y <= box.y1; ++y) {
        for (i32 x = box.x0; x <= box.x1; ++x) {
            count += pen_at(pens, x, y) == pen;
        }
    }
    return count;
}

// An Elementary knob too short along its travel for the pill's rounded ends
// is a bar as thick as a long one, not a pill shrunk to a few pixels.
void a_short_elementary_knob_is_a_bar() {
    const chrome::Look look{8};
    const u8 pen = look(chrome::kKnob2);
    for (const bool along_x : {true, false}) {
        std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0);
        BitmapSurface bitmap;
        bitmap.init(pens.data());
        const Rect knob = along_x ? Rect{10, 10, 14, 17} : Rect{10, 10, 17, 14};
        chrome::el_prop_knob(bitmap.surface(), look, knob, along_x, false);
        // One pixel clear of the knob's box all round.
        const Rect bar{knob.x0 + 1, knob.y0 + 1, knob.x1 - 1, knob.y1 - 1};
        CHECK_EQ(count_pen(pens, bar, pen), 18u);
        CHECK_EQ(count_pen(pens, knob, pen), 18u);
    }
    // A long knob keeps its rounded ends.
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    chrome::el_prop_knob(bitmap.surface(), look, Rect{10, 10, 39, 17}, true, false);
    CHECK(pen_at(pens, 11, 11) != pen);
    CHECK_EQ(pen_at(pens, 25, 11), pen);
}

// The Elementary title bar cuts its top corners only where the frame is
// rounded: a backdrop window and one too narrow for the corners are square.
void the_elementary_bar_is_square_where_the_frame_is() {
    const chrome::Look look{8};
    struct Case {
        i32 width;
        u32 flags;
        bool rounded;
    };
    const Case cases[] = {{100, 0, true}, {100, ndk::WFLG_BACKDROP, false}, {10, 0, false}};
    for (const Case& c : cases) {
        std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0);
        BitmapSurface bitmap;
        bitmap.init(pens.data());
        chrome::WindowChrome w{};
        w.width = c.width;
        w.height = 40;
        w.flags = c.flags;
        w.active = true;
        w.border_left = chrome::kBorderLeft;
        w.border_top = static_cast<u32>(w.metrics.border_top());
        w.border_right = chrome::kBorderRight;
        w.border_bottom = chrome::kBorderBottom;
        chrome::paint_el_bar(bitmap.surface(), w, chrome::Title{nullptr, 0});
        CHECK_EQ(pen_at(pens, 1, 1) == look(chrome::kFrameLight), !c.rounded);
        CHECK_EQ(pen_at(pens, c.width - 2, 1) == look(chrome::kFrameLight), !c.rounded);
        CHECK_EQ(pen_at(pens, c.width / 2, 1), look(chrome::kFrameLight));
    }
}

// A save that fails after the monitor closed is not shown when it opens
// again: only a failure while it is open is.
void a_failure_after_the_monitor_closed_is_not_shown() {
    Rig rig;
    rig.layout();
    CHECK(key_press(rig.ui, rig.snapshot, kUsageT).op == MonitorOp::SetTheme);
    rig.layout();
    rig.snapshot.theme_failures = 1;
    rig.ui.reset();
    CHECK(rig.notice() == nullptr);
    rig.snapshot.theme_failures = 2;
    CHECK(rig.notice() != nullptr);
}

}

int main() {
    the_title_bar_carries_four_theme_segments();
    t_and_T_pick_the_next_and_previous_theme();
    a_click_picks_a_theme_and_a_drag_off_does_nothing();
    a_dialog_hides_the_segments_from_the_pointer();
    the_warning_shows_after_a_failed_save();
    a_failure_before_the_monitor_opened_is_not_shown();
    the_four_themes_paint_their_backdrops_bars_and_segments();
    the_warning_is_painted_in_each_theme();
    every_theme_lays_the_parts_out_alike();
    the_monitor_paint_does_not_follow_the_system_theme();
    font_one_is_six_pixels_wide();
    a_failure_after_the_monitor_closed_is_not_shown();
    a_short_elementary_knob_is_a_bar();
    the_elementary_bar_is_square_where_the_frame_is();
    return check::finish("test_monitor_themes");
}
