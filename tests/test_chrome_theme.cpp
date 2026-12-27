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
#include "libs/chrome/chrome_skins.hpp"
#include "libs/chrome/nine_slice.hpp"
#include "libs/chrome_palette.hpp"
#include "libs/chrome_theme.hpp"
#include "monitor/bitmap_surface.hpp"
#include "theme_lookup.hpp"

// The pictures build on the NineSlice declared above.
#include "chrome_themes.hpp"

#include <cstring>

using namespace hombre;

namespace {

void the_default_theme_has_id_zero() {
    CHECK(chrome::theme() == chrome::kDefaultTheme);
    CHECK_EQ(static_cast<u32>(chrome::theme()), 0u);
    CHECK_EQ(static_cast<u32>(chrome::kDefaultTheme), 0u);
    CHECK(chrome::kDefaultTheme == chrome::Theme::Hombre);
}

// A theme's skin is its own from depth 5 on and Classic below; the shipped
// themes hold the skins they shipped with.
void every_theme_and_depth_has_its_skin() {
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        for (u32 depth = 1; depth <= 8; ++depth) {
            const chrome::Skin expected =
                depth < 5 ? chrome::Skin::Classic : chrome::theme_skin(theme);
            CHECK(chrome::skin_of(theme, depth) == expected);
        }
    }
    struct Shipped {
        const char* prefs;
        chrome::Skin skin;
    };
    const Shipped shipped[] = {
        {"hombre", chrome::Skin::Hombre},
        {"workbench31", chrome::Skin::Classic},
        {"os4", chrome::Skin::OS4},
        {"elementary", chrome::Skin::Elementary},
    };
    for (const Shipped& one : shipped) {
        const chrome::Theme theme = test::theme_named(one.prefs);
        CHECK(chrome::theme_skin(theme) == one.skin);
        for (u32 depth = 1; depth <= 8; ++depth) {
            CHECK(chrome::skin_of(theme, depth) ==
                  (depth < 5 ? chrome::Skin::Classic : one.skin));
        }
    }
}

void the_theme_can_be_set_and_read_back() {
    chrome::set_theme(chrome::Theme::Elementary);
    CHECK(chrome::theme() == chrome::Theme::Elementary);
    CHECK(chrome::skin_for_depth(8) == chrome::Skin::Elementary);
    CHECK(chrome::skin_for_depth(4) == chrome::Skin::Classic);
    chrome::set_theme(chrome::Theme::Hombre);
    CHECK(chrome::theme() == chrome::Theme::Hombre);
    CHECK(chrome::skin_for_depth(8) == chrome::Skin::Hombre);
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        chrome::set_theme(theme);
        CHECK(chrome::theme() == theme);
        CHECK(chrome::skin_for_depth(8) == chrome::theme_skin(theme));
        CHECK(chrome::skin_for_depth(4) == chrome::Skin::Classic);
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

void the_skins_round_their_corners_and_cast_shadows() {
    CHECK(!chrome::has_rounded_corners(chrome::Skin::Classic));
    CHECK(chrome::has_rounded_corners(chrome::Skin::Hombre));
    CHECK(!chrome::has_rounded_corners(chrome::Skin::OS4));
    CHECK(chrome::has_rounded_corners(chrome::Skin::Elementary));
    CHECK(!chrome::has_shadow(chrome::Skin::Classic));
    CHECK(chrome::has_shadow(chrome::Skin::Hombre));
    CHECK(chrome::has_shadow(chrome::Skin::OS4));
    CHECK(chrome::has_shadow(chrome::Skin::Elementary));
    CHECK_EQ(static_cast<u32>(chrome::corner_inset_rows(chrome::Skin::Hombre)), 3u);
    CHECK_EQ(static_cast<u32>(chrome::corner_inset_rows(chrome::Skin::Elementary)), 5u);
    CHECK_EQ(static_cast<u32>(chrome::corner_insets(chrome::Skin::Hombre)[0]), 3u);
    CHECK_EQ(static_cast<u32>(chrome::corner_insets(chrome::Skin::Elementary)[0]), 5u);
}

constexpr u32 kOs4Pens[chrome::kDerivedCount] = {
    0xF4F3F1, 0xE9E7E4, 0xDDDBD8, 0xCFCDCA,
    0xF0EEEA, 0x000000, 0x000000, 0x6A6865,
    0xC4D9F5, 0xABC7EE, 0x92B4E6, 0x79A0DB, 0x5E8ACB, 0x527EC0, 0x4671B4, 0x2D5193,
    0xF7F5F2, 0xF2F0EC, 0xECE9E5, 0xDAD9D7, 0xCFCFCF, 0xC4C4C5,
    0x1B2040, 0xFFFFFF, 0xE02828, 0xA02020,
    0xF6F6F6, 0xDEDEDE, 0xBABABC, 0x8C8C90, 0x000000, 0x4A4C5C,
};

constexpr u32 kElementaryPens[chrome::kDerivedCount] = {
    0x3B3B3B, 0x353535, 0x2F2F2F, 0x292929,
    0xFFFFFF, 0x333333, 0xFFFFFF, 0x68696B,
    0xF4F4F4, 0xECECEC, 0xE2E2E2, 0x64BAFF, 0x3689E6, 0x2A77D4, 0x0D52BF, 0x002E99,
    0xFFFFFF, 0xFAFAFA, 0xF5F5F5, 0xEAEAEA, 0xDEDEDE, 0xD4D4D4,
    0x333333, 0xFFFFFF, 0xC6262E, 0xA10705,
    0xFFFFFF, 0xF0F0F0, 0x8D8D8D, 0xBDBDBD, 0x333333, 0x8D8D8D,
};

void the_fixed_palettes_hold_the_table() {
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        CHECK_EQ(chrome::theme_table(chrome::Theme::OS4)[i], kOs4Pens[i]);
        CHECK_EQ(chrome::theme_table(chrome::Theme::Elementary)[i], kElementaryPens[i]);
    }
}

