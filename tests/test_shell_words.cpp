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
#include "shell/shell_words.hpp"

#include <string>

using namespace hombre;
using namespace hombre::shell_words;

namespace {

void words_compare_without_case() {
    CHECK(same_word("Execute", "eXECUTE"));
    CHECK(same_word("", ""));
    CHECK(!same_word("execute", "exec"));
    CHECK(!same_word("exec", "execute"));
    // Only letters have a case.
    CHECK(!same_word("[", "{"));
    CHECK(!same_word("@", "`"));
}

void a_part_of_a_line_compares_with_a_word() {
    CHECK(same_word("KEY name", 3, "key"));
    CHECK(same_word("key name", 3, "KEY"));
    CHECK(!same_word("keyx", 4, "key"));
    CHECK(!same_word("ke", 2, "key"));
    CHECK(same_word("x", 0, ""));
}

void only_space_and_tab_are_blanks() {
    CHECK(is_blank(' '));
    CHECK(is_blank('\t'));
    CHECK(!is_blank('\r'));
    CHECK(!is_blank('\n'));
    CHECK(!is_blank('\0'));
}

void a_command_splits_from_its_arguments() {
    const auto split = [](const std::string& line) {
        const CommandSplit s = split_command(line.c_str());
        return line.substr(s.begin, s.end - s.begin) + "|" + line.substr(s.args);
    };
    CHECK(split("") == "|");
    CHECK(split(" \t") == "|");
    CHECK(split("dir") == "dir|");
    CHECK(split(" \tdir  df0: all ") == "dir|df0: all ");
    CHECK(split("\"my script\" one two") == "my script|one two");
    CHECK(split("\"my script\"one") == "my script|one");
    CHECK(split("\"not closed at all") == "not closed at all|");
    CHECK(split("\"\" x") == "|x");
    CHECK(split("\"") == "|");
    // A quote inside a word is part of it.
    CHECK(split("a\"b c\"") == "a\"b|c\"");
}

}

int main() {
    words_compare_without_case();
    a_part_of_a_line_compares_with_a_word();
    only_space_and_tab_are_blanks();
    a_command_splits_from_its_arguments();
    return check::finish("test_shell_words");
}