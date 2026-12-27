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

#include "edit_gadget.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "clip.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <limits>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Align;
using sombrero::Canvas;
using sombrero::Edges;
using sombrero::Entry;
using sombrero::Frame;
using sombrero::TextEdit;
using sombrero::TextLine;

namespace {

constexpr u32 kDefaultChars = 128;      // STRINGA_MaxChars, with the NUL
constexpr u32 kDefaultDigits = 10;      // INTEGER_MaxChars, without
constexpr u32 kMostChars = kMostText;
constexpr u32 kDefaultVisible = 4;
constexpr u32 kLeastDigits = 3;         // shown where a program asks for none
constexpr i32 kPadX = 2;
constexpr i32 kPadY = 1;
constexpr i32 kCursorRoom = 2;
constexpr i32 kArrowWidth = 16;
constexpr u32 kRepeatTicks = 4;         // before an arrow held repeats
constexpr u32 kPasteTicks = 30;         // for the clipboard to answer in
constexpr u32 kActiveGadget = 0x4000;   // GACT_ACTIVEGADGET
constexpr u32 kJustify = GACT_STRINGCENTER | GACT_STRINGRIGHT;
constexpr u32 kTabCode = 9;
constexpr u8 kVeil = '*';

constexpr i32 kLeast = std::numeric_limits<i32>::min();
constexpr i32 kGreatest = std::numeric_limits<i32>::max();

u8 upper(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)
               ? static_cast<u8>(c - 0x20)
               : c;
}

bool control(u8 c) { return c < 0x20 || (c >= 0x7F && c < 0xA0); }

Entry entry_of(u32 hook_type) {
    switch (hook_type) {
    case SHK_IPADDRESS:
        return Entry::Address;
    case SHK_FLOAT:
        return Entry::Real;
    case SHK_HEXIDECIMAL:
        return Entry::Hex;
    case SHK_TELEPHONE:
        return Entry::Telephone;
    default:
        return Entry::Any;
    }
}

// A pen of STRINGA_Pens or of STRINGA_ActivePens: two words, the ground and
// the text, or two bytes in the lower word, as strgclass has them, the
// other way round.
i32 ground_pen(u32 data) {
    return static_cast<i32>((data >> 16) != 0 ? data >> 16 & 0xFF : data >> 8 & 0xFF);
}

void set_accepting(TextEdit& edit, const Entry& entry) {
    edit.set_accept(entry == Entry::Any ? nullptr
                                        : +[](void* ctx, const u8* chars, u32 length) {
                                              return lets_in(*static_cast<const Entry*>(ctx),
                                                             chars, length);
                                          },
                    const_cast<Entry*>(&entry));
}

}

void EditGadget::begin(Clip* clip, bool number) {
    clip_ = clip;
    number_ = number;
    records_.clear();
}

u32 EditGadget::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    EditGadget& self = owner<EditGadget>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
        return self.make(b, cl, object, msg);
    }
    if (method == GM_DOMAIN) {
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    }
    const Record* r = self.records_.find(object);
    if (r == nullptr) {
        return boopsi.call_super(cl, object, msg);
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        const u32 count = boopsi.call_super(cl, object, msg) +
                          self.set(b, object, b.r32(msg + 4), false);
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return boopsi.call_super(cl, object, msg);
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
        self.go_inactive(b, object, msg);
        return 0;
    case GM_KEYTEST: {
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        return typed != 0 && typed == r->common.key ? GMR_GADGETHIT : 0;
    }
    case GM_KEYGOACTIVE:    // the window makes it active instead
    case GM_KEYGOINACTIVE:
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

// --- the object and its attributes ----------------------------------------------

u32 EditGadget::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 made = boopsi().call_super(cl, object, msg);
    if (made == 0) {
        return 0;
    }
    const u32 list = b.r32(msg + 4);
    if (Record* r = records_.add(made); r != nullptr) {
        r->info = made + b.r16(cl + cl_InstOffset);
        r->visible = number_ ? 0 : kDefaultVisible;
        r->value = r->arrows = number_;
        r->least = kLeast;
        r->greatest = kGreatest;
        b.w32(r->info + si_Extension, r->info + StringInfo_SIZEOF);
        b.w32(made + gg_SpecialInfo, r->info);
        if (clip_ != nullptr) {
            clip_->start();
        }
        if (make_buffers(b, made, list)) {
            set(b, made, list, true);
        } else {
            records_.remove(made);
        }
    }
    if (records_.find(made) == nullptr) {
        boopsi().dispose_object(made);
        return 0;
    }
    return made;
}

// The buffers of the StringInfo: those the program gave, and one block for
// the others.
bool EditGadget::make_buffers(Bus& b, u32 object, u32 list) {
    u32 most = number_ ? kDefaultDigits + 1 : kDefaultChars;
    u32 buffers[3]{};
    u32 type = SHK_CUSTOM;
    for (Tags t(b, list); t.next();) {
        switch (t.tag) {
        case STRINGA_MaxChars:
            most = number_ ? most : t.data & 0xFFFF;
            break;
        case INTEGER_MaxChars:
            most = number_ ? (t.data & 0xFFFF) + 1 : most;
            break;
        case STRINGA_Buffer:
            buffers[0] = t.data;
            break;
        case STRINGA_UndoBuffer:
            buffers[1] = t.data;
            break;
        case STRINGA_WorkBuffer:
            buffers[2] = t.data;
            break;
        case STRINGA_HookType:
            type = t.data & 0xFFFF;
            break;
        default:
            break;
        }
    }
    most = most == 0 ? kDefaultChars : std::min(most, kMostChars);
    const u32 room = (most + 3) & ~3u;
    const bool given = buffers[0] != 0;
    const u32 bytes = room * static_cast<u32>(std::count(buffers, buffers + 3, 0u));
    const u32 owned = bytes != 0 ? exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    Record* r = records_.find(object);
    if (r == nullptr || (bytes != 0 && owned == 0)) {
        if (owned != 0) {
            exec_->free_mem(owned, bytes);
        }
        return false;
    }
    r->owned = owned;
    r->owned_bytes = bytes;
    u32 next = owned;
    for (u32& buffer : buffers) {
        if (buffer == 0) {
            buffer = next;
            next += room;
        }
    }
    const u32 extend = r->info + StringInfo_SIZEOF;
    b.w32(r->info + si_Buffer, buffers[0]);
    b.w32(r->info + si_UndoBuffer, buffers[1]);
    b.w32(extend + sex_WorkBuffer, buffers[2]);
    b.w16(r->info + si_MaxChars, std::min(most, 0x7FFFu));
    r->most = most;
    r->edit.set_most(most - 1);
    r->hook_type = type;
    r->entry = number_ ? Entry::Number : entry_of(type);
    // The record stays where it is for as long as the object lives.
    set_accepting(r->edit, r->entry);
    r->edit.set_veil(type == SHK_PASSWORD ? kVeil : u8{0});
    if (given) {
        take_buffer(b, object);
    }
    return b.ok();
}