void the_theme_palette_follows_pens_or_the_table() {
    u32 pens[chrome::kDrawInfoPens] = {
        0x111111, 0x222222, 0x333333, 0x444444, 0x555555, 0x666666,
        0x777777, 0x888888, 0x999999, 0xAAAAAA, 0xBBBBBB, 0xCCCCCC,
    };
    u32 from_pens[chrome::kDerivedCount]{};
    chrome::palette_from_pens(pens, from_pens);
    for (const chrome::Theme theme : {chrome::Theme::Hombre, chrome::Theme::Workbench31}) {
        u32 null_out[chrome::kDerivedCount]{};
        u32 pens_out[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, nullptr, null_out);
        chrome::theme_palette(theme, pens, pens_out);
        CHECK_EQ(std::memcmp(pens_out, from_pens, sizeof from_pens), 0);
        CHECK_EQ(null_out[chrome::kMenuPaperPen - chrome::kDerivedBase], 0xFFFFFFu);
        CHECK_EQ(null_out[chrome::kActiveBar0 - chrome::kDerivedBase], 0x6D9BE0u);
        CHECK_EQ(null_out[chrome::kActiveBar7 - chrome::kDerivedBase], 0x2F5DA6u);
        CHECK_EQ(null_out[chrome::kInactiveBar0 - chrome::kDerivedBase], 0xE6E8ECu);
        CHECK_EQ(null_out[chrome::kInactiveBar5 - chrome::kDerivedBase], 0xBFC3CAu);
        CHECK_EQ(null_out[chrome::kFrameDark - chrome::kDerivedBase], 0x2A2D33u);
        CHECK_EQ(null_out[chrome::kTitleInactive - chrome::kDerivedBase], 0x4A4F57u);
        for (u32 i = 0; i < chrome::kScreenBarSteps; ++i) {
            CHECK_EQ(null_out[chrome::kScreenBar0 - chrome::kDerivedBase + i],
                     chrome::screen_bar_rgb(0xFFFFFF, i));
        }
    }
    for (const chrome::Theme theme : {chrome::Theme::OS4, chrome::Theme::Elementary}) {
        u32 null_out[chrome::kDerivedCount]{};
        u32 pens_out[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, nullptr, null_out);
        chrome::theme_palette(theme, pens, pens_out);
        const u32* expected = theme == chrome::Theme::OS4 ? kOs4Pens : kElementaryPens;
        CHECK_EQ(std::memcmp(null_out, expected, sizeof null_out), 0);
        CHECK(std::memcmp(null_out, pens_out, sizeof null_out) != 0);
        u32 default_out[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, chrome::kDefaultPenRgb, default_out);
        CHECK_EQ(std::memcmp(default_out, expected, sizeof default_out), 0);
    }
}

