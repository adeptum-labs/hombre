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

#include "../kernel/panel_place.hpp"
#include "../kernel/sad_disk.hpp"
#include "check.hpp"
#include "libs/chrome_palette.hpp"
#include "monitor/bitmap_surface.hpp"
#include "monitor/level_panel.hpp"
#include "monitor/monitor_paint.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace hombre;

namespace {

std::vector<u8> painted_panel(MonitorTheme theme, const PanelLevel& level) {
    static MonitorView view;
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    bitmap.set_theme(theme, nullptr, 0);
    layout_level_panel(view, theme, level);
    paint_monitor(bitmap.surface(), view);
    std::vector<u8> panel;
    for (u32 y = 0; y < kLevelPanelHeight; ++y) {
        const auto row = pens.begin() + y * kMonitorWidth;
        panel.insert(panel.end(), row, row + kLevelPanelWidth);
    }
    return panel;
}

std::string shown_text(const PanelLevel& level) {
    static MonitorView view;
    layout_level_panel(view, chrome::kDefaultTheme, level);
    for (u32 i = 0; i < view.count; ++i) {
        if (view.parts[i].kind == MonitorPartKind::Text) {
            return view.parts[i].text;
        }
    }
    return "";
}

void the_text_tells_the_level() {
    CHECK(shown_text({PanelLevel::Of::Volume, 0, false}) == "  0%");
    CHECK(shown_text({PanelLevel::Of::Volume, 40, false}) == " 40%");
    CHECK(shown_text({PanelLevel::Of::Volume, 100, false}) == "100%");
    CHECK(shown_text({PanelLevel::Of::Volume, 250, false}) == "100%");
    CHECK(shown_text({PanelLevel::Of::Volume, 40, true}) == "mute");
}

void every_part_lies_in_the_panel() {
    static MonitorView view;
    for (const u32 level : {0u, 1u, 55u, 100u}) {
        layout_level_panel(view, chrome::kDefaultTheme, {PanelLevel::Of::Volume, level, false});
        for (u32 i = 0; i < view.count; ++i) {
            const MonitorPart& part = view.parts[i];
            CHECK(part.box.x0 >= 0 && part.box.x1 < static_cast<i32>(kLevelPanelWidth));
            CHECK(part.box.y0 >= 0 && part.box.y1 < static_cast<i32>(kLevelPanelHeight));
            if (part.kind == MonitorPartKind::Slider) {
                CHECK(part.knob.x0 >= part.box.x0 && part.knob.x1 <= part.box.x1);
                CHECK(level != 0 || part.knob.x0 == part.box.x0);
                CHECK(level != 100 || part.knob.x1 == part.box.x1);
            }
        }
    }
}

// Each theme shows a louder volume and a muted one as pictures of their own.
void every_theme_tells_the_volumes_apart() {
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        const MonitorTheme theme = static_cast<MonitorTheme>(i);
        const std::vector<u8> quiet = painted_panel(theme, {PanelLevel::Of::Volume, 30, false});
        CHECK(quiet != painted_panel(theme, {PanelLevel::Of::Volume, 40, false}));
        CHECK(quiet != painted_panel(theme, {PanelLevel::Of::Volume, 30, true}));
        CHECK(quiet != painted_panel(theme, {PanelLevel::Of::Light, 30, false}));
        CHECK(quiet == painted_panel(theme, {PanelLevel::Of::Volume, 30, false}));
    }
}

// On the sad disk's screen the panel has to miss the disk, which is painted
// anew all the time.
void the_panel_lies_below_the_sad_disk() {
    constexpr u32 kSizes[][2] = {{640, 480},   {800, 600},   {1024, 768}, {1280, 800},
                                 {1440, 900},  {1920, 1080}, {3840, 2160}};
    for (const auto& size : kSizes) {
        const PanelPlace place =
            panel_place(size[0], size[1], kLevelPanelWidth, kLevelPanelHeight);
        CHECK(place.fits);
        const u32 disk = kSadDiskCells * (size[1] / (kSadDiskCells * 5));
        CHECK(place.top >= (size[1] + disk) / 2);
        CHECK(place.top + place.height <= size[1]);
        CHECK(place.left + place.width <= size[0]);
    }
    CHECK(!panel_place(200, 100, kLevelPanelWidth, kLevelPanelHeight).fits);
    CHECK(!panel_place(0, 0, kLevelPanelWidth, kLevelPanelHeight).fits);
}

}

int main() {
    the_panel_lies_below_the_sad_disk();
    the_text_tells_the_level();
    every_part_lies_in_the_panel();
    every_theme_tells_the_volumes_apart();
    return check::finish("test_level_panel");
}
