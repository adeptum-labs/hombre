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

#include "workbench_internal.hpp"

#include "../graphics/lock_set.hpp"

namespace hombre {

using namespace workbench_detail;

namespace {

// The struct IPrefs passes over for the icon and the system font: the
// TextAttr and TextFont it opened, the draw mode and pens to draw text
// with, and a TextAttr and name the struct keeps.
constexpr u32 fc_DrawMode = 8;
constexpr u32 fc_FrontPen = 10;
constexpr u32 fc_BackPen = 11;

// The scroll gadgets in the borders WFLG_SIZEBRIGHT and WFLG_SIZEBBOTTOM
// make (14 pixels on the right and at the bottom), around the size gadget
// in the corner. Their boxes follow the window's size: a RELRIGHT edge
// counts from the right edge, a RELWIDTH size from the window's width.
// A slider's thickness is set when it is made, from the screen's aspect.
struct ScrollGadgetSpec {
    u16 id;
    i16 left;
    i16 top;
    i16 width;
    i16 height;
    u16 flags;
    u16 activation;
    u8 arrow;  // the chrome::Arrow image, kNoArrow for a slider
};
constexpr u8 kNoArrow = 0xFF;
constexpr u16 kArrowFlags = ndk::GFLG_RELRIGHT | ndk::GFLG_RELBOTTOM | ndk::GFLG_GADGIMAGE |
                            ndk::GFLG_GADGHIMAGE;
constexpr u16 kSliderActivation =
    ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE | ndk::GACT_FOLLOWMOUSE;
constexpr u16 kArrowActivation = ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE;
constexpr u8 kUp = static_cast<u8>(chrome::Arrow::Up);
constexpr u8 kDown = static_cast<u8>(chrome::Arrow::Down);
constexpr u8 kLeft = static_cast<u8>(chrome::Arrow::Left);
constexpr u8 kRight = static_cast<u8>(chrome::Arrow::Right);
// The sliders come first, so their PropInfos and knobs pair with the
// first two gadgets.
constexpr ScrollGadgetSpec kScrollSpecs[Workbench::kScrollGadgets] = {
    {Workbench::kScrollVert, -12, 16, 12, -50, ndk::GFLG_RELRIGHT | ndk::GFLG_RELHEIGHT,
     kSliderActivation | ndk::GACT_RIGHTBORDER, kNoArrow},
    {Workbench::kScrollHoriz, 3, -12, -45, 12, ndk::GFLG_RELBOTTOM | ndk::GFLG_RELWIDTH,
     kSliderActivation | ndk::GACT_BOTTOMBORDER, kNoArrow},
    {Workbench::kScrollUp, -13, -33, 14, 10, kArrowFlags,
     kArrowActivation | ndk::GACT_RIGHTBORDER, kUp},
    {Workbench::kScrollDown, -13, -23, 14, 10, kArrowFlags,
     kArrowActivation | ndk::GACT_RIGHTBORDER, kDown},
    {Workbench::kScrollLeft, -41, -13, 14, 14, kArrowFlags,
     kArrowActivation | ndk::GACT_BOTTOMBORDER, kLeft},
    {Workbench::kScrollRight, -27, -13, 14, 14, kArrowFlags,
     kArrowActivation | ndk::GACT_BOTTOMBORDER, kRight},
};
// The room for a slider across its border: twelve pixels in each, a
// pixel clear of each edge.
constexpr i32 kVertSliderRoom = 12;
constexpr i32 kHorizSliderRoom = 12;
constexpr i32 kMinSlider = 4;
constexpr u16 kVertSliderFlags = ndk::AUTOKNOB | ndk::FREEVERT | ndk::PROPBORDERLESS |
                                 ndk::PROPNEWLOOK;
constexpr u16 kHorizSliderFlags = ndk::AUTOKNOB | ndk::FREEHORIZ | ndk::PROPBORDERLESS |
                                  ndk::PROPNEWLOOK;

// The fuel gauge of a volume window: a column in its left border, from two
// pixels below the window's inner top to its inner bottom, as wide as the
// look of the screen has it and never more than a word of image data. A
// window with fewer than kGaugeMinHeight rows for it shows none.
constexpr u32 kGaugeRowBytes = 2;
constexpr i32 kGaugeMinHeight = 6;

void cover(Rect& area, i32 x0, i32 y0, i32 x1, i32 y1) {
    area.x0 = std::min(area.x0, x0);
    area.y0 = std::min(area.y0, y0);
    area.x1 = std::max(area.x1, x1);
    area.y1 = std::max(area.y1, y1);
}

// The arrow images, each plain and pressed, as deep as the screen.
constexpr u32 kArrowImages = 8;
// The up and down arrows are 14 by 10, the left and right ones 14 by 14;
// every image keeps room for the larger, a word a row.
constexpr i32 kArrowWidth = 14;
constexpr i32 kArrowMaxHeight = 14;
constexpr u32 kArrowRowBytes = 2;
constexpr u32 kArrowPlaneBytes = kArrowMaxHeight * kArrowRowBytes;
constexpr u32 kMaxArrowDepth = 8;

// struct DrawInfo (intuition/screens.h): the aspect of the screen's pixels.
constexpr u32 dri_ResolutionX = 14;
constexpr u32 dri_ResolutionY = 16;

// The label under an icon in drawer coordinates: the start of its
// baseline, its top and bottom rows and its width, centred under the image
// when there is one.
struct LabelPlace {
    i32 x = 0;
    i32 y = 0;       // the baseline
    i32 top = 0;
    i32 bottom = 0;  // one past the label's last row
    i32 span = 0;
};

LabelPlace label_place(const IconArt& art, const Workbench::IconEntry& icon,
                       const Graphics::FontMetrics& metrics, i32 span) {
    LabelPlace place;
    place.span = span;
    place.x = icon.left;
    place.top = icon.top + icon.height + kLabelGap;
    if (art.render != 0 && art.width > 0) {
        place.x = icon.left + art.left + (art.width - place.span) / 2;
        place.top = icon.top + art.top + art.height + kLabelGap;
    }
    place.y = place.top + metrics.baseline;
    place.bottom = place.top + metrics.y_size;
    return place;
}

// One axis of a window's view, inner wide over icons that end at max: the
// furthest point it is kept at, which still shows max and is never before
// the origin.
i32 scroll_limit(i32 max, i32 inner) { return std::max(max - inner, 0); }

// The slider covers the icons from min to max and the view at scroll, which
// a drawer may have been saved with before its first icon.
Workbench::Travel slider_travel(i32 min, i32 max, i32 inner, i32 scroll) {
    return {std::min(min, scroll), std::max(max - inner, scroll)};
}

u32 slider_body(const Workbench::Travel& travel, i32 inner) {
    const i32 length = travel.last - travel.first;
    if (inner <= 0 || length <= 0) {
        return ndk::MAXBODY;
    }
    const u64 total = static_cast<u64>(length) + static_cast<u64>(inner);
    return static_cast<u32>(static_cast<u64>(inner) * ndk::MAXBODY / total);
}

u32 slider_pot(const Workbench::Travel& travel, i32 scroll) {
    const i32 length = travel.last - travel.first;
    if (length <= 0) {
        return 0;
    }
    const u64 offset = static_cast<u64>(scroll - travel.first);
    return static_cast<u32>((offset * ndk::MAXPOT + static_cast<u64>(length) / 2) /
                            static_cast<u64>(length));
}

i32 scroll_of_pot(const Workbench::Travel& travel, u32 pot) {
    const i32 length = travel.last - travel.first;
    if (length <= 0) {
        return travel.first;
    }
    return travel.first + static_cast<i32>((static_cast<u64>(pot) * static_cast<u64>(length) +
                                            ndk::MAXPOT / 2) /
                                           ndk::MAXPOT);
}

}  // namespace

// --- drawing -------------------------------------------------------------

Graphics::FontMetrics Workbench::label_metrics() const {
    return graphics_->font_metrics(icon_font());
}

i32 Workbench::label_span(const IconEntry& icon) const {
    return static_cast<i32>(
        graphics_->text_width(icon_font(), reinterpret_cast<const u8*>(icon.name),
                              text_length(icon.name)));
}

// The pens and draw mode the icon font's struct names, or the label's own
// for a Workbench without one.
void Workbench::set_label_pens(u32 rp) {
    u32 front = 1;
    u32 back = 0;
    u32 mode = ndk::JAM1;
    if (icon_font_ != 0) {
        Bus b(*machine_);
        mode = b.r16(icon_font_ + fc_DrawMode);
        front = b.r8(icon_font_ + fc_FrontPen);
        back = b.r8(icon_font_ + fc_BackPen);
    }
    graphics_->set_pens(rp, front, back, mode);
}

void Workbench::draw_icon(const DrawerWindow& drawer, const IconEntry& icon, bool selected) {
    if (icon.object == 0) {
        return;
    }
    // A patch run by the drawing may close the window or give the icon
    // back: the record is looked up again before what it holds is used.
    const u32 icon_id = icon.id;
    const u32 window_id = drawer.id;
    // The window may have closed while this task waited for its layer.
    const DrawLock lock(*graphics_, drawer.rp);
    if (!lock || find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
        return;
    }
    Bus b(*machine_);
    const IconArt art = art_of(b, icon.object, icon_);
    const i32 origin_x = drawer.inner_left - drawer.scroll_x;
    const i32 origin_y = drawer.inner_top - drawer.scroll_y;
    const i32 left = origin_x + icon.left;
    const i32 top = origin_y + icon.top;
    if (art.render != 0) {
        if (!icon_->frameless(icon.object)) {
            // The frame: light along the top and left and dark along the
            // bottom and right, the other way round while the icon is
            // selected.
            const i32 x0 = left + art.left - kFrameOutX;
            const i32 y0 = top + art.top - kFrameOutY;
            const i32 x1 = left + art.left + art.width - 1 + kFrameOutX;
            const i32 y1 = top + art.top + art.height - 1 + kFrameOutY;
            const u32 light = selected ? kFrameShadowPen : kFrameShinePen;
            const u32 dark = selected ? kFrameShinePen : kFrameShadowPen;
            graphics_->set_pens(drawer.rp, light, 0, ndk::JAM1);
            graphics_->rect_fill(drawer.rp, x0, y0, x1 - 1, y0);
            graphics_->rect_fill(drawer.rp, x0, y0, x0, y1 - 1);
            graphics_->set_pens(drawer.rp, dark, 0, ndk::JAM1);
            graphics_->rect_fill(drawer.rp, x0 + 1, y1, x1, y1);
            graphics_->rect_fill(drawer.rp, x1, y0 + 1, x1, y1);
            if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
                return;
            }
        }
        // The image, and a selected image of its own: the colour images of
        // a PNG icon, or the classic drawing of the fallback Image. The
        // frame above is the Workbench's and the backdrop it covers is
        // painted already.
        Icon::DrawOptions options;
        options.frameless = true;
        options.erase = false;
        icon_->draw_icon_state(drawer.rp, icon.object, nullptr, left, top,
                               selected ? 1u : 0u, options);
    }
    if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
        return;
    }
    const LabelPlace label = label_place(art, icon, label_metrics(), label_span(icon));
    // A label past the inner edges is cut off there, as the image is.
    set_label_pens(drawer.rp);
    if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
        return;
    }
    graphics_->move(drawer.rp, origin_x + label.x, origin_y + label.y);
    if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
        return;
    }
    graphics_->text_in(drawer.rp, icon_font(), reinterpret_cast<const u8*>(icon.name),
                       text_length(icon.name));
}

