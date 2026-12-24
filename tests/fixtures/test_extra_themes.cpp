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

#include "libs/chrome/chrome_paint.hpp"
#include "libs/chrome/chrome_skins.hpp"
#include "libs/chrome/nine_slice.hpp"
#include "libs/chrome_palette.hpp"
#include "libs/chrome_theme.hpp"
#include "monitor/bitmap_surface.hpp"
#include "monitor/monitor_paint.hpp"
#include "monitor/monitor_prefs.hpp"
#include "monitor/monitor_snapshot.hpp"
#include "monitor/monitor_ui.hpp"
#include "tests/check.hpp"

// The pictures build on the NineSlice declared above.
#include "chrome_themes.hpp"

#include <array>
#include <cstring>
#include <string>
#include <vector>

// Checks of a build that holds the three themes of tests/fixtures/themes
// next to the shipped four: midnight (the Elementary skin with dark bars, a
// picture of its own and an alias), dusk (the Hombre skin that shifts) and
// slate (the OS4 skin that stays fixed). The themes are named through the
// generated list; nothing else in the build knows them.

using namespace hombre;

namespace {

using chrome::Theme;

constexpr u32 kSeven = 7;
constexpr u8 kUsage2 = 0x1F;

u32 index_of(Theme theme) { return static_cast<u32>(theme); }

MonitorRequest key_press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage) {
    std::array<u8, 8> down{};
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

    Rig() {
        snapshot.uptime_us = 1000000;
        snapshot.cpu_count = 1;
        snapshot.cpus[0] = MonitorCpu{0, true, 0};
        snapshot.task_cores = 1;
        ui.reset();
        key_press(ui, snapshot, kUsage2);
        layout();
    }

    void layout() { ui.layout(snapshot, view); }
};

void the_themes_come_in_order_after_the_shipped_four() {
    CHECK_EQ(chrome::kThemeCount, kSeven);
    CHECK_EQ(index_of(Theme::Hombre), 0u);
    CHECK_EQ(index_of(Theme::Workbench31), 1u);
    CHECK_EQ(index_of(Theme::OS4), 2u);
    CHECK_EQ(index_of(Theme::Elementary), 3u);
    CHECK_EQ(index_of(Theme::Midnight), 4u);
    CHECK_EQ(index_of(Theme::Dusk), 5u);
    CHECK_EQ(index_of(Theme::Slate), 6u);
    CHECK(chrome::kDefaultTheme == Theme::Hombre);
    CHECK(chrome::theme_skin(Theme::Midnight) == chrome::Skin::Elementary);
    CHECK(chrome::theme_skin(Theme::Dusk) == chrome::Skin::Hombre);
    CHECK(chrome::theme_skin(Theme::Slate) == chrome::Skin::OS4);
    CHECK(chrome::theme_follow(Theme::Midnight) == chrome::Follow::Shift);
    CHECK(chrome::theme_follow(Theme::Dusk) == chrome::Follow::Shift);
    CHECK(chrome::theme_follow(Theme::Slate) == chrome::Follow::Fixed);
}

chrome::Theme parse(const char* text) {
    return monitor_prefs::parse_theme(text, static_cast<u32>(std::strlen(text)));
}

