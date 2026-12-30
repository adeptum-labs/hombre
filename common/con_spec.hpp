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

#include "dos_errors.hpp"
#include "types.hpp"

// The window a CON: or RAW: name asks for, as the AmigaDOS manual writes
// it: CON:left/top/width/height/title/option/option..., every part
// optional from the right. The numbers are decimal and may have leading
// zeros; an empty one keeps its default. The options are words in any
// case; SCREEN takes the public screen's name after it, ALT the four
// numbers of the alternative size, in its own part and the three after.
// Unknown options are skipped, as a handler that does not know them would.

namespace hombre {

namespace con_option {

constexpr u32 Close = 1u << 0;
constexpr u32 Wait = 1u << 1;
constexpr u32 Auto = 1u << 2;
constexpr u32 Backdrop = 1u << 3;
constexpr u32 NoBorder = 1u << 4;
constexpr u32 NoSize = 1u << 5;
constexpr u32 NoDrag = 1u << 6;
constexpr u32 NoDepth = 1u << 7;
constexpr u32 NoClose = 1u << 8;
constexpr u32 Inactive = 1u << 9;
constexpr u32 Simple = 1u << 10;
constexpr u32 Smart = 1u << 11;
constexpr u32 Screen = 1u << 12;
constexpr u32 Alt = 1u << 13;

}

struct ConSpec {
    static constexpr u32 kMaxTitle = 79;
    static constexpr u32 kMaxScreen = 79;
    static constexpr i32 kDefault = -1;

    bool raw = false;
    i32 left = 0;
    i32 top = 0;
    i32 width = kDefault;
    i32 height = kDefault;
    i32 alt_left = 0;
    i32 alt_top = 0;
    i32 alt_width = 0;
    i32 alt_height = 0;
    u32 options = 0;
    char title[kMaxTitle + 1]{};
    char screen[kMaxScreen + 1]{};

    bool has(u32 option) const { return (options & option) != 0; }
};

namespace con_spec_detail {

constexpr char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; }

// Whether the text from at to end starts with word, in any case.
inline bool starts_with(const char* at, const char* end, const char* word) {
    for (; *word != '\0'; ++word, ++at) {
        if (at == end || upper(*at) != *word) {
            return false;
        }
    }
    return true;
}

inline bool same_word(const char* at, const char* end, const char* word) {
    while (word[0] != '\0' && at != end) {
        if (upper(*at++) != *word++) {
            return false;
        }
    }
    return word[0] == '\0' && at == end;
}

inline bool is_space(char c) { return c == ' ' || c == '\t'; }

// A decimal number of the part; an empty part keeps value as it is.
inline bool number(const char* at, const char* end, i32& value) {
    if (at == end) {
        return true;
    }
    i64 n = 0;
    for (; at != end; ++at) {
        if (*at < '0' || *at > '9' || n > 0xFFFF) {
            return false;
        }
        n = n * 10 + (*at - '0');
    }
    value = static_cast<i32>(n);
    return true;
}

inline void copy(char* to, u32 max, const char* at, const char* end) {
    u32 n = 0;
    for (; at != end && n < max; ++at) {
        to[n++] = *at;
    }
    to[n] = '\0';
}

// The characters of one part of the name, at up to end.
struct Part {
    const char* at;
    const char* end;
};

inline Part part_at(const char* at) {
    const char* end = at;
    while (*end != '\0' && *end != '/') {
        ++end;
    }
    return {at, end};
}

inline const char* after(const Part& p) { return *p.end == '/' ? p.end + 1 : p.end; }

}

// True for a name of the console handlers, CON: or RAW: in any case, with
// or without a window description after the colon.
inline bool is_con_name(const char* name) {
    using namespace con_spec_detail;
    const char* end = name;
    while (*end != '\0') {
        ++end;
    }
    return starts_with(name, end, "CON:") || starts_with(name, end, "RAW:");
}

// Reads a CON: or RAW: name into spec. False, with error set to
// ERROR_OBJECT_NOT_FOUND for a name of another device or
// ERROR_BAD_TEMPLATE for a part that is no number where one belongs.
inline bool parse_con_spec(const char* name, ConSpec& spec, u32& error) {
    using namespace con_spec_detail;
    spec = ConSpec{};
    if (!is_con_name(name)) {
        error = ERROR_OBJECT_NOT_FOUND;
        return false;
    }
    spec.raw = upper(name[0]) == 'R';
    const char* at = name + 4;
    i32* const numbers[] = {&spec.left, &spec.top, &spec.width, &spec.height};
    for (i32* field : numbers) {
        if (*at == '\0') {
            return true;
        }
        const Part p = part_at(at);
        if (!number(p.at, p.end, *field)) {
            error = ERROR_BAD_TEMPLATE;
            return false;
        }
        at = after(p);
    }
    if (*at == '\0') {
        return true;
    }
    const Part title = part_at(at);
    copy(spec.title, ConSpec::kMaxTitle, title.at, title.end);
    at = after(title);
    struct Flag {
        const char* word;
        u32 option;
    };
    static constexpr Flag kFlags[] = {
        {"CLOSE", con_option::Close},       {"WAIT", con_option::Wait},
        {"AUTO", con_option::Auto},         {"BACKDROP", con_option::Backdrop},
        {"NOBORDER", con_option::NoBorder}, {"NOSIZE", con_option::NoSize},
        {"NODRAG", con_option::NoDrag},     {"NODEPTH", con_option::NoDepth},
        {"NOCLOSE", con_option::NoClose},   {"INACTIVE", con_option::Inactive},
        {"SIMPLE", con_option::Simple},     {"SMART", con_option::Smart},
    };
    while (*at != '\0') {
        Part p = part_at(at);
        at = after(p);
        while (p.at != p.end && is_space(*p.at)) {
            ++p.at;
        }
        while (p.end != p.at && is_space(p.end[-1])) {
            --p.end;
        }
        if (starts_with(p.at, p.end, "SCREEN")) {
            const char* screen = p.at + 6;
            while (screen != p.end && is_space(*screen)) {
                ++screen;
            }
            copy(spec.screen, ConSpec::kMaxScreen, screen, p.end);
            spec.options |= con_option::Screen;
            continue;
        }
        if (starts_with(p.at, p.end, "ALT")) {
            const char* first = p.at + 3;
            while (first != p.end && is_space(*first)) {
                ++first;
            }
            i32* const alt[] = {&spec.alt_top, &spec.alt_width, &spec.alt_height};
            if (!number(first, p.end, spec.alt_left)) {
                error = ERROR_BAD_TEMPLATE;
                return false;
            }
            for (i32* field : alt) {
                const Part q = part_at(at);
                if (!number(q.at, q.end, *field)) {
                    error = ERROR_BAD_TEMPLATE;
                    return false;
                }
                at = after(q);
            }
            spec.options |= con_option::Alt;
            continue;
        }
        for (const Flag& flag : kFlags) {
            if (same_word(p.at, p.end, flag.word)) {
                spec.options |= flag.option;
            }
        }
    }
    return true;
}

// Reads the window NewShell is given into spec, as parse_con_spec does. It
// may be named NEWCON: as well, the line editing console of AmigaOS 1.3.
inline bool parse_shell_window(const char* name, ConSpec& spec, u32& error) {
    const char* end = name;
    while (*end != '\0') {
        ++end;
    }
    const bool newcon = con_spec_detail::starts_with(name, end, "NEWCON:");
    return parse_con_spec(newcon ? name + 3 : name, spec, error);
}

}