void EditGadget::dispose(u32 object) {
    const Record* r = records_.find(object);
    const u32 font = r->common.font;
    const u32 owned = r->owned;
    const u32 bytes = r->owned_bytes;
    records_.remove(object);
    gone(object);
    if (font != 0) {
        graphics_->close_font(font);
    }
    if (owned != 0) {
        exec_->free_mem(owned, bytes);
    }
}

i32 EditGadget::number_in(const Record& r) const {
    const i32 number = sombrero::number_of(r.edit.text(), r.edit.length());
    return number_ ? sombrero::stepped(number, 0, r.least, r.greatest) : number;
}

void EditGadget::set_number(Record& r, i32 number) {
    if (number_) {
        number = sombrero::stepped(number, 0, r.least, r.greatest);
    }
    const sombrero::Digits digits = sombrero::digits_of(number);
    r.edit.set_text(digits.chars, digits.length);
}

u32 EditGadget::set(Bus& b, u32 object, u32 list, bool fresh) {
    u32 count = 0;
    bool numbered = fresh && number_;
    i32 number = numbered ? 0 : number_in(*records_.find(object));
    bool placed = false;
    u32 position = 0;
    bool marks = false;
    u32 mark = 0;
    const u32 info = records_.find(object)->info;
    const u32 extend = info + StringInfo_SIZEOF;
    const auto mode = [&](u32 bit, bool on) {
        const u32 modes = b.r32(extend + sex_InitialModes);
        b.w32(extend + sex_InitialModes, on ? modes | bit : modes & ~bit);
    };
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Chars text;
        if (t.tag == STRINGA_TextVal && !number_ && !read_text(b, t.data, text)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            return count;
        }
        switch (t.tag) {
        case STRINGA_TextVal:
            if (number_) {
                --count;
                break;
            }
            if (r->value) {
                r->value = false;
            } else if (text == r->edit.characters() && !fresh) {
                --count;  // it shows that already
                break;
            }
            r->edit.set_text(text.data(), text.size());
            numbered = false;
            break;
        case STRINGA_LongVal:
            if (number_) {
                --count;
                break;
            }
            r->value = numbered = true;
            number = static_cast<i32>(t.data);
            break;
        case INTEGER_Number:
            numbered |= number_;
            number = static_cast<i32>(t.data);
            break;
        case INTEGER_Minimum:
            numbered |= number_;
            r->least = static_cast<i32>(t.data);
            break;
        case INTEGER_Maximum:
            numbered |= number_;
            r->greatest = static_cast<i32>(t.data);
            break;
        case INTEGER_Arrows:
            r->arrows = number_ && t.data != 0;
            break;
        case INTEGER_SkipVal:
            r->step = static_cast<__INT16_TYPE__>(t.data);
            break;
        case STRINGA_MinVisible:
        case INTEGER_MinVisible:
            r->visible = t.data & 0xFFFF;
            break;
        case STRINGA_BufferPos:
            placed = true;
            position = t.data & 0xFFFF;
            break;
        case STRINGA_DispPos:
            r->edit.set_shown(t.data & 0xFFFF);
            break;
        case STRINGA_Mark:
            marks = true;
            mark = t.data;
            break;
        case STRINGA_AllowMarking:
            r->marking = t.data != 0;
            if (!r->marking) {
                r->edit.drop_mark();
            }
            break;
        case STRINGA_InterimUpdates:
            r->interim = t.data != 0;
            break;
        case STRINGA_Font:
            b.w32(extend + sex_Font, t.data);
            break;
        case STRINGA_Pens:
            r->pen = static_cast<i32>(t.data & 0xFF);
            r->ground = ground_pen(t.data);
            b.w16(extend + sex_Pens, (t.data & 0xFF) << 8 | static_cast<u32>(r->ground));
            break;
        case STRINGA_ActivePens:
            r->active_pen = static_cast<i32>(t.data & 0xFF);
            r->active_ground = ground_pen(t.data);
            b.w16(extend + sex_ActivePens,
                  (t.data & 0xFF) << 8 | static_cast<u32>(r->active_ground));
            break;
        case STRINGA_AltKeyMap:
            b.w32(info + si_AltKeyMap, t.data);
            break;
        case STRINGA_EditHook:
            b.w32(extend + sex_EditHook, t.data);
            break;
        case STRINGA_EditModes:
            b.w32(extend + sex_InitialModes, t.data);
            break;
        case STRINGA_ReplaceMode:
            mode(SGM_REPLACE, t.data != 0);
            break;
        case STRINGA_FixedFieldMode:
            mode(SGM_FIXEDFIELD, t.data != 0);
            break;
        case STRINGA_NoFilterMode:
            mode(SGM_NOFILTER, t.data != 0);
            break;
        case STRINGA_ExitHelp:
            mode(SGM_EXITHELP, t.data != 0);
            break;
        case STRINGA_Justification:
            b.w16(object + gg_Activation,
                  (b.r16(object + gg_Activation) & ~kJustify) | (t.data & kJustify));
            break;
        default:
            if (!r->common.set(t.tag, t.data, font)) {
                --count;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    Record* r = records_.find(object);
    if (r == nullptr) {
        return count;
    }
    if (numbered) {
        set_number(*r, number);
    }
    if (fresh || placed) {
        r->edit.set_cursor(placed ? position : r->edit.length());
    }
    if (marks) {
        const u32 first = mark >> 16;
        const u32 last = mark & 0xFFFF;
        if (!r->marking || first == 0xFFFF || last == 0xFFFF) {
            r->edit.drop_mark();
        } else {
            r->edit.set_cursor(first);
            r->edit.set_cursor(last, true);
        }
    }
    r->edit.set_replacing((b.r32(extend + sex_InitialModes) & (SGM_REPLACE | SGM_FIXEDFIELD)) != 0);
    // What the program sets it knows.
    r->told = r->edit.characters();
    r->told_number = number_in(*r);
    r->told_interim = false;
    write_info(b, object);
    return count;
}

bool EditGadget::get(Bus& b, u32 object, u32 attr, u32& value) {
    const Record& r = *records_.find(object);
    const u32 extend = r.info + StringInfo_SIZEOF;
    const u32 modes = b.r32(extend + sex_InitialModes);
    switch (attr) {
    case GA_ReadOnly:
        value = r.common.read_only ? 1 : 0;
        return true;
    case GA_TextAttr:
        value = r.common.text_attr;
        return true;
    case STRINGA_TextVal:
    case STRINGA_Buffer:
        value = b.r32(r.info + si_Buffer);
        return true;
    case STRINGA_UndoBuffer:
        value = b.r32(r.info + si_UndoBuffer);
        return true;
    case STRINGA_WorkBuffer:
        value = b.r32(extend + sex_WorkBuffer);
        return true;
    case STRINGA_LongVal:
        value = static_cast<u32>(number_in(r));
        return true;
    case STRINGA_MaxChars:
        value = r.most;
        return true;
    case STRINGA_BufferPos:
        value = r.edit.cursor();
        return true;
    case STRINGA_DispPos:
        value = b.r16(r.info + si_DispPos);
        return true;
    case STRINGA_MinVisible:
        value = r.visible;
        return true;
    case STRINGA_Mark:
    case STRINGA_GetBlockPos:
        value = r.edit.marked() ? r.edit.mark_first() << 16 | (r.edit.mark_last() & 0xFFFF)
                                : 0xFFFFFFFF;
        return true;
    case STRINGA_AllowMarking:
        value = r.marking ? 1 : 0;
        return true;
    case STRINGA_InterimUpdates:
        value = r.interim ? 1 : 0;
        return true;
    case STRINGA_HookType:
        value = r.hook_type;
        return true;
    case STRINGA_EditHook:
        value = b.r32(extend + sex_EditHook);
        return true;
    case STRINGA_Font:
        value = b.r32(extend + sex_Font);
        return true;
    case STRINGA_AltKeyMap:
        value = b.r32(r.info + si_AltKeyMap);
        return true;
    case STRINGA_EditModes:
        value = modes;
        return true;
    case STRINGA_ReplaceMode:
        value = (modes & SGM_REPLACE) != 0 ? 1 : 0;
        return true;
    case STRINGA_FixedFieldMode:
        value = (modes & SGM_FIXEDFIELD) != 0 ? 1 : 0;
        return true;
    case STRINGA_NoFilterMode:
        value = (modes & SGM_NOFILTER) != 0 ? 1 : 0;
        return true;
    case STRINGA_ExitHelp:
        value = (modes & SGM_EXITHELP) != 0 ? 1 : 0;
        return true;
    case STRINGA_Justification:
        value = b.r16(object + gg_Activation) & kJustify;
        return true;
    default:
        break;
    }
    if (!number_) {
        return false;
    }
    switch (attr) {
    case INTEGER_Number:
        value = static_cast<u32>(number_in(r));
        return true;
    case INTEGER_MaxChars:
        value = r.most - 1;
        return true;
    case INTEGER_Minimum:
        value = static_cast<u32>(r.least);
        return true;
    case INTEGER_Maximum:
        value = static_cast<u32>(r.greatest);
        return true;
    case INTEGER_Arrows:
        value = r.arrows ? 1 : 0;
        return true;
    case INTEGER_SkipVal:
        value = static_cast<u32>(r.step);
        return true;
    case INTEGER_MinVisible:
        value = r.visible;
        return true;
    default:
        return false;
    }
}

// The StringInfo and its buffer as the text is now.
void EditGadget::write_info(Bus& b, u32 object) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const u32 buffer = b.r32(r->info + si_Buffer);
    const u32 length = std::min(r->edit.length(), r->most - 1);
    for (u32 i = 0; i < length; ++i) {
        b.w8(buffer + i, r->edit.text()[i]);
    }
    b.w8(buffer + length, 0);
    b.w16(r->info + si_NumChars, length);
    b.w16(r->info + si_BufferPos, r->edit.cursor());
    b.w16(r->info + si_DispPos, std::min(r->edit.line().shown, length));
    b.w32(r->info + si_LongInt, r->value ? static_cast<u32>(number_in(*r)) : 0);
}

// Programs write a text into the buffer themselves and refresh the gadget.
void EditGadget::take_buffer(Bus& b, u32 object) {
    Record* r = records_.find(object);
    const u32 buffer = b.r32(r->info + si_Buffer);
    u32 length = 0;
    bool same = true;
    for (; length + 1 < r->most; ++length) {
        const u32 c = b.r8(buffer + length);
        if (c == 0 || !b.ok()) {
            break;
        }
        same = same && length < r->edit.length() && r->edit.text()[length] == c;
    }
    if (!b.ok() || (same && length == r->edit.length())) {
        return;
    }
    Chars text;
    u8* to = nullptr;
    if (!text.start(length, to)) {
        return;
    }
    for (u32 i = 0; i < length; ++i) {
        to[i] = static_cast<u8>(b.r8(buffer + i));
    }
    r->edit.set_text(text.data(), text.size());
    r->edit.set_cursor(b.r16(r->info + si_BufferPos));
    r->told = r->edit.characters();
    r->told_number = number_in(*r);
    b.w16(r->info + si_NumChars, length);
}

// --- its picture --------------------------------------------------------------

EditGadget::Look EditGadget::look_of(Bus& b, u32 object, u32 info) {
    const Record& r = *records_.find(object);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const u32 given = b.r32(r.info + StringInfo_SIZEOF + sex_Font);
    const u32 justify = b.r16(object + gg_Activation) & kJustify;
    const bool arrows = r.arrows;
    const u32 font = given != 0 ? given : r.common.font;
    Look look;
    look.field = gadget_box(b, object, info);
    look.align = justify == GACT_STRINGCENTER  ? Align::Centre
                 : justify == GACT_STRINGRIGHT ? Align::End
                                               : Align::Start;
    // Arrows that leave no room for a number are left out.
    if (arrows && width_of(look.field) >= 3 * kArrowWidth) {
        const i32 x = look.field.x1;
        look.more = Rect{x - kArrowWidth + 1, look.field.y0, x, look.field.y1};
        look.less = Rect{x - 2 * kArrowWidth + 1, look.field.y0, x - kArrowWidth, look.field.y1};
        look.field.x1 = look.less.x0 - 1;
    }
    look.text = inside(inside(look.field, Frame::Field), Edges{kPadX, 0, kPadX, 0});
    look.font = font_of(b, *graphics_, font, draw_info);
    return look;
}

void EditGadget::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    const Record* r = object != cl ? records_.find(object) : nullptr;
    u32 visible = r != nullptr ? r->visible : number_ ? 0 : kDefaultVisible;
    bool arrows = r != nullptr ? r->arrows : number_;
    u32 font_at = r == nullptr ? 0 : b.r32(r->info + StringInfo_SIZEOF + sex_Font);
    font_at = font_at == 0 && r != nullptr ? r->common.font : font_at;
    if (r == nullptr) {
        // Asked of the class, for the attributes of a gadget to be made.
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            visible = t.tag == STRINGA_MinVisible || (number_ && t.tag == INTEGER_MinVisible)
                          ? t.data & 0xFFFF
                          : visible;
            arrows = number_ && t.tag == INTEGER_Arrows ? t.data != 0 : arrows;
        }
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
    }
    const sombrero::Font font = font_of(b, *graphics_, font_at, draw_info);
    i32 one = 1;
    if (number_) {
        for (u8 digit = '0'; digit <= '9'; ++digit) {
            one = std::max(one, static_cast<i32>(graphics_->text_width(font.id, &digit, 1)));
        }
    } else {
        one = std::max(one, graphics_->font_metrics(font.id).x_size);
    }
    const u32 which = b.r32(msg + gpd_Which);
    const i64 characters = i64{visible != 0 ? visible : kLeastDigits} *
                           (which == GDOMAIN_NOMINAL ? 2 : 1);
    const Edges edges = frame_edges(Frame::Field);
    i64 width = characters * one + kCursorRoom + edges.left + edges.right + 2 * kPadX +
                (arrows ? 2 * kArrowWidth : 0);
    i32 height = font.height + edges.top + edges.bottom + 2 * kPadY;
    if (which == GDOMAIN_MAXIMUM) {
        width = height = sombrero::kNoLimit;
    }
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(std::min<i64>(width, sombrero::kNoLimit)));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(std::min(height, sombrero::kNoLimit)));
}

