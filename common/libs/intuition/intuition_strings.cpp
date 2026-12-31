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

#include "intuition_internal.hpp"
#include "sghooks_ndk.hpp"

#include "../../hid_mouse.hpp"
#include "../graphics/lock_set.hpp"
#include "../keymap_library/keymap_library.hpp"

namespace hombre {

using namespace intuition_detail;

// --- string gadgets -------------------------------------------------------

// The part of a string gadget's box its text shows in; gadtools frames
// its own.
Rect Intuition::string_text_box(Bus& b, u32 window, u32 gadget) {
    const WindowView w = gadget_view(b, window, gadget);
    Rect box = resolve_gadget_box(b, w, gadget);
    if ((b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0) {
        box.x0 += 4;
        box.x1 -= 4;
    }
    return box;
}

u32 Intuition::string_font(Bus& b, u32 window, u32 gadget) const {
    const u32 extend = string_extend(b, gadget);
    const u32 own = extend != 0 ? b.r32(extend + ndk::sex_Font) : 0;
    return own != 0 && b.ok() ? own : window_metrics(window).font;
}

// A string gadget has a StringExtend when its Flags say GFLG_STRINGEXTEND
// or its Activation GACT_STRINGEXTEND, which mean the same.
u32 Intuition::string_extend(Bus& b, u32 gadget) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const bool has = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_STRINGEXTEND) != 0 ||
                     (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_STRINGEXTEND) != 0;
    const u32 extend = has && si != 0 ? b.r32(si + ndk::si_Extension) : 0;
    return b.ok() ? extend : 0;
}

// The text from the display position on, and while it is being edited the
// cursor as a complemented character cell, which the display position
// keeps in view.
void Intuition::draw_string_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    if (!window_open(window)) {
        return;
    }
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || rp == 0 || si == 0) {
        return;
    }
    const Block block = gadget_request(b, window, gadget);
    const RequestClip clip(b, rp, block.box, block.clip, block.clip_region,
                           [&] { return window_open(window); });
    const bool framed = gadtools_draws(b, window, rp, gadget);
    draw_string_text(b, rp, gadget,
                     StringLook{string_text_box(b, window, gadget), string_font(b, window, gadget),
                                1, 0, !framed, string_.gadget == gadget});
}

void Intuition::draw_string_text(Bus& b, u32 rp, u32 gadget, const StringLook& look) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const Rect box = look.box;
    if (!b.ok() || rp == 0 || si == 0 || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const u32 font = look.font;
    const Graphics::FontMetrics cell = graphics_->font_metrics(font);
    const i32 width = box.x1 - box.x0 + 1;
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 count = b.r16(si + ndk::si_NumChars);
    const u32 pos = b.r16(si + ndk::si_BufferPos);
    u32 disp = b.r16(si + ndk::si_DispPos);
    // The text from the display position on, at most a buffer full, and
    // the cell the cursor has past its end.
    u8 text[256];
    const auto load = [&]() {
        u32 length = 0;
        for (u32 i = disp; i < count && length < sizeof text && buffer != 0; ++i) {
            text[length++] = static_cast<u8>(b.r8(buffer + i));
        }
        return length;
    };
    const auto span = [&](u32 chars) {
        return static_cast<i32>(graphics_->text_width(font, text, chars));
    };
    const auto cursor_width = [&](u32 at, u32 length) {
        return at < length ? span(at + 1) - span(at) : cell.x_size;
    };
    u32 length = load();
    const bool editing = look.editing;
    if (editing && width >= cell.x_size) {
        // The display position moves until the cursor's cell is in view.
        if (pos < disp) {
            disp = pos;
            length = load();
        }
        if (pos - disp > sizeof text) {
            disp = pos - sizeof text;
            length = load();
        }
        while (pos > disp && span(pos - disp) + cursor_width(pos - disp, length) > width) {
            ++disp;
            length = load();
        }
        b.w16(si + ndk::si_DispPos, disp);
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 cx = b.r16(rp + ndk::rp_cp_x);
    const u32 cy = b.r16(rp + ndk::rp_cp_y);
    const i32 top = box.y0 + (box.y1 - box.y0 + 1 - cell.y_size) / 2;
    if (look.fill) {
        graphics_->set_pens(rp, look.back_pen, 0, ndk::JAM1);
        graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
    }
    const u32 shown = graphics_->text_fit(font, text, length, width);
    if (shown != 0 && b.ok()) {
        graphics_->set_pens(rp, look.text_pen, 0, ndk::JAM1);
        graphics_->move(rp, box.x0, top + cell.baseline);
        graphics_->plain_text_in(rp, font, text, shown);
    }
    if (editing && pos >= disp && pos - disp <= length) {
        const u32 at = pos - disp;
        const i32 x = box.x0 + span(at);
        const i32 cursor = cursor_width(at, length);
        if (x + cursor - 1 <= box.x1) {
            complement_box(b, rp, Rect{x, top, x + cursor - 1, top + cell.y_size - 1});
        }
    }
    graphics_->set_pens(rp, fg, bg, mode);
    b.w16(rp + ndk::rp_cp_x, cx);
    b.w16(rp + ndk::rp_cp_y, cy);
}

// Copies the text into the undo buffer of a StringInfo, at most MaxChars
// bytes including its zero.
namespace {

void save_undo(Bus& b, u32 si) {
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 undo = b.r32(si + ndk::si_UndoBuffer);
    const u32 max = b.r16(si + ndk::si_MaxChars);
    const u32 count = b.r16(si + ndk::si_NumChars);
    if (!b.ok() || buffer == 0 || undo == 0 || max == 0) {
        return;
    }
    const u32 copy = std::min<u32>(count + 1, max);
    for (u32 i = 0; i < copy; ++i) {
        b.w8(undo + i, i < count ? b.r8(buffer + i) : 0);
    }
}

}

// body of: ActivateGadget activate_string activate_gadget
bool Intuition::activate_string_body(u32 gadget, u32 window) {
    if (machine_ == nullptr || gadget == 0 || !window_open(window)) {
        return false;
    }
    Bus b(*machine_);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (b.ok() && type == ndk::GTYP_CUSTOMGADGET) {
        return activate_custom(b, window, gadget);
    }
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || type != ndk::GTYP_STRGADGET || (flags & ndk::GFLG_DISABLED) != 0 ||
        si == 0) {
        return false;
    }
    // Under a requester only the gadgets of the newest one get the keys; the
    // call succeeds all the same.
    const Block top = top_request(window);
    if (top.window != 0 && gadget_request(b, window, gadget).requester != top.requester) {
        return true;
    }
    // An active BOOPSI gadget ends first, as for one of those, so that one
    // gadget only has the keys.
    if (custom_.gadget != 0) {
        if (custom_calls_ != 0 || (buttons_ & kMouseLeft) != 0) {
            return false;
        }
        abort_custom_gadget();
        if (custom_.gadget != 0 || !window_open(window)) {
            return false;
        }
    }
    if (string_.gadget != 0 && string_.gadget != gadget) {
        end_string(false, 0);
    }
    const bool again = string_.gadget == gadget;
    string_ = ActiveString{window, gadget, 0};
    strg_count_text(b, si);
    // A click in the gadget being edited only moves the cursor.
    if (!again) {
        save_undo(b, si);
        b.w16(si + ndk::si_UndoPos, b.r16(si + ndk::si_BufferPos));
    }
    b.w16(gadget + ndk::gg_Flags, b.r16(gadget + ndk::gg_Flags) | ndk::GFLG_SELECTED);
    const WindowRecord* rec = find_window_record(window);
    if (rec != nullptr) {
        draw_string_gadget(b, window, rec->rp, gadget);
    }
    if (!again && (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_IMMEDIATE) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
    }
    return true;
}

