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
#include "theme_lookup.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;

namespace {

constexpr u8 kUsageA = 0x04;
constexpr u8 kUsageR = 0x15;
constexpr u8 kUsageT = 0x17;
constexpr u8 kUsage1 = 0x1E;
constexpr u8 kUsage2 = 0x1F;
constexpr u8 kShift = 0x02;

constexpr u32 kThemes = chrome::kThemeCount;

MonitorTheme theme_id(u32 index) { return static_cast<MonitorTheme>(index); }

// The themes the first release shipped, found by their prefs names.
std::array<MonitorTheme, 4> shipped_themes() {
    std::array<MonitorTheme, 4> themes{};
    for (u32 i = 0; i < 4; ++i) {
        themes[i] = test::theme_named(test::kShippedPrefs[i]);
    }
    return themes;
}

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

    void open_settings() {
        key_press(ui, snapshot, kUsage2);
        layout();
    }

    void open_monitor() {
        key_press(ui, snapshot, kUsage1);
        layout();
    }

    const MonitorPart* theme_part(u32 index) {
        layout();
        return view.find(MonitorAction::Theme, index);
    }

    const MonitorPart* tab_part(u32 index) {
        layout();
        return view.find(MonitorAction::Tab, index);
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
    bitmap.set_theme(view.theme, nullptr, view.preview_first);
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

void the_monitor_opens_on_the_first_tab_with_four_tabs() {
    Rig rig;
    rig.layout();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    CHECK(rig.view.theme == theme_id(0));
    const MonitorPart* first = rig.tab_part(0);
    const MonitorPart* second = rig.tab_part(1);
    const MonitorPart* third = rig.tab_part(2);
    const MonitorPart* fourth = rig.tab_part(3);
    CHECK(first != nullptr && second != nullptr && third != nullptr && fourth != nullptr);
    CHECK(first->kind == MonitorPartKind::Tab);
    CHECK(second->kind == MonitorPartKind::Tab);
    CHECK(third->kind == MonitorPartKind::Tab);
    CHECK(fourth->kind == MonitorPartKind::Tab);
    CHECK_EQ(first->box.x0, 259);
    CHECK_EQ(first->box.y0, 12);
    CHECK_EQ(first->box.x1, 382);
    CHECK_EQ(first->box.y1, 24);
    CHECK_EQ(second->box.x0, 383);
    CHECK_EQ(second->box.x1, 466);
    CHECK_EQ(second->box.y1, 24);
    CHECK_EQ(third->box.x0, 467);
    CHECK_EQ(third->box.x1, 542);
    CHECK_EQ(third->box.y1, 24);
    CHECK_EQ(fourth->box.x0, 543);
    CHECK_EQ(fourth->box.x1, 626);
    CHECK_EQ(fourth->box.y1, 24);
    CHECK(std::string(first->text) == "System Monitor");
    CHECK(std::string(second->text) == "Settings");
    CHECK(std::string(third->text) == "Network");
    CHECK(std::string(fourth->text) == "Hardware");
    CHECK(first->selected && !second->selected && !third->selected && !fourth->selected);

    rig.open_settings();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Settings);
    CHECK(!rig.tab_part(0)->selected && rig.tab_part(1)->selected);
    rig.open_monitor();
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    CHECK(rig.tab_part(0)->selected);
}

void t_and_T_pick_the_next_and_previous_theme() {
    Rig rig;
    MonitorRequest request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1 % kThemes);
    CHECK(rig.ui.theme() == theme_id(1 % kThemes));
    rig.layout();
    CHECK(!rig.view.find(MonitorAction::Theme, 1));
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);

    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 2 % kThemes);
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1 % kThemes);

    rig.ui.set_theme(theme_id(0));
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, kThemes - 1);

    // The keys pick themes in the browser too, and a dialog still cancels on
    // any key without picking one.
    CHECK(key_press(rig.ui, rig.snapshot, 0x2B).op == MonitorOp::None);
    CHECK(key_press(rig.ui, rig.snapshot, 0x28).op == MonitorOp::ListDirectory);
    rig.ui.set_theme(theme_id(0));
    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1 % kThemes);
    CHECK(key_press(rig.ui, rig.snapshot, 0x29).op == MonitorOp::None);

    rig.ui.set_theme(MonitorTheme::Hombre);
    CHECK(key_press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::None);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Confirm, 0) != nullptr);
    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::None);
    CHECK(rig.ui.theme() == theme_id(0));
}

