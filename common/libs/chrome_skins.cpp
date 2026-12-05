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

#include "chrome_skins.hpp"

#include "chrome_palette.hpp"

namespace hombre::chrome {

namespace {

u8 g_theme = static_cast<u8>(Theme::Hombre);

void fill(const Surface& surface, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    if (x0 <= x1 && y0 <= y1) {
        surface.fill(surface.ctx, Rect{x0, y0, x1, y1}, pen);
    }
}

constexpr i32 kNoPen = -1;

// The rows of the Elementary corner table, top left, for the main and the
// cut-down shapes.
constexpr char kElCorner[4][4] = {
    {'.', '.', 'h', '#'},
    {'.', '#', '#', 'f'},
    {'h', '#', 'f', 'f'},
    {'#', 'f', 'f', 'f'},
};
constexpr char kElCornerSmall[2][2] = {
    {'.', '#'},
    {'#', 'f'},
};

// The pen of a pixel of an el_box face, kNoPen where the shape leaves it.
i32 el_pixel_pen(const Look& look, u8 border, bool has_face, ElFace face, ElAa aa,
                 u8 corners, i32 c, i32 r, bool top, bool left, bool cut, i32 face_row) {
    u8 corner = top ? (left ? kElTopLeft : kElTopRight)
                    : (left ? kElBottomLeft : kElBottomRight);
    char cls = c == 0 || r == 0 ? '#' : 'f';
    if ((corners & corner) != 0) {
        if (cut) {
            if (r < 2 && c < 2) {
                cls = kElCornerSmall[r][c];
            }
        } else if (r < 4 && c < 4) {
            cls = kElCorner[r][c];
        }
    }
    switch (cls) {
    case '#':
        return look(border);
    case 'f':
        if (!has_face) {
            return kNoPen;
        }
        return look(face_row < face.split ? face.top : face.bottom);
    case 'h':
        return aa.has ? look(aa.pen) : kNoPen;
    default:
        return kNoPen;
    }
}

}

Theme theme() { return static_cast<Theme>(__atomic_load_n(&g_theme, __ATOMIC_RELAXED)); }

void set_theme(Theme value) {
    __atomic_store_n(&g_theme, static_cast<u8>(value), __ATOMIC_RELAXED);
}

void os4_face(const Surface& surface, const Look& look, const Rect& box, Os4State state,
              bool face_rows) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    paint_outline_box(surface, box, look(kFrameDark));
    if (w < 5 || h < 5) {
        return;
    }
    if (face_rows) {
        const i32 rows = h - 4;
        for (i32 i = 0; i < rows; ++i) {
            const u8 pen = state == Os4State::Normal
                               ? static_cast<u8>(kInactiveBar0 + 5 - (i * 3) / rows)
                           : state == Os4State::Pressed
                               ? static_cast<u8>(kInactiveBar3 + (i * 3) / rows)
                               : static_cast<u8>(kActiveBar4 - (i * 3) / rows);
            fill(surface, box.x0 + 2, box.y0 + 2 + i, box.x1 - 2, box.y0 + 2 + i, look(pen));
        }
    }
    const u8 br = look(state == Os4State::Normal ? kTrack
                     : state == Os4State::Pressed ? kFrameLight
                                                  : kActiveBar6);
    const u8 tl = look(state == Os4State::Normal ? kFrameLight
                     : state == Os4State::Pressed ? kTrack
                                                  : kActiveBar0);
    fill(surface, box.x0 + 1, box.y1 - 1, box.x1 - 1, box.y1 - 1, br);
    fill(surface, box.x1 - 1, box.y0 + 1, box.x1 - 1, box.y1 - 1, br);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y0 + 1, tl);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x0 + 1, box.y1 - 1, tl);
}

void os4_field(const Surface& surface, const Look& look, const Rect& box, bool has_paper,
               u8 paper) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    if (w < 5 || h < 5) {
        paint_outline_box(surface, box, look(kFrameDark));
        return;
    }
    const u8 dark = look(kTrack);
    const u8 light = look(kFrameLight);
    fill(surface, box.x0, box.y0, box.x1, box.y0, dark);
    fill(surface, box.x0, box.y0, box.x0, box.y1, dark);
    fill(surface, box.x1, box.y0, box.x1, box.y1, light);
    fill(surface, box.x0 + 1, box.y1, box.x1, box.y1, light);
    paint_outline_box(surface, Rect{box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1},
                      look(kFrameDark));
    if (has_paper) {
        fill(surface, box.x0 + 2, box.y0 + 2, box.x1 - 2, box.y1 - 2, look(paper));
    }
}

