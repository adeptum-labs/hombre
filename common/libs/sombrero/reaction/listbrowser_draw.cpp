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

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "../../raster.hpp"
#include "../../raster_text.hpp"
#include "listbrowser.hpp"

#include <algorithm>

// What listbrowser.gadget looks like: where the rows and the bars are, and
// what is in the cells. Images and hooks may run a program's code, so they
// are drawn last, when core is done and nothing is held on to.

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Canvas;
using sombrero::Cell;
using sombrero::Frame;
using sombrero::ListSource;

namespace {

constexpr i32 kPad = 2;     // as core leaves it beside a cell's contents
constexpr i32 kStep = 12;   // between generations
constexpr i32 kMark = 11;   // the arrow before a node with children
constexpr i32 kCheckWidth = 14;
constexpr i32 kCheckHeight = 11;
constexpr i32 kAfter = 4;
constexpr u32 kStyles = FSF_UNDERLINED | FSF_BOLD | FSF_ITALIC;

bool empty(const Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }

Rect cut(const Rect& a, const Rect& b) {
    return Rect{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1),
                std::min(a.y1, b.y1)};
}

bool inside_of(const Rect& r, const Rect& room) {
    return r.x0 >= room.x0 && r.x1 <= room.x1 && r.y0 >= room.y0 && r.y1 <= room.y1;
}

i32 placed(i32 from, i32 to, i32 size, bool middle, bool end) {
    const i32 rest = to - from + 1 - size;
    return from + (middle ? rest / 2 : end ? rest : 0);
}

// Keeps drawing in the RastPort's layer to a rectangle for as long as this
// lives, inside the region the layer has.
class CellClip {
public:
    CellClip(Bus& b, Exec& exec, u32 rp, const Rect& to) : b_(b), exec_(exec) {
        layer_ = b.r32(rp + rp_Layer);
        old_ = layer_ != 0 ? b.r32(layer_ + ly_ClipRegion) : 0;
        if (layer_ == 0 || !b.ok()) {
            return;
        }
        NothrowArray<Rect> parts;
        if (old_ == 0) {
            (void)parts.push_back(to);
        } else {
            const i32 x = word(b, old_ + rg_bounds);
            const i32 y = word(b, old_ + rg_bounds + 2);
            ListLoop loop;
            for (u32 at = b.r32(old_ + rg_RegionRectangle); at != 0 && b.ok() && !loop.met(at);
                 at = b.r32(at + rr_Next)) {
                const u32 bounds = at + rr_bounds;
                const Rect part = cut(to, Rect{x + word(b, bounds), y + word(b, bounds + 2),
                                               x + word(b, bounds + 4),
                                               y + word(b, bounds + 6)});
                if (!empty(part) && !parts.push_back(part)) {
                    return;
                }
            }
        }
        if (parts.empty()) {
            return;
        }
        bytes_ = Region_SIZEOF + parts.size() * RegionRectangle_SIZEOF;
        region_ = exec.alloc_mem(bytes_, MEMF_PUBLIC | MEMF_CLEAR);
        if (region_ == 0) {
            return;
        }
        put(region_ + rg_bounds, to, 0, 0);
        u32 before = region_ + rg_RegionRectangle;
        for (u32 i = 0; i < parts.size(); ++i) {
            const u32 at = region_ + Region_SIZEOF + i * RegionRectangle_SIZEOF;
            b.w32(before, at);
            b.w32(at + rr_Prev, before);
            put(at + rr_bounds, parts[i], to.x0, to.y0);
            before = at;
        }
        b.w32(layer_ + ly_ClipRegion, region_);
    }
    ~CellClip() {
        if (region_ != 0) {
            // A program's code may have put another region there meanwhile.
            if (b_.r32(layer_ + ly_ClipRegion) == region_) {
                b_.w32(layer_ + ly_ClipRegion, old_);
            }
            exec_.free_mem(region_, bytes_);
        }
    }
    CellClip(const CellClip&) = delete;
    CellClip& operator=(const CellClip&) = delete;
    // False when there is nothing to draw in, or no way to keep to it.
    bool ok() const { return region_ != 0; }

private:
    void put(u32 at, const Rect& r, i32 x, i32 y) {
        b_.w16(at, static_cast<u32>(r.x0 - x));
        b_.w16(at + 2, static_cast<u32>(r.y0 - y));
        b_.w16(at + 4, static_cast<u32>(r.x1 - x));
        b_.w16(at + 6, static_cast<u32>(r.y1 - y));
    }

