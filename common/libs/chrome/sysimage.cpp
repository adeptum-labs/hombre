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

#include "sysimage.hpp"

#include "../boopsi/boopsi.hpp"
#include "../chrome_palette.hpp"
#include "../graphics/graphics.hpp"
#include "chrome.hpp"
#include "chrome_amiga.hpp"
#include "chrome_skins.hpp"

namespace hombre::sysimage {

using namespace ndk;

namespace {

constexpr u16 kDefaultPens[kPenCount] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};

// The largest arrow image drawn as a knob; the borders' are far smaller.
constexpr i32 kMaxKnobArrow = 32 * 32;

bool selected(u32 state) {
    return state == IDS_SELECTED || state == IDS_INACTIVESELECTED;
}

bool inactive(u32 state) {
    return state == IDS_INACTIVENORMAL || state == IDS_INACTIVESELECTED;
}

// An inclusive area of the image; an empty one has x1 or y1 before its
// start.
struct Area {
    i32 x0;
    i32 y0;
    i32 x1;
    i32 y1;

    i32 width() const { return x1 >= x0 ? x1 - x0 + 1 : 0; }
    i32 height() const { return y1 >= y0 ? y1 - y0 + 1 : 0; }
    bool empty() const { return x1 < x0 || y1 < y0; }
};

Area shrink(const Area& area, i32 dx, i32 dy) {
    return Area{area.x0 + dx, area.y0 + dy, area.x1 - dx, area.y1 - dy};
}

void fill(Graphics& graphics, u32 rp, u32 pen, const Area& area) {
    if (area.empty()) {
        return;
    }
    graphics.set_pens(rp, pen, 0, JAM1);
    graphics.rect_fill(rp, area.x0, area.y0, area.x1, area.y1);
}

void line(Graphics& graphics, u32 rp, u32 pen, i32 x0, i32 y0, i32 x1, i32 y1) {
    graphics.set_pens(rp, pen, 0, JAM1);
    graphics.move(rp, x0, y0);
    graphics.draw_line(rp, x1, y1);
}

void frame(Graphics& graphics, u32 rp, u32 pen, const Area& area) {
    if (area.empty()) {
        return;
    }
    line(graphics, rp, pen, area.x0, area.y0, area.x1, area.y0);
    line(graphics, rp, pen, area.x1, area.y0, area.x1, area.y1);
    line(graphics, rp, pen, area.x1, area.y1, area.x0, area.y1);
    line(graphics, rp, pen, area.x0, area.y1, area.x0, area.y0);
}

// A box drawn in the outline pen and filled with the fill pen.
void box(Graphics& graphics, u32 rp, u32 outline, u32 inside, const Area& area) {
    fill(graphics, rp, inside, shrink(area, 1, 1));
    frame(graphics, rp, outline, area);
}

// A raised edge: light top and left, dark bottom and right; a pressed one
// the other way round.
void bevel(Graphics& graphics, u32 rp, const Area& area, u32 light, u32 dark) {
    line(graphics, rp, light, area.x0, area.y1, area.x0, area.y0);
    line(graphics, rp, light, area.x0, area.y0, area.x1, area.y0);
    line(graphics, rp, dark, area.x1, area.y0, area.x1, area.y1);
    line(graphics, rp, dark, area.x1, area.y1, area.x0 + 1, area.y1);
}

// The check mark of a checkbox or a menu: a short stroke down to the bottom
// and a long one up to the top right, thick columns wide.
void check_mark(Graphics& graphics, u32 rp, u32 pen, const Area& area, i32 thick = 2) {
    if (area.width() < 6 || area.height() < 3) {
        return;
    }
    const i32 w = area.width();
    const i32 bottom_x = area.x0 + w * 2 / 5;
    const i32 mid_y = area.y0 + area.height() / 2;
    for (i32 dx = 0; dx < thick; ++dx) {
        line(graphics, rp, pen, area.x0 + dx, mid_y, bottom_x + dx - 1, area.y1);
        line(graphics, rp, pen, bottom_x + dx - 1, area.y1, area.x1 - thick + 1 + dx, area.y0);
    }
}

// The check mark of a checkbox keeps its shape in the middle of the box, as
// wide as three halves of its height.
void checkbox_mark(Graphics& graphics, u32 rp, u32 pen, const Area& outer) {
    const Area inside = shrink(outer, 4, 2);
    const i32 most = inside.height() * 3 / 2 + 1;
    const i32 wide = inside.width() < most ? inside.width() : most;
    const i32 left = inside.x0 + (inside.width() - wide) / 2;
    check_mark(graphics, rp, pen, Area{left, inside.y0, left + wide - 1, inside.y1}, 3);
}

// The edge lines of a border gadget. A window's border is framed by two
// boxes: a raised one around the window and a sunken one around its
// contents. A program that draws a border of its own draws the two boxes
// and lays the images over them, so every image carries the stretch of
// both that it covers: light along its top and left, dark along its bottom
// and right. A corner belongs to the line that runs on past the image:
// dark_top_right for an image whose right edge is the window's, and
// dark_bottom_left for one whose bottom edge is.
struct Edges {
    u32 light;
    u32 dark;
    bool dark_top_right;
    bool dark_bottom_left;
};

void edges(Graphics& graphics, u32 rp, const Area& area, const Edges& e) {
    if (area.width() < 2 || area.height() < 2) {
        return;
    }
    line(graphics, rp, e.light, area.x0, area.y0, area.x1, area.y0);
    line(graphics, rp, e.light, area.x0, area.y0, area.x0, area.y1);
    line(graphics, rp, e.dark, area.x1, area.y0 + (e.dark_top_right ? 0 : 1), area.x1, area.y1);
    line(graphics, rp, e.dark, area.x0 + (e.dark_bottom_left ? 0 : 1), area.y1, area.x1,
         area.y1);
}

// The middle of an area, rounded up and left as the window chrome does.
i32 mid(i32 a, i32 b) {
    return (a + b) / 2;
}

// The pens of a title bar gadget's glyph: the dark and the light line it is
// etched in and the face of the bar it lies on.
struct GlyphPens {
    u32 dark;
    u32 light;
    u32 face;
};

// A sheet of a depth gadget: the pen of its outline and the pen inside it.
struct Sheet {
    u32 edge;
    u32 inside;
};

// Close: a square etched into the bar, dark along its top and left and
// light along its bottom and right, 7 by 5 as on the window chrome.
void draw_close(Graphics& graphics, u32 rp, const Area& area, const GlyphPens& g) {
    const i32 cx = mid(area.x0, area.x1);
    const i32 cy = mid(area.y0, area.y1);
    bevel(graphics, rp, Area{cx - 3, cy - 2, cx + 3, cy + 2}, g.dark, g.light);
}

// Depth: a sheet at the back and one in front, lower and to the right,
// which covers the corner of the first; each is 5 by 5.
void draw_depth(Graphics& graphics, u32 rp, const Area& area, const Sheet& back,
                const Sheet& front) {
    const i32 cx = mid(area.x0, area.x1);
    const i32 cy = mid(area.y0, area.y1);
    box(graphics, rp, back.edge, back.inside, Area{cx - 3, cy - 3, cx + 1, cy + 1});
    box(graphics, rp, front.edge, front.inside, Area{cx - 1, cy - 1, cx + 3, cy + 3});
}

// Zoom: a 7 by 7 square etched like the close gadget's, with a small light
// sheet outlined in the dark pen in its top left corner.
void draw_zoom(Graphics& graphics, u32 rp, const Area& area, const GlyphPens& g) {
    const i32 cx = mid(area.x0, area.x1);
    const i32 cy = mid(area.y0, area.y1);
    bevel(graphics, rp, Area{cx - 3, cy - 3, cx + 3, cy + 3}, g.dark, g.light);
    box(graphics, rp, g.dark, g.light, Area{cx - 3, cy - 3, cx, cy});
}

// True when the glyph of a title bar gadget fits the area.
bool glyph_fits(u32 which, const Area& area) {
    return area.width() >= 7 && area.height() >= (which == CLOSEIMAGE ? 5 : 7);
}

// The glyph of a window's title bar gadget in the middle of area, where it
// fits. The depth gadget's sheets are outlines on the bar's face: the one
// at the back dark, the one in front light.
void draw_glyph(Graphics& graphics, u32 rp, u32 which, const Area& area, const GlyphPens& g) {
    if (!glyph_fits(which, area)) {
        return;
    }
    if (which == CLOSEIMAGE) {
        draw_close(graphics, rp, area, g);
    } else if (which == ZOOMIMAGE) {
        draw_zoom(graphics, rp, area, g);
    } else {
        draw_depth(graphics, rp, area, Sheet{g.dark, g.face}, Sheet{g.light, g.face});
    }
}

// Size: a dark corner pointing to the bottom right with a small light box
// in it, as on the window chrome, in the middle of the area and a pixel
// clear of its sides.
void draw_size(Graphics& graphics, u32 rp, const Area& area, const u16* pens) {
    const i32 w = area.width() - 2 < 7 ? area.width() - 2 : 7;
    const i32 h = area.height() - 2 < 7 ? area.height() - 2 : 7;
    if (w < 5 || h < 5) {
        return;
    }
    const i32 right = area.x0 + (area.width() - w) / 2 + w - 1;
    const i32 bottom = area.y0 + (area.height() - h) / 2 + h - 1;
    const u32 dark = pens[ShadowPen];
    line(graphics, rp, dark, right, bottom - h + 1, right, bottom);
    line(graphics, rp, dark, right - w + 1, bottom, right, bottom);
    box(graphics, rp, dark, pens[ShinePen], Area{right - 3, bottom - 3, right, bottom});
}

// A triangle pointing the way of which, centred, as on the window
// chrome's arrow buttons: three rows, two to six pixels across, on a small
// image, more on a larger one.
void draw_arrow(Graphics& graphics, u32 rp, const Area& area, u32 pen, u32 which) {
    const i32 w = area.width();
    const i32 h = area.height();
    const bool vertical = which == UPIMAGE || which == DOWNIMAGE;
    const i32 rows = chrome::arrow_rows(vertical ? w : h, vertical ? h : w);
    const i32 mid_x0 = area.x0 + (w - 1) / 2;
    const i32 mid_x1 = area.x0 + w / 2;
    const i32 mid_y0 = area.y0 + (h - 1) / 2;
    const i32 mid_y1 = area.y0 + h / 2;
    const i32 top = area.y0 + (h - rows) / 2;
    const i32 left = area.x0 + (w - rows) / 2;
    for (i32 i = 0; i < rows; ++i) {
        if (vertical) {
            const i32 y = which == UPIMAGE ? top + i : top + rows - 1 - i;
            line(graphics, rp, pen, mid_x0 - i, y, mid_x1 + i, y);
        } else {
            const i32 x = which == LEFTIMAGE ? left + i : left + rows - 1 - i;
            line(graphics, rp, pen, x, mid_y0 - i, x, mid_y1 + i);
        }
    }
}

// An arrow button of the Hombre look, as the sliders' knobs are, laid down a
// run of one pen at a time.
void draw_knob_arrow(Graphics& graphics, u32 rp, const Area& area, bool down, u32 which,
                     u32 depth, const u16* pens) {
    chrome::DrawInfoPens drawinfo;
    for (u32 i = 0; i < kPenCount; ++i) {
        drawinfo.pen[i] = pens[i];
    }
    const chrome::Arrow arrow = which == UPIMAGE     ? chrome::Arrow::Up
                                : which == DOWNIMAGE ? chrome::Arrow::Down
                                : which == LEFTIMAGE ? chrome::Arrow::Left
                                                     : chrome::Arrow::Right;
    const i32 width = area.width();
    const i32 height = area.height();
    u8 out[kMaxKnobArrow];
    chrome::paint_arrow_button(out, width, height, arrow, down, chrome::Skin::Hombre, depth,
                               drawinfo);
    for (i32 y = 0; y < height; ++y) {
        for (i32 x = 0; x < width;) {
            const u8 pen = out[y * width + x];
            i32 end = x;
            while (end + 1 < width && out[y * width + end + 1] == pen) {
                ++end;
            }
            fill(graphics, rp, pen, Area{area.x0 + x, area.y0 + y, area.x0 + end, area.y0 + y});
            x = end + 1;
        }
    }
}

// A mutual exclude button: a round well, an oval on the tall pixels of a
// high resolution screen. Its rim is a row thick and two columns wide, dark
// along the top and left, light along the bottom and right, and the well
// inside it takes the background. The one chosen holds a dot in the fill
// pen: the same oval again, a row and two columns in from the rim. Nothing
// outside the oval is touched.
void draw_mx(Graphics& graphics, u32 rp, const Area& full, const u16* pens, bool down) {
    // A taller image, as a large reference font gives, keeps the oval about
    // twice as wide as it is high, in the middle.
    const i32 most = full.width() / 2 + 1;
    const i32 tall = full.height() < most ? full.height() : most;
    const i32 top = full.y0 + (full.height() - tall) / 2;
    const Area area{full.x0, top, full.x1, top + tall - 1};
    const i32 w = area.width();
    const i32 h = area.height();
    if (w < 6 || h < 5) {
        return;
    }
    const u32 dark = pens[ShadowPen];
    const u32 light = pens[ShinePen];
    // How far in from either side the oval starts on a row: the first
    // column whose middle lies inside the ellipse that fills the area. The
    // row is measured a quarter of a row nearer the centre, which keeps the
    // top and bottom rows flat. A row outside the area has no oval.
    const auto edge = [w, h](i32 row) {
        if (row < 0 || row >= h) {
            return w;
        }
        i32 dy = 4 * row - 2 * (h - 1);
        dy = (dy < 0 ? -dy : dy) - 1;
        if (dy < 0) {
            dy = 0;
        }
        const i64 tall = 4 * static_cast<i64>(h) * h;
        const i64 room = (tall - static_cast<i64>(dy) * dy) * w * w;
        i32 column = 0;
        while (column < (w - 1) / 2) {
            const i64 dx = w - 2 * column - 1;
            if (dx * dx * tall <= room) {
                break;
            }
            ++column;
        }
        return column;
    };
    // The same for the oval drawn inside itself depth times over, each step
    // taking a row off the top and bottom and two columns off either side.
    const auto inset = [&edge](i32 row, i32 depth) {
        i32 most = 0;
        for (i32 k = -depth; k <= depth; ++k) {
            const i32 at = edge(row + k) + 2 * (depth - (k < 0 ? -k : k));
            if (at > most) {
                most = at;
            }
        }
        return most;
    };
    const auto run = [&graphics, rp](u32 pen, i32 y, i32 left, i32 right) {
        fill(graphics, rp, pen, Area{left, y, right, y});
    };
    // A dot too narrow to see gives way to filling the whole well.
    const i32 dot_depth = w - 2 * inset(h / 2, 2) >= 3 ? 2 : 1;
    for (i32 row = 0; row < h; ++row) {
        const i32 y = area.y0 + row;
        const i32 rim = inset(row, 0);
        const i32 well = inset(row, 1);
        if (2 * well >= w) {
            // The top and bottom of the oval are rim from end to end.
            run(row < h / 2 ? dark : light, y, area.x0 + rim, area.x1 - rim);
            continue;
        }
        run(dark, y, area.x0 + rim, area.x0 + well - 1);
        run(light, y, area.x1 - well + 1, area.x1 - rim);
        run(pens[BackgroundPen], y, area.x0 + well, area.x1 - well);
        if (down) {
            const i32 dot = inset(row, dot_depth);
            run(pens[FillPen], y, area.x0 + dot, area.x1 - dot);
        }
    }
}

// The Amiga key: a box in the menu text pen with an "A" in the menu's
// own pen.
void draw_amigakey(Graphics& graphics, u32 rp, const Area& area, const u16* pens) {
    if (area.width() < 7 || area.height() < 5) {
        return;
    }
    const Area keycap = shrink(area, 1, 0);
    fill(graphics, rp, pens[BarDetailPen], keycap);
    const i32 left = keycap.x0 + keycap.width() / 4;
    const i32 right = keycap.x1 - keycap.width() / 4;
    const i32 top = keycap.y0 + 1;
    const i32 bottom = keycap.y1 - 1;
    const i32 apex = (left + right) / 2;
    const u32 pen = pens[BarBlockPen];
    for (i32 dx = 0; dx < 2; ++dx) {
        line(graphics, rp, pen, left + dx, bottom, apex + dx, top);
        line(graphics, rp, pen, apex + dx, top, right + dx - 1, bottom);
    }
    const i32 bar = top + (bottom - top) * 2 / 3;
    line(graphics, rp, pen, left + (apex - left) / 2 + 1, bar, right - (right - apex) / 2, bar);
}

// The images that sit in a window's border, which take its colour.
bool border_gadget(u32 which) {
    return which == DEPTHIMAGE || which == ZOOMIMAGE || which == SDEPTHIMAGE ||
           which == CLOSEIMAGE || which == SIZEIMAGE || which == LEFTIMAGE ||
           which == RIGHTIMAGE || which == UPIMAGE || which == DOWNIMAGE;
}

}