// A press on a string gadget makes it the one being edited, with the
// cursor at the character under the pointer.
bool Intuition::hit_string_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowView w = press_view(b, window);
    if (!w.ok || (w.requester != 0 && !in_rect(w.clip, x - w.left, y - w.top))) {
        return false;
    }
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (type == ndk::GTYP_STRGADGET && (flags & ndk::GFLG_DISABLED) == 0 &&
            in_rect(resolve_gadget_box(b, w, gadget), x - w.left, y - w.top)) {
            LockSet locks(*exec_);
            if (!take_window(locks, window) || !window_open(window)) {
                return false;
            }
            if (locks.waited()) {
                // The window and its gadgets may have changed meanwhile.
                return hit_string_gadget(b, window, x, y);
            }
            const Rect text = string_text_box(b, window, gadget);
            const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
            if (si != 0) {
                strg_count_text(b, si);
            }
            string_cursor_to(b, gadget, window, x - w.left - text.x0);
            return activate_string(gadget, window);
        }
        gadget = next;
    }
    return false;
}

// What a byte typed into a string gadget asks for.
enum class StringKey : u8 { Edited, Pending, Enter, Tab, BackTab, Escape };

namespace {

// The number a LONGINT string gadget's text holds: its leading digits with
// a leading minus, clamped to a signed 32 bit number.
i32 long_int_of(Bus& b, u32 si) {
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 count = b.r16(si + ndk::si_NumChars);
    if (!b.ok() || buffer == 0) {
        return 0;
    }
    u32 at = 0;
    bool negative = false;
    if (count != 0 && b.r8(buffer) == '-') {
        negative = true;
        at = 1;
    }
    i64 number = 0;
    for (; at < count; ++at) {
        const u8 c = static_cast<u8>(b.r8(buffer + at));
        if (c < '0' || c > '9') {
            break;
        }
        if (number <= 2147483647LL) {
            number = number * 10 + (c - '0');
        }
    }
    i64 signed_number = negative ? -number : number;
    signed_number = signed_number > 2147483647LL ? 2147483647LL
                    : signed_number < -2147483648LL ? -2147483647LL - 1
                                                    : signed_number;
    return static_cast<i32>(signed_number);
}

// A LONGINT string gadget's text becomes the number of its leading digits,
// written back as that number's canonical decimal, which can be shorter
// than the text that was typed.
void normalize_long_int(Bus& b, u32 gadget) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || si == 0) {
        return;
    }
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    if (!b.ok() || buffer == 0) {
        return;
    }
    const i32 value = long_int_of(b, si);
    if (!b.ok()) {
        return;
    }
    char text[12];
    u32 length = 0;
    u64 magnitude =
        value < 0 ? static_cast<u64>(-static_cast<i64>(value)) : static_cast<u64>(value);
    do {
        text[length++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    if (value < 0) {
        text[length++] = '-';
    }
    const u32 max = b.r16(si + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    const u32 written = length < room ? length : room;
    for (u32 i = 0; i < written; ++i) {
        b.w8(buffer + i, static_cast<u8>(text[length - 1 - i]));
    }
    b.w8(buffer + written, 0);
    b.w16(si + ndk::si_NumChars, written);
    const u32 pos = b.r16(si + ndk::si_BufferPos);
    b.w16(si + ndk::si_BufferPos, pos < written ? pos : written);
    b.w16(si + ndk::si_DispPos, 0);
    b.w32(si + ndk::si_LongInt, static_cast<u32>(value));
}

// The text a byte is typed into: its buffer, how much of it there is room
// for, whether it holds a number, and how much of it is there and where the
// cursor stands in it.
struct EditedText {
    u32 buffer;
    u32 max;
    bool long_int;
    u32 count;
    u32 pos;
    bool beep = false;
};

// Writes the cursor and count of an edited text back, and for a LONGINT
// gadget the number its text now holds.
void store_edited(Bus& b, u32 si, const EditedText& t) {
    b.w8(t.buffer + t.count, 0);
    b.w16(si + ndk::si_NumChars, t.count);
    b.w16(si + ndk::si_BufferPos, t.pos);
    if (t.pos == 0) {
        b.w16(si + ndk::si_DispPos, 0);
    }
    if (t.long_int) {
        b.w32(si + ndk::si_LongInt, static_cast<u32>(long_int_of(b, si)));
    }
}

// Puts the text of an undo buffer back, with the cursor at its start.
bool undo_text(Bus& b, EditedText& t, u32 undo) {
    if (!b.ok() || t.buffer == 0 || undo == 0 || t.max == 0) {
        return false;
    }
    u32 count = 0;
    while (count + 1 < t.max) {
        const u8 c = static_cast<u8>(b.r8(undo + count));
        if (c == 0 || !b.ok()) {
            break;
        }
        b.w8(t.buffer + count, c);
        ++count;
    }
    t.count = count;
    t.pos = 0;
    return true;
}

void restore_undo(Bus& b, u32 si) {
    EditedText t{b.r32(si + ndk::si_Buffer), b.r16(si + ndk::si_MaxChars), false, 0, 0};
    if (undo_text(b, t, b.r32(si + ndk::si_UndoBuffer))) {
        store_edited(b, si, t);
    }
}

// The raw key codes and qualifiers string editing looks at.
constexpr u32 kRawBackspace = 0x41;
constexpr u32 kRawTab = 0x42;
constexpr u32 kRawReturn = 0x44;
constexpr u32 kRawEscape = 0x45;
constexpr u32 kRawDelete = 0x46;
constexpr u32 kRawF11 = 0x4B;
constexpr u32 kRawUp = 0x4C;
constexpr u32 kRawDown = 0x4D;
constexpr u32 kRawRight = 0x4E;
constexpr u32 kRawLeft = 0x4F;
constexpr u32 kRawF1 = 0x50;
constexpr u32 kRawF10 = 0x59;
constexpr u32 kRawHelp = 0x5F;
constexpr u32 kRawF12 = 0x6F;
constexpr u32 kQualShift = 0x0003;
constexpr u32 kQualAmiga = 0x00C0;

bool printable_byte(u8 byte) {
    return byte >= 0x20 && (byte < 0x7F || byte >= 0xA0);
}

// Whether a LONGINT gadget refuses a printable character: anything but a
// digit, or a minus that is not at the start or comes twice.
bool long_int_refuses(Bus& b, u32 buffer, bool long_int, u32 count, u32 pos, u8 byte) {
    if (!long_int) {
        return false;
    }
    if (byte == '-') {
        if (pos != 0) {
            return true;
        }
        for (u32 i = 0; i < count; ++i) {
            if (b.r8(buffer + i) == '-') {
                return true;
            }
        }
        return false;
    }
    return byte < '0' || byte > '9';
}

// Edits a text with a typed byte: characters go in at the cursor, Backspace
// and Del take one out, and the CSI sequences of the cursor keys move it.
// csi keeps how far such a sequence has come. Return and Tab leave the text
// as it is for the caller to end the editing, Esc does nothing, and Pending
// is a byte of a sequence that does nothing yet.
StringKey edit_text(Bus& b, EditedText& t, u8& csi, u8 byte) {
    const u32 buffer = t.buffer;
    const u32 max = t.max;
    const bool long_int = t.long_int;
    u32 count = t.count;
    u32 pos = t.pos;
    pos = pos > count ? count : pos;
    if (csi == 1) {
        csi = 0;
        if (byte == 'Z') {
            return StringKey::BackTab;  // Tab with Shift
        }
        if (byte == 'C' && pos < count) {
            ++pos;
        } else if (byte == 'D' && pos > 0) {
            --pos;
        } else if (byte < 0x40 || byte > 0x7E) {
            csi = 2;  // a longer sequence, passed over to its end
        }
    } else if (csi == 2) {
        if (byte >= 0x40 && byte <= 0x7E) {
            csi = 0;
        }
        return StringKey::Pending;
    } else if (byte == 0x9B) {
        csi = 1;
        return StringKey::Pending;
    } else if (byte == '\n' || byte == '\r') {
        return StringKey::Enter;
    } else if (byte == '\t') {
        return StringKey::Tab;
    } else if (byte == 0x1B) {
        return StringKey::Pending;
    } else if (byte == 0x08 || byte == 0x7F) {
        const u32 at = byte == 0x08 ? (pos > 0 ? pos - 1 : count) : pos;
        if (at < count) {
            for (u32 i = at; i + 1 < count; ++i) {
                b.w8(buffer + i, b.r8(buffer + i + 1));
            }
            --count;
            pos = at;
        }
    } else if (printable_byte(byte)) {
        const u32 room = max > 0 ? max - 1 : 0;
        if (count >= room || long_int_refuses(b, buffer, long_int, count, pos, byte)) {
            t.beep = true;
        } else {
            for (u32 i = count; i > pos; --i) {
                b.w8(buffer + i, b.r8(buffer + i - 1));
            }
            b.w8(buffer + pos, byte);
            ++count;
            ++pos;
        }
    }
    b.w8(buffer + count, 0);
    t.count = count;
    t.pos = pos;
    return StringKey::Edited;
}

// Edits a text with a raw key as 3.1 does: the cursor, Backspace and Del with
// Shift, Right Amiga with X and with Q for the undo buffer's text, control
// codes, and the keymap's printable bytes. Tab counts only with tabs. Pending
// is a key that changes nothing.
StringKey edit_text_raw(Bus& b, EditedText& t, const TypedKey& key, u32 undo, bool tabs) {
    const u32 room = t.max > 0 ? t.max - 1 : 0;
    t.count = std::min(t.count, room);
    t.pos = std::min(t.pos, t.count);
    const auto erase = [&](u32 at, u32 remove) {
        if (remove == 0) {
            return StringKey::Pending;
        }
        for (u32 i = at; i + remove < t.count; ++i) {
            b.w8(t.buffer + i, b.r8(t.buffer + i + remove));
        }
        t.count -= remove;
        t.pos = at;
        b.w8(t.buffer + t.count, 0);
        return StringKey::Edited;
    };
    const auto clear = [&] {
        t.pos = 0;
        return erase(0, t.count);
    };
    const auto move = [&](u32 pos) {
        const bool moves = pos != t.pos;
        t.pos = pos;
        return moves ? StringKey::Edited : StringKey::Pending;
    };
    const bool shift = (key.qualifier & kQualShift) != 0;
    switch (key.raw) {
    case kRawLeft:
        return move(shift || t.pos == 0 ? 0 : t.pos - 1);
    case kRawRight:
        return move(shift || t.pos == t.count ? t.count : t.pos + 1);
    case kRawBackspace:
        return shift ? erase(0, t.pos) : t.pos != 0 ? erase(t.pos - 1, 1) : StringKey::Pending;
    case kRawDelete:
        return erase(t.pos, shift ? t.count - t.pos : std::min(1u, t.count - t.pos));
    case kRawTab:
        return !tabs ? StringKey::Pending : shift ? StringKey::BackTab : StringKey::Tab;
    case kRawReturn:
        return StringKey::Enter;
    case kRawEscape:
    case kRawHelp:
    case kRawUp:
    case kRawDown:
    case kRawF11:
    case kRawF12:
        return StringKey::Pending;
    default:
        break;
    }
    if ((key.raw >= kRawF1 && key.raw <= kRawF10) || key.count == 0 || key.bytes[0] == 0x9B) {
        return StringKey::Pending;
    }
    if ((key.qualifier & IEQUALIFIER_RCOMMAND) != 0 && key.count == 1) {
        if (key.bytes[0] == 'x' || key.bytes[0] == 'X') {
            return clear();
        }
        if (key.bytes[0] == 'q' || key.bytes[0] == 'Q') {
            const bool undone = undo_text(b, t, undo);
            b.w8(t.buffer + t.count, 0);
            return undone ? StringKey::Edited : StringKey::Pending;
        }
    }
    StringKey done = StringKey::Pending;
    for (u32 i = 0; i < key.count; ++i) {
        const u8 byte = key.bytes[i];
        StringKey now = StringKey::Pending;
        if (byte == 0x08) {
            now = t.pos != 0 ? erase(t.pos - 1, 1) : StringKey::Pending;
        } else if (byte == 0x18) {
            now = clear();
        } else if (byte == 0x0D) {
            return StringKey::Enter;
        } else if (printable_byte(byte)) {
            if (t.count >= room ||
                long_int_refuses(b, t.buffer, t.long_int, t.count, t.pos, byte)) {
                t.beep = true;
                return done;
            }
            for (u32 j = t.count; j > t.pos; --j) {
                b.w8(t.buffer + j, b.r8(t.buffer + j - 1));
            }
            b.w8(t.buffer + t.pos, byte);
            ++t.count;
            ++t.pos;
            b.w8(t.buffer + t.count, 0);
            now = StringKey::Edited;
        }
        if (now == StringKey::Edited) {
            done = now;
        }
    }
    return done;
}

// Edits a string gadget's text with a typed byte, as edit_text does on the
// text of its StringInfo.
StringKey edit_string(Bus& b, u32 gadget, u8& csi, u8 byte, bool* beep) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 buffer = si != 0 ? b.r32(si + ndk::si_Buffer) : 0;
    EditedText t{buffer, b.r16(si + ndk::si_MaxChars),
                 (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0,
                 b.r16(si + ndk::si_NumChars), b.r16(si + ndk::si_BufferPos)};
    if (!b.ok() || buffer == 0) {
        return StringKey::Pending;
    }
    const StringKey key = edit_text(b, t, csi, byte);
    if (t.beep && beep != nullptr) {
        *beep = true;
    }
    if (key == StringKey::Edited) {
        store_edited(b, si, t);
    }
    return key;
}

// The Actions an editing hook answers a key with. key_of goes the other way,
// from the Actions of any hook to the key they stand for.
u32 actions_of(StringKey key) {
    switch (key) {
    case StringKey::Edited:
        return reaction::SGA_USE;
    case StringKey::Enter:
        return reaction::SGA_USE | reaction::SGA_END;
    case StringKey::Tab:
        return reaction::SGA_USE | reaction::SGA_END | reaction::SGA_NEXTACTIVE;
    case StringKey::BackTab:
        return reaction::SGA_USE | reaction::SGA_END | reaction::SGA_PREVACTIVE;
    case StringKey::Escape:
        return reaction::SGA_END;
    case StringKey::Pending:
        break;
    }
    return 0;
}

StringKey key_of(u32 actions) {
    const bool uses = (actions & reaction::SGA_USE) != 0;
    if ((actions & reaction::SGA_END) == 0) {
        return uses ? StringKey::Edited : StringKey::Pending;
    }
    if ((actions & reaction::SGA_NEXTACTIVE) != 0) {
        return StringKey::Tab;
    }
    if ((actions & reaction::SGA_PREVACTIVE) != 0) {
        return StringKey::BackTab;
    }
    return uses ? StringKey::Enter : StringKey::Escape;
}

// What run_edit_hook allocates: the SGWork, the command, an InputEvent
// for a key that comes without one, and the work buffer.
constexpr u32 kWorkEventAt = reaction::SGWork_SIZEOF + 4;
constexpr u32 kWorkTextAt = kWorkEventAt + 24;

// The text a hook left in the work buffer behind its SGWork goes into the
// StringInfo and its buffer, cut to the max bytes that has.
void take_work_text(Bus& b, u32 work, u32 si, u32 buffer, u32 max) {
    const u32 text = work + kWorkTextAt;
    const u32 count = std::min<u32>(b.r16(work + reaction::sgw_NumChars), max - 1);
    const u32 pos = std::min<u32>(b.r16(work + reaction::sgw_BufferPos), count);
    for (u32 i = 0; i < count; ++i) {
        b.w8(buffer + i, b.r8(text + i));
    }
    b.w8(buffer + count, 0);
    b.w16(si + ndk::si_NumChars, count);
    b.w16(si + ndk::si_BufferPos, pos);
    if (pos == 0) {
        b.w16(si + ndk::si_DispPos, 0);
    }
}

// The Modes of the SGWork: those the gadget's StringExtend asks for, 0 without
// one, and SGM_LONGINT for a number.
u32 edit_modes(Bus& b, u32 gadget, u32 extend) {
    const bool long_int = (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0;
    return (extend != 0 ? b.r32(extend + ndk::sex_InitialModes) : 0) |
           (long_int ? reaction::SGM_LONGINT : 0);
}

}

// What Intuition's own hook does with a key: the usual editing, on the
// buffer of the SGWork. A raw key is told by the SGWork's event; the Code
// is what it types, which a hook before may have changed.
u32 Intuition::default_edit_hook(void* ctx, u32, u32 work, u32 command) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    Bus b(*in.machine_);
    if (b.r32(command) != reaction::SGH_KEY) {
        return 0;
    }
    const u32 gadget = b.r32(work + reaction::sgw_Gadget);
    const u32 si = b.r32(work + reaction::sgw_StringInfo);
    EditedText t{b.r32(work + reaction::sgw_WorkBuffer), b.r16(si + ndk::si_MaxChars),
                 (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0,
                 b.r16(work + reaction::sgw_NumChars), b.r16(work + reaction::sgw_BufferPos)};
    if (!b.ok() || t.buffer == 0) {
        return 0;
    }
    const u8 character = static_cast<u8>(b.r16(work + reaction::sgw_Code));
    const u32 event = b.r32(work + reaction::sgw_IEvent);
    StringKey key = StringKey::Pending;
    if (event != 0 && b.r8(event + ie_Class) == IECLASS_RAWKEY) {
        TypedKey typed =
            in.typed_key(b.r16(event + ie_Code), b.r16(event + ie_Qualifier), character);
        const bool tabs = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_TABCYCLE) != 0;
        key = edit_text_raw(b, t, typed, b.r32(si + ndk::si_UndoBuffer), tabs);
    } else {
        u8 csi = in.hook_cursor_ != 0 ? 1 : 0;
        key = edit_text(b, t, csi, in.hook_cursor_ != 0 ? in.hook_cursor_ : character);
    }
    if (key == StringKey::Edited) {
        b.w16(work + reaction::sgw_NumChars, t.count);
        b.w16(work + reaction::sgw_BufferPos, t.pos);
    }
    const u32 actions = actions_of(key) | (t.beep ? reaction::SGA_BEEP : 0);
    b.w32(work + reaction::sgw_Actions, actions);
    return 1;
}

// The screen of a string gadget flashes for a key it has no use for.
// DisplayBeep(0) flashes every screen, so only a screen found is beeped at.
void Intuition::beep_edited(Bus& b, u32 info) {
    const u32 screen =
        info != 0 ? b.r32(info + ndk::gi_Screen) : window_screen(string_.window);
    if (screen != 0 && find_screen_record(screen) != nullptr) {
        display_beep(screen);
    }
}

// Edits a string gadget with a typed byte, through the hook of SetEditHook
// when a program has set one.
StringKey Intuition::edit_key(Bus& b, u32 gadget, u32 info, u32 event, u8& csi, u8 byte,
                              bool* beep) {
    const bool ends_cursor_key = csi == 1 && byte >= 0x40 && byte <= 0x7E;
    if (edit_hook_ == default_edit_hook_ || csi == 2 || (csi == 1 && !ends_cursor_key) ||
        (csi == 0 && byte == 0x9B)) {
        bool local = false;
        const StringKey key =
            edit_string(b, gadget, csi, byte, beep != nullptr ? beep : &local);
        if (local) {
            beep_edited(b, info);
        }
        return key;
    }
    csi = 0;
    return run_edit_hook(b, gadget, info, event, nullptr, ends_cursor_key ? 0 : byte,
                         ends_cursor_key ? byte : 0, beep);
}

// Has the hook of SetEditHook edit a string gadget with a key: a raw one, or
// a byte with cursor the last one of a cursor key. The hook is called once
// for the key; character is what it types when that is a single byte.
StringKey Intuition::run_edit_hook(Bus& b, u32 gadget, u32 info, u32 event, const TypedKey* raw,
                                   u8 character, u8 cursor, bool* beep) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 buffer = si != 0 ? b.r32(si + ndk::si_Buffer) : 0;
    const u32 max = si != 0 ? b.r16(si + ndk::si_MaxChars) : 0;
    if (!b.ok() || buffer == 0 || max == 0) {
        return StringKey::Pending;
    }
    const u32 work = exec_->alloc_mem(kWorkTextAt + max, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (work == 0) {
        return StringKey::Pending;
    }
    const u32 text = work + kWorkTextAt;
    // The hook trusts the count, and the work buffer is only max long.
    const u32 count = std::min<u32>(b.r16(si + ndk::si_NumChars), max - 1);
    for (u32 i = 0; i < count; ++i) {
        b.w8(text + i, b.r8(buffer + i));
    }
    b.w32(work + reaction::sgw_Gadget, gadget);
    b.w32(work + reaction::sgw_StringInfo, si);
    b.w32(work + reaction::sgw_WorkBuffer, text);
    b.w32(work + reaction::sgw_PrevBuffer, buffer);
    b.w32(work + reaction::sgw_Modes, edit_modes(b, gadget, string_extend(b, gadget)));
    if (event == 0) {
        event = work + kWorkEventAt;
        if (raw != nullptr) {
            b.w8(event + ie_Class, IECLASS_RAWKEY);
            b.w16(event + ie_Code, raw->raw);
            b.w16(event + ie_Qualifier, raw->qualifier);
            stamp_event(b, event);
        }
    }
    b.w32(work + reaction::sgw_IEvent, event);
    b.w16(work + reaction::sgw_Code, character);
    b.w16(work + reaction::sgw_NumChars, count);
    const u32 pos = b.r16(si + ndk::si_BufferPos);
    b.w16(work + reaction::sgw_BufferPos, pos > count ? count : pos);
    b.w32(work + reaction::sgw_LongInt, b.r32(si + ndk::si_LongInt));
    b.w32(work + reaction::sgw_GadgetInfo, info);
    b.w16(work + reaction::sgw_EditOp, reaction::EO_NOOP);
    b.w32(work + reaction::SGWork_SIZEOF, reaction::SGH_KEY);
    hook_cursor_ = cursor;
    // The hook may end the gadget, and the screen is still to be beeped.
    const u32 known = boopsi_.coerce_method(edit_hook_, work, work + reaction::SGWork_SIZEOF);
    hook_cursor_ = 0;
    const u32 actions = known != 0 ? b.r32(work + reaction::sgw_Actions) : 0;
    // The hook may have ended the gadget: it is still the same StringInfo.
    const auto stands = [&] {
        return b.ok() && !native::run_ended(*machine_) &&
               b.r32(gadget + ndk::gg_SpecialInfo) == si;
    };
    if (stands() && (actions & reaction::SGA_USE) != 0) {
        take_work_text(b, work, si, buffer, max);
        if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0) {
            b.w32(si + ndk::si_LongInt, static_cast<u32>(long_int_of(b, si)));
        }
    }
    exec_->free_mem(work, kWorkTextAt + max);
    if ((actions & reaction::SGA_BEEP) != 0) {
        if (beep != nullptr) {
            *beep = true;
        } else {
            beep_edited(b, info);
        }
    }
    // So may a patch on DisplayBeep.
    return stands() ? key_of(actions) : StringKey::Pending;
}