    Bus& b_;
    Exec& exec_;
    u32 layer_ = 0;
    u32 old_ = 0;
    u32 region_ = 0;
    u32 bytes_ = 0;
};

bool is_delimiter(u8 c) { return c == ' ' || c == '\n' || c == '\t'; }

}

// --- the source of core's list ----------------------------------------------------------

void ListBrowser::bind(Record& r) {
    static constexpr auto of = [](void* ctx) -> Record& { return *static_cast<Record*>(ctx); };
    ListSource source;
    source.ctx = &r;
    source.rows = [](void* ctx) { return of(ctx).rows.size(); };
    source.height = [](void* ctx, u32 row) {
        const Record& r = of(ctx);
        return r.owner->row_height(r, row);
    };
    source.flags = [](void* ctx, u32 row, u32& flags) {
        const Record& r = of(ctx);
        const lb::Node n = r.owner->store_.node(r.rows[row].node);
        flags = (n.selected && (r.multi || r.show_selected) ? sombrero::kRowChosen : 0u) |
                (n && !n.fixed() ? 0u : sombrero::kRowFixed);
        for (const Drawing* d = r.owner->drawings_; d != nullptr; d = d->next) {
            if (d->task == r.owner->exec_->this_task()) {
                flags |= d->disabled ? sombrero::kRowDisabled : 0u;
                break;
            }
        }
        return true;
    };
    source.choose = [](void* ctx, u32 row, bool on) {
        Record& r = of(ctx);
        const Row at = r.rows[row];
        r.owner->store_.set_selected(at.node, on);
        if (on) {
            r.selected = static_cast<i32>(at.index);
            r.selected_node = at.node;
        }
        return true;
    };
    source.cell = [](void* ctx, u32 row, u32 column, Cell& cell) {
        const Record& r = of(ctx);
        return r.owner->look_of_cell(r, row, column, cell);
    };
    source.paint_cell = [](void* ctx, const Canvas& canvas, const Rect& room, u32 row, u32 column,
                           bool chosen) {
        const Record& r = of(ctx);
        for (Drawing* d = r.owner->drawings_; d != nullptr; d = d->next) {
            if (d->task == r.owner->exec_->this_task()) {
                r.owner->paint_cell(r, *d, canvas, room, row, column, chosen);
                break;
            }
        }
        return true;
    };
    r.view.set_source(source);
}

// --- sizes ----------------------------------------------------------------------------

i32 ListBrowser::least_row_height(const Record& r) const {
    return r.font.height + r.spacing + (r.lines ? 1 : 0);
}

bool ListBrowser::text_of(const lb::NodeCell& cell, sombrero::Chars& out) const {
    if (cell.text != 0) {
        Bus b(*machine_);
        return read_text(b, cell.text, out);
    }
    if (cell.integer == 0) {
        return false;
    }
    u8 digits[12];
    u32 at = sizeof digits;
    const i64 number = store_.number(cell);
    for (u64 left = static_cast<u64>(number < 0 ? -number : number);
         left != 0 || at == sizeof digits; left /= 10) {
        digits[--at] = static_cast<u8>('0' + left % 10);
    }
    if (number < 0) {
        digits[--at] = '-';
    }
    return out.copy(digits + at, sizeof digits - at);
}

template <typename F>
void ListBrowser::each_line(const Record& r, const sombrero::Chars& chars, i32 width,
                            F with) const {
    u32 at = 0;
    while (at < chars.size()) {
        const u32 left = chars.size() - at;
        u32 fits = std::max(1u, graphics_->text_fit(r.font.id, chars.data() + at, left, width));
        fits = std::min(fits, left);
        u32 length = fits;
        u32 newline = 0;
        while (newline < fits && chars[at + newline] != '\n') {
            ++newline;
        }
        if (newline < fits) {
            length = newline;
        } else if (fits < left && !is_delimiter(chars[at + fits])) {
            while (length > 0 && !is_delimiter(chars[at + length - 1])) {
                --length;
            }
            // A word wider than the column is broken.
            length = length == 0 ? fits : length - 1;
        }
        if (!with(at, length)) {
            return;
        }
        at += length;
        at += at < chars.size() && is_delimiter(chars[at]) ? 1 : 0;
    }
}

