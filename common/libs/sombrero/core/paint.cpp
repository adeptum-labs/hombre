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

#include "paint.hpp"

#include "../../chrome/chrome_skins.hpp"

#include <algorithm>

namespace hombre::sombrero {

using chrome::Skin;

namespace {

void fill(const Canvas& c, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    if (x0 <= x1 && y0 <= y1) {
        c.surface.fill(c.surface.ctx, Rect{x0, y0, x1, y1}, pen);
    }
}

bool empty(const Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }

Rect inset(const Rect& r, i32 x, i32 y) { return Rect{r.x0 + x, r.y0 + y, r.x1 - x, r.y1 - y}; }

void bevel(const Canvas& c, const Rect& r, u8 upper, u8 lower) {
    if (empty(r)) {
        return;
    }
    fill(c, r.x0, r.y0, r.x1 - 1, r.y0, upper);
    fill(c, r.x0, r.y0 + 1, r.x0, r.y1, upper);
    fill(c, r.x1, r.y0, r.x1, r.y1, lower);
    fill(c, r.x0 + 1, r.y1, r.x1 - 1, r.y1, lower);
}

void outline(const Canvas& c, const Rect& r, u8 pen) {
    if (!empty(r)) {
        chrome::paint_outline_box(c.surface, r, pen);
    }
}

// The bevel of the classic look, light above unless the frame is sunken.
void classic_frame(const Canvas& c, Frame frame, const Rect& r, bool pressed) {
    const u8 light = c.pens[sysimage::ShinePen];
    const u8 dark = c.pens[sysimage::ShadowPen];
    const auto raised = [&](const Rect& box, bool up) {
        bevel(c, box, up ? light : dark, up ? dark : light);
    };
    switch (frame) {
    case Frame::Thin:
    case Frame::Button:
    case Frame::Knob:
        raised(r, !pressed);
        break;
    case Frame::Display:
        raised(r, pressed);
        break;
    case Frame::Standard:
    case Frame::Container:
        raised(r, !pressed);
        raised(inset(r, 1, 0), !pressed);
        break;
    case Frame::Field:
    case Frame::Drop:
        raised(r, !pressed);
        raised(inset(r, 2, 1), pressed);
        break;
    case Frame::Group:
        raised(r, pressed);
        raised(inset(r, 1, 1), !pressed);
        break;
    default:
        break;
    }
}

void themed_frame(const Canvas& c, Frame frame, const Rect& r, State state) {
    const bool elementary = c.skin == Skin::Elementary;
    switch (frame) {
    case Frame::Button:
    case Frame::Knob:
        if (elementary) {
            chrome::el_face(c.surface, c.look, r,
                            state.disabled  ? chrome::ElState::Disabled
                            : state.pressed ? chrome::ElState::Pressed
                                            : chrome::ElState::Normal,
                            chrome::ElAa{false, 0});
        } else {
            chrome::os4_face(c.surface, c.look, r,
                             state.pressed && !state.disabled ? chrome::Os4State::Pressed
                                                              : chrome::Os4State::Normal);
        }
        break;
    case Frame::Field:
    case Frame::Drop:
        if (elementary) {
            chrome::el_field(c.surface, c.look, r);
        } else {
            chrome::os4_field(c.surface, c.look, r, false, 0);
        }
        break;
    case Frame::Display:
        if (elementary) {
            outline(c, r, c.look(chrome::kInactiveBar4));
        } else {
            chrome::os4_sunken(c.surface, c.look, r, false, 0);
        }
        break;
    case Frame::Group:
        outline(c, r, pen_of(c, Role::Line));
        if (!elementary) {
            outline(c, inset(r, 1, 1), c.look(chrome::kFrameLight));
        }
        break;
    case Frame::Thin:
    case Frame::Standard:
    case Frame::Container:
        if (elementary) {
            outline(c, r, pen_of(c, Role::Line));
        } else {
            const u8 light = c.look(chrome::kFrameLight);
            const u8 dark = c.look(chrome::kTrack);
            bevel(c, r, state.pressed ? dark : light, state.pressed ? light : dark);
        }
        break;
    default:
        break;
    }
}

}

Canvas make_canvas(const chrome::Surface& surface, Skin skin,
                   const u16 (&drawinfo)[sysimage::kPenCount], u8 theme) {
    Canvas c{surface, chrome::Look{surface.depth, theme},
             surface.depth < 5 ? Skin::Classic : skin, {}};
    const u32 most = surface.depth < 8 ? (1u << surface.depth) - 1 : 0xFF;
    for (u32 i = 0; i < sysimage::kPenCount; ++i) {
        c.pens[i] = static_cast<u8>(drawinfo[i] & most);
    }
    return c;
}

bool themed(const Canvas& c) { return c.skin == Skin::OS4 || c.skin == Skin::Elementary; }

u8 pen_of(const Canvas& c, Role role) {
    const bool pictures = themed(c);
    switch (role) {
    case Role::Ground:
        return c.pens[sysimage::BackgroundPen];
    case Role::Text:
    case Role::LabelText:
        return pictures ? c.look(chrome::kFrameDark) : c.pens[sysimage::TextPen];
    case Role::GhostText:
        return pictures ? c.look(chrome::kMenuGhostPen) : c.pens[sysimage::TextPen];
    case Role::SelectedText:
        return pictures ? c.look(chrome::kMenuLitPen) : c.pens[sysimage::FillTextPen];
    case Role::Selected:
        return pictures ? c.look(chrome::kActiveBar4) : c.pens[sysimage::FillPen];
    case Role::Stripe:
        return pictures                 ? c.look(chrome::kInactiveBar2)
               : c.skin == Skin::Hombre ? c.look(chrome::kKnob1)
                                        : c.pens[sysimage::BackgroundPen];
    case Role::Line:
        return pictures ? c.look(chrome::kInactiveBar5) : c.pens[sysimage::ShadowPen];
    case Role::Light:
        return pictures ? c.look(chrome::kFrameLight) : c.pens[sysimage::ShinePen];
    case Role::Dark:
        return pictures ? c.look(chrome::kFrameDark) : c.pens[sysimage::ShadowPen];
    }
    return 0;
}

Edges frame_edges(Frame frame) {
    switch (frame) {
    case Frame::None:
        return {};
    case Frame::Thin:
    case Frame::Display:
    case Frame::Box:
    case Frame::Focus:
        return Edges{1, 1, 1, 1};
    case Frame::Button:
    case Frame::Knob:
    case Frame::Standard:
    case Frame::Container:
        return Edges{2, 1, 2, 1};
    case Frame::Group:
        return Edges{2, 2, 2, 2};
    case Frame::Field:
    case Frame::Drop:
        return Edges{3, 2, 3, 2};
    case Frame::LineAcross:
        return Edges{0, 1, 0, 1};
    case Frame::LineDown:
        return Edges{1, 0, 1, 0};
    }
    return {};
}

Rect inside(const Rect& r, const Edges& e) {
    return Rect{r.x0 + e.left, r.y0 + e.top, r.x1 - e.right, r.y1 - e.bottom};
}

void paint_fill(const Canvas& c, const Rect& r, u8 pen) { fill(c, r.x0, r.y0, r.x1, r.y1, pen); }

void paint_frame(const Canvas& c, Frame frame, const Rect& r, State state, bool filled,
                 i32 given) {
    if (empty(r)) {
        return;
    }
    const bool pressed = state.pressed && !state.disabled;
    const bool pictures = themed(c);
    const bool face = frame == Frame::Button || frame == Frame::Knob;
    const u8 ground = given != kSkinFill ? static_cast<u8>(given)
                      : face && pressed && !pictures ? pen_of(c, Role::Selected)
                                                     : pen_of(c, Role::Ground);
    if (filled) {
        paint_fill(c, r, face && pictures ? pen_of(c, Role::Ground) : ground);
    }
    if (frame == Frame::LineAcross || frame == Frame::LineDown) {
        const bool across = frame == Frame::LineAcross;
        const i32 x = (r.x0 + r.x1) / 2;
        const i32 y = (r.y0 + r.y1) / 2;
        const Rect first = across ? Rect{r.x0, y, r.x1, y} : Rect{x, r.y0, x, r.y1};
        const Rect second = across ? Rect{r.x0, y + 1, r.x1, y + 1} : Rect{x + 1, r.y0, x + 1, r.y1};
        paint_fill(c, first, pen_of(c, pictures ? Role::Line : Role::Dark));
        if (c.skin != Skin::Elementary && second.x1 <= r.x1 && second.y1 <= r.y1) {
            paint_fill(c, second, pen_of(c, Role::Light));
        }
        return;
    }
    if (frame == Frame::Box) {
        outline(c, r, pen_of(c, pictures ? Role::Line : Role::Dark));
        return;
    }
    if (frame == Frame::Focus) {
        const u8 pen = pen_of(c, Role::Dark);
        for (i32 x = r.x0; x <= r.x1; x += 2) {
            fill(c, x, r.y0, x, r.y0, pen);
            fill(c, x, r.y1, x, r.y1, pen);
        }
        for (i32 y = r.y0; y <= r.y1; y += 2) {
            fill(c, r.x0, y, r.x0, y, pen);
            fill(c, r.x1, y, r.x1, y, pen);
        }
        return;
    }
    if (pictures) {
        themed_frame(c, frame, r, state);
        if (filled && given != kSkinFill && face) {
            paint_fill(c, inset(inside(r, frame), 1, 1), ground);
        }
    } else {
        classic_frame(c, frame, r, pressed);
    }
}

i32 text_width(const Canvas& c, const Font& font, const Text& text) {
    return text.length == 0 ? 0
                            : c.surface.text_width(c.surface.ctx, font.id, text.chars, text.length);
}

void paint_text(const Canvas& c, const Font& font, const Rect& box, const Text& text, Align align,
                u8 pen) {
    if (empty(box) || text.length == 0 || height_of(box) < font.height) {
        return;
    }
    const chrome::Surface& s = c.surface;
    const u32 shown = s.text_fit(s.ctx, font.id, text.chars, text.length, width_of(box));
    if (shown == 0) {
        return;
    }
    const i32 rest = width_of(box) - s.text_width(s.ctx, font.id, text.chars, shown);
    const i32 x = box.x0 + (rest <= 0 || align == Align::Start ? 0
                            : align == Align::End              ? rest
                                                               : rest / 2);
    const i32 baseline = box.y0 + (height_of(box) - font.height) / 2 + font.baseline;
    s.text(s.ctx, font.id, x, baseline, pen, text.chars, shown);
    if (text.key >= 0 && static_cast<u32>(text.key) < shown) {
        const u32 before = static_cast<u32>(text.key);
        const i32 from =
            x + (before == 0 ? 0 : s.text_width(s.ctx, font.id, text.chars, before));
        const i32 wide = s.text_width(s.ctx, font.id, text.chars + before, 1);
        fill(c, from, baseline + 2, from + wide - 2, baseline + 2, pen);
    }
}

u8 text_pen(const Canvas& c, State state) {
    if (state.disabled) {
        return pen_of(c, Role::GhostText);
    }
    return state.pressed && !themed(c) ? pen_of(c, Role::SelectedText) : pen_of(c, Role::Text);
}

void paint_ghost(const Canvas& c, const Rect& r) {
    const u8 pen = pen_of(c, Role::GhostText);
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const i32 first = (y & 1) == 0 ? 1 : 3;
        for (i32 x = r.x0 + ((first - r.x0) & 3); x <= r.x1; x += 4) {
            fill(c, x, y, x, y, pen);
        }
    }
}