void os4_sunken(const Surface& surface, const Look& look, const Rect& box, bool has_paper,
                u8 paper) {
    const u8 dark = look(kTrack);
    const u8 light = look(kFrameLight);
    fill(surface, box.x0, box.y0, box.x1, box.y0, dark);
    fill(surface, box.x0, box.y0, box.x0, box.y1, dark);
    fill(surface, box.x1, box.y0, box.x1, box.y1, light);
    fill(surface, box.x0 + 1, box.y1, box.x1, box.y1, light);
    if (has_paper) {
        fill(surface, box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1, look(paper));
    }
}

void os4_knob(const Surface& surface, const Look& look, const Rect& box, bool along_x,
              bool held) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    paint_outline_box(surface, box, look(kFrameDark));
    if (w < 4 || h < 4) {
        return;
    }
    const auto pen = [&](i32 i, i32 n) {
        return held ? static_cast<u8>(kActiveBar3 - (i * 3) / n)
                    : static_cast<u8>(kKnob2 - (i * 3) / n);
    };
    if (along_x) {
        const i32 rows = h - 2;
        for (i32 i = 0; i < rows; ++i) {
            fill(surface, box.x0 + 1, box.y0 + 1 + i, box.x1 - 1, box.y0 + 1 + i,
                 look(pen(i, rows)));
        }
    } else {
        const i32 columns = w - 2;
        for (i32 i = 0; i < columns; ++i) {
            fill(surface, box.x0 + 1 + i, box.y0 + 1, box.x0 + 1 + i, box.y1 - 1,
                 look(pen(i, columns)));
        }
    }
    fill(surface, box.x0 + 1, box.y1 - 1, box.x1 - 1, box.y1 - 1, look(kTrack));
    fill(surface, box.x1 - 1, box.y0 + 1, box.x1 - 1, box.y1 - 1, look(kTrack));
    const u8 light = look(kFrameLight);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y0 + 1, light);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x0 + 1, box.y1 - 1, light);
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const u8 line = look(kFrameDark);
    constexpr i32 kGripSteps[3] = {-2, 0, 2};
    if (along_x && w >= 12 && h >= 6) {
        for (const i32 dx : kGripSteps) {
            fill(surface, cx + dx, cy - 1, cx + dx, cy - 1, line);
            fill(surface, cx + dx, cy + 1, cx + dx, cy + 1, line);
        }
    } else if (!along_x && h >= 12 && w >= 6) {
        for (const i32 dy : kGripSteps) {
            fill(surface, cx - 1, cy + dy, cx - 1, cy + dy, line);
            fill(surface, cx + 1, cy + dy, cx + 1, cy + dy, line);
        }
    }
}

void el_prop_knob(const Surface& surface, const Look& look, const Rect& knob, bool along_x,
                  bool held) {
    const i32 w = knob.x1 - knob.x0 + 1;
    const i32 h = knob.y1 - knob.y0 + 1;
    if (w < 3 || h < 3) {
        return;
    }
    const u8 pen = look(held ? kFrameDark : kKnob2);
    // Too short along its travel for the pill's rounded ends, which would
    // leave a speck of a few pixels, the knob is a bar as thick as a long
    // one's middle.
    constexpr i32 kShortKnob = 8;
    if ((along_x ? w : h) < kShortKnob) {
        const i32 edge = (along_x ? h : w) < 10 ? 1 : 3;
        if (along_x) {
            fill(surface, knob.x0 + 1, knob.y0 + edge, knob.x1 - 1, knob.y1 - edge, pen);
        } else {
            fill(surface, knob.x0 + edge, knob.y0 + 1, knob.x1 - edge, knob.y1 - 1, pen);
        }
        return;
    }
    if (along_x) {
        const i32 edge = h < 10 ? 1 : 3;
        for (i32 x = knob.x0 + 1; x < knob.x1; ++x) {
            const i32 d = min_i32(x - knob.x0 - 1, knob.x1 - 1 - x);
            const i32 ins = edge + pill_inset(d);
            fill(surface, x, knob.y0 + ins, x, knob.y1 - ins, pen);
        }
    } else {
        const i32 edge = w < 10 ? 1 : 3;
        for (i32 y = knob.y0 + 1; y < knob.y1; ++y) {
            const i32 d = min_i32(y - knob.y0 - 1, knob.y1 - 1 - y);
            const i32 ins = edge + pill_inset(d);
            fill(surface, knob.x0 + ins, y, knob.x1 - ins, y, pen);
        }
    }
}