ListBrowser::Lead ListBrowser::lead_of(const Record& r, const lb::Node& n) const {
    Lead out;
    if (r.hierarchical) {
        out.mark = std::min(n.generation - 1, 0x7FFF / kStep) * kStep;
        i32 wide = kMark;
        for (const u32 image : {r.show_image, r.hide_image, r.leaf_image}) {
            Bus b(*machine_);
            wide = image != 0 ? std::max(wide, word(b, image + ig_Width)) : wide;
        }
        out.content = out.mark + wide + kAfter;
    }
    if (n.check_box) {
        i32 wide = kCheckWidth;
        for (const u32 image : {r.check_image, r.uncheck_image}) {
            Bus b(*machine_);
            wide = image != 0 ? std::max(wide, word(b, image + ig_Width)) : wide;
        }
        out.check = out.content;
        out.content += wide + kAfter;
    }
    return out;
}

i32 ListBrowser::row_height(const Record& r, u32 row) const {
    const lb::Node n = store_.node(r.rows[row].node);
    i32 high = r.font.height;
    if (n.check_box) {
        high = std::max(high, kCheckHeight);
    }
    const u32 columns = std::min(n.columns, r.view.column_count());
    for (u32 i = 0; i < columns; ++i) {
        const lb::NodeCell cell = store_.cell(n, i);
        if (cell.hook != 0) {
            high = std::max(high, cell.hook_height);
        } else if (cell.image != 0) {
            Bus b(*machine_);
            const i32 image = word(b, cell.image + ig_Height);
            high = std::max(high, b.ok() ? image : 0);
        } else if (cell.wraps && r.wraps && cell.text != 0) {
            const sombrero::Column& c = r.view.column(i);
            const i32 width = c.x1 - c.x0 + 1 - 2 * kPad - (c.line ? 1 : 0) -
                              (i == 0 ? lead_of(r, n).content : 0);
            sombrero::Chars chars;
            i32 lines = 0;
            if (text_of(cell, chars)) {
                each_line(r, chars, std::max(1, width), [&](u32, u32) {
                    return ++lines < sombrero::kNoLimit / std::max(1, r.font.height);
                });
            }
            high = std::max(high, lines * r.font.height);
        }
    }
    return std::min(high + r.spacing + (r.lines ? 1 : 0), sombrero::kNoLimit);
}

i32 ListBrowser::width_of_cell(const Record& r, const lb::NodeCell& cell) const {
    if (cell.image != 0) {
        Bus b(*machine_);
        const i32 width = word(b, cell.image + ig_Width);
        return b.ok() ? std::max(0, width) : 0;
    }
    sombrero::Chars chars;
    return text_of(cell, chars) ? static_cast<i32>(graphics_->text_width(r.font.id, chars.data(),
                                                                         chars.size())) +
                                      ((cell.style & FSF_BOLD) != 0 ? 1 : 0)
                                : 0;
}

ListBrowser::Bars ListBrowser::lay(Bus& b, Record& r, u32 object, u32 info) {
    Bars out;
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    r.font = font_of(b, *graphics_, r.common.font, draw_info);
    Rect room = inside(box, r.borderless ? Frame::None
                            : r.common.read_only ? Frame::Display
                                                 : Frame::Field);
    if (!b.ok() || empty(box) || empty(room)) {
        return out;
    }
    constexpr i32 kThick = sombrero::kScrollThick;
    const bool upright = r.upright_bar && width_of(room) > 2 * kThick;
    const bool level = r.level_bar && height_of(room) > 2 * kThick;
    out.upright.box = upright ? Rect{room.x1 - kThick + 1, room.y0, room.x1,
                                     room.y1 - (level ? kThick : 0)}
                              : Rect{0, 0, -1, -1};
    out.level.box = level ? Rect{room.x0, room.y1 - kThick + 1, room.x1 - (upright ? kThick : 0),
                                 room.y1}
                          : Rect{0, 0, -1, -1};
    out.level.upright = false;
    room.x1 -= upright ? kThick : 0;
    room.y1 -= level ? kThick : 0;

    View& view = r.view;
    view.set_font(r.font);
    view.set_striped(r.striped);
    view.set_lines(r.lines);
    view.set_choosing(r.common.read_only ? sombrero::Choosing::None
                      : r.multi          ? sombrero::Choosing::Many
                                         : sombrero::Choosing::One);
    if (r.list == 0) {
        return out;
    }
    fresh(r);
    if (r.fit) {
        r.fit = false;
        fit_columns(r);
    }
    view.set_titles(r.show_titles);
    view.set_width(r.virtual_width);
    view.set_box(room);
    if (const u32 cursor = std::exchange(r.want_cursor, kNone); cursor != kNone) {
        view.set_current(row_of_index(r, cursor));
    }
    if (const u32 top = std::exchange(r.want_top, kNone); top != kNone) {
        view.set_top(top);
    }
    if (const u32 index = std::exchange(r.want_visible, kNone); index != kNone) {
        view.show_row(row_of_index(r, index));
    }
    if (const i32 left = std::exchange(r.want_left, -1); left >= 0) {
        view.set_left(left);
    }
    out.upright.range = {view.top(), view.shown(), r.rows.size()};
    out.level.range = {static_cast<u32>(view.left()), static_cast<u32>(width_of(room)),
                       static_cast<u32>(view.content_width())};
    return out;
}

