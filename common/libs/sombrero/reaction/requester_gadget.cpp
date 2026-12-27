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

#include "requester_gadget.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "library_use.hpp"

#include <algorithm>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Edges;
using sombrero::Frame;
using sombrero::TextEdit;

namespace {

constexpr i32 kPadX = 3;
constexpr i32 kPadY = 2;
constexpr i32 kFewestChars = 8;

constexpr u32 kRawSpace = 0x40;
constexpr u32 kRawBackspace = 0x41;
constexpr u32 kRawTab = 0x42;
constexpr u32 kRawEnter = 0x43;
constexpr u32 kRawReturn = 0x44;
constexpr u32 kRawEscape = 0x45;
constexpr u32 kRawDelete = 0x46;
constexpr u32 kRawRight = 0x4E;
constexpr u32 kRawLeft = 0x4F;
constexpr u32 kShift = 0x03;
constexpr u32 kAlt = 0x30;
constexpr u32 kRightAmiga = 0x80;

constexpr const char* kAsl = "asl.library";
constexpr u32 kAllocAslRequest = 48;
constexpr u32 kFreeAslRequest = 54;
constexpr u32 kAslRequest = 60;
constexpr u32 ASL_Window = 0x80080002;
constexpr u32 ASL_SleepWindow = 0x8008002B;

constexpr u32 kNoPlace = 0xFFFF;

}

// --- what the classes may do their own way -----------------------------------

bool RequesterGadget::take(Bus& b, u32 row, u32 data, Value& to) {
    const u32 flags = kind_.items[row].flags;
    to.number = (flags & kSwitch) != 0 ? (data != 0 ? 1u : 0u) : data;
    return (flags & kText) == 0 || read_text(b, data, to.text);
}

void RequesterGadget::changed(u32 object, u32) { show(object); }

u32 RequesterGadget::value_of(u32 object, u32 row, bool) {
    const Record* r = records_.find(object);
    if (r == nullptr || (kind_.items[row].flags & kText) == 0) {
        return r != nullptr ? r->values[row].number : 0;
    }
    // Written each time, as the program may have written there.
    const Chars text = r->values[row].text;
    const u32 at = copy_room(object, row, text.size());
    if (at != 0) {
        Bus b(*machine_);
        write_text(b, at, text.data(), text.size());
    }
    return at;
}

void RequesterGadget::entered(u32, const Chars&) {}
void RequesterGadget::prepare(u32, u32, Request&) {}
u32 RequesterGadget::chosen(u32, u32, u16) { return 1; }
void RequesterGadget::finished(u32) {}
bool RequesterGadget::other_method(u32, u32, u32&) { return false; }
void RequesterGadget::disposing(u32) {}

// --- the object --------------------------------------------------------------

