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

#include "script_keys.hpp"

#include "../dos_errors.hpp"
#include "../format.hpp"
#include "../libs/dos/dos.hpp"

#include <utility>

namespace hombre {

namespace {

bool is_blank(char c) { return c == ' ' || c == '\t'; }

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_word(const char* s, u32 length, const char* word) {
    for (u32 i = 0; i < length; ++i) {
        if (word[i] == '\0' || lower(s[i]) != word[i]) {
            return false;
        }
    }
    return word[length] == '\0';
}

}

void ScriptKeys::put(Text& out, char c) {
    // Once there is no memory, asking for each character again only takes time.
    if (no_memory_ || !out.push_back(c)) {
        no_memory_ = true;
    }
}

void ScriptKeys::put(Text& out, const char* s, u32 length) {
    for (u32 i = 0; i < length && !no_memory_; ++i) {
        put(out, s[i]);
    }
}

void ScriptKeys::put(Text& out, const char* s) {
    while (*s != '\0') {
        put(out, *s++);
    }
}

// Takes the next word of a directive from s at `at` into out: up to a blank,
// '=' or ';', or what quotes hold, with *N, *E and *x as ReadArgs has them.
// False when there is none.
bool ScriptKeys::take_word(const char* s, u32 length, u32& at, Text& out) {
    out.clear();
    while (at < length && is_blank(s[at])) {
        ++at;
    }
    if (at == length || s[at] == ';' || s[at] == '=') {
        return false;
    }
    if (s[at] != '"') {
        while (at < length && !is_blank(s[at]) && s[at] != ';' && s[at] != '=') {
            put(out, s[at++]);
        }
        return true;
    }
    ++at;
    while (at < length && s[at] != '"') {
        char c = s[at++];
        if (c == '*' && at < length) {
            c = s[at++];
            c = lower(c) == 'n' ? '\n' : lower(c) == 'e' ? '\x1B' : c;
        }
        put(out, c);
    }
    at += at < length ? 1 : 0;
    return true;
}

bool ScriptKeys::fail(const char* message) {
    message_ = message;
    return false;
}

ScriptKeys::Value& ScriptKeys::value_at(u32 item) {
    if (item >= values_.size()) {
        values_.resize(item + 1);
    }
    return values_[item];
}

bool ScriptKeys::prepare(const char* text, u32 length, Text& out) {
    out.clear();
    for (u32 at = 0; at < length && !no_memory_;) {
        u32 end = at;
        while (end < length && text[end] != '\n') {
            ++end;
        }
        const char* line = text + at;
        const u32 bytes = end - at;
        at = end < length ? end + 1 : end;
        if (dot_ != '\0' && bytes != 0 && line[0] == dot_) {
            if (!directive(line + 1, bytes - 1)) {
                return false;
            }
            continue;
        }
        if (has_key_ && bra_ != '\0') {
            substitute(line, bytes, out);
        } else {
            put(out, line, bytes);
        }
        put(out, '\n');
    }
    if (no_memory_) {
        fault_ = ERROR_NO_FREE_STORE;
        return fail("No room for the script");
    }
    return true;
}

// A directive, without the dot. A dot alone or before a blank is a comment.
bool ScriptKeys::directive(const char* s, u32 length) {
    u32 word = 0;
    while (word < length && !is_blank(s[word])) {
        ++word;
    }
    const char* rest = s + word;
    const u32 left = length - word;
    if (word == 0) {
        return true;
    }
    if (same_word(s, word, "key") || same_word(s, word, "k")) {
        return take_key(rest, left);
    }
    if (same_word(s, word, "bra")) {
        return set_char(bra_, rest, left);
    }
    if (same_word(s, word, "ket")) {
        return set_char(ket_, rest, left);
    }
    if (same_word(s, word, "dollar")) {
        return set_char(dollar_, rest, left);
    }
    if (same_word(s, word, "dot")) {
        return set_char(dot_, rest, left);
    }
    if (same_word(s, word, "def")) {
        if (!has_key_) {
            return fail("Missing .KEY directive");
        }
        take_default(rest, left);
        return true;
    }
    return fail("Invalid directive");
}

// The one character a directive names; with none, there is no such character
// any more.
bool ScriptKeys::set_char(char& which, const char* s, u32 length) {
    Text word;
    u32 at = 0;
    (void)take_word(s, length, at, word);
    if (word.size() > 1) {
        return fail("Invalid directive argument");
    }
    which = word.empty() ? '\0' : word[0];
    return true;
}

bool ScriptKeys::take_key(const char* s, u32 length) {
    if (has_key_) {
        return fail("More than one .KEY directive");
    }
    u32 at = 0;
    if (!take_word(s, length, at, template_)) {
        return fail("Illegal KEY directive");
    }
    put(template_, '\0');
    if (no_memory_) {
        return true;  // prepare tells of it
    }
    has_key_ = true;
    struct Call {
        ScriptKeys& keys;
    } call{*this};
    fault_ = Dos::parse_items(
        template_.begin(), args_,
        [](void* ctx, u32 item, Dos::ArgKind kind, const char* text) {
            Value& v = static_cast<Call*>(ctx)->keys.value_at(item);
            v.given = true;
            v.is_switch = kind == Dos::ArgKind::Switch;
            static_cast<Call*>(ctx)->keys.put(v.text, text);
        },
        [](void* ctx, const char* prompt, char* out, u32 size) {
            const ScriptKeys& keys = static_cast<Call*>(ctx)->keys;
            return keys.ask_ != nullptr && keys.ask_(keys.ctx_, prompt, out, size);
        },
        &call);
    if (fault_ == 0) {
        return true;
    }
    put(message_text_, "Parameters unsuitable for key \"");
    put(message_text_, template_.begin());
    put(message_text_, '"');
    put(message_text_, '\0');
    return fail(no_memory_ ? "Parameters unsuitable for the key" : message_text_.begin());
}

// .DEF name [=] value: the first for a name counts.
void ScriptKeys::take_default(const char* s, u32 length) {
    Text name;
    u32 at = 0;
    if (!take_word(s, length, at, name)) {
        return;
    }
    put(name, '\0');
    while (at < length && is_blank(s[at])) {
        ++at;
    }
    if (at < length && s[at] == '=') {
        ++at;
    }
    Text text;
    (void)take_word(s, length, at, text);
    if (no_memory_) {
        return;
    }
    const i32 item = Dos::template_item(template_.begin(), name.begin());
    if (item < 0) {
        return;
    }
    Value& v = value_at(static_cast<u32>(item));
    if (!v.has_default) {
        v.has_default = true;
        v.fallback = std::move(text);
    }
}

// Copies s with what stands in brackets replaced. A bracket that is not closed
// takes everything after it.
void ScriptKeys::substitute(const char* s, u32 length, Text& out) {
    u32 stop = length;     // where the bracket the scan is in ends
    bool inside = false;
    for (u32 at = 0; !no_memory_;) {
        if (at == stop) {
            if (!inside || stop == length) {
                return;
            }
            at = stop + 1;
            stop = length;
            inside = false;
            continue;
        }
        if (s[at] != bra_) {
            put(out, s[at++]);
            continue;
        }
        ++at;
        // A bracket in another's default text takes all that is left of it:
        // the first ket ended the outer one.
        if (!inside) {
            inside = true;
            stop = at;
            while (stop < length && (ket_ == '\0' || s[stop] != ket_)) {
                ++stop;
            }
        }
        at += put_value(s + at, stop - at, out);
    }
}

// Puts what stands for the text between two brackets: the CLI's number for $$,
// or the argument, or .DEF's text. Gives how much of the text is done with:
// what follows a name of none of those and its '$' has brackets of its own and
// is left to the caller, as a line may nest them deeper than the stack goes.
u32 ScriptKeys::put_value(const char* s, u32 length, Text& out) {
    if (dollar_ != '\0' && length >= 2 && s[0] == dollar_ && s[1] == dollar_) {
        char digits[16];
        format_u64(digits, sizeof digits, cli_, 10);
        put(out, digits);
        return length;
    }
    u32 name_length = 0;
    while (name_length < length && (dollar_ == '\0' || s[name_length] != dollar_)) {
        ++name_length;
    }
    Text name;
    put(name, s, name_length);
    put(name, '\0');
    if (no_memory_) {
        return length;
    }
    const i32 item = Dos::template_item(template_.begin(), name.begin());
    const Value* v = item >= 0 && static_cast<usize>(item) < values_.size()
                         ? &values_[static_cast<usize>(item)]
                         : nullptr;
    if (v != nullptr && v->given) {
        if (v->is_switch) {
            put(out, s, name_length);
        } else {
            put(out, v->text.begin(), v->text.size());
        }
        return length;
    }
    if (v != nullptr && v->has_default) {
        put(out, v->fallback.begin(), v->fallback.size());
        return length;
    }
    return name_length < length ? name_length + 1 : length;
}

}