chrome::DrawInfoPens Workbench::screen_pens() {
    chrome::DrawInfoPens pens;
    Bus b(*machine_);
    sysimage::read_pens(b, intuition_->screen_draw_info(screen_), pens.pen);
    return pens;
}

// One row of a list: its box, lit while selected, and the name, size,
// protection, date and time in their columns.
void Workbench::draw_row(const DrawerWindow& drawer, const IconEntry& icon, bool selected,
                         const chrome::DrawInfoPens& pens) {
    const u32 icon_id = icon.id;
    const u32 window_id = drawer.id;
    const DrawLock lock(*graphics_, drawer.rp);
    if (!lock || find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
        return;
    }
    const i32 x0 = drawer.inner_left - drawer.scroll_x + icon.left;
    const i32 y0 = drawer.inner_top - drawer.scroll_y + icon.top;
    if (selected) {
        graphics_->set_pens(drawer.rp, pens.pen[sysimage::FillPen], 0, ndk::JAM2);
        graphics_->rect_fill(drawer.rp, x0, y0, x0 + icon.width - 1, y0 + icon.height - 1);
        if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
            return;
        }
    }
    const workbench_list::ColumnPlaces places = workbench_list::place_columns(drawer.columns);
    const i32 baseline = y0 + workbench_list::kRowGapY / 2 + label_metrics().baseline;
    const u32 text_pen = selected ? sysimage::FillTextPen
                         : workbench_list::holds_files(icon.type) ? sysimage::HighlightTextPen
                                                                  : sysimage::TextPen;
    graphics_->set_pens(drawer.rp, pens.pen[text_pen], 0, ndk::JAM1);
    char size_text[16]{};
    workbench_list::format_size(icon.type, icon.facts, size_text);
    const u32 size_length = text_length(size_text);
    const i32 size_width = static_cast<i32>(graphics_->text_width(
        icon_font(), reinterpret_cast<const u8*>(size_text), size_length));
    const auto text_at = [&](const char* text, u32 length, i32 x) {
        graphics_->move(drawer.rp, x, baseline);
        if (find_icon(icon_id) != &icon || find_window(window_id) != &drawer) {
            return false;
        }
        graphics_->text_in(drawer.rp, icon_font(), reinterpret_cast<const u8*>(text), length);
        return find_icon(icon_id) == &icon && find_window(window_id) == &drawer;
    };
    if (!text_at(icon.name, text_length(icon.name), x0 + places.name)) {
        return;
    }
    if (!text_at(size_text, size_length, x0 + places.size_end - size_width)) {
        return;
    }
    if (!icon.facts.has_file) {
        return;
    }
    char protection[9]{};
    char date[16]{};
    char time[16]{};
    workbench_list::format_protection(icon.facts.protection, protection);
    workbench_list::format_stamp(icon.facts, date, time);
    if (!text_at(protection, text_length(protection), x0 + places.protection)) {
        return;
    }
    if (!text_at(date, text_length(date), x0 + places.date)) {
        return;
    }
    text_at(time, text_length(time), x0 + places.time);
}