// SetEditHook(hook A0): the hook that edits every string gadget from now
// on, Intuition's own again without one. The one before.
void IntuitionNatives::set_edit_hook(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 hook = m.cpu.a[0] != 0 ? m.cpu.a[0] : in.default_edit_hook_;
    native::set_result(m, std::exchange(in.edit_hook_, hook));
}

// The key with the bytes the keymap makes of it, or the one given for it.
TypedKey Intuition::typed_key(u32 code, u32 qualifier, u8 character) const {
    TypedKey key{code & ~IECODE_UP_PREFIX, qualifier, {character}, character != 0 ? 1u : 0u};
    if (character == 0 && keymaps_ != nullptr) {
        key.count = keymaps_->map_vanilla(static_cast<u16>(key.raw),
                                          static_cast<u16>(qualifier & ~kQualAmiga), key.bytes,
                                          sizeof key.bytes);
    }
    return key;
}

// Edits a string gadget with a raw key as 3.1 does, through the hook of
// SetEditHook when a program has set one. Returns what the key asks the
// caller to do.
StringKey Intuition::edit_raw(Bus& b, u32 gadget, u32 window, u32 info, u32 event, u16 code,
                              u16 qualifier) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 buffer = si != 0 ? b.r32(si + ndk::si_Buffer) : 0;
    if (!b.ok() || buffer == 0 || !window_open(window) || (code & IECODE_UP_PREFIX) != 0) {
        return StringKey::Pending;
    }
    const TypedKey typed = typed_key(code, qualifier, 0);
    if (edit_hook_ != default_edit_hook_) {
        return run_edit_hook(b, gadget, info, event, &typed,
                             typed.count == 1 ? typed.bytes[0] : u8{0}, 0, nullptr);
    }
    EditedText t{buffer, b.r16(si + ndk::si_MaxChars),
                 (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0,
                 b.r16(si + ndk::si_NumChars), b.r16(si + ndk::si_BufferPos)};
    const bool tabs = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_TABCYCLE) != 0;
    const StringKey key = edit_text_raw(b, t, typed, b.r32(si + ndk::si_UndoBuffer), tabs);
    if (key == StringKey::Edited) {
        store_edited(b, si, t);
    }
    if (t.beep) {
        beep_edited(b, info);
        // A patch on DisplayBeep may have ended the gadget.
        if (!b.ok() || native::run_ended(*machine_) ||
            b.r32(gadget + ndk::gg_SpecialInfo) != si || !window_open(window)) {
            return StringKey::Pending;
        }
    }
    return key;
}

