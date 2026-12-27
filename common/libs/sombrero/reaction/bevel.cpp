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

#include "bevel.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Edges;
using sombrero::Frame;

namespace {

constexpr i32 kTitleIndent = 8;
constexpr i32 kTitlePad = 4;

sombrero::Text text_of(const Chars& chars) {
    return {chars.data(), chars.size(), -1};
}

bool on_top(u32 place) { return place <= BVJ_TOP_RIGHT; }
bool at_bottom(u32 place) { return place >= BVJ_BOT_CENTER && place <= BVJ_BOT_RIGHT; }

sombrero::Align align_of(u32 place) {
    switch (place) {
    case BVJ_TOP_LEFT:
    case BVJ_IN_LEFT:
    case BVJ_BOT_LEFT:
        return sombrero::Align::Start;
    case BVJ_TOP_RIGHT:
    case BVJ_IN_RIGHT:
    case BVJ_BOT_RIGHT:
        return sombrero::Align::End;
    default:
        return sombrero::Align::Centre;
    }
}

}

Frame bevel_frame(u32 style) {
    switch (style) {
    case BVS_THIN:
        return Frame::Thin;
    case BVS_BUTTON:
    case BVS_RADIOBUTTON:
        return Frame::Button;
    case BVS_GROUP:
        return Frame::Group;
    case BVS_FIELD:
        return Frame::Field;
    case BVS_DROPBOX:
        return Frame::Drop;
    case BVS_SBAR_HORIZ:
        return Frame::LineDown;
    case BVS_SBAR_VERT:
        return Frame::LineAcross;
    case BVS_BOX:
        return Frame::Box;
    case BVS_FOCUS:
        return Frame::Focus;
    case BVS_STANDARD:
        return Frame::Standard;
    case BVS_CONTAINER:
        return Frame::Container;
    case BVS_KNOB:
        return Frame::Knob;
    case BVS_DISPLAY:
        return Frame::Display;
    default:
        return Frame::None;
    }
}

Edges bevel_edges(const BevelLook& look, i32 font_height) {
    Edges edges = frame_edges(bevel_frame(look.style));
    if (!look.label.empty() && look.style != BVS_NONE) {
        if (on_top(look.label_place)) {
            edges.top = std::max(edges.top, font_height);
        } else if (at_bottom(look.label_place)) {
            edges.bottom = std::max(edges.bottom, font_height);
        }
    }
    return edges;
}

void paint_bevel(const sombrero::Canvas& canvas, const sombrero::Font& font, const BevelLook& look,
                 const Rect& box, sombrero::State state) {
    const Frame frame = bevel_frame(look.style);
    const Edges own = frame_edges(frame);
    const Edges all = bevel_edges(look, font.height);
    // A title in the frame's line lifts it over the line by half its height.
    Rect lined = box;
    lined.y0 += (all.top - own.top) / 2;
    lined.y1 -= (all.bottom - own.bottom) / 2;
    if (lined.y0 <= lined.y1 && lined.x0 <= lined.x1) {
        paint_frame(canvas, frame, lined, state, look.filled,
                    look.fill_pen >= 0 ? look.fill_pen : sombrero::kSkinFill);
    }
    if (look.label.empty() || look.style == BVS_NONE) {
        return;
    }
    const sombrero::Text text = text_of(look.label);
    const u8 pen = look.text_pen >= 0
                       ? static_cast<u8>(look.text_pen)
                       : pen_of(canvas, state.disabled && themed(canvas)
                                            ? sombrero::Role::GhostText
                                            : sombrero::Role::LabelText);
    const sombrero::Align align = align_of(look.label_place);
    if (!on_top(look.label_place) && !at_bottom(look.label_place)) {
        paint_text(canvas, font, inside(box, all), text, align, pen);
        return;
    }
    const i32 room = width_of(box) - 2 * kTitleIndent;
    const i32 width = std::min(text_width(canvas, font, text) + 2 * kTitlePad, room);
    if (width <= 2 * kTitlePad) {
        return;
    }
    i32 x = box.x0 + kTitleIndent;
    if (align == sombrero::Align::End) {
        x = box.x1 - kTitleIndent - width + 1;
    } else if (align == sombrero::Align::Centre) {
        x = box.x0 + (width_of(box) - width) / 2;
    }
    const i32 y = on_top(look.label_place) ? box.y0 : box.y1 - font.height + 1;
    const Rect plate{x, y, x + width - 1, std::min(box.y1, y + font.height - 1)};
    if (own.top + own.bottom > 0) {
        paint_fill(canvas, plate, pen_of(canvas, sombrero::Role::Ground));
    }
    paint_text(canvas, font, inside(plate, Edges{kTitlePad, 0, kTitlePad, 0}), text, align, pen);
}

