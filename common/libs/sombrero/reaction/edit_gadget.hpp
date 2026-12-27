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

#pragma once

#include "../core/entry.hpp"
#include "../core/text_edit.hpp"
#include "class_library.hpp"
#include "fields_ndk.hpp"

// What string.gadget and integer.gadget share: a field in which a line is
// edited with the keys and the pointer. The object keeps a StringInfo and a
// StringExtend, which its SpecialInfo points at, up to date for programs
// that read them.
//
// The keys: the arrows move the cursor, with Alt by a word and with Shift or
// Ctrl to the ends, as Home and End do; Ctrl and Shift together, or Shift
// with Alt, Home or End, mark what is passed. Backspace and Del erase, with
// Shift all up to the end. Right-Amiga with X, C and V cuts, copies and
// pastes, with A marks all, with Z and Y takes a change back and makes it
// again, and with Q gives the text back as it was when editing began. A
// double click marks a word, a third all, a fourth nothing; a drag or a
// click with Shift marks too. Return, Enter, and Tab and Shift-Tab where
// GA_TabCycle is set, end the editing with GMR_VERIFY, Escape without it.
// Help does too with STRINGA_ExitHelp.

namespace hombre::reaction {

class Clip;

// What an input came to: the GMR_ result, 0 to stay active, and the
// termination code.
struct EditEnding {
    u32 result = 0;
    u32 code = 0;
};

class EditGadget : public ClassLibrary {
protected:
    using TextEdit = sombrero::TextEdit;

    struct Record {
        GadgetCommon common;
        TextEdit edit;
        u32 info = 0;             // its StringInfo
        u32 owned = 0;            // the buffers it had to allocate
        u32 owned_bytes = 0;
        u32 most = 0;             // characters with the closing NUL
        u32 visible = 0;
        i32 pen = -1;
        i32 ground = -1;
        i32 active_pen = -1;
        i32 active_ground = -1;
        u32 hook_type = SHK_CUSTOM;
        sombrero::Entry entry = sombrero::Entry::Any;
        bool marking = true;
        bool interim = false;
        bool value = false;       // STRINGA_LongVal, or a number's field
        bool active = false;
        Chars told;               // the text the targets know
        i32 told_number = 0;
        bool told_interim = false;
        enum class Held : u8 { None, Text, Less, More } held = Held::None;
        bool lit = false;         // the pointer is on the arrow held
        u32 ticks = 0;
        u32 clicks = 0;
        u64 clicked = 0;
        u32 clicked_at = 0;
        u32 paste = 0;            // asked of the clipboard, 0 for nothing
        u32 paste_ticks = 0;
        // integer.gadget's
        i32 least = 0;
        i32 greatest = 0;
        i32 step = 1;
        bool arrows = false;
    };

    // For init: whether the library is integer.gadget.
    void begin(Clip* clip, bool number);
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);

private:
    using Ending = EditEnding;
    // Where the parts of the gadget lie in its window.
    struct Look {
        Rect field;  // with its frame
        Rect text;
        Rect less{0, 0, -1, -1};
        Rect more{0, 0, -1, -1};
        sombrero::Font font;
        sombrero::Align align = sombrero::Align::Start;
    };
    using Edit = void (*)(TextEdit&, const u8* chars, u32 length);

    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    bool make_buffers(native::Bus& b, u32 object, u32 list);
    void dispose(u32 object);
    u32 set(native::Bus& b, u32 object, u32 list, bool fresh);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void set_number(Record&, i32 number);
    i32 number_in(const Record&) const;
    void write_info(native::Bus& b, u32 object);
    void take_buffer(native::Bus& b, u32 object);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    Look look_of(native::Bus& b, u32 object, u32 info);
    u32 place_at(native::Bus& b, u32 object, u32 info, i32 x, bool hidden = false);
    // Tells the targets of the text, or the number, if they do not know it.
    void tell(native::Bus& b, u32 object, u32 info, bool interim);
    void changed(native::Bus& b, u32 object, u32 info);

    u32 go_active(native::Bus& b, u32 object, u32 msg);
    void go_inactive(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    Ending press(native::Bus& b, u32 object, u32 msg);
    Ending pointer(native::Bus& b, u32 object, u32 msg);
    void drag(native::Bus& b, u32 object, u32 msg);
    void tick(native::Bus& b, u32 object, u32 msg);
    Ending key(native::Bus& b, u32 object, u32 msg);
    Ending finish(native::Bus& b, u32 object, u32 info, u32 result, u32 code);
    void step(native::Bus& b, u32 object, u32 info, bool up);
    void copy(const Record&);
    void take_paste(native::Bus& b, u32 object, u32 msg);
    // Changes the text or the cursor, or ends the editing with proposed. A
    // program's editing hook is asked first, and may make something else of
    // it.
    Ending change(native::Bus& b, u32 object, u32 msg, u32 command, u32 operation, Edit edit,
                  const u8* chars = nullptr, u32 length = 0, Ending proposed = {});
    bool double_click(u64 before, u64 now);
    u32 call(u32 lvo, const LibraryCall& args);
    bool key_name(u32 code, u32 qualifier, NothrowArray<u8>& out);

    Records<Record> records_;
    Clip* clip_ = nullptr;
    bool number_ = false;
};

}