void EditGadget::render(Bus& b, u32 object, u32 msg) {
    if (!records_.find(object)->active) {
        take_buffer(b, object);
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    const Look look = look_of(b, object, info);
    const Record* r = records_.find(object);
    if (r == nullptr || !b.ok() || width_of(look.field) <= 0 || height_of(look.field) <= 0) {
        return;
    }
    TextLine line = r->edit.line();
    const bool active = r->active;
    const bool read_only = r->common.read_only;
    const Record::Held held = r->lit ? r->held : Record::Held::None;
    line.ink = active ? r->active_pen : r->pen;
    line.ground = active ? r->active_ground : r->ground;
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const Canvas& canvas = painter.canvas();
        // The frame takes the same room whether it is sunken or not.
        const Rect room = inside(look.field, Frame::Field);
        paint_frame(canvas, read_only ? Frame::Display : Frame::Field, look.field, {}, true,
                    read_only ? sombrero::kSkinFill : line.ground);
        paint_fill(canvas, room,
                   line.ground >= 0 ? static_cast<u8>(line.ground)
                                    : pen_of(canvas, sombrero::Role::Ground));
        line.paint(canvas, look.font, look.text, look.align, active, disabled);
        if (disabled && !themed(canvas)) {
            paint_ghost(canvas, room);
        }
        if (look.less.x0 <= look.less.x1) {
            using Held = Record::Held;
            paint_arrow_button(canvas, look.less, chrome::Arrow::Down,
                               {held == Held::Less, disabled, false});
            paint_arrow_button(canvas, look.more, chrome::Arrow::Up,
                               {held == Held::More, disabled, false});
        }
    }
    if (Record* now = records_.find(object); now != nullptr) {
        now->edit.set_shown(line.shown);
        b.w16(now->info + si_DispPos, line.shown);
        b.w16(now->info + si_CLeft, static_cast<u32>(look.text.x0));
        b.w16(now->info + si_CTop, static_cast<u32>(look.text.y0));
    }
}