void the_monitor_palette_holds_the_chrome_colours() {
    u32 rgb[256];
    u32 again[256];
    monitor_palette(rgb);
    monitor_palette(again, chrome::Theme::Hombre, nullptr);
    CHECK_EQ(std::memcmp(rgb, again, sizeof rgb), 0);
    CHECK_EQ(rgb[0], 0xAAAAAAu);
    CHECK_EQ(rgb[1], 0x000000u);
    CHECK_EQ(rgb[2], 0xFFFFFFu);
    CHECK_EQ(rgb[3], 0x6688BBu);
    for (u32 i = 0; i < chrome::kScreenBarSteps; ++i) {
        CHECK_EQ(rgb[chrome::kScreenBar0 + i], chrome::screen_bar_rgb(0x6688BB, i));
    }
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(rgb[chrome::kMenuPaperPen + i], chrome::kMenuPalette[i]);
    }
    for (u32 i = 0; i < chrome::kChromeCount; ++i) {
        CHECK_EQ(rgb[chrome::kChromeBase + i], chrome::kChromePalette[i]);
    }

    u32 workbench[256];
    monitor_palette(workbench, chrome::Theme::Workbench31);
    for (u32 pen = chrome::kDerivedBase; pen < chrome::kTopPenBase; ++pen) {
        if (pen == chrome::kMenuLitPen) {
            CHECK_EQ(workbench[pen], 0xFFFFFFu);
        } else if (pen == chrome::kTitleActive || pen == chrome::kTitleInactive) {
            CHECK_EQ(workbench[pen], 0x000000u);
        } else {
            CHECK_EQ(workbench[pen], rgb[pen]);
        }
    }
}

void the_monitor_palette_has_the_new_columns() {
    u32 rgb[256];
    for (const chrome::Theme theme : {chrome::Theme::OS4, chrome::Theme::Elementary}) {
        monitor_palette(rgb, theme);
        u32 table[chrome::kDerivedCount]{};
        chrome::monitor_theme_palette(theme, nullptr, table);
        for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
            CHECK_EQ(rgb[chrome::kDerivedBase + i], table[i]);
        }
        CHECK_EQ(rgb[0], 0xAAAAAAu);
        CHECK_EQ(rgb[1], 0x000000u);
        CHECK_EQ(rgb[2], 0xFFFFFFu);
        CHECK_EQ(rgb[3], 0x6688BBu);
        CHECK_EQ(rgb[4], theme == chrome::Theme::OS4 ? 0x445E88u : 0x485A6Cu);
        CHECK_EQ(rgb[4], chrome::monitor_theme_backdrop(theme, nullptr));
    }
    monitor_palette(rgb, chrome::Theme::OS4);
    CHECK_EQ(rgb[5], 0x9A9792u);
    monitor_palette(rgb, chrome::Theme::Elementary);
    constexpr u32 kFixed[11] = {
        0x485A6C, 0x2F3B47, 0x384654, 0x3F4F5F, 0x445566, 0xD9D9D9,
        0x8FB1E0, 0x6B747D, 0x8F8F8F, 0xD6D6D6, 0xE6E6E6,
    };
    for (u32 i = 0; i < 11; ++i) {
        CHECK_EQ(rgb[4 + i], kFixed[i]);
    }
}

