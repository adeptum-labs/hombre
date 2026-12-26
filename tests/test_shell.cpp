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
#include "libs/dos/command_failure.hpp"
#include "shell/shell.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace hombre;

namespace {

struct Recorder {
    std::vector<std::string> calls;
    std::vector<std::string> paths;
    std::vector<std::string> args;
    std::vector<std::string> messages;
    std::string accept_builtin;
    bool run_result = true;
};

void host_echo(void* ctx, u8 ch) {
    Recorder& r = *static_cast<Recorder*>(ctx);
    r.calls.push_back(std::string("echo:") + static_cast<char>(ch));
}

void host_erase(void* ctx) { static_cast<Recorder*>(ctx)->calls.push_back("erase"); }

void host_end_line(void* ctx) { static_cast<Recorder*>(ctx)->calls.push_back("end_line"); }

bool host_run(void* ctx, const char* path, const char* args) {
    Recorder& r = *static_cast<Recorder*>(ctx);
    r.paths.push_back(path);
    r.args.push_back(args);
    r.calls.push_back(std::string("run:") + path + "|" + args);
    return r.run_result;
}

void host_message(void* ctx, const char* text) {
    Recorder& r = *static_cast<Recorder*>(ctx);
    r.messages.push_back(text);
    r.calls.push_back(std::string("message:") + text);
}

void host_prompt(void* ctx) { static_cast<Recorder*>(ctx)->calls.push_back("prompt"); }

void host_log_line(void* ctx, const char* text) {
    static_cast<Recorder*>(ctx)->calls.push_back(std::string("log:") + text);
}

bool host_builtin(void* ctx, const char* word, const char* args) {
    Recorder& r = *static_cast<Recorder*>(ctx);
    r.calls.push_back(std::string("builtin:") + word + "|" + args);
    return !r.accept_builtin.empty() && word == r.accept_builtin;
}

void host_cursor_back(void* ctx, u32 back) {
    static_cast<Recorder*>(ctx)->calls.push_back("back:" + std::to_string(back));
}

void host_scroll_to_bottom(void* ctx) {
    static_cast<Recorder*>(ctx)->calls.push_back("scroll_to_bottom");
}

ShellHost make_host(Recorder& recorder) {
    ShellHost host{};
    host.echo = host_echo;
    host.erase = host_erase;
    host.end_line = host_end_line;
    host.run = host_run;
    host.message = host_message;
    host.prompt = host_prompt;
    host.log_line = host_log_line;
    host.ctx = &recorder;
    host.cursor_back = host_cursor_back;
    return host;
}

void type_text(Shell& shell, const char* text) {
    for (const char* p = text; *p != '\0'; ++p) {
        shell.key(static_cast<u8>(*p));
    }
}

std::string echoed(const Recorder& r) {
    std::string out;
    for (const std::string& call : r.calls) {
        if (call.rfind("echo:", 0) == 0) {
            out.push_back(call[5]);
        }
    }
    return out;
}

std::vector<std::string> calls_with(const Recorder& r, const char* prefix) {
    std::vector<std::string> out;
    for (const std::string& call : r.calls) {
        if (call.rfind(prefix, 0) == 0) {
            out.push_back(call);
        }
    }
    return out;
}

void typing_echoes_each_character() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.key('a');
    shell.key('b');
    shell.key('c');
    CHECK_EQ(r.calls.size(), 3u);
    CHECK(r.calls[0] == "echo:a");
    CHECK(r.calls[1] == "echo:b");
    CHECK(r.calls[2] == "echo:c");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "C:abc");
    CHECK(r.args[0].empty());
}

void backspace_erases_and_empty_backspace_does_nothing() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.key('\b');
    CHECK(r.calls.empty());
    shell.key('a');
    shell.key('b');
    shell.key('\b');
    CHECK_EQ(r.calls.size(), 3u);
    CHECK(r.calls[2] == "erase");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "C:a");
}

