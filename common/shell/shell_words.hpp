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

#include "../types.hpp"

// How the shell and its scripts read words: blanks, and ASCII letters
// without regard to case.
namespace hombre::shell_words {

inline bool is_blank(char c) { return c == ' ' || c == '\t'; }

inline char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Whether the length bytes at s are word, in any case.
inline bool same_word(const char* s, u32 length, const char* word) {
    for (u32 i = 0; i < length; ++i) {
        if (word[i] == '\0' || lower(s[i]) != lower(word[i])) {
            return false;
        }
    }
    return word[length] == '\0';
}

inline bool same_word(const char* a, const char* b) {
    while (*a != '\0' && lower(*a) == lower(*b)) {
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

// Where the first word of a line lies and where its arguments begin.
struct CommandSplit {
    u32 begin;  // past the blanks and the opening quote
    u32 end;    // one past the word; the closing quote is not part of it
    u32 args;   // past the blanks after the word
};

// Splits a line into its first word and the rest. A word that begins with a
// quote goes on to the next quote or the end, blanks included.
inline CommandSplit split_command(const char* line) {
    CommandSplit split{0, 0, 0};
    while (is_blank(line[split.begin])) {
        ++split.begin;
    }
    const bool quoted = line[split.begin] == '"';
    split.begin += quoted ? 1 : 0;
    split.end = split.begin;
    while (line[split.end] != '\0' &&
           (quoted ? line[split.end] != '"' : !is_blank(line[split.end]))) {
        ++split.end;
    }
    split.args = split.end + (quoted && line[split.end] == '"' ? 1 : 0);
    while (is_blank(line[split.args])) {
        ++split.args;
    }
    return split;
}

}