// Ends the editing; Return or Tab on a GACT_RELVERIFY gadget reports
// GADGETUP, with code 0 for Return and 9 for Tab.
void Intuition::end_string(bool verify, u16 code) {
    const ActiveString s = string_;
    string_ = ActiveString{};
    if (s.gadget == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    b.w16(s.gadget + ndk::gg_Flags, b.r16(s.gadget + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
    if (!window_open(s.window)) {
        return;
    }
    if ((b.r16(s.gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0) {
        normalize_long_int(b, s.gadget);
    }
    const WindowRecord* rec = find_window_record(s.window);
    if (rec != nullptr) {
        draw_string_gadget(b, s.window, rec->rp, s.gadget);
    }
    if (verify && (b.r16(s.gadget + ndk::gg_Activation) & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(s.window, ndk::IDCMP_GADGETUP, code, s.gadget);
    }
}

// Edits the string with a typed byte: characters go in at the cursor,
// Backspace and Del take one out, and the CSI sequences of the cursor keys
// move it. Return and Tab end the editing as the caller directs; an editing
// hook's SGA_END still ends it through Escape.
void Intuition::string_key_now(u8 byte) {
    if (string_.gadget == 0) {
        return;
    }
    if (!window_open(string_.window)) {
        end_string(false, 0);
        return;
    }
    const u32 window = string_.window;
    const u32 gadget = string_.gadget;
    LockSet locks(*exec_);
    if (!take_window(locks, window) || string_.window != window || string_.gadget != gadget) {
        return;
    }
    Bus b(*machine_);
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    bool beep = false;
    const StringKey key = edit_key(b, gadget, 0, 0, string_.csi, byte, &beep);
    // The hook is a program's code: it may have ended the gadget or the
    // window while it ran.
    if (string_.gadget != gadget || !window_open(window) ||
        b.r32(gadget + ndk::gg_SpecialInfo) != si) {
        return;
    }
    if (beep) {
        locks.clear();
        const u32 screen = window_screen(window);
        if (screen != 0 && find_screen_record(screen) != nullptr) {
            display_beep(screen);
        }
        if (string_.gadget != gadget || !window_open(window) ||
            b.r32(gadget + ndk::gg_SpecialInfo) != si) {
            return;
        }
        if (!take_window(locks, window) || string_.window != window ||
            string_.gadget != gadget) {
            return;
        }
    }
    switch (key) {
    case StringKey::Pending:
        return;
    case StringKey::Enter:
        end_string(true, 0);
        end_gadget_request(b, window, gadget);
        return;
    case StringKey::Tab:
    case StringKey::BackTab:
        if ((b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_TABCYCLE) != 0) {
            end_string(true, 0x09);
            cycle_tab(b, window, gadget, key == StringKey::BackTab);
        }
        return;
    case StringKey::Escape:
        end_string(false, 0);
        return;
    case StringKey::Edited:
        break;
    }
    const WindowRecord* rec = find_window_record(string_.window);
    if (rec != nullptr && b.ok()) {
        draw_string_gadget(b, string_.window, rec->rp, gadget);
    }
}

// Edits the active plain string gadget with a raw key. The editor is
// called with no window lock, so a patch on DisplayBeep needs none; what
// it changed in the gadget is read again afterwards.
void Intuition::string_raw_key(u16 code, u16 qualifier) {
    if (string_.gadget == 0) {
        return;
    }
    if (!window_open(string_.window)) {
        end_string(false, 0);
        return;
    }
    const u32 window = string_.window;
    const u32 gadget = string_.gadget;
    Bus b(*machine_);
    const StringKey key = edit_raw(b, gadget, window, 0, 0, code, qualifier);
    if (string_.gadget != gadget || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window) || string_.window != window || string_.gadget != gadget) {
        return;
    }
    switch (key) {
    case StringKey::Pending:
        return;
    case StringKey::Enter:
        end_string(true, 0);
        end_gadget_request(b, window, gadget);
        return;
    case StringKey::Tab:
    case StringKey::BackTab:
        if ((b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_TABCYCLE) != 0) {
            end_string(true, 0x09);
            cycle_tab(b, window, gadget, key == StringKey::BackTab);
        }
        return;
    case StringKey::Escape:
        end_string(false, 0);
        return;
    case StringKey::Edited:
        break;
    }
    const WindowRecord* rec = find_window_record(string_.window);
    if (rec != nullptr && b.ok()) {
        draw_string_gadget(b, string_.window, rec->rp, gadget);
    }
}

// --- strgclass input -----------------------------------------------------

// The box of a strgclass gadget in the view its GadgetInfo names; without
// one, its own size from its corner.
Rect Intuition::strg_box(Bus& b, u32 object, u32 info) {
    const WindowView w = gadget_info_view(b, info);
    if (w.ok) {
        return resolve_gadget_box(b, w, object);
    }
    const i32 width = static_cast<i16>(b.r16(object + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(object + ndk::gg_Height));
    return Rect{0, 0, width - 1, height - 1};
}

// The cursor goes to the character under x, counted from the left of the
// string gadget's text: as many whole characters as lie to its left.
void Intuition::string_cursor_to(Bus& b, u32 gadget, u32 window, i32 x) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 count = b.r16(si + ndk::si_NumChars);
    const u32 disp = b.r16(si + ndk::si_DispPos);
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    u8 chars[256];
    u32 length = 0;
    for (u32 i = disp; i < count && length < sizeof chars && buffer != 0; ++i) {
        chars[length++] = static_cast<u8>(b.r8(buffer + i));
    }
    const u32 at = x <= 0 ? disp
                          : disp + graphics_->text_fit(string_font(b, window, gadget), chars,
                                                       length, x);
    b.w16(si + ndk::si_BufferPos, at < count ? at : count);
}

// The text in the gadget's box, in its pens: the active ones while it is
// edited, the others else, and pen 1 on pen 0 where none were given.
void Intuition::strg_render(Bus& b, u32 object, u32 data, u32 info, u32 rp) {
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    if (rp == 0 || !b.ok() || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    if (!window_open(window)) {
        return;
    }
    const u32 state = b.r32(data + strg_State);
    const bool editing = (state & kStrgEditing) != 0;
    const u32 pens = editing && (state & kStrgActivePens) != 0 ? ndk::sex_ActivePens
                     : (state & kStrgPens) != 0                ? ndk::sex_Pens
                                                               : 0;
    const u32 extend = data + strg_Extend;
    const u8 text = pens != 0 ? static_cast<u8>(b.r8(extend + pens)) : 1;
    const u8 back = pens != 0 ? static_cast<u8>(b.r8(extend + pens + 1)) : 0;
    draw_string_text(b, rp, object,
                     StringLook{strg_box(b, object, info), string_font(b, window, object), text,
                                back, true, editing});
}

// Draws the string gadget through the GadgetInfo's RastPort as GM_RENDER
// does, without a message to the class.
void Intuition::strg_draw(Bus& b, u32 object, u32 data, u32 info) {
    const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
    if (rp == 0) {
        return;
    }
    strg_count_text(b, data + strg_Info);
    strg_render(b, object, data, info, rp);
}

// GM_GOACTIVE: the text is kept for Right Amiga-Q to put back, and the
// cursor goes under the pointer; ActivateGadget, with no input event, keeps
// the cursor where it is.
u32 Intuition::strg_go_active(Bus& b, u32 object, u32 data, u32 msg) {
    const u32 info = b.r32(msg + 4);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    const u32 si = data + strg_Info;
    if (!b.ok() || (b.r16(object + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0 ||
        !window_open(window)) {
        return ndk::GMR_NOREUSE;
    }
    strg_count_text(b, si);
    save_undo(b, si);
    b.w16(si + ndk::si_UndoPos, b.r16(si + ndk::si_BufferPos));
    if (event != 0) {
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        string_cursor_to(b, object, window, x);
    }
    b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) | ndk::GFLG_SELECTED);
    b.w32(data + strg_State, (b.r32(data + strg_State) | kStrgEditing) & ~kStrgKept);
    strg_draw(b, object, data, info);
    return b.ok() ? ndk::GMR_MEACTIVE : ndk::GMR_NOREUSE;
}

// GM_HANDLEINPUT: keys edit the text as a string gadget of the old kind
// does. Return ends the editing and Tab too, on to the next or, with
// Shift, the previous gadget of the window's tab cycle when this one is in
// it; each gives the key in the termination code. A click in the box moves
// the cursor, and one outside ends it for the click to go on.
u32 Intuition::strg_handle_input(Bus& b, u32 object, u32 data, u32 msg) {
    const u32 info = b.r32(msg + 4);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 termination = b.r32(msg + gpi_Termination);
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    const u32 si = data + strg_Info;
    if (!b.ok() || event == 0 || !window_open(window)) {
        return ndk::GMR_NOREUSE;
    }
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    const u32 qualifier = b.r16(event + ie_Qualifier);
    const auto kept = [&](u32 key, u32 more) {
        if (termination != 0) {
            b.w32(termination, key);
        }
        b.w32(data + strg_State, b.r32(data + strg_State) | kStrgKept);
        return more | ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
    };
    if (kind == IECLASS_RAWMOUSE) {
        if (code == IECODE_LBUTTON) {
            i32 x = 0;
            i32 y = 0;
            input_point(b, msg, x, y);
            const Rect box = strg_box(b, object, info);
            if (x < 0 || y < 0 || x > box.x1 - box.x0 || y > box.y1 - box.y0) {
                return ndk::GMR_REUSE;
            }
            string_cursor_to(b, object, window, x);
            strg_draw(b, object, data, info);
        } else if (code == IECODE_RBUTTON) {
            return ndk::GMR_REUSE;
        }
        return ndk::GMR_MEACTIVE;
    }
    if (kind != IECLASS_RAWKEY || (code & IECODE_UP_PREFIX) != 0) {
        return ndk::GMR_MEACTIVE;
    }
    const StringKey key =
        edit_raw(b, object, window, info, event, static_cast<u16>(code),
                 static_cast<u16>(qualifier));
    if (!window_open(window) || b.r32(object + ndk::gg_SpecialInfo) != si) {
        return ndk::GMR_NOREUSE;
    }
    switch (key) {
    case StringKey::Enter:
        return kept(0, 0);
    case StringKey::Tab:
        return kept(0x09, ndk::GMR_NEXTACTIVE);
    case StringKey::BackTab:
        return kept(0x09, ndk::GMR_PREVACTIVE);
    case StringKey::Escape:
        restore_undo(b, si);
        return ndk::GMR_NOREUSE;
    case StringKey::Edited:
        strg_draw(b, object, data, info);
        return ndk::GMR_MEACTIVE;
    case StringKey::Pending:
        return ndk::GMR_MEACTIVE;
    }
    return ndk::GMR_MEACTIVE;
}

// GM_GOINACTIVE: an integer gadget's text becomes its number, the cursor
// goes, and when a key that keeps the text ended the editing, the targets
// hear GA_ID and the text or the number.
void Intuition::strg_go_inactive(Bus& b, u32 object, u32 data, u32 info) {
    const u32 state = b.r32(data + strg_State);
    b.w32(data + strg_State, state & ~(kStrgEditing | kStrgKept));
    b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
    const bool long_int = (b.r16(object + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0;
    if (long_int) {
        normalize_long_int(b, object);
    }
    strg_draw(b, object, data, info);
    if ((state & kStrgKept) != 0 && b.ok()) {
        const u32 si = data + strg_Info;
        const u32 pairs[] = {
            ndk::GA_ID, b.r16(object + ndk::gg_GadgetID),
            long_int ? ndk::STRINGA_LongVal : ndk::STRINGA_TextVal,
            long_int ? b.r32(si + ndk::si_LongInt) : b.r32(si + ndk::si_Buffer)};
        boopsi_.notify_attrs(object, pairs, 2, info, 0);
    }
}

// Posts a prop gadget's message. Its code is what gadtools makes of the
// pot for a scroller of its own, 0 for any other; a prop gadget gadtools
// keeps to itself, as a list view's scroller, posts nothing.
void Intuition::post_prop_message(Bus& b, u32 window, u32 idcmp_class, u32 gadget) {
    u16 code = 0;
    if (gadget_prop_code_ != nullptr &&
        (b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0 &&
        !gadget_prop_code_(gadget_renderer_ctx_, window, gadget, code)) {
        return;
    }
    post_intuimessage(window, idcmp_class, code, gadget);
}

bool Intuition::blocked(u32 window) const {
    return std::any_of(blocks_.begin(), blocks_.end(),
                       [&](const Block& block) { return block.window == window; });
}

}