void tab_pads_to_the_next_stop_of_8() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.key('\t');
    CHECK(echoed(r) == std::string(8, ' '));
    shell.key('a');
    shell.key('\t');
    CHECK(echoed(r) == std::string(8, ' ') + "a" + std::string(7, ' '));
}

void enter_runs_c_dir_command_with_arguments() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "version  full ");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "C:version");
    CHECK(r.args[0] == "full");
    const std::vector<std::string> logs = calls_with(r, "log:");
    CHECK_EQ(logs.size(), 1u);
    CHECK(logs[0] == "log:shell: line: version  full ");
    CHECK(r.calls.back() == "prompt");
}

void command_with_colon_or_slash_is_used_as_given() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "sys:c/version");
    shell.key('\n');
    type_text(shell, "ram:x");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 2u);
    CHECK(r.paths[0] == "sys:c/version");
    CHECK(r.args[0].empty());
    CHECK(r.paths[1] == "ram:x");
    CHECK(r.args[1].empty());
}

void empty_and_blank_lines_only_prompt() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.key('\n');
    CHECK_EQ(r.calls.size(), 3u);
    CHECK(r.calls[0] == "end_line");
    CHECK(r.calls[1] == "log:shell: line: ");
    CHECK(r.calls[2] == "prompt");
    type_text(shell, "   ");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 0u);
    CHECK_EQ(r.messages.size(), 0u);
    CHECK(r.calls.back() == "prompt");
    CHECK(r.calls[r.calls.size() - 2] == "log:shell: line: " + std::string(3, ' '));
}

void a_line_that_ran_is_said_to_be_over() {
    Recorder r;
    ShellHost host = make_host(r);
    host.done = [](void* ctx) { static_cast<Recorder*>(ctx)->calls.push_back("done"); };
    run_command_line(host, "  ");
    CHECK(calls_with(r, "done").empty());
    run_command_line(host, "list");
    CHECK_EQ(calls_with(r, "done").size(), 1u);
    r.run_result = false;
    run_command_line(host, "nosuch");
    CHECK_EQ(calls_with(r, "done").size(), 2u);
    CHECK(r.calls.back() == "done");
}

void failures_are_told_as_amigaos_does() {
    CHECK(std::string(FailureText::cannot_run("nosuch a", false).text()) ==
          "nosuch: Unknown command");
    CHECK(std::string(FailureText::cannot_run("f", true).text()) == "f: file is not executable");
    CHECK(std::string(FailureText::failed(" list nosuch", 20).text()) ==
          "list failed returncode 20");
    CHECK(std::string(FailureText::failed("\"My Tool\" a", 4294967295u).text()) ==
          "My Tool failed returncode 4294967295");
    FailureText cut = FailureText::failed(std::string(2000, 'x').c_str(), 10);
    CHECK(std::string(cut.end_line().text()) ==
          std::string(512, 'x') + " failed returncode 10\n");
    CHECK_EQ(cut.length(), 534u);
}

void unknown_command_message_and_log_line() {
    Recorder r;
    r.run_result = false;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "bogus 1");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "C:bogus");
    CHECK(r.args[0] == "1");
    CHECK_EQ(r.messages.size(), 1u);
    CHECK(r.messages[0] == "bogus: Unknown command");
    const std::vector<std::string> logs = calls_with(r, "log:");
    CHECK_EQ(logs.size(), 2u);
    CHECK(logs[0] == "log:shell: line: bogus 1");
    CHECK(logs[1] == "log:shell: unknown command bogus");
    CHECK(r.calls.back() == "prompt");
}

// A directory typed as a command is entered where no command has its name.
bool enter_work(void* ctx, const char* name) {
    static_cast<Recorder*>(ctx)->calls.push_back(std::string("enter:") + name);
    return std::string(name) == "My Work:";
}