u8 os4_bar_pen(u32 row, u32 rows, bool active) {
    if (rows < 3) {
        return active ? kActiveBar4 : kInactiveBar2;
    }
    if (active) {
        if (row == 0) {
            return kActiveBar2;
        }
        if (row == rows - 1) {
            return kActiveBar7;
        }
        return static_cast<u8>(kActiveBar6 - ((row - 1) * 7) / (rows - 2));
    }
    if (row == 0) {
        return kInactiveBar0;
    }
    if (row == rows - 1) {
        return kInactiveBar5;
    }
    return static_cast<u8>(kInactiveBar4 - ((row - 1) * 5) / (rows - 2));
}

void os4_sheet(const Surface& surface, const Look& look, const Rect& box, u8 line,
               bool pressed) {
    paint_outline_box(surface, box, line);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1,
         look(pressed ? kKnob2 : kKnob1));
    const u8 edge = look(pressed ? kTrack : kFrameLight);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y0 + 1, edge);
    fill(surface, box.x0 + 1, box.y0 + 1, box.x0 + 1, box.y1 - 1, edge);
}

namespace {

constexpr char kSizeRows[7][8] = {
    "......#",
    ".....##",
    "....#f#",
    "...#ff#",
    "..#fff#",
    ".#ffff#",
    "#######",
};

}

void os4_size(const Surface& surface, const Look& look, const Rect& box) {
    const i32 right =
        box.x1 - (static_cast<i32>(kSizeBorderRight) - 7) / 2;
    const i32 bottom = box.y1 - (static_cast<i32>(kSizeBorderBottom) - 7) / 2;
    if (right < 6 || bottom < 6) {
        return;
    }
    for (i32 row = 0; row < 7; ++row) {
        for (i32 column = 0; column < 7; ++column) {
            if (kSizeRows[row][column] == '#') {
                fill(surface, right - 6 + column, bottom - 6 + row, right - 6 + column,
                     bottom - 6 + row, look(kFrameDark));
            } else if (kSizeRows[row][column] == 'f') {
                fill(surface, right - 6 + column, bottom - 6 + row, right - 6 + column,
                     bottom - 6 + row, look(kKnob0));
            }
        }
    }
}

void el_box(const Surface& surface, const Look& look, const Rect& box, u8 border, bool has_face,
            ElFace face, ElAa aa, u8 corners) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    if (w < 8 || h < 5) {
        paint_outline_box(surface, box, look(kFrameDark));
        return;
    }
    for (i32 y = box.y0; y <= box.y1; ++y) {
        const i32 top = y - box.y0;
        const i32 bottom = box.y1 - y;
        const i32 r = min_i32(top, bottom);
        const i32 face_row = y - box.y0 - 1;
        i32 run_x0 = 0;
        i32 run_pen = -1;
        const auto flush = [&](i32 x) {
            if (run_pen != -1) {
                fill(surface, run_x0, y, x - 1, y, static_cast<u8>(run_pen));
            }
            run_pen = -1;
            run_x0 = x;
        };
        for (i32 x = box.x0; x <= box.x1; ++x) {
            const i32 left = x - box.x0;
            const i32 right = box.x1 - x;
            const i32 c = min_i32(left, right);
            const i32 pen = el_pixel_pen(look, border, has_face, face, aa, corners, c, r,
                                         top <= bottom, left <= right, h < 8, face_row);
            if (pen == run_pen) {
                continue;
            }
            flush(x);
            run_pen = pen;
        }
        flush(box.x1 + 1);
    }
}

void el_face(const Surface& surface, const Look& look, const Rect& box, ElState state, ElAa aa,
             u8 corners) {
    const i32 h = box.y1 - box.y0 + 1;
    const i32 rows = h - 2;
    u8 border = kTrack;
    ElFace face{};
    switch (state) {
    case ElState::Normal:
        face = ElFace{kInactiveBar0, kInactiveBar1, (rows > 0 ? rows : 1) / 2};
        break;
    case ElState::Pressed:
        face = ElFace{kInactiveBar5, kInactiveBar4, 1};
        break;
    case ElState::Selected:
        face = ElFace{kTrack, kInactiveBar5, 1};
        break;
    case ElState::Disabled:
        border = kInactiveBar4;
        face = ElFace{kInactiveBar2, kInactiveBar2, 0};
        break;
    case ElState::Suggested:
        border = kActiveBar6;
        face = ElFace{kActiveBar4, kActiveBar4, 0};
        break;
    case ElState::SuggestedPressed:
        border = kActiveBar6;
        face = ElFace{kActiveBar5, kActiveBar5, 0};
        break;
    }
    el_box(surface, look, box, border, true, face, aa, corners);
}