void the_names_and_the_alias_round_trip() {
    CHECK(std::string(theme_names::kShown[4]) == "Midnight");
    CHECK(std::string(theme_names::kShown[5]) == "Dusk");
    CHECK(std::string(theme_names::kShown[6]) == "Slate");
    CHECK(std::string(kMonitorThemeNames[6]) == "Slate");
    for (u32 i = 4; i < kSeven; ++i) {
        const Theme theme = static_cast<Theme>(i);
        char line[40]{};
        const u32 bytes = monitor_prefs::format_theme(theme, line, sizeof line);
        CHECK(bytes != 0);
        CHECK(parse(line) == theme);
        CHECK(parse(monitor_prefs::kFile[i]) == theme);
    }
    CHECK(std::string(monitor_prefs::kFile[4]) == "theme=midnight\n");
    CHECK(parse("theme=midnight") == Theme::Midnight);
    CHECK(parse("theme=MIDNITE") == Theme::Midnight);
    CHECK(parse(" theme = midnite \r\n") == Theme::Midnight);
    CHECK(parse("theme=dusk") == Theme::Dusk);
    CHECK(parse("theme=Slate") == Theme::Slate);
    CHECK(parse("theme=midnightx") == chrome::kDefaultTheme);
    // The alias is listed once, for the one theme, and is not written.
    u32 aliases = 0;
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr;
         ++alias) {
        ++aliases;
        CHECK(std::string(alias->name) == "midnite");
        CHECK_EQ(static_cast<u32>(alias->theme), index_of(Theme::Midnight));
    }
    CHECK_EQ(aliases, 1u);
    // The shipped names still read as they did.
    CHECK(parse("theme=os4") == Theme::OS4);
    CHECK(parse("theme=workbench31") == Theme::Workbench31);
}

void the_override_picture_reaches_only_its_theme() {
    const chrome::ThemePictures& elementary = chrome::kThemePictures[index_of(Theme::Elementary)];
    const chrome::ThemePictures& midnight = chrome::kThemePictures[index_of(Theme::Midnight)];
    const chrome::NineSlice& own = midnight.elementary.bar_active;
    CHECK(&own != &elementary.elementary.bar_active);
    CHECK_EQ(static_cast<u32>(own.width), 1u);
    CHECK_EQ(static_cast<u32>(own.height), 3u);
    CHECK_EQ(static_cast<u32>(own.pixels[0]), 6u);
    CHECK_EQ(static_cast<u32>(own.pixels[1]), 7u);
    CHECK_EQ(static_cast<u32>(own.pixels[2]), 8u);
    // The size and the slices of the skin's picture stay.
    CHECK_EQ(static_cast<u32>(own.width), static_cast<u32>(elementary.elementary.bar_active.width));
    CHECK_EQ(static_cast<u32>(own.height),
             static_cast<u32>(elementary.elementary.bar_active.height));
    CHECK_EQ(static_cast<u32>(elementary.elementary.bar_active.pixels[0]), 1u);
    // Every other picture of midnight is the skin's own, and the themes of
    // the other skins keep theirs.
    CHECK(&midnight.elementary.bar_inactive == &elementary.elementary.bar_inactive);
    CHECK(&midnight.elementary.field == &elementary.elementary.field);
    CHECK(&chrome::kThemePictures[index_of(Theme::Dusk)].elementary.bar_active ==
          &elementary.elementary.bar_active);
    CHECK(&chrome::kThemePictures[index_of(Theme::Slate)].os4.bar_active ==
          &chrome::kThemePictures[index_of(Theme::OS4)].os4.bar_active);
    CHECK(&chrome::kThemePictures[index_of(Theme::Dusk)].hombre.bar_active ==
          &chrome::kThemePictures[index_of(Theme::Hombre)].hombre.bar_active);
    // A look of the theme resolves to its set, as the painters see it.
    const chrome::ThemePictures& seen =
        chrome::pictures(chrome::Look{8, static_cast<u8>(Theme::Midnight)});
    CHECK_EQ(static_cast<u32>(seen.elementary.bar_active.pixels[0]), 6u);
    const chrome::ThemePictures& plain =
        chrome::pictures(chrome::Look{8, static_cast<u8>(Theme::Elementary)});
    CHECK_EQ(static_cast<u32>(plain.elementary.bar_active.pixels[0]), 1u);
}

u32 luma(u32 colour) {
    return (54 * ((colour >> 16) & 0xFF) + 183 * ((colour >> 8) & 0xFF) +
            19 * (colour & 0xFF)) >> 8;
}

u32 apart(u32 one, u32 other) {
    const u32 a = luma(one);
    const u32 b = luma(other);
    return a > b ? a - b : b - a;
}

