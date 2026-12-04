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
#include "libs/chrome_palette.hpp"
#include "libs/chrome_theme.hpp"

#include <cstring>

using namespace hombre;

namespace {

constexpr chrome::Theme kThemes[chrome::kThemeCount] = {
    chrome::Theme::Hombre,
    chrome::Theme::Workbench31,
    chrome::Theme::AmigaOS4,
    chrome::Theme::Elementary,
};

void the_default_theme_is_hombre() {
    CHECK(chrome::theme() == chrome::Theme::Hombre);
    CHECK_EQ(static_cast<u32>(chrome::theme()), 0u);
}

void every_theme_and_depth_has_its_skin() {
    for (const chrome::Theme theme : kThemes) {
        for (u32 depth = 1; depth <= 8; ++depth) {
            const chrome::Skin skin = chrome::skin_of(theme, depth);
            if (depth < 5 || theme == chrome::Theme::Workbench31) {
                CHECK(skin == chrome::Skin::Classic);
            } else if (theme == chrome::Theme::Hombre) {
                CHECK(skin == chrome::Skin::Hombre);
            } else if (theme == chrome::Theme::AmigaOS4) {
                CHECK(skin == chrome::Skin::AmigaOS4);
            } else {
                CHECK(skin == chrome::Skin::Elementary);
            }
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
}

void the_skins_round_their_corners_and_cast_shadows() {
    CHECK(!chrome::has_rounded_corners(chrome::Skin::Classic));
    CHECK(chrome::has_rounded_corners(chrome::Skin::Hombre));
    CHECK(!chrome::has_rounded_corners(chrome::Skin::AmigaOS4));
    CHECK(chrome::has_rounded_corners(chrome::Skin::Elementary));
    CHECK(!chrome::has_shadow(chrome::Skin::Classic));
    CHECK(chrome::has_shadow(chrome::Skin::Hombre));
    CHECK(chrome::has_shadow(chrome::Skin::AmigaOS4));
    CHECK(chrome::has_shadow(chrome::Skin::Elementary));
    CHECK_EQ(static_cast<u32>(chrome::corner_inset_rows(chrome::Skin::Hombre)), 3u);
    CHECK_EQ(static_cast<u32>(chrome::corner_inset_rows(chrome::Skin::Elementary)), 5u);
    CHECK_EQ(static_cast<u32>(chrome::corner_insets(chrome::Skin::Hombre)[0]), 3u);
    CHECK_EQ(static_cast<u32>(chrome::corner_insets(chrome::Skin::Elementary)[0]), 5u);
}

constexpr u32 kOs4Pens[chrome::kDerivedCount] = {
    0xF2F3F6, 0xE3E6EB, 0xD3D7DF, 0xC4C9D3,
    0xEEF0F3, 0x000000, 0xFFFFFF, 0x8C929D,
    0xDCE7F7, 0xC9D9F2, 0xB0C6EA, 0x9FB9E4, 0x4F7AC4, 0x4770B9, 0x3F66AD, 0x365BA0,
    0xF4F5F7, 0xE8EAEE, 0xDCDFE5, 0xCED2DA, 0xC0C5CE, 0xB0B6C1,
    0x1B1F27, 0xFFFFFF, 0xE0605A, 0x9A3330,
    0xFBFCFD, 0xE4E7EC, 0xC6CBD4, 0x9AA1AD, 0x000000, 0x4C515B,
};

constexpr u32 kElementaryPens[chrome::kDerivedCount] = {
    0x3B3B3B, 0x353535, 0x2F2F2F, 0x292929,
    0xFFFFFF, 0x333333, 0xFFFFFF, 0xABACAE,
    0xF4F4F4, 0xECECEC, 0xE2E2E2, 0x64BAFF, 0x3689E6, 0x2A77D4, 0x0D52BF, 0x002E99,
    0xFFFFFF, 0xFAFAFA, 0xF5F5F5, 0xEAEAEA, 0xDEDEDE, 0xD4D4D4,
    0x333333, 0xFFFFFF, 0xC6262E, 0xA10705,
    0xFFFFFF, 0xF0F0F0, 0x8D8D8D, 0xBDBDBD, 0x333333, 0x8D8D8D,
};

void the_fixed_palettes_hold_the_table() {
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        CHECK_EQ(chrome::kOs4Palette[i], kOs4Pens[i]);
        CHECK_EQ(chrome::kElementaryPalette[i], kElementaryPens[i]);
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
    for (const chrome::Theme theme : {chrome::Theme::AmigaOS4, chrome::Theme::Elementary}) {
        u32 null_out[chrome::kDerivedCount]{};
        u32 pens_out[chrome::kDerivedCount]{};
        chrome::theme_palette(theme, nullptr, null_out);
        chrome::theme_palette(theme, pens, pens_out);
        CHECK_EQ(std::memcmp(null_out, pens_out, sizeof null_out), 0);
        const u32* expected = theme == chrome::Theme::AmigaOS4 ? kOs4Pens : kElementaryPens;
        CHECK_EQ(std::memcmp(null_out, expected, sizeof null_out), 0);
    }
}

void the_monitor_palette_holds_the_chrome_colours() {
    u32 rgb[256];
    chrome::set_theme(chrome::Theme::Hombre);
    monitor_palette(rgb);
    u32 workbench[256];
    monitor_palette(workbench, chrome::Theme::Workbench31);
    CHECK_EQ(std::memcmp(rgb, workbench, sizeof rgb), 0);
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
    CHECK_EQ(rgb[4], 0u);
    CHECK_EQ(rgb[219], 0u);
}

void the_monitor_palette_has_the_new_columns() {
    u32 rgb[256];
    for (const chrome::Theme theme : {chrome::Theme::AmigaOS4, chrome::Theme::Elementary}) {
        monitor_palette(rgb, theme);
        const u32* expected =
            theme == chrome::Theme::AmigaOS4 ? kOs4Pens : kElementaryPens;
        for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
            CHECK_EQ(rgb[chrome::kDerivedBase + i], expected[i]);
        }
        CHECK_EQ(rgb[0], 0xAAAAAAu);
        CHECK_EQ(rgb[1], 0x000000u);
        CHECK_EQ(rgb[2], 0xFFFFFFu);
        CHECK_EQ(rgb[3], 0x6688BBu);
        CHECK_EQ(rgb[4], theme == chrome::Theme::AmigaOS4 ? 0x6C83A6u : 0x485A6Cu);
        CHECK_EQ(rgb[219], 0u);
    }
    monitor_palette(rgb, chrome::Theme::AmigaOS4);
    CHECK_EQ(rgb[5], 0x7F8794u);
    monitor_palette(rgb, chrome::Theme::Elementary);
    constexpr u32 kFixed[11] = {
        0x485A6C, 0x2F3B47, 0x384654, 0x3F4F5F, 0x445566, 0xD9D9D9,
        0x8FB1E0, 0x6B747D, 0x8F8F8F, 0xD6D6D6, 0xE6E6E6,
    };
    for (u32 i = 0; i < 11; ++i) {
        CHECK_EQ(rgb[4 + i], kFixed[i]);
    }
}

}

int main() {
    the_default_theme_is_hombre();
    every_theme_and_depth_has_its_skin();
    the_theme_can_be_set_and_read_back();
    the_skins_round_their_corners_and_cast_shadows();
    the_fixed_palettes_hold_the_table();
    the_theme_palette_follows_pens_or_the_table();
    the_monitor_palette_holds_the_chrome_colours();
    the_monitor_palette_has_the_new_columns();
    return check::finish("test_chrome_theme");
}
