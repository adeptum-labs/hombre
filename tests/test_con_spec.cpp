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
#include "con_spec.hpp"
#include "libs/con_window.hpp"

#include <cstring>

using namespace hombre;

namespace {

ConSpec parsed(const char* name) {
    ConSpec spec;
    u32 error = 0;
    CHECK(parse_con_spec(name, spec, error));
    return spec;
}

u32 refused(const char* name) {
    ConSpec spec;
    u32 error = 0;
    CHECK(!parse_con_spec(name, spec, error));
    return error;
}

void names_of_the_handlers() {
    CHECK(is_con_name("CON:"));
    CHECK(is_con_name("con:0/0/100/100/x"));
    CHECK(is_con_name("RAW:"));
    CHECK(is_con_name("Raw:1/2/3/4"));
    CHECK(!is_con_name("CON"));
    CHECK(!is_con_name("CONSOLE:"));
    CHECK(!is_con_name("RAM:x"));
    CHECK(!is_con_name("*"));
    CHECK_EQ(refused("CONSOLE:"), ERROR_OBJECT_NOT_FOUND);
}

void bare_name_keeps_the_defaults() {
    const ConSpec spec = parsed("CON:");
    CHECK(!spec.raw);
    CHECK_EQ(spec.left, 0);
    CHECK_EQ(spec.top, 0);
    CHECK_EQ(spec.width, ConSpec::kDefault);
    CHECK_EQ(spec.height, ConSpec::kDefault);
    CHECK_EQ(spec.options, 0u);
    CHECK_EQ(spec.title[0], '\0');
    CHECK(parsed("raw:").raw);
}

void the_window_of_more() {
    const ConSpec spec = parsed(
        "CON:0000/0000/0640/0200/ more 40.3 (c) Copyright 1986-94 Commodore-Amiga, Inc. /close");
    CHECK(!spec.raw);
    CHECK_EQ(spec.left, 0);
    CHECK_EQ(spec.top, 0);
    CHECK_EQ(spec.width, 640);
    CHECK_EQ(spec.height, 200);
    CHECK(std::strcmp(spec.title, " more 40.3 (c) Copyright 1986-94 Commodore-Amiga, Inc. ") == 0);
    CHECK_EQ(spec.options, con_option::Close);
}

void parts_may_stop_or_be_empty() {
    ConSpec spec = parsed("CON:10/20");
    CHECK_EQ(spec.left, 10);
    CHECK_EQ(spec.top, 20);
    CHECK_EQ(spec.width, ConSpec::kDefault);
    spec = parsed("CON://300//Title");
    CHECK_EQ(spec.left, 0);
    CHECK_EQ(spec.top, 0);
    CHECK_EQ(spec.width, 300);
    CHECK_EQ(spec.height, ConSpec::kDefault);
    CHECK(std::strcmp(spec.title, "Title") == 0);
    spec = parsed("CON:0/0/200/100/");
    CHECK_EQ(spec.title[0], '\0');
    CHECK_EQ(spec.options, 0u);
}

void every_option_is_read() {
    struct Case {
        const char* word;
        u32 option;
    };
    const Case cases[] = {
        {"CLOSE", con_option::Close},       {"wait", con_option::Wait},
        {"Auto", con_option::Auto},         {"BACKDROP", con_option::Backdrop},
        {"NOBORDER", con_option::NoBorder}, {"nosize", con_option::NoSize},
        {"NODRAG", con_option::NoDrag},     {"NODEPTH", con_option::NoDepth},
        {"NOCLOSE", con_option::NoClose},   {"INACTIVE", con_option::Inactive},
        {"SIMPLE", con_option::Simple},     {"SMART", con_option::Smart},
    };
    for (const Case& c : cases) {
        char name[64] = "CON:0/0/100/50/T/";
        std::strcat(name, c.word);
        CHECK_EQ(parsed(name).options, c.option);
    }
    const ConSpec all = parsed("RAW:1/2/3/4/T/CLOSE/WAIT/AUTO/NOSIZE/NODRAG/NODEPTH");
    CHECK_EQ(all.options, con_option::Close | con_option::Wait | con_option::Auto |
                              con_option::NoSize | con_option::NoDrag | con_option::NoDepth);
}

void unknown_options_are_skipped() {
    const ConSpec spec = parsed("CON:0/0/100/50/T/FROBNICATE/CLOSEALL/CLOSE");
    CHECK_EQ(spec.options, con_option::Close);
}

void screen_takes_a_name() {
    ConSpec spec = parsed("CON:0/0/100/50/T/SCREEN MYPUB");
    CHECK(spec.has(con_option::Screen));
    CHECK(std::strcmp(spec.screen, "MYPUB") == 0);
    spec = parsed("CON:0/0/100/50/T/SCREENOther/CLOSE");
    CHECK(std::strcmp(spec.screen, "Other") == 0);
    CHECK(spec.has(con_option::Close));
    spec = parsed("CON:0/0/100/50/T/screen *");
    CHECK(std::strcmp(spec.screen, "*") == 0);
}

void alt_takes_four_numbers() {
    ConSpec spec = parsed("CON:0/0/100/50/T/ALT10/20/300/150/WAIT");
    CHECK(spec.has(con_option::Alt));
    CHECK(spec.has(con_option::Wait));
    CHECK_EQ(spec.alt_left, 10);
    CHECK_EQ(spec.alt_top, 20);
    CHECK_EQ(spec.alt_width, 300);
    CHECK_EQ(spec.alt_height, 150);
    spec = parsed("CON:0/0/100/50/T/ALT 5/6/70/80");
    CHECK_EQ(spec.alt_left, 5);
    CHECK_EQ(spec.alt_height, 80);
    CHECK_EQ(refused("CON:0/0/100/50/T/ALT1/x/3/4"), ERROR_BAD_TEMPLATE);
}

void numbers_must_be_numbers() {
    CHECK_EQ(refused("CON:x/0/100/50"), ERROR_BAD_TEMPLATE);
    CHECK_EQ(refused("CON:0/0/-100/50"), ERROR_BAD_TEMPLATE);
    CHECK_EQ(refused("CON:0/0/100/5 0"), ERROR_BAD_TEMPLATE);
    CHECK_EQ(refused("CON:0/0/100/999999"), ERROR_BAD_TEMPLATE);
}

void long_title_is_cut() {
    char name[200] = "CON:0/0/100/50/";
    for (u32 i = 0; i < 120; ++i) {
        std::strcat(name, "t");
    }
    const ConSpec spec = parsed(name);
    CHECK_EQ(std::strlen(spec.title), ConSpec::kMaxTitle);
}

void check_place(const char* name, i32 left, i32 top, i32 width, i32 height) {
    const ConWindowPlace place = place_con_window(parsed(name), 640, 256);
    CHECK_EQ(place.left, left);
    CHECK_EQ(place.top, top);
    CHECK_EQ(place.width, width);
    CHECK_EQ(place.height, height);
}

void windows_are_kept_on_the_screen() {
    check_place("CON:", 0, 0, 640, 256);
    check_place("CON:0/50//130/AmigaShell/CLOSE", 0, 50, 640, 130);
    check_place("CON:10/20/300/100", 10, 20, 300, 100);
    check_place("CON:10/20/5/5", 10, 20, 80, 40);
    check_place("CON:600/250/300/100", 560, 216, 80, 40);
    check_place("CON:100/100/9999/9999", 100, 100, 540, 156);
}

void options_give_the_windows_flags() {
    using namespace hombre::ndk;
    constexpr u32 kFrame = WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_SIZEGADGET;
    CHECK_EQ(con_window_flags(parsed("CON:")), kFrame | WFLG_ACTIVATE);
    CHECK_EQ(con_window_flags(parsed("CON://///CLOSE")),
             kFrame | WFLG_ACTIVATE | WFLG_CLOSEGADGET);
    CHECK_EQ(con_window_flags(parsed("CON://///WAIT/INACTIVE")), kFrame | WFLG_CLOSEGADGET);
    CHECK_EQ(con_window_flags(parsed("CON://///CLOSE/NOCLOSE")), kFrame | WFLG_ACTIVATE);
    CHECK_EQ(con_window_flags(parsed("CON://///NOSIZE/NODRAG/NODEPTH/NOBORDER")),
             WFLG_BORDERLESS | WFLG_ACTIVATE);
    CHECK_EQ(con_window_flags(parsed("CON://///BACKDROP")), WFLG_BACKDROP | WFLG_ACTIVATE);
}

void the_window_of_newshell() {
    ConSpec spec;
    u32 error = 0;
    CHECK(parse_shell_window("NewCon:1/2/300/100/T/CLOSE", spec, error));
    CHECK_EQ(spec.left, 1);
    CHECK_EQ(spec.width, 300);
    CHECK(std::strcmp(spec.title, "T") == 0);
    CHECK(spec.has(con_option::Close));
    CHECK(parse_shell_window("con:5", spec, error));
    CHECK_EQ(spec.left, 5);
    CHECK(parse_shell_window("RAW:", spec, error));
    CHECK(!parse_shell_window("NEWRAW:", spec, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!parse_shell_window("AUX:", spec, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!parse_shell_window("NEWCON:x", spec, error));
    CHECK_EQ(error, ERROR_BAD_TEMPLATE);
}

}

int main() {
    names_of_the_handlers();
    bare_name_keeps_the_defaults();
    the_window_of_more();
    parts_may_stop_or_be_empty();
    every_option_is_read();
    unknown_options_are_skipped();
    screen_takes_a_name();
    alt_takes_four_numbers();
    numbers_must_be_numbers();
    long_title_is_cut();
    windows_are_kept_on_the_screen();
    options_give_the_windows_flags();
    the_window_of_newshell();
    return check::finish("test_con_spec");
}