void paint_tick(const Canvas& c, const Rect& r, u8 pen) {
    const i32 w = width_of(r);
    const i32 h = height_of(r);
    if (w < 5 || h < 3) {
        return;
    }
    // A short stroke down to the foot and a long one up from it, two
    // pixels wide in every row they cross.
    const i32 size = std::min(h, w * 2 / 3);
    const i32 wide = size * 3 / 2;
    const i32 left = r.x0 + (w - wide) / 2;
    const i32 top = r.y0 + (h - size) / 2;
    const i32 foot = left + wide / 3;
    for (i32 row = 0; row < size; ++row) {
        const i32 up = size - 1 - row;
        const i32 y = top + row;
        const i32 right = foot + up;
        fill(c, right, y, std::min(right + 1, r.x1), y, pen);
        if (up <= wide / 3) {
            const i32 x = foot - up;
            fill(c, std::max(x, r.x0), y, x + 1, y, pen);
        }
    }
}

void paint_cross(const Canvas& c, const Rect& r, u8 pen) {
    const i32 size = std::min(width_of(r) - 1, height_of(r));
    const i32 left = r.x0 + (width_of(r) - size - 1) / 2;
    const i32 top = r.y0 + (height_of(r) - size) / 2;
    for (i32 i = 0; i < size; ++i) {
        fill(c, left + i, top + i, left + i + 1, top + i, pen);
        fill(c, left + size - 1 - i, top + i, left + size - i, top + i, pen);
    }
}