// The window's view kept inside its icons and its sliders set to match,
// then its icons drawn.
void Workbench::draw_window(u32 window_id) {
    DrawerWindow* w = find_window(window_id);
    if (w == nullptr) {
        return;
    }
    update_scroll(*w);
    // A patch on a slider's move may close the window.
    w = find_window(window_id);
    if (w == nullptr) {
        return;
    }
    paint_window(*w);
}

void Workbench::paint_window(DrawerWindow& drawer) {
    const u32 window_id = drawer.id;
    paint_area(drawer, inner_area(drawer));
    // A patch run by the paint may close the window.
    if (find_window(window_id) != &drawer) {
        return;
    }
    drawer.painted_width = drawer.inner_width;
    drawer.painted_height = drawer.inner_height;
}

// The scroll stood still through a resize, so all but the strips the window
// grew keeps what it showed. A pure shrink paints nothing.
void Workbench::paint_new_size(DrawerWindow& drawer) {
    const u32 window_id = drawer.id;
    const i32 held_width = drawer.painted_width;
    const i32 held_height = drawer.painted_height;
    const Rect inner = inner_area(drawer);
    paint_area(drawer, Rect{drawer.inner_left + held_width, inner.y0, inner.x1, inner.y1});
    if (find_window(window_id) != &drawer) {
        return;
    }
    paint_area(drawer, Rect{inner.x0, drawer.inner_top + held_height,
                            drawer.inner_left + std::min(held_width, drawer.inner_width) - 1,
                            inner.y1});
    if (find_window(window_id) != &drawer) {
        return;
    }
    drawer.painted_width = drawer.inner_width;
    drawer.painted_height = drawer.inner_height;
}

void Workbench::paint_area(const DrawerWindow& drawer, const Rect& area) {
    const u32 window_id = drawer.id;
    chrome::DrawInfoPens pens;
    if (workbench_list::is_list(drawer.view)) {
        pens = screen_pens();
        // GetScreenDrawInfo may run a patch that closes the window.
        if (find_window(window_id) != &drawer) {
            return;
        }
    }
    const Rect inner = inner_area(drawer);
    const Rect part{std::max(area.x0, inner.x0), std::max(area.y0, inner.y0),
                    std::min(area.x1, inner.x1), std::min(area.y1, inner.y1)};
    if (part.x1 < part.x0 || part.y1 < part.y0) {
        return;
    }
    // The layer's clip region changes under its lock; the window may have
    // closed while this task waited for it.
    const DrawLock lock(*graphics_, drawer.rp);
    if (!lock || find_window(window_id) != &drawer) {
        return;
    }
    set_clip(drawer, part);
    {
        const InnerClip clip(*machine_, drawer.rp, drawer.clip);
        graphics_->set_pens(drawer.rp, 0, 0, ndk::JAM1);
        graphics_->rect_fill(drawer.rp, part.x0, part.y0, part.x1, part.y1);
        fill_pattern(drawer, window_id == kRootWindow ? 0 : 1, part);
        // A patch run by the drawing may close the window and give its
        // icons back.
        for (const IconEntry& icon : icons_) {
            if (find_window(window_id) != &drawer) {
                break;
            }
            if (icon.owner != window_id) {
                continue;
            }
            const Rect box = icon_area(drawer, icon);
            if (box.x0 <= part.x1 && box.x1 >= part.x0 && box.y0 <= part.y1 &&
                box.y1 >= part.y0) {
                if (workbench_list::is_list(drawer.view)) {
                    draw_row(drawer, icon, drawer.clicks.is_selected(icon.id), pens);
                } else {
                    draw_icon(drawer, icon, drawer.clicks.is_selected(icon.id));
                }
            }
        }
    }
    set_clip(drawer, inner);
}