void a_preview_picks_a_theme_and_a_drag_off_does_nothing() {
    Rig rig;
    rig.open_settings();
    const MonitorPart* preview = rig.theme_part(2);
    CHECK(preview != nullptr);
    CHECK(preview->kind == MonitorPartKind::Preview);
    const i32 x = (preview->box.x0 + preview->box.x1) / 2;
    const i32 y = (preview->box.y0 + preview->box.y1) / 2;
    rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Theme, 2)->pressed);
    MonitorRequest request = rig.ui.mouse(MonitorMouse{x, y, 0, 0, 0}, rig.snapshot, rig.view);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 2);
    CHECK(rig.ui.theme() == theme_id(2));
    CHECK(rig.ui.tab() == MonitorUi::Tab::Settings);

    request = click_point(rig, x, y, 1000);
    CHECK(request.op == MonitorOp::None);

    Rig buttons;
    buttons.open_settings();
    const MonitorPart* button = nullptr;
    for (u32 i = 0; i < buttons.view.count; ++i) {
        const MonitorPart& part = buttons.view.parts[i];
        if (part.kind == MonitorPartKind::Button && part.action == MonitorAction::Theme &&
            part.index == 1) {
            button = &part;
        }
    }
    CHECK(button != nullptr);
    if (button == nullptr) {
        return;
    }
    const i32 bx = (button->box.x0 + button->box.x1) / 2;
    const i32 by = (button->box.y0 + button->box.y1) / 2;
    request = click_point(buttons, bx, by, 2000);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1);

    buttons.ui.set_theme(MonitorTheme::Hombre);
    buttons.layout();
    const MonitorPart* drag = buttons.view.find(MonitorAction::Theme, 0);
    CHECK(drag != nullptr);
    buttons.ui.mouse(MonitorMouse{drag->box.x0 + 5, drag->box.y0 + 5, 1, 0, 3000},
                     buttons.snapshot, buttons.view);
    buttons.ui.mouse(MonitorMouse{600, 100, 0, 0, 3000}, buttons.snapshot, buttons.view);
    CHECK(buttons.ui.theme() == MonitorTheme::Hombre);
}

void a_dialog_hides_the_tabs_from_the_pointer() {
    Rig rig;
    CHECK(key_press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::None);
    rig.layout();
    const MonitorPart* tab = rig.view.find(MonitorAction::Tab, 0);
    CHECK(tab != nullptr);
    const MonitorPart* hit = rig.view.at((tab->box.x0 + tab->box.x1) / 2,
                                         (tab->box.y0 + tab->box.y1) / 2);
    CHECK(hit == nullptr || hit->kind != MonitorPartKind::Tab);
}