void the_monitor_theme_tables_hold_the_defaults() {
    u32 hombro[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::Hombre, nullptr, hombro);
    for (u32 i = 0; i < chrome::kScreenBarSteps; ++i) {
        CHECK_EQ(hombro[i], chrome::screen_bar_rgb(0x6688BB, i));
    }
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(hombro[chrome::kMenuPaperPen - chrome::kDerivedBase + i],
                 chrome::kMenuPalette[i]);
    }
    for (u32 i = 0; i < chrome::kChromeCount; ++i) {
        CHECK_EQ(hombro[chrome::kChromeBase - chrome::kDerivedBase + i],
                 chrome::kChromePalette[i]);
    }
    u32 workbench[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::Workbench31, nullptr, workbench);
    CHECK_EQ(workbench[chrome::kMenuLitPen - chrome::kDerivedBase], 0xFFFFFFu);
    CHECK_EQ(workbench[chrome::kTitleActive - chrome::kDerivedBase], 0x000000u);
    CHECK_EQ(workbench[chrome::kTitleInactive - chrome::kDerivedBase], 0x000000u);
    CHECK_EQ(workbench[chrome::kCloseRing - chrome::kDerivedBase], 0x9A3330u);
    for (const chrome::Theme theme : {chrome::Theme::OS4, chrome::Theme::Elementary}) {
        u32 table[chrome::kDerivedCount]{};
        chrome::monitor_theme_palette(theme, nullptr, table);
        const u32* expected = theme == chrome::Theme::OS4 ? kOs4Pens : kElementaryPens;
        CHECK_EQ(std::memcmp(table, expected, sizeof table), 0);
    }
}

// The previews' pens of every page hold the colours of the themes they show,
// whatever theme is active; the slots of a page that is not full stay black.
void the_preview_slots_hold_each_themes_colours() {
    u32 rgb[256];
    for (u32 active_index = 0; active_index < chrome::kThemeCount; ++active_index) {
        const chrome::Theme active = static_cast<chrome::Theme>(active_index);
        for (u32 first = 0; first < chrome::kThemeCount; first += kPreviewsPerPage) {
            monitor_palette(rgb, active, nullptr, first);
            for (u32 slot_index = 0; slot_index < kPreviewsPerPage; ++slot_index) {
                const u32 base = kPreviewBase + kPreviewSlots * slot_index;
                if (first + slot_index >= chrome::kThemeCount) {
                    for (u32 slot = 0; slot < kPreviewSlots; ++slot) {
                        CHECK_EQ(rgb[base + slot], 0u);
                    }
                    continue;
                }
                const chrome::Theme theme = static_cast<chrome::Theme>(first + slot_index);
                u32 table[chrome::kDerivedCount]{};
                chrome::monitor_theme_palette(theme, nullptr, table);
                const chrome::Skin skin = chrome::theme_skin(theme);
                const u32 ink_source =
                    skin == chrome::Skin::Classic ? chrome::kTitleInactive : chrome::kFrameDark;
                CHECK_EQ(rgb[base], table[ink_source - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 1], table[chrome::kFrameLight - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 2], table[chrome::kMenuLitPen - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 3], table[chrome::kTitleActive - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 4], table[chrome::kActiveBar0 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 5], table[chrome::kActiveBar2 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 6], table[chrome::kActiveBar4 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 7], table[chrome::kActiveBar6 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 8], table[chrome::kInactiveBar0 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 9], table[chrome::kInactiveBar2 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 10], table[chrome::kInactiveBar5 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 11], table[chrome::kKnob0 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 12], table[chrome::kKnob2 - chrome::kDerivedBase]);
                CHECK_EQ(rgb[base + 13], table[chrome::kTrack - chrome::kDerivedBase]);
                const u32 backdrop = chrome::has_backdrop(skin)
                                         ? chrome::monitor_theme_backdrop(theme, nullptr)
                                         : rgb[0];
                CHECK_EQ(rgb[base + 14], backdrop);
                const u32 shadow_r = (((backdrop >> 16) & 0xFF) * 78) / 100;
                const u32 shadow_g = (((backdrop >> 8) & 0xFF) * 78) / 100;
                const u32 shadow_b = ((backdrop & 0xFF) * 78) / 100;
                CHECK_EQ(rgb[base + 15], (shadow_r << 16) | (shadow_g << 8) | shadow_b);
            }
        }
    }
}

u32 luma(u32 colour) {
    return (54 * ((colour >> 16) & 0xFF) + 183 * ((colour >> 8) & 0xFF) +
            19 * (colour & 0xFF)) >> 8;
}

bool clear_of(u32 ink, const u32* grounds, u32 count, u32 need) {
    for (u32 i = 0; i < count; ++i) {
        const u32 a = luma(ink);
        const u32 b = luma(grounds[i]);
        const u32 distance = a > b ? a - b : b - a;
        if (distance < need) {
            return false;
        }
    }
    return true;
}

