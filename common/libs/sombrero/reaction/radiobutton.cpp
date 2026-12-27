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

#include "radiobutton.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Canvas;
using sombrero::kNoRow;

namespace {

constexpr u32 kAllocNodeLvo = 36;
constexpr u32 kFreeNodeLvo = 42;
constexpr u32 kSetNodeLvo = 48;
constexpr u32 kGetNodeLvo = 54;

bool disabled(Bus& b, u32 object) { return (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0; }

}

bool RadioButton::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "RADIOBUTTON_GetClass"},
                                                  {alloc_vector, "AllocRadioButtonNodeA"},
                                                  {free_vector, "FreeRadioButtonNode"},
                                                  {set_vector, "SetRadioButtonNodeAttrsA"},
                                                  {get_vector, "GetRadioButtonNodeAttrsA"}};
    records_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

// --- its functions --------------------------------------------------------------

void RadioButton::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<RadioButton>(ctx).get_class_body());
}

void RadioButton::alloc_vector(void* ctx, m68k::Machine& m) {
    RadioButton& self = owner<RadioButton>(ctx);
    native::set_result(m, make_node(m, *self.exec_, kRadioNode,
                                    static_cast<__INT8_TYPE__>(m.cpu.d[0]), m.cpu.a[0]));
}

void RadioButton::free_vector(void* ctx, m68k::Machine& m) {
    free_node(m, *owner<RadioButton>(ctx).exec_, kRadioNode, m.cpu.a[0]);
}

void RadioButton::set_vector(void* ctx, m68k::Machine& m) {
    set_node(m, *owner<RadioButton>(ctx).exec_, kRadioNode, m.cpu.a[0], m.cpu.a[1]);
}

void RadioButton::get_vector(void*, m68k::Machine& m) {
    get_node(m, kRadioNode, m.cpu.a[0], m.cpu.a[1]);
}

u32 RadioButton::RADIOBUTTON_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "RADIOBUTTON_GetClass", get_class_vector, 0,
                                      {},           false,                  0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 RadioButton::AllocRadioButtonNodeA(u32 priority, u32 tags) {
    static constexpr FunctionDef kDef{kAllocNodeLvo, "AllocRadioButtonNodeA", alloc_vector, 2,
                                      {Reg::D0, Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {priority, tags}, result)
               ? result
               : make_node(*machine_, *exec_, kRadioNode, static_cast<__INT8_TYPE__>(priority),
                           tags);
}

void RadioButton::FreeRadioButtonNode(u32 node) {
    static constexpr FunctionDef kDef{kFreeNodeLvo, "FreeRadioButtonNode", free_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        free_node(*machine_, *exec_, kRadioNode, node);
    }
}

void RadioButton::SetRadioButtonNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kSetNodeLvo, "SetRadioButtonNodeAttrsA", set_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        set_node(*machine_, *exec_, kRadioNode, node, tags);
    }
}

void RadioButton::GetRadioButtonNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kGetNodeLvo, "GetRadioButtonNodeAttrsA", get_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        get_node(*machine_, kRadioNode, node, tags);
    }
}

// --- the object -------------------------------------------------------------------