// --- drawing ------------------------------------------------------------------------------

bool ListBrowser::look_of_cell(const Record& r, u32 row, u32 column, Cell& out) const {
    const lb::NodeCell cell = store_.cell(store_.node(r.rows[row].node), column);
    out.picture = true;
    out.ground = r.striped ? -1 : cell.ground_pen;
    out.chosen_ground = cell.fill_pen;
    return true;
}

void ListBrowser::paint_text(const Record& r, u32 rp, const Canvas& canvas, const Rect& room,
                             const Rect& content, const lb::NodeCell& cell, u8 pen) {
    sombrero::Chars chars;
    if (!text_of(cell, chars) || chars.empty()) {
        return;
    }
    const sombrero::Font font = r.font;
    const chrome::Surface& surface = canvas.surface;
    const bool wraps = cell.wraps && r.wraps && cell.text != 0;
    i32 lines = wraps ? 0 : 1;
    if (wraps) {
        each_line(r, chars, std::max(1, width_of(content)),
                  [&](u32, u32) { return ++lines < 0x7FFF; });
    }
    i32 y = placed(content.y0, content.y1, lines * font.height, cell.vertical == LRJ_CENTER,
                   cell.vertical == LRJ_BOTTOM);
    y = std::max(y, content.y0);
    const auto line = [&](u32 first, u32 length) {
        const u8* at = chars.data() + first;
        const i32 wide = surface.text_width(surface.ctx, font.id, at, length);
        i32 x = wide >= width_of(content)
                    ? content.x0
                    : placed(content.x0, content.x1, wide, cell.justify == LCJ_CENTER,
                             cell.justify == LCJ_RIGHT);
        // Scrolled sideways, it begins with the first character that is
        // wholly inside.
        while (x < room.x0 && length > 0) {
            x += std::max(1, surface.text_width(surface.ctx, font.id, at, 1));
            ++at;
            --length;
        }
        const u32 shown = length != 0 && x <= room.x1
                              ? surface.text_fit(surface.ctx, font.id, at, length, room.x1 - x + 1)
                              : 0;
        const u32 style = cell.style & kStyles;
        if (shown != 0 && style == 0) {
            surface.text(surface.ctx, font.id, x, y + font.baseline, pen, at, shown);
        } else if (shown != 0) {
            Bus b(*machine_);
            graphics_->set_pens(rp, pen, 0, JAM1);
            b.w16(rp + rp_cp_x, static_cast<u32>(x));
            b.w16(rp + rp_cp_y, static_cast<u32>(y + font.baseline));
            graphics_->styled_text_in(rp, font.id, raster::TextStyle{0, style}, at, shown);
        }
        y += font.height;
        return y + font.height - 1 <= room.y1;
    };
    if (y + font.height - 1 > room.y1) {
        return;
    }
    if (wraps) {
        each_line(r, chars, std::max(1, width_of(content)), line);
    } else {
        line(0, chars.size());
    }
}

