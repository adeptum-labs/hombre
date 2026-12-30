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
#include "shell/shell_script.hpp"
#include "table_memory.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace hombre;

namespace {

using Lines = std::vector<std::string>;

// A host that records the lines it runs and answers from tables.
struct FakeHost {
    std::vector<std::string> lines;
    std::vector<std::string> messages;
    std::map<std::string, u32> rcs;          // return code by line
    std::set<std::string> files;
    std::map<std::string, std::string> vars;
    std::map<std::string, std::string> outputs;  // capture output by line
    std::map<std::string, std::string> aliases;
    u32 fail = 10;
    u32 break_after = 0xFFFFFFFF;  // lines run before Ctrl+D comes
    bool ended = false;            // set once a line or a capture is EndCLI
    std::map<std::string, std::string> scripts;  // text by the Execute line that asks for it
    std::string asked;                           // the Execute line whose script is next
    Lines returned;                              // "line rc" of each script that is over
    u32 refused = 0;                             // scripts there was no memory for
    std::map<std::string, u32> quits;  // QUIT's code by the line or capture that ran it apart
    bool quit_inside = false;
    u32 quit_code = 0;

    static FakeHost& of(void* ctx) { return *static_cast<FakeHost*>(ctx); }

    void note_quit(const char* line) {
        const auto it = quits.find(line);
        quit_inside = it != quits.end();
        quit_code = quit_inside ? it->second : 0;
    }

    ScriptHost host() {
        ScriptHost h{};
        h.run_line = [](void* ctx, const char* line) -> u32 {
            FakeHost& f = of(ctx);
            f.lines.push_back(line);
            f.ended = f.ended || std::strcmp(line, "EndCLI") == 0;
            f.asked = f.scripts.count(line) != 0 ? line : "";
            f.note_quit(line);
            const auto it = f.rcs.find(line);
            return it == f.rcs.end() ? 0 : it->second;
        };
        h.exists = [](void* ctx, const char* path) { return of(ctx).files.count(path) != 0; };
        h.get_var = [](void* ctx, const char* name, char* out, u32 size) {
            const auto& vars = of(ctx).vars;
            const auto it = vars.find(name);
            if (it == vars.end()) {
                return false;
            }
            std::snprintf(out, size, "%s", it->second.c_str());
            return true;
        };
        h.capture = [](void* ctx, const char* line, char* out, u32 size) {
            of(ctx).ended = of(ctx).ended || std::strcmp(line, "EndCLI") == 0;
            of(ctx).note_quit(line);
            const auto& outputs = of(ctx).outputs;
            const auto it = outputs.find(line);
            std::snprintf(out, size, "%s", it == outputs.end() ? "" : it->second.c_str());
            return it != outputs.end();
        };
        h.break_requested = [](void* ctx) { return of(ctx).lines.size() >= of(ctx).break_after; };
        h.fail_level = [](void* ctx) { return of(ctx).fail; };
        h.message = [](void* ctx, const char* text) { of(ctx).messages.push_back(text); };
        h.ctx = this;
        h.get_alias = [](void* ctx, const char* name, char* out, u32 size) {
            const auto& aliases = of(ctx).aliases;
            const auto it = aliases.find(name);
            if (it == aliases.end()) {
                return false;
            }
            std::snprintf(out, size, "%s", it->second.c_str());
            return true;
        };
        h.ended = [](void* ctx) { return of(ctx).ended; };
        h.next_script = [](void* ctx, NothrowArray<char>& text) {
            FakeHost& f = of(ctx);
            if (f.asked.empty()) {
                return false;
            }
            for (const char c : f.scripts[f.asked]) {
                if (!text.push_back(c)) {
                    return false;
                }
            }
            f.asked.clear();
            return true;
        };
        h.returned = [](void* ctx, const char* line, u32 rc) {
            of(ctx).returned.push_back(std::string(line) + " " + std::to_string(rc));
        };
        h.no_memory = [](void* ctx) -> u32 {
            ++of(ctx).refused;
            return 20;
        };
        h.quit_inside = [](void* ctx, u32& rc) {
            FakeHost& f = of(ctx);
            if (!f.quit_inside) {
                return false;
            }
            f.quit_inside = false;
            rc = f.quit_code;
            return true;
        };
        return h;
    }