bool Bevel::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "imageclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "BEVEL_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "images/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Bevel::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Bevel>(ctx).get_class_body());
}

u32 Bevel::BEVEL_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "BEVEL_GetClass", get_class_vector, 0,
                                      {},           false,            0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

bool Bevel::extent(u32 image, i32& width, i32& height, bool& wide, bool& high) {
    const Record* r = records_.find(image);
    if (r == nullptr) {
        return false;
    }
    const BevelLook look = r->look;
    const u32 font = r->font;
    Bus b(*machine_);
    const Edges edges = bevel_edges(look, font_of(b, *graphics_, font, 0).height);
    width = std::max(1, edges.left + edges.right);
    height = std::max(1, edges.top + edges.bottom);
    wide = look.style != BVS_SBAR_HORIZ;
    high = look.style != BVS_SBAR_VERT;
    return true;
}

u32 Bevel::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Bevel& self = owner<Bevel>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    switch (method) {
    case OM_NEW: {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(made, b.r32(msg + 4));
        return made;
    }
    case OM_SET:
    case OM_UPDATE: {
        const u32 count = boopsi.call_super(cl, object, msg);
        return self.records_.find(object) != nullptr ? count + self.set(object, b.r32(msg + 4))
                                                     : count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        const Record* r = self.records_.find(object);
        const u32 font = r != nullptr ? r->font : 0;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case IM_DRAW:
    case IM_DRAWFRAME:
        self.draw(b, object, msg, method == IM_DRAWFRAME);
        return 0;
    case IM_FRAMEBOX: {
        const Record* r = self.records_.find(object);
        const u32 contents = b.r32(msg + 4);
        const u32 frame = b.r32(msg + 8);
        if (r == nullptr) {
            return 0;
        }
        const BevelLook look = r->look;
        const u32 font = r->font;
        const Edges edges =
            bevel_edges(look, font_of(b, *self.graphics_, font, b.r32(msg + 12)).height);
        i32 x = word(b, contents);
        i32 y = word(b, contents + 2);
        i32 width = word(b, contents + 4);
        i32 height = word(b, contents + 6);
        if ((b.r32(msg + 16) & FRAMEF_SPECIFY) != 0) {
            // The frame's size is given: it goes round the contents' middle.
            const i32 frame_width = word(b, frame + 4);
            const i32 frame_height = word(b, frame + 6);
            x -= (frame_width - width) / 2;
            y -= (frame_height - height) / 2;
            width = frame_width;
            height = frame_height;
        } else {
            x -= edges.left + 1;
            y -= edges.top + 1;
            width += edges.left + edges.right + 2;
            height += edges.top + edges.bottom + 2;
        }
        b.w16(frame, static_cast<u32>(x));
        b.w16(frame + 2, static_cast<u32>(y));
        b.w16(frame + 4, static_cast<u32>(width));
        b.w16(frame + 6, static_cast<u32>(height));
        return b.ok() ? 1 : 0;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Bevel::set(u32 object, u32 list) {
    Bus b(*machine_);
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        // The font and the label are taken before the record is looked up.
        u32 font = 0;
        Chars label;
        if (t.tag == IA_Font) {
            font = t.data != 0 ? graphics_->open_font(t.data) : 0;
        } else if (t.tag == BEVEL_Label && !read_text(b, t.data, label)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            if (font != 0) {
                graphics_->close_font(font);
            }
            return count;
        }
        switch (t.tag) {
        case BEVEL_Style:
            r->look.style = t.data;
            break;
        case BEVEL_Label:
            r->look.label = std::move(label);
            break;
        case BEVEL_LabelPlace:
            r->look.label_place = t.data;
            break;
        case BEVEL_FillPen:
            r->look.fill_pen = pen_value(t.data);
            break;
        case BEVEL_TextPen:
            r->look.text_pen = pen_value(t.data);
            break;
        case BEVEL_Transparent:
        case IA_EdgesOnly:
            r->edges_only = t.data != 0;
            break;
        case IA_Recessed:
            r->recessed = t.data != 0;
            break;
        case IA_FrameType:
            r->look.style = t.data == FRAME_RIDGE         ? BVS_FIELD
                            : t.data == FRAME_ICONDROPBOX ? BVS_DROPBOX
                            : t.data == FRAME_BUTTON      ? BVS_BUTTON
                                                          : BVS_THIN;
            break;
        case IA_FGPen:
        case IA_HighlightPen:
            r->light_pen = pen_value(t.data);
            break;
        case IA_BGPen:
        case IA_ShadowPen:
            r->dark_pen = pen_value(t.data);
            break;
        case IA_Font: {
            const u32 old = r->font;
            r->font = font;
            r->text_attr = t.data;
            if (old != 0) {
                graphics_->close_font(old);
            }
            break;
        }
        default:
            --count;
            break;
        }
    }
    return count;
}

bool Bevel::get(Bus& b, u32 object, u32 attr, u32& value) {
    const Record* found = records_.find(object);
    if (found == nullptr) {
        return false;
    }
    const BevelLook look = found->look;
    const u32 font = found->font;
    const Edges edges = bevel_edges(look, font_of(b, *graphics_, font, 0).height);
    switch (attr) {
    case BEVEL_Style:
        value = look.style;
        return true;
    case BEVEL_LabelPlace:
        value = look.label_place;
        return true;
    case BEVEL_InnerTop:
        value = static_cast<u32>(edges.top);
        return true;
    case BEVEL_InnerLeft:
        value = static_cast<u32>(edges.left);
        return true;
    case BEVEL_InnerWidth:
        value = static_cast<u32>(word(b, object + ig_Width) - edges.left - edges.right);
        return true;
    case BEVEL_InnerHeight:
        value = static_cast<u32>(word(b, object + ig_Height) - edges.top - edges.bottom);
        return true;
    case BEVEL_HorizSize:
        value = static_cast<u32>(frame_edges(bevel_frame(look.style)).top);
        return true;
    case BEVEL_VertSize:
        value = static_cast<u32>(frame_edges(bevel_frame(look.style)).left);
        return true;
    case BEVEL_FillPen:
        value = static_cast<u32>(look.fill_pen);
        return true;
    case BEVEL_TextPen:
        value = static_cast<u32>(look.text_pen);
        return true;
    case IA_SupportsDisable:
        value = 1;
        return true;
    default:
        return false;
    }
}

void Bevel::draw(Bus& b, u32 object, u32 msg, bool framed) {
    const Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    Record r = *found;
    const i32 x = word(b, msg + imp_OffsetX) + word(b, object + ig_LeftEdge);
    const i32 y = word(b, msg + imp_OffsetY) + word(b, object + ig_TopEdge);
    i32 width = word(b, object + ig_Width);
    i32 height = word(b, object + ig_Height);
    if (framed) {
        width = word(b, msg + imp_Width);
        height = word(b, msg + imp_Height);
    }
    if (!b.ok() || width <= 0 || height <= 0) {
        return;
    }
    const u32 state = b.r32(msg + imp_State);
    const bool selected = state == IDS_SELECTED || state == IDS_INACTIVESELECTED;
    const u32 draw_info = b.r32(msg + imp_DrInfo);
    Painter painter(b, *intuition_, *graphics_, b.r32(msg + imp_RPort), draw_info);
    if (!painter.ok()) {
        return;
    }
    sombrero::Canvas canvas = painter.canvas();
    if (r.light_pen >= 0) {
        canvas.pens[sysimage::ShinePen] = static_cast<u8>(r.light_pen);
    }
    if (r.dark_pen >= 0) {
        canvas.pens[sysimage::ShadowPen] = static_cast<u8>(r.dark_pen);
    }
    r.look.filled = !r.edges_only && r.look.fill_pen >= 0;
    paint_bevel(canvas, font_of(b, *graphics_, r.font, draw_info), r.look,
                Rect{x, y, x + width - 1, y + height - 1},
                sombrero::State{r.recessed != selected,
                                state == IDS_DISABLED,
                                state == IDS_INACTIVENORMAL || state == IDS_INACTIVESELECTED});
}

}
