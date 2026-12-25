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
#include "../libs/chrome/chrome_paint.hpp"
#include "../libs/chrome/chrome_skins.hpp"
#include "../libs/chrome_palette.hpp"
#include "../types.hpp"
#include "monitor_view.hpp"

// The monitor's parts drawn in the Workbench 3.1, OS4 and Elementary
// themes, and what they share with the Hombre one.

namespace hombre::monitor_theme {

inline i32 text_length(const char* text) {
    i32 length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

inline void fill(const chrome::Surface& surface, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    if (x0 <= x1 && y0 <= y1) {
        surface.fill(surface.ctx, Rect{x0, y0, x1, y1}, pen);
    }
}

inline void outline(const chrome::Surface& surface, const Rect& box, u8 pen) {
    chrome::paint_outline_box(surface, box, pen);
}

// Light along the top and the left, dark along the bottom and the right; the
// right side owns the top right corner and the left side the bottom left.
inline void bevel(const chrome::Surface& surface, const Rect& box, u8 light, u8 dark) {
    fill(surface, box.x0, box.y0, box.x1, box.y0, light);
    fill(surface, box.x0, box.y0, box.x0, box.y1, light);
    fill(surface, box.x1, box.y0, box.x1, box.y1, dark);
    fill(surface, box.x0 + 1, box.y1, box.x1, box.y1, dark);
}

// A tick box's check mark, from the box's top left: seven columns two rows
// high.
inline void tick_mark(const chrome::Surface& surface, const Rect& box, u8 pen) {
    static constexpr i32 kOffsets[7][2] = {{2, 5}, {3, 6}, {4, 7}, {5, 6},
                                           {6, 5}, {7, 4}, {8, 3}};
    for (const auto& offset : kOffsets) {
        fill(surface, box.x0 + offset[0], box.y0 + offset[1], box.x0 + offset[0],
             box.y0 + offset[1] + 1, pen);
    }
}

// The text that fits in the box, from the left or against its right edge.
inline void left_text(const chrome::Surface& surface, const Rect& box, const char* text,
                      u8 pen, const chrome::Metrics& metrics, u8 align) {
    if (text[0] == '\0' || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const i32 height = box.y1 - box.y0 + 1;
    if (height < metrics.font_height) {
        return;
    }
    const u8* chars = reinterpret_cast<const u8*>(text);
    const u32 length = static_cast<u32>(text_length(text));
    const u32 shown = surface.text_fit(surface.ctx, metrics.font, chars, length,
                                       box.x1 - box.x0 + 1);
    if (shown == 0) {
        return;
    }
    const i32 span = surface.text_width(surface.ctx, metrics.font, chars, shown);
    const i32 x = align != 0 ? box.x1 - span + 1 : box.x0;
    const i32 baseline = box.y0 + (height - metrics.font_height) / 2 + metrics.font_baseline;
    surface.text(surface.ctx, metrics.font, x, baseline, pen, chars, shown);
}

inline void label(const chrome::Surface& surface, const Rect& box, const char* text, u8 pen,
                  const chrome::Metrics& metrics) {
    const i32 width = box.x1 - box.x0 + 1;
    if (width < metrics.font_width) {
        return;
    }
    chrome::paint_label(surface, box, reinterpret_cast<const u8*>(text),
                        static_cast<u32>(text_length(text)), pen, metrics);
}

inline constexpr i32 kFieldInset = 4;

inline void button_label(const chrome::Surface& surface, const Rect& box, const char* text,
                         u8 pen, const chrome::Metrics& metrics, bool left) {
    if (left) {
        // Clear of the bevel.
        left_text(surface, Rect{box.x0 + kFieldInset, box.y0, box.x1, box.y1}, text, pen,
                  metrics, 0);
    } else {
        label(surface, box, text, pen, metrics);
    }
}

inline constexpr i32 kFieldCursorWidth = 8;

inline u8 field_text_pen(const MonitorPart& part) {
    return part.warning ? chrome::kCloseRing
           : part.disabled ? chrome::kTitleInactive
                           : chrome::kFrameDark;
}

inline void field_text(const chrome::Surface& surface, const MonitorPart& part, u8 pen,
                       const chrome::Metrics& metrics) {
    left_text(surface,
              Rect{part.box.x0 + kFieldInset, part.box.y0, part.box.x1 - kFieldInset,
                   part.box.y1},
              part.text, pen, metrics, 0);
}

inline void field_cursor(const chrome::Surface& surface, const MonitorPart& part, u8 pen,
                         const chrome::Metrics& metrics) {
    if (!part.selected) {
        return;
    }
    const i32 x0 = part.box.x0 + kFieldInset + text_length(part.text) * metrics.font_width;
    fill(surface, x0, part.box.y0 + 3, x0 + kFieldCursorWidth - 1, part.box.y1 - 3, pen);
}

using IconRows = const char[kSpeakerHeight][kSpeakerWidth + 1];

inline constexpr IconRows kSpeakerCone = {
    "....#......", "...##......", "..###......", "#####......", "#####......",
    "#####......", "..###......", "...##......", "....#......"};
inline constexpr IconRows kSpeakerNearWave = {
    "...........", "...........", "......#....", ".......#...", ".......#...",
    ".......#...", "......#....", "...........", "..........."};
inline constexpr IconRows kSpeakerFarWave = {
    "........#..", ".........#.", "..........#", "..........#", "..........#",
    "..........#", "..........#", ".........#.", "........#.."};
inline constexpr IconRows kSpeakerCross = {
    "...........", "...........", "......#...#", ".......#.#.", "........#..",
    ".......#.#.", "......#...#", "...........", "..........."};

inline void icon_rows(const chrome::Surface& surface, i32 x, i32 y, const IconRows& rows,
                         u8 pen) {
    for (i32 row = 0; row < kSpeakerHeight; ++row) {
        for (i32 column = 0; column < kSpeakerWidth; ++column) {
            if (rows[row][column] == '#') {
                fill(surface, x + column, y + row, x + column, y + row, pen);
            }
        }
    }
}

inline void paint_speaker(const chrome::Surface& surface, const MonitorPart& part, u8 ink,
                          u8 pale) {
    const i32 x = part.box.x0;
    const i32 y = part.box.y0 + (part.box.y1 - part.box.y0 + 1 - kSpeakerHeight) / 2;
    icon_rows(surface, x, y, kSpeakerCone, part.disabled ? pale : ink);
    if (part.disabled) {
        return;
    }
    if (part.selected) {
        icon_rows(surface, x, y, kSpeakerCross, ink);
        return;
    }
    if (part.permille > 0) {
        icon_rows(surface, x, y, kSpeakerNearWave, ink);
    }
    if (part.permille > 500) {
        icon_rows(surface, x, y, kSpeakerFarWave, ink);
    }
}

inline constexpr IconRows kLamp = {
    ".....#.....", "..#.....#..", "....###....", "...#####...", "#..#####..#",
    "...#####...", "....###....", "..#.....#..", ".....#....."};

// The panel light's icon, as large as the speaker.
inline void paint_light(const chrome::Surface& surface, const MonitorPart& part, u8 ink) {
    const i32 y = part.box.y0 + (part.box.y1 - part.box.y0 + 1 - kSpeakerHeight) / 2;
    icon_rows(surface, part.box.x0, y, kLamp, ink);
}

namespace workbench {

inline const chrome::Metrics kMetrics{};

inline void button(const chrome::Surface& surface, const Rect& box, const char* text, bool down,
                   bool disabled, bool left) {
    fill(surface, box.x0, box.y0, box.x1, box.y1, down ? 3 : 0);
    if (down) {
        bevel(surface, box, 1, 2);
    } else {
        bevel(surface, box, 2, 1);
    }
    button_label(surface, box, text, down ? chrome::kMenuLitPen : chrome::kTitleInactive, kMetrics,
                 left);
    if (disabled) {
        for (i32 y = box.y0 + 1; y <= box.y1 - 1; ++y) {
            const i32 want = (y - box.y0 - 1) % 2 == 0 ? 1 : 3;
            for (i32 x = box.x0 + 1; x <= box.x1 - 1; ++x) {
                if ((x - box.x0 - 1) % 4 == want) {
                    fill(surface, x, y, x, y, chrome::kTitleInactive);
                }
            }
        }
    }
}

inline void prop(const chrome::Surface& surface, const Rect& box, const Rect& knob,
                 bool selected) {
    fill(surface, box.x0, box.y0, box.x1, box.y1, 0);
    bevel(surface, box, 1, 2);
    const Rect part{chrome::max_i32(knob.x0, box.x0 + 1), chrome::max_i32(knob.y0, box.y0 + 1),
                    chrome::min_i32(knob.x1, box.x1 - 1), chrome::min_i32(knob.y1, box.y1 - 1)};
    if (part.x1 < part.x0 || part.y1 < part.y0) {
        return;
    }
    fill(surface, part.x0, part.y0, part.x1, part.y1, selected ? 3 : 0);
    bevel(surface, part, 2, 1);
}

inline void window(const chrome::Surface& surface, const MonitorPart& part,
                   const MonitorView& view) {
    const Rect& b = part.box;
    const i32 w = b.x1 - b.x0 + 1;
    const i32 h = b.y1 - b.y0 + 1;
    const i32 right = w - 1;
    const i32 bottom = h - 1;
    const auto f = [&](i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
        fill(surface, b.x0 + x0, b.y0 + y0, b.x0 + x1, b.y0 + y1, pen);
    };
    f(0, 0, right, 14, 3);
    f(0, 15, 1, bottom, 3);
    f(right - 1, 15, right, bottom, 3);
    f(2, bottom - 1, right - 2, bottom, 3);
    bevel(surface, b, 2, 1);
    bevel(surface, Rect{b.x0 + 1, b.y0 + 14, b.x0 + right - 1, b.y0 + bottom - 1}, 1, 2);
    const MonitorPart* close = view.find(MonitorAction::Close);
    const bool pressed = close != nullptr && close->pressed;
    const u8 light = pressed ? 1 : 2;
    const u8 dark = pressed ? 2 : 1;
    f(0, 0, 15, 0, light);
    f(0, 0, 0, 14, light);
    f(15, 1, 15, 14, dark);
    f(1, 14, 15, 14, dark);
    f(16, 0, 16, 13, 2);
    f(16, 14, 16, 14, 1);
    f(4, 5, 10, 5, 1);
    f(4, 5, 4, 9, 1);
    f(10, 5, 10, 9, 2);
    f(5, 9, 10, 9, 2);
    surface.text(surface.ctx, kMetrics.font, b.x0 + 19, b.y0 + 9,
                 chrome::kTitleActive, reinterpret_cast<const u8*>(part.text),
                 static_cast<u32>(text_length(part.text)));
}

}

inline void paint_workbench(const chrome::Surface& surface, const MonitorView& view,
                            bool full = true) {
    if (full) {
        fill(surface, 0, 0, static_cast<i32>(kMonitorWidth) - 1,
             static_cast<i32>(kMonitorHeight) - 1, 0);
    }
    const u32 count = view.count < MonitorView::kMaxParts ? view.count : MonitorView::kMaxParts;
    for (u32 i = 0; i < count; ++i) {
        const MonitorPart& part = view.parts[i];
        const Rect& b = part.box;
        switch (part.kind) {
        case MonitorPartKind::Window:
            workbench::window(surface, part, view);
            break;
        case MonitorPartKind::Group:
            bevel(surface, b, 1, 2);
            left_text(surface, Rect{b.x0 + 8, b.y0 + 3, b.x1 - 8, b.y0 + 12}, part.text,
                      chrome::kTitleInactive, workbench::kMetrics, 0);
            break;
        case MonitorPartKind::Text:
            left_text(surface, b, part.text,
                      part.warning ? chrome::kCloseRing : chrome::kTitleInactive,
                      workbench::kMetrics, part.align);
            break;
        case MonitorPartKind::Field:
            fill(surface, b.x0, b.y0, b.x1, b.y1, 3);
            bevel(surface, b, 1, 2);
            field_text(surface, part, field_text_pen(part), workbench::kMetrics);
            field_cursor(surface, part, chrome::kFrameDark, workbench::kMetrics);
            break;
        case MonitorPartKind::Tick:
            fill(surface, b.x0, b.y0, b.x1, b.y1, 3);
            bevel(surface, b, 1, 2);
            if (part.selected) {
                tick_mark(surface, b, chrome::kTitleInactive);
            }
            break;
        case MonitorPartKind::Row:
            if (part.selected) {
                fill(surface, b.x0, b.y0, b.x1, b.y1, 3);
            }
            left_text(surface, b, part.text,
                      part.selected ? chrome::kMenuLitPen
                                    : (part.warning ? chrome::kCloseRing
                                                    : chrome::kTitleInactive),
                      workbench::kMetrics, 0);
            break;
        case MonitorPartKind::Gauge: {
            fill(surface, b.x0, b.y0, b.x1, b.y1, 0);
            bevel(surface, b, 1, 2);
            const i32 n = ((b.x1 - b.x0 - 1) * static_cast<i32>(part.permille)) / 1000;
            if (n > 0) {
                fill(surface, b.x0 + 1, b.y0 + 1, b.x0 + n, b.y1 - 1, 3);
            }
            break;
        }
        case MonitorPartKind::Scroller:
            workbench::prop(surface, b, part.knob, false);
            break;
        case MonitorPartKind::Button:
        case MonitorPartKind::Drive:
            if (part.action == MonitorAction::Close) {
                break;
            }
            workbench::button(surface, b, part.text, part.pressed || part.selected,
                              part.disabled, part.align_left);
            break;
        case MonitorPartKind::Slider:
            workbench::prop(surface, b, part.knob, part.selected);
            break;
        case MonitorPartKind::Speaker:
            paint_speaker(surface, part, chrome::kTitleInactive, 2);
            break;
        case MonitorPartKind::Light:
            paint_light(surface, part, chrome::kTitleInactive);
            break;
        case MonitorPartKind::Dialog:
            fill(surface, b.x0, b.y0, b.x1, b.y1, 0);
            outline(surface, b, 1);
            bevel(surface, Rect{b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1}, 2, 1);
            bevel(surface, Rect{b.x0 + 8, b.y0 + 6, b.x1 - 8, b.y0 + 31}, 1, 2);
            left_text(surface, Rect{b.x0 + 16, b.y0 + 10, b.x1 - 16, b.y0 + 26}, part.text,
                      chrome::kTitleInactive, workbench::kMetrics, 0);
            break;
        case MonitorPartKind::Tab:
        case MonitorPartKind::Preview:
            break;
        }
    }
}

namespace os4 {

inline const chrome::Metrics kMetrics{1, 8, 5, 6};
inline constexpr u8 kShadow = 5;

inline void window(const chrome::Surface& surface, const chrome::Look& look,
                   const MonitorPart& part, const MonitorView& view) {
    const Rect& b = part.box;
    const i32 w = b.x1 - b.x0 + 1;
    const i32 h = b.y1 - b.y0 + 1;
    const i32 right = w - 1;
    const i32 bottom = h - 1;
    const auto f = [&](i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
        fill(surface, b.x0 + x0, b.y0 + y0, b.x0 + x1, b.y0 + y1, look(pen));
    };
    outline(surface, b, look(chrome::kFrameDark));
    chrome::os4_bar(surface, look, Rect{b.x0 + 1, b.y0 + 1, b.x0 + right - 1, b.y0 + 13},
                    true);
    f(1, 14, right - 1, 14, chrome::kFrameDark);
    f(2, 15, right - 2, bottom - 2, chrome::kInactiveBar2);
    if (view.find(MonitorAction::Tab) != nullptr) {
        f(2, 15, right - 2, 15, chrome::kActiveBar2);
        f(2, 16, right - 2, 16, chrome::kActiveBar5);
    }
    f(1, 15, 1, bottom - 1, chrome::kActiveBar3);
    f(right - 1, 15, right - 1, bottom - 1, chrome::kActiveBar4);
    f(2, bottom - 1, right - 1, bottom - 1, chrome::kActiveBar4);
    const MonitorPart* close = view.find(MonitorAction::Close);
    const bool pressed = close != nullptr && close->pressed;
    if (close != nullptr) {
        const i32 cx = (close->box.x0 + close->box.x1) / 2;
        const i32 cy = (close->box.y0 + close->box.y1) / 2;
        chrome::os4_sheet(surface, look, Rect{cx - 3, cy - 3, cx + 3, cy + 3},
                          chrome::kFrameDark, pressed);
    }
    surface.text(surface.ctx, kMetrics.font, b.x0 + 19, b.y0 + 3 + kMetrics.font_baseline,
                 look(chrome::kTitleActive), reinterpret_cast<const u8*>(part.text),
                 static_cast<u32>(text_length(part.text)));
    const MonitorPart* scroller = view.find(MonitorAction::Scroll);
    if (scroller != nullptr) {
        const Rect field{b.x0 + 7, scroller->box.y0 - 1, scroller->box.x0 - 6,
                         scroller->box.y1 + 1};
        outline(surface, field, look(chrome::kFrameDark));
        fill(surface, field.x0 + 1, field.y1 + 1, field.x1 + 1, field.y1 + 1,
             look(chrome::kFrameLight));
        fill(surface, field.x1 + 1, field.y0 + 1, field.x1 + 1, field.y1,
             look(chrome::kFrameLight));
        fill(surface, field.x0 + 1, field.y0 + 1, field.x1 - 1, field.y1 - 1,
             look(chrome::kInactiveBar3));
    }
}

inline void dialog(const chrome::Surface& surface, const chrome::Look& look,
                   const MonitorPart& part) {
    const Rect& b = part.box;
    fill(surface, b.x1 + 1, b.y0 + 3, b.x1 + 2, b.y1 + 2, look(kShadow));
    fill(surface, b.x0 + 3, b.y1 + 1, b.x1 + 2, b.y1 + 2, look(kShadow));
    outline(surface, b, look(chrome::kFrameDark));
    fill(surface, b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1, look(chrome::kInactiveBar2));
    fill(surface, b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y0 + 1, look(chrome::kFrameLight));
    fill(surface, b.x0 + 1, b.y0 + 1, b.x0 + 1, b.y1 - 1, look(chrome::kFrameLight));
    fill(surface, b.x0 + 1, b.y1 - 1, b.x1 - 1, b.y1 - 1, look(chrome::kInactiveBar5));
    fill(surface, b.x1 - 1, b.y0 + 1, b.x1 - 1, b.y1 - 1, look(chrome::kInactiveBar5));
    left_text(surface, Rect{b.x0 + 16, b.y0 + 10, b.x1 - 16, b.y0 + 26}, part.text,
              look(chrome::kFrameDark), kMetrics, 0);
}

}

inline void paint_os4(const chrome::Surface& surface, const MonitorView& view,
                      bool full = true) {
    const chrome::Look look{surface.depth, static_cast<u8>(view.theme)};
    if (full) {
        fill(surface, 0, 0, static_cast<i32>(kMonitorWidth) - 1,
             static_cast<i32>(kMonitorHeight) - 1, look(4));
    }
    const u32 count = view.count < MonitorView::kMaxParts ? view.count : MonitorView::kMaxParts;
    for (u32 i = 0; i < count; ++i) {
        const MonitorPart& part = view.parts[i];
        const Rect& b = part.box;
        switch (part.kind) {
        case MonitorPartKind::Window:
            os4::window(surface, look, part, view);
            break;
        case MonitorPartKind::Group:
            fill(surface, b.x0, b.y0, b.x1, b.y0, look(chrome::kTrack));
            fill(surface, b.x0, b.y0 + 1, b.x1, b.y0 + 1, look(chrome::kFrameLight));
            left_text(surface, Rect{b.x0 + 8, b.y0 + 3, b.x1 - 8, b.y0 + 12}, part.text,
                      look(chrome::kCloseFill), os4::kMetrics, 0);
            break;
        case MonitorPartKind::Text:
            left_text(surface, b, part.text,
                      look(part.warning ? chrome::kCloseRing : chrome::kFrameDark),
                      os4::kMetrics, part.align);
            break;
        case MonitorPartKind::Field:
            chrome::os4_face(surface, look, b, chrome::Os4State::Pressed);
            field_text(surface, part, look(field_text_pen(part)), os4::kMetrics);
            field_cursor(surface, part, look(chrome::kFrameDark), os4::kMetrics);
            break;
        case MonitorPartKind::Tick:
            chrome::os4_face(surface, look, b, chrome::Os4State::Pressed);
            if (part.selected) {
                tick_mark(surface, b, look(chrome::kFrameDark));
            }
            break;
        case MonitorPartKind::Row:
            if (part.selected) {
                fill(surface, b.x0, b.y0, b.x1, b.y1, look(chrome::kActiveBar4));
            }
            left_text(surface, b, part.text,
                      look(part.selected ? chrome::kMenuLitPen
                           : part.warning ? chrome::kCloseRing
                                          : chrome::kFrameDark),
                      os4::kMetrics, 0);
            break;
        case MonitorPartKind::Gauge: {
            chrome::os4_field(surface, look, b, true, chrome::kKnob0);
            const i32 n = ((b.x1 - b.x0 - 3) * static_cast<i32>(part.permille)) / 1000;
            const i32 rows = b.y1 - b.y0 - 3;
            if (n > 0 && rows > 0) {
                for (i32 row = 0; row < rows; ++row) {
                    fill(surface, b.x0 + 2, b.y0 + 2 + row, b.x0 + 1 + n, b.y0 + 2 + row,
                         look(chrome::kActiveBar2 + ((row * 5) / rows)));
                }
            }
            break;
        }
        case MonitorPartKind::Scroller: {
            chrome::os4_sunken(surface, look, b, true, chrome::kInactiveBar4);
            const Rect knob{b.x0 + 1, chrome::max_i32(part.knob.y0, b.y0 + 1), b.x1 - 1,
                            chrome::min_i32(part.knob.y1, b.y1 - 1)};
            chrome::os4_knob(surface, look, knob, false, false);
            break;
        }
        case MonitorPartKind::Button:
        case MonitorPartKind::Drive: {
            if (part.action == MonitorAction::Close) {
                break;
            }
            const chrome::Os4State state =
                part.pressed ? chrome::Os4State::Pressed
                : part.selected ? chrome::Os4State::Selected
                                : chrome::Os4State::Normal;
            chrome::os4_face(surface, look, b, state);
            const bool chosen = state == chrome::Os4State::Selected;
            button_label(surface, b, part.text,
                         look(part.disabled ? chrome::kMenuGhostPen
                              : chosen ? chrome::kMenuLitPen
                                       : chrome::kFrameDark),
                         os4::kMetrics, part.align_left);
            break;
        }
        case MonitorPartKind::Slider: {
            const i32 cy = (b.y0 + b.y1) / 2;
            chrome::os4_sunken(surface, look, Rect{b.x0, cy - 2, b.x1, cy + 2}, true,
                               chrome::kInactiveBar4);
            const i32 centre = (part.knob.x0 + part.knob.x1) / 2;
            if (part.permille != 0 && centre > b.x0 + 1) {
                for (i32 i = 0; i < 3; ++i) {
                    fill(surface, b.x0 + 1, cy - 1 + i, centre, cy - 1 + i,
                         look(chrome::kActiveBar3 + i));
                }
            }
            chrome::os4_knob(surface, look, part.knob, true, part.selected);
            break;
        }
        case MonitorPartKind::Speaker:
            paint_speaker(surface, part, look(chrome::kFrameDark), look(chrome::kTrack));
            break;
        case MonitorPartKind::Light:
            paint_light(surface, part, look(chrome::kFrameDark));
            break;
        case MonitorPartKind::Dialog:
            os4::dialog(surface, look, part);
            break;
        case MonitorPartKind::Tab:
        case MonitorPartKind::Preview:
            break;
        }
    }
}

namespace elementary {

inline const chrome::Metrics kMetrics{1, 8, 5, 6};
inline constexpr u8 kAa = 9;
inline constexpr u8 kAaAccent = 10;
inline constexpr u8 kAaWindow = 11;
inline constexpr u8 kShadow = 5;
inline constexpr u8 kDialogShadow0 = 13;
inline constexpr u8 kDialogShadow1 = 14;
inline constexpr u8 kTopInsets[5] = {5, 3, 2, 1, 1};

inline chrome::ElFace face(u8 pen) { return chrome::ElFace{pen, pen, 0}; }

inline void window(const chrome::Surface& surface, const chrome::Look& look,
                   const MonitorPart& part, const MonitorView& view) {
    const Rect& b = part.box;
    const i32 w = b.x1 - b.x0 + 1;
    const i32 h = b.y1 - b.y0 + 1;
    const i32 right = w - 1;
    const i32 bottom = h - 1;
    const auto f = [&](i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
        fill(surface, b.x0 + x0, b.y0 + y0, b.x0 + x1, b.y0 + y1, look(pen));
    };
    for (i32 d = 4; d >= 1; --d) {
        f(-d + 1, -d + 3, right + d - 1, bottom + d + 1, kShadow + (d - 1));
    }
    for (i32 row = 0; row < h; ++row) {
        const i32 n = row < 5 ? kTopInsets[row] : 0;
        i32 pen = 0;
        bool own = true;
        if (row == 0) {
            f(n, 0, right - n, 0, chrome::kKnob2);
            own = false;
        } else if (row == 1) {
            pen = chrome::kFrameLight;
        } else if (row < 14) {
            pen = static_cast<u8>(chrome::kActiveBar0 + ((row - 2) * 3) / 12);
        } else if (row == 14) {
            pen = chrome::kTrack;
        } else if (row == bottom) {
            f(0, bottom, right, bottom, chrome::kKnob2);
            own = false;
        } else {
            pen = chrome::kInactiveBar2;
        }
        if (own) {
            const i32 hi = row >= 5 ? n : chrome::max_i32(n, kTopInsets[row - 1] - 1);
            f(n, row, hi, row, chrome::kKnob2);
            f(right - hi, row, right - n, row, chrome::kKnob2);
            f(hi + 1, row, right - hi - 1, row, pen);
        }
        if (n >= 1) {
            f(n - 1, row, n - 1, row, kAaWindow);
            f(right - n + 1, row, right - n + 1, row, kAaWindow);
        }
    }
    const MonitorPart* close = view.find(MonitorAction::Close);
    if (close != nullptr) {
        chrome::paint_circle11(surface, look, close->box.x0 + 1, close->box.y0,
                               chrome::kTrack,
                               close->pressed ? chrome::kInactiveBar5 : chrome::kInactiveBar0,
                               chrome::ElAa{true, kAa});
        chrome::paint_xmark(surface, look, close->box.x0 + 4, close->box.y0 + 3,
                            chrome::kFrameDark);
    }
    surface.text(surface.ctx, kMetrics.font, b.x0 + 19, b.y0 + 3 + kMetrics.font_baseline,
                 look(chrome::kTitleActive), reinterpret_cast<const u8*>(part.text),
                 static_cast<u32>(text_length(part.text)));
    const MonitorPart* scroller = view.find(MonitorAction::Scroll);
    if (scroller != nullptr) {
        const Rect field{b.x0 + 7, scroller->box.y0 - 1, scroller->box.x0 - 6,
                         scroller->box.y1 + 1};
        chrome::el_box(surface, look, field, chrome::kInactiveBar5, true,
                       face(chrome::kInactiveBar0), chrome::ElAa{true, kAa},
                       chrome::kElAllCorners);
    }
}

}

inline void paint_elementary(const chrome::Surface& surface, const MonitorView& view,
                             bool full = true) {
    const chrome::Look look{surface.depth, static_cast<u8>(view.theme)};
    if (full) {
        fill(surface, 0, 0, static_cast<i32>(kMonitorWidth) - 1,
             static_cast<i32>(kMonitorHeight) - 1, look(4));
    }
    bool in_dialog = false;
    const u32 count = view.count < MonitorView::kMaxParts ? view.count : MonitorView::kMaxParts;
    for (u32 i = 0; i < count; ++i) {
        const MonitorPart& part = view.parts[i];
        const Rect& b = part.box;
        switch (part.kind) {
        case MonitorPartKind::Window:
            elementary::window(surface, look, part, view);
            break;
        case MonitorPartKind::Group:
            chrome::el_box(surface, look, b, chrome::kInactiveBar5, true,
                           elementary::face(chrome::kInactiveBar0),
                           chrome::ElAa{true, elementary::kAa}, chrome::kElAllCorners);
            left_text(surface, Rect{b.x0 + 8, b.y0 + 3, b.x1 - 8, b.y0 + 12}, part.text,
                      look(chrome::kFrameDark), elementary::kMetrics, 0);
            break;
        case MonitorPartKind::Text:
            left_text(surface, b, part.text,
                      look(part.warning ? chrome::kCloseRing : chrome::kFrameDark),
                      elementary::kMetrics, part.align);
            break;
        case MonitorPartKind::Field:
            chrome::el_face(surface, look, b, chrome::ElState::Pressed,
                            chrome::ElAa{true, elementary::kAa});
            field_text(surface, part, look(field_text_pen(part)), elementary::kMetrics);
            field_cursor(surface, part, look(chrome::kFrameDark), elementary::kMetrics);
            break;
        case MonitorPartKind::Tick:
            chrome::el_face(surface, look, b, chrome::ElState::Pressed,
                            chrome::ElAa{true, elementary::kAa});
            if (part.selected) {
                tick_mark(surface, b, look(chrome::kFrameDark));
            }
            break;
        case MonitorPartKind::Row:
            if (part.selected) {
                fill(surface, b.x0, b.y0, b.x1, b.y1, look(chrome::kActiveBar4));
            }
            left_text(surface, b, part.text,
                      look(part.selected ? chrome::kMenuLitPen
                           : part.warning ? chrome::kCloseRing
                                          : chrome::kFrameDark),
                      elementary::kMetrics, 0);
            break;
        case MonitorPartKind::Gauge: {
            const i32 top = b.y0 + (b.y1 - b.y0 + 1 - 6) / 2;
            const i32 n = ((b.x1 - b.x0 + 1) * static_cast<i32>(part.permille)) / 1000;
            for (i32 row = 0; row < 6; ++row) {
                const i32 ins = chrome::pill_inset(chrome::min_i32(row, 5 - row));
                fill(surface, b.x0 + ins, top + row, b.x1 - ins, top + row,
                     look(chrome::kInactiveBar4));
                if (n > 0) {
                    fill(surface, b.x0 + ins, top + row,
                         chrome::min_i32(b.x0 + n - 1, b.x1 - ins), top + row,
                         look(chrome::kActiveBar4));
                }
            }
            break;
        }
        case MonitorPartKind::Scroller:
            fill(surface, b.x0, b.y0, b.x1, b.y1, look(chrome::kInactiveBar3));
            for (i32 y = part.knob.y0 + 1; y < part.knob.y1; ++y) {
                const i32 ins = chrome::pill_inset(
                    chrome::min_i32(y - part.knob.y0 - 1, part.knob.y1 - 1 - y));
                fill(surface, b.x0 + 3 + ins, y, b.x1 - 3 - ins, y, look(chrome::kKnob2));
            }
            break;
        case MonitorPartKind::Button:
        case MonitorPartKind::Drive: {
            if (part.action == MonitorAction::Close) {
                break;
            }
            const bool suggested = in_dialog && part.action == MonitorAction::Confirm;
            if (suggested) {
                const u8 fill_pen = part.pressed ? chrome::kActiveBar5 : chrome::kActiveBar4;
                chrome::el_box(surface, look, b, chrome::kActiveBar6, true,
                               elementary::face(fill_pen),
                               chrome::ElAa{true, elementary::kAaAccent},
                               chrome::kElAllCorners);
            } else if (part.disabled) {
                chrome::el_face(surface, look, b, chrome::ElState::Disabled,
                                chrome::ElAa{false, 0});
            } else {
                const chrome::ElState state =
                    part.pressed ? chrome::ElState::Pressed
                    : part.selected ? chrome::ElState::Selected
                                    : chrome::ElState::Normal;
                chrome::el_face(surface, look, b, state, chrome::ElAa{true, elementary::kAa});
            }
            button_label(surface, b, part.text,
                         look(suggested ? chrome::kMenuLitPen
                              : part.disabled ? chrome::kMenuGhostPen
                                              : chrome::kFrameDark),
                         elementary::kMetrics, part.align_left);
            break;
        }
        case MonitorPartKind::Slider: {
            const i32 cy = (b.y0 + b.y1) / 2;
            const i32 centre = (part.knob.x0 + part.knob.x1) / 2;
            constexpr i32 kInsets[4] = {1, 0, 0, 1};
            for (i32 i = 0; i < 4; ++i) {
                const i32 y = cy - 1 + i;
                fill(surface, b.x0 + kInsets[i], y, b.x1 - kInsets[i], y,
                     look(chrome::kInactiveBar5));
                if (part.permille != 0 && centre > b.x0) {
                    fill(surface, b.x0 + kInsets[i], y, centre, y,
                         look(chrome::kActiveBar4));
                }
            }
            chrome::paint_circle11(surface, look, part.knob.x0, b.y0 + 1,
                                   part.selected ? chrome::kActiveBar4 : chrome::kTrack,
                                   chrome::kKnob0, chrome::ElAa{false, 0});
            break;
        }
        case MonitorPartKind::Speaker:
            paint_speaker(surface, part, look(chrome::kFrameDark), look(chrome::kTrack));
            break;
        case MonitorPartKind::Light:
            paint_light(surface, part, look(chrome::kFrameDark));
            break;
        case MonitorPartKind::Dialog: {
            in_dialog = true;
            fill(surface, b.x0 - 1, b.y0 + 1, b.x1 + 1, b.y1 + 2,
                 look(elementary::kDialogShadow1));
            fill(surface, b.x0, b.y0 + 1, b.x1, b.y1 + 1,
                 look(elementary::kDialogShadow0));
            chrome::el_box(surface, look, b, chrome::kKnob2, true,
                           elementary::face(chrome::kInactiveBar2), chrome::ElAa{false, 0},
                           chrome::kElAllCorners);
            left_text(surface, Rect{b.x0 + 16, b.y0 + 10, b.x1 - 16, b.y0 + 26}, part.text,
                      look(chrome::kFrameDark), elementary::kMetrics, 0);
            break;
        }
        case MonitorPartKind::Tab:
        case MonitorPartKind::Preview:
            break;
        }
    }
}

}