    u32 run(const std::string& text, ScriptRunner::Stop* stop = nullptr) {
        ScriptRunner runner(host());
        const u32 rc = runner.run(text.c_str(), static_cast<u32>(text.size()));
        if (stop != nullptr) {
            *stop = runner.stopped();
        }
        return rc;
    }
};

void comments_and_blank_lines_are_skipped() {
    FakeHost f;
    f.run("; a comment\n\nC:Version >NIL: ; trailing\n  Echo \"a;b\"\n");
    CHECK(f.lines == (Lines{"C:Version >NIL:", "Echo \"a;b\""}));
}

void if_else_endif_picks_one_branch() {
    FakeHost f;
    f.files.insert("SYS:L");
    f.run("IF EXISTS SYS:L\n  one\nELSE\n  two\nENDIF\nIF NOT EXISTS SYS:L\n  three\n"
          "ELSE\n  four\nEndIF\n");
    CHECK(f.lines == (Lines{"one", "four"}));
}

void nested_ifs_inside_a_branch_not_taken_are_skipped_whole() {
    FakeHost f;
    f.run("IF EXISTS nothing\n IF EXISTS nothing\n  a\n ELSE\n  b\n ENDIF\n c\nELSE\n d\n"
          " IF NOT EXISTS nothing\n  e\n ENDIF\nENDIF\nf\n");
    CHECK(f.lines == (Lines{"d", "e", "f"}));
}

void eq_compares_strings_without_case() {
    FakeHost f;
    f.vars["Language"] = "English";
    f.run("IF NOT $Language EQ \"english\"\n  other\nENDIF\nIF $Language EQ english\n  same\n"
          "ENDIF\n");
    CHECK(f.lines == (Lines{"same"}));
}

void ge_with_val_compares_numbers_from_backquotes() {
    FakeHost f;
    f.outputs["C:Avail TOTAL"] = "2000000\n";
    f.run("IF \"`C:Avail TOTAL`\" GE \"1250000\" VAL\n  big\nElse\n  small\nEndIF\n"
          "IF \"900\" GE \"1250000\" VAL\n  wrong\nEndIF\nIF \"900\" GE \"1250000\"\n  text\nEndIF\n");
    CHECK(f.lines == (Lines{"big", "text"}));
}

void warn_error_and_fail_test_the_last_return_code() {
    FakeHost f;
    f.fail = 21;
    f.rcs["bad"] = 10;
    f.run("bad\nIF WARN\n w\nENDIF\nIF ERROR\n e\nENDIF\nbad\nIF FAIL\n f\nENDIF\n");
    CHECK(f.lines == (Lines{"bad", "w", "bad"}));
}

void a_return_code_at_the_fail_level_stops_the_script() {
    FakeHost f;
    f.rcs["bad"] = 10;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("one\nbad\ntwo\n", &stop), 10u);
    CHECK(stop == ScriptRunner::Stop::Failed);
    CHECK(f.lines == (Lines{"one", "bad"}));
    FakeHost g;
    g.fail = 21;
    g.rcs["bad"] = 20;
    g.run("bad\ntwo\n");
    CHECK(g.lines == (Lines{"bad", "two"}));
}

void skip_jumps_to_its_label_and_quit_ends() {
    FakeHost f;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("a\nSKIP there\nb\nLAB there\nc\nQUIT 5\nd\n", &stop), 5u);
    CHECK(stop == ScriptRunner::Stop::Quit);
    CHECK(f.lines == (Lines{"a", "c"}));
    FakeHost g;
    g.run("SKIP nowhere\nb\n", &stop);
    CHECK(stop == ScriptRunner::Stop::Failed);
    CHECK(g.lines.empty());
}

