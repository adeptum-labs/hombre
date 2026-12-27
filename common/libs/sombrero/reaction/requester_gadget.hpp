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

#include "../core/text_edit.hpp"
#include "button.hpp"

// What getfile, getfont and getscreenmode have in common: a field that shows
// what was chosen, a button beside it, and a method that opens a requester
// of asl.library, from disk, and keeps what the user chose there.
//
// Pressing the button only tells the program, with the gadget's ID as the
// code, and the program sends the method. Where the field can be edited, the
// code after that is 0. In the field shift and the cursor keys go to the
// ends, alt and the cursor keys by words, the right Amiga key and X clears
// it, with Q it takes the last change back, and Escape puts back what was
// there. It has no clipboard.
//
// Each attribute is a row of the class's table. A string is copied when it
// is set, those too of which the documentation says that they are not. What
// OM_GET gives of one is the object's own copy, good until OM_GET is asked
// for a longer one; it is "" for one that has not been set.
//
// A requester that is not there is as one that was cancelled: the method
// gives 0. Requesters older than V46 ignore the tags they do not know.

namespace hombre::reaction {

class RequesterGadget : public ClassLibrary {
protected:
    enum : u8 {
        kText = 1,      // a string
        kGet = 2,       // OM_GET gives it
        kNotify = 4,    // the targets hear of it
        kPlace = 8,     // a place or size, a word, ~0 for the usual one
        kPointer = 16,  // is given to the requester when it is not 0
        kSwitch = 32,   // on or off
        kFixed = 64,    // of OM_NEW alone
        kNumber = 128,  // none of these
    };
    struct Item {
        u8 flags = 0;
        u32 tag = 0;     // the requester's, 0 for none
        u32 usual = 0;
        u8 from = 0;     // where the requester has it afterwards
        u8 bytes = 0;    // how long it is there, 0 for nowhere
    };
    struct Kind {
        u32 first;          // the attribute of the table's first row
        const Item* items;
        u32 count;
        u32 method;         // the one that opens the requester
        u32 type;           // the requester's, for AllocAslRequest
        u32 mark;           // BAG_, on the button
    };
    struct Value {
        u32 number = 0;
        Chars text;
        u32 copy = 0;       // in guest memory, what OM_GET gives
        u32 room = 0;       // of the copy, in characters
        bool given = false;
    };
    static constexpr u32 kMostItems = 30;
    enum class Mode : u8 { Idle, Mouse, Keys, Edit, Mark };
    struct Record {
        GadgetCommon common;
        Value values[kMostItems];
        sombrero::TextEdit field;
        Mode mode = Mode::Idle;
        bool pressed = false;
        bool edited = false;
    };
    // The requester's tags, and what is in guest memory for them.
    struct TagItem {
        u32 tag;
        u32 data;
    };
    struct Request {
        NothrowArray<TagItem> tags;
        NothrowArray<u32> texts;
        u16 version = 0;
        bool ok = true;
        void add(u32 tag, u32 data) { ok = tags.push_back({tag, data}) && ok; }
    };

    constexpr explicit RequesterGadget(const Kind& kind) : kind_(kind) {}
    ~RequesterGadget() = default;

    void start() { records_.clear(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);

    // What a class does its own way. Each may run a program's code, but for
    // editable and mark, which only read the record.

    // An attribute's data from outside. False when it cannot be read or
    // there is no memory for it.
    virtual bool take(native::Bus& b, u32 row, u32 data, Value& to);
    // Rows changed, a bit for each.
    virtual void changed(u32 object, u32 rows);
    // What OM_GET, or without asked the targets, are given of a row.
    virtual u32 value_of(u32 object, u32 row, bool asked);
    // The text of the field.
    virtual Chars label(u32 object) = 0;
    virtual bool editable(const Record&) const { return false; }
    virtual u32 mark(const Record&) const { return kind_.mark; }
    // The user changed the text of the field.
    virtual void entered(u32 object, const Chars& text);
    // More tags for the requester.
    virtual void prepare(u32 object, u32 requester, Request&);
    // It was closed, with a choice made. The answer of the method.
    virtual u32 chosen(u32 object, u32 requester, u16 version);
    virtual void finished(u32 requester);
    virtual bool other_method(u32 object, u32 msg, u32& result);
    virtual void disposing(u32 object);

    void show(u32 object);  // the text of the field, as label has it
    void notify(u32 object, u32 info);
    // The object's own block for what OM_GET gives of a row, with room for
    // so many characters and a NUL; 0 without memory or object.
    u32 copy_room(u32 object, u32 row, u32 characters);

    const Kind& kind_;
    Records<Record> records_;

private:
    u32 set(u32 object, u32 list, bool fresh);
    u32 request(u32 object, u32 window);
    void collect(u32 object, u32 window, Request&);
    void place_results(u32 object, u32 requester, bool all);

    struct Parts {
        Rect field;
        Rect button;
    };
    static Parts parts(const Rect& box);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    u32 activate(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    u32 key(native::Bus& b, u32 object, u32 msg, u32 code, u32 qualifier);
    // The place in the text under the pointer.
    u32 place_under(native::Bus& b, u32 object, u32 info, i32 x);
    void press(native::Bus& b, u32 object, u32 info, bool on);
    u32 done(native::Bus& b, u32 object, u32 msg);
};

}
