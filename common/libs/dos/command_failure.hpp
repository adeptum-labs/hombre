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

#include "../../types.hpp"

// What a shell says of a command that did not run or that failed, for the
// shells and for the System and Execute of dos.library.

namespace hombre {

// The return code of a command that cannot be found or is no program.
inline constexpr u32 kCannotRunCode = 10;

// The FailAt of a new CLI.
inline constexpr u32 kDefaultFailLevel = 10;

// A line of text put together in place, cut where it is full.
class FailureText {
public:
    // "word: Unknown command", or that its file is no program.
    static FailureText cannot_run(const char* word, bool found) {
        FailureText t;
        t.add_word(word);
        t.add(found ? ": file is not executable" : ": Unknown command");
        return t;
    }

    // "word failed returncode 10", with the command line's first word.
    static FailureText failed(const char* line, u32 code) {
        FailureText t;
        t.add_word(line);
        t.add(" failed returncode ");
        char digits[10];
        u32 n = 0;
        do {
            digits[n++] = static_cast<char>('0' + code % 10);
            code /= 10;
        } while (code != 0);
        while (n != 0) {
            t.put(digits[--n]);
        }
        return t;
    }

    const char* text() const { return text_; }
    u32 length() const { return length_; }

    FailureText& end_line() {
        put('\n');
        return *this;
    }

private:
    // Room for what follows the word, however long that is.
    static constexpr u32 kWordEnd = 512;
    static constexpr u32 kSize = kWordEnd + 64;

    void put(char c) {
        if (length_ + 1 < kSize) {
            text_[length_++] = c;
            text_[length_] = '\0';
        }
    }

    void add(const char* text) {
        while (*text != '\0') {
            put(*text++);
        }
    }

    void add_word(const char* line) {
        while (*line == ' ' || *line == '\t') {
            ++line;
        }
        const bool quoted = *line == '"';
        line += quoted ? 1 : 0;
        while (*line != '\0' && length_ < kWordEnd &&
               (quoted ? *line != '"' : *line != ' ' && *line != '\t')) {
            put(*line++);
        }
    }

    char text_[kSize]{};
    u32 length_ = 0;
};

}