Rect Workbench::icon_area(const DrawerWindow& drawer, const IconEntry& icon) const {
    const i32 dx = drawer.inner_left - drawer.scroll_x;
    const i32 dy = drawer.inner_top - drawer.scroll_y;
    // A list row is the icon's whole box.
    if (workbench_list::is_list(drawer.view)) {
        return Rect{icon.left + dx, icon.top + dy, icon.left + icon.width - 1 + dx,
                    icon.top + icon.height - 1 + dy};
    }
    Bus b(*machine_);
    const IconArt art = art_of(b, icon.object, icon_);
    const LabelPlace label = label_place(art, icon, label_metrics(), label_span(icon));
    Rect area{icon.left, icon.top, icon.left + icon.width - 1, icon.top + icon.height - 1};
    cover(area, label.x, label.top, label.x + label.span - 1, label.bottom - 1);
    if (art.render != 0) {
        cover(area, icon.left + art.left - kFrameOutX, icon.top + art.top - kFrameOutY,
              icon.left + art.left + art.width - 1 + kFrameOutX,
              icon.top + art.top + art.height - 1 + kFrameOutY);
    }
    if (art.select != 0) {
        const i32 left = icon.left + static_cast<i16>(b.r16(art.select + im_LeftEdge));
        const i32 top = icon.top + static_cast<i16>(b.r16(art.select + im_TopEdge));
        cover(area, left, top, left + static_cast<i16>(b.r16(art.select + im_Width)) - 1,
              top + static_cast<i16>(b.r16(art.select + im_Height)) - 1);
    }
    return Rect{area.x0 + dx, area.y0 + dy, area.x1 + dx, area.y1 + dy};
}

void Workbench::repaint_selection(u32 window_id, const std::vector<u32>& before) {
    for (const IconEntry& icon : icons_) {
        // A patch run by a repaint may close the window and give its icons
        // back.
        const DrawerWindow* drawer = find_window(window_id);
        if (drawer == nullptr) {
            return;
        }
        if (icon.owner != window_id) {
            continue;
        }
        const bool was_selected =
            std::find(before.begin(), before.end(), icon.id) != before.end();
        if (was_selected != drawer->clicks.is_selected(icon.id)) {
            paint_area(*drawer, icon_area(*drawer, icon));
        }
    }
    if (find_window(window_id) != nullptr) {
        selection_changed(window_id);
    }
}

Workbench::Extent Workbench::extent(u32 window_id) const {
    Extent e;
    const DrawerWindow* drawer = find_window(window_id);
    if (drawer != nullptr && workbench_list::is_list(drawer->view)) {
        for (const IconEntry& icon : icons_) {
            if (icon.owner != window_id) {
                continue;
            }
            e.max_x = std::max(e.max_x, icon.left + icon.width + workbench_list::kListMarginX);
            e.max_y = std::max(e.max_y, icon.top + icon.height + workbench_list::kListMarginY);
        }
        return e;
    }
    Bus b(*machine_);
    const Graphics::FontMetrics metrics = label_metrics();
    for (const IconEntry& icon : icons_) {
        if (icon.owner != window_id) {
            continue;
        }
        const LabelPlace label =
            label_place(art_of(b, icon.object, icon_), icon, metrics, label_span(icon));
        const i32 x0 = label.x < icon.left ? label.x : icon.left;
        const i32 x1 = label.x + label.span > icon.left + icon.width ? label.x + label.span
                                                                     : icon.left + icon.width;
        const i32 y0 = icon.top;
        const i32 y1 = label.bottom > icon.top + icon.height ? label.bottom
                                                             : icon.top + icon.height;
        e.min_x = x0 < e.min_x ? x0 : e.min_x;
        e.min_y = y0 < e.min_y ? y0 : e.min_y;
        e.max_x = x1 + kGridMarginX > e.max_x ? x1 + kGridMarginX : e.max_x;
        e.max_y = y1 + kColumnGapY > e.max_y ? y1 + kColumnGapY : e.max_y;
    }
    return e;
}

// Keeps the view from passing the end of the window's icons and sets the
// sliders to it. A view before the first icon stays, as a drawer can be
// saved with one; a list has none. A window without scroll gadgets shows its
// icons from the origin.
void Workbench::update_scroll(DrawerWindow& w) {
    if (w.gadgets == 0) {
        w.scroll_x = 0;
        w.scroll_y = 0;
        return;
    }
    const Extent e = extent(w.id);
    if (workbench_list::is_list(w.view)) {
        w.scroll_x = std::max(w.scroll_x, 0);
        w.scroll_y = std::max(w.scroll_y, 0);
    }
    w.scroll_x = std::min(w.scroll_x, scroll_limit(e.max_x, w.inner_width));
    w.scroll_y = std::min(w.scroll_y, scroll_limit(e.max_y, w.inner_height));
    w.travel_x = slider_travel(e.min_x, e.max_x, w.inner_width, w.scroll_x);
    w.travel_y = slider_travel(e.min_y, e.max_y, w.inner_height, w.scroll_y);
    Bus b(*machine_);
    for (u32 i = 0; i < kSliders; ++i) {
        const bool vertical = kScrollSpecs[i].id == kScrollVert;
        const u32 gadget = w.gadgets + i * ndk::Gadget_SIZEOF;
        const u32 pi = w.gadgets + kPropInfoAt + i * ndk::PropInfo_SIZEOF;
        const u32 flags = vertical ? kVertSliderFlags : kHorizSliderFlags;
        u32 hpot = 0;
        u32 vpot = 0;
        u32 hbody = ndk::MAXBODY;
        u32 vbody = ndk::MAXBODY;
        if (vertical) {
            vpot = slider_pot(w.travel_y, w.scroll_y);
            vbody = slider_body(w.travel_y, w.inner_height);
        } else {
            hpot = slider_pot(w.travel_x, w.scroll_x);
            hbody = slider_body(w.travel_x, w.inner_width);
        }
        // Only a slider that changes is drawn again.
        if (b.r16(pi + ndk::pi_HorizPot) == hpot && b.r16(pi + ndk::pi_VertPot) == vpot &&
            b.r16(pi + ndk::pi_HorizBody) == hbody && b.r16(pi + ndk::pi_VertBody) == vbody) {
            continue;
        }
        intuition_->new_modify_prop(gadget, w.window, flags, hpot, vpot, hbody, vbody, 1);
    }
}