void ctrl_d_stops_the_script() {
    FakeHost f;
    f.break_after = 2;
    ScriptRunner::Stop stop{};
    f.run("a\nb\nc\nd\n", &stop);
    CHECK(stop == ScriptRunner::Stop::Break);
    CHECK(f.lines == (Lines{"a", "b"}));
    CHECK(f.messages == (Lines{"***Break\n"}));
}

void no_line_runs_once_the_shell_has_ended() {
    FakeHost f;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("a\nEndCLI\nb\n", &stop), 0u);
    CHECK(stop == ScriptRunner::Stop::Ended);
    CHECK(f.lines == (Lines{"a", "EndCLI"}));
    // The end of the shell counts before the line's return code does.
    FakeHost g;
    g.rcs["EndCLI"] = 20;
    CHECK_EQ(g.run("EndCLI\nb\n", &stop), 20u);
    CHECK(stop == ScriptRunner::Stop::Ended);
    CHECK(g.lines == (Lines{"EndCLI"}));
}

void an_end_in_backquotes_stops_its_own_line() {
    FakeHost f;
    ScriptRunner::Stop stop{};
    f.run("a\nEcho `EndCLI`\nb\n", &stop);
    CHECK(stop == ScriptRunner::Stop::Ended);
    CHECK(f.lines == (Lines{"a"}));
    FakeHost g;
    g.run("IF \"`EndCLI`\" EQ \"\"\n a\nENDIF\nb\n", &stop);
    CHECK(stop == ScriptRunner::Stop::Ended);
    CHECK(g.lines.empty());
}

void a_host_need_not_tell_of_an_end() {
    FakeHost f;
    ScriptHost h = f.host();
    h.ended = nullptr;
    ScriptRunner runner(h);
    const std::string text = "EndCLI\nb\n";
    runner.run(text.c_str(), static_cast<u32>(text.size()));
    CHECK(runner.stopped() == ScriptRunner::Stop::None);
    CHECK(f.lines == (Lines{"EndCLI", "b"}));
}

void a_script_runs_where_a_line_asks_for_it() {
    FakeHost f;
    f.scripts = {{"Execute b", "IF NOT WARN\n b1\nELSE\n b2\nENDIF\nwarns\n"}, {"Execute c", ""}};
    f.rcs["warns"] = 5;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("warns\nIF WARN\n Execute b\n IF WARN\n  a1\n ENDIF\nENDIF\nExecute c\n"
                   "IF NOT WARN\n a2\nENDIF\n", &stop), 0u);
    CHECK(stop == ScriptRunner::Stop::None);
    CHECK(f.lines == (Lines{"warns", "Execute b", "b1", "warns", "a1", "Execute c", "a2"}));
    CHECK(f.returned == (Lines{"Execute b 5", "Execute c 0"}));
}

void a_thousand_scripts_run_inside_each_other() {
    constexpr u32 kDeep = 1000;
    FakeHost f;
    for (u32 i = 0; i < kDeep; ++i) {
        f.scripts["Execute " + std::to_string(i)] =
            "Execute " + std::to_string(i + 1) + "\nback " + std::to_string(i) + "\n";
    }
    f.scripts["Execute " + std::to_string(kDeep)] = "bottom\n";
    CHECK_EQ(f.run("Execute 0\nlast\n"), 0u);
    CHECK_EQ(f.lines.size(), usize{2 * kDeep + 3});
    CHECK(f.lines[kDeep + 1] == "bottom");
    CHECK(f.lines[kDeep + 2] == "back " + std::to_string(kDeep - 1));
    CHECK(f.lines[2 * kDeep + 1] == "back 0");
    CHECK(f.lines.back() == "last");
    CHECK_EQ(f.returned.size(), usize{kDeep + 1});
}

void quit_ends_every_script_that_waits() {
    for (const u32 code : {0u, 5u, 20u}) {
        FakeHost f;
        f.scripts = {{"Execute b", "Execute c\nb\n"},
                     {"Execute c", "QUIT " + std::to_string(code) + "\nc\n"}};
        ScriptRunner::Stop stop{};
        CHECK_EQ(f.run("Execute b\na\n", &stop), code);
        CHECK(stop == ScriptRunner::Stop::Quit);
        CHECK(f.lines == (Lines{"Execute b", "Execute c"}));
        const std::string rc = std::to_string(code);
        CHECK(f.returned == (Lines{"Execute c " + rc, "Execute b " + rc}));
    }
}

