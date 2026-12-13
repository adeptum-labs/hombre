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
#include "libs/workbench/workbench_list.hpp"

#include <string>

using namespace hombre;

namespace {

using namespace workbench_list;

void toolbar_boxes() {
    CHECK_EQ(toolbar_top(14), 17);
    CHECK_EQ(toolbar_border_top(14), 39);
    CHECK_EQ(kToolbarRows, 24);
    CHECK_EQ(kToolbarMinWidth, 164);
    for (u32 i = 1; i < kButtons; ++i) {
        CHECK(kButtonLeft[i] >= kButtonLeft[i - 1] + kButtonSide + 2);
    }
}

void view_modes() {
    CHECK_EQ(view_or(0, 4), 4);
    CHECK_EQ(view_or(1, 2), 1);
    CHECK_EQ(view_or(5, 1), 5);
    CHECK_EQ(view_or(6, 3), 3);
    CHECK_EQ(view_or(0xFFFF, 1), 1);
    CHECK(std::string(view_word(kViewSize)) == "size");
    CHECK(std::string(view_word(9)) == "icon");
}

void names_fold_case() {
    CHECK(name_less("abc", "ABD"));
    CHECK(!name_less("B", "a"));
    CHECK(!name_less("abc", "ABC"));
    CHECK(name_less("ab", "abc"));
}

void rows_follow_the_view() {
    const RowFacts a_facts{true, true, 9, 0, 100, 0, 0};
    const RowFacts b_facts{true, true, 2, 0, 200, 0, 0};
    const RowFacts n_facts{true, false, 0, 0, 0, 0, 0};
    const RowKey a{"Alpha", kTypeProject, &a_facts};
    const RowKey b{"Beta", kTypeProject, &b_facts};
    const RowKey n{"None", kTypeProject, &n_facts};
    const RowKey proj{"Proj", kTypeProject, &a_facts};
    const RowKey tool{"tool", kTypeTool, &b_facts};

    CHECK(row_before(kViewName, proj, tool));
    CHECK(row_before(kViewDate, b, a));
    CHECK(row_before(kViewDate, a, n));

    const RowKey drawer{"Zed", kTypeDrawer, &n_facts};
    const RowKey file{"Abc", kTypeProject, &b_facts};
    CHECK(row_before(kViewSize, drawer, file));
    CHECK(row_before(kViewSize, b, a));
    CHECK(row_before(kViewSize, n, b));

    CHECK(row_before(kViewType, drawer, tool));
    CHECK(row_before(kViewType, tool, proj));
    const RowKey other{"Other", 8, &n_facts};
    CHECK(row_before(kViewType, proj, other));

    const RowKey first{"abc", kTypeProject, &a_facts};
    const RowKey second{"abd", kTypeProject, &a_facts};
    CHECK(row_before(kViewSize, first, second));
}

void size_text() {
    char text[16]{};
    format_size(kTypeDrawer, RowFacts{}, text);
    CHECK(std::string(text) == "Drawer");
    format_size(kTypeDisk, RowFacts{}, text);
    CHECK(std::string(text) == "Disk");
    format_size(kTypeGarbage, RowFacts{}, text);
    CHECK(std::string(text) == "Trashcan");
    format_size(kTypeProject, RowFacts{}, text);
    CHECK(std::string(text) == "-");

    RowFacts facts;
    facts.known = true;
    facts.has_file = true;
    format_size(kTypeProject, facts, text);
    CHECK(std::string(text) == "0");
    facts.size = 123456;
    format_size(kTypeProject, facts, text);
    CHECK(std::string(text) == "123456");
    facts.size = 4294967295u;
    format_size(kTypeProject, facts, text);
    CHECK(std::string(text) == "4294967295");
}

void protection_text() {
    const struct {
        u32 bits;
        const char* text;
    } cases[] = {
        {0, "----rwed"}, {0x0F, "--------"}, {0xF0, "hsparwed"},
        {0x05, "----r-e-"}, {0x40, "-s--rwed"},
    };
    for (const auto& one : cases) {
        char text[9]{};
        format_protection(one.bits, text);
        CHECK(std::string(text) == one.text);
    }
}

std::string stamp_date(u32 days) {
    RowFacts facts;
    facts.known = true;
    facts.has_file = true;
    facts.days = days;
    char date[16]{};
    char time[16]{};
    format_stamp(facts, date, time);
    return date;
}

std::string stamp_time(u32 minutes, u32 ticks) {
    RowFacts facts;
    facts.known = true;
    facts.has_file = true;
    facts.minutes = minutes;
    facts.ticks = ticks;
    char date[16]{};
    char time[16]{};
    format_stamp(facts, date, time);
    return time;
}

void stamp_text() {
    RowFacts facts;
    facts.known = true;
    facts.has_file = true;
    char date[16]{};
    char time[16]{};
    format_stamp(facts, date, time);
    CHECK(std::string(date) == "01-Jan-78");
    CHECK(std::string(time) == "00:00:00");

    CHECK(stamp_date(7300) == "27-Dec-97");
    CHECK(stamp_date(17000) == "18-Jul-24");
    CHECK(stamp_date(17531) == "31-Dec-25");
    CHECK(stamp_time(754, 1350) == "12:34:27");

    format_stamp(RowFacts{}, date, time);
    CHECK(std::string(date) == "");
    CHECK(std::string(time) == "");
}

void columns_place_after_the_widest_text() {
    const ColumnPlaces places = place_columns(Columns{40, 24, 64, 72, 64});
    CHECK_EQ(places.name, 2);
    CHECK_EQ(places.size_end, 82);
    CHECK_EQ(places.protection, 98);
    CHECK_EQ(places.date, 178);
    CHECK_EQ(places.time, 266);
    CHECK_EQ(places.width, 332);
}

}  // namespace

int main() {
    toolbar_boxes();
    view_modes();
    names_fold_case();
    rows_follow_the_view();
    size_text();
    protection_text();
    stamp_text();
    columns_place_after_the_widest_text();
    return check::finish("test_workbench_list");
}