void a_directory_alone_is_entered() {
    Recorder r;
    r.run_result = false;
    ShellHost host = make_host(r);
    host.enter_dir = enter_work;
    run_command_line(host, "\"My Work:\"");
    CHECK(r.messages.empty());
    CHECK_EQ(calls_with(r, "enter:").size(), 1u);
    // With arguments it is a command, and an unknown one is still said to be.
    run_command_line(host, "\"My Work:\" 1");
    CHECK_EQ(calls_with(r, "enter:").size(), 1u);
    CHECK_EQ(r.messages.size(), 1u);
    run_command_line(host, "Other:");
    CHECK_EQ(calls_with(r, "enter:").size(), 2u);
    CHECK_EQ(r.messages.size(), 2u);
    CHECK(r.messages[1] == "Other:: Unknown command");
    // A command that runs is not looked for as a directory.
    r.run_result = true;
    run_command_line(host, "My");
    CHECK_EQ(calls_with(r, "enter:").size(), 2u);
}

void a_quoted_command_may_have_blanks() {
    Recorder r;
    run_command_line(make_host(r), " \"Work:My Tool\" a \"b c\"");
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "Work:My Tool");
    CHECK(r.args[0] == "a \"b c\"");
    run_command_line(make_host(r), "\"Work:Open");
    CHECK(r.paths[1] == "Work:Open");
    CHECK(r.args[1].empty());
}

void line_log_escapes_latin1() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.key(static_cast<u8>(0xe5));
    shell.key(static_cast<u8>(0xe4));
    shell.key(static_cast<u8>(0xf6));
    shell.key('\n');
    const std::vector<std::string> logs = calls_with(r, "log:");
    CHECK_EQ(logs.size(), 1u);
    CHECK(logs[0] == "log:shell: line: \\xe5\\xe4\\xf6");
}

void line_is_limited_to_512_bytes() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    for (u32 i = 0; i < Shell::kMaxLine + 40; ++i) {
        shell.key('x');
    }
    CHECK_EQ(echoed(r).size(), static_cast<usize>(Shell::kMaxLine));
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 1u);
    CHECK_EQ(r.paths[0].size(), static_cast<usize>(Shell::kMaxLine) + 2);
    CHECK(r.args[0].empty());
}

void second_command_after_unknown_one_works() {
    Recorder r;
    r.run_result = false;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "nope");
    shell.key('\n');
    r.run_result = true;
    type_text(shell, "version");
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 2u);
    CHECK(r.paths[1] == "C:version");
    CHECK_EQ(r.messages.size(), 1u);
    CHECK(r.calls.back() == "prompt");
}

void control_bytes_are_ignored() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    const u8 ignored[] = {0x01, 0x07, 0x0d, 0x1b, 0x7f, 0x80, 0x9f};
    for (u8 c : ignored) {
        shell.key(c);
    }
    CHECK(r.calls.empty());
}

void host_redirect(void* ctx, const char* input, const char* output, bool append) {
    std::string call = "redirect:";
    call += input != nullptr ? input : "-";
    call += append ? ">>" : ">";
    call += output != nullptr ? output : "-";
    static_cast<Recorder*>(ctx)->calls.push_back(call);
}

bool host_expand(void*, const char* line, char* out, u32 size) {
    std::string text = line;
    const auto at = text.find("$x");
    if (at != std::string::npos) {
        text.replace(at, 2, "42");
    }
    std::snprintf(out, size, "%s", text.c_str());
    return true;
}

void redirections_are_taken_out_of_the_line() {
    Recorder r;
    ShellHost host = make_host(r);
    host.redirect = host_redirect;
    run_command_line(host, "Version >NIL: full");
    run_command_line(host, "echo \"a > b\" >> RAM:log");
    run_command_line(host, "sort <RAM:in > \"RAM:my out\"");
    run_command_line(host, "list x>y");
    CHECK(calls_with(r, "redirect:") ==
          (std::vector<std::string>{"redirect:->NIL:", "redirect:->-",
                                    "redirect:->>RAM:log", "redirect:->-",
                                    "redirect:RAM:in>RAM:my out", "redirect:->-",
                                    "redirect:->-", "redirect:->-"}));
    CHECK(r.paths == (std::vector<std::string>{"C:Version", "C:echo", "C:sort", "C:list"}));
    CHECK(r.args == (std::vector<std::string>{"full", "\"a > b\"", "", "x>y"}));
}