// The place in the text at x of the gadget; past an end of what is shown the
// next one hidden there, with hidden.
u32 EditGadget::place_at(Bus& b, u32 object, u32 info, i32 x, bool hidden) {
    const Look look = look_of(b, object, info);
    const Record* r = records_.find(object);
    if (r == nullptr || info == 0) {
        return 0;
    }
    TextLine line = r->edit.line();
    x += gadget_box(b, object, info).x0;
    if (hidden && x < look.text.x0 && line.shown > 0) {
        return line.shown - 1;
    }
    Painter painter(b, *intuition_, *graphics_, b.r32(info + gi_RastPort),
                    b.r32(info + gi_DrInfo));
    if (!painter.ok()) {
        return line.cursor;
    }
    return line.place_at(painter.canvas(), look.font, look.text, look.align, r->active, x) +
           (hidden && x > look.text.x1 ? 1 : 0);
}

// --- telling of it ------------------------------------------------------------

void EditGadget::tell(Bus& b, u32 object, u32 info, bool interim) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const i32 number = number_in(*r);
    const bool news = number_ ? number != r->told_number
                              : !(r->told == r->edit.characters());
    if (!news && (interim || !r->told_interim)) {
        return;
    }
    r->told = r->edit.characters();
    r->told_number = number;
    r->told_interim = interim;
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID),
                         number_    ? INTEGER_Number
                         : r->value ? STRINGA_LongVal
                                    : STRINGA_TextVal,
                         r->value ? static_cast<u32>(number) : b.r32(r->info + si_Buffer)};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, info, interim ? OPUF_INTERIM : 0);
    }
}