void Workbench::scroll_by(u32 window_id, i32 dx, i32 dy) {
    DrawerWindow* found = find_window(window_id);
    if (found == nullptr) {
        return;
    }
    DrawerWindow& w = *found;
    const i32 old_x = w.scroll_x;
    const i32 old_y = w.scroll_y;
    w.scroll_x = std::max(w.scroll_x + dx, w.travel_x.first);
    w.scroll_y = std::max(w.scroll_y + dy, w.travel_y.first);
    update_scroll(w);
    if (w.scroll_x != old_x || w.scroll_y != old_y) {
        paint_window(w);
    }
}

// The view where the user has put the sliders. Intuition has drawn their
// knobs already, so they are not set again.
void Workbench::follow_sliders(u32 window_id) {
    DrawerWindow* found = find_window(window_id);
    if (found == nullptr || found->gadgets == 0) {
        return;
    }
    DrawerWindow& w = *found;
    Bus b(*machine_);
    const u32 vert = w.gadgets + kPropInfoAt;
    const u32 horiz = vert + ndk::PropInfo_SIZEOF;
    const u32 vpot = b.r16(vert + ndk::pi_VertPot);
    const u32 hpot = b.r16(horiz + ndk::pi_HorizPot);
    if (!b.ok()) {
        return;
    }
    const i32 x = scroll_of_pot(w.travel_x, hpot);
    const i32 y = scroll_of_pot(w.travel_y, vpot);
    if (x != w.scroll_x || y != w.scroll_y) {
        w.scroll_x = x;
        w.scroll_y = y;
        paint_window(w);
    }
}

u16 Workbench::scroll_gadget_id(u32 window_id, u32 address) const {
    const DrawerWindow* w = find_window(window_id);
    const u32 block = w != nullptr ? w->gadgets : 0;
    if (block == 0 || address < block) {
        return 0;
    }
    const u32 offset = address - block;
    if (offset % ndk::Gadget_SIZEOF != 0 || offset / ndk::Gadget_SIZEOF >= kScrollGadgets) {
        return 0;
    }
    return kScrollSpecs[offset / ndk::Gadget_SIZEOF].id;
}

u32 Workbench::scroll_gadget(u32 window_id, u16 id) const {
    const DrawerWindow* w = find_window(window_id);
    if (w == nullptr || w->gadgets == 0) {
        return 0;
    }
    for (u32 i = 0; i < kScrollGadgets; ++i) {
        if (kScrollSpecs[i].id == id) {
            return w->gadgets + i * ndk::Gadget_SIZEOF;
        }
    }
    return 0;
}

// A slider moved, by its knob or a click beside it, or an arrow pressed.
void Workbench::scroll_message(u32 window_id, u32 idcmp_class, u16 id) {
    if (id == kScrollVert || id == kScrollHoriz) {
        follow_sliders(window_id);
        // Once let go, the sliders no longer cover a view that was left.
        if (DrawerWindow* w = find_window(window_id);
            w != nullptr && idcmp_class == ndk::IDCMP_GADGETUP) {
            update_scroll(*w);
        }
    } else if (idcmp_class == ndk::IDCMP_GADGETDOWN) {
        // TODO: repeat while the arrow is held, once Intuition sends
        // IDCMP_INTUITICKS.
        const i32 dx = id == kScrollLeft ? -kScrollStep : (id == kScrollRight ? kScrollStep : 0);
        const i32 dy = id == kScrollUp ? -kScrollStep : (id == kScrollDown ? kScrollStep : 0);
        scroll_by(window_id, dx, dy);
    }
}

