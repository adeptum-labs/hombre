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

#include "../nothrow_array.hpp"
#include "../types.hpp"

namespace hombre {

// What a script runs on: run_line runs one expanded command line and returns
// its return code; exists tells whether a file or directory is there;
// get_var reads a local, then a global variable; capture runs a command
// line and returns its output; break_requested is true once Ctrl+D asks
// the script to stop; fail_level is the CLI's FailAt; get_alias reads what an
// alias stands for; ended is true once EndCLI or EndShell has ended the shell
// the script runs in.
//
// next_script is asked after each line: true, with the script moved to text,
// when the line was an Execute whose script is to run now. A host that has it
// has the next two as well. returned tells that this script is over: line
// is the line that asked for it and rc what it returned. no_memory tells that
// there is no memory to run the script and returns the line's return code;
// returned follows it.
//
// quit_inside is asked after each line and each capture: true, once and with rc
// what that script returned, when a script run there by a runner of its own was
// stopped by QUIT or Ctrl+D. The scripts that wait for it end as well.
struct ScriptHost {
    u32 (*run_line)(void* ctx, const char* line);
    bool (*exists)(void* ctx, const char* path);
    bool (*get_var)(void* ctx, const char* name, char* out, u32 size);
    bool (*capture)(void* ctx, const char* line, char* out, u32 size);
    bool (*break_requested)(void* ctx);
    u32 (*fail_level)(void* ctx);
    void (*message)(void* ctx, const char* text);
    void* ctx;
    bool (*get_alias)(void* ctx, const char* name, char* out, u32 size) = nullptr;
    bool (*ended)(void* ctx) = nullptr;
    bool (*next_script)(void* ctx, NothrowArray<char>& text) = nullptr;
    void (*returned)(void* ctx, const char* line, u32 rc) = nullptr;
    u32 (*no_memory)(void* ctx) = nullptr;
    bool (*quit_inside)(void* ctx, u32& rc) = nullptr;
};

// Writes line into out without its comment and with an alias it begins with
// replaced, once: the alias's text, then a blank and the arguments, which go
// in place of the first [] when the text has one. A first word in quotes is
// no alias. False when out is too small.
bool expand_alias(const ScriptHost& host, const char* line, char* out, u32 size);

// Expands a command line into out: `command` becomes the command's output,
// its newlines turned into spaces, and $name or ${name} the variable's
// value; an unset variable stays as written, and $$ becomes nothing. False
// when out is too small.
bool expand_line(const ScriptHost& host, const char* line, char* out, u32 size);

// Runs an AmigaDOS script: one command per line, ';' starting a comment,
// with IF [NOT] EXISTS | WARN | ERROR | FAIL | a EQ|GT|GE b [VAL], ELSE and
// ENDIF, SKIP label [BACK] and LAB label, QUIT [rc]. The script stops when
// a command returns at least the fail level, at QUIT, on Ctrl+D, or once the
// shell has ended. A script that a line asks for runs before the next line,
// and what it returned counts as that line's return code. QUIT and Ctrl+D end
// every script that waits as well, with the same return code. Scripts wait for
// each other on the heap, so only memory limits how many; one with nothing
// left to run does not wait.
class ScriptRunner {
public:
    static constexpr u32 kMaxLine = 512;
    static constexpr u32 kMaxDepth = 16;

    explicit ScriptRunner(const ScriptHost& host) : host_(host) {}

    // Runs length bytes of text, which must stay until it returns; returns the
    // return code of the last command, or QUIT's.
    u32 run(const char* text, u32 length);

    // Why the script stopped early, if it did.
    enum class Stop : u8 { None, Failed, Quit, Break, Ended };
    Stop stopped() const { return stop_; }

private:
    // A script that runs or waits for the one it asked for.
    struct Frame;

    // Runs what is left of the script. Returns the script a line asked for,
    // not yet linked to its parent, or null when this script is over.
    Frame* run_lines(Frame& f);
    // A frame for the script a line asked for; null without memory for it.
    static Frame* make_frame(NothrowArray<char>& script, const char* line);
    static void free_frame(Frame* frame);
    // Whether no line that is left of the script can do anything.
    bool nothing_left(const Frame& frame) const;
    // True, with the script stopped, when the line that ran last stops it.
    bool line_stops();

    // True, with the script stopped, once its shell has ended or a script
    // inside the line that ran last has quit.
    bool ended_inside();
    bool condition(const char* args) const;
    bool skip_to(const char* text, u32 length, u32& at, const char* label, bool back);

    ScriptHost host_;
    Stop stop_ = Stop::None;
    u32 rc_ = 0;
};

}