void EditGadget::changed(Bus& b, u32 object, u32 info) {
    write_info(b, object);
    redraw(b, object, info);
    if (const Record* r = records_.find(object); r != nullptr && r->interim) {
        tell(b, object, info, true);
    }
}

// --- input ----------------------------------------------------------------------

u32 EditGadget::go_active(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    if (r->common.read_only || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
        return GMR_NOREUSE;
    }
    take_buffer(b, object);
    r->active = true;
    r->held = Record::Held::None;
    r->paste = 0;
    r->edit.begin();
    const u32 undo = b.r32(r->info + si_UndoBuffer);
    for (u32 i = 0; i < r->edit.length(); ++i) {
        b.w8(undo + i, r->edit.text()[i]);
    }
    b.w8(undo + r->edit.length(), 0);
    b.w16(object + gg_Activation, b.r16(object + gg_Activation) | kActiveGadget);
    if (b.r32(msg + gpi_IEvent) == 0) {
        redraw(b, object, b.r32(msg + gpi_GInfo));
        return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    const Ending ending = press(b, object, msg);
    if (ending.result == 0 && records_.find(object) != nullptr) {
        return GMR_MEACTIVE;
    }
    b.w32(b.r32(msg + gpi_Termination), ending.code);
    return ending.result != 0 ? ending.result : GMR_NOREUSE;
}

void EditGadget::go_inactive(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    (void)finish(b, object, info, 0, 0);
    Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    r->active = false;
    r->held = Record::Held::None;
    r->lit = false;
    r->edit.drop_mark();
    b.w16(object + gg_Activation, b.r16(object + gg_Activation) & ~kActiveGadget);
    redraw(b, object, info);
}

// The editing is over: a number is put into its range, and the targets hear
// of what it came to.
EditGadget::Ending EditGadget::finish(Bus& b, u32 object, u32 info, u32 result, u32 code) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return {GMR_NOREUSE, 0};
    }
    if (number_) {
        const i32 number = number_in(*r);
        const sombrero::Digits digits = sombrero::digits_of(number);
        if (r->edit.length() != digits.length ||
            !std::equal(digits.chars, digits.chars + digits.length, r->edit.text())) {
            r->edit.become(digits.chars, digits.length, digits.length);
        }
        code = static_cast<u32>(number) & 0xFFFF;
    }
    write_info(b, object);
    tell(b, object, info, false);
    return {result, code};
}

u32 EditGadget::input(Bus& b, u32 object, u32 msg) {
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = event != 0 ? b.r8(event + ie_Class) : 0;
    if (!b.ok()) {
        return GMR_NOREUSE;
    }
    Ending ending;
    switch (kind) {
    case IECLASS_RAWKEY:
        ending = key(b, object, msg);
        break;
    case IECLASS_RAWMOUSE:
        ending = pointer(b, object, msg);
        break;
    case IECLASS_TIMER:
        tick(b, object, msg);
        break;
    default:
        break;
    }
    if (records_.find(object) == nullptr) {
        return GMR_NOREUSE;
    }
    if (ending.result != 0) {
        b.w32(b.r32(msg + gpi_Termination), ending.code);
    }
    return ending.result;
}

bool EditGadget::double_click(u64 before, u64 now) {
    constexpr u64 kSecond = 1000000;
    LibraryCall args;
    args.d[0] = static_cast<u32>(before / kSecond);
    args.d[1] = static_cast<u32>(before % kSecond);
    args.d[2] = static_cast<u32>(now / kSecond);
    args.d[3] = static_cast<u32>(now % kSecond);
    return call(intuition_lvo::DoubleClick, args) != 0;
}

u32 EditGadget::call(u32 lvo, const LibraryCall& args) {
    u32 d0 = 0;
    return exec_->call_library(intuition_->intuition_base(), lvo, args, d0) ? d0 : 0;
}

EditGadget::Ending EditGadget::press(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    const i32 y = word(b, msg + gpi_MouseY);
    if (x < 0 || y < 0 || x >= width_of(box) || y >= height_of(box)) {
        return {GMR_REUSE, 0};
    }
    const Look look = look_of(b, object, info);
    if (look.less.x0 <= look.less.x1 && box.x0 + x >= look.less.x0) {
        const bool up = box.x0 + x >= look.more.x0;
        Record* r = records_.find(object);
        r->held = up ? Record::Held::More : Record::Held::Less;
        r->lit = true;
        r->ticks = 0;
        r->active = false;  // no cursor while an arrow is held
        step(b, object, info, up);
        return {};
    }
    const u32 at = place_at(b, object, info, x);
    const bool extend = (b.r16(b.r32(msg + gpi_IEvent) + ie_Qualifier) & kShiftKeys) != 0;
    const u64 now = exec_->now_us();
    Record* r = records_.find(object);
    if (r == nullptr) {
        return {GMR_NOREUSE, 0};
    }
    const bool again = r->clicks != 0 && r->clicked_at == at && !extend;
    const u64 before = r->clicked;
    const bool more = again && double_click(before, now);
    r = records_.find(object);
    if (r == nullptr) {
        return {GMR_NOREUSE, 0};
    }
    r->clicks = more ? r->clicks + 1 : 1;
    r->clicked = now;
    r->clicked_at = at;
    r->held = Record::Held::Text;
    const u8 where[] = {static_cast<u8>(at >> 24), static_cast<u8>(at >> 16),
                        static_cast<u8>(at >> 8), static_cast<u8>(at)};
    static constexpr auto kAt = [](const u8* c) {
        return u32{c[0]} << 24 | u32{c[1]} << 16 | u32{c[2]} << 8 | c[3];
    };
    Edit edit = [](TextEdit& e, const u8* c, u32) { e.set_cursor(kAt(c)); };
    if (r->marking) {
        if (extend) {
            edit = [](TextEdit& e, const u8* c, u32) { e.set_cursor(kAt(c), true); };
        } else if (r->clicks == 2) {
            edit = [](TextEdit& e, const u8* c, u32) { e.mark_word(kAt(c)); };
        } else if (r->clicks == 3) {
            edit = [](TextEdit& e, const u8*, u32) { e.mark_all(); };
        } else if (r->clicks > 3) {
            r->clicks = 0;
        }
    }
    return change(b, object, msg, SGH_CLICK, EO_MOVECURSOR, edit, where, sizeof where);
}

