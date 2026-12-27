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

#include "label.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

bool Label::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "imageclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "LABEL_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "images/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Label::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Label>(ctx).get_class_body());
}

u32 Label::LABEL_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "LABEL_GetClass", get_class_vector, 0,
                                      {},           false,            0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Label::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Label& self = owner<Label>(ctx);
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
        const Record record = Record::make();
        const bool built = record && self.build(b.r32(msg + 4), *record);
        Record* const kept = built ? self.records_.add(made) : nullptr;
        if (kept == nullptr || !b.ok()) {
            if (record) {
                self.close(*record);
            }
            self.records_.remove(made);
            boopsi.dispose_object(made);
            return 0;
        }
        self.place(b, made, *record);
        *kept = record;
        return made;
    }
    case OM_SET:
    case OM_UPDATE: {
        u32 count = boopsi.call_super(cl, object, msg);
        for (Tags t(b, b.r32(msg + 4)); t.next();) {
            const Record* r = self.records_.find(object);
            if (r != nullptr && t.tag == LABEL_Justification) {
                (*r)->justification = t.data;
                self.place(b, object, **r);
                ++count;
            }
        }
        return count;
    }
    case OM_GET: {
        const Record* r = self.records_.find(object);
        const u32 attr = b.r32(msg + 4);
        u32 value = 0;
        if (r == nullptr) {
            return boopsi.call_super(cl, object, msg);
        }
        switch (attr) {
        case LABEL_DrawInfo:
            value = (*r)->draw_info;
            break;
        case LABEL_Justification:
            value = (*r)->justification;
            break;
        case LABEL_Key:
            value = (*r)->key;
            break;
        case IA_SupportsDisable:
            value = 1;
            break;
        default:
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return boopsi.call_super(cl, object, msg);
    case IM_DRAW:
    case IM_DRAWFRAME:
        self.draw(b, object, msg);
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

void Label::dispose(u32 object) {
    Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    records_.remove(object);
    gone(object);
    close(*r);
}

void Label::close(const Content& r) {
    for (const Piece& piece : r.pieces) {
        if (piece.dispose) {
            boopsi().dispose_object(piece.image);
        }
    }
    for (const u32 font : r.fonts) {
        graphics_->close_font(font);
    }
}

bool Label::add_line(Content& r, Piece piece, const u8* chars, u32 length, u8 underscore) {
    piece.from = r.text.size();
    if (r.pieces.size() >= kMostText || length > kMostText - piece.from ||
        !r.text.resize(piece.from + length, 0)) {
        return false;
    }
    if (length != 0) {
        u8* const to = r.text.begin() + piece.from;
        piece.length = sombrero::strip_key(chars, length, r.key == 0 ? underscore : u8{0}, to,
                                           piece.key);
        if (piece.key >= 0) {
            r.key = key_fold(to[piece.key]);
        }
        (void)r.text.resize(piece.from + piece.length, 0);
    }
    return r.pieces.push_back(piece);
}

bool Label::build(u32 list, Content& r) {
    Bus b(*machine_);
    u32 font = 0;
    i32 pen = -1;
    i32 gap = 0;
    u8 underscore = '_';
    bool dispose = false;
    bool ok = true;
    bool starts_line = true;
    for (Tags t(b, list); ok && t.next();) {
        switch (t.tag) {
        case IA_Font:
            font = open_font_for(t);
            if (font != 0 && !r.fonts.push_back(font)) {
                graphics_->close_font(font);
                font = 0;
                ok = false;
            }
            break;
        case IA_FGPen:
            pen = pen_value(t.data);
            break;
        case LABEL_DrawInfo:
            r.draw_info = t.data;
            break;
        case LABEL_Justification:
            r.justification = t.data;
            break;
        case LABEL_Underscore:
            underscore = static_cast<u8>(t.data);
            break;
        case LABEL_VerticalSpacing:
            gap = static_cast<i32>(t.data & 0x7FFF);
            break;
        case LABEL_DisposeImage:
            dispose = t.data != 0;
            break;
        case LABEL_Text: {
            Chars chars;
            if (!read_text(b, t.data, chars)) {
                ok = false;
                break;
            }
            // Every line of the text is a piece; an empty one still takes
            // the height of a line.
            for (u32 from = 0; ok && from <= chars.size();) {
                u32 end = from;
                while (end < chars.size() && chars[end] != '\n') {
                    ++end;
                }
                Piece piece;
                piece.starts_line = starts_line;
                piece.font = font;
                piece.pen = pen;
                piece.gap = gap;
                starts_line = end < chars.size();
                if (end != from || starts_line) {
                    ok = add_line(r, piece, chars.data() + from, end - from, underscore);
                }
                from = end + 1;
            }
            break;
        }
        case LABEL_Image:
            if (t.data != 0) {
                Piece piece;
                piece.starts_line = starts_line;
                piece.image = t.data;
                piece.dispose = dispose;
                piece.gap = gap;
                ok = r.pieces.size() < kMostText && r.pieces.push_back(piece);
                starts_line = false;
            }
            dispose = false;
            break;
        default:
            break;
        }
    }
    return ok && b.ok();
}

// Places the pieces line by line and sets the image's size to theirs. The
// text of a line stands on one baseline, an image in the line's middle.
void Label::place(Bus& b, u32 object, Content& r) {
    // Far outside of any image, and far from where sums overflow.
    constexpr i32 kFar = 1 << 24;
    const u32 count = r.pieces.size();
    const auto line_end = [&](u32 at) {
        do {
            ++at;
        } while (at < count && !r.pieces[at].starts_line);
        return at;
    };
    i32 y = 0;
    i32 widest = 0;
    for (u32 at = 0; at < count;) {
        const u32 end = line_end(at);
        i32 above = 0;
        i32 below = 0;
        i32 height = 0;
        i32 x = 0;
        for (u32 i = at; i < end; ++i) {
            Piece& piece = r.pieces[i];
            i32 width = 0;
            if (piece.image != 0) {
                width = std::max(0, word(b, piece.image + ig_Width));
                height = std::max(height, word(b, piece.image + ig_Height));
            } else {
                const sombrero::Font font = font_of(b, *graphics_, piece.font, r.draw_info);
                width = static_cast<i32>(graphics_->text_width(
                    font.id, r.text.begin() + piece.from, piece.length));
                above = std::max(above, font.baseline);
                below = std::max(below, font.height - font.baseline);
            }
            piece.place.x0 = x;
            piece.place.x1 = x + width - 1;
            x = std::min(x + width, kFar);
        }
        height = std::max(height, above + below);
        y += at == 0 ? 0 : r.pieces[at].gap;
        for (u32 i = at; i < end; ++i) {
            Piece& piece = r.pieces[i];
            if (piece.image != 0) {
                const i32 own = std::max(0, word(b, piece.image + ig_Height));
                piece.place.y0 = y + (height - own) / 2;
                piece.place.y1 = piece.place.y0 + own - 1;
            } else {
                const sombrero::Font font = font_of(b, *graphics_, piece.font, r.draw_info);
                piece.place.y0 = y + (height - above - below) / 2 + above - font.baseline;
                piece.place.y1 = piece.place.y0 + font.height - 1;
            }
        }
        widest = std::max(widest, x);
        y = std::min(y + height, kFar);
        at = end;
    }
    for (u32 at = 0; at < count;) {
        const u32 end = line_end(at);
        const i32 left = widest - r.pieces[end - 1].place.x1 - 1;
        const i32 shift = r.justification == LJ_RIGHT    ? left
                          : r.justification == LJ_CENTRE ? left / 2
                                                         : 0;
        for (; at < end; ++at) {
            r.pieces[at].place.x0 += shift;
            r.pieces[at].place.x1 += shift;
        }
    }
    b.w16(object + ig_Width, static_cast<u32>(std::min(widest, 0x7FFF)));
    b.w16(object + ig_Height, static_cast<u32>(std::min(y, 0x7FFF)));
}

void Label::draw(Bus& b, u32 object, u32 msg) {
    const Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record held = *found;
    const Content& r = *held;
    const i32 x = word(b, msg + imp_OffsetX) + word(b, object + ig_LeftEdge);
    const i32 y = word(b, msg + imp_OffsetY) + word(b, object + ig_TopEdge);
    const i32 width = word(b, object + ig_Width);
    const i32 height = word(b, object + ig_Height);
    const u32 state = b.r32(msg + imp_State);
    const u32 draw_info = b.r32(msg + imp_DrInfo);
    const u32 rp = b.r32(msg + imp_RPort);
    if (!b.ok()) {
        return;
    }
    const bool disabled = state == IDS_DISABLED || state == kSelectedDisabled;
    const bool selected = state == IDS_SELECTED || state == IDS_INACTIVESELECTED;
    bool images = false;
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const sombrero::Canvas& canvas = painter.canvas();
        for (const Piece& piece : r.pieces) {
            images = images || piece.image != 0;
            if (piece.image != 0 || piece.length == 0) {
                continue;
            }
            const sombrero::Role role = disabled && themed(canvas) ? sombrero::Role::GhostText
                                        : selected                 ? sombrero::Role::SelectedText
                                                                   : sombrero::Role::LabelText;
            const u8 pen = piece.pen >= 0 && !selected && !disabled
                               ? static_cast<u8>(piece.pen)
                               : pen_of(canvas, role);
            const Rect box{x + piece.place.x0, y + piece.place.y0, x + piece.place.x1,
                           y + piece.place.y1};
            paint_text(canvas, font_of(b, *graphics_, piece.font, draw_info), box,
                       sombrero::Text{r.text.begin() + piece.from, piece.length, piece.key},
                       sombrero::Align::Start, pen);
        }
    }
    for (const Piece& piece : r.pieces) {
        // The first draw may have taken the label away, and its images.
        if (piece.image != 0 && records_.find(object) != nullptr) {
            intuition_->draw_image_state(rp, piece.image,
                                         x + piece.place.x0 - word(b, piece.image + ig_LeftEdge),
                                         y + piece.place.y0 - word(b, piece.image + ig_TopEdge),
                                         state, draw_info);
        }
    }
    if (disabled && width > 0 && height > 0) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok() && (images || !themed(painter.canvas()))) {
            paint_ghost(painter.canvas(), Rect{x, y, x + width - 1, y + height - 1});
        }
    }
}

}
