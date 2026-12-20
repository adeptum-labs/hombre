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

#include "bitmap_surface.hpp"
#include "libs/chrome_theme.hpp"
#include "libs/gfx.hpp"
#include "theme_names.hpp"
#include "types.hpp"

namespace hombre {

using MonitorTheme = chrome::Theme;

enum class MonitorPartKind : u8 {
    Window,
    Group,
    Text,
    Gauge,
    Row,
    Scroller,
    Button,
    Drive,
    Dialog,
    Slider,
    Speaker,
    Tab,
    Preview,
    Field,
    Tick
};

// The tabs of the title bar: System Monitor, Settings, Network, Hardware and
// Disks.
inline constexpr u32 kMonitorTabCount = 5;

enum class MonitorAction : u8 {
    None,
    Close,
    SelectTask,
    Inspect,
    Suspend,
    End,
    Reboot,
    SelectDrive,
    Insert,
    Eject,
    SelectEntry,
    Open,
    Up,
    Cancel,
    Back,
    Scroll,
    Confirm,
    Dismiss,
    Cores,
    Volume,
    Mute,
    Theme,
    Tab,
    // The page buttons of the previews: index 0 is back, 1 is on.
    PreviewPage,
    NetToggle,
    NetMode,
    NetField,
    NetApply,
    WifiToggle,
    WifiMode,
    WifiChoose,
    WifiRow,
    WifiOther,
    WifiName,
    WifiPassword,
    WifiShow,
    WifiJoin,
    WifiCancel,
    WifiForget,
    WifiRescan,
    DevLinkToggle,
    // The Hardware tab's buttons: index is the processor's, chip set's,
    // floppy speed's or keyboard joystick's code. Its maximum speed ticks:
    // index 0 is the 68000's and 1 the 68020's.
    HardwareCpu,
    HardwareChipset,
    HardwareFloppy,
    HardwareJoystick,
    HardwareMaxSpeed,
    // A row of the Disks tab: index counts the floppy drives, then the
    // archives, then the row that mounts one.
    SelectDisk
};

// The speaker icon beside the volume slider.
inline constexpr i32 kSpeakerWidth = 11;
inline constexpr i32 kSpeakerHeight = 9;

// One painted and hit-tested piece of the monitor window. A part with an
// action is a target; index is the task, entry or drive it stands for.
struct MonitorPart {
    MonitorPartKind kind;
    MonitorAction action = MonitorAction::None;
    u16 index = 0;
    Rect box;
    Rect knob;
    bool selected, disabled, pressed, warning;
    u32 permille = 0;
    u8 align = 0;
    bool align_left = false;
    char text[80];
};

// The theme previews come kPreviewsPerPage to a page. A page is named by
// the id of its first theme, and a list of more themes than a page holds
// is paged, the pages and the themes wrapping around.
struct PreviewPages {
    u32 themes;

    constexpr bool paged() const { return themes > kPreviewsPerPage; }
    constexpr u32 pages() const { return (themes + kPreviewsPerPage - 1) / kPreviewsPerPage; }
    // The first theme of the page a theme is on.
    constexpr u32 first_of(u32 theme) const {
        return theme < themes ? theme / kPreviewsPerPage * kPreviewsPerPage : 0;
    }
    // The previews on the page that starts at first.
    constexpr u32 shown(u32 first) const {
        const u32 left = first < themes ? themes - first : 0;
        return left < kPreviewsPerPage ? left : kPreviewsPerPage;
    }
    constexpr u32 number(u32 first) const { return first / kPreviewsPerPage + 1; }
    constexpr u32 next(u32 first) const {
        const u32 after = first + kPreviewsPerPage;
        return after < themes ? after : 0;
    }
    constexpr u32 previous(u32 first) const {
        return first >= kPreviewsPerPage ? first - kPreviewsPerPage
                                         : (pages() - 1) * kPreviewsPerPage;
    }
    // The theme after or before one, wrapping.
    constexpr u32 step(u32 theme, bool forward) const {
        return forward ? (theme + 1) % themes : (theme + themes - 1) % themes;
    }
};

// The names shown under the theme previews.
inline constexpr auto& kMonitorThemeNames = theme_names::kShown;

struct MonitorView {
    static constexpr u32 kMaxParts = 160;
    MonitorPart parts[kMaxParts];
    u32 count = 0;
    MonitorTheme theme = chrome::kDefaultTheme;
    // The id of the first theme the previews show.
    u8 preview_first = 0;

    // The topmost part with an action at the point, null if none; under a
    // dialog only its OK and Cancel.
    const MonitorPart* at(i32 x, i32 y) const;
    const MonitorPart* find(MonitorAction action, u32 index = 0) const;
};

struct MonitorMouse {
    i32 x, y;
    u8 buttons;
    i32 wheel;
    u64 now_us;
};

struct MonitorPlacement {
    u32 scale, left, top;
};

// Where the 640x400 window goes on a screen: the largest whole scale that
// fits, at least 1, centred; left and top are 0 on a smaller screen.
inline MonitorPlacement monitor_placement(u32 width, u32 height) {
    u32 scale = width / kMonitorWidth;
    const u32 by_height = height / kMonitorHeight;
    if (by_height < scale) {
        scale = by_height;
    }
    if (scale == 0) {
        scale = 1;
    }
    const u32 used_width = kMonitorWidth * scale;
    const u32 used_height = kMonitorHeight * scale;
    return MonitorPlacement{scale, width > used_width ? (width - used_width) / 2 : 0,
                            height > used_height ? (height - used_height) / 2 : 0};
}

inline const MonitorPart* MonitorView::at(i32 x, i32 y) const {
    const u32 total = count < kMaxParts ? count : kMaxParts;
    u32 first = 0;
    for (u32 i = total; i > 0; --i) {
        if (parts[i - 1].kind == MonitorPartKind::Dialog) {
            first = i;
            break;
        }
    }
    for (u32 i = total; i > first; --i) {
        const MonitorPart& part = parts[i - 1];
        if (part.action != MonitorAction::None && x >= part.box.x0 && x <= part.box.x1 &&
            y >= part.box.y0 && y <= part.box.y1) {
            return &part;
        }
    }
    return nullptr;
}

inline const MonitorPart* MonitorView::find(MonitorAction action, u32 index) const {
    const u32 total = count < kMaxParts ? count : kMaxParts;
    for (u32 i = 0; i < total; ++i) {
        if (parts[i].action == action && parts[i].index == index) {
            return &parts[i];
        }
    }
    return nullptr;
}

}