void a_click_on_a_tab_opens_it() {
    Rig rig;
    const MonitorPart* settings = rig.tab_part(1);
    CHECK(settings != nullptr);
    const i32 x = (settings->box.x0 + settings->box.x1) / 2;
    const i32 y = (settings->box.y0 + settings->box.y1) / 2;
    rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Tab, 1)->pressed);
    CHECK(rig.ui.mouse(MonitorMouse{x, y, 0, 0, 0}, rig.snapshot, rig.view).op ==
          MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Settings);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::Tab, 1)->selected);

    const MonitorPart* monitor = rig.view.find(MonitorAction::Tab, 0);
    CHECK(monitor != nullptr);
    CHECK(click_point(rig, (monitor->box.x0 + monitor->box.x1) / 2,
                      (monitor->box.y0 + monitor->box.y1) / 2, 1000).op ==
          MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

// Every page holds up to four previews with their buttons, in the same four
// places, and the page is the one of the active theme.
void the_settings_tab_holds_the_previews_and_their_buttons() {
    Rig rig;
    rig.open_settings();
    CHECK(rig.view.theme == theme_id(0));
    const MonitorPart* group = find_kind(rig.view, MonitorPartKind::Group);
    CHECK(group != nullptr);
    CHECK_EQ(group->box.x0, 18);
    CHECK_EQ(group->box.y0, 31);
    CHECK_EQ(group->box.x1, 621);
    CHECK_EQ(group->box.y1, 166);
    CHECK(std::string(group->text) == "THEME");
    u32 previews = 0;
    u32 buttons = 0;
    for (u32 first = 0; first < kThemes; first += kPreviewsPerPage) {
        rig.ui.set_theme(theme_id(first));
        rig.layout();
        CHECK_EQ(rig.view.preview_first, first);
        const u32 shown = kThemes - first < kPreviewsPerPage ? kThemes - first : kPreviewsPerPage;
        u32 on_page = 0;
        for (u32 slot = 0; slot < shown; ++slot) {
            const u32 i = first + slot;
            const i32 x = 26 + 152 * static_cast<i32>(slot);
            bool found_preview = false;
            bool found_button = false;
            for (u32 p = 0; p < rig.view.count; ++p) {
                const MonitorPart& part = rig.view.parts[p];
                if (part.action != MonitorAction::Theme || part.index != i) {
                    continue;
                }
                if (part.kind == MonitorPartKind::Preview) {
                    CHECK_EQ(part.box.x0, x);
                    CHECK_EQ(part.box.y0, 51);
                    CHECK_EQ(part.box.x1, x + 131);
                    CHECK_EQ(part.box.y1, 134);
                    found_preview = true;
                } else if (part.kind == MonitorPartKind::Button) {
                    CHECK_EQ(part.box.x0, x);
                    CHECK_EQ(part.box.y0, 141);
                    CHECK_EQ(part.box.x1, x + 131);
                    CHECK_EQ(part.box.y1, 158);
                    CHECK(std::string(part.text) == kMonitorThemeNames[i]);
                    found_button = true;
                }
            }
            CHECK(found_preview);
            CHECK(found_button);
            on_page += found_preview;
            previews += found_preview;
            buttons += found_button;
        }
        CHECK_EQ(on_page, shown);
        // No other theme shows on the page.
        for (u32 p = 0; p < rig.view.count; ++p) {
            const MonitorPart& part = rig.view.parts[p];
            if (part.action == MonitorAction::Theme) {
                CHECK(part.index >= first && part.index < first + shown);
            }
        }
    }
    CHECK_EQ(previews, kThemes);
    CHECK_EQ(buttons, kThemes);
    CHECK(rig.tab_part(1)->selected);
    bool texts = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        if (std::string(rig.view.parts[i].text) ==
            "Pick a theme here, or step through them with t and T.") {
            texts = true;
        }
    }
    CHECK(texts);
}