void a_quit_does_not_stop_the_next_run() {
    FakeHost f;
    f.scripts = {{"Execute b", "QUIT 5\n"}, {"Execute c", "c\n"}};
    ScriptRunner runner(f.host());
    const std::string quits = "Execute b\na\n";
    CHECK_EQ(runner.run(quits.c_str(), static_cast<u32>(quits.size())), 5u);
    const std::string later = "Execute c\nd\n";
    CHECK_EQ(runner.run(later.c_str(), static_cast<u32>(later.size())), 0u);
    CHECK(runner.stopped() == ScriptRunner::Stop::None);
    CHECK(f.lines == (Lines{"Execute b", "Execute c", "c", "d"}));
}

// An Execute with < or >, or in backquotes, runs its script in a runner of its
// own.
void a_quit_in_a_runner_inside_ends_every_script() {
    const std::string lines[] = {"Execute >NIL: q\n", "Echo `Execute q`\n",
                                 "IF \"`Execute q`\" EQ \"\"\n x\nENDIF\n"};
    for (const std::string& line : lines) {
        FakeHost f;
        f.quits = {{"Execute >NIL: q", 5}, {"Execute q", 5}};
        f.scripts["Execute b"] = line + "b\n";
        ScriptRunner::Stop stop{};
        CHECK_EQ(f.run("Execute b\na\n", &stop), 5u);
        CHECK(stop == ScriptRunner::Stop::Quit);
        CHECK(f.returned == (Lines{"Execute b 5"}));
        CHECK(f.lines == (&line == &lines[0] ? Lines{"Execute b", "Execute >NIL: q"}
                                             : Lines{"Execute b"}));
    }
}

void a_host_need_not_tell_of_a_quit_inside() {
    FakeHost f;
    f.quits["Execute >NIL: q"] = 5;
    ScriptHost h = f.host();
    h.quit_inside = nullptr;
    ScriptRunner runner(h);
    const std::string text = "Execute >NIL: q\na\n";
    runner.run(text.c_str(), static_cast<u32>(text.size()));
    CHECK(f.lines == (Lines{"Execute >NIL: q", "a"}));
}

void a_failure_stops_the_scripts_that_wait() {
    FakeHost f;
    f.scripts = {{"Execute b", "Execute c\nb\n"}, {"Execute c", "bad\nc\n"}};
    f.rcs["bad"] = 10;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("Execute b\na\n", &stop), 10u);
    CHECK(stop == ScriptRunner::Stop::Failed);
    CHECK(f.lines == (Lines{"Execute b", "Execute c", "bad"}));
    CHECK(f.returned == (Lines{"Execute c 10", "Execute b 10"}));
    // Below the fail level every script goes on.
    FakeHost g;
    g.scripts = f.scripts;
    g.rcs["bad"] = 10;
    g.fail = 21;
    CHECK_EQ(g.run("Execute b\na\n", &stop), 0u);
    CHECK(g.lines == (Lines{"Execute b", "Execute c", "bad", "c", "b", "a"}));
}

void the_end_of_the_shell_stops_the_scripts_that_wait() {
    FakeHost f;
    f.scripts = {{"Execute b", "Execute c\nb\n"}, {"Execute c", "EndCLI\nc\n"}};
    ScriptRunner::Stop stop{};
    f.run("Execute b\na\n", &stop);
    CHECK(stop == ScriptRunner::Stop::Ended);
    CHECK(f.lines == (Lines{"Execute b", "Execute c", "EndCLI"}));
}