void ListBrowser::paint_cell(const Record& r, Drawing& d, const Canvas& canvas, const Rect& room,
                             u32 row, u32 column, bool chosen) {
    const lb::Node n = store_.node(r.rows[row].node);
    if (!n) {
        return;
    }
    const lb::NodeCell cell = store_.cell(n, column);
    const sombrero::Column& c = r.view.column(column);
    const i32 left = r.view.column_left(column) + kPad;
    Rect content{left, room.y0, left + c.x1 - c.x0 - 2 * kPad - (c.line ? 1 : 0), room.y1};
    const u8 pen = d.disabled ? row_text_pen(canvas, chosen, true)
                   : cell.text_pen >= 0 && (!chosen || cell.fill_pen >= 0)
                       ? static_cast<u8>(cell.text_pen)
                       : row_text_pen(canvas, chosen, false);
    // An image is drawn later, and again nothing is held on to.
    const auto picture = [&](u32 image, const Rect& in, bool middle, bool end, u32 vertical) {
        Bus b(*machine_);
        const i32 wide = word(b, image + ig_Width);
        const i32 high = word(b, image + ig_Height);
        if (!b.ok() || wide <= 0 || high <= 0) {
            return;
        }
        const i32 x = wide >= width_of(in) ? in.x0 : placed(in.x0, in.x1, wide, middle, end);
        const i32 y = placed(in.y0, in.y1, high, vertical == LRJ_CENTER, vertical == LRJ_BOTTOM);
        (void)d.pictures.push_back(Picture{n.at, image, false, chosen, d.disabled,
                                           Rect{x, y, x + wide - 1, y + high - 1}, room});
    };
    if (column == 0) {
        const Lead lead = lead_of(r, n);
        const auto part = [&](i32 from, i32 to, i32 high) {
            const i32 y = placed(room.y0, room.y1, high, true, false);
            return Rect{left + from, y, left + to - kAfter - 1, y + high - 1};
        };
        if (lead.mark >= 0) {
            const Rect at = part(lead.mark, lead.check >= 0 ? lead.check : lead.content,
                                 std::min(kMark, height_of(room)));
            const bool parent = (n.flags & LBFLG_HASCHILDREN) != 0;
            const bool open = (n.flags & LBFLG_SHOWCHILDREN) != 0;
            if (const u32 own = !parent ? r.leaf_image : open ? r.hide_image : r.show_image;
                own != 0) {
                picture(own, Rect{at.x0, room.y0, at.x1, room.y1}, true, false, LRJ_CENTER);
            } else if (parent && inside_of(at, room)) {
                paint_arrow(canvas, at, open ? chrome::Arrow::Down : chrome::Arrow::Right, pen);
            }
        }
        if (lead.check >= 0) {
            const Rect at = part(lead.check, lead.content, std::min(kCheckHeight, height_of(room)));
            if (const u32 own = n.checked ? r.check_image : r.uncheck_image; own != 0) {
                picture(own, Rect{at.x0, room.y0, at.x1, room.y1}, true, false, LRJ_CENTER);
            } else if (inside_of(at, room)) {
                paint_check(canvas, at, sombrero::State{n.checked, d.disabled, false});
            }
        }
        content.x0 += lead.content;
    }
    const Rect seen = cut(room, content);
    if (empty(seen)) {
        return;
    }
    if (cell.hook != 0) {
        (void)d.pictures.push_back(
            Picture{n.at, cell.hook, true, chosen, d.disabled, content, seen});
    } else if (cell.image != 0) {
        const u32 image = chosen && cell.sel_image != 0 ? cell.sel_image : cell.image;
        picture(image, content, cell.justify == LCJ_CENTER, cell.justify == LCJ_RIGHT,
                cell.vertical);
    } else {
        paint_text(r, d.rp, canvas, seen, content, cell, pen);
    }
}