u32 farthest(u32 one, u32 other) {
    u32 far = 0;
    for (u32 i = 0; i < 3; ++i) {
        const u32 a = (one >> (16 - 8 * i)) & 0xFF;
        const u32 b = (other >> (16 - 8 * i)) & 0xFF;
        const u32 distance = a > b ? a - b : b - a;
        if (distance > far) {
            far = distance;
        }
    }
    return far;
}

struct SamplePalette {
    const char* name;
    u32 pen[chrome::kDrawInfoPens];
};

constexpr SamplePalette kSamples[] = {
    {"sand", {0xAAAAAA, 0x000000, 0x201000, 0xFFF8E0, 0x201000, 0xC06030, 0x201000,
              0xC8B080, 0xFFFFFF, 0x201000, 0xFFF8E0, 0x000000}},
    {"dark", {0xAAAAAA, 0x000000, 0xD0D0D0, 0xD0D0D0, 0x000000, 0x2868B0, 0xFFFFFF,
              0x404448, 0xFFFFFF, 0xD0D0D0, 0x202428, 0x000000}},
    {"yellow", {0xAAAAAA, 0x000000, 0x000000, 0xFFFFFF, 0x000000, 0xFFD020, 0x000000,
                0xAAAAAA, 0xFFFFFF, 0x000000, 0xFFFFFF, 0x000000}},
    {"flat", {0xAAAAAA, 0x000000, 0x808080, 0x909090, 0x808080, 0x8C8C8C, 0x808080,
              0x888888, 0xFFFFFF, 0x808080, 0x909090, 0x000000}},
};