void lines_are_expanded_before_they_run() {
    Recorder r;
    ShellHost host = make_host(r);
    host.expand = host_expand;
    run_command_line(host, "echo $x");
    CHECK(r.args == (std::vector<std::string>{"42"}));
}

void builtin_is_tried_first() {
    Recorder r;
    r.accept_builtin = "cd";
    ShellHost host = make_host(r);
    host.builtin = host_builtin;
    Shell shell;
    shell.init(host);

    type_text(shell, "cd c");
    shell.key('\n');
    CHECK(r.paths.empty());
    CHECK(r.messages.empty());
    CHECK_EQ(calls_with(r, "builtin:").size(), 1u);
    CHECK(calls_with(r, "builtin:")[0] == "builtin:cd|c");
    CHECK(r.calls.back() == "prompt");

    type_text(shell, "version 1");
    shell.key('\n');
    CHECK_EQ(calls_with(r, "builtin:").size(), 2u);
    CHECK(calls_with(r, "builtin:")[1] == "builtin:version|1");
    CHECK_EQ(r.paths.size(), 1u);
    CHECK(r.paths[0] == "C:version");
    CHECK(r.args[0] == "1");
    CHECK(r.calls.back() == "prompt");
}

void backspace_on_empty_line_returns_to_bottom() {
    Recorder r;
    ShellHost host = make_host(r);
    host.scroll_to_bottom = host_scroll_to_bottom;
    Shell shell;
    shell.init(host);

    shell.key('\b');
    CHECK_EQ(r.calls.size(), 1u);
    CHECK(r.calls[0] == "scroll_to_bottom");
}

void key_on_full_line_returns_to_bottom() {
    Recorder r;
    ShellHost host = make_host(r);
    host.scroll_to_bottom = host_scroll_to_bottom;
    Shell shell;
    shell.init(host);

    for (u32 i = 0; i < Shell::kMaxLine; ++i) {
        shell.key('x');
    }
    r.calls.clear();

    shell.key('y');
    CHECK_EQ(r.calls.size(), 1u);
    CHECK(r.calls[0] == "scroll_to_bottom");

    shell.key('\t');
    CHECK_EQ(r.calls.size(), 2u);
    CHECK(r.calls[1] == "scroll_to_bottom");

    shell.key(0x01);
    CHECK_EQ(r.calls.size(), 2u);

    shell.key('\n');
    CHECK(r.calls.size() >= 4u);
    CHECK(r.calls[2] == "scroll_to_bottom");
    CHECK(r.calls[3] == "end_line");
}

}

void up_recalls_earlier_lines() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dir\nlist c\n");
    shell.history_up();
    shell.history_up();
    shell.history_up();
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 3u);
    CHECK(r.paths[2] == "C:dir");

    r.calls.clear();
    shell.history_up();
    CHECK(echoed(r) == "dir");
    shell.history_up();
    CHECK_EQ(calls_with(r, "erase").size(), 3u);
    CHECK(echoed(r) == "dirlist c");
    shell.key('\n');
    CHECK(r.paths[3] == "C:list");
    CHECK(r.args[3] == "c");
}

void down_returns_to_the_typed_line() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dir\nty");
    shell.history_up();
    shell.history_down();
    shell.history_down();
    type_text(shell, "pe x\n");
    CHECK_EQ(r.paths.size(), 2u);
    CHECK(r.paths[1] == "C:type");
    CHECK(r.args[1] == "x");
}

void history_skips_blank_and_repeated_lines() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dir\ndir\n  \n");
    shell.history_up();
    shell.history_up();
    shell.key('\n');
    CHECK_EQ(r.paths.size(), 3u);
    CHECK(r.paths[2] == "C:dir");
}

