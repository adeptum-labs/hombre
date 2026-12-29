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
#include "libs/dos/dos_ndk.hpp"
#include "shell/script_keys.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace hombre;

namespace {

// Prepares text as Execute does in CLI 2 and returns the script to run, or
// "! " and the message.
std::string prepare(const std::string& text, const char* args = "") {
    ScriptKeys keys(args, 2, nullptr, nullptr);
    ScriptKeys::Text out;
    if (!keys.prepare(text.data(), static_cast<u32>(text.size()), out)) {
        return std::string("! ") + keys.message();
    }
    return std::string(out.begin(), out.end());
}

void a_script_without_directives_stays_as_it_is() {
    CHECK(prepare("Echo <a> <$$>\n\n; hi\n", "one") == "Echo <a> <$$>\n\n; hi\n");
    CHECK(prepare("Echo x") == "Echo x\n");
    CHECK(prepare("") == "");
}

void directive_lines_are_taken_out() {
    CHECK(prepare(".key a\n.BRA {\n.Ket }\n.def a x\n.dollar #\nEcho hi\n") == "Echo hi\n");
    CHECK(prepare("; hi\n.k a\nEcho\n") == "; hi\nEcho\n");
    CHECK(prepare(". a comment\n.\n.\tb\nEcho\n") == "Echo\n");
    CHECK(prepare(" .foo\n") == " .foo\n");
    CHECK(prepare(".bra {\n.ket }\nEcho <a>\n") == "Echo <a>\n");
    // Another dot character, or none.
    CHECK(prepare(".dot #\n# text\n#bra {\n.def a\n") == ".def a\n");
    CHECK(prepare(".dot\n.foo\n") == ".foo\n");
}

void wrong_directives_are_told_of() {
    for (const char* line : {".ke a", ".keyx", ".dol $", ".d", ".b", ".foo", ".;", ".\\"}) {
        CHECK(prepare(std::string("Echo first\n") + line + "\n") == "! Invalid directive");
    }
    CHECK(prepare(".bra {{\n") == "! Invalid directive argument");
    CHECK(prepare(".dollar ##\n") == "! Invalid directive argument");
    CHECK(prepare(".bra \"{\"\n") == "");
    CHECK(prepare(".key a\n.key b\n") == "! More than one .KEY directive");
    CHECK(prepare(".key\n") == "! Illegal KEY directive");
    CHECK(prepare(".key ; a\n") == "! Illegal KEY directive");
    CHECK(prepare(".def a b\n.key a\n") == "! Missing .KEY directive");
}

void arguments_must_fit_the_key() {
    const auto fault = [](const char* text, const char* args) {
        ScriptKeys keys(args, 2, nullptr, nullptr);
        ScriptKeys::Text out;
        const std::string script(text);
        CHECK(!keys.prepare(script.data(), static_cast<u32>(script.size()), out));
        CHECK(std::string(keys.message()) == "Parameters unsuitable for key \"a/A\"");
        return keys.fault();
    };
    CHECK_EQ(fault("Echo f\n.key a/A\n", ""), ndk::ERROR_REQUIRED_ARG_MISSING);
    CHECK_EQ(fault(".key a/A b\n", "x y"), ndk::ERROR_TOO_MANY_ARGS);
    CHECK(prepare(".key n/N\n", "x") == "! Parameters unsuitable for key \"n/N\"");
    CHECK(prepare(".key from=f/A,to\n", "x y") == "! Parameters unsuitable for key \"from\"");
}

void a_question_asks_for_the_arguments() {
    std::string prompt;
    ScriptKeys keys("?", 2,
                    [](void* ctx, const char* text, char* out, u32 size) {
                        *static_cast<std::string*>(ctx) += text;
                        std::snprintf(out, size, "typed");
                        return true;
                    },
                    &prompt);
    const std::string text = ".key a/A\nEcho <a>\n";
    ScriptKeys::Text out;
    CHECK(keys.prepare(text.data(), static_cast<u32>(text.size()), out));
    CHECK(prompt == "a/A: ");
}

void arguments_stand_for_their_names() {
    const std::string key = ".key a,b,c\n";
    CHECK(prepare(key + "Echo <a> <B>|<c>|<d>|\n", "one two") == "Echo one two|||\n");
    CHECK(prepare("<a>\n.key a\n<a>\n", "one") == "<a>\none\n");
    // The text goes in as it is, once, with quotes and escapes taken out.
    CHECK(prepare(key + "x \"<a>\" ; <a>\n", "\"p  <b> *\"q*\"\" z") ==
          "x \"p  <b> \"q\"\" ; p  <b> \"q\"\n");
    CHECK(prepare(key + "< a>|<a >|<a/A>|\n", "one") == "|||\n");
    CHECK(prepare(".key \"from=f/A,to\"\n<from> <f> <to>\n", "x y") == "x x y\n");
    CHECK(prepare(".key com/A,rest/F\n<com>|<rest>\n", "x y  z") == "x|y  z\n");
}

void a_switch_gives_its_name_as_written() {
    CHECK(prepare(".key clone/S\n<Clone> <clone>\n", "CLONE") == "Clone clone\n");
    CHECK(prepare(".key clone/S\n<Clone>|<clone$no>\n") == "|no\n");
}

void numbers_and_lists_are_empty() {
    CHECK(prepare(".key n/N,m/M\n<n$x>|<m$y>|\n", "12 a b") == "||\n");
    CHECK(prepare(".key n/N,m/M\n<n$x>|<m$y>|\n") == "x|y|\n");
}

void defaults_stand_for_what_was_not_given() {
    const std::string key = ".key a,b,c,d\n";
    CHECK(prepare(key + "<a$x> <b$x y> <$z> <e$q>\n", "one") == "one x y z q\n");
    CHECK(prepare(key + "<b$x$y>|<b$$>|<$>|<>|\n") == "x$y|$|||\n");
    CHECK(prepare(key + ".def b = one\n.def b two\n<a$x>|<b$x>\n", "\"\"") == "|one\n");
    CHECK(prepare(key + ".def b \"x y\" z\n<b>\n.def c\n<c$q>|\n") == "x y\n|\n");
    CHECK(prepare(key + "<b>|\n.def b late\n<b>\n.def nosuch x\n.def\n") == "|\nlate\n");
}

void the_default_text_has_its_own_brackets() {
    const std::string key = ".key a,b,c,d\n";
    CHECK(prepare(key + "<c$x<b>y>\n", "1 2") == "x2y>\n");
    CHECK(prepare(key + "<c$<$$>>\n") == "2>\n");
    CHECK(prepare(key + "<c$<d$q>>\n") == "q>\n");
    CHECK(prepare(key + "<a$<b>>\n", "1 2") == "1>\n");
}

// A script may nest brackets deeper than a task's stack goes.
void brackets_may_nest_without_end() {
    constexpr u32 kDepth = 200000;
    std::string line = ".key a\n";
    for (u32 i = 0; i < kDepth; ++i) {
        line += "<$";
    }
    CHECK(prepare(line + "x\n") == "x\n");
    CHECK(prepare(line + "x>y\n") == "xy\n");
}

// Arguments that make a script outgrow the memory there is end it with a
// message.
void a_script_too_large_for_memory_is_told_of() {
    std::string text = ".key a\n";
    for (u32 i = 0; i < 1000; ++i) {
        text += "<a>";
    }
    const std::string arg(200, 'x');
    CHECK_EQ(prepare(text, arg.c_str()).size(), 200001u);
    const auto take = TableMemory::take;
    TableMemory::take = [](usize bytes) {
        return bytes > 64 * 1024 ? nullptr : TableMemory::from_heap(bytes);
    };
    ScriptKeys keys(arg.c_str(), 2, nullptr, nullptr);
    ScriptKeys::Text out;
    CHECK(!keys.prepare(text.data(), static_cast<u32>(text.size()), out));
    CHECK(std::string(keys.message()) == "No room for the script");
    CHECK_EQ(keys.fault(), ndk::ERROR_NO_FREE_STORE);
    TableMemory::take = take;
}

void a_double_dollar_is_the_number_of_the_cli() {
    CHECK(prepare(".key a\nT:x<$$> <$$$q>\n") == "T:x2 2\n");
    CHECK(prepare(".key a\n.dollar #\n<##>|<$$>|<a$none>|<a#some>\n") == "2|||some\n");
    CHECK(prepare(".key a\n.dollar\n<$$>|<b$x>|\n") == "||\n");
}

void an_open_bracket_runs_to_the_end_of_the_line() {
    CHECK(prepare(".key a\nEcho 2 <a\nEcho a > b\nEcho x <a y\n", "one") ==
          "Echo 2 one\nEcho a > b\nEcho x \n");
}

void the_brackets_can_change() {
    CHECK(prepare(".key a\n.bra {\n.ket }\n{a} <a> {$$}\n", "one") == "one <a> 2\n");
    CHECK(prepare(".key a\n.bra\n<a>\n", "one") == "<a>\n");
}

}

int main() {
    a_script_without_directives_stays_as_it_is();
    directive_lines_are_taken_out();
    wrong_directives_are_told_of();
    arguments_must_fit_the_key();
    a_question_asks_for_the_arguments();
    arguments_stand_for_their_names();
    a_switch_gives_its_name_as_written();
    numbers_and_lists_are_empty();
    defaults_stand_for_what_was_not_given();
    the_default_text_has_its_own_brackets();
    brackets_may_nest_without_end();
    a_script_too_large_for_memory_is_told_of();
    a_double_dollar_is_the_number_of_the_cli();
    an_open_bracket_runs_to_the_end_of_the_line();
    the_brackets_can_change();
    return check::finish("test_script_keys");
}