void el_field(const Surface& surface, const Look& look, const Rect& box) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    if (w < 3 || h < 3) {
        paint_outline_box(surface, box, look(kFrameDark));
        return;
    }
    const u8 pen = look(kTrack);
    fill(surface, box.x0 + 1, box.y0, box.x1 - 1, box.y0, pen);
    fill(surface, box.x0 + 1, box.y1, box.x1 - 1, box.y1, pen);
    fill(surface, box.x0, box.y0 + 1, box.x0, box.y1 - 1, pen);
    fill(surface, box.x1, box.y0 + 1, box.x1, box.y1 - 1, pen);
}

i32 pill_inset(i32 d) { return d == 0 ? 2 : d == 1 ? 1 : 0; }

void paint_circle11(const Surface& surface, const Look& look, i32 x, i32 y, u8 ring, u8 face,
                    ElAa aa) {
    constexpr const char* kRows[11] = {
        "...h###h...",
        "..##fff##..",
        ".#fffffff#.",
        "h#fffffff#h",
        "#fffffffff#",
        "#fffffffff#",
        "#fffffffff#",
        "h#fffffff#h",
        ".#fffffff#.",
        "..##fff##..",
        "...h###h...",
    };
    for (i32 row = 0; row < 11; ++row) {
        for (i32 col = 0; col < 11; ++col) {
            const char cls = kRows[row][col];
            if (cls == '#') {
                fill(surface, x + col, y + row, x + col, y + row, look(ring));
            } else if (cls == 'f') {
                fill(surface, x + col, y + row, x + col, y + row, look(face));
            } else if (cls == 'h' && aa.has) {
                fill(surface, x + col, y + row, x + col, y + row, look(aa.pen));
            }
        }
    }
}

void paint_xmark(const Surface& surface, i32 x, i32 y, u8 pen) {
    constexpr const char* kRows[5] = {
        "#...#",
        ".#.#.",
        "..#..",
        ".#.#.",
        "#...#",
    };
    for (i32 row = 0; row < 5; ++row) {
        for (i32 col = 0; col < 5; ++col) {
            if (kRows[row][col] == '#') {
                fill(surface, x + col, y + row, x + col, y + row, pen);
            }
        }
    }
}

void paint_sheets(const Surface& surface, const Rect& button, u8 line, bool back_filled,
                  u8 back_fill, bool front_filled, u8 front_fill) {
    const i32 cx = (button.x0 + button.x1) / 2;
    const i32 cy = (button.y0 + button.y1) / 2;
    const Rect back{cx - 3, cy - 3, cx + 1, cy + 1};
    const Rect front{cx - 1, cy - 1, cx + 3, cy + 3};
    if (back_filled) {
        fill(surface, back.x0, back.y0, back.x1, back.y1, back_fill);
        paint_outline_box(surface, back, line);
    } else {
        paint_outline_box(surface, back, line);
    }
    if (front_filled) {
        fill(surface, front.x0, front.y0, front.x1, front.y1, front_fill);
    }
    paint_outline_box(surface, front, line);
}

void paint_zoom_sheet(const Surface& surface, const Rect& button, u8 line, bool filled,
                      u8 paper, u8 quarter) {
    const i32 cx = (button.x0 + button.x1) / 2;
    const i32 cy = (button.y0 + button.y1) / 2;
    const Rect sheet{cx - 3, cy - 3, cx + 3, cy + 3};
    if (!filled) {
        paint_outline_box(surface, sheet, line);
        return;
    }
    fill(surface, sheet.x0, sheet.y0, sheet.x1, sheet.y1, paper);
    paint_outline_box(surface, sheet, line);
    const Rect box{sheet.x0, sheet.y0, cx, cy};
    fill(surface, box.x0, box.y0, box.x1, box.y1, quarter);
    paint_outline_box(surface, box, line);
}