u32 RequesterGadget::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    RequesterGadget& self = owner<RequesterGadget>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
        const u32 made = boopsi.call_super(cl, object, msg);
        Record* r = made != 0 ? self.records_.add(made) : nullptr;
        if (r == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        for (u32 row = 0; row < self.kind_.count; ++row) {
            r->values[row].number = self.kind_.items[row].usual;
        }
        self.set(made, b.r32(msg + 4), true);
        return made;
    }
    if (method == GM_DOMAIN) {
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    }
    Record* r = self.records_.find(object);
    if (r == nullptr) {
        return boopsi.call_super(cl, object, msg);
    }
    if (method == self.kind_.method) {
        return self.request(object, b.r32(msg + 4));
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(object, b.r32(msg + 4), false);
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 row = attr - self.kind_.first;
        u32 value = 0;
        if (attr == GA_ReadOnly) {
            value = r->common.read_only ? 1 : 0;
        } else if (row < self.kind_.count && (self.kind_.items[row].flags & kGet) != 0) {
            value = self.value_of(object, row, true);
        } else {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        self.disposing(object);
        r = self.records_.find(object);
        const u32 font = r != nullptr ? r->common.font : 0;
        for (Value* v = r != nullptr ? r->values : nullptr;
             v != nullptr && v != r->values + self.kind_.count; ++v) {
            self.exec_->free_vec(v->copy);
        }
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
    case GM_HITTEST: {
        const u32 info = b.r32(msg + gpi_GInfo);
        const Rect box = gadget_box(b, object, info);
        const Parts p = parts(Rect{0, 0, width_of(box) - 1, height_of(box) - 1});
        return !r->common.read_only &&
                       (self.editable(*r) || word(b, msg + gpht_MouseX) >= p.button.x0)
                   ? GMR_GADGETHIT
                   : 0;
    }
    case GM_HELPTEST:
        return GMR_HELPHIT;
    case GM_GOACTIVE:
        return self.activate(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE: {
        const u32 info = b.r32(msg + gpi_GInfo);
        const Mode mode = std::exchange(r->mode, Mode::Idle);
        r->pressed = false;
        if (mode == Mode::Idle) {
            return 0;
        }
        if (std::exchange(r->edited, false)) {
            Chars text;
            if (text.copy(r->field.text(), r->field.length())) {
                self.entered(object, text);
            }
            self.show(object);
            self.notify(object, info);
        }
        if (self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return 0;
    }
    case GM_KEYTEST: {
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        return typed != 0 && typed == r->common.key ? GMR_GADGETHIT : 0;
    }
    case GM_KEYGOACTIVE:
        if (r->common.read_only || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
            return GMR_KEYACTIVE;
        }
        self.press(b, object, b.r32(msg + gpi_GInfo), true);
        b.w32(b.r32(msg + gpi_Termination), b.r16(object + gg_GadgetID));
        return GMR_KEYACTIVE | GMR_KEYVERIFY;
    case GM_KEYGOINACTIVE:
        self.press(b, object, b.r32(msg + gpi_GInfo), false);
        return 0;
    default: {
        u32 result = 0;
        return self.other_method(object, msg, result) ? result
                                                      : boopsi.call_super(cl, object, msg);
    }
    }
}

u32 RequesterGadget::set(u32 object, u32 list, bool fresh) {
    Bus b(*machine_);
    u32 count = 0;
    u32 rows = 0;
    for (Tags t(b, list); t.next();) {
        u32 font = open_font_for(t);
        const u32 row = t.tag - kind_.first;
        Value taken;
        const bool known = row < kind_.count && kind_.items[row].flags != 0 &&
                           (fresh || (kind_.items[row].flags & kFixed) == 0);
        if (known && !take(b, row, t.data, taken)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            return count;
        }
        if (known) {
            Value& value = r->values[row];
            value.number = taken.number;
            value.text = std::move(taken.text);
            value.given = true;
            rows |= 1u << row;
            ++count;
        } else if (r->common.set(t.tag, t.data, font)) {
            ++count;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    if (rows != 0 || fresh) {
        changed(object, rows);
    }
    return count;
}

u32 RequesterGadget::copy_room(u32 object, u32 row, u32 characters) {
    Record* r = records_.find(object);
    if (r == nullptr || (r->values[row].copy != 0 && characters <= r->values[row].room)) {
        return r != nullptr ? r->values[row].copy : 0;
    }
    const u32 fresh = exec_->alloc_vec(characters + 1, MEMF_PUBLIC);
    r = records_.find(object);
    if (r == nullptr || fresh == 0) {
        exec_->free_vec(fresh);
        return 0;
    }
    r->values[row].room = characters;
    exec_->free_vec(std::exchange(r->values[row].copy, fresh));
    return fresh;
}

void RequesterGadget::show(u32 object) {
    const Chars text = label(object);
    if (Record* r = records_.find(object); r != nullptr && r->mode < Mode::Edit) {
        (void)r->field.set_text(text.data(), text.size());
    }
}

void RequesterGadget::notify(u32 object, u32 info) {
    Bus b(*machine_);
    u32 pairs[2 * (kMostItems + 1)] = {GA_ID, b.r16(object + gg_GadgetID)};
    u32 count = 1;
    for (u32 row = 0; row < kind_.count; ++row) {
        if ((kind_.items[row].flags & kNotify) != 0) {
            const u32 value = value_of(object, row, false);
            pairs[count * 2] = kind_.first + row;
            pairs[count * 2 + 1] = value;
            ++count;
        }
    }
    if (b.ok() && records_.find(object) != nullptr) {
        boopsi().notify_attrs(object, pairs, count, info, 0);
    }
}

// --- the requester -----------------------------------------------------------

void RequesterGadget::collect(u32 object, u32 window, Request& to) {
    if (window != 0) {
        to.add(ASL_Window, window);
        to.add(ASL_SleepWindow, 1);
    }
    for (u32 row = 0; row < kind_.count; ++row) {
        const Item& item = kind_.items[row];
        const Record* r = records_.find(object);
        if (item.tag == 0 || r == nullptr) {
            continue;
        }
        const Value& value = r->values[row];
        if ((item.flags & kText) != 0) {
            if (value.given || !value.text.empty()) {
                const u32 at = put_text(*exec_, value.text);
                to.ok = at != 0 && to.texts.push_back(at) && to.ok;
                to.add(item.tag, at);
            }
        } else if (((item.flags & kPointer) == 0 || value.number != 0) &&
                   ((item.flags & kPlace) == 0 || (value.number & kNoPlace) != kNoPlace)) {
            to.add(item.tag, value.number);
        }
    }
}

void RequesterGadget::place_results(u32 object, u32 requester, bool all) {
    Bus b(*machine_);
    for (u32 row = 0; row < kind_.count; ++row) {
        const Item& item = kind_.items[row];
        if (item.bytes == 0 || (!all && (item.flags & kPlace) == 0)) {
            continue;
        }
        const u32 at = requester + item.from;
        const u32 number = item.bytes == 4   ? b.r32(at)
                           : item.bytes == 2 ? b.r16(at)
                                             : b.r8(at);
        Chars text;
        if (!b.ok() || ((item.flags & kText) != 0 && !read_text(b, number, text))) {
            return;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            return;
        }
        Value& value = r->values[row];
        value.number = (item.flags & kSwitch) != 0 && number != 0 ? 1 : number;
        value.text = std::move(text);
        value.given = true;
    }
}

u32 RequesterGadget::request(u32 object, u32 window) {
    window = intuition_->window_open(window) ? window : 0;
    const LibraryUse asl(*exec_, kAsl);
    const u32 requester = asl.call(kAllocAslRequest, {.d = {kind_.type}});
    if (requester == 0) {
        return 0;
    }
    Request tags;
    tags.version = static_cast<u16>(asl.version());
    collect(object, window, tags);
    prepare(object, requester, tags);
    Bus b(*machine_);
    const u32 list = exec_->alloc_vec((tags.tags.size() + 1) * 8, MEMF_PUBLIC | MEMF_CLEAR);
    u32 result = 0;
    if (tags.ok && list != 0) {
        u32 at = list;
        for (const TagItem& item : tags.tags) {
            b.w32(at, item.tag);
            b.w32(at + 4, item.data);
            at += 8;
        }
        const bool ok = asl.call(kAslRequest, {.a = {requester, list}}, true) != 0;
        place_results(object, requester, ok);
        if (ok && records_.find(object) != nullptr) {
            result = chosen(object, requester, tags.version);
            show(object);
            // The window may have been closed meanwhile.
            const u32 info = intuition_->make_gadget_info(window);
            notify(object, info);
            if (info != 0) {
                if (records_.find(object) != nullptr) {
                    redraw(b, object, info);
                }
                intuition_->free_gadget_info(info);
            }
        }
    }
    asl.call(kFreeAslRequest, {.a = {requester}});
    finished(requester);
    exec_->free_vec(list);
    for (const u32 text : tags.texts) {
        exec_->free_vec(text);
    }
    return result;
}

// --- what it looks like ------------------------------------------------------

RequesterGadget::Parts RequesterGadget::parts(const Rect& box) {
    const Edges edges = frame_edges(Frame::Button);
    const i32 width =
        std::min(width_of(box), kMarkWidth + edges.left + edges.right + 2 * kPadX);
    return {Rect{box.x0, box.y0, box.x1 - width, box.y1},
            Rect{box.x1 - width + 1, box.y0, box.x1, box.y1}};
}

void RequesterGadget::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
    }
    const Record* r = object != cl ? records_.find(object) : nullptr;
    const sombrero::Font font =
        font_of(b, *graphics_, r != nullptr ? r->common.font : 0, draw_info);
    const Edges field = frame_edges(Frame::Field);
    const Edges button = frame_edges(Frame::Button);
    const i32 wide = static_cast<i32>(graphics_->font_metrics(font.id).x_size);
    const i32 width = b.r32(msg + gpd_Which) == GDOMAIN_MAXIMUM
                          ? sombrero::kNoLimit
                          : field.left + field.right + button.left + button.right + 4 * kPadX +
                                kMarkWidth + kFewestChars * wide;
    // One line, however much room there is.
    const i32 height = 2 * kPadY + std::max(font.height + field.top + field.bottom,
                                            kMarkHeight + button.top + button.bottom);
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(std::min(width, sombrero::kNoLimit)));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(std::min(height, sombrero::kNoLimit)));
}