void the_settings_tab_takes_its_own_keys() {
    Rig rig;
    rig.open_settings();
    CHECK(key_press(rig.ui, rig.snapshot, 0x2B).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Settings);
    CHECK(key_press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::None);
    CHECK(key_press(rig.ui, rig.snapshot, 0x04).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Settings);

    MonitorRequest request = key_press(rig.ui, rig.snapshot, 0x52);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, kThemes - 1);
    request = key_press(rig.ui, rig.snapshot, 0x51);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 0);
    request = key_press(rig.ui, rig.snapshot, 0x50);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, kThemes - 1);
    request = key_press(rig.ui, rig.snapshot, 0x4F);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 0);

    request = key_press(rig.ui, rig.snapshot, kUsageT);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 1 % kThemes);
    request = key_press(rig.ui, rig.snapshot, kUsageT, kShift);
    CHECK(request.op == MonitorOp::SetTheme);
    CHECK_EQ(request.theme, 0);

    CHECK(key_press(rig.ui, rig.snapshot, 0x29).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    rig.layout();
    CHECK(rig.tab_part(0)->selected);
    rig.open_settings();
    CHECK(key_press(rig.ui, rig.snapshot, kUsage1).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

// The previews draw only inside their boxes, in pens of their own 16 or the
// ramps below them, whatever the active theme.
void the_previews_keep_to_their_pens_and_boxes() {
    for (u32 active = 0; active < kThemes; ++active) {
        Rig rig;
        rig.ui.set_theme(theme_id(active));
        rig.open_settings();
        const std::vector<u8> pens = paint(rig.view);
        MonitorView without = rig.view;
        u32 kept = 0;
        for (u32 i = 0; i < without.count; ++i) {
            if (without.parts[i].kind != MonitorPartKind::Preview) {
                without.parts[kept++] = without.parts[i];
            }
        }
        without.count = kept;
        const std::vector<u8> reference = paint(without);
        for (u32 i = 0; i < rig.view.count; ++i) {
            const MonitorPart& part = rig.view.parts[i];
            if (part.kind != MonitorPartKind::Preview) {
                continue;
            }
            const u32 slot = part.index - rig.view.preview_first;
            CHECK(slot < kPreviewsPerPage);
            const u32 base = kPreviewBase + kPreviewSlots * slot;
            for (i32 y = part.box.y0; y <= part.box.y1; ++y) {
                for (i32 x = part.box.x0; x <= part.box.x1; ++x) {
                    const u8 pen = pen_at(pens, x, y);
                    const bool own = pen >= base && pen < base + kPreviewSlots;
                    // Smoothed text takes whichever pen of the palette is
                    // nearest in colour.
                    const bool smoothed =
                        chrome::smooths_text(chrome::theme_skin(theme_id(part.index)));
                    CHECK(own || smoothed || pen < kPreviewBase);
                }
            }
            bool painted = false;
            for (i32 y = part.box.y0; y <= part.box.y1; ++y) {
                for (i32 x = part.box.x0; x <= part.box.x1; ++x) {
                    painted = painted || pen_at(pens, x, y) >= base;
                }
            }
            CHECK(painted);
        }
        u32 outside = 0;
        for (i32 y = 0; y < static_cast<i32>(kMonitorHeight); ++y) {
            for (i32 x = 0; x < static_cast<i32>(kMonitorWidth); ++x) {
                bool excluded = false;
                for (u32 i = 0; i < rig.view.count; ++i) {
                    const MonitorPart& part = rig.view.parts[i];
                    if (part.kind != MonitorPartKind::Preview) {
                        continue;
                    }
                    excluded = excluded || (x >= part.box.x0 - 3 && x <= part.box.x1 + 3 &&
                                            y >= part.box.y0 - 3 && y <= part.box.y1 + 3);
                }
                if (!excluded && pen_at(pens, x, y) != pen_at(reference, x, y)) {
                    ++outside;
                }
            }
        }
        CHECK_EQ(outside, 0u);
    }
    chrome::set_theme(chrome::Theme::Hombre);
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

    // The warning sits in the same place on the Settings tab.
    rig.open_settings();
    rig.snapshot.theme_failures = 6;
    const MonitorPart* settings_notice = rig.notice();
    CHECK(settings_notice != nullptr);
    CHECK(settings_notice->kind == MonitorPartKind::Notice);
    CHECK_EQ(settings_notice->box.x0, 110);
    CHECK_EQ(settings_notice->box.y0, 299);
    CHECK(click_point(rig, (settings_notice->box.x0 + settings_notice->box.x1) / 2,
                      (settings_notice->box.y0 + settings_notice->box.y1) / 2, 20000)
              .op == MonitorOp::None);
    CHECK(rig.notice() == nullptr);
    rig.open_monitor();
}

void a_failure_before_the_monitor_opened_is_not_shown() {
    Rig rig;
    rig.snapshot.theme_failures = 4;
    rig.layout();
    rig.ui.reset();
    rig.layout();
    CHECK(rig.notice() == nullptr);
}

void the_shipped_themes_paint_their_backdrops_bars_and_tabs() {
    for (const MonitorTheme theme : shipped_themes()) {
        Rig rig;
        rig.ui.set_theme(theme);
        rig.layout();
        CHECK(rig.view.theme == theme);
        const std::vector<u8> pens = paint(rig.view);
        const Rect window = rig.view.parts[0].box;
        const u8 backdrop = theme == MonitorTheme::OS4 ||
                                    theme == MonitorTheme::Elementary
                                ? 4
                                : 0;
        CHECK_EQ(pen_at(pens, 0, 0), backdrop);

        const u8 bar = theme == MonitorTheme::Hombre     ? chrome::kFrameLight
                       : theme == MonitorTheme::Workbench31 ? 3
                       : theme == MonitorTheme::OS4    ? chrome::os4_bar_pen(0, 13, true)
                                                            : chrome::kFrameLight;
        CHECK_EQ(pen_at(pens, window.x0 + 5, window.y0 + 1), bar);

        const u8 tab = theme == MonitorTheme::Hombre       ? chrome::kActiveBar3
                       : theme == MonitorTheme::Workbench31 ? 0
                       : theme == MonitorTheme::OS4    ? chrome::kActiveBar0
                                                            : chrome::kInactiveBar5;
        const MonitorPart* tab_part = rig.view.find(MonitorAction::Tab, 0);
        CHECK(tab_part != nullptr);
        if (tab_part != nullptr) {
            CHECK_EQ(pen_at(pens, tab_part->box.x0 + 3, tab_part->box.y0 + 5), tab);
        }

        const u8 gauge = theme == MonitorTheme::Hombre       ? chrome::kInactiveBar0
                         : theme == MonitorTheme::Workbench31 ? 0
                         : theme == MonitorTheme::OS4    ? chrome::kKnob0
                                                              : chrome::kInactiveBar4;
        const MonitorPart* part = find_kind(rig.view, MonitorPartKind::Gauge);
        CHECK(part != nullptr);
        if (part != nullptr) {
            CHECK_EQ(pen_at(pens, part->box.x0 + 5, part->box.y0 + 5), gauge);
        }
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

// A held current tab looks as it did; a held tab that is not current is
// pressed, in every skin.
void a_held_current_tab_keeps_its_look() {
    for (u32 index = 0; index < kThemes; ++index) {
        Rig rig;
        rig.ui.set_theme(theme_id(index));
        rig.layout();
        const MonitorPart* first = rig.tab_part(0);
        CHECK(first != nullptr);
        const i32 fx = (first->box.x0 + first->box.x1) / 2;
        const i32 fy = (first->box.y0 + first->box.y1) / 2;
        const std::vector<u8> plain = paint(rig.view);
        rig.ui.mouse(MonitorMouse{fx, fy, 1, 0, 0}, rig.snapshot, rig.view);
        rig.layout();
        CHECK(rig.view.find(MonitorAction::Tab, 0)->pressed);
        const std::vector<u8> held = paint(rig.view);
        for (i32 y = first->box.y0; y < first->box.y1; ++y) {
            for (i32 x = first->box.x0; x <= first->box.x1; ++x) {
                CHECK_EQ(pen_at(held, x, y), pen_at(plain, x, y));
            }
        }
        rig.ui.mouse(MonitorMouse{fx, fy, 0, 0, 0}, rig.snapshot, rig.view);
        rig.layout();

        const MonitorPart* second = rig.tab_part(1);
        CHECK(second != nullptr);
        const i32 sx = (second->box.x0 + second->box.x1) / 2;
        const i32 sy = (second->box.y0 + second->box.y1) / 2;
        rig.ui.mouse(MonitorMouse{sx, sy, 1, 0, 1000}, rig.snapshot, rig.view);
        rig.layout();
        CHECK(rig.view.find(MonitorAction::Tab, 1)->pressed);
        const std::vector<u8> pressed = paint(rig.view);
        u32 changed = 0;
        for (i32 y = second->box.y0; y < second->box.y1; ++y) {
            for (i32 x = second->box.x0; x <= second->box.x1; ++x) {
                changed += pen_at(pressed, x, y) != pen_at(plain, x, y);
            }
        }
        CHECK(changed != 0);
        rig.ui.mouse(MonitorMouse{sx, sy, 0, 0, 1000}, rig.snapshot, rig.view);
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

void the_warning_is_painted_in_each_shipped_theme() {
    for (const MonitorTheme theme : shipped_themes()) {
        Rig rig;
        rig.ui.set_theme(theme);
        rig.layout();
        rig.snapshot.theme_failures = 1;
        const MonitorPart* notice = rig.notice();
        CHECK(notice != nullptr);
        const std::vector<u8> pens = paint(rig.view);
        const u8 corner = theme == MonitorTheme::Hombre       ? chrome::kFrameLight
                          : theme == MonitorTheme::Workbench31 ? 1
                          : theme == MonitorTheme::OS4    ? chrome::kFrameDark
                                                               : chrome::kFrameDark;
        CHECK_EQ(pen_at(pens, notice->box.x0 + (theme == MonitorTheme::Elementary ? 4 : 0),
                        notice->box.y0),
                 corner);
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

bool same_layout(const MonitorView& a_view, const MonitorView& b_view) {
    if (a_view.count != b_view.count) {
        return false;
    }
    for (u32 i = 0; i < a_view.count && i < MonitorView::kMaxParts; ++i) {
        const MonitorPart& a = a_view.parts[i];
        const MonitorPart& b = b_view.parts[i];
        const bool chosen = a.kind == MonitorPartKind::Preview ||
                            (a.kind == MonitorPartKind::Button &&
                             a.action == MonitorAction::Theme);
        const bool same = a.kind == b.kind && a.action == b.action && a.index == b.index &&
                          a.box.x0 == b.box.x0 && a.box.y0 == b.box.y0 &&
                          a.box.x1 == b.box.x1 && a.box.y1 == b.box.y1 &&
                          a.knob.x0 == b.knob.x0 && a.knob.y0 == b.knob.y0 &&
                          a.knob.x1 == b.knob.x1 && a.knob.y1 == b.knob.y1 &&
                          (chosen || a.selected == b.selected);
        if (!same) {
            return false;
        }
    }
    return true;
}

void every_theme_lays_the_parts_out_alike() {
    MonitorView first;
    for (u32 index = 0; index < kThemes; ++index) {
        Rig rig;
        rig.ui.set_theme(theme_id(index));
        rig.layout();
        if (index == 0) {
            first = rig.view;
            continue;
        }
        CHECK(same_layout(first, rig.view));
    }
    // The Settings tab shows the page of the active theme, so the themes of
    // the first page lay it out alike.
    MonitorView settings;
    for (u32 index = 0; index < kThemes && index < kPreviewsPerPage; ++index) {
        Rig rig;
        rig.ui.set_theme(theme_id(index));
        rig.open_settings();
        if (index == 0) {
            settings = rig.view;
            continue;
        }
        CHECK(same_layout(settings, rig.view));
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

// FNV-1a over the bytes of a pen buffer or the words of a palette.
u32 fnv_step(u32 hash, u32 byte) {
    return (hash ^ (byte & 0xFF)) * 16777619u;
}

u32 hash_pens(const std::vector<u8>& pens) {
    u32 hash = 2166136261u;
    for (const u8 pen : pens) {
        hash = fnv_step(hash, pen);
    }
    return hash;
}

u32 hash_palette(const u32 (&rgb)[256]) {
    u32 hash = 2166136261u;
    for (const u32 colour : rgb) {
        for (u32 shift = 0; shift < 32; shift += 8) {
            hash = fnv_step(hash, colour >> shift);
        }
    }
    return hash;
}

// One full monitor frame as the monitor paints it, with the system's pen
// colours or the default ones.
struct Frame {
    u32 pens_hash;
    u32 palette_hash;
};

Frame full_frame(const MonitorView& view, const u32* pen_rgb) {
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0xAB);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    bitmap.set_theme(view.theme, pen_rgb, view.preview_first);
    paint_monitor(bitmap.surface(), view);
    u32 rgb[256];
    monitor_palette(rgb, view.theme, pen_rgb, view.preview_first);
    return Frame{hash_pens(pens), hash_palette(rgb)};
}

// The twelve DrawInfo pen colours of a screen whose palette was changed in
// Preferences, in the order of the pens.
constexpr u32 kCustomPenRgb[chrome::kDrawInfoPens] = {
    0x203040, 0xF0F0E0, 0x101010, 0xE8E0C0, 0x303028, 0x4060A0,
    0xFFFFFF, 0xC0B090, 0xFFE080, 0x802020, 0xE0E0E0, 0x60A060,
};

// Each shipped theme on both tabs, with the default pens and with a custom
// pen set. The hashes cover every pen of the 640x400 buffer and the whole
// 256-colour palette, so any change to a painter or a colour shows. A
// golden is named by the theme's prefs name, which the generated names
// resolve, not by a place in the list.
struct FrameGolden {
    const char* prefs;
    const char* tab;
    bool custom;
    u32 pens_hash;
    u32 palette_hash;
};

const FrameGolden kFrameGoldens[] = {
    {"hombre", "monitor", false, 0x19bf3eb3, 0x4c368531},
    {"hombre", "monitor", true, 0x19bf3eb3, 0x8e2e4287},
    {"hombre", "settings", false, 0xfaf4df60, 0x4c368531},
    {"hombre", "settings", true, 0xe2c0b134, 0x8e2e4287},
    {"workbench31", "monitor", false, 0xc3b17d5d, 0x90b1a545},
    {"workbench31", "monitor", true, 0xc3b17d5d, 0xc6758e5d},
    {"workbench31", "settings", false, 0x83cb7ac0, 0x90b1a545},
    {"workbench31", "settings", true, 0xe98aba06, 0xc6758e5d},
    {"os4", "monitor", false, 0xea091ab0, 0xec87ba04},
    {"os4", "monitor", true, 0x7f7a62ab, 0xc20b1940},
    {"os4", "settings", false, 0xa0f72570, 0xec87ba04},
    {"os4", "settings", true, 0x83040996, 0xc20b1940},
    {"elementary", "monitor", false, 0xe068ac72, 0xaa7e9c3c},
    {"elementary", "monitor", true, 0xdd0b9c3f, 0x64784d7e},
    {"elementary", "settings", false, 0xeed586a5, 0xaa7e9c3c},
    {"elementary", "settings", true, 0xf08a58b4, 0x64784d7e},
};

// The page buttons and their number are all that more themes add to a
// frame of the Settings tab; the goldens are of the frame without them.
bool is_page_control(const MonitorPart& part) {
    return part.action == MonitorAction::PreviewPage ||
           (part.kind == MonitorPartKind::Text && part.box.x0 >= 520 && part.box.y0 >= 174 &&
            part.box.y1 <= 191);
}

MonitorView without_page_controls(const MonitorView& view) {
    MonitorView kept = view;
    kept.count = 0;
    for (u32 i = 0; i < view.count; ++i) {
        if (!is_page_control(view.parts[i])) {
            kept.parts[kept.count++] = view.parts[i];
        }
    }
    return kept;
}

void the_monitor_frames_of_every_shipped_theme_keep_their_pixels_and_palettes() {
    // The first page's previews are in every frame's palette, and so are the
    // shipped themes only where they are the first four in their order.
    for (u32 i = 0; i < 4; ++i) {
        if (test::theme_index(test::kShippedPrefs[i]) != i) {
            std::printf("test_monitor_themes: frame goldens skipped, the shipped themes "
                        "are not the first page\n");
            return;
        }
    }
    u32 mismatches = 0;
    for (const FrameGolden& golden : kFrameGoldens) {
        const bool settings = std::strcmp(golden.tab, "settings") == 0;
        Rig rig;
        rig.ui.set_theme(test::theme_named(golden.prefs));
        if (settings) {
            rig.open_settings();
        } else {
            rig.layout();
        }
        const MonitorView view = without_page_controls(rig.view);
        const Frame frame = full_frame(view, golden.custom ? kCustomPenRgb : nullptr);
        if (golden.pens_hash != frame.pens_hash || golden.palette_hash != frame.palette_hash) {
            std::printf("    {\"%s\", \"%s\", %s, 0x%08x, 0x%08x},\n", golden.prefs, golden.tab,
                        golden.custom ? "true" : "false", static_cast<unsigned>(frame.pens_hash),
                        static_cast<unsigned>(frame.palette_hash));
            std::fflush(stdout);
            ++mismatches;
        }
        // The pen colours the preferences name change the palette.
        if (golden.custom) {
            const Frame plain = full_frame(view, nullptr);
            CHECK(frame.palette_hash != plain.palette_hash);
        }
    }
    CHECK_EQ(mismatches, 0u);
    chrome::set_theme(chrome::Theme::Hombre);
}

}

int main() {
    the_monitor_opens_on_the_first_tab_with_four_tabs();
    t_and_T_pick_the_next_and_previous_theme();
    a_click_on_a_tab_opens_it();
    a_preview_picks_a_theme_and_a_drag_off_does_nothing();
    a_dialog_hides_the_tabs_from_the_pointer();
    the_settings_tab_holds_the_previews_and_their_buttons();
    the_settings_tab_takes_its_own_keys();
    the_previews_keep_to_their_pens_and_boxes();
    the_warning_shows_after_a_failed_save();
    a_failure_before_the_monitor_opened_is_not_shown();
    the_shipped_themes_paint_their_backdrops_bars_and_tabs();
    a_held_current_tab_keeps_its_look();
    the_warning_is_painted_in_each_shipped_theme();
    every_theme_lays_the_parts_out_alike();
    the_monitor_paint_does_not_follow_the_system_theme();
    font_one_is_six_pixels_wide();
    a_failure_after_the_monitor_closed_is_not_shown();
    a_short_elementary_knob_is_a_bar();
    the_monitor_frames_of_every_shipped_theme_keep_their_pixels_and_palettes();
    the_elementary_bar_is_square_where_the_frame_is();
    return check::finish("test_monitor_themes");
}