void paint_arrow_triangle(const Surface& surface, const Rect& box, Arrow arrow, u8 pen) {
    const i32 width = box.x1 - box.x0 + 1;
    const i32 height = box.y1 - box.y0 + 1;
    const bool vertical = arrow == Arrow::Up || arrow == Arrow::Down;
    const i32 rows = arrow_rows(vertical ? width : height, vertical ? height : width);
    const i32 mid_x0 = (width - 1) / 2;
    const i32 mid_x1 = width / 2;
    const i32 mid_y0 = (height - 1) / 2;
    const i32 mid_y1 = height / 2;
    const i32 top = (height - rows) / 2;
    const i32 left = (width - rows) / 2;
    for (i32 i = 0; i < rows; ++i) {
        if (vertical) {
            const i32 y = box.y0 + (arrow == Arrow::Up ? top + i : top + rows - 1 - i);
            fill(surface, box.x0 + mid_x0 - i, y, box.x0 + mid_x1 + i, y, pen);
        } else {
            const i32 x = box.x0 + (arrow == Arrow::Left ? left + i : left + rows - 1 - i);
            fill(surface, x, box.y0 + mid_y0 - i, x, box.y0 + mid_y1 + i, pen);
        }
    }
}

void paint_os4_arrow_button(const Surface& surface, const Look& look, const Rect& box,
                            Arrow arrow, bool pressed) {
    fill(surface, box.x0, box.y0, box.x1, box.y1, look(kInactiveBar4));
    os4_face(surface, look, box, pressed ? Os4State::Pressed : Os4State::Normal);
    paint_arrow_triangle(surface, box, arrow, look(kFrameDark));
}

void paint_el_arrow_button(const Surface& surface, const Look& look, const Rect& box,
                           Arrow arrow, bool pressed) {
    fill(surface, box.x0, box.y0, box.x1, box.y1, look(kInactiveBar3));
    paint_arrow_triangle(surface, box, arrow, look(pressed ? kFrameDark : kKnob2));
}

