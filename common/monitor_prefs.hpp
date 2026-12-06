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

}