// A fixed theme skips the legibility rules, so its own colours have to be
// legible: every ink the monitor draws stands clear of the bars and
// surfaces it is drawn on, as far as the rules of the shifting themes ask.
void a_fixed_theme_keeps_its_inks_clear_of_their_grounds() {
    const auto index = [](u8 pen) { return pen - chrome::kDerivedBase; };
    for (u32 theme_index = 0; theme_index < kSeven; ++theme_index) {
        const Theme theme = static_cast<Theme>(theme_index);
        if (chrome::theme_follow(theme) != chrome::Follow::Fixed) {
            continue;
        }
        u32 table[chrome::kDerivedCount]{};
        chrome::monitor_theme_palette(theme, nullptr, table);
        const u32 title = table[index(chrome::kTitleActive)];
        // The title is drawn over the bar from its first to its last step.
        for (u32 bar = 0; bar <= 6; ++bar) {
            CHECK(apart(title, table[index(chrome::kActiveBar0) + bar]) >= 96);
        }
        const u32 inactive = table[index(chrome::kTitleInactive)];
        for (u32 bar = 0; bar <= 5; ++bar) {
            CHECK(apart(inactive, table[index(chrome::kInactiveBar0) + bar]) >= 64);
            CHECK(apart(table[index(chrome::kFrameDark)],
                        table[index(chrome::kInactiveBar0) + bar]) >= 96);
        }
        const u32 lit = table[index(chrome::kMenuLitPen)];
        CHECK(apart(lit, table[index(chrome::kActiveBar2)]) >= 96);
        CHECK(apart(lit, table[index(chrome::kActiveBar4)]) >= 96);
        const u32 tab = table[index(chrome::kActiveBar7)];
        CHECK(apart(tab, table[index(chrome::kActiveBar0)]) >= 96);
        CHECK(apart(tab, table[index(chrome::kActiveBar2)]) >= 96);
        for (const u8 ink : {chrome::kCloseRing, chrome::kCloseFill}) {
            CHECK(apart(table[index(ink)], table[index(chrome::kInactiveBar2)]) >= 64);
        }
    }
}