EditGadget::Ending EditGadget::pointer(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 code = b.r16(b.r32(msg + gpi_IEvent) + ie_Code);
    Record* r = records_.find(object);
    using Held = Record::Held;
    const bool arrow = r->held == Held::Less || r->held == Held::More;
    switch (code) {
    case IECODE_RBUTTON:
        return {arrow ? GMR_NOREUSE : GMR_REUSE, 0};
    case IECODE_LBUTTON:
        return press(b, object, msg);
    case IECODE_LBUTTON | IECODE_UP_PREFIX:
        r->held = Held::None;
        return arrow ? finish(b, object, info, GMR_NOREUSE | GMR_VERIFY, 0) : Ending{};
    case IECODE_NOBUTTON:
        break;
    default:
        return {};
    }
    if (arrow) {
        const Rect box = gadget_box(b, object, info);
        const Look look = look_of(b, object, info);
        r = records_.find(object);
        const Rect& on = r->held == Held::Less ? look.less : look.more;
        const i32 x = box.x0 + word(b, msg + gpi_MouseX);
        const i32 y = box.y0 + word(b, msg + gpi_MouseY);
        const bool lit = x >= on.x0 && x <= on.x1 && y >= on.y0 && y <= on.y1;
        if (lit != r->lit) {
            r->lit = lit;
            redraw(b, object, info);
        }
    } else if (r->held == Held::Text && r->marking && r->clicks < 2) {
        drag(b, object, msg);
    }
    return {};
}

// Marks from where the button went down to the pointer.
void EditGadget::drag(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 place = place_at(b, object, info, word(b, msg + gpi_MouseX), true);
    Record* r = records_.find(object);
    const u32 at = r != nullptr ? std::min(place, r->edit.length()) : 0;
    if (r != nullptr && at != r->edit.cursor()) {
        r->edit.set_cursor(at, true);
        write_info(b, object);
        redraw(b, object, info);
    }
}

void EditGadget::tick(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    using Held = Record::Held;
    if (r->paste != 0) {
        take_paste(b, object, msg);
    } else if (r->held == Held::Text) {
        // Past an end of the field what is hidden there scrolls in.
        if (r->marking && r->clicks < 2) {
            drag(b, object, msg);
        }
    } else if (r->held != Held::None && ++r->ticks > kRepeatTicks && r->lit) {
        step(b, object, b.r32(msg + gpi_GInfo), r->held == Held::More);
    }
}

void EditGadget::step(Bus& b, u32 object, u32 info, bool up) {
    Record* r = records_.find(object);
    const i32 number = sombrero::stepped(number_in(*r), up ? i64{r->step} : -i64{r->step},
                                         r->least, r->greatest);
    const sombrero::Digits digits = sombrero::digits_of(number);
    r->edit.become(digits.chars, digits.length, digits.length);
    write_info(b, object);
    redraw(b, object, info);
    tell(b, object, info, true);
}

void EditGadget::copy(const Record& r) {
    Chars text;
    const u32 first = r.edit.mark_first();
    if (clip_ != nullptr && r.hook_type != SHK_PASSWORD && r.edit.marked() &&
        text.copy(r.edit.text() + first, r.edit.mark_last() - first)) {
        clip_->copy(text);
    }
}

// Puts in what the clipboard has, once it has come: its first line, as
// this is one line too.
void EditGadget::take_paste(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    Chars text;
    if (!clip_->answer(r->paste, text)) {
        r->paste = ++r->paste_ticks < kPasteTicks ? r->paste : 0;
        return;
    }
    r->paste = 0;
    const bool all = r->hook_type == SHK_UPPERCASE;
    NothrowArray<u8> line;
    if (!line.reserve(text.size())) {
        return;
    }
    for (u32 i = 0; i < text.size() && text[i] != '\n' && text[i] != '\r' && text[i] != 0; ++i) {
        const u8 c = text[i] == '\t' ? u8{' '} : text[i];
        if (!control(c)) {
            (void)line.push_back(all ? upper(c) : c);
        }
    }
    if (!line.empty()) {
        (void)change(b, object, msg, SGH_KEY, EO_BIGCHANGE,
                     [](TextEdit& e, const u8* c, u32 length) { e.insert(c, length); },
                     line.begin(), line.size());
    }
}