u32 RadioButton::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    RadioButton& self = owner<RadioButton>(ctx);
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
        self.set(b, made, b.r32(msg + 4));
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
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(b, object, b.r32(msg + 4));
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        switch (b.r32(msg + 4)) {
        case GA_ReadOnly:
            value = r->common.read_only ? 1 : 0;
            break;
        case RADIOBUTTON_Labels:
            value = r->list;
            break;
        case RADIOBUTTON_Selected:
            value = r->selected;
            break;
        case RADIOBUTTON_Spacing:
            value = static_cast<u32>(r->spacing);
            break;
        case RADIOBUTTON_LabelPlace:
            value = r->text_left ? PLACETEXT_LEFT : PLACETEXT_RIGHT;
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
        return self.go_active(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE:
        r->active = false;
        if (r->keys || r->lit != r->selected) {
            r->keys = false;
            self.redraw(b, object, b.r32(msg + gpi_GInfo));
        }
        return 0;
    case GM_KEYTEST: {
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        return typed != 0 && typed == r->common.key ? GMR_GADGETHIT : 0;
    }
    case GM_KEYGOACTIVE: {
        const u32 event = b.r32(msg + gpi_IEvent);
        const bool back = event != 0 && (b.r16(event + ie_Qualifier) & kShiftKeys) != 0;
        const u32 next = beside(*r, r->selected, back);
        if (r->common.read_only || disabled(b, object) || r->active || next == kNoRow ||
            next == r->selected) {
            return GMR_KEYACTIVE;
        }
        r->lit = next;
        const u32 row = self.take(b, object, b.r32(msg + gpi_GInfo));
        b.w32(b.r32(msg + gpi_Termination), row);
        return GMR_KEYACTIVE | GMR_KEYVERIFY;
    }
    case GM_KEYGOINACTIVE:
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 RadioButton::set(Bus& b, u32 object, u32 list) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case RADIOBUTTON_Labels:
            r->list = r->labels.read_list(*machine_, t.data) ? t.data : r->list;
            break;
        case GA_Text:
        case RADIOBUTTON_Strings:
        case RADIOBUTTON_LabelArray:
            (void)r->labels.read_array(*machine_, t.data);
            break;
        case RADIOBUTTON_Spacing:
            r->spacing = std::max<i32>(0, static_cast<__INT16_TYPE__>(t.data));
            break;
        case RADIOBUTTON_Selected:
            r->selected = t.data & 0xFFFF;
            r->lit = r->selected;
            break;
        case RADIOBUTTON_LabelPlace:
            r->text_left = t.data == PLACETEXT_LEFT;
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

sombrero::Rows RadioButton::rows_of(const Record& r, const sombrero::Font& font) {
    return {r.labels.count(), std::max(sombrero::radio_size(font).height, font.height + 1),
            r.spacing};
}

u32 RadioButton::beside(const Record& r, u32 from, bool back) {
    return sombrero::next_choice(from, r.labels.count(), back,
                                 [&r](u32 row) { return r.labels.row(row).open(); });
}

void RadioButton::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    Record r;
    if (object != cl) {
        if (const Record* found = records_.find(object); found != nullptr) {
            r = *found;
        }
    } else {
        // Asked of the class, for the attributes of one to be made.
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            if (t.tag == RADIOBUTTON_Labels) {
                (void)r.labels.read_list(*machine_, t.data);
            } else if (t.tag == GA_Text || t.tag == RADIOBUTTON_Strings ||
                       t.tag == RADIOBUTTON_LabelArray) {
                (void)r.labels.read_array(*machine_, t.data);
            } else if (t.tag == RADIOBUTTON_Spacing) {
                r.spacing = std::max<i32>(0, static_cast<__INT16_TYPE__>(t.data));
            }
        }
    }
    const sombrero::Font font =
        font_of(b, *graphics_, r.common.font, domain_draw_info(b, msg));
    i32 widest = 0;
    for (u32 i = 0; i < r.labels.count(); ++i) {
        const sombrero::Text text = r.labels.text(i);
        widest = std::max(
            widest, static_cast<i32>(graphics_->text_width(font.id, text.chars, text.length)));
    }
    put_domain(b, msg,
               i64{sombrero::radio_size(font).width} +
                   (widest != 0 ? sombrero::kMarkGap + widest + 2 : 0),
               std::max(rows_of(r, font).height(), sombrero::radio_size(font).height));
}

void RadioButton::render(Bus& b, u32 object, u32 msg) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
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
    const sombrero::Rows rows = rows_of(r, font);
    const u32 chosen = r.active ? r.lit : r.selected;
    paint_fill(canvas, box, pen_of(canvas, sombrero::Role::Ground));
    for (u32 i = 0; i < rows.count; ++i) {
        const Rect line = rows.row(box, i);
        // One that does not fit is left out, and all below it.
        if (line.y1 > box.y1 || line.y0 > line.y1) {
            break;
        }
        const bool ghost = off || r.labels.row(i).disabled;
        const sombrero::Marked place =
            sombrero::place_marked(line, sombrero::radio_size(font), r.text_left);
        const sombrero::Text text = r.labels.text(i);
        paint_radio(canvas, place.mark, {i == chosen, ghost, false});
        if (place.text.x0 > place.text.x1) {
            continue;
        }
        paint_text(canvas, font, place.text, text, sombrero::Align::Start,
                   pen_of(canvas, ghost ? sombrero::Role::GhostText : sombrero::Role::LabelText));
        if (ghost && !themed(canvas)) {
            paint_ghost(canvas, place.text);
        }
        if (r.keys && i == chosen) {
            Rect round = place.text;
            round.x0 -= 2;
            round.x1 = std::min(round.x1, round.x0 + 4 + text_width(canvas, font, text));
            paint_frame(canvas, sombrero::Frame::Focus, round, {}, false);
        }
    }
}

