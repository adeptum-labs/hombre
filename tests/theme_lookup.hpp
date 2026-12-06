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

#include "check.hpp"
#include "libs/chrome_theme.hpp"
#include "theme_names.hpp"

#include <cstring>

// Finds themes by the name after theme= in monitor.prefs, as the generated
// names list it. A test that holds the values of a shipped theme names it
// here, so the values keep to their theme however many themes are added
// and wherever they stand in the list.

namespace hombre::test {

// The id of the theme with a prefs name, or kThemeCount for none.
inline u32 theme_index(const char* prefs) {
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        if (std::strcmp(theme_names::kPrefs[i], prefs) == 0) {
            return i;
        }
    }
    return chrome::kThemeCount;
}

// The theme with a prefs name; a build without it fails the test.
inline chrome::Theme theme_named(const char* prefs) {
    const u32 index = theme_index(prefs);
    CHECK(index < chrome::kThemeCount);
    return static_cast<chrome::Theme>(index < chrome::kThemeCount ? index : 0);
}

// The four themes the first release shipped, by their prefs names.
inline constexpr const char* kShippedPrefs[4] = {"hombre", "workbench31", "os4", "elementary"};

}  // namespace hombre::test