// The window's scroll gadgets, linked in kScrollSpecs order, with the
// sliders' PropInfos and knob images after them in the same block. The
// sliders look as thick across as each other on the screen: the
// horizontal one is as many pixels high as the vertical one is wide,
// times the pixels' width over their height, as far as the borders allow.
u32 Workbench::make_scroll_gadgets() {
    if (arrows_ == 0 && !build_arrow_images()) {
        return 0;
    }
    paint_arrow_images();
    const u32 block = exec_->alloc_mem(kScrollBlockBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 draw_info = intuition_->screen_draw_info(screen_);
    i32 res_x = draw_info != 0 ? static_cast<i32>(b.r16(draw_info + dri_ResolutionX)) : 0;
    i32 res_y = draw_info != 0 ? static_cast<i32>(b.r16(draw_info + dri_ResolutionY)) : 0;
    if (res_x <= 0 || res_y <= 0) {
        res_x = 1;
        res_y = 1;
    }
    i32 vert = kVertSliderRoom;
    i32 horiz = (vert * res_x + res_y / 2) / res_y;
    if (horiz > kHorizSliderRoom) {
        horiz = kHorizSliderRoom;
        vert = (horiz * res_y + res_x / 2) / res_x;
    }
    vert = vert < kMinSlider ? kMinSlider : (vert > kVertSliderRoom ? kVertSliderRoom : vert);
    horiz = horiz < kMinSlider ? kMinSlider : horiz;
    for (u32 i = 0; i < kScrollGadgets; ++i) {
        ScrollGadgetSpec spec = kScrollSpecs[i];
        if (spec.id == kScrollVert) {
            spec.left = static_cast<i16>(spec.left + (kVertSliderRoom - vert) / 2);
            spec.width = static_cast<i16>(vert);
        } else if (spec.id == kScrollHoriz) {
            spec.top = static_cast<i16>(spec.top + (kHorizSliderRoom - horiz) / 2);
            spec.height = static_cast<i16>(horiz);
        }
        const u32 gadget = block + i * ndk::Gadget_SIZEOF;
        const bool last = i + 1 == kScrollGadgets;
        b.w32(gadget + ndk::gg_NextGadget, last ? 0 : gadget + ndk::Gadget_SIZEOF);
        b.w16(gadget + ndk::gg_LeftEdge, static_cast<u16>(spec.left));
        b.w16(gadget + ndk::gg_TopEdge, static_cast<u16>(spec.top));
        b.w16(gadget + ndk::gg_Width, static_cast<u16>(spec.width));
        b.w16(gadget + ndk::gg_Height, static_cast<u16>(spec.height));
        b.w16(gadget + ndk::gg_Flags, spec.flags);
        b.w16(gadget + ndk::gg_Activation, spec.activation);
        b.w16(gadget + ndk::gg_GadgetID, spec.id);
        if (spec.arrow == kNoArrow) {
            const u32 pi = block + kPropInfoAt + i * ndk::PropInfo_SIZEOF;
            const bool vertical = spec.id == kScrollVert;
            b.w16(gadget + ndk::gg_GadgetType, ndk::GTYP_PROPGADGET);
            b.w32(gadget + ndk::gg_GadgetRender, block + kKnobAt + i * Image_SIZEOF);
            b.w32(gadget + ndk::gg_SpecialInfo, pi);
            b.w16(pi + ndk::pi_Flags, vertical ? kVertSliderFlags : kHorizSliderFlags);
            b.w16(pi + ndk::pi_HorizBody, ndk::MAXBODY);
            b.w16(pi + ndk::pi_VertBody, ndk::MAXBODY);
        } else {
            const u32 plain = arrows_ + (spec.arrow * 2u) * Image_SIZEOF;
            b.w16(gadget + ndk::gg_GadgetType, ndk::GTYP_BOOLGADGET);
            b.w32(gadget + ndk::gg_GadgetRender, plain);
            b.w32(gadget + ndk::gg_SelectRender, plain + Image_SIZEOF);
        }
    }
    if (!b.ok()) {
        exec_->free_mem(block, kScrollBlockBytes);
        return 0;
    }
    return block;
}

// The fuel gauge gadget of a volume window, linked after the scroll
// gadgets before the window opens so that Intuition makes the left border
// wide enough for it. Its box across the border is that of the screen's
// look. Its image is made once the window's size is known.
u32 Workbench::make_volume_gauge(u32 gadgets, i32 top, i32 height) {
    const u32 gauge = exec_->alloc_mem(ndk::Gadget_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (gauge == 0) {
        return 0;
    }
    if (height < kGaugeMinHeight) {
        height = 0;
    }
    Bus b(*machine_);
    const chrome::Style style =
        chrome::style_for_depth(b.r8(screen_ + ndk::sc_BitMap + ndk::bm_Depth));
    u32 last = gadgets;
    for (u32 i = 1; i < kScrollGadgets; ++i) {
        last = b.r32(last + ndk::gg_NextGadget);
    }
    b.w32(last + ndk::gg_NextGadget, gauge);
    b.w16(gauge + ndk::gg_LeftEdge, static_cast<u32>(chrome::fuel_gauge_left(style)));
    b.w16(gauge + ndk::gg_TopEdge, static_cast<u32>(top));
    b.w16(gauge + ndk::gg_Width, static_cast<u32>(chrome::fuel_gauge_width(style)));
    b.w16(gauge + ndk::gg_Height, static_cast<u32>(height));
    b.w16(gauge + ndk::gg_Flags, ndk::GFLG_GADGIMAGE | ndk::GFLG_GADGHNONE);
    b.w16(gauge + ndk::gg_Activation, ndk::GACT_LEFTBORDER);
    b.w16(gauge + ndk::gg_GadgetType, ndk::GTYP_BOOLGADGET);
    if (!b.ok()) {
        exec_->free_mem(gauge, ndk::Gadget_SIZEOF);
        return 0;
    }
    return gauge;
}

namespace {

// Where the gauge of a volume window sits: from two pixels below the
// window's inner top to its inner bottom. A window with fewer rows than
// kGaugeMinHeight there has no room for a gauge, which has no rows then.
struct GaugeBox {
    i32 top;
    i32 height;
};

GaugeBox gauge_box(Bus& b, u32 window) {
    const i32 border_top = static_cast<i32>(b.r8(window + ndk::wd_BorderTop));
    const i32 border_bottom = static_cast<i32>(b.r8(window + ndk::wd_BorderBottom));
    const i32 window_height = static_cast<i16>(b.r16(window + ndk::wd_Height));
    GaugeBox box;
    box.top = border_top + kGaugeInset;
    box.height = window_height - box.top - border_bottom;
    if (box.height < kGaugeMinHeight) {
        box.height = 0;
    }
    return box;
}

}

// Asks the volume how full it is, fits the gauge to the window and draws
// it.
void Workbench::layout_gauge(DrawerWindow& w) {
    if (w.gauge == 0) {
        return;
    }
    if (!dos_->volume_usage(w.path, w.gauge_total, w.gauge_used)) {
        w.gauge_total = 1;
        w.gauge_used = 1;
    }
    w.gauge_percent = w.gauge_total != 0
                          ? static_cast<u32>((static_cast<u64>(w.gauge_used) * 100) /
                                             w.gauge_total)
                          : 100;
    if (fit_gauge(w)) {
        intuition_->refresh_glist(w.gauge, w.window, 1);
    }
}

// Gives the gauge's gadget and image the rows the window has for them and
// paints the image for the share of the volume last asked for. A gauge that
// shrinks keeps its image's memory, so this takes none then. False when the
// window has no room for a gauge, whose gadget of no rows is not drawn.
// The planes of the screen's pens: its BitMap's depth, or 8 for a deep
// screen of a HOMBRE mode, which has 256 pens whatever its pixels hold.
u32 Workbench::pen_depth(Bus& b) const {
    const u32 bitmap = screen_ + ndk::sc_BitMap;
    return graphics_->deep(bitmap) != nullptr ? 8 : b.r8(bitmap + ndk::bm_Depth);
}

bool Workbench::fit_gauge(DrawerWindow& w) {
    Bus b(*machine_);
    const u32 depth = pen_depth(b);
    if (!b.ok() || depth == 0 || depth > 8) {
        return false;
    }
    const GaugeBox box = gauge_box(b, w.window);
    const u32 bytes = Image_SIZEOF + kGaugeRowBytes * static_cast<u32>(box.height) * depth;
    if (box.height != 0 && (w.gauge_image == 0 || bytes > w.gauge_bytes)) {
        const u32 image = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (image == 0) {
            return false;
        }
        if (w.gauge_image != 0) {
            exec_->free_mem(w.gauge_image, w.gauge_bytes);
        }
        w.gauge_image = image;
        w.gauge_bytes = bytes;
        b.w32(image + im_ImageData, image + Image_SIZEOF);
        b.w32(w.gauge + ndk::gg_GadgetRender, image);
    }
    w.gauge_height = box.height;
    w.gauge_depth = depth;
    b.w16(w.gauge + ndk::gg_TopEdge, static_cast<u32>(box.top));
    b.w16(w.gauge + ndk::gg_Height, static_cast<u32>(box.height));
    if (box.height == 0) {
        return false;
    }
    b.w16(w.gauge_image + im_Width, b.r16(w.gauge + ndk::gg_Width));
    b.w16(w.gauge_image + im_Height, static_cast<u32>(box.height));
    b.w16(w.gauge_image + im_Depth, depth);
    b.w8(w.gauge_image + im_PlanePick, (1u << depth) - 1);
    fill_gauge_image(w);
    return b.ok();
}

// Intuition sized the window and drew its gadgets, the gauge as high as it
// was. A gauge that reaches past the window's new inner bottom was drawn
// through the bottom border and the gadgets there, so it is made to fit
// and the borders and their gadgets are drawn again, all before the screen
// shows the window. A gauge with room to grow is left to the window's
// IDCMP_NEWSIZE. The paint the resize cut off is lost here once, so the
// held size only ever comes down.
void Workbench::window_sized(void* ctx, u32 window) {
    Workbench& self = *static_cast<Workbench*>(ctx);
    DrawerWindow* w =
        self.windows_.find_if([&](const DrawerWindow& d) { return d.window == window; });
    if (w == nullptr) {
        return;
    }
    Bus b(*self.machine_);
    const i32 width = static_cast<i16>(b.r16(window + ndk::wd_Width));
    const i32 height = static_cast<i16>(b.r16(window + ndk::wd_Height));
    const i32 inner_width = width - static_cast<i32>(b.r8(window + ndk::wd_BorderLeft)) -
                            static_cast<i32>(b.r8(window + ndk::wd_BorderRight));
    const i32 inner_height = height - static_cast<i32>(b.r8(window + ndk::wd_BorderTop)) -
                             static_cast<i32>(b.r8(window + ndk::wd_BorderBottom));
    w->painted_width = std::min(w->painted_width, inner_width);
    w->painted_height = std::min(w->painted_height, inner_height);
    if (w->gauge == 0 || w->gauge_image == 0) {
        return;
    }
    if (gauge_box(b, window).height >= w->gauge_height) {
        return;
    }
    self.fit_gauge(*w);
    self.intuition_->refresh_window_frame(window);
    self.intuition_->refresh_glist(b.r32(window + ndk::wd_FirstGadget), window, -1);
}

// The gauge's image in the look of the screen's depth, for the window as it
// is now, active or not.
void Workbench::fill_gauge_image(DrawerWindow& w) {
    Bus b(*machine_);
    const u32 data = b.r32(w.gauge_image + im_ImageData);
    chrome::FuelGauge gauge;
    gauge.width = static_cast<i32>(b.r16(w.gauge_image + im_Width));
    gauge.height = w.gauge_height;
    gauge.filled = chrome::fuel_gauge_filled(w.gauge_height, w.gauge_used, w.gauge_total);
    gauge.active = intuition_->active_window() == w.window;
    gauge.style = chrome::style_for_depth(w.gauge_depth);
    gauge.skin = chrome::skin_for_depth(w.gauge_depth);
    gauge.depth = w.gauge_depth;
    sysimage::read_pens(b, intuition_->screen_draw_info(screen_), gauge.pens.pen);
    const u32 height = static_cast<u32>(w.gauge_height);
    const u32 plane_bytes = kGaugeRowBytes * height;
    for (u32 y = 0; y < height; ++y) {
        u32 bits[8]{};
        for (i32 x = 0; x < gauge.width; ++x) {
            const u32 pen = chrome::fuel_gauge_pen(gauge, x, static_cast<i32>(y));
            for (u32 plane = 0; plane < w.gauge_depth; ++plane) {
                if ((pen & (1u << plane)) != 0) {
                    bits[plane] |= 0x8000u >> x;
                }
            }
        }
        for (u32 plane = 0; plane < w.gauge_depth; ++plane) {
            b.w16(data + plane * plane_bytes + y * kGaugeRowBytes, bits[plane]);
        }
    }
}

// The fuel gauges whose volume's share of used blocks changed since they
// were drawn.
void Workbench::refresh_gauges() {
    // A patch run by a gauge may close a window: the ids are walked.
    std::vector<u32> ids;
    for (const DrawerWindow& w : windows_) {
        ids.push_back(w.id);
    }
    for (const u32 id : ids) {
        DrawerWindow* w = find_window(id);
        if (w == nullptr || w->gauge == 0) {
            continue;
        }
        u32 total = 0;
        u32 used = 0;
        if (!dos_->volume_usage(w->path, total, used)) {
            continue;
        }
        const u32 percent = total != 0
                                ? static_cast<u32>((static_cast<u64>(used) * 100) / total)
                                : 100;
        if (percent != w->gauge_percent) {
            layout_gauge(*w);
        }
    }
}

// The images of the four arrow buttons, plain and pressed, which every
// window's arrows share. They stay as long as the library, with room for
// the deepest screen, and take the look of the screen's depth and pens
// each time a window gets them.
bool Workbench::build_arrow_images() {
    const u32 data_bytes = kArrowPlaneBytes * kMaxArrowDepth;
    const u32 block_bytes = kArrowImages * (Image_SIZEOF + data_bytes);
    const u32 block = exec_->alloc_mem(block_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return false;
    }
    arrows_ = block;
    arrow_depth_ = 0;
    return true;
}

// Paints the arrow images for the screen as it is now, unless they already
// show its depth and pens. A screen mode change closes every window first,
// so no window shows the images while they change.
void Workbench::paint_arrow_images() {
    Bus b(*machine_);
    const u32 draw_info = intuition_->screen_draw_info(screen_);
    u32 depth = draw_info != 0 ? b.r16(draw_info + dri_Depth) : 2;
    if (depth == 0 || !b.ok()) {
        depth = 2;
    }
    depth = depth > kMaxArrowDepth ? kMaxArrowDepth : depth;
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(b, draw_info, drawinfo.pen);
    const chrome::Skin skin = chrome::skin_for_depth(depth);
    bool same = depth == arrow_depth_ && skin == arrow_skin_;
    for (u32 i = 0; same && i < sysimage::kPenCount; ++i) {
        same = drawinfo.pen[i] == arrow_pens_.pen[i];
    }
    if (same) {
        return;
    }
    const u32 data_bytes = kArrowPlaneBytes * kMaxArrowDepth;
    const u32 data_at = arrows_ + kArrowImages * Image_SIZEOF;
    u8 pens[kArrowWidth * kArrowMaxHeight];
    for (u32 i = 0; i < kArrowImages; ++i) {
        const chrome::Arrow arrow = static_cast<chrome::Arrow>(i / 2);
        const bool pressed = (i & 1) != 0;
        const bool vertical = arrow == chrome::Arrow::Up || arrow == chrome::Arrow::Down;
        const i32 height = vertical ? 10 : kArrowMaxHeight;
        chrome::paint_arrow_button(pens, kArrowWidth, height, arrow, pressed, skin, depth,
                                   drawinfo, true);
        const u32 image = arrows_ + i * Image_SIZEOF;
        const u32 data = data_at + i * data_bytes;
        b.w16(image + im_Width, static_cast<u32>(kArrowWidth));
        b.w16(image + im_Height, static_cast<u32>(height));
        b.w16(image + im_Depth, depth);
        b.w32(image + im_ImageData, data);
        b.w8(image + im_PlanePick, (1u << depth) - 1);
        const u32 plane_bytes = static_cast<u32>(height) * kArrowRowBytes;
        for (u32 plane = 0; plane < depth; ++plane) {
            for (i32 y = 0; y < height; ++y) {
                u32 bits = 0;
                for (i32 x = 0; x < kArrowWidth; ++x) {
                    if ((pens[y * kArrowWidth + x] & (1u << plane)) != 0) {
                        bits |= 0x8000u >> x;
                    }
                }
                b.w16(data + plane * plane_bytes + static_cast<u32>(y) * kArrowRowBytes, bits);
            }
        }
    }
    if (b.ok()) {
        arrow_depth_ = depth;
        arrow_skin_ = skin;
        arrow_pens_ = drawinfo;
    }
}

void Workbench::redraw_all() {
    // A window a patch closed while another drew is gone from the list, so
    // the ids are walked, not the records.
    std::vector<u32> ids;
    for (const DrawerWindow& w : windows_) {
        ids.push_back(w.id);
    }
    for (const u32 id : ids) {
        draw_window(id);
    }
}

// The labels take their size from the icon font: the unplaced icons take
// their cells again and every window draws its labels in the new one.
void Workbench::relayout_labels() {
    const DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        return;
    }
    place_root_icons(*root);
    for (DrawerWindow& w : windows_) {
        if (w.id != kRootWindow) {
            lay_out(w);
        }
    }
    redraw_all();
}

void Workbench::refresh_title() {
    const DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        return;
    }
    if (title_buffer_ == 0) {
        title_buffer_ = exec_->alloc_mem(kScreenTitleBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        root = find_window(kRootWindow);
        if (title_buffer_ == 0 || root == nullptr) {
            return;
        }
    }
    char figure[24];
    char text[kScreenTitleBytes];
    u32 at = 0;
    auto put = [&](const char* part) {
        for (u32 i = 0; part[i] != '\0' && at + 1 < sizeof text; ++i) {
            text[at++] = part[i];
        }
    };
    put("Hombre Workbench  ");
    const u32 chip = exec_->avail_mem(ndk::MEMF_CHIP);
    format_memory(figure, sizeof figure, chip);
    put(figure);
    put(" graphics mem  ");
    const u32 other = exec_->avail_mem(ndk::MEMF_FAST);
    // A patch on AvailMem may take the other memory away, and give it back.
    if ((other == 0) != no_other_mem_) {
        no_other_mem_ = other == 0;
        LogLine().text("workbench: title other mem ").text(no_other_mem_ ? "0" : "back").send();
    }
    // The memory past the guest counts as other memory; a patch that takes
    // the other memory away takes it too.
    u64 other_bytes = 0;
    if (other != 0) {
        other_bytes = u64{other} + exec_->high_figures().available();
    }
    format_memory(figure, sizeof figure, other_bytes);
    put(figure);
    put(" other mem");
    text[at] = '\0';
    Bus b(*machine_);
    for (u32 i = 0; i <= at; ++i) {
        b.w8(title_buffer_ + i, static_cast<u8>(text[i]));
    }
    // A patch on AvailMem may have closed the window.
    root = find_window(kRootWindow);
    if (b.ok() && root != nullptr) {
        intuition_->set_window_titles(root->window, 0xFFFFFFFF, title_buffer_);
    }
}

}
