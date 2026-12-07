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

#include "libs/chrome_theme.hpp"
#include "theme_names.hpp"
#include "types.hpp"

// The monitor's prefs file: one line, theme=<name>. The first line alone is
// read; spaces and a final CR are ignored, and a name the file does not hold
// means the default theme, which is no error. A theme's prefs name and its
// aliases are read, whatever their case.
//
// The master volume has a file of its own, one line, volume=<0 to 100>, with
// " muted" after it when the sound is muted. Any other first line is as good
// as no file.

namespace hombre::monitor_prefs {

inline constexpr auto& kFile = theme_names::kLine;
inline constexpr auto& kName = theme_names::kPrefs;

// The name of a theme, the default's for one outside the list.
inline constexpr const char* theme_name(chrome::Theme theme) {
    const u32 index = static_cast<u32>(theme);
    return index < chrome::kThemeCount ? kName[index] : kName[0];
}

inline bool same_name(const char* a, const char* b) {
    for (;; ++a, ++b) {
        char x = *a;
        char y = *b;
        if (x >= 'A' && x <= 'Z') {
            x = static_cast<char>(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = static_cast<char>(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
        if (x == '\0') {
            return true;
        }
    }
}

// The theme the first line names, the default theme for anything else.
inline chrome::Theme parse_theme(const char* data, u32 length) {
    char line[32]{};
    u32 kept = 0;
    for (u32 i = 0; i < length && data[i] != '\n'; ++i) {
        const char c = data[i];
        if (c == '\r' || c == ' ' || c == '\t') {
            continue;
        }
        if (kept + 1 < sizeof line) {
            line[kept++] = c;
        }
    }
    line[kept] = '\0';
    constexpr u32 kPrefix = 6;
    if (kept < kPrefix) {
        return chrome::kDefaultTheme;
    }
    char key[kPrefix + 1]{};
    for (u32 i = 0; i < kPrefix; ++i) {
        key[i] = line[i];
    }
    if (!same_name(key, "theme=")) {
        return chrome::kDefaultTheme;
    }
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        if (same_name(line + kPrefix, kName[i])) {
            return static_cast<chrome::Theme>(i);
        }
    }
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr;
         ++alias) {
        if (same_name(line + kPrefix, alias->name)) {
            return static_cast<chrome::Theme>(alias->theme);
        }
    }
    return chrome::kDefaultTheme;
}

// Writes the file's one line, and how many bytes it takes; 0 when it does
// not fit.
inline u32 format_theme(chrome::Theme theme, char* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    const char* line = kFile[static_cast<u32>(theme) < chrome::kThemeCount
                                 ? static_cast<u32>(theme)
                                 : 0];
    u32 length = 0;
    while (line[length] != '\0') {
        ++length;
    }
    if (length + 1 > capacity) {
        return 0;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[i];
    }
    out[length] = '\0';
    return length;
}

inline constexpr u32 kFullVolume = 100;
inline constexpr u32 kDefaultVolume = 40;

struct Volume {
    u32 level = kDefaultVolume;
    bool muted = false;
};

// Steps over `word`, whatever its case, when the text at `at` starts with it.
inline bool take_word(const char* data, u32 end, u32& at, const char* word) {
    u32 i = at;
    for (; *word != '\0'; ++word, ++i) {
        if (i >= end) {
            return false;
        }
        char c = data[i];
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        if (c != *word) {
            return false;
        }
    }
    at = i;
    return true;
}

// The volume the first line holds; false, with `out` left as it was, for a
// line that holds none.
inline bool parse_volume(const char* data, u32 length, Volume& out) {
    if (data == nullptr) {
        return false;
    }
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    u32 end = 0;
    while (end < length && data[end] != '\n') {
        ++end;
    }
    while (end > 0 && blank(data[end - 1])) {
        --end;
    }
    u32 at = 0;
    while (at < end && blank(data[at])) {
        ++at;
    }
    if (!take_word(data, end, at, "volume=")) {
        return false;
    }
    u32 level = 0;
    const u32 first_digit = at;
    for (; at < end && data[at] >= '0' && data[at] <= '9'; ++at) {
        level = level * 10 + static_cast<u32>(data[at] - '0');
        if (level > kFullVolume) {
            return false;
        }
    }
    if (at == first_digit) {
        return false;
    }
    bool muted = false;
    if (at < end) {
        if (!blank(data[at])) {
            return false;
        }
        while (at < end && blank(data[at])) {
            ++at;
        }
        if (!take_word(data, end, at, "muted") || at != end) {
            return false;
        }
        muted = true;
    }
    out = Volume{level, muted};
    return true;
}

// Writes the volume file's one line, and how many bytes it takes; 0 when it
// does not fit.
inline u32 format_volume(const Volume& volume, char* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    char line[24]{};
    u32 length = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0') {
            line[length++] = *text++;
        }
    };
    const u32 level = volume.level < kFullVolume ? volume.level : kFullVolume;
    add("volume=");
    if (level >= 100) {
        line[length++] = static_cast<char>('0' + level / 100);
    }
    if (level >= 10) {
        line[length++] = static_cast<char>('0' + level / 10 % 10);
    }
    line[length++] = static_cast<char>('0' + level % 10);
    if (volume.muted) {
        add(" muted");
    }
    add("\n");
    if (length + 1 > capacity) {
        return 0;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[i];
    }
    out[length] = '\0';
    return length;
}

}