void the_palettes_are_the_themes_own() {
    const auto index = [](u8 pen) { return pen - chrome::kDerivedBase; };
    const u32 pens[chrome::kDrawInfoPens] = {
        0x201000, 0x000000, 0x201000, 0xFFF8E0, 0x201000, 0xC06030,
        0x201000, 0xC8B080, 0xFFFFFF, 0x201000, 0xFFF8E0, 0x000000,
    };
    const u32* midnight = chrome::theme_table(Theme::Midnight);
    const u32* elementary = chrome::theme_table(Theme::Elementary);
    CHECK_EQ(midnight[index(chrome::kActiveBar0)], 0x33406Bu);
    CHECK(luma(midnight[index(chrome::kActiveBar0)]) <
          luma(elementary[index(chrome::kActiveBar0)]));
    CHECK(luma(midnight[index(chrome::kActiveBar7)]) < 40);
    // What midnight does not name comes from the base.
    CHECK_EQ(midnight[index(chrome::kCloseFill)], elementary[index(chrome::kCloseFill)]);
    CHECK_EQ(midnight[index(chrome::kKnob0)], elementary[index(chrome::kKnob0)]);
    CHECK_EQ(chrome::monitor_colours(Theme::Midnight).backdrop,
             chrome::monitor_colours(Theme::Elementary).backdrop);

    const u32* dusk = chrome::theme_table(Theme::Dusk);
    CHECK_EQ(dusk[index(chrome::kScreenBar0)], 0x4A3F6Bu);
    CHECK_EQ(dusk[index(chrome::kActiveBar0)], 0xB79AE0u);
    CHECK_EQ(dusk[index(chrome::kTitleInactive)], 0x4A4260u);

    const u32* slate = chrome::theme_table(Theme::Slate);
    CHECK_EQ(slate[index(chrome::kActiveBar7)], 0x2D3E58u);
    CHECK_EQ(chrome::monitor_colours(Theme::Slate).backdrop, 0x3E4C5Fu);
    CHECK_EQ(chrome::monitor_colours(Theme::Slate).shadow, 0x8E939Bu);
    CHECK_EQ(chrome::monitor_theme_backdrop(Theme::Slate, nullptr), 0x3E4C5Fu);

    for (const Theme theme : {Theme::Midnight, Theme::Dusk}) {
        const u32* table = chrome::theme_table(theme);
        u32 bare[chrome::kDerivedCount]{};
        u32 followed[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, nullptr, bare);
        chrome::theme_palette(theme, pens, followed);
        CHECK_EQ(std::memcmp(bare, table, sizeof bare), 0);
        CHECK(std::memcmp(followed, table, sizeof followed) != 0);
        // Whatever the pens, the ink of the frames stays clear of the bars
        // it is drawn over.
        for (const u8 bar : {chrome::kInactiveBar0, chrome::kInactiveBar5}) {
            const u32 a = luma(followed[index(chrome::kFrameDark)]);
            const u32 b = luma(followed[index(bar)]);
            CHECK((a > b ? a - b : b - a) >= 96);
        }
    }
    u32 fixed[chrome::kDerivedCount]{};
    chrome::theme_palette(Theme::Slate, pens, fixed);
    CHECK_EQ(std::memcmp(fixed, slate, sizeof fixed), 0);
    u32 monitor[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(Theme::Slate, pens, monitor);
    CHECK_EQ(std::memcmp(monitor, slate, sizeof monitor), 0);
    // The three themes differ from each other and from the shipped four.
    for (u32 a = 0; a < kSeven; ++a) {
        for (u32 b = a + 1; b < kSeven; ++b) {
            const u32* one = chrome::theme_table(static_cast<Theme>(a));
            const u32* other = chrome::theme_table(static_cast<Theme>(b));
            // Hombre and Workbench 3.1 share their window colours.
            if (a == index_of(Theme::Hombre) && b == index_of(Theme::Workbench31)) {
                continue;
            }
            CHECK(std::memcmp(one, other, chrome::kDerivedCount * sizeof(u32)) != 0);
        }
    }
}

u8 pen_at(const std::vector<u8>& pens, i32 x, i32 y) {
    return pens[static_cast<usize>(y) * kMonitorWidth + static_cast<usize>(x)];
}

void the_second_page_shows_the_three_extra_themes() {
    Rig rig;
    CHECK(rig.ui.preview_pages().paged());
    CHECK_EQ(rig.ui.preview_pages().pages(), 2u);
    CHECK_EQ(rig.view.preview_first, 0u);
    CHECK(rig.view.find(MonitorAction::PreviewPage, 0) != nullptr);
    CHECK(rig.view.find(MonitorAction::PreviewPage, 1) != nullptr);
    u32 previews = 0;
    for (u32 i = 0; i < rig.view.count; ++i) {
        previews += rig.view.parts[i].kind == MonitorPartKind::Preview;
    }
    CHECK_EQ(previews, 4u);

    // Picking midnight turns to the second page, where it takes slot 0.
    const MonitorRequest request = key_press(rig.ui, rig.snapshot, 0x4F);
    CHECK(request.op == MonitorOp::SetTheme);
    for (u32 i = 0; i < kSeven; ++i) {
        rig.ui.set_theme(static_cast<MonitorTheme>(i));
        rig.layout();
        CHECK_EQ(static_cast<u32>(rig.view.preview_first), i < 4 ? 0u : 4u);
    }
    rig.ui.set_theme(Theme::Midnight);
    rig.layout();
    CHECK_EQ(static_cast<u32>(rig.view.preview_first), 4u);
    u32 shown = 0;
    bool number = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        const MonitorPart& part = rig.view.parts[i];
        if (part.kind == MonitorPartKind::Text && std::string(part.text) == "2/2") {
            number = true;
        }
        if (part.action != MonitorAction::Theme) {
            continue;
        }
        const u32 slot = part.index - 4;
        CHECK(part.index >= 4 && part.index < kSeven);
        const i32 x = 26 + 152 * static_cast<i32>(slot);
        CHECK_EQ(part.box.x0, x);
        CHECK_EQ(part.box.x1, x + 131);
        if (part.kind == MonitorPartKind::Preview) {
            CHECK_EQ(part.box.y0, 51);
            CHECK_EQ(part.box.y1, 134);
            ++shown;
        } else {
            CHECK_EQ(part.box.y0, 141);
            CHECK(std::string(part.text) == theme_names::kShown[part.index]);
        }
        CHECK_EQ(part.selected, part.index == index_of(Theme::Midnight));
    }
    CHECK(number);
    CHECK_EQ(shown, 3u);
    // The step keys cross the pages and wrap.
    rig.ui.set_theme(Theme::Slate);
    CHECK_EQ(key_press(rig.ui, rig.snapshot, 0x17).theme, 0);
    CHECK_EQ(rig.ui.preview_first(), 0u);
}