void read_pens(native::Bus& bus, u32 draw_info, u16 (&pens)[kPenCount]) {
    for (u32 i = 0; i < kPenCount; ++i) {
        pens[i] = kDefaultPens[i];
    }
    if (draw_info == 0) {
        return;
    }
    const u32 at = bus.r32(draw_info + 4);
    if (at == 0 || !bus.ok()) {
        return;
    }
    for (u32 i = 0; i < kPenCount; ++i) {
        const u16 pen = bus.r16(at + i * 2);
        // A DrawInfo of fewer pens ends its list early; the rest keep
        // their defaults.
        if (!bus.ok() || pen == 0xFFFF) {
            return;
        }
        pens[i] = pen;
    }
}

void draw(Graphics& graphics, native::Bus& bus, u32 rp, u32 which, const Rect& box_rect,
          u32 state, const u16* pens, chrome::Skin skin) {
    if (rp == 0 || pens == nullptr || box_rect.x1 < box_rect.x0 || box_rect.y1 < box_rect.y0) {
        return;
    }
    const Area outer{box_rect.x0, box_rect.y0, box_rect.x1, box_rect.y1};
    const bool down = selected(state);
    // The menu check and the Amiga key are drawn on the menu, in its pens.
    if (which == MENUCHECK) {
        check_mark(graphics, rp, pens[BarDetailPen], shrink(outer, 1, 1));
        return;
    }
    if (which == AMIGAKEY) {
        draw_amigakey(graphics, rp, outer, pens);
        return;
    }
    const u32 depth = chrome::rastport_depth(bus, rp);
    const chrome::Look look{depth};
    if (skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary) {
        const bool elementary = skin == chrome::Skin::Elementary;
        chrome::AmigaSurface state_surface{graphics, rp};
        const chrome::Surface surface = chrome::amiga_surface(state_surface, depth);
        if (which == CHECKIMAGE) {
            if (elementary) {
                const u8 face = down ? chrome::kActiveBar4 : chrome::kInactiveBar0;
                const u8 border = down ? chrome::kActiveBar6 : chrome::kTrack;
                chrome::el_box(surface, look, box_rect, border, true,
                               chrome::ElFace{face, face, 0}, chrome::ElAa{false, 0},
                               chrome::kElAllCorners);
                if (down) {
                    checkbox_mark(graphics, rp, look(chrome::kMenuLitPen), outer);
                }
            } else {
                chrome::os4_face(surface, look, box_rect, chrome::Os4State::Normal);
                if (down) {
                    checkbox_mark(graphics, rp, look(chrome::kFrameDark), outer);
                }
            }
            return;
        }
        if (which == MXIMAGE && !elementary) {
            chrome::os4_radio(surface, look, box_rect, down);
            return;
        }
        if (which == MXIMAGE) {
            u16 themed[kPenCount];
            for (u32 i = 0; i < kPenCount; ++i) {
                themed[i] = pens[i];
            }
            themed[ShadowPen] = look(chrome::kTrack);
            themed[ShinePen] = look(chrome::kTrack);
            themed[BackgroundPen] = look(chrome::kInactiveBar0);
            themed[FillPen] = look(chrome::kActiveBar4);
            draw_mx(graphics, rp, outer, themed, down);
            return;
        }
        if (which == UPIMAGE || which == DOWNIMAGE || which == LEFTIMAGE ||
            which == RIGHTIMAGE) {
            const chrome::Arrow arrow = which == UPIMAGE     ? chrome::Arrow::Up
                                        : which == DOWNIMAGE ? chrome::Arrow::Down
                                        : which == LEFTIMAGE ? chrome::Arrow::Left
                                                             : chrome::Arrow::Right;
            if (elementary) {
                chrome::paint_el_arrow_button(surface, look, box_rect, arrow, down, true);
            } else {
                chrome::paint_os4_arrow_button(surface, look, box_rect, arrow, down);
            }
            return;
        }
    }
    if (which == MXIMAGE) {
        draw_mx(graphics, rp, outer, pens, down);
        return;
    }
    // The title bar gadgets of the two newer skins take their pens from the
    // theme rather than the DrawInfo.
    u16 skinned[kPenCount];
    if (skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary) {
        for (u32 i = 0; i < kPenCount; ++i) {
            skinned[i] = pens[i];
        }
        skinned[ShinePen] = look(chrome::kFrameLight);
        skinned[ShadowPen] = look(chrome::kFrameDark);
        skinned[FillPen] = look(chrome::kActiveBar4);
        skinned[BackgroundPen] = look(chrome::kInactiveBar2);
        skinned[TextPen] = look(chrome::kFrameDark);
        skinned[BarBlockPen] = look(chrome::kScreenBar1);
        skinned[BarDetailPen] = look(skin == chrome::Skin::Elementary ? chrome::kMenuPaperPen
                                                                      : chrome::kMenuLabelPen);
        skinned[BarTrimPen] = look(chrome::kFrameDark);
        pens = skinned;
    }
    const bool is_arrow = which == UPIMAGE || which == DOWNIMAGE || which == LEFTIMAGE ||
                          which == RIGHTIMAGE;
    if (skin == chrome::Skin::Hombre && is_arrow &&
        static_cast<i64>(outer.width()) * outer.height() <= kMaxKnobArrow) {
        draw_knob_arrow(graphics, rp, outer, down, which, depth, pens);
        return;
    }
    // The border gadgets, the arrows among them, take the colour of the
    // border they sit in: the fill pen of an active window, the background
    // of an inactive one. The checkbox is background coloured.
    const u32 face = border_gadget(which) && !inactive(state) ? pens[FillPen]
                                                              : pens[BackgroundPen];
    fill(graphics, rp, face, outer);
    if (which == CHECKIMAGE) {
        bevel(graphics, rp, outer, pens[ShinePen], pens[ShadowPen]);
        if (down) {
            checkbox_mark(graphics, rp, pens[TextPen], outer);
        }
        return;
    }
    // Held down, a gadget's edges swap their pens.
    const u32 light = pens[down ? ShadowPen : ShinePen];
    const u32 dark = pens[down ? ShinePen : ShadowPen];
    switch (which) {
    case SDEPTHIMAGE: {
        // The screen's depth gadget ends the screen bar: it takes the bar's
        // pens, parts itself from the title with a line down its left edge
        // and carries the bar's trim line along its bottom. Held down, the
        // bar's two pens swap.
        const u32 block = pens[down ? BarDetailPen : BarBlockPen];
        const u32 detail = pens[down ? BarBlockPen : BarDetailPen];
        fill(graphics, rp, block, outer);
        line(graphics, rp, pens[BarDetailPen], outer.x0, outer.y0, outer.x0, outer.y1);
        line(graphics, rp, pens[BarTrimPen], outer.x0, outer.y1, outer.x1, outer.y1);
        // Its glyph keeps the bar's pens too: both sheets outlined in the
        // detail pen, a background one behind a light one.
        const Area inside{outer.x0 + 1, outer.y0, outer.x1, outer.y1 - 1};
        if (glyph_fits(which, inside)) {
            draw_depth(graphics, rp, inside, Sheet{detail, pens[BackgroundPen]},
                       Sheet{detail, down ? block : pens[ShinePen]});
        }
        break;
    }
    case DEPTHIMAGE:
    case ZOOMIMAGE: {
        // The gadgets at the right of a title bar are raised buttons that
        // overlap by a column: each starts with the dark line that ends its
        // neighbour on the left, and that line and the button's own light
        // edge make the groove between the two. The window's light top and
        // the dark line under the bar are the button's top and bottom, and
        // the depth gadget's right edge is the window's. Held down, the
        // button's edges swap their pens and the groove's dark line stays.
        const Area cell{outer.x0 + 1, outer.y0, outer.x1, outer.y1};
        edges(graphics, rp, cell, Edges{light, dark, which == DEPTHIMAGE, true});
        line(graphics, rp, pens[ShinePen], outer.x0, outer.y0, outer.x0, outer.y0);
        line(graphics, rp, pens[ShadowPen], outer.x0, outer.y0 + 1, outer.x0, outer.y1);
        draw_glyph(graphics, rp, which, shrink(cell, 1, 1),
                   GlyphPens{pens[ShadowPen], pens[ShinePen], face});
        break;
    }
    case CLOSEIMAGE: {
        // The close gadget is a raised button whose left edge is the
        // window's. Its last column is the light line that starts the title
        // beside it, and the button's dark right edge and that line make
        // the groove between the two. Held down, the button's edges swap
        // their pens and the title's light line stays.
        const Area cell{outer.x0, outer.y0, outer.x1 - 1, outer.y1};
        edges(graphics, rp, cell, Edges{light, dark, false, false});
        line(graphics, rp, pens[ShinePen], outer.x1, outer.y0, outer.x1, outer.y1 - 1);
        line(graphics, rp, pens[ShadowPen], outer.x1, outer.y1, outer.x1, outer.y1);
        draw_glyph(graphics, rp, which, shrink(cell, 1, 1),
                   GlyphPens{pens[ShadowPen], pens[ShinePen], face});
        break;
    }
    case SIZEIMAGE:
        // The size gadget fills the window's bottom right corner.
        edges(graphics, rp, outer, Edges{light, dark, true, true});
        draw_size(graphics, rp, shrink(outer, 1, 1), pens);
        break;
    case UPIMAGE:
    case DOWNIMAGE:
        // An arrow of the right border has the window's edge on its right.
        edges(graphics, rp, outer, Edges{light, dark, true, false});
        draw_arrow(graphics, rp, outer, pens[ShadowPen], which);
        break;
    case LEFTIMAGE:
    case RIGHTIMAGE:
        // An arrow of the bottom border has the window's edge below it.
        edges(graphics, rp, outer, Edges{light, dark, false, true});
        draw_arrow(graphics, rp, outer, pens[ShadowPen], which);
        break;
    default:
        bevel(graphics, rp, outer, pens[down ? ShadowPen : ShinePen],
              pens[down ? ShinePen : ShadowPen]);
        break;
    }
}

}