void RequesterGadget::render(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    const Rect box = gadget_box(b, object, info);
    Record* r = records_.find(object);
    const sombrero::Font font = font_of(b, *graphics_, r->common.font, draw_info);
    Painter painter(b, *intuition_, *graphics_, b.r32(msg + gpr_RPort), draw_info);
    r = records_.find(object);
    if (r == nullptr || !painter.ok() || !b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    const sombrero::Canvas& canvas = painter.canvas();
    const Parts p = parts(box);
    const bool edits = editable(*r);
    const u32 sign = mark(*r);
    const Mode mode = r->mode;
    const sombrero::State state{r->pressed, disabled, false};
    // Fonts are drawn by functions that a program may replace, and which may
    // change the text or do away with the object.
    sombrero::TextLine line = r->field.line();
    const Frame frame = edits ? Frame::Field : Frame::Display;
    if (p.field.x0 <= p.field.x1) {
        const Rect room = inside(p.field, frame);
        paint_frame(canvas, frame, p.field, {false, disabled, false});
        if (edits) {
            line.paint(canvas, font, inside(room, Edges{kPadX, 0, kPadX, 0}),
                       sombrero::Align::Start, mode >= Mode::Edit, disabled);
        } else {
            paint_text(canvas, font, inside(room, Edges{kPadX, 0, kPadX, 0}),
                       {line.text.data(), line.length(), -1}, sombrero::Align::Start,
                       pen_of(canvas, disabled ? sombrero::Role::GhostText
                                               : sombrero::Role::Text));
            if (disabled && !themed(canvas)) {
                paint_ghost(canvas, room);
            }
        }
    }
    const Rect room = inside(p.button, Frame::Button);
    paint_frame(canvas, Frame::Button, p.button, state);
    paint_mark(canvas, room, sign, text_pen(canvas, state));
    if (disabled && !themed(canvas)) {
        paint_ghost(canvas, room);
    }
    if (mode == Mode::Keys) {
        paint_frame(canvas, Frame::Focus, inside(room, Edges{1, 1, 1, 1}), {}, false);
    }
    if (r = records_.find(object); r != nullptr) {
        r->field.set_shown(line.shown);
    }
}

// --- the user ----------------------------------------------------------------

void RequesterGadget::press(Bus& b, u32 object, u32 info, bool on) {
    if (Record* r = records_.find(object); r != nullptr && r->pressed != on) {
        r->pressed = on;
        redraw(b, object, info);
    }
}

u32 RequesterGadget::place_under(Bus& b, u32 object, u32 info, i32 x) {
    const Rect box = gadget_box(b, object, info);
    const u32 draw_info = b.r32(info + gi_DrInfo);
    const Record* r = records_.find(object);
    const sombrero::Font font =
        font_of(b, *graphics_, r != nullptr ? r->common.font : 0, draw_info);
    const Painter painter(b, *intuition_, *graphics_, b.r32(info + gi_RastPort), draw_info);
    r = records_.find(object);
    const Rect field = parts(Rect{0, 0, width_of(box) - 1, height_of(box) - 1}).field;
    return r != nullptr && painter.ok()
               ? r->field.place_at(painter.canvas(), font,
                                   x - inside(field, Frame::Field).x0 - kPadX)
               : 0;
}

u32 RequesterGadget::activate(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    if (r->common.read_only || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0 || info == 0) {
        return GMR_NOREUSE;
    }
    r->edited = false;
    r->field.begin();
    if (b.r32(msg + gpi_IEvent) == 0) {
        r->mode = editable(*r) ? Mode::Edit : Mode::Keys;
        r->field.set_cursor(r->field.length());
        redraw(b, object, info);
        return GMR_MEACTIVE;
    }
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    if (x < parts(Rect{0, 0, width_of(box) - 1, height_of(box) - 1}).button.x0 && editable(*r)) {
        r->mode = Mode::Mark;
        const u32 place = place_under(b, object, info, x);
        if (r = records_.find(object); r == nullptr) {
            return GMR_NOREUSE;
        }
        r->field.set_cursor(place);
        redraw(b, object, info);
        return GMR_MEACTIVE;
    }
    r->mode = Mode::Mouse;
    press(b, object, info, true);
    return GMR_MEACTIVE;
}

// The button was let go over, or a key did the same: the program is told.
u32 RequesterGadget::done(Bus& b, u32 object, u32 msg) {
    press(b, object, b.r32(msg + gpi_GInfo), false);
    b.w32(b.r32(msg + gpi_Termination), b.r16(object + gg_GadgetID));
    return GMR_NOREUSE | GMR_VERIFY;
}

u32 RequesterGadget::input(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    if (!b.ok()) {
        return GMR_NOREUSE;
    }
    if (kind == IECLASS_RAWKEY) {
        return key(b, object, msg, code, b.r16(event + ie_Qualifier));
    }
    if (kind != IECLASS_RAWMOUSE) {
        return GMR_MEACTIVE;
    }
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    const i32 y = word(b, msg + gpi_MouseY);
    const i32 split = parts(Rect{0, 0, width_of(box) - 1, height_of(box) - 1}).button.x0;
    const bool within = x >= 0 && y >= 0 && x < width_of(box) && y < height_of(box);
    const bool over = within && x >= split;
    if (code == IECODE_RBUTTON) {
        return GMR_REUSE;
    }
    if (code == IECODE_LBUTTON) {
        if (r->mode == Mode::Keys || !within) {
            // What was typed counts, and the click does what it does there.
            b.w32(b.r32(msg + gpi_Termination), 0);
            return r->edited ? GMR_REUSE | GMR_VERIFY : GMR_REUSE;
        }
        r->mode = over ? Mode::Mouse : Mode::Mark;
    }
    switch (r->mode) {
    case Mode::Mouse:
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            return over ? done(b, object, msg) : GMR_NOREUSE;
        }
        press(b, object, info, over);
        break;
    case Mode::Mark: {
        const u32 place = place_under(b, object, info, x);
        if (r = records_.find(object); r == nullptr) {
            return GMR_NOREUSE;
        }
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            r->mode = Mode::Edit;
        }
        if (r->field.cursor() != place || code == IECODE_LBUTTON) {
            r->field.set_cursor(place, code != IECODE_LBUTTON);
            redraw(b, object, info);
        }
        break;
    }
    default:
        break;
    }
    return GMR_MEACTIVE;
}