// The palette of a page holds the colours of its themes in its first slots,
// the fourth slot stays black, and nothing between the previews and the
// chrome pens is written, whatever theme is active.
void the_palette_of_the_second_page_holds_its_themes() {
    for (u32 active = 0; active < kSeven; ++active) {
        u32 rgb[256];
        monitor_palette(rgb, static_cast<Theme>(active), nullptr, 4);
        for (u32 slot = 0; slot < 3; ++slot) {
            const Theme theme = static_cast<Theme>(4 + slot);
            u32 table[chrome::kDerivedCount]{};
            chrome::monitor_theme_palette(theme, nullptr, table);
            const u32 base = kPreviewBase + kPreviewSlots * slot;
            CHECK_EQ(rgb[base], table[chrome::kFrameDark - chrome::kDerivedBase]);
            CHECK_EQ(rgb[base + 4], table[chrome::kActiveBar0 - chrome::kDerivedBase]);
            CHECK_EQ(rgb[base + 6], table[chrome::kActiveBar4 - chrome::kDerivedBase]);
            CHECK_EQ(rgb[base + 13], table[chrome::kTrack - chrome::kDerivedBase]);
        }
        for (u32 pen = kPreviewBase + 3 * kPreviewSlots; pen < chrome::kScreenBar0; ++pen) {
            CHECK_EQ(rgb[pen], 0u);
        }
        // Slate shows its own backdrop in the pen of its previews.
        CHECK_EQ(rgb[kPreviewBase + 2 * kPreviewSlots + 14],
                 chrome::monitor_theme_backdrop(Theme::Slate, nullptr));
        CHECK_EQ(rgb[kPreviewBase + 14], chrome::monitor_theme_backdrop(Theme::Midnight, nullptr));
        // Dusk has no backdrop of its own: it takes the monitor's pen 0.
        CHECK_EQ(rgb[kPreviewBase + kPreviewSlots + 14], rgb[0]);
    }
}

