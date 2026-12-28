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

#include "consoles.hpp"

#include "input.hpp"
#include "machine.hpp"
#include "tasks.hpp"

#include "../apic.hpp"
#include "../clock.hpp"
#include "../devlink.hpp"
#include "../fault_test.hpp"
#include "../usb_keyboard.hpp"

#include "../../common/format.hpp"
#include "../../common/libs/dos/command_failure.hpp"
#include "../../common/libs/native.hpp"
#include "../../common/printable.hpp"
#include "../../common/serial.hpp"
#include "../../common/shell/script_keys.hpp"
#include "../../common/shell/shell_script.hpp"

#include <new>
#include <vector>

namespace hombre {

namespace amiga {

namespace {

using m68k::ExitReason;

// A task that waits for what its console brings, as its shell at the prompt
// or as a reader of its input. It lies on that task's stack while the task
// waits, linked to the others.
struct ConsoleWaiter {
    u32 slot = 0;
    u32 task = 0;
    const Console* console = nullptr;
    bool prompt = false;
    ConsoleWaiter* next = nullptr;
};

constinit ConsoleWaiter* console_waiters = nullptr;
// Counts the waiters taken off the list.
constinit u64 console_waiters_gone = 0;

void write_filtered(const char* text) {
    for (; *text != '\0'; ++text) {
        serial::write_char(printable_char(static_cast<u8>(*text)));
    }
}

// True when a Ready task wants the CPU rather than a key. With several
// processors only a task this one may take counts: another's runs only once
// this one lets the lock go, as it does when it halts.
bool other_task_ready() {
    const Scheduler& sched = exec.scheduler();
    return sched.find_ready([&](u32 id, const Scheduler::Slot& slot) {
        if (exec.multiprocessor() && !sched.may_take_now(static_cast<i32>(id))) {
            return false;
        }
        for (const Console& c : consoles) {
            if (c.open && (c.line_mode || c.input_wait) && slot.task_addr == c.process) {
                return false;  // it waits for a key
            }
        }
        return true;
    }) >= 0;
}

constinit bool made_room = false;

// Whether the boot shell is to move out of the Workbench's way.
bool wants_room(const Console& c) {
    return !made_room && c.index == 0 && workbench.desktop_open() && c.shell.is_open();
}

// The boot shell opens over the whole screen. Once the Workbench desktop
// is up, it moves to the lower part of the screen, so the volume icons and
// drawer windows are in view.
void make_room_for_workbench(Console& c) {
    if (!wants_room(c)) {
        return;
    }
    made_room = true;
    const u32 window = c.shell.window();
    native::Bus bus(machine);
    const u32 screen = intuition.window_screen(window);
    if (screen == 0) {
        return;
    }
    const i32 width = static_cast<i32>(bus.r16(screen + ndk::sc_Width));
    const i32 height = static_cast<i32>(bus.r16(screen + ndk::sc_Height));
    const i32 shell_height = height / 3;
    intuition.size_window_to(window, width - 80, shell_height);
    intuition.move_window_to(window, 0, height - shell_height);
}

// The close gadget of its window, or an End from the system monitor while
// it waits at its prompt, ends a shell as EndCLI does. A command that runs
// finishes first.
bool shell_closing(const Console& c) {
    return c.end_requested || c.shell.close_requested();
}

// Whether a task that waits on the console has something to go on with: keys,
// or no keyboard can come, and for the shell at its prompt its end or a
// move of its window.
bool console_has_news(const Console& c, bool prompt) {
    if (c.key_count > 0 || !usb_keyboard_possible()) {
        return true;
    }
    return prompt && (shell_closing(c) || (c.index != 0 && !c.shell.is_open()) ||
                      wants_room(c));
}

// The wait of a task that cannot block where it is. It gives other tasks the CPU
// while one wants it; with only shells waiting at their prompts left, one yield
// lets another shell run before this task halts, so two idle shells do not
// switch to each other forever.
void yield_for_work(const Console& c) {
    // Waiting for a key is the Wait of an Amiga program, which lets
    // input.device's task run under Forbid too: the keys come through it.
    // A task in the middle of a pass has taken its events off the queue
    // and runs for the rest of the batch, the sink included.
    if ((input_device.has_pending() || input_device.in_pass()) &&
        exec.let_run(input_device.task())) {
        return;
    }
    if (intuition.input_pending() && exec.let_run(intuition.input_task())) {
        return;
    }
    if (exec.yield_in_native() && (c.key_count > 0 || other_task_ready())) {
        return;
    }
    wait_for_interrupt();
}

// Waits, for at most us, until the console has something for the running task:
// prompt for its shell at the prompt. The task blocks as in a Wait, and so
// costs nothing until the first processor's poll signals it.
void wait_for_work(const Console& c, bool prompt, u64 us = ~u64{0}) {
    if (console_has_news(c, prompt)) {
        return;
    }
    const i32 slot = exec.scheduler().current();
    if (slot >= 0) {
        ConsoleWaiter waiter{static_cast<u32>(slot),
                             exec.scheduler().slot(static_cast<u32>(slot)).task_addr, &c, prompt,
                             console_waiters};
        console_waiters = &waiter;
        const bool waited = exec.await_signals(ndk::SIGF_SINGLE, us);
        const u64 at = reinterpret_cast<u64>(&waiter);
        unlink_console_waiters(at, at + 1);
        if (waited) {
            return;
        }
    }
    yield_for_work(c);
}

bool key_queue_pop(Console& c, u8& out) {
    if (c.key_count == 0) {
        return false;
    }
    out = c.key_queue[c.key_head];
    c.key_head = (c.key_head + 1) % key_queue_cap;
    --c.key_count;
    return true;
}

// The DevLink task's process, 0 until it runs.
constinit u32 link_process = 0;

constexpr bool is_console_printable(u8 c) {
    return (c >= 0x20 && c <= 0x7e) || c >= 0xa0;
}

u32 console_read(void* ctx, u8* buf, u32 size) {
    Console& c = *static_cast<Console*>(ctx);
    if (buf == nullptr || size == 0) {
        return 0;
    }
    need_window(c);
    c.shell.begin_input();
    u32 len = 0;
    for (;;) {
        // The system monitor ended the program that reads: the line ends.
        if (jit.stop_requested()) {
            if (len > 0) {
                c.shell.end_line();
            }
            return 0;
        }
        u8 ch = 0;
        if (!key_queue_pop(c, ch)) {
            if (!usb_keyboard_possible()) {
                if (len > 0) {
                    c.shell.end_line();
                }
                return 0;
            }
            task_host_poll(nullptr);
            c.input_wait = true;
            wait_for_work(c, false);
            c.input_wait = false;
            continue;
        }
        if (ch == ctrl_backslash) {
            c.shell.end_line();
            return 0;
        }
        if (ch == '\n') {
            c.shell.end_line();
            buf[len++] = '\n';
            return len;
        }
        if (ch == '\b') {
            c.shell.scroll_to_bottom();
            if (len > 0) {
                --len;
                c.shell.erase_last();
            }
            continue;
        }
        if (is_console_printable(ch)) {
            c.shell.scroll_to_bottom();
            if (len + 1 < size && len < Shell::kMaxLine) {
                buf[len++] = ch;
                c.shell.echo(ch);
            }
        }
    }
}

bool console_ready(void* ctx, u32 timeout_us) {
    Console& c = *static_cast<Console*>(ctx);
    if (c.key_count > 0) {
        return true;
    }
    if (!usb_keyboard_possible()) {
        return false;
    }
    poll_mouse();
    poll_keys();
    if (c.key_count > 0) {
        return true;
    }
    if (timeout_us == 0 || clock_us() == 0) {
        return false;
    }
    const u64 until = clock_us() + timeout_us;
    for (u64 now = clock_us(); now < until; now = clock_us()) {
        task_host_poll(nullptr);
        if (c.key_count > 0) {
            return true;
        }
        if (jit.stop_requested()) {
            return false;
        }
        if (!usb_keyboard_possible()) {
            return false;
        }
        c.input_wait = true;
        wait_for_work(c, false, until - now);
        c.input_wait = false;
    }
    return false;
}

// The dev link's console: what its programs write goes to the PC, and their
// input is empty.
void link_write(void*, const u8* data, u32 bytes) { devlink_output(data, bytes); }

u32 link_read(void*, u8*, u32) { return 0; }

bool link_ready(void*, u32) { return false; }

// A Ctrl+C pressed at a prompt belongs to no command.
void clear_ctrl_c(u32 process) {
    u32 recvd = 0;
    if (process != 0 && machine.mem.read32(process + ndk::TC_SIGRECVD, recvd)) {
        machine.mem.write32(process + ndk::TC_SIGRECVD, recvd & ~sigbreakf_ctrl_c);
    }
}

// A program that the processor stopped is reported in the shell it ran
// from as well as on serial, as AmigaOS reports a software failure: the
// boot shell gets its window back first if the program closed it.
void tell_of_failure(Console& c, const char* path, const char* what) {
    if (c.index == 0) {
        (void)reopen_boot_shell(c);
    }
    need_window(c);
    if (!c.shell.is_open()) {
        return;
    }
    char line[160];
    usize length = 0;
    auto add = [&](const char* text) {
        for (; *text != '\0' && length + 1 < sizeof line; ++text) {
            line[length++] = printable_char(static_cast<u8>(*text));
        }
        line[length] = '\0';
    };
    add(path);
    add(": the program failed: ");
    add(what);
    c.shell.print_line(line);
}

// Runs the command in process, from that process's own task, and reports
// on serial how it went; out says so too. A shell's console notes that a
// command runs, and that the system monitor stopped it.
void execute_in(u32 process, const char* path, const char* args, u32 input, u32 output,
                DevLinkRunResult& out, Console* console = nullptr) {
    out.loaded = true;
    out.stopped = false;
    out.rc = 0;
    out.text[0] = '\0';
    serial::write("m68k: running ");
    write_filtered(path);
    serial::write("\n");

    machine.cpu.exit = ExitReason::None;
    u32 result = 0;
    clear_ctrl_c(process);
    if (console != nullptr) {
        console->command_running = true;
    }
    const bool ok =
        dos.run_command_in(process, path, args, result, block_budget, input, output);
    if (console != nullptr) {
        console->command_running = false;
        console->filter.reset();
        // Only an End from the system monitor stops a command with Stopped.
        if (machine.cpu.exit == ExitReason::Stopped) {
            console->stop_script = true;
        }
    }
    reclaim_after_program(process);
    // Only now, with its windows closed, does what the command left go,
    // when the system monitor ended it.
    exec.end_program(process);
    intuition.flush_palette();
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }

    const m68k::CpuState& cpu = machine.cpu;
    serial::write("m68k: ");
    if (ok) {
        write_filtered(path);
        serial::write(" returned ");
        serial::write_dec(result);
        out.rc = result;
    } else if (cpu.exit == ExitReason::None) {
        // run_command_in fails without running anything only when it cannot
        // load the program.
        serial::write("could not load ");
        write_filtered(path);
        out.loaded = false;
    } else {
        usize length = 0;
        auto add = [&](const char* text) {
            for (; *text != '\0' && length + 1 < sizeof out.text; ++text) {
                out.text[length++] = *text;
            }
            out.text[length] = '\0';
        };
        auto add_hex = [&](u64 value) {
            char digits[17];
            if (format_u64(digits, sizeof digits, value, 16) != 0) {
                add(digits);
            }
        };
        add(cpu.exit == ExitReason::Budget ? "budget exhausted" : m68k::exit_reason_name(cpu.exit));
        add(" at pc=0x");
        add_hex(cpu.pc);
        // An untranslated or illegal opcode, or an A-line call without a
        // native: the word at pc tells them apart.
        u32 op = 0;
        if ((cpu.exit == ExitReason::Unimplemented || cpu.exit == ExitReason::Illegal) &&
            machine.mem.read16(cpu.pc & address_mask, op)) {
            add(" op=0x");
            add_hex(op);
        }
        serial::write(out.text);
        out.stopped = true;
        out.rc = result;
    }
    serial::write("\n");
    serial_at_line_start = true;
    if (out.stopped && console != nullptr) {
        tell_of_failure(*console, path, out.text);
    }
}

// The job the DevLink task does, too large for its stack.
constinit DevLinkJob link_job{};

// Writes a file the PC sent. Its bytes stay put until the job is done.
void link_put_file(const DevLinkJob& job) {
    u32 error = 0;
    if (dos.write_file(job.path, job.data, job.bytes, error)) {
        devlink_job_done(true, "");
        return;
    }
    char text[80];
    if (dos.fault(error, text, sizeof text) == 0) {
        char digits[12];
        format_u64(digits, sizeof digits, error, 10);
        u32 at = 0;
        for (const char* p = "dos error "; *p != '\0'; ++p) {
            text[at++] = *p;
        }
        for (const char* p = digits; *p != '\0' && at + 1 < sizeof text; ++p) {
            text[at++] = *p;
        }
        text[at] = '\0';
    }
    devlink_job_done(false, text);
}

// Runs a program for the PC, found as the shell finds commands, with what
// it writes going to the PC and nothing to read.
void link_run(const DevLinkJob& job) {
    char command[Dos::kMaxPath];
    const char* path =
        dos.find_command(job.path, command, sizeof command, link_process) ? command : job.path;
    DevLinkRunResult result{};
    execute_in(link_process, path, job.args, 0, 0, result);
    devlink_job_done_run(result);
}

// The DevLink task: sleeps until the dev link posts a job, then does it.
// It never ends.
void link_task(void*) {
    for (;;) {
        while (devlink_take_job(link_job)) {
            if (link_job.kind == DevLinkJob::PutFile) {
                link_put_file(link_job);
            } else {
                link_run(link_job);
            }
        }
        if (!exec.await_signals(ndk::SIGF_SINGLE, ~u64{0})) {
            wait_for_interrupt();
        }
    }
}

Console& typed_console(void* ctx) { return *static_cast<TypedShell*>(ctx)->console; }

void shell_print(void* ctx, const char* text) {
    if (text == nullptr) {
        return;
    }
    Console& c = typed_console(ctx);
    u32 len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    if (c.out_handle != 0) {
        dos.write_handle(c.out_handle, reinterpret_cast<const u8*>(text), len);
        return;
    }
    console_write(&c, reinterpret_cast<const u8*>(text), len);
}

// The handles a command's < and > name, opened: false, with the reason
// printed, when one cannot be. A backquoted command's output goes to the
// capture file unless it names its own.
bool open_redirections(Console& c, u32& input, u32& output, bool& own_output) {
    input = 0;
    output = 0;
    own_output = false;
    // How the last command ended must not stop dos opening the files.
    machine.cpu.exit = ExitReason::None;
    if (c.redirect_in[0] != '\0') {
        input = dos.open_redirection(c.redirect_in, false, false);
        if (input == 0) {
            shell_print(&c.typed, "Unable to open redirection file ");
            shell_print(&c.typed, c.redirect_in);
            shell_print(&c.typed, "\n");
            dos.set_return_code(20);
            return false;
        }
    }
    if (c.redirect_out[0] != '\0') {
        output = dos.open_redirection(c.redirect_out, true, c.redirect_append);
        if (output == 0) {
            dos.close_redirection(input);
            input = 0;
            shell_print(&c.typed, "Unable to open redirection file ");
            shell_print(&c.typed, c.redirect_out);
            shell_print(&c.typed, "\n");
            dos.set_return_code(20);
            return false;
        }
        own_output = true;
    } else {
        output = c.capture_handle;
    }
    return true;
}

void close_redirections(u32 input, u32 output, bool own_output) {
    dos.close_redirection(input);
    if (own_output) {
        dos.close_redirection(output);
    }
}

void copy_name(char* to, const char* from) {
    u32 n = 0;
    if (from != nullptr) {
        for (; from[n] != '\0' && n < Shell::kMaxLine; ++n) {
            to[n] = from[n];
        }
    }
    to[n] = '\0';
}

void typed_redirect(void* ctx, const char* input, const char* output, bool append) {
    Console& c = typed_console(ctx);
    copy_name(c.redirect_in, input);
    copy_name(c.redirect_out, output);
    c.redirect_append = append;
}

void typed_echo(void* ctx, u8 ch) { typed_console(ctx).shell.echo(ch); }

void typed_erase(void* ctx) { typed_console(ctx).shell.erase_last(); }

void typed_cursor_back(void* ctx, u32 back) {
    typed_console(ctx).shell.set_cursor_back(back);
}

void typed_end_line(void* ctx) { typed_console(ctx).shell.end_line(); }

void typed_message(void* ctx, const char* text) {
    Console& c = typed_console(ctx);
    need_window(c);
    c.shell.print_line(text);
}

void typed_prompt(void* ctx) { write_shell_prompt(typed_console(ctx)); }

void typed_scroll_to_bottom(void* ctx) { typed_console(ctx).shell.scroll_to_bottom(); }

void typed_log(void*, const char* text) {
    write_filtered(text);
    serial::write_char('\n');
}

bool same_name(const char* a, const char* b) {
    for (; *a != '\0' && *b != '\0'; ++a, ++b) {
        const char x = *a >= 'A' && *a <= 'Z' ? static_cast<char>(*a - 'A' + 'a') : *a;
        const char y = *b >= 'A' && *b <= 'Z' ? static_cast<char>(*b - 'A' + 'a') : *b;
        if (x != y) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

bool typed_builtin(void* ctx, const char* word, const char* args) {
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    if (same_name(word, "fault")) {
        if (same_name(args, "halt")) {
            serial::write("fault test: halt\n");
            halt_system();
        }
        const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
        if (!fault_test_command(args, task_stacks.bottom_holding(here))) {
            serial::write("fault test: no such fault\n");
        }
        return true;
    }
#endif
    Console& c = typed_console(ctx);
    u32 input = 0;
    u32 output = 0;
    bool own_output = false;
    if (same_name(word, "execute")) {
        if (!open_redirections(c, input, output, own_output)) {
            return true;
        }
        c.out_handle = output;
        dos.set_return_code(execute_script(c, args));
        c.out_handle = 0;
        close_redirections(input, output, own_output);
    } else {
        if (!open_redirections(c, input, output, own_output)) {
            return true;
        }
        c.out_handle = output;
        const bool ran = c.commands.run(word, args);
        c.out_handle = 0;
        close_redirections(input, output, own_output);
        if (!ran) {
            return false;
        }
    }
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: builtin ");
    write_filtered(word);
    serial::write(" returned ");
    serial::write_dec(dos.last_return_code(c.process));
    serial::write("\n");
    return true;
}

// A typed command may fault like any other; the next one starts clean.
// Keys typed while it ran and not read by it stay queued, and the shell
// loop gives them to the line editor afterwards, as type-ahead.
bool typed_run(void* ctx, const char* path, const char* args) {
    Console& c = typed_console(ctx);
    const char* word = path;
    if (word[0] == 'C' && word[1] == ':') {
        word += 2;
    }
    char cmd[Dos::kMaxPath];
    if (!dos.find_command(word, cmd, sizeof cmd, c.process)) {
        dos.set_return_code(kCannotRunCode);
        return false;
    }
    u32 input = 0;
    u32 output = 0;
    bool own_output = false;
    if (!open_redirections(c, input, output, own_output)) {
        return true;
    }
    const bool loaded = execute(c, cmd, args, input, output);
    close_redirections(input, output, own_output);
    if (!loaded) {
        shell_print(&c.typed, FailureText::cannot_run(word, true).end_line().text());
        dos.set_return_code(kCannotRunCode);
    }
    return true;
}

// Runs a line that nobody typed at a prompt, from a script or Execute
// Command, and says so when it fails; at a prompt the shell does not. The
// line of a script that failed was told of already.
u32 run_unattended(Console& c, const ShellHost& host, const char* line) {
    c.failure_told = false;
    run_command_line(host, line);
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

Console& script_console(void* ctx) { return *static_cast<Console*>(ctx); }

// The script expanded the line's alias, variables and backquotes already.
u32 script_run_line(void* ctx, const char* line) {
    Console& c = script_console(ctx);
    ShellHost host = c.host;
    host.expand = nullptr;
    return run_unattended(c, host, line);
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

ScriptHost script_host(Console& c) {
    return ScriptHost{&script_run_line, &script_exists,      &script_get_var,
                      &script_capture,  &script_break,       &script_fail_level,
                      &script_message,  &c,                  &script_get_alias};
}

bool typed_expand(void* ctx, const char* line, char* out, u32 size) {
    const ScriptHost host = script_host(typed_console(ctx));
    char aliased[Shell::kMaxLine + 1];
    return expand_alias(host, line, aliased, sizeof aliased) &&
           expand_line(host, aliased, out, size);
}

// Scripts one console runs inside each other at most: each takes its share of
// the shell task's stack.
constexpr u32 kScriptDepth = 4;
constexpr u32 new_shell_width = 480;
constexpr u32 new_shell_height = 240;

void log_new_shell(u32 cli) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: new shell ");
    serial::write_dec(cli);
    serial::write("\n");
}

void shell_task(void* arg);

// Closes the console's window and lets another shell have the console.
void end_console(Console& c) {
    c.shell.close();
    c.open = false;
    c.command_running = false;
    c.line_mode = false;
    c.input_wait = false;
    c.process = 0;
    c.cli = 0;
    c.filter.reset();
    key_queue_clear(c);
}

// Opens the console's window and starts its shell as a native task. With a
// command the task runs that alone, and the window waits for its output. The
// Workbench runs its commands in RAM:, and a shell takes after the one it was
// opened from; it runs the script startup_file, or S:Shell-Startup when that is
// empty.
bool open_shell(const char* command, const char* startup_file) {
    u32 index = Dos::kMaxConsoles;
    for (u32 i = 1; i < Dos::kMaxConsoles; ++i) {
        // A console whose window is still opening or closing is taken.
        if (!consoles[i].open && consoles[i].shell.idle()) {
            index = i;
            break;
        }
    }
    if (index == Dos::kMaxConsoles) {
        return false;
    }
    Console& c = consoles[index];
    c.index = static_cast<u8>(index);
    c.process = 0;
    c.cli = 0;
    c.command_running = false;
    c.line_mode = false;
    c.input_wait = false;
    c.open = false;
    c.end_requested = false;
    c.mid_line = false;
    c.filter.reset();
    key_queue_clear(c);
    u32 length = 0;
    for (; command != nullptr && command[length] != '\0' && length + 1 < sizeof c.first_line;
         ++length) {
        c.first_line[length] = command[length];
    }
    c.first_line[length] = '\0';
    c.one_command = command != nullptr;
    length = 0;
    for (; startup_file[length] != '\0' && length + 1 < sizeof c.startup_file; ++length) {
        c.startup_file[length] = startup_file[length];
    }
    c.startup_file[length] = '\0';
    const i32 offset = static_cast<i32>(index - 1) * 20;
    if (!c.one_command &&
        !c.shell.open(machine, exec, graphics, intuition, 60 + offset, 60 + offset,
                      new_shell_width, new_shell_height)) {
        return false;
    }
    register_console(static_cast<u8>(index));
    u32 process = 0;
    u32 cli = 0;
    if (!dos.create_shell_process(static_cast<u8>(index), process, cli,
                                  c.one_command ? 0 : exec.this_task())) {
        c.shell.close();
        return false;
    }
    if (c.one_command) {
        u32 error = 0;
        (void)dos.change_dir("RAM:", error, process);
    }
    c.process = process;
    c.cli = cli;
    c.open = true;
    log_new_shell(cli);
    if (exec.spawn_native(process, &shell_task, &c, 0, true) == 0) {
        c.shell.close();
        c.open = false;
        c.process = 0;
        c.cli = 0;
        log_line("shell: cannot start new shell");
        return false;
    }
    return true;
}

// Runs the console's one command. What it printed stays in view until the
// window is closed, by its gadget or with Ctrl+Backslash.
void one_command_loop(Console& c) {
    init_console_shell(c);
    run_unattended(c, c.host, c.first_line);
    c.line_mode = true;
    bool ended = false;
    while (!ended && c.shell.is_open() && !shell_closing(c)) {
        task_host_poll(nullptr);
        u8 key = 0;
        while (key_queue_pop(c, key)) {
            ended = ended || key == ctrl_backslash;
        }
        if (!ended) {
            wait_for_work(c, true);
        }
    }
    end_console(c);
}

void shell_task(void* arg) {
    Console& c = *static_cast<Console*>(arg);
    if (c.one_command) {
        one_command_loop(c);
    } else {
        shell_loop(c);
    }
}

}

constinit Consoles consoles{};

bool make_consoles(PhysAllocator& pages) {
    constexpr u64 count = (Dos::kMaxConsoles * sizeof(Console) + page_size - 1) / page_size;
    const u64 first = pages.alloc_pages(count);
    if (first == 0) {
        return false;
    }
    Console* const at = reinterpret_cast<Console*>(pages.to_ptr(first));
    for (u32 i = 0; i < Dos::kMaxConsoles; ++i) {
        new (at + i) Console{};
    }
    consoles.at = at;
    return true;
}

constinit u8 last_active_console = 0;

void unlink_console_waiters(u64 from, u64 to) {
    for (ConsoleWaiter** link = &console_waiters; *link != nullptr;) {
        const u64 at = reinterpret_cast<u64>(*link);
        if (at >= from && at < to) {
            *link = (*link)->next;
            ++console_waiters_gone;
        } else {
            link = &(*link)->next;
        }
    }
}

constinit bool serial_at_line_start = true;

void log_line(const char* line) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    write_filtered(line);
    serial::write_char('\n');
}

void console_write(void* ctx, const u8* data, u32 bytes) {
    Console& c = *static_cast<Console*>(ctx);
    for (u32 i = 0; i < bytes; ++i) {
        const u8 ch = data[i];
        serial::write_char(ch == '\n' || ch == '\t' ? static_cast<char>(ch) : printable_char(ch));
        serial_at_line_start = ch == '\n';
        c.mid_line = ch != '\n';
    }
    if (bytes != 0) {
        need_window(c);
    }
    if (c.shell.is_open()) {
        c.shell.write(data, bytes);
    }
    if (c.command_running) {
        poll_keys();
    }
}

void on_shell_view(void*, u32 view) {
    if (!serial_at_line_start) {
        serial::write_char('\n');
        serial_at_line_start = true;
    }
    serial::write("shell: view ");
    serial::write_dec(view);
    serial::write("\n");
}

Console& active_console() {
    const u32 window = intuition.active_window();
    if (window != 0) {
        for (Console& c : consoles) {
            if (c.open && c.shell.window() == window) {
                return c;
            }
        }
        const u32 owner = intuition.window_owner(window);
        for (Console& c : consoles) {
            if (owner != 0 && c.open && c.process == owner) {
                return c;
            }
        }
    }
    Console& last = consoles[last_active_console];
    return last.open ? last : consoles[0];
}

void wait_for_interrupt() {
    if (!exec.idle_unlocked()) {
        idle_wait();
    }
}

void wake_console_waiters() {
    for (ConsoleWaiter* waiter = console_waiters; waiter != nullptr; waiter = waiter->next) {
        const Scheduler::Slot& s = exec.scheduler().slot(waiter->slot);
        // A task removed while it waited stays listed until its stack goes.
        if (s.task_addr != waiter->task || s.state == TaskState::Removed ||
            !console_has_news(*waiter->console, waiter->prompt)) {
            continue;
        }
        const u64 gone = console_waiters_gone;
        exec.signal_task(waiter->task, ndk::SIGF_SINGLE);
        // A patch of Signal may have ended waits: the next poll sees to the
        // rest.
        if (gone != console_waiters_gone) {
            return;
        }
    }
}

void key_queue_clear(Console& c) {
    c.key_head = 0;
    c.key_count = 0;
}

void key_queue_push(Console& c, u8 ch) {
    if (c.key_count >= key_queue_cap) {
        return;
    }
    c.key_queue[(c.key_head + c.key_count) % key_queue_cap] = ch;
    ++c.key_count;
}

void poll_link_task() {
    if (link_process == 0) {
        return;
    }
    if (devlink_job_posted()) {
        exec.signal_task(link_process, ndk::SIGF_SINGLE);
    }
    if (devlink_break_wanted()) {
        exec.signal_task(link_process, sigbreakf_ctrl_c);
    }
}

void register_console(u8 index) {
    dos.set_console(index, &console_write, &console_read, &console_ready, &consoles[index]);
}

void start_link_task() {
    dos.set_console(static_cast<u8>(Dos::kLinkConsole), &link_write, &link_read, &link_ready,
                    nullptr);
    u32 process = 0;
    if (!dos.create_link_process(process)) {
        log_line("devlink: no process for the DevLink task");
        return;
    }
    if (exec.spawn_native(process, &link_task, nullptr, 0, true) == 0) {
        log_line("devlink: cannot start the DevLink task");
        return;
    }
    link_process = process;
    devlink_task_started();
}

void redraw_system_windows(void*, u32 screen) {
    for (Console& c : consoles) {
        if (c.shell.is_open() && intuition.window_screen(c.shell.window()) == screen) {
            c.shell.redraw();
        }
    }
    con_handler.redraw_windows(screen);
}

bool execute(Console& c, const char* path, const char* args, u32 input, u32 output) {
    DevLinkRunResult result{};
    execute_in(c.process, path, args, input, output, result, &c);
    return result.loaded;
}

void write_shell_prompt(Console& c) {
    need_window(c);
    char buf[260];
    format_prompt(dos, c.cli, buf, sizeof buf, c.process);
    c.shell.write_prompt_text(buf);
}

namespace {

// Reads the whole script name into text; false, with error set, when it
// cannot be read.
bool read_script(const char* name, std::vector<char>& text, u32& error) {
    for (u32 room = 16 * 1024;; room *= 2) {
        text.resize(room);
        u32 got = 0;
        if (dos.read_file(name, reinterpret_cast<u8*>(text.data()), room, got, error)) {
            text.resize(got);
            return true;
        }
        if (error != ndk::ERROR_OBJECT_TOO_LARGE) {
            return false;
        }
    }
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

u32 run_script_text(Console& c, const std::vector<char>& text, bool early_break) {
    if (c.script_depth == kScriptDepth) {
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
    const u32 rc = runner.run(text.data(), static_cast<u32>(text.size()));
    --c.script_depth;
    if (c.script_depth == 0) {
        c.break_script = false;
        c.stop_script = false;
    }
    return rc;
}

}

u32 run_script_file(Console& c, const char* name, bool early_break) {
    std::vector<char> text;
    u32 error = 0;
    if (!read_script(name, text, error)) {
        return tell_cannot_open(c, name, error);
    }
    return run_script_text(c, text, early_break);
}

u32 execute_script(Console& c, const char* args) {
    char name[Dos::kMaxPath];
    u32 n = 0;
    const char* p = args;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    const bool quoted = *p == '"';
    if (quoted) {
        ++p;
    }
    while (*p != '\0' && n + 1 < sizeof name &&
           (quoted ? *p != '"' : (*p != ' ' && *p != '\t'))) {
        name[n++] = *p++;
    }
    name[n] = '\0';
    if (quoted && *p == '"') {
        ++p;
    }
    if (n == 0) {
        return 20;
    }
    std::vector<char> text;
    u32 error = 0;
    if (!read_script(name, text, error)) {
        return tell_cannot_open(c, name, error);
    }
    ScriptKeys keys(
        p, c.cli,
        [](void* ctx, const char* prompt, char* out, u32 size) {
            shell_print(ctx, prompt);
            return dos.read_console_line(out, size);
        },
        &c.typed);
    std::vector<char> script;
    if (!keys.prepare(text.data(), static_cast<u32>(text.size()), script)) {
        shell_print(&c.typed, "EXECUTE: ");
        shell_print(&c.typed, keys.message());
        shell_print(&c.typed, "\n");
        tell_fault(c, keys.fault());
        dos.set_last_error(keys.fault());
        return 10;
    }
    return run_script_text(c, script, false);
}

bool typed_enter_dir(void* ctx, const char* name) {
    return typed_console(ctx).commands.enter_dir(name);
}

void typed_done(void* ctx) { typed_console(ctx).commands.keep_result(); }

void init_console_shell(Console& c) {
    c.commands.init(dos, &shell_print, &c.typed);
    c.commands.set_process(c.process);
    c.commands.set_new_shell(&open_new_shell, &c);
    c.typed.console = &c;
    c.host = ShellHost{&typed_echo, &typed_erase, &typed_end_line, &typed_run,
                       &typed_message, &typed_prompt, &typed_log, &c.typed,
                       &typed_builtin, &typed_scroll_to_bottom, &typed_cursor_back,
                       &typed_expand, &typed_redirect, &typed_enter_dir, &typed_done};
    c.line_editor.init(c.host);
}

bool end_shell_of(void*, u32 task) {
    for (Console& c : consoles) {
        if (c.open && c.process != 0 && c.process == task) {
            c.end_requested = true;
            return true;
        }
    }
    return false;
}

bool open_new_shell(void*, const char* args) {
    char from[Dos::kMaxPath];
    from[0] = '\0';
    const u32 error = Dos::parse_items(
        "WINDOW,FROM", args,
        [](void* out, u32 item, Dos::ArgKind, const char* text) {
            char* to = static_cast<char*>(out);
            u32 n = 0;
            for (; item == 1 && text[n] != '\0' && n + 1 < Dos::kMaxPath; ++n) {
                to[n] = text[n];
                to[n + 1] = '\0';
            }
        },
        nullptr, from);
    if (error != 0) {
        dos.set_last_error(error);
        return false;
    }
    return open_shell(nullptr, from);
}

bool run_with_output_window(void* ctx, const char* command) {
    (void)ctx;
    return open_shell(command, "");
}

bool open_boot_window(Console& boot) {
    if (!boot.shell.open(machine, exec, graphics, intuition)) {
        log_line("shell: the boot shell's window could not be opened");
        return false;
    }
    boot.shell.set_view_listener(&on_shell_view, nullptr);
    log_line("intuition: window opened HombreShell");
    return true;
}

// Opens the window of a console that has waited for something to show, at the
// first it prints or reads: the boot shell's, and that of a console that runs
// one command, where the Workbench of AmigaOS has it.
void need_window(Console& c) {
    if (c.window_waits) {
        c.window_waits = false;
        if (open_boot_window(c)) {
            make_room_for_workbench(c);
        }
        return;
    }
    if (c.one_command && c.shell.idle()) {
        c.shell.open(machine, exec, graphics, intuition, 0, 25, 640, 150, "Output Window");
    }
}

bool reopen_boot_shell(Console& boot) {
    // A window the shell still names but Intuition no longer has.
    if (amiga_screen == 0 || boot.shell.is_open() || boot.shell.window() == 0) {
        return false;
    }
    if (!boot.shell.open(machine, exec, graphics, intuition)) {
        log_line("shell: the boot shell's window could not be opened again");
        return false;
    }
    boot.shell.set_view_listener(&on_shell_view, nullptr);
    log_line("shell: a program closed the boot shell's window, opened again");
    return true;
}

void end_boot_shell(Console& boot) {
    boot.window_waits = false;
    boot.shell.close();
    boot.open = false;
    log_line("shell: boot shell ended");
    while (usb_keyboard_possible()) {
        task_host_poll(nullptr);
        key_queue_clear(boot);
        wait_for_work(boot, false);
    }
}

namespace {

// What a new shell does before its first line is typed: its script runs as it
// stands, without Execute. Only one that FROM named is missed.
void begin_new_shell(Console& c) {
    const bool named = c.startup_file[0] != '\0';
    std::vector<char> script;
    u32 error = 0;
    const bool readable =
        read_script(named ? c.startup_file : "S:Shell-Startup", script, error);
    if (!readable && named) {
        shell_print(&c.typed, "Cannot open FROM file ");
        shell_print(&c.typed, c.startup_file);
        shell_print(&c.typed, "\n");
    }
    char number[16];
    format_u64(number, sizeof number, c.cli, 10);
    shell_print(&c.typed, "New Shell process ");
    shell_print(&c.typed, number);
    shell_print(&c.typed, "\n");
    if (readable) {
        (void)run_script_text(c, script, false);
    }
    if (!c.commands.ended()) {
        write_shell_prompt(c);
    }
}

}

void shell_loop(Console& c) {
    init_console_shell(c);
    if (c.index == 0) {
        serial::write("shell: ready\n");
    } else {
        begin_new_shell(c);
    }
    c.line_mode = true;
    while (usb_keyboard_possible() &&
           (c.index == 0 || c.shell.is_open()) && !shell_closing(c) && !c.commands.ended()) {
        if (c.index == 0 && reopen_boot_shell(c)) {
            write_shell_prompt(c);
        }
        task_host_poll(nullptr);
        u8 queued = 0;
        while (key_queue_pop(c, queued)) {
            if (queued == ctrl_backslash) {
                continue;
            }
            if (queued == '\n') {
                c.line_mode = false;
                c.line_editor.key(queued);
                c.line_mode = true;
            } else {
                c.line_editor.key(queued);
            }
            if (c.commands.ended() || shell_closing(c)) {
                break;
            }
        }
        if (c.commands.ended() || shell_closing(c)) {
            break;
        }
        make_room_for_workbench(c);
        wait_for_work(c, true);
    }
    c.line_mode = false;
    if (c.index == 0 && (c.commands.ended() || shell_closing(c))) {
        end_boot_shell(c);
    }
    if (c.index == 0 && !usb_keyboard_possible()) {
        c.shell.print_line(usb_keyboard_result().message);
        rest_boot_task("shell: the boot shell has no keyboard");
    }
    end_console(c);
}

void make_ram_defaults() {
    if (!dos.add_ram_defaults()) {
        log_line("startup: no memory for T: and ENV:");
    }
}

}

}