void the_sample_palettes_follow_the_rules() {
    const auto index = [](u8 pen) { return pen - chrome::kDerivedBase; };
    u32 sand[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::OS4, kSamples[0].pen, sand);
    CHECK_EQ(sand[index(chrome::kActiveBar4)], 0xD06228u);
    CHECK_EQ(sand[index(chrome::kActiveBar7)], 0x982900u);
    CHECK_EQ(sand[index(chrome::kMenuLitPen)], 0x201000u);
    u32 elementary_sand[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::Elementary, kSamples[0].pen,
                                  elementary_sand);
    CHECK_EQ(elementary_sand[index(chrome::kActiveBar4)], 0xEB6100u);
    CHECK_EQ(elementary_sand[index(chrome::kMenuLitPen)], 0xFFF8E0u);
    u32 yellow[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::OS4, kSamples[2].pen, yellow);
    CHECK_EQ(yellow[index(chrome::kActiveBar4)], 0xFFD218u);
    CHECK_EQ(yellow[index(chrome::kActiveBar7)], 0x000000u);
    u32 elementary_yellow[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(chrome::Theme::Elementary, kSamples[2].pen,
                                  elementary_yellow);
    CHECK_EQ(elementary_yellow[index(chrome::kActiveBar4)], 0xFFD100u);
    CHECK_EQ(elementary_yellow[index(chrome::kMenuLitPen)], 0x000000u);

    for (const SamplePalette& sample : kSamples) {
        u32 out[chrome::kDerivedCount]{};
        chrome::monitor_theme_palette(chrome::Theme::OS4, sample.pen, out);
        const u32 ab4 = out[index(chrome::kActiveBar4)];
        const u32 ab7 = out[index(chrome::kActiveBar7)];
        const u32 ib0 = out[index(chrome::kInactiveBar0)];
        const u32 ib2 = out[index(chrome::kInactiveBar2)];
        const u32 ib3 = out[index(chrome::kInactiveBar3)];
        const u32 ib5 = out[index(chrome::kInactiveBar5)];
        const u32 mp = out[index(chrome::kMenuPaperPen)];
        const u32 ml = out[index(chrome::kMenuLabelPen)];
        const u32 mlit = out[index(chrome::kMenuLitPen)];
        const u32 mg = out[index(chrome::kMenuGhostPen)];
        const u32 fd = out[index(chrome::kFrameDark)];
        const u32 ta = out[index(chrome::kTitleActive)];
        const u32 ti = out[index(chrome::kTitleInactive)];
        const u32 cr = out[index(chrome::kCloseRing)];
        const u32 close = out[index(chrome::kCloseFill)];
        CHECK(farthest(ab4, ib2) >= 40);
        CHECK(farthest(ab4, ib3) >= 40);
        const u32 surfaces[2] = {ib0, ib5};
        CHECK(clear_of(fd, surfaces, 2, 96));
        const u32 titles[2] = {out[index(chrome::kActiveBar0)],
                               out[index(chrome::kActiveBar6)]};
        CHECK(clear_of(ta, titles, 2, 96));
        CHECK(clear_of(ti, surfaces, 2, 64));
        const u32 selection[2] = {out[index(chrome::kActiveBar2)], ab4};
        CHECK(clear_of(mlit, selection, 2, 96));
        const u32 tab[2] = {out[index(chrome::kActiveBar0)],
                            out[index(chrome::kActiveBar2)]};
        CHECK(clear_of(ab7, tab, 2, 96));
        const u32 menu[1] = {mp};
        CHECK(clear_of(ml, menu, 1, 96));
        const u32 bar[3] = {mp, out[index(chrome::kScreenBar0)],
                            out[index(chrome::kScreenBar3)]};
        CHECK(clear_of(ml, bar, 3, 96));
        const u32 ghost[2] = {ib3, ib5};
        CHECK(clear_of(mg, ghost, 2, 40));
        const u32 warning[2] = {ib2, ib3};
        if (std::strcmp(sample.name, "dark") != 0) {
            CHECK(clear_of(cr, warning, 2, 64));
        }
        const u32 group[1] = {ib2};
        CHECK(clear_of(close, group, 1, 64));
    }
}

// Disabled gadgets write with the ghost on the window's own ground as well,
// and between it and the text.
void the_ghost_is_read_on_the_window() {
    const auto index = [](u8 pen) { return pen - chrome::kDerivedBase; };
    for (const chrome::Theme theme : {chrome::Theme::OS4, chrome::Theme::Elementary}) {
        const auto check_of = [&](const u32* pens) {
            u32 out[chrome::kDerivedCount]{};
            chrome::theme_palette(theme, pens, out);
            CHECK(clear_of(out[index(chrome::kMenuGhostPen)], pens + 7, 1, 40));
            CHECK(farthest(out[index(chrome::kMenuGhostPen)], out[index(chrome::kFrameDark)]) >=
                  32);
        };
        check_of(chrome::kDefaultPenRgb);
        for (const SamplePalette& sample : kSamples) {
            check_of(sample.pen);
        }
    }
}

// Palettes that left an ink on one of its grounds: the menu ghost on the
// menu paper and the outline on the border in OS4, the screen bar's text
// on the bar in Elementary.
void unusual_palettes_keep_their_inks_apart() {
    const auto index = [](u8 pen) { return pen - chrome::kDerivedBase; };
    const u32 ghost_pens[12] = {0x5A86B6, 0x1C01F3, 0x1C01F3, 0x8837D4, 0x1C01F3, 0x219705,
                                0x1C01F3, 0x5A86B6, 0x8837D4, 0x1C01F3, 0x8837D4, 0x1C01F3};
    u32 out[chrome::kDerivedCount]{};
    chrome::theme_palette(chrome::Theme::OS4, ghost_pens, out);
    const u32 paper[1] = {out[index(chrome::kMenuPaperPen)]};
    CHECK(clear_of(out[index(chrome::kMenuGhostPen)], paper, 1, 24));

    const u32 outline_pens[2][12] = {
        {0xF1F1F1, 0x6A6A6A, 0x1A1A1A, 0x747474, 0xB6B6B6, 0xD7D7D7, 0x9C9C9C, 0x2A2A2A,
         0x525252, 0x535353, 0x272727, 0x5C5C5C},
        {0x222222, 0xB6B6B6, 0x4E4E4E, 0xC1C1C1, 0xD9D9D9, 0xF8F8F8, 0xFCFCFC, 0x1D1D1D,
         0xA9A9A9, 0x4A4A4A, 0x8B8B8B, 0xFCFCFC}};
    for (const auto& pens : outline_pens) {
        chrome::theme_palette(chrome::Theme::OS4, pens, out);
        const u32 border[1] = {out[index(chrome::kActiveBar4)]};
        CHECK(clear_of(out[index(chrome::kFrameDark)], border, 1, 40));
        const u32 surfaces[2] = {out[index(chrome::kInactiveBar0)],
                                 out[index(chrome::kInactiveBar5)]};
        CHECK(clear_of(out[index(chrome::kFrameDark)], surfaces, 2, 96));
        CHECK(farthest(out[index(chrome::kActiveBar4)], out[index(chrome::kInactiveBar2)]) >=
              40);
        CHECK(farthest(out[index(chrome::kActiveBar4)], out[index(chrome::kInactiveBar3)]) >=
              40);
    }

    const u32 bar_pens[12] = {0x636363, 0x242424, 0xD3D3D3, 0x7C7C7C, 0x9C9C9C, 0x5A5A5A,
                              0x141414, 0x686868, 0xB5B5B5, 0xDCDCDC, 0xFEFEFE, 0x0E0E0E};
    chrome::theme_palette(chrome::Theme::Elementary, bar_pens, out);
    const u32 bar[4] = {out[index(chrome::kScreenBar0)], out[index(chrome::kScreenBar0) + 1],
                        out[index(chrome::kScreenBar0) + 2], out[index(chrome::kScreenBar3)]};
    CHECK(clear_of(out[index(chrome::kMenuPaperPen)], bar, 4, 96));

}

void the_os4_bar_shades_thirteen_rows() {
    constexpr u8 kActive[13] = {
        chrome::kActiveBar2, chrome::kActiveBar6, chrome::kActiveBar6,
        chrome::kActiveBar5, chrome::kActiveBar5, chrome::kActiveBar4,
        chrome::kActiveBar3, chrome::kActiveBar3, chrome::kActiveBar2,
        chrome::kActiveBar1, chrome::kActiveBar1, chrome::kActiveBar0,
        chrome::kActiveBar7,
    };
    constexpr u8 kInactive[13] = {
        chrome::kInactiveBar0, chrome::kInactiveBar4, chrome::kInactiveBar4,
        chrome::kInactiveBar4, chrome::kInactiveBar3, chrome::kInactiveBar3,
        chrome::kInactiveBar2, chrome::kInactiveBar2, chrome::kInactiveBar1,
        chrome::kInactiveBar1, chrome::kInactiveBar0, chrome::kInactiveBar0,
        chrome::kInactiveBar5,
    };
    for (u32 row = 0; row < 13; ++row) {
        CHECK_EQ(static_cast<u32>(chrome::os4_bar_pen(row, 13, true)), kActive[row]);
        CHECK_EQ(static_cast<u32>(chrome::os4_bar_pen(row, 13, false)), kInactive[row]);
    }
    CHECK_EQ(static_cast<u32>(chrome::os4_bar_pen(0, 2, true)), chrome::kActiveBar4);
    CHECK_EQ(static_cast<u32>(chrome::os4_bar_pen(0, 2, false)), chrome::kInactiveBar2);
}

// Whatever the list holds, a theme that does not follow the pens gets its
// table: as it is without pens, and always for a fixed one. One that follows
// the pens gets its own window colours from the table.
void every_theme_palette_follows_its_table() {
    u32 pens[chrome::kDrawInfoPens] = {
        0x111111, 0x222222, 0x333333, 0x444444, 0x555555, 0x666666,
        0x777777, 0x888888, 0x999999, 0xAAAAAA, 0xBBBBBB, 0xCCCCCC,
    };
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        const u32* table = chrome::theme_table(theme);
        u32 bare[chrome::kDerivedCount]{};
        u32 followed[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, nullptr, bare);
        chrome::theme_palette(theme, pens, followed);
        if (chrome::theme_follow(theme) == chrome::Follow::Pens) {
            for (u32 i = chrome::kChromeBase - chrome::kDerivedBase;
                 i < chrome::kDerivedCount; ++i) {
                CHECK_EQ(bare[i], table[i]);
            }
            continue;
        }
        CHECK_EQ(std::memcmp(bare, table, sizeof bare), 0);
        if (chrome::theme_follow(theme) == chrome::Follow::Fixed) {
            CHECK_EQ(std::memcmp(followed, table, sizeof followed), 0);
            u32 monitor[chrome::kDerivedCount]{};
            chrome::monitor_theme_palette(theme, pens, monitor);
            CHECK_EQ(std::memcmp(monitor, table, sizeof monitor), 0);
        }
    }
}