EditGadget::Ending EditGadget::key(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 code = b.r16(event + ie_Code);
    const u32 qualifier = b.r16(event + ie_Qualifier);
    Record* r = records_.find(object);
    if ((code & IECODE_UP_PREFIX) != 0 || !b.ok() ||
        (code >= kFirstQualifierKey && code <= kLastQualifierKey) ||
        (r->held != Record::Held::None && r->held != Record::Held::Text)) {
        return {};
    }
    r->clicks = 0;
    const bool shift = (qualifier & kShiftKeys) != 0;
    const bool ctrl = (qualifier & kControlKey) != 0;
    const bool alt = (qualifier & kAltKeys) != 0;
    const u32 modes = b.r32(r->info + StringInfo_SIZEOF + sex_InitialModes);
    using Move = TextEdit::Move;
    const auto edit = [&](u32 operation, Edit with, const u8* chars = nullptr, u32 length = 0,
                          Ending proposed = {}) {
        return change(b, object, msg, SGH_KEY, operation, with, chars, length, proposed);
    };
    const auto ends = [&](u32 operation, u32 result, u32 ending_code) {
        return edit(operation, nullptr, nullptr, 0, Ending{result, ending_code});
    };

    switch (code) {
    case kKeyReturn:
    case kKeyEnter:
        return ends(EO_ENTER, GMR_NOREUSE | GMR_VERIFY, 0);
    case kKeyTab:
        if ((b.r16(object + gg_Flags) & GFLG_TABCYCLE) == 0) {
            return {};
        }
        return ends(EO_ENTER,
                    GMR_NOREUSE | GMR_VERIFY | (shift ? GMR_PREVACTIVE : GMR_NEXTACTIVE),
                    kTabCode);
    case kKeyEscape:
        if (r->hook_type != SHK_HOTKEY) {
            return {GMR_NOREUSE, 0};
        }
        break;
    case kKeyHelp:
        if ((modes & SGM_EXITHELP) != 0) {
            return ends(EO_SPECIAL, GMR_NOREUSE | GMR_VERIFY, kKeyHelp);
        }
        break;
    default:
        break;
    }
    if (r->hook_type == SHK_HOTKEY) {
        NothrowArray<u8> name;
        if (!key_name(code, qualifier, name)) {
            return {};
        }
        return edit(EO_BIGCHANGE,
                    [](TextEdit& e, const u8* c, u32 length) { e.become(c, length, length); },
                    name.begin(), name.size());
    }

    if ((qualifier & kAmigaKeys) != 0) {
        u8 letter = 0;
        if (!intuition_->typed_character(static_cast<u16>(code),
                                         static_cast<u16>(qualifier & ~kAmigaKeys), letter)) {
            return {};
        }
        r = records_.find(object);
        if (r == nullptr) {
            return {};
        }
        switch (key_fold(letter)) {
        case 'c':
            copy(*r);
            return {};
        case 'x':
            copy(*r);
            return edit(EO_CLEAR, [](TextEdit& e, const u8*, u32) { e.erase_marked(); });
        case 'v':
            if (clip_ != nullptr) {
                r->paste = clip_->ask();
                r->paste_ticks = 0;
                take_paste(b, object, msg);
            }
            return {};
        case 'a':
            return r->marking
                       ? edit(EO_MOVECURSOR, [](TextEdit& e, const u8*, u32) { e.mark_all(); })
                       : Ending{};
        case 'z':
            return edit(EO_UNDO, [](TextEdit& e, const u8*, u32) { e.undo(); });
        case 'y':
            return edit(EO_UNDO, [](TextEdit& e, const u8*, u32) { e.redo(); });
        case 'q':
            return edit(EO_RESET, [](TextEdit& e, const u8*, u32) { e.restore(); });
        default:
            return {};
        }
    }

    const auto move = [&](Move way, bool mark) {
        const u8 how[] = {static_cast<u8>(way), mark && r->marking ? u8{1} : u8{0}};
        return edit(EO_MOVECURSOR,
                    [](TextEdit& e, const u8* c, u32) {
                        e.move(static_cast<Move>(c[0]), c[1] != 0);
                    },
                    how, 2);
    };
    switch (code) {
    case kKeyLeft:
    case kKeyRight: {
        const bool left = code == kKeyLeft;
        if (alt) {
            return move(left ? Move::WordLeft : Move::WordRight, shift);
        }
        if (shift != ctrl) {
            return move(left ? Move::Start : Move::End, false);
        }
        return move(left ? Move::Left : Move::Right, shift && ctrl);
    }
    case kKeyHome:
    case kKeyEnd:
        return move(code == kKeyHome ? Move::Start : Move::End, shift);
    case kKeyUp:
    case kKeyDown:
        if (number_) {
            step(b, object, info, code == kKeyUp);
        }
        return {};
    case kKeyBackspace:
        return shift ? edit(EO_DELBACKWARD,
                            [](TextEdit& e, const u8*, u32) { e.erase_to(Move::Start); })
                     : edit(EO_DELBACKWARD, [](TextEdit& e, const u8*, u32) { e.erase_left(); });
    case kKeyDelete:
        return shift ? edit(EO_DELFORWARD,
                            [](TextEdit& e, const u8*, u32) { e.erase_to(Move::End); })
                     : edit(EO_DELFORWARD, [](TextEdit& e, const u8*, u32) { e.erase_right(); });
    default:
        break;
    }
    u8 typed = 0;
    if (!intuition_->typed_character(static_cast<u16>(code), static_cast<u16>(qualifier), typed) ||
        typed == 0 || (control(typed) && (modes & SGM_NOFILTER) == 0)) {
        return {};
    }
    r = records_.find(object);
    if (r == nullptr) {
        return {};
    }
    typed = r->hook_type == SHK_UPPERCASE ? upper(typed) : typed;
    return edit(r->edit.replacing() ? EO_REPLACECHAR : EO_INSERTCHAR,
                [](TextEdit& e, const u8* c, u32) { e.insert(c[0]); }, &typed, 1);
}