u32 RequesterGadget::key(Bus& b, u32 object, u32 msg, u32 code, u32 qualifier) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const bool edits = r->mode >= Mode::Edit;
    if (r->mode == Mode::Mouse) {
        return GMR_MEACTIVE;
    }
    if (code == kRawTab) {
        b.w32(b.r32(msg + gpi_Termination), 0);
        return GMR_NOREUSE | (r->edited ? GMR_VERIFY : 0) |
               ((qualifier & kShift) != 0 ? GMR_PREVACTIVE : GMR_NEXTACTIVE);
    }
    if (code == kRawEscape) {
        if (r->edited && r->field.restore()) {
            r->edited = false;
        }
        return GMR_NOREUSE;
    }
    if (!edits) {
        switch (code) {
        case kRawSpace:
        case kRawReturn:
        case kRawEnter:
            press(b, object, info, true);
            break;
        case kRawSpace | IECODE_UP_PREFIX:
        case kRawReturn | IECODE_UP_PREFIX:
        case kRawEnter | IECODE_UP_PREFIX:
            // The key that made the gadget active may still be held.
            return r->pressed ? done(b, object, msg) : GMR_MEACTIVE;
        default:
            break;
        }
        return GMR_MEACTIVE;
    }
    if (code == kRawReturn || code == kRawEnter) {
        b.w32(b.r32(msg + gpi_Termination), 0);
        return GMR_NOREUSE | GMR_VERIFY;
    }
    if ((code & IECODE_UP_PREFIX) != 0) {
        return GMR_MEACTIVE;
    }
    TextEdit& field = r->field;
    const bool shift = (qualifier & kShift) != 0;
    const bool alt = (qualifier & kAlt) != 0;
    const TextEdit::Move left = shift ? TextEdit::Move::Start
                                : alt ? TextEdit::Move::WordLeft
                                      : TextEdit::Move::Left;
    const TextEdit::Move right = shift ? TextEdit::Move::End
                                 : alt ? TextEdit::Move::WordRight
                                       : TextEdit::Move::Right;
    bool changed = false;
    switch (code) {
    case kRawLeft:
        field.move(left);
        break;
    case kRawRight:
        field.move(right);
        break;
    case kRawBackspace:
        changed = shift || alt ? field.erase_to(left) : field.erase_left();
        break;
    case kRawDelete:
        changed = shift || alt ? field.erase_to(right) : field.erase_right();
        break;
    default: {
        u8 character = 0;
        if (!intuition_->typed_character(static_cast<u16>(code),
                                         static_cast<u16>(qualifier & ~kRightAmiga), character)) {
            return GMR_MEACTIVE;
        }
        if (r = records_.find(object); r == nullptr) {
            return GMR_NOREUSE;
        }
        if ((qualifier & kRightAmiga) != 0) {
            const u8 letter = key_fold(character);
            changed = letter == 'x' ? r->field.clear() : letter == 'q' && r->field.undo();
        } else if ((character & 0x7F) >= 0x20 && character != 0x7F) {
            changed = r->field.insert(character);
        }
        break;
    }
    }
    r->edited = r->edited || changed;
    redraw(b, object, info);
    return GMR_MEACTIVE;
}

}