// True when the two themes of one skin hold the very same pictures: each
// reference of the skin's set names one object.
bool same_pictures(chrome::Theme one, chrome::Theme other) {
    const chrome::ThemePictures& a = chrome::kThemePictures[static_cast<u32>(one)];
    const chrome::ThemePictures& b = chrome::kThemePictures[static_cast<u32>(other)];
    switch (chrome::theme_skin(one)) {
    case chrome::Skin::Classic:
        return true;
    case chrome::Skin::Hombre:
        return std::memcmp(&a.hombre, &b.hombre, sizeof a.hombre) == 0;
    case chrome::Skin::OS4:
        return std::memcmp(&a.os4, &b.os4, sizeof a.os4) == 0;
    case chrome::Skin::Elementary:
        return std::memcmp(&a.elementary, &b.elementary, sizeof a.elementary) == 0;
    }
    return false;
}

// Two themes of one skin differ in chrome exactly when a picture differs,
// whatever their colours; the number a theme holds says which.
void the_picture_set_of_a_theme_tells_what_it_draws() {
    for (u32 from_index = 0; from_index < chrome::kThemeCount; ++from_index) {
        for (u32 to_index = 0; to_index < chrome::kThemeCount; ++to_index) {
            const chrome::Theme from = static_cast<chrome::Theme>(from_index);
            const chrome::Theme to = static_cast<chrome::Theme>(to_index);
            CHECK_EQ(chrome::chrome_differs(from, to, 8), chrome::chrome_differs(to, from, 8));
            CHECK(!chrome::chrome_differs(from, to, 4));
            if (chrome::theme_skin(from) != chrome::theme_skin(to)) {
                CHECK(chrome::chrome_differs(from, to, 8));
                continue;
            }
            CHECK_EQ(chrome::chrome_differs(from, to, 8), !same_pictures(from, to));
            CHECK_EQ(chrome::theme_pictures(from) == chrome::theme_pictures(to),
                     same_pictures(from, to));
        }
    }
    // Out of range falls back to the default theme, as the other lookups do.
    CHECK_EQ(chrome::theme_pictures(static_cast<chrome::Theme>(250)),
             chrome::theme_pictures(chrome::kDefaultTheme));
}

