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
#include "libs/chrome/chrome_paint.hpp"
#include "libs/chrome/chrome_skins.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::chrome;

namespace {

constexpr i32 kSize = 120;

struct Canvas {
    u8 pixels[kSize * kSize];

    Canvas() { std::memset(pixels, 0xEE, sizeof pixels); }

    static void fill(void* ctx, const Rect& box, u8 pen) {
        Canvas& canvas = *static_cast<Canvas*>(ctx);
        for (i32 y = box.y0; y <= box.y1; ++y) {
            for (i32 x = box.x0; x <= box.x1; ++x) {
                canvas.pixels[y * kSize + x] = pen;
            }
        }
    }

    Surface surface() { return Surface{this, 8, fill, nullptr, nullptr, nullptr}; }
};

Theme theme_of(u32 id) { return static_cast<Theme>(id); }

// One of every skin's pictures, drawn under the look.
void draw_scene(Canvas& canvas, u8 theme, u8 prop_theme) {
    const Surface surface = canvas.surface();
    const Look look{8, theme};
    os4_face(surface, look, Rect{2, 2, 25, 17}, Os4State::Normal, true);
    os4_knob(surface, look, Rect{30, 2, 49, 17}, true, false);
    el_field(surface, look, Rect{54, 2, 77, 17});
    const TabPens pens{2, 1, 0, 3, 0, false};
    const Tab tab{Rect{2, 24, 41, 38}, 42, TabState::Current, true, true};
    paint_tab(surface, look, Skin::Hombre, pens, tab, ElAa{true, 9});
    PropChrome prop{};
    prop.box = Rect{2, 50, 17, 100};
    prop.knob = Rect{2, 50, 17, 80};
    prop.pflags = 0x0002;
    prop.theme = prop_theme;
    paint_modern_prop(surface, prop);
}

// A look that names a theme resolves to that theme's picture set, whatever
// the system theme is; one that names none follows the system theme.
void a_look_picks_its_themes_pictures() {
    for (u32 system = 0; system < kThemeCount; ++system) {
        set_theme(theme_of(system));
        for (u32 id = 0; id < kThemeCount; ++id) {
            const ThemePictures& named = pictures(Look{8, static_cast<u8>(id)});
            const ThemePictures& current = pictures(Look{8});
            const ThemePictures& again = pictures(Look{8, kCurrentTheme});
            CHECK(&current == &again);
            for (u32 other = 0; other < kThemeCount; ++other) {
                const ThemePictures& that = pictures(Look{8, static_cast<u8>(other)});
                CHECK((&named == &that) == (id == other));
            }
            CHECK((&current == &named) == (id == system));
        }
    }
    set_theme(kDefaultTheme);
}

// Drawing under the system theme X with the look of theme Y equals drawing
// under the system theme Y.
void a_look_of_another_theme_draws_as_that_theme() {
    for (u32 y = 0; y < kThemeCount; ++y) {
        set_theme(theme_of(y));
        Canvas expected;
        draw_scene(expected, kCurrentTheme, kCurrentTheme);
        const Canvas blank;
        CHECK(std::memcmp(expected.pixels, blank.pixels, sizeof blank.pixels) != 0);
        for (u32 x = 0; x < kThemeCount; ++x) {
            set_theme(theme_of(x));
            Canvas actual;
            draw_scene(actual, static_cast<u8>(y), static_cast<u8>(y));
            CHECK(std::memcmp(actual.pixels, expected.pixels, sizeof actual.pixels) == 0);
        }
    }
    set_theme(kDefaultTheme);
}

// Every theme draws the scene in pens of the screens' chrome range, or one
// of the first two pens of the base palette: a theme brings colours, never
// pens of its own.
void every_theme_draws_in_chrome_pens_only() {
    const Canvas blank;
    for (u32 id = 0; id < kThemeCount; ++id) {
        Canvas canvas;
        draw_scene(canvas, static_cast<u8>(id), static_cast<u8>(id));
        u32 painted = 0;
        for (const u8 pen : canvas.pixels) {
            if (pen == blank.pixels[0]) {
                continue;
            }
            ++painted;
            CHECK(pen <= 1 || pen >= kScreenBar0);
        }
        CHECK(painted > 0);
    }
}

// A theme the build does not have falls back to the default theme's pictures.
void an_unknown_theme_draws_the_default_pictures() {
    set_theme(kDefaultTheme);
    CHECK(&pictures(Look{8, 200}) == &pictures(Look{8, static_cast<u8>(kDefaultTheme)}));
}

}

int main() {
    a_look_picks_its_themes_pictures();
    a_look_of_another_theme_draws_as_that_theme();
    every_theme_draws_in_chrome_pens_only();
    an_unknown_theme_draws_the_default_pictures();
    return check::finish("test_chrome_pictures");
}
