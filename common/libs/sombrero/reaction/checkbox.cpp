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

#include "checkbox.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "../core/choice.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Canvas;

namespace {

bool selected(Bus& b, u32 object) { return (b.r16(object + gg_Flags) & GFLG_SELECTED) != 0; }
bool disabled(Bus& b, u32 object) { return (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0; }

}

bool CheckBox::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "CHECKBOX_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void CheckBox::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<CheckBox>(ctx).get_class_body());
}

u32 CheckBox::CHECKBOX_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "CHECKBOX_GetClass", get_class_vector, 0,
                                      {},           false,               0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 CheckBox::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    CheckBox& self = owner<CheckBox>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(b, made, b.r32(msg + 4), true);
        return made;
    }
    if (method == GM_DOMAIN) {
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    }
    Record* const r = self.records_.find(object);
    if (r == nullptr) {
        return boopsi.call_super(cl, object, msg);
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 window_info = b.r32(msg + 8);
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(b, object, b.r32(msg + 4), false);
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, window_info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        switch (b.r32(msg + 4)) {
        case GA_ReadOnly:
            value = r->common.read_only ? 1 : 0;
            break;
        case GA_Text:
            value = b.r32(object + gg_GadgetText);
            break;
        case GA_Selected:
            value = selected(b, object) ? 1 : 0;
            break;
        case CHECKBOX_TextPlace:
            value = r->text_left ? PLACETEXT_LEFT : PLACETEXT_RIGHT;
            break;
        case CHECKBOX_Invert:
            value = r->invert ? 1 : 0;
            break;
        default:
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        const u32 font = r->common.font;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST:
        return r->common.read_only ? 0 : GMR_GADGETHIT;
    case GM_GOACTIVE:
        if (r->common.read_only || disabled(b, object)) {
            return GMR_NOREUSE;
        }
        r->was_selected = selected(b, object);
        r->keys = b.r32(msg + gpi_IEvent) == 0;
        if (r->keys) {
            self.redraw(b, object, info);
        } else {
            self.select(b, object, info, !r->was_selected);
        }
        return GMR_MEACTIVE;
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE: {
        const bool keys = r->keys;
        r->keys = false;
        if (selected(b, object) != r->was_selected) {
            self.select(b, object, info, r->was_selected);
        } else if (keys) {
            self.redraw(b, object, info);
        }
        return 0;
    }
    case GM_KEYTEST: {
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        return typed != 0 && (typed == r->common.key ||
                              typed == key_text(r->text, r->common.underscore).letter())
                   ? GMR_GADGETHIT
                   : 0;
    }
    case GM_KEYGOACTIVE: {
        if (r->common.read_only || disabled(b, object)) {
            return GMR_KEYACTIVE;
        }
        r->was_selected = selected(b, object);
        const bool on = !r->was_selected;
        self.select(b, object, info, on);
        b.w32(b.r32(msg + gpi_Termination), on ? 1 : 0);
        return GMR_KEYACTIVE | GMR_KEYVERIFY;
    }
    case GM_KEYGOINACTIVE:
        if (disabled(b, object)) {
            return 0;
        }
        if (b.r32(msg + gpki_Abort) != 0) {
            self.select(b, object, info, r->was_selected);
        } else {
            self.finish(b, object, msg);
        }
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 CheckBox::set(Bus& b, u32 object, u32 list, bool fresh) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Chars text;
        if (t.tag == GA_Text && !read_text(b, t.data, text)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case GA_Text:
            r->text = std::move(text);
            break;
        case GA_Selected:
            // What the program says while it is pressed holds after that.
            r->was_selected = t.data != 0;
            break;
        case CHECKBOX_TextPen:
            r->text_pen = pen_value(t.data);
            break;
        case CHECKBOX_FillTextPen:
            r->fill_text_pen = pen_value(t.data);
            break;
        case CHECKBOX_BackgroundPen:
            r->ground_pen = pen_value(t.data);
            break;
        case CHECKBOX_TextPlace:
            r->text_left = fresh ? t.data == PLACETEXT_LEFT : r->text_left;
            break;
        case CHECKBOX_Invert:
            r->invert = t.data != 0;
            break;
        default:
            if (!r->common.set(b, t, font)) {
                --count;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

void CheckBox::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    Record r;
    if (object != cl) {
        if (const Record* found = records_.find(object); found != nullptr) {
            r = *found;
        }
    } else {
        // Asked of the class, for the attributes of one to be made.
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            if (t.tag == GA_Text && !read_text(b, t.data, r.text)) {
                break;
            }
        }
    }
    const sombrero::Font font =
        font_of(b, *graphics_, r.common.font, domain_draw_info(b, msg));
    const sombrero::Size mark = sombrero::check_size(font);
    const KeyText label = key_text(r.text, r.common.underscore);
    const i32 text = width_in(*graphics_, font, label);
    put_domain(b, msg, i64{mark.width} + (label.chars.empty() ? 0 : sombrero::kMarkGap + text),
               std::max(mark.height, font.height + 2), Grows::Across);
}

void CheckBox::render(Bus& b, u32 object, u32 msg) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    const bool on = selected(b, object) != r.invert;
    const bool off = disabled(b, object);
    const sombrero::Font font = font_of(b, *graphics_, r.common.font, draw_info);
    if (!b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    Painter painter(b, *intuition_, *graphics_, rp, draw_info);
    if (!painter.ok()) {
        return;
    }
    const Canvas& canvas = painter.canvas();
    const sombrero::Marked place =
        sombrero::place_marked(box, sombrero::check_size(font), r.text_left);
    const KeyText label = key_text(r.text, r.common.underscore);
    paint_fill(canvas, box,
               r.ground_pen >= 0 ? static_cast<u8>(r.ground_pen)
                                 : pen_of(canvas, sombrero::Role::Ground));
    paint_check(canvas, place.mark, {on, off, false});
    if (label.chars.empty() || place.text.x0 > place.text.x1) {
        return;
    }
    const i32 own = on && r.fill_text_pen >= 0 ? r.fill_text_pen : r.text_pen;
    paint_text(canvas, font, place.text, label.text(), sombrero::Align::Start,
               off        ? pen_of(canvas, sombrero::Role::GhostText)
               : own >= 0 ? static_cast<u8>(own)
                          : pen_of(canvas, sombrero::Role::LabelText));
    if (off && !themed(canvas)) {
        paint_ghost(canvas, place.text);
    }
    if (r.keys) {
        Rect round = place.text;
        round.x0 -= 2;
        round.x1 = std::min(round.x1, round.x0 + 4 + width_in(*graphics_, font, label));
        paint_frame(canvas, sombrero::Frame::Focus, round, {}, false);
    }
}

void CheckBox::select(Bus& b, u32 object, u32 info, bool on) {
    if (selected(b, object) == on) {
        return;
    }
    const u32 flags = b.r16(object + gg_Flags);
    b.w16(object + gg_Flags, on ? flags | GFLG_SELECTED : flags & ~GFLG_SELECTED);
    redraw(b, object, info);
}

u32 CheckBox::finish(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return 0;
    }
    const bool on = selected(b, object);
    r->was_selected = on;
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID), GA_Selected, on ? 1u : 0u};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, b.r32(msg + gpi_GInfo), 0);
    }
    return on ? 1 : 0;
}

