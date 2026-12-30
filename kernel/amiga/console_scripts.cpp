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

#include "console_scripts.hpp"

#include "input.hpp"
#include "machine.hpp"
#include "tasks.hpp"

#include "../kheap.hpp"

#include "../../common/libs/dos/command_failure.hpp"
#include "../../common/shell/script_keys.hpp"
#include "../../common/shell/shell_words.hpp"

#include <utility>

namespace hombre::amiga {

namespace {

// The task stack a script runner needs left, for itself and the commands it
// runs. Only an Execute in backquotes or with < or > starts one inside another.
constexpr u64 kScriptStackBytes = 28 * 1024;

// Kernel memory Execute leaves free: with less it runs no script, so scripts
// that run each other without end leave the system usable.
constexpr u64 kScriptReserveBytes = 1ull << 20;

Console& script_console(void* ctx) { return *static_cast<Console*>(ctx); }

// The script expanded the line's alias, variables and backquotes already.
u32 script_run_line(void* ctx, const char* line) {
    Console& c = script_console(ctx);
    ShellHost host = c.host;
    host.expand = nullptr;
    c.script_line = true;
    const u32 rc = run_unattended(c, host, line);
    c.script_line = false;
    return rc;
}

bool script_next(void* ctx, NothrowArray<char>& text) {
    Console& c = script_console(ctx);
    if (!c.script_queued) {
        return false;
    }
    c.script_queued = false;
    text = std::move(c.queued_script);
    return true;
}

bool script_exists(void*, const char* path) {
    return dos.examine(path).kind != Dos::TargetKind::Missing;
}

bool script_get_var(void*, const char* name, char* out, u32 size) {
    return dos.get_var(name, out, size) >= 0;
}

// Looking for an alias must not change what Why tells of the last command.
bool script_get_alias(void*, const char* name, char* out, u32 size) {
    const Dos::SavedError saved = dos.save_error();
    const bool found = dos.get_var(name, out, size, ndk::LV_ALIAS | ndk::GVF_LOCAL_ONLY) >= 0;
    dos.restore_error(saved);
    return found;
}

// Runs line with its output going to a file in T:, then reads it back.
bool script_capture(void* ctx, const char* line, char* out, u32 size) {
    Console& c = script_console(ctx);
    // After a QUIT in a backquoted script the rest of the line does not run.
    if (c.quit_inside) {
        return false;
    }
    constexpr char kCapture[] = "T:Hombre-Backquote";
    const u32 fh = dos.open_redirection(kCapture, true, false);
    if (fh == 0 || size == 0) {
        return false;
    }
    const u32 outer = c.capture_handle;
    c.capture_handle = fh;
    run_command_line(c.host, line);
    c.capture_handle = outer;
    dos.close_redirection(fh);
    u32 got = 0;
    u32 error = 0;
    const bool ok = dos.read_file(kCapture, reinterpret_cast<u8*>(out), size - 1, got, error);
    out[ok ? got : 0] = '\0';
    dos.delete_file(kCapture, error);
    return ok;
}

// Ctrl+D, an End of one of its commands from the system monitor, or the
// close gadget of the shell's window stops a script before its next line.
bool script_break(void* ctx) {
    Console& c = script_console(ctx);
    poll_keys();
    const bool stop = c.break_script || c.stop_script || shell_closing(c);
    c.break_script = false;
    return stop;
}

u32 script_fail_level(void* ctx) { return dos.fail_level(script_console(ctx).process); }

void script_message(void* ctx, const char* text) {
    shell_print(&script_console(ctx).typed, text);
}

// EndCLI and EndShell end the shell: nothing more of its scripts runs.
bool script_ended(void* ctx) { return script_console(ctx).commands.ended(); }

// Whether QUIT or Ctrl+D stopped a script inside the line that ran last.
bool script_quit_inside(void* ctx, u32& rc) {
    Console& c = script_console(ctx);
    if (!c.quit_inside) {
        return false;
    }
    c.quit_inside = false;
    rc = c.quit_code;
    return true;
}

void tell_fault(Console& c, u32 error) {
    char why[80];
    if (dos.fault(error, why, sizeof why) != 0) {
        shell_print(&c.typed, why);
        shell_print(&c.typed, "\n");
    }
}

u32 tell_cannot_open(Console& c, const char* name, u32 error) {
    shell_print(&c.typed, "EXECUTE: Can't open ");
    shell_print(&c.typed, name);
    shell_print(&c.typed, "\n");
    tell_fault(c, error);
    dos.set_last_error(error);
    return 10;
}

u32 tell_no_memory(Console& c) {
    shell_print(&c.typed, "EXECUTE: Can't run the script\n");
    tell_fault(c, ndk::ERROR_NO_FREE_STORE);
    dos.set_last_error(ndk::ERROR_NO_FREE_STORE);
    return 20;
}

u32 script_no_memory(void* ctx) { return tell_no_memory(script_console(ctx)); }

// Says so when the line failed, unless that is told already. Returns its
// return code.
u32 finish_line(Console& c, const char* line) {
    const u32 rc = dos.last_return_code(c.process);
    if (rc != 0 && rc >= dos.fail_level(c.process) && !c.failure_told) {
        if (c.mid_line) {
            shell_print(&c.typed, "\n");
        }
        shell_print(&c.typed, FailureText::failed(line, rc).end_line().text());
        c.failure_told = true;
    }
    return rc;
}

// Ends the Execute line of a queued script as run_command_line ends others.
void script_returned(void* ctx, const char* line, u32 rc) {
    Console& c = script_console(ctx);
    dos.set_return_code(rc);
    log_builtin(c, "Execute");
    c.commands.keep_result();
    (void)finish_line(c, line);
}

}

u32 run_unattended(Console& c, const ShellHost& host, const char* line) {
    c.failure_told = false;
    run_command_line(host, line);
    return c.script_queued ? 0 : finish_line(c, line);
}

ScriptHost script_host(Console& c) {
    return ScriptHost{&script_run_line, &script_exists,      &script_get_var,
                      &script_capture,  &script_break,       &script_fail_level,
                      &script_message,  &c,                  &script_get_alias,
                      &script_ended,    &script_next,        &script_returned,
                      &script_no_memory, &script_quit_inside};
}

bool read_script(const char* name, NothrowArray<char>& text, u32& error) {
    for (u32 room = 16 * 1024; text.resize(room, '\0'); room *= 2) {
        u32 got = 0;
        if (dos.read_file(name, reinterpret_cast<u8*>(text.begin()), room, got, error)) {
            return text.resize(got, '\0');
        }
        if (error != ndk::ERROR_OBJECT_TOO_LARGE) {
            return false;
        }
    }
    error = ndk::ERROR_NO_FREE_STORE;
    return false;
}

u32 run_script_text(Console& c, const NothrowArray<char>& text, bool early_break) {
    if (host_stack_left(nullptr) < kScriptStackBytes) {
        shell_print(&c.typed, "Execute: scripts nested too deep\n");
        return 20;
    }
    if (c.script_depth == 0) {
        if (!early_break) {
            poll_keys();
            c.break_script = false;
        }
        c.stop_script = false;
    }
    ++c.script_depth;
    ScriptRunner runner(script_host(c));
    const u32 rc = runner.run(text.begin(), text.size());
    --c.script_depth;
    const ScriptRunner::Stop stop = runner.stopped();
    c.quit_inside = c.script_depth != 0 && (stop == ScriptRunner::Stop::Quit ||
                                            stop == ScriptRunner::Stop::Break);
    c.quit_code = rc;
    if (c.script_depth == 0) {
        c.break_script = false;
        c.stop_script = false;
    }
    return rc;
}

u32 run_script_file(Console& c, const char* name, bool early_break) {
    NothrowArray<char> text;
    u32 error = 0;
    if (!read_script(name, text, error)) {
        return tell_cannot_open(c, name, error);
    }
    return run_script_text(c, text, early_break);
}

u32 execute_script(Console& c, const char* args, bool queue) {
    const shell_words::CommandSplit split = shell_words::split_command(args);
    char name[Dos::kMaxPath];
    u32 n = 0;
    for (u32 at = split.begin; at < split.end && n + 1 < sizeof name; ++at) {
        name[n++] = args[at];
    }
    name[n] = '\0';
    if (n == 0) {
        return 20;
    }
    if (kheap_bytes_left() < kScriptReserveBytes) {
        return tell_no_memory(c);
    }
    NothrowArray<char> text;
    u32 error = 0;
    if (!read_script(name, text, error)) {
        return tell_cannot_open(c, name, error);
    }
    ScriptKeys keys(
        args + split.args, c.cli,
        [](void* ctx, const char* prompt, char* out, u32 size) {
            shell_print(ctx, prompt);
            return dos.read_console_line(out, size);
        },
        &c.typed);
    NothrowArray<char> script;
    if (!keys.prepare(text.begin(), text.size(), script)) {
        shell_print(&c.typed, "EXECUTE: ");
        shell_print(&c.typed, keys.message());
        shell_print(&c.typed, "\n");
        tell_fault(c, keys.fault());
        dos.set_last_error(keys.fault());
        return 10;
    }
    if (queue) {
        c.queued_script = std::move(script);
        c.script_queued = true;
        return 0;
    }
    return run_script_text(c, script, false);
}

}