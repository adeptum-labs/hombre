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

#include "check.hpp"
#include "monitor_prefs.hpp"

#include <cctype>
#include <cstring>
#include <string>

using namespace hombre;

namespace {

chrome::Theme parse(const char* text) {
    return monitor_prefs::parse_theme(text, static_cast<u32>(std::strlen(text)));
}

void the_four_names_are_read_and_written() {
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        char line[32]{};
        const u32 bytes = monitor_prefs::format_theme(theme, line, sizeof line);
        CHECK(bytes != 0);
        CHECK_EQ(static_cast<char>('\n'), line[bytes - 1]);
        CHECK(parse(line) == theme);
        CHECK(parse(monitor_prefs::kFile[index]) == theme);
        CHECK(std::strcmp(monitor_prefs::theme_name(theme), monitor_prefs::kName[index]) == 0);
        // The line is the prefs name, in upper case too.
        std::string upper = std::string("THEME=") + monitor_prefs::kName[index];
        for (char& c : upper) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        CHECK(parse(upper.c_str()) == theme);
    }
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr; ++alias) {
        CHECK(alias->theme < chrome::kThemeCount);
        CHECK(parse((std::string("theme=") + alias->name).c_str()) ==
              static_cast<chrome::Theme>(alias->theme));
    }
    CHECK(std::strcmp(monitor_prefs::kFile[0], "theme=hombre\n") == 0);
    CHECK(std::strcmp(monitor_prefs::kFile[1], "theme=workbench31\n") == 0);
    CHECK(std::strcmp(monitor_prefs::kFile[2], "theme=os4\n") == 0);
    CHECK(std::strcmp(monitor_prefs::kFile[3], "theme=elementary\n") == 0);
}

void reading_ignores_case_spaces_and_a_carriage_return() {
    CHECK(parse("theme=workbench31\r\n") == chrome::Theme::Workbench31);
    CHECK(parse(" THEME = OS4 \r\n") == chrome::Theme::OS4);
    CHECK(parse("theme=elementary") == chrome::Theme::Elementary);
    CHECK(parse("theme=WORKBENCH 31") == chrome::Theme::Workbench31);
    CHECK(parse("\ttheme=hombre\t\r\n") == chrome::Theme::Hombre);
}

void only_the_first_line_counts() {
    CHECK(parse("theme=os4\ntheme=elementary\n") == chrome::Theme::OS4);
    CHECK(parse("theme=elementary\njunk") == chrome::Theme::Elementary);
    CHECK(parse("junk\ntheme=elementary") == chrome::Theme::Hombre);
    CHECK(parse("theme=elementary\ntheme=hombre") == chrome::Theme::Elementary);
}

void anything_else_is_the_default_theme() {
    CHECK(parse("") == chrome::Theme::Hombre);
    CHECK(parse("theme=") == chrome::Theme::Hombre);
    CHECK(parse("theme=unknown") == chrome::Theme::Hombre);
    CHECK(parse("theme=amigaos4") == chrome::Theme::Hombre);
    CHECK(parse("hombre") == chrome::Theme::Hombre);
    CHECK(parse("other=os4") == chrome::Theme::Hombre);
    CHECK(parse("theme") == chrome::Theme::Hombre);
    CHECK(parse("themeworkbench31") == chrome::Theme::Hombre);
    char binary[4] = {'t', 'h', '\0', 'x'};
    CHECK(monitor_prefs::parse_theme(binary, sizeof binary) == chrome::Theme::Hombre);
}

void the_line_needs_room_for_its_newline() {
    char line[32]{};
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, nullptr, sizeof line), 0u);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, line, 13), 0u);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, line, 14), 13u);
    CHECK(std::strcmp(line, "theme=hombre\n") == 0);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Elementary, line, 18), 17u);
    CHECK(std::strcmp(line, "theme=elementary\n") == 0);
}

}

int main() {
    the_four_names_are_read_and_written();
    reading_ignores_case_spaces_and_a_carriage_return();
    only_the_first_line_counts();
    anything_else_is_the_default_theme();
    the_line_needs_room_for_its_newline();
    return check::finish("test_monitor_prefs");
}