u32 CheckBox::input(Bus& b, u32 object, u32 msg) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    if (!b.ok()) {
        return GMR_NOREUSE;
    }
    const auto done = [&] {
        const u32 state = finish(b, object, msg);
        b.w32(b.r32(msg + gpi_Termination), state);
        return GMR_NOREUSE | GMR_VERIFY;
    };
    if (kind == IECLASS_RAWKEY && r->keys) {
        switch (code) {
        case kKeySpace:
        case kKeyReturn:
        case kKeyEnter:
            select(b, object, info, !r->was_selected);
            return done();
        case kKeyTab:
            return (b.r16(event + ie_Qualifier) & kShiftKeys) != 0 ? GMR_NOREUSE | GMR_PREVACTIVE
                                                                   : GMR_NOREUSE | GMR_NEXTACTIVE;
        case kKeyEscape:
            return GMR_NOREUSE;
        default:
            return GMR_MEACTIVE;
        }
    }
    if (kind != IECLASS_RAWMOUSE) {
        return GMR_MEACTIVE;
    }
    if (code == IECODE_RBUTTON || (r->keys && code == IECODE_LBUTTON)) {
        return GMR_REUSE;
    }
    if (r->keys) {
        return GMR_MEACTIVE;
    }
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    const i32 y = word(b, msg + gpi_MouseY);
    const bool over = x >= 0 && y >= 0 && x < width_of(box) && y < height_of(box);
    if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
        // GM_GOINACTIVE puts back the look of one let go beside it.
        return over ? done() : GMR_NOREUSE;
    }
    select(b, object, info, r->was_selected != over);
    return GMR_MEACTIVE;
}

}
