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

#include "chrome_paint.hpp"

#include "../chrome_palette.hpp"
#include "chrome_skins.hpp"
#include "nine_slice.hpp"

// The pictures build on the NineSlice declared above.
#include "chrome_themes.hpp"

namespace hombre::chrome {

static_assert(kThemePictureCount == kThemeCount, "a picture set for every theme");

const ThemePictures& pictures(const Look& look) {
    const u32 id = look.theme == kCurrentTheme ? static_cast<u32>(theme()) : look.theme;
    return kThemePictures[id < kThemePictureCount ? id : 0];
}

i32 rounded_inset(i32 d, i32 radius) {
    if (radius >= 2) {
        if (d == 0) {
            return 2;
        }
        if (d == 1) {
            return 1;
        }
        return 0;
    }
    if (radius == 1 && d == 0) {
        return 1;
    }
    return 0;
}

namespace {

constexpr i32 kBarButtonRadius = 2;

void fill(const Surface& surface, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    surface.fill(surface.ctx, Rect{x0, y0, x1, y1}, pen);
}

// The size gadget, as on 3.1: a corner pointing to the bottom right with a
// small light box inside it.
void draw_size_gadget(const Surface& surface, const Look& look, i32 width, i32 height,
                      u8 edge, const NineSlice& glyph) {
    if (width < static_cast<i32>(kSizeBorderRight) ||
        height < static_cast<i32>(kSizeBorderBottom)) {
        return;
    }
    // The glyph sits in the middle of the corner the two borders share.
    const i32 right = width - 1 - (static_cast<i32>(kSizeBorderRight) - 7) / 2;
    const i32 bottom = height - 1 - (static_cast<i32>(kSizeBorderBottom) - 7) / 2;
    paint_nine_slice(surface, glyph, Rect{right - 6, bottom - 6, right, bottom}, look,
                     edge);
}

// True when a window clears its top corners and compose cuts them off.
bool window_rounded(const WindowChrome& w, Skin skin) {
    // The Elementary corners cut five pixels in from each side of the top
    // row, which a window narrower than eleven has no room for.
    const i32 min_width = skin == Skin::Elementary ? 11 : 7;
    return has_rounded_corners(skin) &&
           (w.flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0 &&
           w.width >= min_width && w.height >= 4;
}

void draw_rounded_outline(const Surface& surface, const Rect& box, i32 radius, u8 pen) {
    for (i32 y = box.y0; y <= box.y1; ++y) {
        const i32 dy = min_i32(y - box.y0, box.y1 - y);
        const i32 ins = rounded_inset(dy, radius);
        const i32 lx = box.x0 + ins;
        const i32 rx = box.x1 - ins;
        if (dy == 0) {
            if (lx <= rx) {
                fill(surface, lx, y, rx, y, pen);
            }
        } else {
            const i32 prev_ins = rounded_inset(dy - 1, radius);
            const i32 inner_lx = box.x0 + prev_ins - 1;
            const i32 inner_rx = box.x1 - prev_ins + 1;
            const i32 left_end = max_i32(lx, inner_lx);
            const i32 right_start = min_i32(rx, inner_rx);
            fill(surface, lx, y, left_end, y, pen);
            fill(surface, right_start, y, rx, y, pen);
        }
    }
}

// The body of a title-bar button, in the look of the sliders' knobs:
// rounded, outlined and shaded from top to bottom. Held down, it takes the
// shading of a held knob.
void draw_bar_button_body(const Surface& surface, const Look& look, const Rect& box,
                          bool pressed) {
    paint_nine_slice(surface,
                     pressed ? pictures(look).hombre.button_body_pressed
                             : pictures(look).hombre.button_body,
                     Rect{box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1}, look, 0);
    draw_rounded_outline(surface, box, kBarButtonRadius, look(kFrameDark));
}

// The close button: as on 3.1, a small light square outlined in the dark
// pen in the middle of the body. Held down, the two swap.
void draw_close_button(const Surface& surface, const Look& look, const Metrics& metrics,
                       bool active, bool pressed) {
    const Rect box = close_button_box(metrics);
    draw_bar_button_body(surface, look, box, pressed);
    u8 line = static_cast<u8>(active ? kFrameDark : kTitleInactive);
    u8 face = kFrameLight;
    if (pressed) {
        const u8 swap = line;
        line = face;
        face = swap;
    }
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const u8 pens[kCallerPens] = {line, face, 0, 0};
    paint_nine_slice(surface, pictures(look).hombre.close_glyph,
                     Rect{cx - 3, cy - 2, cx + 3, cy + 2}, look, pens);
}

// The zoom button: a large sheet with a small light one in its top left
// corner.
void draw_zoom_button(const Surface& surface, const Look& look, const Rect& box, bool active,
                      bool pressed) {
    draw_bar_button_body(surface, look, box, pressed);
    const u8 line =
        static_cast<u8>(pressed ? kFrameLight : (active ? kFrameDark : kTitleInactive));
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const HombrePictures& hombre = pictures(look).hombre;
    paint_nine_slice(surface, pressed ? hombre.zoom_pressed : hombre.zoom_normal,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look, line);
}

void draw_knob(const Surface& surface, const Look& look, const Rect& knob, u16 pflags,
               u16 gflags) {
    const i32 kw = knob.x1 - knob.x0 + 1;
    const i32 kh = knob.y1 - knob.y0 + 1;
    if (kw <= 0 || kh <= 0) {
        return;
    }
    const i32 max_rx = (kw - 1) / 2;
    const i32 max_ry = (kh - 1) / 2;
    const i32 radius = min_i32(2, min_i32(max_rx, max_ry));

    const bool horiz_only = (pflags & ndk::FREEHORIZ) != 0 && (pflags & ndk::FREEVERT) == 0;
    const bool selected = (gflags & ndk::GFLG_SELECTED) != 0;

    const u8 grad_base = selected ? kActiveBar2 : kKnob0;
    const i32 grad_steps = selected ? 4 : 3;

    if (horiz_only) {
        const i32 inner_w = kw - 2;
        if (inner_w > 0) {
            for (i32 x = knob.x0 + 1; x <= knob.x1 - 1; ++x) {
                const i32 dx = min_i32(x - knob.x0, knob.x1 - x);
                const i32 ins = max_i32(1, rounded_inset(dx, radius));
                const i32 y0 = knob.y0 + ins;
                const i32 y1 = knob.y1 - ins;
                if (y0 <= y1) {
                    const i32 step = ((x - (knob.x0 + 1)) * grad_steps) / inner_w;
                    fill(surface, x, y0, x, y1, look(static_cast<u8>(grad_base + step)));
                }
            }
        }
    } else {
        const i32 inner_h = kh - 2;
        if (inner_h > 0) {
            for (i32 y = knob.y0 + 1; y <= knob.y1 - 1; ++y) {
                const i32 dy = min_i32(y - knob.y0, knob.y1 - y);
                const i32 ins = max_i32(1, rounded_inset(dy, radius));
                const i32 x0 = knob.x0 + ins;
                const i32 x1 = knob.x1 - ins;
                if (x0 <= x1) {
                    const i32 step = ((y - (knob.y0 + 1)) * grad_steps) / inner_h;
                    fill(surface, x0, y, x1, y, look(static_cast<u8>(grad_base + step)));
                }
            }
        }
    }

    draw_rounded_outline(surface, knob, radius, look(kFrameDark));

    const i32 cx = (knob.x0 + knob.x1) / 2;
    const i32 cy = (knob.y0 + knob.y1) / 2;
    if (!horiz_only && kh >= 12) {
        i32 gx0 = knob.x0 + 2 <= knob.x1 - 2 ? knob.x0 + 2 : knob.x0 + 1;
        i32 gx1 = knob.x0 + 2 <= knob.x1 - 2 ? knob.x1 - 2 : knob.x1 - 1;
        if (gx1 - gx0 + 1 > 5) {
            gx0 = cx - 2;
            gx1 = cx + 2;
        }
        if (gx0 <= gx1) {
            paint_nine_slice(surface, pictures(look).hombre.grip_horizontal,
                             Rect{gx0, cy - 2, gx1, cy + 2}, look, 0);
        }
    } else if (horiz_only && kw >= 12) {
        i32 gy0 = knob.y0 + 2 <= knob.y1 - 2 ? knob.y0 + 2 : knob.y0 + 1;
        i32 gy1 = knob.y0 + 2 <= knob.y1 - 2 ? knob.y1 - 2 : knob.y1 - 1;
        if (gy1 - gy0 + 1 > 5) {
            gy0 = cy - 2;
            gy1 = cy + 2;
        }
        if (gy0 <= gy1) {
            paint_nine_slice(surface, pictures(look).hombre.grip_vertical,
                             Rect{cx - 2, gy0, cx + 2, gy1}, look, 0);
        }
    }
}

u8 modern_bar_pen(const Look& look, u32 row, u32 rows, bool active) {
    if (rows == 0) {
        return active ? kActiveBar0 : kInactiveBar0;
    }
    const HombrePictures& hombre = pictures(look).hombre;
    const NineSlice& slice = active ? hombre.bar_active : hombre.bar_inactive;
    return chrome_pen_of_role(slice.pixels[(row * slice.height) / rows]);
}

void draw_modern_bar(const Surface& surface, const Look& look, const WindowChrome& w,
                     const Title& title) {
    const i32 left = 1;
    const i32 right = w.width - 2;
    const Metrics& metrics = w.metrics;
    const i32 line = metrics.bar_height();

    const bool rounded =
        (w.flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0 && w.width >= 7;
    if (rounded) {
        fill(surface, 2, 1, 2, 1, look(kFrameDark));
        fill(surface, w.width - 3, 1, w.width - 3, 1, look(kFrameDark));
        fill(surface, 1, 2, 1, 2, look(kFrameDark));
        fill(surface, w.width - 2, 2, w.width - 2, 2, look(kFrameDark));

        fill(surface, 3, 1, w.width - 4, 1, look(kFrameLight));
    } else {
        fill(surface, left, 1, right, 1, look(kFrameLight));
    }

    const u32 rows = static_cast<u32>(line - 2);
    for (i32 y = 2; y < line; ++y) {
        const i32 row_left = (rounded && y == 2) ? 2 : left;
        const i32 row_right = (rounded && y == 2) ? w.width - 3 : right;
        fill(surface, row_left, y, row_right, y,
             look(modern_bar_pen(look, static_cast<u32>(y - 2), rows, w.active)));
    }
    fill(surface, left, line, right, line, look(kFrameDark));

    if ((w.flags & ndk::WFLG_CLOSEGADGET) != 0) {
        draw_close_button(surface, look, metrics, w.active, w.pressed == BarButton::Close);
    }
    if ((w.flags & ndk::WFLG_HASZOOM) != 0) {
        draw_zoom_button(surface, look, zoom_button_box(w.width, w.flags, metrics), w.active,
                         w.pressed == BarButton::Zoom);
    }
    if ((w.flags & ndk::WFLG_DEPTHGADGET) != 0) {
        draw_depth_button(surface, look, w.width, metrics, w.active,
                          w.pressed == BarButton::Depth);
    }
    paint_bar_title(surface, w, title, look(w.active ? kTitleActive : kTitleInactive));
}

// The frame of a window as the modern look has it: the outline, the bar
// and the borders, and the size gadget.
void draw_modern_frame(const Surface& surface, const Look& look, const WindowChrome& w,
                       const Title& title, bool rounded) {
    const i32 right = w.width - 1;
    const i32 bottom = w.height - 1;

    if (rounded) {
        fill(surface, 3, 0, right - 3, 0, look(kFrameDark));
        fill(surface, 0, bottom, right, bottom, look(kFrameDark));
        fill(surface, 0, 3, 0, bottom, look(kFrameDark));
        fill(surface, right, 3, right, bottom, look(kFrameDark));
        fill(surface, 2, 1, 2, 1, look(kFrameDark));
        fill(surface, right - 2, 1, right - 2, 1, look(kFrameDark));
        fill(surface, 1, 2, 1, 2, look(kFrameDark));
        fill(surface, right - 1, 2, right - 1, 2, look(kFrameDark));
    } else {
        paint_outline_box(surface, Rect{0, 0, right, bottom}, look(kFrameDark));
    }

    if ((w.flags & ndk::WFLG_BORDERLESS) == 0) {
        draw_modern_bar(surface, look, w, title);

        // The rows a taller top border adds between the bar and the body.
        const i32 strip_top = w.metrics.bar_height() + 1;
        const i32 strip_bottom = min_i32(static_cast<i32>(w.border_top) - 1, bottom - 1);
        if (strip_top <= strip_bottom) {
            fill(surface, 1, strip_top, 1, strip_bottom, look(kFrameLight));
            fill(surface, 2, strip_top, right - 1, strip_bottom, look(kInactiveBar5));
        }

        const i32 body_top = static_cast<i32>(w.border_top);
        const i32 body_bottom = bottom - 1;
        if (body_top <= body_bottom && w.width >= 3) {
            fill(surface, 1, body_top, 1, body_bottom, look(kFrameLight));

            if (w.border_left > 2) {
                const i32 lx1 = min_i32(static_cast<i32>(w.border_left) - 1, right - 1);
                if (2 <= lx1) {
                    fill(surface, 2, body_top, lx1, body_bottom, look(kInactiveBar5));
                }
            }
            if (w.border_right >= 2) {
                const i32 rx0 = max_i32(w.width - static_cast<i32>(w.border_right), 2);
                if (rx0 <= right - 1) {
                    fill(surface, rx0, body_top, right - 1, body_bottom, look(kInactiveBar5));
                }
            }
            if (w.border_bottom >= 2) {
                const i32 by0 = max_i32(w.height - static_cast<i32>(w.border_bottom), body_top);
                if (by0 <= body_bottom && 2 <= right - 1) {
                    fill(surface, 2, by0, right - 1, body_bottom, look(kInactiveBar5));
                }
            }
        }

        if ((w.flags & ndk::WFLG_SIZEGADGET) != 0) {
            draw_size_gadget(surface, look, w.width, w.height, kFrameDark,
                             pictures(look).hombre.size_gadget);
        }
    }
}

}

// The depth button: two overlapping sheets, the light one in front of the
// shaded one.
void paint_modern_bar_button(const Surface& surface, const Look& look, const Rect& box,
                             bool pressed) {
    draw_bar_button_body(surface, look, box, pressed);
}

void draw_depth_button(const Surface& surface, const Look& look, i32 width,
                       const Metrics& metrics, bool active, bool pressed) {
    const Rect box = depth_button_box(width, metrics);
    draw_bar_button_body(surface, look, box, pressed);
    const u8 line =
        static_cast<u8>(pressed ? kFrameLight : (active ? kFrameDark : kTitleInactive));
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const HombrePictures& hombre = pictures(look).hombre;
    paint_nine_slice(surface, pressed ? hombre.depth_pressed : hombre.depth_normal,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look, line);
}

void paint_outline_box(const Surface& surface, const Rect& box, u8 pen) {
    fill(surface, box.x0, box.y0, box.x1, box.y0, pen);
    fill(surface, box.x0, box.y1, box.x1, box.y1, pen);
    fill(surface, box.x0, box.y0, box.x0, box.y1, pen);
    fill(surface, box.x1, box.y0, box.x1, box.y1, pen);
}

void paint_title(const Surface& surface, const Title& title, i32 x, i32 x1, u8 pen,
                 const Metrics& metrics) {
    const i32 room = x1 - x + 1;
    if (title.chars == nullptr || room <= 0) {
        return;
    }
    const u32 length =
        surface.text_fit(surface.ctx, metrics.font, title.chars, title.length, room);
    if (length != 0) {
        surface.text(surface.ctx, metrics.font, x, metrics.title_baseline(), pen, title.chars,
                     length);
    }
}

BoxPens requester_pens(u32 depth, const DrawInfoPens& drawinfo) {
    const Skin skin = skin_for_depth(depth);
    if (skin == Skin::Hombre) {
        return BoxPens{physical_pen(kFrameLight, depth), physical_pen(kFrameDark, depth),
                       physical_pen(kInactiveBar0, depth), physical_pen(kFrameDark, depth)};
    }
    if (skin == Skin::OS4 || skin == Skin::Elementary) {
        return BoxPens{physical_pen(kFrameLight, depth), physical_pen(kFrameDark, depth),
                       physical_pen(kInactiveBar2, depth), physical_pen(kFrameDark, depth)};
    }
    const u16* pens = drawinfo.pen;
    return BoxPens{static_cast<u8>(pens[sysimage::ShinePen]),
                   static_cast<u8>(pens[sysimage::ShadowPen]),
                   static_cast<u8>(pens[sysimage::BackgroundPen]),
                   static_cast<u8>(pens[sysimage::TextPen])};
}

void paint_requester_field(const Surface& surface, u32 depth, const DrawInfoPens& drawinfo,
                           const Rect& box) {
    const Skin skin = skin_for_depth(depth);
    if (skin == Skin::Hombre || skin == Skin::Classic) {
        paint_box(surface, box, requester_pens(depth, drawinfo), true);
        return;
    }
    const Look look{depth};
    if (skin == Skin::OS4) {
        os4_field(surface, look, box, true, kInactiveBar0);
    } else {
        el_box(surface, look, box, kInactiveBar5, true,
               ElFace{kInactiveBar0, kInactiveBar0, 0}, ElAa{false, 0}, kElAllCorners);
    }
}

void paint_requester_button(const Surface& surface, u32 depth, const DrawInfoPens& drawinfo,
                            const Rect& box, bool pressed) {
    const Skin skin = skin_for_depth(depth);
    if (skin == Skin::Hombre || skin == Skin::Classic) {
        paint_box(surface, box, requester_pens(depth, drawinfo), pressed);
        return;
    }
    const Look look{depth};
    if (skin == Skin::OS4) {
        os4_face(surface, look, box, pressed ? Os4State::Pressed : Os4State::Normal);
    } else {
        el_face(surface, look, box, pressed ? ElState::Pressed : ElState::Normal,
                ElAa{false, 0});
    }
}

// A bevel of two pixels around the paper: the top and left edges in the
// light pen and the bottom and right in the dark, or the other way round
// for a recessed box.
void paint_box(const Surface& surface, const Rect& box, const BoxPens& pens, bool recessed) {
    if (box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    fill(surface, box.x0, box.y0, box.x1, box.y1, pens.paper);
    const u8 top = recessed ? pens.dark : pens.light;
    const u8 bottom = recessed ? pens.light : pens.dark;
    for (i32 inset = 0; inset < 2; ++inset) {
        const i32 x0 = box.x0 + inset;
        const i32 y0 = box.y0 + inset;
        const i32 x1 = box.x1 - inset;
        const i32 y1 = box.y1 - inset;
        if (x0 > x1 || y0 > y1) {
            break;
        }
        fill(surface, x0, y0, x1, y0, top);
        fill(surface, x0, y0, x0, y1, top);
        fill(surface, x0, y1, x1, y1, bottom);
        fill(surface, x1, y0, x1, y1, bottom);
    }
}

void paint_label(const Surface& surface, const Rect& box, const u8* chars, u32 length, u8 pen,
                 const Metrics& style) {
    const i32 width = box.x1 - box.x0 + 1;
    const i32 height = box.y1 - box.y0 + 1;
    const i32 room = width - 4;
    if (height < style.font_height) {
        return;
    }
    const u32 shown = surface.text_fit(surface.ctx, style.font, chars, length, room);
    const i32 span = surface.text_width(surface.ctx, style.font, chars, shown);
    const i32 x = box.x0 + (width - span) / 2;
    const i32 baseline = box.y0 + (height - style.font_height) / 2 + style.font_baseline;
    if (shown != 0) {
        surface.text(surface.ctx, style.font, x, baseline, pen, chars, shown);
    }
}

// The title between the bar buttons, or the frame where a button is missing.
void paint_bar_title(const Surface& surface, const WindowChrome& w, const Title& title,
                     u8 pen) {
    paint_title(surface, title, title_left(w.flags, w.metrics),
                min_i32(title_right(w.width, w.flags, w.metrics), w.title_end), pen, w.metrics);
}

void paint_window_clear(const Surface& surface, const WindowChrome& w, const Rect* keep,
                        Skin skin) {
    const i32 right = w.width - 1;
    const i32 bottom = w.height - 1;
    if (keep != nullptr && keep->x0 <= keep->x1 && keep->y0 <= keep->y1) {
        // Only clear areas outside the preserved interior; borders are redrawn below.
        if (keep->x1 < right) {
            fill(surface, keep->x1 + 1, 0, right, bottom, 0);
        }
        if (keep->y1 < bottom) {
            fill(surface, 0, keep->y1 + 1, right, bottom, 0);
        }
        if (window_rounded(w, skin)) {
            const u8* insets = corner_insets(skin);
            const u32 rows = corner_inset_rows(skin);
            for (u32 row = 0; row < rows && static_cast<i32>(row) <= bottom; ++row) {
                const i32 in = insets[row];
                fill(surface, 0, static_cast<i32>(row), in - 1, static_cast<i32>(row), 0);
                fill(surface, right - in + 1, static_cast<i32>(row), right,
                     static_cast<i32>(row), 0);
            }
        }
    } else {
        fill(surface, 0, 0, right, bottom, 0);
    }
}

void paint_window_interior(const Surface& surface, const WindowChrome& w, const Rect* keep) {
    const i32 ix0 = static_cast<i32>(w.border_left);
    const i32 iy0 = static_cast<i32>(w.border_top);
    const i32 ix1 = w.width - static_cast<i32>(w.border_right) - 1;
    const i32 iy1 = w.height - static_cast<i32>(w.border_bottom) - 1;
    if (keep == nullptr && ix0 <= ix1 && iy0 <= iy1) {
        fill(surface, ix0, iy0, ix1, iy1, 0);
    }
}

void paint_modern_bar(const Surface& surface, const WindowChrome& w, const Title& title) {
    draw_modern_bar(surface, Look{surface.depth, w.theme}, w, title);
}

void paint_modern_window(const Surface& surface, const WindowChrome& w, const Title& title,
                         const Rect* keep) {
    if (w.width <= 0 || w.height <= 0) {
        return;
    }
    const bool rounded = window_rounded(w, Skin::Hombre);
    paint_window_clear(surface, w, keep, Skin::Hombre);
    draw_modern_frame(surface, Look{surface.depth, w.theme}, w, title, rounded);
    paint_window_interior(surface, w, keep);
}

void paint_modern_prop(const Surface& surface, const PropChrome& g) {
    if (g.box.x1 < g.box.x0 || g.box.y1 < g.box.y0) {
        return;
    }
    const Look look{surface.depth, g.theme};
    const bool borderless = (g.pflags & ndk::PROPBORDERLESS) != 0;

    fill(surface, g.box.x0, g.box.y0, g.box.x1, g.box.y1, look(kTrack));
    if (!borderless) {
        fill(surface, g.box.x0, g.box.y0, g.box.x1, g.box.y0, look(kFrameDark));
        fill(surface, g.box.x0, g.box.y0, g.box.x0, g.box.y1, look(kFrameDark));
    }

    if (g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1) {
        draw_knob(surface, look, g.knob, g.pflags, g.gflags);
    }
}

namespace {

void os4_close_button(const Surface& surface, const Look& look, const Metrics& metrics,
                      bool active, bool pressed) {
    const Rect box = close_button_box(metrics);
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    os4_sheet(surface, look, Rect{cx - 3, cy - 3, cx + 3, cy + 3},
              active ? kFrameDark : kTitleInactive, pressed);
}

void os4_depth_button(const Surface& surface, const Look& look, i32 width,
                      const Metrics& metrics, bool active, bool pressed) {
    const Rect box = depth_button_box(width, metrics);
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    paint_nine_slice(surface,
                     pressed ? pictures(look).os4.depth_pressed : pictures(look).os4.depth_normal,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look,
                     active ? kFrameDark : kTitleInactive);
}

void os4_zoom_button(const Surface& surface, const Look& look, const Rect& box, bool active,
                     bool pressed) {
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const Os4Pictures& os4 = pictures(look).os4;
    paint_nine_slice(surface, pressed ? os4.zoom_pressed : os4.zoom_normal,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look,
                     active ? kFrameDark : kTitleInactive);
}

void el_depth_button(const Surface& surface, const Look& look, i32 width,
                     const Metrics& metrics, bool active, bool pressed) {
    const Rect box = depth_button_box(width, metrics);
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const u8 line =
        static_cast<u8>(pressed ? kActiveBar4 : (active ? kFrameDark : kKnob2));
    paint_nine_slice(surface, pictures(look).elementary.depth_button,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look, line);
}

void el_zoom_button(const Surface& surface, const Look& look, const Rect& box, bool active,
                    bool pressed) {
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    const u8 line =
        static_cast<u8>(pressed ? kActiveBar4 : (active ? kFrameDark : kKnob2));
    paint_nine_slice(surface, pictures(look).elementary.zoom_button,
                     Rect{cx - 3, cy - 3, cx + 3, cy + 3}, look, line);
}

void el_close_button(const Surface& surface, const Look& look, const Metrics& metrics,
                     bool active, bool pressed) {
    const Rect box = close_button_box(metrics);
    const i32 height = box.y1 - box.y0 + 1;
    if (height < 11) {
        draw_close_button(surface, look, metrics, active, pressed);
        return;
    }
    const i32 width = box.x1 - box.x0 + 1;
    paint_circle11(surface, look, box.x0 + (width - 11) / 2, box.y0 + (height - 11) / 2,
                   kTrack, pressed ? kInactiveBar5 : kInactiveBar0, ElAa{false, 0});
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    paint_xmark(surface, look, cx - 2, cy - 2, active ? kFrameDark : kKnob2);
}

// Everything of an OS4 window but the clear and the interior: the outline,
// the bar, its line, the borders, their inner edges, the size gadget and
// the bar buttons.
void paint_os4_frame(const Surface& surface, const Look& look, const WindowChrome& w,
                    const Title& title) {
    const i32 right = w.width - 1;
    const i32 bottom = w.height - 1;
    const Metrics& metrics = w.metrics;
    const i32 line = metrics.bar_height();
    paint_outline_box(surface, Rect{0, 0, right, bottom}, look(kFrameDark));
    if ((w.flags & ndk::WFLG_BORDERLESS) != 0) {
        return;
    }
    os4_bar(surface, look, Rect{1, 1, right - 1, line - 1}, w.active);
    fill(surface, 1, line, right - 1, line, look(kFrameDark));

    const i32 body_top = static_cast<i32>(w.border_top);
    const i32 body_bottom = bottom - 1;
    const u8 left_pen = look(w.active ? kActiveBar3 : kInactiveBar1);
    const u8 border_pen = look(w.active ? kActiveBar4 : kInactiveBar4);
    const u8 edge = look(w.active ? kActiveBar7 : kTrack);
    const i32 bl = static_cast<i32>(w.border_left);
    const i32 br = static_cast<i32>(w.border_right);
    // The rows a taller top border adds between the bar and the body.
    const i32 strip_top = line + 1;
    const i32 strip_bottom = min_i32(body_top - 1, bottom - 1);
    if (strip_top <= strip_bottom) {
        fill(surface, 1, strip_top, 1, strip_bottom, left_pen);
        fill(surface, 2, strip_top, right - 1, strip_bottom, border_pen);
        // The inner area's top edge lies on the strip's last row.
        fill(surface, max_i32(bl - 1, 2), strip_bottom,
             min_i32(w.width - br, right - 1), strip_bottom, edge);
    }
    if (body_top <= body_bottom && w.width >= 3) {
        fill(surface, 1, body_top, 1, body_bottom, left_pen);
        const i32 bb = static_cast<i32>(w.border_bottom);
        if (bl > 2) {
            const i32 lx1 = min_i32(bl - 1, right - 1);
            if (2 <= lx1) {
                fill(surface, 2, body_top, lx1, body_bottom, border_pen);
            }
        }
        if (br >= 2) {
            const i32 rx0 = max_i32(w.width - br, 2);
            if (rx0 <= right - 1) {
                fill(surface, rx0, body_top, right - 1, body_bottom, border_pen);
            }
        }
        if (bb >= 2) {
            const i32 by0 = max_i32(w.height - bb, body_top);
            if (by0 <= body_bottom && 2 <= right - 1) {
                fill(surface, 2, by0, right - 1, body_bottom, border_pen);
            }
        }
        // The bottom border's first row is h - bb, the last inner row the
        // one above it.
        const i32 inner_bottom = w.height - bb;
        if (bl >= 4) {
            fill(surface, bl - 1, body_top, bl - 1, inner_bottom - 1, edge);
        }
        if (br >= 4) {
            fill(surface, w.width - br, body_top, w.width - br, inner_bottom - 1, edge);
        }
        if (bb >= 4) {
            fill(surface, bl, inner_bottom, w.width - br - 1, inner_bottom, edge);
        }
        if (br >= 4 && bb >= 4) {
            fill(surface, w.width - br, inner_bottom, w.width - br, inner_bottom, edge);
        }
    }
    if ((w.flags & ndk::WFLG_SIZEGADGET) != 0) {
        os4_size(surface, look, Rect{0, 0, right, bottom});
    }
    if ((w.flags & ndk::WFLG_CLOSEGADGET) != 0) {
        os4_close_button(surface, look, metrics, w.active, w.pressed == BarButton::Close);
    }
    if ((w.flags & ndk::WFLG_HASZOOM) != 0) {
        os4_zoom_button(surface, look, zoom_button_box(w.width, w.flags, metrics), w.active,
                        w.pressed == BarButton::Zoom);
    }
    if ((w.flags & ndk::WFLG_DEPTHGADGET) != 0) {
        os4_depth_button(surface, look, w.width, metrics, w.active,
                         w.pressed == BarButton::Depth);
    }
    paint_bar_title(surface, w, title, look(w.active ? kTitleActive : kTitleInactive));
}

constexpr u8 kElTopInsets[5] = {5, 3, 2, 1, 1};

// The first column of row's own pen, after the corner outline.
i32 el_own_start(i32 row) {
    if (row >= 5) {
        return 1;
    }
    const i32 prev = row > 0 ? kElTopInsets[row - 1] : kElTopInsets[0];
    return max_i32(kElTopInsets[row], prev - 1) + 1;
}

u8 el_bar_pen(const Look& look, u32 row, u32 rows, bool active) {
    if (rows == 0) {
        return active ? kActiveBar0 : kInactiveBar2;
    }
    const ElementaryPictures& elementary = pictures(look).elementary;
    const NineSlice& slice = active ? elementary.bar_active : elementary.bar_inactive;
    const u32 source = active ? (row * slice.height) / rows : 0;
    return chrome_pen_of_role(slice.pixels[source]);
}

void el_bar_row(const Surface& surface, const Look& look, i32 width, i32 row, u8 pen,
                bool rounded) {
    const i32 right = width - 1;
    if (!rounded) {
        fill(surface, 1, row, right - 1, row, pen);
        return;
    }
    if (row < 5 && row > 0) {
        const i32 ins = kElTopInsets[row];
        const i32 end = max_i32(ins, kElTopInsets[row - 1] - 1);
        const u8 edge = look(kKnob2);
        fill(surface, ins, row, end, row, edge);
        fill(surface, right - end, row, right - ins, row, edge);
    }
    const i32 start = el_own_start(row);
    fill(surface, start, row, right - start, row, pen);
}

void draw_el_bar(const Surface& surface, const Look& look, const WindowChrome& w,
                 const Title& title) {
    const i32 right = w.width - 1;
    const Metrics& metrics = w.metrics;
    const i32 line = metrics.bar_height();
    // The corners are cut only where the frame is rounded.
    const bool rounded = window_rounded(w, Skin::Elementary);
    el_bar_row(surface, look, w.width, 1, look(kFrameLight), rounded);
    const u32 rows = static_cast<u32>(line - 2);
    for (i32 y = 2; y < line; ++y) {
        const u8 pen =
            el_bar_pen(look, static_cast<u32>(y - 2), rows, w.active);
        el_bar_row(surface, look, w.width, y, look(pen), rounded);
    }
    fill(surface, 1, line, right - 1, line, look(kTrack));
    if ((w.flags & ndk::WFLG_CLOSEGADGET) != 0) {
        el_close_button(surface, look, metrics, w.active, w.pressed == BarButton::Close);
    }
    if ((w.flags & ndk::WFLG_HASZOOM) != 0) {
        el_zoom_button(surface, look, zoom_button_box(w.width, w.flags, metrics), w.active,
                       w.pressed == BarButton::Zoom);
    }
    if ((w.flags & ndk::WFLG_DEPTHGADGET) != 0) {
        el_depth_button(surface, look, w.width, metrics, w.active,
                        w.pressed == BarButton::Depth);
    }
    paint_bar_title(surface, w, title, look(w.active ? kTitleActive : kTitleInactive));
}

void draw_window_body(const Surface& surface, const Look& look, const WindowChrome& w,
                      u8 left_pen, u8 border_pen, u8 size_edge) {
    const i32 right = w.width - 1;
    const i32 bottom = w.height - 1;
    const i32 body_top = static_cast<i32>(w.border_top);
    const i32 body_bottom = bottom - 1;
    if (body_top > body_bottom || w.width < 3) {
        return;
    }
    // The rows a taller top border adds between the bar and the body.
    const i32 strip_top = w.metrics.bar_height() + 1;
    const i32 strip_bottom = min_i32(body_top - 1, bottom - 1);
    if (strip_top <= strip_bottom) {
        fill(surface, 1, strip_top, 1, strip_bottom, look(left_pen));
        fill(surface, 2, strip_top, right - 1, strip_bottom, look(border_pen));
    }
    fill(surface, 1, body_top, 1, body_bottom, look(left_pen));
    if (w.border_left > 2) {
        const i32 lx1 = min_i32(static_cast<i32>(w.border_left) - 1, right - 1);
        if (2 <= lx1) {
            fill(surface, 2, body_top, lx1, body_bottom, look(border_pen));
        }
    }
    if (w.border_right >= 2) {
        const i32 rx0 = max_i32(w.width - static_cast<i32>(w.border_right), 2);
        if (rx0 <= right - 1) {
            fill(surface, rx0, body_top, right - 1, body_bottom, look(border_pen));
        }
    }
    if (w.border_bottom >= 2) {
        const i32 by0 = max_i32(w.height - static_cast<i32>(w.border_bottom), body_top);
        if (by0 <= body_bottom && 2 <= right - 1) {
            fill(surface, 2, by0, right - 1, body_bottom, look(border_pen));
        }
    }
    if ((w.flags & ndk::WFLG_SIZEGADGET) != 0) {
        draw_size_gadget(surface, look, w.width, w.height, size_edge,
                         pictures(look).elementary.size_gadget);
    }
}

// The top corners of an Elementary frame: rows 0..4 cut to their insets,
// the outline running down column 0 and the right edge from row 5.
void draw_el_frame(const Surface& surface, const Look& look, const WindowChrome& w,
                   bool rounded) {
    const i32 right = w.width - 1;
    const i32 bottom = w.height - 1;
    if (!rounded) {
        paint_outline_box(surface, Rect{0, 0, right, bottom}, look(kKnob2));
        return;
    }
    const u8 edge = look(kKnob2);
    fill(surface, kElTopInsets[0], 0, right - kElTopInsets[0], 0, edge);
    for (i32 row = 1; row < 5 && row <= bottom; ++row) {
        const i32 ins = kElTopInsets[row];
        const i32 end = max_i32(ins, kElTopInsets[row - 1] - 1);
        fill(surface, ins, row, end, row, edge);
        fill(surface, right - end, row, right - ins, row, edge);
    }
    const i32 start = min_i32(5, bottom + 1);
    if (start <= bottom) {
        fill(surface, 0, start, 0, bottom, edge);
        fill(surface, right, start, right, bottom, edge);
    }
    fill(surface, 0, bottom, right, bottom, edge);
}

}

void paint_os4_bar(const Surface& surface, const WindowChrome& w, const Title& title) {
    paint_os4_frame(surface, Look{surface.depth, w.theme}, w, title);
}

void paint_os4_window(const Surface& surface, const WindowChrome& w, const Title& title,
                      const Rect* keep) {
    if (w.width <= 0 || w.height <= 0) {
        return;
    }
    paint_window_clear(surface, w, keep, Skin::OS4);
    paint_os4_frame(surface, Look{surface.depth, w.theme}, w, title);
    paint_window_interior(surface, w, keep);
}

void paint_el_bar(const Surface& surface, const WindowChrome& w, const Title& title) {
    draw_el_bar(surface, Look{surface.depth, w.theme}, w, title);
}

void paint_el_window(const Surface& surface, const WindowChrome& w, const Title& title,
                     const Rect* keep) {
    if (w.width <= 0 || w.height <= 0) {
        return;
    }
    const Look look{surface.depth, w.theme};
    paint_window_clear(surface, w, keep, Skin::Elementary);
    draw_el_frame(surface, look, w, window_rounded(w, Skin::Elementary));
    if ((w.flags & ndk::WFLG_BORDERLESS) == 0) {
        draw_el_bar(surface, look, w, title);
        draw_window_body(surface, look, w, kInactiveBar2, kInactiveBar2, kKnob2);
    }
    paint_window_interior(surface, w, keep);
}

}
