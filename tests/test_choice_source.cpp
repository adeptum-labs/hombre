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
#include "monitor/choice_source.hpp"

using namespace hombre;

namespace {

struct Case {
    bool carried;
    bool in_store;
    bool in_file;
    bool picked;
    bool diskless;
};

template <typename Check>
void each_case(Check check) {
    for (u32 bits = 0; bits < 32; ++bits) {
        check(Case{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0,
                   (bits & 16) != 0});
    }
}

ChoiceSource source_of(const Case& c) {
    return choice_source(c.carried, [&] { return c.in_store; }, [&] { return c.in_file; });
}

void a_restart_wins_over_the_store_and_the_store_over_a_file() {
    each_case([](const Case& c) {
        ChoiceSource expected = ChoiceSource::Default;
        if (c.carried) {
            expected = ChoiceSource::Carried;
        } else if (c.in_store) {
            expected = ChoiceSource::Store;
        } else if (c.in_file) {
            expected = ChoiceSource::File;
        }
        CHECK(source_of(c) == expected);
    });
}

void a_source_is_asked_only_when_none_before_it_has_the_choice() {
    each_case([](const Case& c) {
        u32 store_asked = 0;
        u32 files_read = 0;
        choice_source(
            c.carried,
            [&] {
                ++store_asked;
                return c.in_store;
            },
            [&] {
                ++files_read;
                return c.in_file;
            });
        CHECK_EQ(store_asked, c.carried ? 0u : 1u);
        CHECK_EQ(files_read, c.carried || c.in_store ? 0u : 1u);
    });
}

// A file another volume had does not keep the disk the system starts from
// from naming its own choice.
void the_waited_disk_names_what_nothing_else_decided() {
    each_case([](const Case& c) {
        const bool expected = !c.diskless && !c.carried && !c.in_store && !c.picked;
        CHECK_EQ(waited_disk_names_choice(source_of(c), c.picked, c.diskless), expected);
    });
}

}

int main() {
    a_restart_wins_over_the_store_and_the_store_over_a_file();
    a_source_is_asked_only_when_none_before_it_has_the_choice();
    the_waited_disk_names_what_nothing_else_decided();
    return check::finish("test_choice_source");
}