void one_break_stops_every_script_and_is_told_once() {
    FakeHost f;
    f.scripts = {{"Execute b", "Execute c\nb\n"}, {"Execute c", "c1\nc2\n"}};
    f.break_after = 3;
    ScriptHost h = f.host();
    // Asked for once, as Ctrl+D is.
    h.break_requested = [](void* ctx) {
        FakeHost& host = FakeHost::of(ctx);
        const bool stop = host.lines.size() >= host.break_after;
        if (stop) {
            host.break_after = 0xFFFFFFFF;
        }
        return stop;
    };
    ScriptRunner runner(h);
    const std::string text = "Execute b\na\n";
    runner.run(text.c_str(), static_cast<u32>(text.size()));
    CHECK(runner.stopped() == ScriptRunner::Stop::Break);
    CHECK(f.lines == (Lines{"Execute b", "Execute c", "c1"}));
    CHECK(f.messages == (Lines{"***Break\n"}));
}

// A script that ends by running itself again does so for as long as it likes.
void a_script_with_nothing_left_does_not_wait() {
    FakeHost f;
    f.scripts["Execute again"] = "IF NOT WARN\n Execute again\nENDIF ; over\n\nLAB end\n";
    f.break_after = 5000;
    ScriptRunner::Stop stop{};
    CHECK_EQ(f.run("Execute again\n", &stop), 0u);
    CHECK_EQ(f.lines.size(), usize{5000});
    CHECK(f.returned == (Lines{"Execute again 0"}));
    // What the last one returns still counts for a script that waits.
    FakeHost g;
    g.scripts = {{"Execute b", "Execute c\n"}, {"Execute c", "bad\n"}};
    g.rcs["bad"] = 10;
    CHECK_EQ(g.run("Execute b\na\n", &stop), 10u);
    CHECK(stop == ScriptRunner::Stop::Failed);
    CHECK(g.lines == (Lines{"Execute b", "Execute c", "bad"}));
    CHECK(g.returned == (Lines{"Execute c 10"}));
    // So does a QUIT, though the script that ran it no longer waits.
    FakeHost h;
    h.scripts = {{"Execute b", "Execute c\n"}, {"Execute c", "QUIT 5\n"}};
    CHECK_EQ(h.run("Execute b\na\n", &stop), 5u);
    CHECK(stop == ScriptRunner::Stop::Quit);
    CHECK(h.lines == (Lines{"Execute b", "Execute c"}));
    CHECK(h.returned == (Lines{"Execute c 5"}));
    // One that was the last line of all still ends as a QUIT.
    FakeHost k;
    k.scripts["Execute c"] = "QUIT 5\n";
    CHECK_EQ(k.run("Execute c\n", &stop), 5u);
    CHECK(stop == ScriptRunner::Stop::Quit);
}

void a_script_without_memory_for_it_fails_its_line() {
    FakeHost f;
    f.scripts["Execute b"] = "b\n";
    ScriptHost h = f.host();
    h.next_script = [](void* ctx, NothrowArray<char>&) {
        TableMemory::take = [](usize) -> void* { return nullptr; };
        return !FakeHost::of(ctx).asked.empty();
    };
    ScriptRunner runner(h);
    const std::string text = "Execute b\na\n";
    const u32 rc = runner.run(text.c_str(), static_cast<u32>(text.size()));
    TableMemory::take = &TableMemory::from_heap;
    CHECK_EQ(rc, 20u);
    CHECK(runner.stopped() == ScriptRunner::Stop::Failed);
    CHECK_EQ(f.refused, 1u);
    CHECK(f.lines == (Lines{"Execute b"}));
    CHECK(f.returned == (Lines{"Execute b 20"}));
}

void variables_and_backquotes_expand() {
    FakeHost f;
    f.vars["Workbench"] = "40.42";
    f.outputs["date"] = "today\n";
    f.run("SetEnv Workbench $Workbench\necho ${Workbench}x\necho `date` $unset $\n");
    CHECK(f.lines == (Lines{"SetEnv Workbench 40.42", "echo 40.42x", "echo today $unset $"}));
}