// Paint the second page into a pen buffer, for every active theme: each
// preview draws something, in the pens below the chrome range, in its own
// slot's pens or the ramps and base pens of the palette. Only the smoothed
// text of the anti-aliasing skins takes the nearest colour of the whole
// palette, chrome pens included, and a little of it at that.
void the_second_page_paints_inside_the_pen_ceiling() {
    for (u32 active = 0; active < kSeven; ++active) {
        Rig rig;
        rig.ui.set_theme(static_cast<MonitorTheme>(active));
        rig.ui.set_theme(static_cast<MonitorTheme>(4));
        rig.layout();
        CHECK_EQ(static_cast<u32>(rig.view.preview_first), 4u);
        rig.view.theme = static_cast<MonitorTheme>(active);
        std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0);
        BitmapSurface bitmap;
        bitmap.init(pens.data());
        bitmap.set_theme(rig.view.theme, nullptr, rig.view.preview_first);
        paint_monitor(bitmap.surface(), rig.view);
        u32 previews = 0;
        for (u32 i = 0; i < rig.view.count; ++i) {
            const MonitorPart& part = rig.view.parts[i];
            if (part.kind != MonitorPartKind::Preview) {
                continue;
            }
            ++previews;
            const bool smooths =
                chrome::smooths_text(chrome::theme_skin(static_cast<Theme>(part.index)));
            const u32 slot = part.index - rig.view.preview_first;
            const u32 base = kPreviewBase + kPreviewSlots * slot;
            const u32 area = static_cast<u32>((part.box.x1 - part.box.x0 + 1) *
                                              (part.box.y1 - part.box.y0 + 1));
            u32 own = 0;
            u32 chrome_pens = 0;
            for (i32 y = part.box.y0; y <= part.box.y1; ++y) {
                for (i32 x = part.box.x0; x <= part.box.x1; ++x) {
                    const u8 pen = pen_at(pens, x, y);
                    chrome_pens += pen >= chrome::kScreenBar0;
                    own += pen >= base && pen < base + kPreviewSlots;
                    const bool other_slot =
                        pen >= kPreviewBase && pen < chrome::kScreenBar0 &&
                        (pen < base || pen >= base + kPreviewSlots);
                    CHECK(!other_slot || smooths);
                }
            }
            CHECK(own > area / 4);
            CHECK(smooths ? chrome_pens < area / 10 : chrome_pens == 0);
        }
        CHECK_EQ(previews, 3u);
        // The place of a fourth preview that is not there is left alone.
        for (i32 y = 51; y <= 134; ++y) {
            for (i32 x = 26 + 152 * 3; x <= 26 + 152 * 3 + 131; ++x) {
                const u8 pen = pen_at(pens, x, y);
                CHECK(pen < kPreviewBase || pen >= kPreviewBase + 3 * kPreviewSlots);
            }
        }
    }
}

// Ramps of any active theme stop below the preview pens: the colours the
// previews hold are intact after the palette is built.
void no_ramp_reaches_the_preview_pens() {
    for (u32 active = 0; active < kSeven; ++active) {
        for (u32 first = 0; first < kSeven; first += kPreviewsPerPage) {
            u32 rgb[256];
            monitor_palette(rgb, static_cast<Theme>(active), nullptr, first);
            const u32 shown = kSeven - first < kPreviewsPerPage ? kSeven - first : kPreviewsPerPage;
            for (u32 slot = 0; slot < shown; ++slot) {
                const Theme theme = static_cast<Theme>(first + slot);
                u32 table[chrome::kDerivedCount]{};
                chrome::monitor_theme_palette(theme, nullptr, table);
                const u32 base = kPreviewBase + kPreviewSlots * slot;
                for (u32 s = 0; s < 14; ++s) {
                    u8 source = kPreviewSlotSource[s];
                    if (chrome::theme_skin(theme) == chrome::Skin::Classic && s == 0) {
                        source = chrome::kTitleInactive;
                    }
                    CHECK_EQ(rgb[base + s], table[source - chrome::kDerivedBase]);
                }
            }
        }
    }
}

}

int main() {
    the_themes_come_in_order_after_the_shipped_four();
    the_names_and_the_alias_round_trip();
    the_override_picture_reaches_only_its_theme();
    the_palettes_are_the_themes_own();
    a_fixed_theme_keeps_its_inks_clear_of_their_grounds();
    the_second_page_shows_the_three_extra_themes();
    the_palette_of_the_second_page_holds_its_themes();
    the_second_page_paints_inside_the_pen_ceiling();
    no_ramp_reaches_the_preview_pens();
    return check::finish("test_extra_themes");
}
