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

#pragma once

#include "../libs/chrome/chrome.hpp"
#include "../types.hpp"
#include "monitor_view.hpp"

// The small panel a volume or panel light key shows over whatever is on the
// screen, in the look of the system monitor.
namespace hombre {

inline constexpr u32 kLevelPanelWidth = 236;
inline constexpr u32 kLevelPanelHeight = 38;

struct PanelLevel {
    enum class Of : u8 { Volume, Light };
    Of of = Of::Volume;
    u32 percent = 0;
    bool muted = false;
};

namespace level_panel {

// Every theme leaves these rows clear for one line of parts.
inline constexpr i32 kLineTop = 12;
inline constexpr i32 kLineHeight = 13;
inline constexpr i32 kTextTop = 14;
inline constexpr i32 kTextHeight = 10;
inline constexpr i32 kIconLeft = 16;
inline constexpr i32 kSliderLeft = kIconLeft + kSpeakerWidth + 6;
inline constexpr i32 kTravel = 136;
inline constexpr i32 kKnobWidth = 12;
inline constexpr i32 kTextLeft = kSliderLeft + kTravel + kKnobWidth + 6;

inline MonitorPart& add(MonitorView& view, MonitorPartKind kind, const Rect& box) {
    MonitorPart& part = view.parts[view.count++];
    part = MonitorPart{};
    part.kind = kind;
    part.box = box;
    return part;
}

// "mute", or the level right-aligned as wide.
inline void level_text(char* out, const PanelLevel& level) {
    if (level.muted) {
        __builtin_memcpy(out, "mute", 5);
        return;
    }
    const u32 percent = level.percent;
    out[0] = percent >= 100 ? static_cast<char>('0' + percent / 100) : ' ';
    out[1] = percent >= 10 ? static_cast<char>('0' + percent / 10 % 10) : ' ';
    out[2] = static_cast<char>('0' + percent % 10);
    out[3] = '%';
    out[4] = '\0';
}

}

// Lays the panel out in the top left corner of the view.
inline void layout_level_panel(MonitorView& view, MonitorTheme theme, const PanelLevel& wanted) {
    using namespace level_panel;
    const PanelLevel level{wanted.of, wanted.percent < 100 ? wanted.percent : 100, wanted.muted};
    view.count = 0;
    view.theme = theme;
    add(view, MonitorPartKind::Dialog,
        Rect{0, 0, static_cast<i32>(kLevelPanelWidth) - 1,
             static_cast<i32>(kLevelPanelHeight) - 1});
    constexpr i32 kLineBottom = kLineTop + kLineHeight - 1;
    MonitorPart& icon =
        add(view,
            level.of == PanelLevel::Of::Light ? MonitorPartKind::Light : MonitorPartKind::Speaker,
            Rect{kIconLeft, kLineTop, kIconLeft + kSpeakerWidth - 1, kLineBottom});
    icon.selected = level.muted;
    icon.permille = level.percent * 10;
    MonitorPart& slider =
        add(view, MonitorPartKind::Slider,
            Rect{kSliderLeft, kLineTop, kSliderLeft + kTravel + kKnobWidth - 1, kLineBottom});
    const i32 knob = kSliderLeft + static_cast<i32>(level.percent * kTravel / 100);
    slider.knob = Rect{knob, kLineTop, knob + kKnobWidth - 1, kLineBottom};
    slider.permille = level.muted ? 0 : level.percent * 10;
    MonitorPart& text =
        add(view, MonitorPartKind::Text,
            Rect{kTextLeft, kTextTop, kTextLeft + 4 * chrome::Metrics{}.font_width - 1,
                 kTextTop + kTextHeight - 1});
    level_text(text.text, level);
}

}