EditGadget::Ending EditGadget::change(Bus& b, u32 object, u32 msg, u32 command, u32 operation,
                                      Edit edit, const u8* chars, u32 length, Ending proposed) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 extend = r->info + StringInfo_SIZEOF;
    const u32 hook = b.r32(extend + sex_EditHook);
    const auto conclude = [&](Ending ending) {
        if (ending.result == 0) {
            changed(b, object, info);
            return ending;
        }
        return finish(b, object, info, ending.result, ending.code);
    };
    // Undoing goes back to what the hook has seen.
    if (hook == 0 || operation == EO_UNDO || operation == EO_RESET) {
        if (edit != nullptr) {
            edit(r->edit, chars, length);
        }
        return conclude(proposed);
    }

    // The hook sees the change made to a copy.
    TextEdit trial;
    if (!trial.set_text(r->edit.text(), r->edit.length())) {
        return {};
    }
    trial.set_most(r->most - 1);
    set_accepting(trial, r->entry);
    trial.set_replacing(r->edit.replacing());
    const TextLine before = r->edit.line();
    trial.set_cursor(before.anchor);
    trial.set_cursor(before.cursor, true);
    if (edit != nullptr) {
        edit(trial, chars, length);
    }
    const u32 work = b.r32(extend + sex_WorkBuffer);
    const u32 most = r->most;
    const u32 string_info = r->info;
    for (u32 i = 0; i < trial.length(); ++i) {
        b.w8(work + i, trial.text()[i]);
    }
    b.w8(work + trial.length(), 0);
    const u32 sgw = exec_->alloc_mem(SGWork_SIZEOF + 4, MEMF_PUBLIC | MEMF_CLEAR);
    if (sgw == 0 || !b.ok()) {
        return {};
    }
    const u32 result = proposed.result;
    const bool typed = operation == EO_INSERTCHAR || operation == EO_REPLACECHAR;
    b.w32(sgw + sgw_Gadget, object);
    b.w32(sgw + sgw_StringInfo, string_info);
    b.w32(sgw + sgw_WorkBuffer, work);
    b.w32(sgw + sgw_PrevBuffer, b.r32(string_info + si_Buffer));
    b.w32(sgw + sgw_Modes, b.r32(extend + sex_InitialModes));
    b.w32(sgw + sgw_IEvent, b.r32(msg + gpi_IEvent));
    b.w16(sgw + sgw_Code, typed ? chars[0] : proposed.code);
    b.w16(sgw + sgw_BufferPos, trial.cursor());
    b.w16(sgw + sgw_NumChars, trial.length());
    b.w32(sgw + sgw_Actions, SGA_USE | (result != 0 ? SGA_END : 0) |
                                 ((result & GMR_NEXTACTIVE) != 0 ? SGA_NEXTACTIVE : 0) |
                                 ((result & GMR_PREVACTIVE) != 0 ? SGA_PREVACTIVE : 0));
    b.w32(sgw + sgw_LongInt,
          static_cast<u32>(sombrero::number_of(trial.text(), trial.length())));
    b.w32(sgw + sgw_GadgetInfo, info);
    b.w16(sgw + sgw_EditOp, operation);
    b.w32(sgw + SGWork_SIZEOF, command);
    const bool knows = b.ok() && call_hook(boopsi(), hook, sgw, sgw + SGWork_SIZEOF) != 0;
    const u32 actions = b.r32(sgw + sgw_Actions);
    const u32 code = b.r16(sgw + sgw_Code);
    const u32 position = b.r16(sgw + sgw_BufferPos);
    const u32 count = std::min(b.r16(sgw + sgw_NumChars), most - 1);
    r = records_.find(object);
    Ending ending = proposed;
    if (r != nullptr && !knows) {
        // It has nothing to say to this: the change stands.
        r->edit.become(trial.text(), trial.length(), trial.cursor());
        if (trial.marked()) {
            r->edit.set_cursor(trial.mark_first());
            r->edit.set_cursor(trial.mark_last(), true);
        }
    } else if (r != nullptr) {
        Chars made;
        u8* to = nullptr;
        if ((actions & SGA_USE) != 0 && made.start(count, to)) {
            for (u32 i = 0; i < count; ++i) {
                to[i] = static_cast<u8>(b.r8(work + i));
            }
            r->edit.become(made.data(), made.size(), position);
            if (trial.marked() && made == trial.characters() && position == trial.cursor()) {
                r->edit.set_cursor(position == trial.mark_first() ? trial.mark_last()
                                                                  : trial.mark_first());
                r->edit.set_cursor(position, true);
            }
        }
        if ((actions & SGA_END) != 0) {
            ending.result = GMR_NOREUSE | GMR_VERIFY |
                            ((actions & SGA_NEXTACTIVE) != 0 ? GMR_NEXTACTIVE : 0) |
                            ((actions & SGA_PREVACTIVE) != 0 ? GMR_PREVACTIVE : 0);
            ending.code = code;
        } else {
            ending.result = (actions & SGA_REUSE) != 0 ? GMR_REUSE : 0;
        }
    }
    exec_->free_mem(sgw, SGWork_SIZEOF + 4);
    if (knows && (actions & SGA_BEEP) != 0) {
        LibraryCall args;
        args.a[0] = info != 0 ? b.r32(info + gi_Screen) : 0;
        call(intuition_lvo::DisplayBeep, args);
    }
    return records_.find(object) != nullptr && b.ok() ? conclude(ending) : Ending{GMR_NOREUSE, 0};
}

// The key as commodities.library describes it, with its qualifiers.
bool EditGadget::key_name(u32 code, u32 qualifier, NothrowArray<u8>& out) {
    const auto add = [&out](const char* name) {
        bool ok = out.empty() || out.push_back(' ');
        for (; ok && *name != '\0'; ++name) {
            ok = out.push_back(static_cast<u8>(*name));
        }
        return ok;
    };
    static constexpr struct {
        u16 bit;
        const char* name;
    } kQualifiers[] = {{0x01, "lshift"}, {0x02, "rshift"}, {0x08, "control"}, {0x10, "lalt"},
                       {0x20, "ralt"},   {0x40, "lcommand"}, {0x80, "rcommand"}};
    static constexpr struct {
        u8 code;
        const char* name;
    } kKeys[] = {{kKeySpace, "space"},     {kKeyBackspace, "backspace"},
                 {kKeyEscape, "esc"},      {kKeyDelete, "del"},
                 {kKeyUp, "up"},           {kKeyDown, "down"},
                 {kKeyRight, "right"},     {kKeyLeft, "left"},
                 {kKeyHelp, "help"},       {kKeyHome, "home"},
                 {kKeyEnd, "end"},         {kKeyPageUp, "page_up"},
                 {kKeyPageDown, "page_down"}};
    for (const auto& q : kQualifiers) {
        if ((qualifier & q.bit) != 0 && !add(q.name)) {
            return false;
        }
    }
    for (const auto& k : kKeys) {
        if (k.code == code) {
            return add(k.name);
        }
    }
    if (code >= kKeyF1 && code <= kKeyF10) {
        const u32 number = code - kKeyF1 + 1;
        const char name[] = {'f', number == 10 ? '1' : static_cast<char>('0' + number),
                             number == 10 ? '0' : '\0', '\0'};
        return add(name);
    }
    u8 typed = 0;
    if (!intuition_->typed_character(static_cast<u16>(code), 0, typed) || control(typed)) {
        return false;
    }
    const char name[] = {static_cast<char>(typed), '\0'};
    return add(name);
}

}