void ListBrowser::paint_pictures(Bus& b, u32 object, u32 rp, u32 draw_info,
                                 const NothrowArray<Picture>& pictures) {
    const Record* r = records_.find(object);
    const u32 list = r != nullptr ? r->list : 0;
    for (const Picture& p : pictures) {
        r = records_.find(object);
        if (r == nullptr || r->list != list || !store_.node(p.node) || !b.ok()) {
            return;
        }
        const Rect seen = cut(p.place, p.room);
        if (empty(seen)) {
            continue;
        }
        if (p.hook) {
            const u32 msg = exec_->alloc_mem(LBDrawMsg_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
            const CellClip clip(b, *exec_, rp, seen);
            if (msg != 0) {
                b.w32(msg, LB_DRAW);
                b.w32(msg + lbdm_RastPort, rp);
                b.w32(msg + lbdm_DrawInfo, draw_info);
                b.w16(msg + lbdm_Bounds, static_cast<u32>(p.place.x0));
                b.w16(msg + lbdm_Bounds + 2, static_cast<u32>(p.place.y0));
                b.w16(msg + lbdm_Bounds + 4, static_cast<u32>(p.place.x1));
                b.w16(msg + lbdm_Bounds + 6, static_cast<u32>(p.place.y1));
                b.w32(msg + lbdm_State, p.chosen ? LBR_SELECTED : LBR_NORMAL);
                call_hook(boopsi(), p.what, p.node, msg);
                exec_->free_mem(msg, LBDrawMsg_SIZEOF);
            }
            continue;
        }
        const auto draw = [&] {
            intuition_->draw_image_state(rp, p.what, p.place.x0 - word(b, p.what + ig_LeftEdge),
                                         p.place.y0 - word(b, p.what + ig_TopEdge),
                                         p.disabled ? IDS_DISABLED
                                         : p.chosen ? IDS_SELECTED
                                                    : IDS_NORMAL,
                                         draw_info);
        };
        if (inside_of(p.place, p.room)) {
            draw();
        } else if (const CellClip clip(b, *exec_, rp, seen); clip.ok()) {
            draw();
        }
    }
}

void ListBrowser::render(Bus& b, u32 object, u32 msg) {
    Record* const r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool whole = b.r32(msg + gpr_Redraw) != GREDRAW_UPDATE;
    const Rect box = gadget_box(b, object, info);
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    if (r == nullptr || !b.ok() || empty(box)) {
        return;
    }
    const Bars bars = lay(b, *r, object, info);
    const u32 first = std::exchange(r->first, kNone);
    const u32 last = std::exchange(r->last, kNone);
    Drawing drawing;
    drawing.task = exec_->this_task();
    drawing.rp = rp;
    drawing.disabled = disabled;
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const Canvas& canvas = painter.canvas();
        const sombrero::State state{false, disabled, false};
        const Frame frame = r->borderless          ? Frame::None
                            : r->common.read_only ? Frame::Display
                                                  : Frame::Field;
        if (whole) {
            paint_frame(canvas, frame, box, state, false);
        }
        drawing.next = drawings_;
        drawings_ = &drawing;
        if (r->list == 0) {
            paint_fill(canvas, inside(box, frame), pen_of(canvas, sombrero::Role::Ground));
        } else if (whole || first == kNone) {
            r->view.paint(canvas);
        } else {
            r->view.paint_rows(canvas, first, last);
        }
        for (Drawing** at = &drawings_; *at != nullptr; at = &(*at)->next) {
            if (*at == &drawing) {
                *at = drawing.next;
                break;
            }
        }
        // Text may have been drawn by a program's patch.
        if (records_.find(object) != r) {
            return;
        }
        if (r->focus && r->list != 0) {
            if (const Rect at = r->view.row_box(r->view.current()); !empty(at)) {
                paint_frame(canvas, Frame::Focus, at, {}, false);
            }
        }
        if (whole || first == kNone) {
            const auto bar = [&](const sombrero::ScrollBar& bar, Bar which) {
                if (!empty(bar.box)) {
                    paint_scrollbar(canvas, bar,
                                    r->held == Held::Bar && r->bar == which
                                        ? r->part
                                        : sombrero::ScrollBar::Part::None,
                                    state, false);
                }
            };
            bar(bars.upright, Bar::Upright);
            bar(bars.level, Bar::Level);
            if (whole && !empty(bars.upright.box) && !empty(bars.level.box)) {
                paint_fill(canvas, Rect{bars.upright.box.x0, bars.level.box.y0,
                                        bars.upright.box.x1, bars.level.box.y1},
                           pen_of(canvas, sombrero::Role::Ground));
            }
        }
    }
    paint_pictures(b, object, rp, draw_info, drawing.pictures);
    draw_editor(b, object, info, rp);
}

void ListBrowser::update(Bus& b, u32 object, u32 info, u32 how) {
    const u32 rp = info != 0 ? b.r32(info + gi_RastPort) : 0;
    if (!b.ok() || rp == 0 || !shown(object)) {
        return;
    }
    const u32 msg[] = {GM_RENDER, info, rp, how};
    boopsi().send(boopsi().class_of(object), object, msg, 4);
}

}
