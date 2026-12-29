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

#include "../nothrow_array.hpp"
#include "../types.hpp"

#include <vector>

namespace hombre {

// What Execute does with a script before its first line runs: it obeys the
// dot directives (.KEY, .BRA, .KET, .DEF, .DOLLAR and .DOT) and puts the
// script's arguments in place of the names in brackets.
class ScriptKeys {
public:
    // Arguments may make a script many times longer, so its text is of a kind
    // that says no when memory runs out.
    using Text = NothrowArray<char>;

    // Prints prompt and reads one line into out; false when there is none.
    using Ask = bool (*)(void* ctx, const char* prompt, char* out, u32 size);

    // args is what followed the script's name; cli is what <$$> becomes. Both
    // strings and ctx must outlive the object.
    ScriptKeys(const char* args, u32 cli, Ask ask, void* ctx)
        : args_(args), cli_(cli), ask_(ask), ctx_(ctx) {}

    // Writes the script as it is to run into out. False when a directive is
    // wrong, the arguments do not fit .KEY or memory runs out: message then
    // says why.
    bool prepare(const char* text, u32 length, Text& out);

    // What Execute prints after "EXECUTE: ", with no newline at its end.
    const char* message() const { return message_; }

    // The IoErr code when the arguments do not fit .KEY or memory ran out,
    // otherwise 0.
    u32 fault() const { return fault_; }

private:
    // One item of the .KEY template and what stands for it.
    struct Value {
        bool given = false;      // the arguments gave it
        bool is_switch = false;  // given as /S: the name as written stands for it
        bool has_default = false;
        Text text;
        Text fallback;  // .DEF's
    };

    bool fail(const char* message);
    // Add to out, or note that memory ran out.
    void put(Text& out, char c);
    void put(Text& out, const char* s, u32 length);
    void put(Text& out, const char* s);
    bool take_word(const char* s, u32 length, u32& at, Text& out);
    bool directive(const char* s, u32 length);
    bool set_char(char& which, const char* s, u32 length);
    bool take_key(const char* s, u32 length);
    void take_default(const char* s, u32 length);
    void substitute(const char* s, u32 length, Text& out);
    u32 put_value(const char* s, u32 length, Text& out);
    Value& value_at(u32 item);

    const char* args_;
    u32 cli_;
    Ask ask_;
    void* ctx_;
    bool has_key_ = false;
    char bra_ = '<';  // 0 for a character taken away, as .BRA alone does
    char ket_ = '>';
    char dollar_ = '$';
    char dot_ = '.';
    Text template_;              // ends in a NUL
    std::vector<Value> values_;  // by the template's items, which ReadArgs limits
    const char* message_ = "";
    Text message_text_;  // a message made here, ends in a NUL
    bool no_memory_ = false;
    u32 fault_ = 0;
};

}