// --- input -------------------------------------------------------------------------

u32 RadioButton::row_under(Bus& b, u32 object, u32 msg) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return kNoRow;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    const i32 y = word(b, msg + gpi_MouseY);
    const sombrero::Font font =
        font_of(b, *graphics_, r.common.font, info != 0 ? b.r32(info + gi_DrInfo) : 0);
    const sombrero::Rows rows = rows_of(r, font);
    if (x < 0 || y < 0 || x >= width_of(box) || y >= std::min(height_of(box), rows.height())) {
        return kNoRow;
    }
    const u32 row = rows.row_at(box, box.y0 + y);
    return row != kNoRow && r.labels.row(row).open() ? row : kNoRow;
}

void RadioButton::light(Bus& b, u32 object, u32 info, u32 row) {
    Record* r = records_.find(object);
    if (r != nullptr && r->lit != row) {
        r->lit = row;
        redraw(b, object, info);
    }
}

u32 RadioButton::go_active(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    if (r->common.read_only || disabled(b, object)) {
        return GMR_NOREUSE;
    }
    r->active = true;
    r->lit = r->selected;
    r->keys = b.r32(msg + gpi_IEvent) == 0;
    const u32 info = b.r32(msg + gpi_GInfo);
    if (r->keys) {
        redraw(b, object, info);
    } else if (const u32 row = row_under(b, object, msg); row != kNoRow) {
        light(b, object, info, row);
    }
    return GMR_MEACTIVE;
}

u32 RadioButton::take(Bus& b, u32 object, u32 info) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return 0;
    }
    const u32 row = r->lit;
    if (row == r->selected) {
        return row;
    }
    r->selected = row;
    if (!r->active) {
        redraw(b, object, info);
    }
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID), RADIOBUTTON_Selected, row};
    if (records_.find(object) != nullptr && b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, info, 0);
    }
    return row;
}

u32 RadioButton::input(Bus& b, u32 object, u32 msg) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    if (!b.ok()) {
        return GMR_NOREUSE;
    }
    const auto done = [&](u32 result) {
        const bool news = r->lit != r->selected;
        const u32 row = take(b, object, info);
        b.w32(b.r32(msg + gpi_Termination), row);
        return result == GMR_NOREUSE || news ? result | GMR_VERIFY : result;
    };
    if (kind == IECLASS_RAWKEY && r->keys) {
        switch (code) {
        case kKeyUp:
        case kKeyDown:
            if (const u32 row = beside(*r, r->lit, code == kKeyUp); row != kNoRow) {
                light(b, object, info, row);
            }
            return GMR_MEACTIVE;
        case kKeySpace:
        case kKeyReturn:
        case kKeyEnter:
            return done(GMR_NOREUSE);
        case kKeyTab:
            return done(GMR_NOREUSE | ((b.r16(event + ie_Qualifier) & kShiftKeys) != 0
                                           ? GMR_PREVACTIVE
                                           : GMR_NEXTACTIVE));
        case kKeyEscape:
            return GMR_NOREUSE;
        default:
            return GMR_MEACTIVE;
        }
    }
    if (kind != IECLASS_RAWMOUSE) {
        return GMR_MEACTIVE;
    }
    if (code == IECODE_RBUTTON) {
        return GMR_REUSE;
    }
    if (r->keys) {
        return code == IECODE_LBUTTON ? done(GMR_REUSE) : GMR_MEACTIVE;
    }
    const u32 row = row_under(b, object, msg);
    r = records_.find(object);
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
        return row != kNoRow ? done(GMR_NOREUSE) : GMR_NOREUSE;
    }
    light(b, object, info, row != kNoRow ? row : r->selected);
    return GMR_MEACTIVE;
}

}
