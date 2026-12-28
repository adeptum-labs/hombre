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

#include "../format.hpp"
#include "../libs/dos/dos.hpp"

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

void append(std::vector<char>& out, const char* text) {
    while (*text != '\0') {
        out.push_back(*text++);
    }
}

void append(std::vector<char>& out, const char* s, u32 length) {
    for (u32 i = 0; i < length; ++i) {
        out.push_back(s[i]);
    }
}

// Takes the next word of a directive from s at `at` into out: up to a blank,
// '=' or ';', or what quotes hold, with *N, *E and *x as ReadArgs has them.
// False when there is none.
bool take_word(const char* s, u32 length, u32& at, std::vector<char>& out) {
    out.clear();
    while (at < length && is_blank(s[at])) {
        ++at;
    }
    if (at == length || s[at] == ';' || s[at] == '=') {
        return false;
    }
    if (s[at] != '"') {
        while (at < length && !is_blank(s[at]) && s[at] != ';' && s[at] != '=') {
            out.push_back(s[at++]);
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
        out.push_back(c);
    }
    at += at < length ? 1 : 0;
    return true;
}

}

bool ScriptKeys::fail(const char* message) {
    message_.clear();
    append(message_, message);
    message_.push_back('\0');
    return false;
}

ScriptKeys::Value& ScriptKeys::value_at(u32 item) {
    if (item >= values_.size()) {
        values_.resize(item + 1);
    }
    return values_[item];
}

bool ScriptKeys::prepare(const char* text, u32 length, std::vector<char>& out) {
    out.clear();
    for (u32 at = 0; at < length;) {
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
            append(out, line, bytes);
        }
        out.push_back('\n');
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
    std::vector<char> word;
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
    template_.push_back('\0');
    has_key_ = true;
    struct Call {
        ScriptKeys& keys;
    } call{*this};
    fault_ = Dos::parse_items(
        template_.data(), args_,
        [](void* ctx, u32 item, Dos::ArgKind kind, const char* text) {
            Value& v = static_cast<Call*>(ctx)->keys.value_at(item);
            v.given = true;
            v.is_switch = kind == Dos::ArgKind::Switch;
            append(v.text, text);
        },
        [](void* ctx, const char* prompt, char* out, u32 size) {
            const ScriptKeys& keys = static_cast<Call*>(ctx)->keys;
            return keys.ask_ != nullptr && keys.ask_(keys.ctx_, prompt, out, size);
        },
        &call);
    if (fault_ == 0) {
        return true;
    }
    fail("Parameters unsuitable for key \"");
    message_.pop_back();
    append(message_, template_.data());
    message_.push_back('"');
    message_.push_back('\0');
    return false;
}

// .DEF name [=] value: the first for a name counts.
void ScriptKeys::take_default(const char* s, u32 length) {
    std::vector<char> name;
    u32 at = 0;
    if (!take_word(s, length, at, name)) {
        return;
    }
    name.push_back('\0');
    while (at < length && is_blank(s[at])) {
        ++at;
    }
    if (at < length && s[at] == '=') {
        ++at;
    }
    std::vector<char> text;
    (void)take_word(s, length, at, text);
    const i32 item = Dos::template_item(template_.data(), name.data());
    if (item < 0) {
        return;
    }
    Value& v = value_at(static_cast<u32>(item));
    if (!v.has_default) {
        v.has_default = true;
        v.fallback = text;
    }
}

// Copies s with what stands in brackets replaced. A bracket that is not closed
// takes everything after it.
void ScriptKeys::substitute(const char* s, u32 length, std::vector<char>& out) {
    for (u32 at = 0; at < length;) {
        if (s[at] != bra_) {
            out.push_back(s[at++]);
            continue;
        }
        ++at;
        u32 end = at;
        while (end < length && (ket_ == '\0' || s[end] != ket_)) {
            ++end;
        }
        put_value(s + at, end - at, out);
        at = end < length ? end + 1 : end;
    }
}

// What stands for the text between two brackets: the CLI's number for $$, or
// the argument, or .DEF's text, or what follows the name after a '$'.
void ScriptKeys::put_value(const char* s, u32 length, std::vector<char>& out) {
    if (dollar_ != '\0' && length >= 2 && s[0] == dollar_ && s[1] == dollar_) {
        char digits[16];
        format_u64(digits, sizeof digits, cli_, 10);
        append(out, digits);
        return;
    }
    u32 name_length = 0;
    while (name_length < length && (dollar_ == '\0' || s[name_length] != dollar_)) {
        ++name_length;
    }
    std::vector<char> name(s, s + name_length);
    name.push_back('\0');
    const i32 item = Dos::template_item(template_.data(), name.data());
    const Value* v = item >= 0 && static_cast<usize>(item) < values_.size()
                         ? &values_[static_cast<usize>(item)]
                         : nullptr;
    if (v != nullptr && v->given) {
        if (v->is_switch) {
            append(out, s, name_length);
        } else {
            out.insert(out.end(), v->text.begin(), v->text.end());
        }
        return;
    }
    if (v != nullptr && v->has_default) {
        out.insert(out.end(), v->fallback.begin(), v->fallback.end());
        return;
    }
    if (name_length < length) {
        substitute(s + name_length + 1, length - name_length - 1, out);
    }
}

}