void paint_arrow(const Canvas& c, const Rect& r, chrome::Arrow arrow, u8 pen) {
    if (!empty(r)) {
        chrome::paint_arrow_triangle(c.surface, r, arrow, pen);
    }
}

void paint_arrow_button(const Canvas& c, const Rect& r, chrome::Arrow arrow, State state) {
    paint_frame(c, Frame::Button, r, state);
    paint_arrow(c, r, arrow, text_pen(c, state));
    if (state.disabled && !themed(c)) {
        paint_ghost(c, inside(r, Frame::Button));
    }
}

void paint_check(const Canvas& c, const Rect& r, State state) {
    if (empty(r)) {
        return;
    }
    const bool elementary = c.skin == Skin::Elementary;
    if (elementary) {
        const u8 face = state.disabled  ? chrome::kInactiveBar2
                        : state.pressed ? chrome::kActiveBar4
                                        : chrome::kInactiveBar0;
        const u8 border = state.pressed && !state.disabled ? chrome::kActiveBar6 : chrome::kTrack;
        chrome::el_box(c.surface, c.look, r, border, true, chrome::ElFace{face, face, 0},
                       chrome::ElAa{false, 0}, chrome::kElAllCorners);
    } else {
        paint_frame(c, Frame::Button, r, State{});
    }
    if (state.pressed) {
        paint_tick(c, inset(r, 4, 2),
                   state.disabled ? pen_of(c, Role::GhostText)
                                  : pen_of(c, elementary ? Role::SelectedText : Role::Text));
    }
    if (state.disabled && !themed(c)) {
        paint_ghost(c, inside(r, Frame::Button));
    }
}