void history_keeps_the_newest_lines() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    for (u32 i = 0; i < Shell::kHistory + 4; ++i) {
        const std::string line = "c" + std::to_string(i) + "\n";
        type_text(shell, line.c_str());
    }
    for (u32 i = 0; i < Shell::kHistory + 4; ++i) {
        shell.history_up();
    }
    shell.key('\n');
    CHECK(r.paths.back() == "C:c4");
}

void history_does_nothing_when_empty() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    shell.history_up();
    shell.history_down();
    CHECK(r.calls.empty());
}

void left_then_typing_inserts() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dr");
    shell.cursor_left();
    CHECK(r.calls.back() == "back:1");
    shell.key('i');
    shell.key('\n');
    CHECK(r.paths.back() == "C:dir");
}

void backspace_in_the_middle_removes_the_byte_before_the_cursor() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dirx");
    shell.cursor_left();
    shell.key('\b');
    type_text(shell, "r");
    shell.key('\n');
    CHECK(r.paths.back() == "C:dirx");
}

void cursor_stops_at_both_ends() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "ab");
    for (u32 i = 0; i < 5; ++i) {
        shell.cursor_left();
    }
    shell.key('x');
    for (u32 i = 0; i < 5; ++i) {
        shell.cursor_right();
    }
    shell.key('y');
    shell.key('\n');
    CHECK(r.paths.back() == "C:xaby");
    r.calls.clear();
    shell.key('\b');
    shell.cursor_left();
    CHECK(r.calls.empty() || r.calls.back() != "erase");
}

void recalled_line_is_edited_at_its_end() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "dir\n");
    shell.history_up();
    shell.cursor_left();
    shell.key('x');
    shell.key('\n');
    CHECK(r.paths.back() == "C:dixr");
}

void enter_in_the_middle_moves_the_cursor_to_the_end_first() {
    Recorder r;
    Shell shell;
    shell.init(make_host(r));
    type_text(shell, "ab");
    shell.cursor_left();
    r.calls.clear();
    shell.key('\n');
    CHECK(r.calls.size() >= 2u);
    CHECK(r.calls[0] == "scroll_to_bottom" || r.calls[0] == "back:0");
    bool back_before_end = false;
    for (const std::string& call : r.calls) {
        if (call == "back:0") {
            back_before_end = true;
        }
        if (call == "end_line") {
            break;
        }
    }
    CHECK(back_before_end);
}

int main() {
left_then_typing_inserts();
backspace_in_the_middle_removes_the_byte_before_the_cursor();
cursor_stops_at_both_ends();
recalled_line_is_edited_at_its_end();
enter_in_the_middle_moves_the_cursor_to_the_end_first();
up_recalls_earlier_lines();
down_returns_to_the_typed_line();
history_skips_blank_and_repeated_lines();
history_keeps_the_newest_lines();
history_does_nothing_when_empty();
    typing_echoes_each_character();
    backspace_erases_and_empty_backspace_does_nothing();
    tab_pads_to_the_next_stop_of_8();
    enter_runs_c_dir_command_with_arguments();
    command_with_colon_or_slash_is_used_as_given();
    empty_and_blank_lines_only_prompt();
    a_line_that_ran_is_said_to_be_over();
    failures_are_told_as_amigaos_does();
    unknown_command_message_and_log_line();
    a_directory_alone_is_entered();
    a_quoted_command_may_have_blanks();
    line_log_escapes_latin1();
    line_is_limited_to_512_bytes();
    second_command_after_unknown_one_works();
    control_bytes_are_ignored();
    builtin_is_tried_first();
    redirections_are_taken_out_of_the_line();
    lines_are_expanded_before_they_run();
    backspace_on_empty_line_returns_to_bottom();
    key_on_full_line_returns_to_bottom();
    return check::finish("test_shell");
}