void an_alias_stands_for_the_first_word() {
    FakeHost f;
    f.aliases = {{"foo", "Echo z"}, {"p", "foo"}, {"q", "Echo [] - []"}, {"x", "x[]y"},
                 {"b", "[]"}, {"c", "Echo k ; note"}, {"v", "Echo $V"}, {"dir", "Echo dir"}};
    f.vars["V"] = "now";
    f.run("foo 1  2\n foo\tt\nfoo;1\nEcho foo\n\"foo\" 1\nfoox\np 1\ndir a\n");
    CHECK(f.lines == (Lines{"Echo z 1  2", "Echo z t", "Echo z", "Echo foo", "\"foo\" 1", "foox",
                            "foo 1", "Echo dir a"}));
    f.lines.clear();
    f.run("q a b\nq\nx\nx 1\nb a\nc 1\nv\n");
    CHECK(f.lines == (Lines{"Echo a b - []", "Echo  - []", "xy", "x1y", "[] a", "Echo k",
                            "Echo now"}));
}

void an_alias_goes_before_the_script_commands() {
    FakeHost f;
    f.aliases = {{"if", "Echo if"}, {"when", "IF"}, {"done", "ENDIF"}, {"end", "QUIT 3"}};
    CHECK_EQ(f.run("if WARN\nwhen WARN\n a\ndone\nb\nend\nc\n"), 3u);
    CHECK(f.lines == (Lines{"Echo if WARN", "b"}));
}

void expand_alias_takes_comments_out() {
    FakeHost f;
    f.aliases["foo"] = "Echo";
    char out[32];
    CHECK(expand_alias(f.host(), " foo \"a;b\" `c;d` ; e", out, sizeof out));
    CHECK(std::string(out) == "Echo \"a;b\" `c;d`");
    CHECK(expand_alias(f.host(), "list ; e", out, sizeof out));
    CHECK(std::string(out) == "list");
    CHECK(expand_alias(f.host(), "; e", out, sizeof out));
    CHECK(out[0] == '\0');
    CHECK(!expand_alias(f.host(), "foo a line that is longer than out", out, sizeof out));
}

void two_dollars_become_nothing() {
    FakeHost f;
    f.vars["RC"] = "5";
    f.run("echo a$$b a$$$b $$RC $$$RC|$$$$|a$$ x$ $ y\n");
    CHECK(f.lines == (Lines{"echo ab a$b RC 5||a x$ $ y"}));
}

// Execute took its directives out before: what is left are commands.
void dot_lines_run_as_commands() {
    FakeHost f;
    f.run(".KEY name\n.def x ; y\necho hi\n");
    CHECK(f.lines == (Lines{".KEY name", ".def x", "echo hi"}));
}

}

int main() {
    comments_and_blank_lines_are_skipped();
    if_else_endif_picks_one_branch();
    nested_ifs_inside_a_branch_not_taken_are_skipped_whole();
    eq_compares_strings_without_case();
    ge_with_val_compares_numbers_from_backquotes();
    warn_error_and_fail_test_the_last_return_code();
    a_return_code_at_the_fail_level_stops_the_script();
    skip_jumps_to_its_label_and_quit_ends();
    ctrl_d_stops_the_script();
    no_line_runs_once_the_shell_has_ended();
    an_end_in_backquotes_stops_its_own_line();
    a_host_need_not_tell_of_an_end();
    a_script_runs_where_a_line_asks_for_it();
    a_thousand_scripts_run_inside_each_other();
    quit_ends_every_script_that_waits();
    a_quit_does_not_stop_the_next_run();
    a_quit_in_a_runner_inside_ends_every_script();
    a_host_need_not_tell_of_a_quit_inside();
    a_failure_stops_the_scripts_that_wait();
    the_end_of_the_shell_stops_the_scripts_that_wait();
    one_break_stops_every_script_and_is_told_once();
    a_script_with_nothing_left_does_not_wait();
    a_script_without_memory_for_it_fails_its_line();
    variables_and_backquotes_expand();
    an_alias_stands_for_the_first_word();
    an_alias_goes_before_the_script_commands();
    expand_alias_takes_comments_out();
    two_dollars_become_nothing();
    dot_lines_run_as_commands();
    return check::finish("test_shell_script");
}
