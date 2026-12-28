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
    std::vector<char> out;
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
        std::vector<char> out;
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
    std::vector<char> out;
    CHECK(keys.prepare(text.data(), static_cast<u32>(text.size()), out));
    CHECK(prompt == "a/A: ");
}

}

int main() {
    a_script_without_directives_stays_as_it_is();
    directive_lines_are_taken_out();
    wrong_directives_are_told_of();
    arguments_must_fit_the_key();
    a_question_asks_for_the_arguments();
    return check::finish("test_script_keys");
}