namespace {

// A tab's two cut top corners and its sides, shared by Hombre and OS4.
void tab_outline(const Surface& surface, i32 x0, i32 x1, i32 top, i32 bottom, u8 pen) {
    fill(surface, x0 + 2, top, x1 - 2, top, pen);
    fill(surface, x0 + 1, top + 1, x0 + 1, top + 1, pen);
    fill(surface, x1 - 1, top + 1, x1 - 1, top + 1, pen);
    fill(surface, x0, top + 2, x0, bottom, pen);
    fill(surface, x1, top + 2, x1, bottom, pen);
}

void classic_strip(const Surface& surface, const TabPens& pens, i32 x0, i32 x1, i32 s0) {
    fill(surface, x0, s0, x1, s0, pens.flat ? pens.text : pens.shine);
}

void classic_tab(const Surface& surface, const TabPens& pens, const Tab& tab) {
    const i32 x0 = tab.box.x0;
    const i32 x1 = tab.box.x1;
    const i32 s0 = tab.box.y1 + 1;
    const bool current = tab.state == TabState::Current;
    const bool pressed = tab.state == TabState::Pressed;
    const i32 top = current ? tab.box.y0 : tab.box.y0 + 2;
    const i32 bottom = current ? s0 : tab.box.y1;
    u8 shine = pens.flat ? pens.text : pens.shine;
    u8 shadow = pens.flat ? pens.text : pens.shadow;
    if (pressed) {
        fill(surface, x0 + 1, top + 1, x1 - 1, bottom,
             pens.flat ? pens.text : pens.fill);
        const u8 swap = shine;
        shine = shadow;
        shadow = swap;
    } else if (current) {
        fill(surface, x0 + 1, top + 1, x1 - 1, bottom, pens.ground);
    }
    fill(surface, x0, top, x1 - 1, top, shine);
    fill(surface, x0, top, x0, bottom, shine);
    fill(surface, x1, top, x1, bottom, shadow);
    if (pens.flat && current) {
        fill(surface, x0 + 1, top + 1, x1 - 1, top + 1, shine);
    }
}

void hombre_tab(const Surface& surface, const Look& look, const Tab& tab) {
    const i32 x0 = tab.box.x0;
    const i32 x1 = tab.box.x1;
    const bool current = tab.state == TabState::Current;
    const bool lit = tab.state != TabState::Other;
    const i32 top = current ? tab.box.y0 : tab.box.y0 + 2;
    const i32 n = tab.box.y1 - top;
    for (i32 i = 0; i < n; ++i) {
        const u8 pen = lit ? static_cast<u8>(kActiveBar2 + (i * 4) / n)
                           : static_cast<u8>(kKnob0 + (i * 3) / n);
        fill(surface, i == 0 ? x0 + 2 : x0 + 1, top + 1 + i, i == 0 ? x1 - 2 : x1 - 1,
             top + 1 + i, look(pen));
    }
    tab_outline(surface, x0, x1, top, tab.box.y1, look(kFrameDark));
}

void os4_tab(const Surface& surface, const Look& look, const Tab& tab) {
    const i32 x0 = tab.box.x0;
    const i32 x1 = tab.box.x1;
    const i32 s0 = tab.box.y1 + 1;
    const bool current = tab.state == TabState::Current;
    const bool pressed = tab.state == TabState::Pressed;
    if (current) {
        tab_outline(surface, x0, x1, tab.box.y0, s0, look(kFrameDark));
        const i32 n = tab.box.y1 - tab.box.y0 - 1;
        for (i32 i = 0; i < n; ++i) {
            fill(surface, x0 + 2, tab.box.y0 + 2 + i, x1 - 1, tab.box.y0 + 2 + i,
                 look(static_cast<u8>(kActiveBar0 + (i * 3) / n)));
        }
        fill(surface, x0 + 2, s0, x1 - 1, s0, look(kActiveBar2));
        fill(surface, x0 + 2, tab.box.y0 + 1, x1 - 2, tab.box.y0 + 1, look(kFrameLight));
        fill(surface, x0 + 1, tab.box.y0 + 2, x0 + 1, s0, look(kFrameLight));
        return;
    }
    const i32 top = tab.box.y0 + 2;
    const i32 bottom = tab.box.y1;
    tab_outline(surface, x0, x1, top, bottom, look(kFrameDark));
    if (pressed) {
        fill(surface, x0 + 2, top + 1, x1 - 2, top + 1, look(kInactiveBar5));
        fill(surface, x0 + 1, top + 2, x1 - 1, bottom, look(kInactiveBar5));
        return;
    }
    fill(surface, x0 + 2, top + 2, x1 - 2, bottom, look(kInactiveBar2));
    fill(surface, x1 - 1, top + 2, x1 - 1, bottom, look(kInactiveBar4));
    fill(surface, x0 + 2, top + 1, x1 - 2, top + 1, look(kFrameLight));
    fill(surface, x0 + 1, top + 2, x0 + 1, bottom, look(kFrameLight));
}

void el_tab(const Surface& surface, const Look& look, const Tab& tab, ElAa aa) {
    u8 corners = 0;
    if (tab.first) {
        corners |= kElTopLeft | kElBottomLeft;
    }
    if (tab.last) {
        corners |= kElTopRight | kElBottomRight;
    }
    const ElState state = tab.state == TabState::Current
                              ? ElState::Selected
                          : tab.state == TabState::Pressed ? ElState::Pressed
                                                            : ElState::Normal;
    el_face(surface, look, Rect{tab.box.x0, tab.box.y0, tab.join, tab.box.y1 - 1}, state, aa,
            corners);
}

}

i32 tab_label_top(Skin skin, const Tab& tab, i32 font_height) {
    const i32 height = tab.box.y1 - tab.box.y0 + 1;
    if (skin == Skin::Elementary) {
        return tab.box.y0 + (height - 1 - font_height) / 2;
    }
    return tab.box.y0 + 2 + (height - font_height - 3) / 2 +
           (tab.state == TabState::Current ? 0 : 1);
}

void paint_tab_strip(const Surface& surface, const Look& look, Skin skin, const TabPens& pens,
                     i32 x0, i32 x1, i32 s0) {
    if (skin == Skin::Classic) {
        classic_strip(surface, pens, x0, x1, s0);
    } else if (skin == Skin::Hombre) {
        fill(surface, x0, s0, x1, s0, look(kFrameDark));
    } else if (skin == Skin::OS4) {
        fill(surface, x0, s0, x1, s0, look(kFrameDark));
        fill(surface, x0, s0 + 1, x1, s0 + 1, look(kActiveBar2));
        fill(surface, x0, s0 + 2, x1, s0 + 2, look(kActiveBar5));
    }
}

void paint_tab(const Surface& surface, const Look& look, Skin skin, const TabPens& pens,
               const Tab& tab, ElAa aa) {
    switch (skin) {
    case Skin::Classic:
        classic_tab(surface, pens, tab);
        break;
    case Skin::Hombre:
        hombre_tab(surface, look, tab);
        break;
    case Skin::OS4:
        os4_tab(surface, look, tab);
        break;
    case Skin::Elementary:
        el_tab(surface, look, tab, aa);
        break;
    }
}

}