void the_pens_a_palette_names_are_read() {
    const u32 pens[chrome::kDrawInfoPens] = {
        0x201000, 0x000000, 0x201000, 0xFFF8E0, 0x201000, 0xC06030,
        0x201000, 0xC8B080, 0xFFFFFF, 0x201000, 0xFFF8E0, 0x000000,
    };
    u32 rgb[256];
    monitor_palette(rgb, chrome::Theme::Hombre, pens);
    CHECK_EQ(rgb[0], 0xC8B080u);
    CHECK_EQ(rgb[1], 0x201000u);
    CHECK_EQ(rgb[2], 0xFFF8E0u);
    CHECK_EQ(rgb[3], 0xC06030u);
    u32 nulls[256];
    monitor_palette(nulls, chrome::Theme::Hombre);
    u32 defaults[256];
    monitor_palette(defaults, chrome::Theme::Hombre, chrome::kDefaultPenRgb);
    CHECK_EQ(std::memcmp(nulls, defaults, sizeof nulls), 0);
    CHECK_EQ(nulls[0], 0xAAAAAAu);
}

}

int main() {
    the_default_theme_has_id_zero();
    every_theme_and_depth_has_its_skin();
    the_theme_can_be_set_and_read_back();
    the_skins_round_their_corners_and_cast_shadows();
    the_fixed_palettes_hold_the_table();
    the_theme_palette_follows_pens_or_the_table();
    the_monitor_palette_holds_the_chrome_colours();
    the_monitor_palette_has_the_new_columns();
    the_monitor_theme_tables_hold_the_defaults();
    the_preview_slots_hold_each_themes_colours();
    the_sample_palettes_follow_the_rules();
    the_os4_bar_shades_thirteen_rows();
    the_ghost_is_read_on_the_window();
    unusual_palettes_keep_their_inks_apart();
    every_theme_palette_follows_its_table();
    the_picture_set_of_a_theme_tells_what_it_draws();
    the_pens_a_palette_names_are_read();
    return check::finish("test_chrome_theme");
}