void paint_radio(const Canvas& c, const Rect& r, State state) {
    if (empty(r)) {
        return;
    }
    if (c.skin == Skin::OS4) {
        chrome::os4_radio(c.surface, c.look, r, state.pressed);
        if (state.disabled) {
            paint_ghost(c, r);
        }
        return;
    }
    const i32 h = height_of(r);
    const bool pictures = themed(c);
    const u8 light = pictures ? c.look(chrome::kTrack)
                              : c.pens[state.pressed ? sysimage::ShadowPen : sysimage::ShinePen];
    const u8 dark = pictures ? light
                             : c.pens[state.pressed ? sysimage::ShinePen : sysimage::ShadowPen];
    const auto round = [h](i32 row, i32 rows) {
        const i32 end = std::min(row, rows - 1 - row);
        const i32 most = std::max(1, h / 4);
        return end < most ? most - end : 0;
    };
    for (i32 row = 0; row < h; ++row) {
        const i32 in = round(row, h);
        const i32 y = r.y0 + row;
        if (row == 0 || row == h - 1) {
            fill(c, r.x0 + in, y, r.x1 - in, y, row == 0 ? light : dark);
            continue;
        }
        const i32 edge = std::max(1, round(row - 1, h) - in);
        fill(c, r.x0 + in + 1, y, r.x1 - in - 1, y,
             pictures ? c.look(chrome::kInactiveBar0) : pen_of(c, Role::Ground));
        fill(c, r.x0 + in, y, r.x0 + in + edge, y, light);
        fill(c, r.x1 - in - edge, y, r.x1 - in, y, dark);
    }
    if (state.pressed) {
        const Rect dot = inset(r, std::max(4, width_of(r) / 4), std::max(2, h / 4));
        for (i32 y = dot.y0; y <= dot.y1; ++y) {
            const i32 in = height_of(dot) > 2 && (y == dot.y0 || y == dot.y1) ? 1 : 0;
            fill(c, dot.x0 + in, y, dot.x1 - in, y, pen_of(c, Role::Selected));
        }
    }
    if (state.disabled) {
        paint_ghost(c, r);
    }
}

void paint_gauge(const Canvas& c, const Rect& r, u32 level, u32 total, bool upright) {
    paint_frame(c, Frame::Display, r);
    Rect room = inset(inside(r, Frame::Display), 1, 1);
    if (empty(room) || total == 0 || level == 0) {
        return;
    }
    const i32 most = upright ? height_of(room) : width_of(room);
    const i32 long_by =
        static_cast<i32>(static_cast<u64>(std::min(level, total)) * static_cast<u64>(most) / total);
    if (upright) {
        room.y0 = room.y1 - long_by + 1;
    } else {
        room.x1 = room.x0 + long_by - 1;
    }
    paint_fill(c, room, pen_of(c, Role::Selected));
}

void paint_row(const Canvas& c, const Rect& r, bool chosen, bool striped) {
    paint_fill(c, r, pen_of(c, chosen ? Role::Selected : striped ? Role::Stripe : Role::Ground));
}

u8 row_text_pen(const Canvas& c, bool chosen, bool disabled) {
    return pen_of(c, chosen ? Role::SelectedText : disabled ? Role::GhostText : Role::Text);
}

u32 strip_key(const u8* from, u32 length, u8 underscore, u8* to, i32& key) {
    key = -1;
    u32 out = 0;
    for (u32 i = 0; i < length; ++i) {
        if (underscore != 0 && from[i] == underscore && key < 0 && i + 1 < length) {
            key = static_cast<i32>(out);
            continue;
        }
        to[out++] = from[i];
    }
    return out;
}

}
