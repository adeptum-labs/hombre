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

#include "dos_internal.hpp"

#include "../tags.hpp"
#include "avail_command.hpp"
#include "hunk.hpp"

namespace hombre {

using namespace dos_detail;

static_assert(Exec::kMaxSupervisorStackBytes == Dos::kMaxStackBytes,
              "a supervisor stack is never larger than a command's stack");

namespace {

// Ends the run unless it has ended already.
void end_run(Machine& m, ExitReason why) {
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.exit = why;
    }
}

// True when args holds only blanks.
bool only_blanks(const char* args) {
    for (; *args != '\0'; ++args) {
        if (*args != ' ' && *args != '\t' && *args != '\n') {
            return false;
        }
    }
    return true;
}

struct ResidentOut {
    Dos& d;
    u32 fh;
};

void write_resident_line(void* ctx, const char* line) {
    ResidentOut& out = *static_cast<ResidentOut*>(ctx);
    if (out.fh != 0) {
        (void)out.d.write_handle(out.fh, reinterpret_cast<const u8*>(line), length_of(line));
    }
}

struct AvailIoState {
    Dos& d;
    u32 out;
    u32 in;
};

void write_avail_text(void* ctx, const char* text) {
    AvailIoState& state = *static_cast<AvailIoState*>(ctx);
    if (state.out == 0 || text == nullptr) {
        return;
    }
    (void)state.d.write_handle(state.out, reinterpret_cast<const u8*>(text), length_of(text));
}

bool read_avail_line(void* ctx, char* out, u32 size) {
    AvailIoState& state = *static_cast<AvailIoState*>(ctx);
    if (out == nullptr || size == 0) {
        return false;
    }
    u32 n = 0;
    bool any = false;
    for (;;) {
        u8 c = 0;
        u32 got = 0;
        u32 error = 0;
        if (!state.d.read_handle(state.in, &c, 1, got, error) || got == 0) {
            break;
        }
        any = true;
        if (c == '\n') {
            break;
        }
        if (n + 1 < size) {
            out[n++] = static_cast<char>(c);
        }
    }
    out[n] = '\0';
    return any;
}

}

// --- the command -----------------------------------------------------------

// Exit ends the command with D1 as its result. The run ends with Halt,
// which every call into 68000 code passes on, and run_command takes it
// as the command's end.
void DosOps::exit(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Dos::ProcContext& p = d.cur();
    if (!p.running) {
        LogLine().text("dos: Exit with no command running").send();
    }
    p.exited = p.running;
    p.exit_code = m.cpu.d[1];
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.d[0] = m.cpu.d[1];
    }
    end_run(m, ExitReason::Halt);
}

// --- loading ---------------------------------------------------------------

void DosOps::unload(Dos& d, u32 seglist) {
    const GuestMemory& mem = d.m_->mem;
    // The seglist may come from the guest: the link goes through the
    // address mask as the 68000's would. at is the segment's size longword.
    const auto read_segment = [&](u32 bptr, u32& at, u32& size, u32& next) {
        const u64 link = native::guest_address(*d.m_, bptr << 2);
        at = static_cast<u32>(link - 4);
        return link >= 4 && link + 4 <= mem.ram_size && mem.read32(at, size) &&
               mem.read32(static_cast<u32>(link), next);
    };
    u32 at = 0;
    u32 size = 0;
    u32 next = 0;
    ListLoop loop;
    for (u32 bptr = seglist; bptr != 0 && read_segment(bptr, at, size, next); bptr = next) {
        if (loop.met(bptr)) {
            LogLine().text("dos: seglist ").hex(seglist)
                .text(" kept loaded, it goes round").send();
            return;
        }
        // Code a library vector jumps into (SetFunction) or a slot of the
        // BCPL global vector points into stays loaded, as the program that
        // patched it left it.
        if (d.exec_->function_set_within(at, at + size) || bcpl_global_within(d, at, at + size)) {
            LogLine().text("dos: seglist ").hex(seglist)
                .text(" kept loaded, a library vector or a BCPL global jumps into it")
                .send();
            return;
        }
    }
    detach_overlay(d, seglist);
    for (u32 bptr = seglist; bptr != 0 && read_segment(bptr, at, size, next); bptr = next) {
        d.exec_->free_mem(at, size);
    }
    d.m_->jit->flush();
}

void DosOps::load_seg_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    // Without a name D2 is a hunk table and D3 a file, for the next node of
    // an overlaid program.
    u32 seglist = 0;
    char name[kMaxName];
    if (m.cpu.d[1] == 0) {
        seglist = load_overlay_node(d, m.cpu.d[2], m.cpu.d[3]);
    } else if (read_name(d, b, m.cpu.d[1], name)) {
        seglist = d.load_seg_body(name);
    }
    native::set_result(m, seglist);
    // D1 has it too, where the overlay manager reads it.
    m.cpu.d[1] = seglist;
}

void DosOps::unload_seg(void* ctx, Machine& m) {
    unload(of(ctx), m.cpu.d[1]);
    native::set_result(m, DOSTRUE);
}

// exec's loader of libraries and devices: the caller's IoErr stays as
// it was, whether the file is there or not.
bool DosOps::load_segment(void* ctx, const char* path, u32& seglist) {
    Dos& d = of(ctx);
    Bus b(*d.m_);
    const u32 process = d.cur().process;
    const u32 io_err = process != 0 ? b.r32(process + pr_Result2) : 0;
    seglist = d.load_seg(path);
    if (process != 0 && b.ok()) {
        b.w32(process + pr_Result2, io_err);
    }
    return seglist != 0;
}

// --- processes ---------------------------------------------------------

struct DosOps::ProcTags {
    u32 seglist = 0;
    bool has_seglist = false;
    bool free_seglist = false;
    bool free_seglist_set = false;
    u32 entry = 0;
    u32 input = 0;
    u32 output = 0;
    bool close_input = true;
    bool close_output = true;
    u32 current_dir = 0;
    u32 home_dir = 0;
    u32 stack = 0;
    u32 name = 0;
    u32 priority = 0;
    u32 cli = 0;
    u32 command_name = 0;
    u32 arguments = 0;
    bool copy_vars = true;
};

bool DosOps::read_proc_tags(Bus& b, u32 list, ProcTags& t) {
    u32 item = list;
    u32 budget = tags::kMaxTagItems;
    for (;;) {
        const u32 found = tags::next(b, item, budget);
        if (found == 0) {
            return b.ok();
        }
        const u32 tag = b.r32(found + ti_Tag);
        const u32 data = b.r32(found + ti_Data);
        if (!b.ok()) {
            return false;
        }
        switch (tag) {
        case NP_Seglist:
            t.seglist = data;
            t.has_seglist = true;
            break;
        case NP_FreeSeglist:
            t.free_seglist = data != 0;
            t.free_seglist_set = true;
            break;
        case NP_Entry: t.entry = data; break;
        case NP_Input: t.input = data; break;
        case NP_Output: t.output = data; break;
        case NP_CloseInput: t.close_input = data != 0; break;
        case NP_CloseOutput: t.close_output = data != 0; break;
        case NP_CurrentDir: t.current_dir = data; break;
        case NP_HomeDir: t.home_dir = data; break;
        case NP_StackSize: t.stack = data; break;
        case NP_Name: t.name = data; break;
        case NP_Priority: t.priority = data; break;
        case NP_Cli: t.cli = data; break;
        case NP_CommandName: t.command_name = data; break;
        case NP_Arguments: t.arguments = data; break;
        case NP_CopyVars: t.copy_vars = data != 0; break;
        default: break;
        }
    }
}

bool DosOps::read_sys_tags(Bus& b, u32 list, SysTags& t) {
    u32 item = list;
    u32 budget = tags::kMaxTagItems;
    for (;;) {
        const u32 found = tags::next(b, item, budget);
        if (found == 0) {
            return b.ok();
        }
        const u32 tag = b.r32(found + ti_Tag);
        const u32 data = b.r32(found + ti_Data);
        if (!b.ok()) {
            return false;
        }
        switch (tag) {
        case SYS_Input: t.input = data; break;
        case SYS_Output: t.output = data; break;
        case SYS_Asynch: t.asynch = data != 0; break;
        default: break;
        }
    }
}

// Runs seglist in the current process with the argument line, saving and
// restoring the process's argument state. Returns D0, or Exit's code, or
// -1 when the run ended another way.
u32 DosOps::run_seg(Dos& d, Bus& b, u32 seglist, const char* args, u32 length, u32 input,
                    u32 output, u32 stack_bytes) {
    Dos::ProcContext& p = d.cur();
    if (p.args == 0) {
        return 0xFFFFFFFF;
    }
    if (!d.exec_->enter_nested_run()) {
        d.set_context_error(p, ERROR_NO_FREE_STORE);
        return 0xFFFFFFFF;
    }
    if (stack_bytes < 1024) {
        stack_bytes = 1024;
    }
    const u32 stack = d.exec_->alloc_mem(stack_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (stack == 0) {
        d.set_context_error(p, ERROR_NO_FREE_STORE);
        d.exec_->leave_nested_run();
        return 0xFFFFFFFF;
    }
    Dos::note_command_stack(p, stack, stack_bytes);
    char saved_input[Dos::kMaxArgs + 2];
    char saved_args[Dos::kMaxArgs + 2];
    for (u32 i = 0; i < Dos::kMaxArgs + 2; ++i) {
        saved_input[i] = p.input[i];
        saved_args[i] = static_cast<char>(b.r8(p.args + i));
    }
    const u32 saved_length = p.input_length;
    const u32 saved_pos = p.input_pos;
    const u32 saved_pr_args = b.r32(p.process + pr_Arguments);
    const u32 saved_cis = b.r32(p.process + pr_CIS);
    const u32 saved_cos = b.r32(p.process + pr_COS);
    const u32 saved_lower = b.r32(p.process + TC_SPLOWER);
    const u32 saved_upper = b.r32(p.process + TC_SPUPPER);
    const u32 saved_spreg = b.r32(p.process + TC_SPREG);
    const u32 saved_return_addr = b.r32(p.process + pr_ReturnAddr);
    const u32 saved_stack_size = b.r32(p.process + pr_StackSize);
    const bool saved_running = p.running;
    const bool saved_exited = p.exited;
    const u32 saved_exit_code = p.exit_code;
    u32 n = 0;
    for (; n < length && n < Dos::kMaxArgs; ++n) {
        p.input[n] = args[n];
        b.w8(p.args + n, static_cast<u8>(args[n]));
    }
    if (n == 0 || p.input[n - 1] != '\n') {
        p.input[n] = '\n';
        b.w8(p.args + n, '\n');
        ++n;
    }
    p.input[n] = '\0';
    p.input_length = n;
    p.input_pos = 0;
    b.w8(p.args + n, 0);
    b.w32(p.process + pr_Arguments, p.args);
    if (input != 0) {
        b.w32(p.process + pr_CIS, input);
    }
    if (output != 0) {
        b.w32(p.process + pr_COS, output);
    }
    p.start_in = b.r32(p.process + pr_CIS);
    p.start_out = b.r32(p.process + pr_COS);
    p.running = true;
    p.exited = false;
    p.exit_code = 0;
    const bool outer_bcpl = p.bcpl_called;
    const u32 outer_task = p.command_task;
    const u32 outer_start_in = p.start_in;
    const u32 outer_start_out = p.start_out;
    p.bcpl_called = false;
    p.command_task = d.exec_->this_task();
    const u32 top = stack + stack_bytes;
    b.w32(top - 4, stack_bytes);
    b.w32(p.process + TC_SPLOWER, stack);
    b.w32(p.process + TC_SPUPPER, top);
    b.w32(p.process + TC_SPREG, top - 8);
    b.w32(p.process + pr_ReturnAddr, top - 4);
    b.w32(p.process + pr_StackSize, stack_bytes);
    CpuState saved_cpu = d.m_->cpu;
    CpuState& cpu = d.m_->cpu;
    cpu.exit = ExitReason::None;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = 0;
        cpu.a[i] = 0;
    }
    // The command starts with the floating-point unit of a new task; the
    // caller has its own back, a waiting exception included, with saved_cpu.
    cpu.fpu = {};
    cpu.d[0] = n;
    // RunCommand's stack size is still in D2, where the startup code of some
    // compilers takes it from.
    cpu.d[2] = stack_bytes;
    cpu.a[0] = p.args;
    DosOps::bcpl_entry_registers(d, cpu, stack);
    cpu.a[7] = top - 4;
    const GuestRun guest(*d.exec_);
    // The command goes on as its caller's code does, preempted and without
    // the system's lock, unless something needs that held. A task with no
    // Process of its own runs it on the boot Process's state, which it has
    // to put back before that Process's own task goes on with it.
    const bool open = p.process == d.exec_->this_task() && d.exec_->may_open_run();
    const ExitReason why = d.m_->jit->call_guest((seglist << 2) + 4, ~0ull, open);
    // As after a command of run_command_in: the context may be another's,
    // and the stack went with the process.
    if (d.exec_->leave_if_removed()) {
        return 0xFFFFFFFF;
    }
    // An outer command may be in the middle of changing its path.
    DosOps::bcpl_command_ended(d, p, !outer_bcpl);
    p.bcpl_called = outer_bcpl;
    p.command_task = outer_task;
    p.start_in = outer_start_in;
    p.start_out = outer_start_out;
    u32 rc = 0xFFFFFFFF;
    if (why == ExitReason::Returned) {
        rc = cpu.d[0];
    } else if (why == ExitReason::Halt && p.exited) {
        rc = p.exit_code;
        cpu.exit = ExitReason::None;
    }
    const bool ended = why == ExitReason::Returned ||
                       (why == ExitReason::Halt && p.exited);
    d.m_->cpu = saved_cpu;
    if (!ended) {
        d.m_->cpu.exit = why;
    }
    p.input_length = saved_length;
    p.input_pos = saved_pos;
    for (u32 i = 0; i < Dos::kMaxArgs + 2; ++i) {
        p.input[i] = saved_input[i];
        b.w8(p.args + i, static_cast<u8>(saved_args[i]));
    }
    b.w32(p.process + pr_Arguments, saved_pr_args);
    b.w32(p.process + pr_CIS, saved_cis);
    b.w32(p.process + pr_COS, saved_cos);
    b.w32(p.process + TC_SPLOWER, saved_lower);
    b.w32(p.process + TC_SPUPPER, saved_upper);
    b.w32(p.process + TC_SPREG, saved_spreg);
    b.w32(p.process + pr_ReturnAddr, saved_return_addr);
    b.w32(p.process + pr_StackSize, saved_stack_size);
    p.running = saved_running;
    p.exited = saved_exited;
    p.exit_code = saved_exit_code;
    Dos::forget_command_stack(p, stack);
    d.exec_->free_mem(stack, stack_bytes);
    d.exec_->leave_nested_run();
    return rc;
}

void DosOps::create_proc(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    name[0] = '\0';
    if (m.cpu.d[1] != 0 && !b.string(m.cpu.d[1], name, sizeof name)) {
        native::set_result(m, 0);
        return;
    }
    Dos::NewProcess spec{};
    spec.name = name;
    spec.seglist = m.cpu.d[3];
    spec.free_seglist = false;
    spec.stack_bytes = m.cpu.d[4] != 0 ? m.cpu.d[4] : Dos::kStackBytes;
    spec.close_input = true;
    spec.close_output = true;
    spec.args = "";
    spec.command_name = name;
    spec.cli = false;
    spec.priority = m.cpu.d[2];
    u32 process = 0;
    u32 cli = 0;
    if (!d.spawn_process(spec, process, cli)) {
        native::set_result(m, 0);
        return;
    }
    native::set_result(m, process + pr_MsgPort);
}

void DosOps::create_new_proc(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    ProcTags t{};
    if (!read_proc_tags(b, m.cpu.d[1], t)) {
        native::set_result(m, 0);
        return;
    }
    char name[kMaxName];
    char command_name[kMaxName];
    char args[Dos::kMaxArgs + 1];
    name[0] = '\0';
    command_name[0] = '\0';
    args[0] = '\0';
    if ((t.name != 0 && !b.string(t.name, name, sizeof name)) ||
        (t.command_name != 0 && !b.string(t.command_name, command_name,
                                         sizeof command_name)) ||
        (t.arguments != 0 && !b.string(t.arguments, args, sizeof args))) {
        native::set_result(m, 0);
        return;
    }
    Dos::NewProcess spec{};
    spec.name = name;
    spec.seglist = t.seglist;
    spec.free_seglist = t.has_seglist && (t.free_seglist_set ? t.free_seglist : true);
    spec.entry = t.entry;
    spec.stack_bytes = t.stack != 0 ? t.stack : Dos::kStackBytes;
    spec.input = t.input;
    spec.output = t.output;
    spec.close_input = t.close_input;
    spec.close_output = t.close_output;
    spec.current_dir = t.current_dir;
    spec.home_dir = t.home_dir;
    spec.args = args;
    spec.command_name = command_name;
    spec.cli = t.cli != 0;
    spec.copy_vars = t.copy_vars;
    spec.priority = t.priority;
    u32 process = 0;
    u32 cli = 0;
    if (!d.spawn_process(spec, process, cli)) {
        native::set_result(m, 0);
        return;
    }
    native::set_result(m, process);
}

void DosOps::run_command_native(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 seglist = m.cpu.d[1];
    if (seglist == 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    char args[Dos::kMaxArgs];
    u32 length = 0;
    const u32 given = m.cpu.d[4];
    for (; length < given && length < Dos::kMaxArgs; ++length) {
        const u32 c = b.r8(m.cpu.d[3] + length);
        if (!b.ok()) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        args[length] = static_cast<char>(c);
    }
    if (given > Dos::kMaxArgs) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    native::set_result(
        m, run_seg(d, b, seglist, args, length, 0, 0, d.stack_size_of(d.cur())));
}

// Takes <file, >file and >>file out of args, outside quotes, into the
// input and output file names. False when a name is missing or too long.
bool DosOps::split_redirects(const char* args, char (&clean)[Dos::kMaxArgs + 1],
                             char (&in)[Dos::kMaxPath], char (&out)[Dos::kMaxPath],
                             bool& append) {
    in[0] = '\0';
    out[0] = '\0';
    append = false;
    u32 n = 0;
    bool quoted = false;
    while (*args != '\0') {
        const char c = *args;
        if (c == '"') {
            quoted = !quoted;
        }
        if (!quoted && (c == '<' || c == '>')) {
            ++args;
            if (c == '>' && *args == '>') {
                append = true;
                ++args;
            }
            while (*args == ' ' || *args == '\t') {
                ++args;
            }
            char (&target)[Dos::kMaxPath] = c == '<' ? in : out;
            u32 t = 0;
            const bool name_quoted = *args == '"';
            if (name_quoted) {
                ++args;
            }
            while (*args != '\0' && (name_quoted ? *args != '"' : (*args != ' ' && *args != '\t'))) {
                if (t + 1 >= Dos::kMaxPath) {
                    return false;
                }
                target[t++] = *args++;
            }
            if (name_quoted && *args == '"') {
                ++args;
            }
            target[t] = '\0';
            if (t == 0) {
                return false;
            }
            continue;
        }
        if (n + 1 >= sizeof clean) {
            return false;
        }
        clean[n++] = c;
        ++args;
    }
    clean[n] = '\0';
    return true;
}

// Runs a command line in the current process, or as a background CLI
// process when asynch is true. False when the command is not found or
// could not be loaded; rc is its return code otherwise.
bool DosOps::run_command_line(Dos& d, Bus& b, u32 command, u32 input, u32 output, bool asynch,
                              u32& rc) {
    rc = 0xFFFFFFFF;
    char line[Dos::kMaxArgs + 1];
    if (command == 0 || !b.string(command, line, sizeof line)) {
        return false;
    }
    char word[kMaxName];
    const char* s = line;
    while (*s == ' ' || *s == '\t') {
        ++s;
    }
    u32 w = 0;
    while (*s != '\0' && *s != ' ' && *s != '\t' && w + 1 < sizeof word) {
        word[w++] = *s++;
    }
    word[w] = '\0';
    while (*s == ' ' || *s == '\t') {
        ++s;
    }
    if (word[0] == '\0') {
        return false;
    }
    // The new shell reads its own window; the window and FROM script
    // the arguments may name are left to the shell's defaults.
    if ((same_name(word, w, "NEWSHELL") || same_name(word, w, "NEWCLI")) &&
        d.new_shell_ != nullptr) {
        rc = d.new_shell_(d.new_shell_ctx_) ? 0u : 20u;
        return true;
    }
    char clean[Dos::kMaxArgs + 1];
    char redirect_in[Dos::kMaxPath];
    char redirect_out[Dos::kMaxPath];
    bool append = false;
    if (!asynch && split_redirects(s, clean, redirect_in, redirect_out, append)) {
        s = clean;
    } else {
        redirect_in[0] = '\0';
        redirect_out[0] = '\0';
    }
    if (same_name(word, w, "RESIDENT")) {
        if (only_blanks(s)) {
            u32 opened = 0;
            if (redirect_out[0] != '\0') {
                opened = d.open_redirection(redirect_out, true, append);
                if (opened == 0) {
                    return false;
                }
            }
            const u32 target =
                opened != 0 ? opened
                            : output != 0 ? output : b.r32(d.cur().process + pr_COS);
            ResidentOut out{d, target};
            d.list_residents(&write_resident_line, &out);
            if (opened != 0) {
                d.close_redirection(opened);
            }
            rc = 0;
            return true;
        }
        rc = d.resident_command(s);
        return true;
    }
    if ((same_name(word, w, "AVAIL") || same_name(word, w, "C:AVAIL")) &&
        !d.has_resident("Avail")) {
        u32 opened_in = 0;
        u32 opened_out = 0;
        if (redirect_in[0] != '\0') {
            opened_in = d.open_redirection(redirect_in, false, false);
            if (opened_in == 0) {
                return false;
            }
            input = opened_in;
        }
        if (redirect_out[0] != '\0') {
            opened_out = d.open_redirection(redirect_out, true, append);
            if (opened_out == 0) {
                d.close_redirection(opened_in);
                return false;
            }
            output = opened_out;
        }
        const u32 out_fh = output != 0 ? output : b.r32(d.cur().process + pr_COS);
        const u32 in_fh = input != 0 ? input : b.r32(d.cur().process + pr_CIS);
        AvailIoState state{d, out_fh, in_fh};
        AvailIo io;
        io.ctx = &state;
        io.write = &write_avail_text;
        io.read_line = &read_avail_line;
        rc = run_avail(d, *d.exec_, s, io);
        d.close_redirection(opened_in);
        d.close_redirection(opened_out);
        return true;
    }
    char path[Dos::kMaxPath];
    const bool found = d.find_command(word, path, sizeof path, d.cur().process);
    const u32 seglist = found ? d.load_seg(path) : 0;
    if (seglist == 0) {
        tell_of_command(d, b, output, FailureText::cannot_run(word, found));
        tell_of_command(d, b, output, FailureText::failed(word, kCannotRunCode));
        d.set_last_error(found ? ERROR_FILE_NOT_OBJECT : ERROR_OBJECT_NOT_FOUND);
        // The shell that was to run it is what gives the code: one in the
        // background has it for itself.
        rc = asynch ? 0 : kCannotRunCode;
        return false;
    }
    u32 opened_in = 0;
    u32 opened_out = 0;
    if (redirect_in[0] != '\0') {
        opened_in = d.open_redirection(redirect_in, false, false);
        if (opened_in == 0) {
            d.unload_seg(seglist);
            return false;
        }
        input = opened_in;
    }
    if (redirect_out[0] != '\0') {
        opened_out = d.open_redirection(redirect_out, true, append);
        if (opened_out == 0) {
            d.close_redirection(opened_in);
            d.unload_seg(seglist);
            return false;
        }
        output = opened_out;
    }
    if (asynch) {
        Dos::NewProcess spec{};
        spec.name = path;
        spec.seglist = seglist;
        spec.free_seglist = true;
        spec.stack_bytes = Dos::kStackBytes;
        spec.input = input;
        spec.output = output;
        spec.close_input = input == 0;
        spec.close_output = output == 0;
        spec.args = s;
        spec.command_name = path;
        spec.cli = true;
        spec.home_dir = DosOps::program_dir_lock(d, b, path, d.cur().process);
        u32 process = 0;
        u32 cli = 0;
        if (!d.spawn_process(spec, process, cli)) {
            DosOps::free_user_lock(d, spec.home_dir);
            d.unload_seg(seglist);
            return false;
        }
        rc = 0;
        return true;
    }
    rc = run_seg(d, b, seglist, s, length_of(s), input, output,
                 d.stack_size_of(d.cur()));
    d.unload_seg(seglist);
    d.close_redirection(opened_in);
    d.close_redirection(opened_out);
    return true;
}

// Writes the line to the output of a command that System or Execute ran.
void DosOps::tell_of_command(Dos& d, Bus& b, u32 output, const FailureText& text) {
    const u32 to = output != 0 ? output : b.r32(d.cur().process + pr_COS);
    FailureText line = text;
    line.end_line();
    if (to != 0) {
        d.write_handle(to, reinterpret_cast<const u8*>(line.text()), line.length());
    }
}

void DosOps::system_tag_list(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    SysTags t{};
    if (!read_sys_tags(b, m.cpu.d[2], t)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    u32 rc = 0xFFFFFFFF;
    const u32 command = m.cpu.d[1];
    const bool ran = run_command_line(d, b, command, t.input, t.output, t.asynch, rc);
    char line[Dos::kMaxArgs + 1];
    if (ran && !t.asynch && static_cast<i32>(rc) >= static_cast<i32>(kDefaultFailLevel) &&
        b.string(command, line, sizeof line)) {
        const u32 error = d.last_error(d.cur().process);
        tell_of_command(d, b, t.output, FailureText::failed(line, rc));
        d.set_last_error(error);
    }
    native::set_result(m, rc);
}

void DosOps::execute_native(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 rc = 0;
    const bool ran = run_command_line(d, b, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], false, rc);
    native::set_result(m, ran ? DOSTRUE : 0);
}

void DosOps::cleanup_command(Dos& d, u32 process, u32 saved_current_dir, u32 saved_dir_serial,
                             u32 saved_home_dir, u32 saved_cis, u32 saved_cos, u32 owner) {
    // A command that unlocked the directory it was started in, as 1.x CD
    // does, leaves the one it changed to in its place.
    if (saved_dir_serial != 0 && lock_serial(d, saved_current_dir) != saved_dir_serial) {
        u32 now = 0;
        d.m_->mem.read32(process + pr_CurrentDir, now);
        saved_current_dir = find_lock_slot(d, now) != nullptr ? now : 0;
    }
    d.m_->mem.write32(process + pr_CurrentDir, saved_current_dir);
    u32 cur_cis = 0;
    if (d.m_->mem.read32(process + pr_CIS, cur_cis)) {
        const i64 slot = handle_slot(d, cur_cis);
        if (slot > static_cast<i64>(kConsoleOut) && d.files_[slot].owner == owner) {
            d.m_->mem.write32(process + pr_CIS, saved_cis);
        }
    }
    u32 cur_cos = 0;
    if (d.m_->mem.read32(process + pr_COS, cur_cos)) {
        const i64 slot = handle_slot(d, cur_cos);
        if (slot > static_cast<i64>(kConsoleOut) && d.files_[slot].owner == owner) {
            d.m_->mem.write32(process + pr_COS, saved_cos);
        }
    }
    d.anchors_.remove_if([&d, owner](Dos::AnchorSlot& a) {
        if (a.owner != owner) {
            return false;
        }
        release_anchor_slot(d, a);
        return true;
    });
    for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
        if (d.files_[i].stream != Dos::Stream::Closed && d.files_[i].owner == owner) {
            release_entry(d, d.files_[i].entry);
            close_slot(d, i);
        }
    }
    for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
        if (d.lock_slots_[i].used && d.lock_slots_[i].owner == owner &&
            DosOps::lock_bptr(d, i) != saved_current_dir &&
            DosOps::lock_bptr(d, i) != saved_home_dir) {
            release_entry(d, d.lock_slots_[i].entry);
            d.lock_slots_[i].used = false;
            d.lock_slots_[i].owner = 0;
            d.lock_slots_[i].exclusive = false;
        }
    }
}

void DosOps::free_paths(Dos& d, Dos::ProcContext& p) {
    for (u32 i = 0; i < p.path_count && i < Dos::kMaxPathDirs; ++i) {
        free_user_lock(d, p.path_locks[i]);
        if (p.path_nodes[i] != 0) {
            d.exec_->free_mem(p.path_nodes[i], kPathNodeBytes);
        }
    }
    p.path_count = 0;
}

u8 Dos::console_for_process(u32 process) const { return context_for(process).console; }

void Dos::set_context_error(const ProcContext& p, u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, code);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, code);
    }
}

u32 Dos::task_array_at(u32 cli) const {
    return cli_blocks_[(cli - 1) / kClisPerBlock] + ((cli - 1) % kClisPerBlock + 1) * 4;
}

u32 Dos::stack_size_of(const ProcContext& p) const {
    return p.stack_bytes != 0 ? p.stack_bytes : kStackBytes;
}

Dos::ProcContext* Dos::claim_process() {
    u32 index = 1;
    while (index < procs_.size() && (procs_[index].used || procs_[index].claimed)) {
        ++index;
    }
    // The index has room for every place, so a claimed one needs no more.
    if (!procs_.reserve(index) || !proc_index_.reserve(procs_.size())) {
        DosOps::log_no_memory_for("process");
        return nullptr;
    }
    ProcContext& p = procs_[index];
    p = ProcContext{};
    p.index = index;
    p.claimed = true;
    return &p;
}

u32 Dos::claim_cli_number() {
    // Number 1, bit 0, is the boot shell's.
    u32 word = 0;
    while (word < cli_used_.size() && cli_used_[word] == ~u64{0}) {
        ++word;
    }
    const u32 bit =
        word < cli_used_.size() ? static_cast<u32>(__builtin_ctzll(~cli_used_[word])) : 0;
    const u32 number = word * 64 + bit + 1;
    bool room = word < cli_used_.size() || cli_used_.push_back(0);
    // A number past the last block's brings the next block with it, which
    // goes at the end of rn_CliList and stays.
    while (room && (number - 1) / kClisPerBlock >= cli_blocks_.size()) {
        constexpr u32 kBytes = kCliNodeBytes + kTaskArrayEntries * 4;
        const u32 node = cli_blocks_.reserve(cli_blocks_.size() + 1)
                             ? exec_->raw_alloc(kBytes, MEMF_PUBLIC | MEMF_CLEAR)
                             : 0;
        room = node != 0;
        if (room) {
            Bus b(*m_);
            const u32 array = node + kCliNodeBytes;
            b.w32(node + kCliNodeFirst, cli_blocks_.size() * kClisPerBlock + 1);
            b.w32(node + kCliNodeArray, array);
            b.w32(array, kClisPerBlock);
            // Programs walk the list under Forbid.
            const ForbidScope forbidding(*exec_);
            const u32 list = root_ + rn_CliList;
            const u32 last = b.r32(list + MLH_TAILPRED);
            b.w32(node + LN_SUCC, list + MLH_TAIL);
            b.w32(node + LN_PRED, last);
            b.w32(last + LN_SUCC, node);
            b.w32(list + MLH_TAILPRED, node);
            (void)cli_blocks_.push_back(array);
        }
    }
    if (!room) {
        LogLine().text("dos: no memory for CLI number ").dec(number).send();
        return 0;
    }
    cli_used_[word] |= u64{1} << bit;
    return number;
}

void Dos::note_command_stack(ProcContext& p, u32 stack, u32 bytes) {
    if (p.command_stack_count < kCommandStacks) {
        p.command_stacks[p.command_stack_count] = stack;
        p.command_stack_bytes[p.command_stack_count] = bytes;
        ++p.command_stack_count;
    }
}

void Dos::forget_command_stack(ProcContext& p, u32 stack) {
    for (u32 i = p.command_stack_count; i-- > 0;) {
        if (p.command_stacks[i] == stack) {
            for (u32 j = i + 1; j < p.command_stack_count; ++j) {
                p.command_stacks[j - 1] = p.command_stacks[j];
                p.command_stack_bytes[j - 1] = p.command_stack_bytes[j];
            }
            --p.command_stack_count;
            return;
        }
    }
}

void Dos::release_process(ProcContext& p) {
    if (p.used) {
        proc_index_.erase(p.process, p.index);
    }
    if (p.cli_number != 0) {
        cli_used_[(p.cli_number - 1) / 64] &= ~(u64{1} << (p.cli_number - 1) % 64);
    }
    const u32 index = p.index;
    p = ProcContext{};
    p.index = index;
}

u32 Dos::open_nil(u32 owner) {
    if (m_ == nullptr) {
        return 0;
    }
    const i64 slot = DosOps::free_handle(*this);
    if (slot < 0) {
        DosOps::log_no_memory_for("file handle");
        return 0;
    }
    Bus b(*m_);
    DosOps::open_slot(*this, static_cast<u32>(slot),
                      DosOps::make_file_slot(Stream::Nil, DirEntry{}, "", owner));
    DosOps::init_handle(*this, b, static_cast<u32>(slot), false);
    if (!b.ok()) {
        DosOps::close_slot(*this, static_cast<u32>(slot));
        return 0;
    }
    return DosOps::handle_bptr(*this, static_cast<u32>(slot));
}

bool Dos::open_console_handles(u8 console, u32& in_fh, u32& out_fh) {
    in_fh = 0;
    out_fh = 0;
    if (m_ == nullptr || console >= kConsoleSlots) {
        return false;
    }
    u32 slots[2] = {};
    Bus b(*m_);
    for (u32 found = 0; found < 2; ++found) {
        const i64 slot = DosOps::free_handle(*this);
        if (slot < 0) {
            DosOps::log_no_memory_for("file handle");
            if (found != 0) {
                DosOps::close_slot(*this, slots[0]);
            }
            return false;
        }
        slots[found] = static_cast<u32>(slot);
        DosOps::open_slot(*this, slots[found],
                          DosOps::make_file_slot(Stream::Console, DirEntry{}, "", 0, false,
                                                 console));
        DosOps::init_handle(*this, b, slots[found], true);
    }
    if (!b.ok()) {
        for (u32 slot : slots) {
            DosOps::close_handle(*this, DosOps::handle_bptr(*this, slot));
        }
        return false;
    }
    in_fh = DosOps::handle_bptr(*this, slots[0]);
    out_fh = DosOps::handle_bptr(*this, slots[1]);
    return true;
}

void Dos::defer_free(u32 at, u32 bytes) {
    if (deferred_.size() >= kMaxDeferred) {
        LogLine().text("dos: deferred free list full").send();
        return;
    }
    deferred_.push_back(DeferredFree{at, bytes});
}

void Dos::drain_deferred() {
    // A patch on FreeMem may defer more frees.
    std::vector<DeferredFree> due;
    due.swap(deferred_);
    for (const DeferredFree& entry : due) {
        if (exec_ != nullptr && entry.addr != 0) {
            exec_->free_mem(entry.addr, entry.bytes);
        }
    }
}

bool Dos::build_process(const NewProcess& spec, u32& process_out, u32& cli_number) {
    process_out = 0;
    cli_number = 0;
    if (m_ == nullptr) {
        return false;
    }
    ProcContext* const claimed = claim_process();
    if (claimed == nullptr) {
        set_context_error(cur(), ERROR_NO_FREE_STORE);
        return false;
    }
    ProcContext& p = *claimed;
    const u32 index = p.index;
    u32 cli = 0;
    if (spec.cli && spec.numbered) {
        cli = claim_cli_number();
        if (cli == 0) {
            release_process(p);
            set_context_error(cur(), ERROR_NO_FREE_STORE);
            return false;
        }
        p.cli_number = cli;
    }
    const char* name = spec.name != nullptr ? spec.name : "";
    const char* args = spec.args != nullptr ? spec.args : "";
    const u32 stack_bytes = spec.stack_bytes < 1024 ? 1024 : spec.stack_bytes;
    const u32 name_len = length_of(name);
    const u32 args_off = align4(pr_SIZEOF + name_len + 1);
    const u32 process_bytes = args_off + kMaxArgs + 2;
    constexpr u32 kCliBlockBytes = cli_SIZEOF + 4 * 260;
    Bus b(*m_);
    ProcContext& parent = spec.parent != 0 ? context_for(spec.parent) : cur();
    const u32 parent_cli = b.r32(parent.process + pr_CLI);
    const u32 parent_dir = b.r32(parent.process + pr_CurrentDir);
    const u32 parent_home = b.r32(parent.process + pr_HomeDir);
    const u32 parent_cos = b.r32(parent.process + pr_COS);
    p.console = spec.console != kNoConsole ? spec.console : parent.console;
    u32 process = exec_->alloc_mem(process_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 cli_at = spec.cli ? exec_->alloc_mem(kCliBlockBytes, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    u32 stack = exec_->alloc_mem(stack_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 input = spec.input;
    u32 output = spec.output;
    u32 current_dir = spec.current_dir;
    u32 home_dir = spec.home_dir;
    bool close_input = spec.close_input;
    bool close_output = spec.close_output;
    u32 created_input = 0;
    u32 created_console_in = 0;
    u32 created_console_out = 0;
    // Whether it is memory that the making of the process ran out of.
    bool no_memory = false;
    bool has_vars = false;  // pr_LocalVars is a list
    auto rollback = [&]() -> bool {
        if (has_vars) {
            DosOps::free_local_vars(*this, b, process);
        }
        if (created_input != 0) {
            DosOps::close_handle(*this, created_input);
        }
        if (created_console_in != 0) {
            DosOps::close_handle(*this, created_console_in);
        }
        if (created_console_out != 0) {
            DosOps::close_handle(*this, created_console_out);
        }
        DosOps::free_paths(*this, p);
        if (spec.current_dir == 0 && current_dir != 0) {
            DosOps::free_user_lock(*this, current_dir);
        }
        if (spec.home_dir == 0 && home_dir != 0) {
            DosOps::free_user_lock(*this, home_dir);
        }
        if (stack != 0) {
            exec_->free_mem(stack, stack_bytes);
        }
        if (cli_at != 0) {
            exec_->free_mem(cli_at, kCliBlockBytes);
        }
        if (process != 0) {
            exec_->free_mem(process, process_bytes);
        }
        release_process(p);
        if (no_memory) {
            set_context_error(cur(), ERROR_NO_FREE_STORE);
        }
        return false;
    };
    if (process == 0 || (spec.cli && cli_at == 0) || stack == 0) {
        no_memory = true;
        return rollback();
    }
    put_string(b, process + pr_SIZEOF, name);
    const u32 args_at = process + args_off;
    u32 length = length_of(args);
    if (length > kMaxArgs) {
        return rollback();
    }
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
        b.w8(args_at + i, static_cast<u8>(args[i]));
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length] = '\n';
        b.w8(args_at + length, '\n');
        ++length;
    }
    b.w8(args_at + length, 0);
    p.input[length] = '\0';
    p.input_length = length;
    p.input_pos = 0;
    if (spec.console != kNoConsole) {
        u32 console_in = 0;
        u32 console_out = 0;
        if (!open_console_handles(spec.console, console_in, console_out)) {
            no_memory = true;
            return rollback();
        }
        created_console_in = console_in;
        created_console_out = console_out;
        input = console_in;
        output = console_out;
        close_input = true;
        close_output = true;
    }
    if (input == 0) {
        created_input = open_nil(0);
        input = created_input;
        close_input = true;
        if (input == 0) {
            no_memory = true;
            return rollback();
        }
    }
    if (output == 0) {
        output = parent_cos;
        close_output = false;
    }
    for (u32 i = 0; i < parent.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(*this, parent.path_locks[i]);
        if (slot < 0) {
            continue;
        }
        const Dos::LockSlot& l = lock_slots_[slot];
        u32 lock_bptr = 0;
        if (!DosOps::alloc_user_lock(*this, b, l.path, l.entry, SHARED_LOCK, lock_bptr, 0)) {
            return rollback();
        }
        const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            DosOps::free_user_lock(*this, lock_bptr);
            no_memory = true;
            return rollback();
        }
        b.w32(node, 0);
        b.w32(node + 4, lock_bptr);
        p.path_locks[p.path_count] = lock_bptr;
        p.path_nodes[p.path_count] = node;
        ++p.path_count;
    }
    for (u32 i = 0; i + 1 < p.path_count; ++i) {
        b.w32(p.path_nodes[i], p.path_nodes[i + 1] >> 2);
    }
    if (current_dir == 0 && parent_dir != 0 && !spec.boot_dir) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_dir);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, current_dir,
                                     0)) {
            current_dir = 0;
        }
    }
    if (home_dir == 0 && parent_home != 0) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_home);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, home_dir,
                                     0)) {
            home_dir = 0;
        }
    }

    b.w8(process + LN_TYPE, NT_PROCESS);
    b.w8(process + LN_PRI, static_cast<u8>(spec.priority));
    b.w32(process + LN_NAME, process + pr_SIZEOF);
    const u32 port = process + pr_MsgPort;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + MP_FLAGS, PA_SIGNAL);
    b.w8(port + MP_SIGBIT, SIGB_DOS);
    b.w32(port + MP_SIGTASK, process);
    new_list(b, port + MP_MSGLIST);
    b.w32(process + pr_TaskNum, cli);
    b.w32(process + pr_StackSize, stack_bytes);
    DosOps::bcpl_fill_process(*this, b, process);
    b.w32(process + pr_StackBase, (stack + stack_bytes) >> 2);
    b.w32(process + TC_SPLOWER, stack);
    b.w32(process + TC_SPUPPER, stack + stack_bytes);
    b.w32(process + pr_Result2, 0);
    b.w32(process + pr_CurrentDir, current_dir);
    b.w32(process + pr_HomeDir, home_dir);
    b.w32(process + pr_CIS, input);
    b.w32(process + pr_COS, output);
    b.w32(process + pr_FileSystemTask, port_[boot_vol_]);
    b.w32(process + pr_CLI, cli_at >> 2);
    new_list(b, process + pr_LocalVars);
    has_vars = b.ok();
    if (spec.copy_vars && parent.process != 0 &&
        !DosOps::copy_local_vars(*this, b, parent.process, process)) {
        no_memory = true;
        return rollback();
    }
    b.w32(process + pr_Arguments, args_at);
    const u32 top = stack + stack_bytes;
    b.w32(top - 4, stack_bytes);
    b.w32(process + pr_ReturnAddr, top - 4);
    b.w32(process + TC_SPREG, top - 4);

    char set_text[260];
    char prompt_text[260];
    char command_text[260];
    set_text[0] = '\0';
    copy_cstr(prompt_text, kPrompt, sizeof prompt_text);
    copy_cstr(command_text, spec.command_name != nullptr ? spec.command_name : "",
              sizeof command_text);
    if (cli_at != 0) {
        if (parent_cli != 0) {
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_SetName), set_text,
                                    sizeof set_text);
            char parent_prompt[260];
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_Prompt), parent_prompt,
                                    sizeof parent_prompt);
            if (parent_prompt[0] != '\0') {
                copy_cstr(prompt_text, parent_prompt, sizeof prompt_text);
            }
        }
        const u32 set_name_at = cli_at + cli_SIZEOF;
        const u32 prompt_at = set_name_at + 260;
        const u32 command_name_at = prompt_at + 260;
        const u32 command_file_at = command_name_at + 260;
        put_bstr(b, set_name_at, set_text, 255);
        put_bstr(b, prompt_at, prompt_text, 255);
        put_bstr(b, command_name_at, command_text, 255);
        put_bstr(b, command_file_at, "", 0);
        b.w32(cli_at + cli_Result2, 0);
        b.w32(cli_at + cli_SetName, set_name_at >> 2);
        b.w32(cli_at + cli_CommandDir, p.path_count != 0 ? p.path_nodes[0] >> 2 : 0);
        b.w32(cli_at + cli_ReturnCode, 0);
        b.w32(cli_at + cli_CommandName, command_name_at >> 2);
        b.w32(cli_at + cli_FailLevel, kFailLevel);
        b.w32(cli_at + cli_Prompt, prompt_at >> 2);
        b.w32(cli_at + cli_StandardInput, input);
        b.w32(cli_at + cli_CurrentInput, input);
        b.w32(cli_at + cli_CommandFile, command_file_at >> 2);
        b.w32(cli_at + cli_Interactive, spec.interactive ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_Background, spec.background ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_CurrentOutput, output);
        b.w32(cli_at + cli_DefaultStack, stack_bytes / 4);
        b.w32(cli_at + cli_StandardOutput, output);
        // The command owns its code while cli_Module holds it, so a program
        // can hand it to a process it starts by clearing the field.
        b.w32(cli_at + cli_Module, spec.free_seglist ? spec.seglist : 0);
        p.command_name = command_name_at;
        p.prompt = prompt_at;
        p.set_name = set_name_at;
    }
    if (!b.ok()) {
        return rollback();
    }

    const u32 entry = spec.entry != 0 ? spec.entry
                                     : (spec.seglist != 0 ? (spec.seglist << 2) + 4 : 0);
    if (spec.start && entry == 0) {
        return rollback();
    }
    p.used = true;
    p.process = process;
    (void)proc_index_.add(process, index);
    p.cli = cli_at;
    p.args = args_at;
    p.stack = stack;
    p.running = spec.start;
    p.exited = false;
    p.bcpl_called = false;
    p.command_task = 0;
    p.start_in = input;
    p.start_out = output;
    p.exit_code = 0;
    p.seglist = spec.seglist;
    p.free_seglist = spec.free_seglist;
    p.first_link = spec.seglist != 0 ? b.r32(spec.seglist << 2) : 0;
    p.cli_number = cli;
    p.process_bytes = process_bytes;
    p.cli_bytes = spec.cli ? kCliBlockBytes : 0;
    p.stack_bytes = stack_bytes;
    p.in_handle = input;
    p.out_handle = output;
    p.close_input = close_input;
    p.close_output = close_output;
    p.shell_console = spec.console != kNoConsole;
    m_->cpu.d[0] = length;
    m_->cpu.a[0] = args_at;
    // A process that does not own its seglist and runs no ROM resident's
    // code shares its starter's code, so it ends with the command that
    // started it.
    const bool detached =
        spec.seglist != 0 && (spec.free_seglist || exec_->in_rom_resident(spec.seglist << 2));
    if (spec.start && exec_->spawn(process, entry, 0, detached) == 0) {
        no_memory = true;
        return rollback();
    }
    // A process with code of its own is a program of its own; one that
    // shares its starter's code belongs to the starter's program.
    if (spec.start && spec.seglist != 0) {
        exec_->begin_program(process, spec.seglist, detached);
    }

    // A handle handed over with its close flag becomes the new process's, so
    // the parent's command cleanup leaves it open.
    auto take_handle = [&](u32 handle, bool close) {
        if (handle == 0 || !close) {
            return;
        }
        const i64 slot = DosOps::handle_slot(*this, handle);
        if (slot > static_cast<i64>(kConsoleOut)) {
            files_[slot].owner = index + 1;
        }
    };
    if (spec.console == kNoConsole) {
        take_handle(spec.input, close_input);
        take_handle(spec.output, close_output);
    }
    if (spec.current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, spec.current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    } else if (current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (home_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, home_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (cli != 0) {
        b.w32(task_array_at(cli), port);
    }
    process_out = process;
    cli_number = cli;
    return b.ok();
}

bool Dos::spawn_process(const NewProcess& spec, u32& process, u32& cli_number) {
    return build_process(spec, process, cli_number);
}

bool Dos::create_shell_process(u8 console, u32& process, u32& cli_number, u32 opener) {
    process = 0;
    cli_number = 0;
    if (m_ == nullptr || console >= kMaxConsoles || procs_.size() == 0 ||
        procs_[0].process == 0) {
        return false;
    }
    NewProcess spec{};
    spec.name = "HombreShell";
    spec.stack_bytes = kStackBytes;
    spec.args = "";
    spec.command_name = "HombreShell";
    spec.cli = true;
    spec.console = console;
    spec.start = false;
    spec.interactive = true;
    spec.background = false;
    spec.parent = opener != 0 ? opener : procs_[0].process;
    if (!build_process(spec, process, cli_number)) {
        return false;
    }
    if (opener != 0 && context_for(opener).cli != 0) {
        Bus b(*m_);
        const u32 from = context_for(opener).cli;
        const u32 to = context_for(process).cli;
        b.w32(to + cli_FailLevel, b.r32(from + cli_FailLevel));
        b.w32(to + cli_DefaultStack, b.r32(from + cli_DefaultStack));
    }
    return true;
}

bool Dos::create_link_process(u32& process) {
    process = 0;
    if (m_ == nullptr || procs_.size() == 0 || procs_[0].process == 0) {
        return false;
    }
    NewProcess spec{};
    spec.name = "DevLink";
    spec.stack_bytes = kStackBytes;
    spec.args = "";
    spec.command_name = "DevLink";
    spec.cli = true;
    spec.numbered = false;
    spec.console = static_cast<u8>(kLinkConsole);
    spec.start = false;
    spec.interactive = false;
    spec.background = false;
    spec.parent = procs_[0].process;
    u32 cli_number = 0;
    return build_process(spec, process, cli_number);
}

void Dos::process_ended(u32 task, bool self) {
    if (m_ == nullptr) {
        return;
    }
    drain_deferred();
    const i32 found = proc_index_.find(task);
    if (found <= 0) {
        return;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    Bus b(*m_);
    char name[kMaxName];
    name[0] = '\0';
    const u32 name_at = b.r32(p.process + LN_NAME);
    if (name_at != 0) {
        b.string(name_at, name, sizeof name);
    }
    u32 rc = 0;
    if (p.exited) {
        rc = p.exit_code;
    } else if (self) {
        rc = m_->cpu.d[0];
    }
    if (p.cli_number != 0) {
        LogLine().text("dos: CLI ").dec(p.cli_number).text(" ended, returned ").dec(rc).send();
    } else {
        LogLine().text("dos: process ").text(name).text(" ended, returned ").dec(rc).send();
    }
    u32 current_dir = 0;
    u32 home_dir = 0;
    u32 cis = 0;
    u32 cos = 0;
    m_->mem.read32(p.process + pr_CurrentDir, current_dir);
    m_->mem.read32(p.process + pr_HomeDir, home_dir);
    m_->mem.read32(p.process + pr_CIS, cis);
    m_->mem.read32(p.process + pr_COS, cos);
    DosOps::cleanup_command(*this, p.process, current_dir,
                            DosOps::lock_serial(*this, current_dir), home_dir, cis, cos,
                            index + 1);
    // The owner goes to the next process in this slot.
    DosOps::end_args_of(*this, index + 1, !self);
    // cleanup_command keeps the process's current directory and home
    // directory locks for this: they go only if the process owns them.
    const i64 dir_slot = DosOps::lock_slot(*this, current_dir);
    if (dir_slot >= 0 && lock_slots_[dir_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, current_dir);
    }
    // The home directory lock belongs to the process and goes with it.
    const i64 home_slot = DosOps::lock_slot(*this, home_dir);
    if (home_slot >= 0 && lock_slots_[home_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, home_dir);
    }
    // A shell's console handles live as long as a process still uses them as
    // its pr_CIS or pr_COS; the close passes to that process.
    auto other_user = [&](u32 handle, bool& as_input) -> ProcContext* {
        as_input = false;
        for (u32 i = 0; i < procs_.size(); ++i) {
            ProcContext& q = procs_[i];
            if (i == index || !q.used) {
                continue;
            }
            u32 q_in = 0;
            u32 q_out = 0;
            m_->mem.read32(q.process + pr_CIS, q_in);
            m_->mem.read32(q.process + pr_COS, q_out);
            if (q_in == handle) {
                as_input = true;
                return &q;
            }
            if (q_out == handle) {
                return &q;
            }
        }
        return nullptr;
    };
    auto pass_on = [&](u32 handle) {
        bool as_input = false;
        ProcContext* user = p.shell_console ? other_user(handle, as_input) : nullptr;
        if (user == nullptr) {
            return false;
        }
        if (as_input) {
            user->close_input = true;
        } else {
            user->close_output = true;
        }
        return true;
    };
    if (p.close_input && p.in_handle != 0 && !pass_on(p.in_handle)) {
        DosOps::close_handle(*this, p.in_handle);
    }
    if (p.close_output && p.out_handle != 0 && !pass_on(p.out_handle)) {
        DosOps::close_handle(*this, p.out_handle);
    }
    DosOps::free_paths(*this, p);
    DosOps::free_local_vars(*this, b, p.process);
    if (p.free_seglist && p.seglist != 0) {
        // A command that put another seglist in cli_Module, or cut the link
        // out of its first segment, keeps that code for the processes it
        // started: only what cli_Module still holds is unloaded.
        u32 module = p.seglist;
        u32 link_now = p.first_link;
        if (p.cli_bytes != 0) {
            m_->mem.read32(p.cli + cli_Module, module);
            m_->mem.read32(p.seglist << 2, link_now);
            if (module != p.seglist || link_now != p.first_link) {
                exec_->detach_tasks_of(p.process);
            }
            if (link_now != p.first_link && module == p.seglist) {
                module = 0;
            }
        }
        if (module != 0) {
            DosOps::unload(*this, module);
        }
    }
    if (p.cli_number != 0) {
        b.w32(task_array_at(p.cli_number), 0);
    }
    if (p.cli_bytes != 0) {
        exec_->free_mem(p.cli, p.cli_bytes);
    }
    // The stacks of the commands it was running when it was removed.
    for (u32 i = 0; i < p.command_stack_count; ++i) {
        if (self) {
            defer_free(p.command_stacks[i], p.command_stack_bytes[i]);
        } else {
            exec_->free_mem(p.command_stacks[i], p.command_stack_bytes[i]);
        }
    }
    p.command_stack_count = 0;
    if (p.stack_bytes != 0) {
        if (self) {
            defer_free(p.stack, p.stack_bytes);
        } else {
            exec_->free_mem(p.stack, p.stack_bytes);
        }
    }
    if (p.process_bytes != 0) {
        if (self) {
            defer_free(p.process, p.process_bytes);
        } else {
            exec_->free_mem(p.process, p.process_bytes);
        }
    }
    release_process(p);
}

u32 Dos::start_background(const char* path, const char* args) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return 0;
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        return 0;
    }
    const u32 input = open_nil(0);
    if (input == 0) {
        unload_seg(seglist);
        return 0;
    }
    // The output of the shell that starts it, shared: the shell keeps it
    // open after the process ends.
    u32 output = 0;
    if (cur().process != 0) {
        m_->mem.read32(cur().process + pr_COS, output);
    }
    NewProcess spec{};
    spec.name = path;
    spec.seglist = seglist;
    spec.free_seglist = true;
    spec.stack_bytes = kStackBytes;
    spec.input = input;
    spec.output = output;
    spec.close_input = true;
    spec.close_output = false;
    spec.args = args;
    spec.command_name = path;
    spec.cli = true;
    Bus b(*m_);
    spec.home_dir = DosOps::program_dir_lock(*this, b, path, cur().process);
    u32 process = 0;
    u32 cli = 0;
    if (!spawn_process(spec, process, cli)) {
        DosOps::free_user_lock(*this, spec.home_dir);
        close_redirection(input);
        unload_seg(seglist);
        return 0;
    }
    (void)process;
    return cli;
}

bool Dos::create_native_process(const char* name, u32 stack_bytes, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.stack_bytes = stack_bytes;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

bool Dos::create_program_process(const char* name, u32 seglist, u32 stack_bytes,
                                 u32 home_dir, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.seglist = seglist;
    spec.free_seglist = false;
    spec.stack_bytes = stack_bytes;
    spec.boot_dir = true;
    spec.home_dir = home_dir;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

void Dos::end_process(u32 process) {
    if (m_ != nullptr && process != 0) {
        process_ended(process, false);
    }
}

bool Dos::run_command(const char* path, const char* args, u32& result, u64 max_blocks) {
    return run_command_in(procs_[0].process, path, args, result, max_blocks);
}

bool Dos::run_command_in(u32 process, const char* path, const char* args, u32& result,
                         u64 max_blocks, u32 input, u32 output) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return false;
    }
    const i32 found = proc_index_.find(process);
    if (found < 0) {
        LogLine().text("dos: ").text(path).text(" for an unknown process ").hex(process).send();
        return false;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    if (p.running) {
        LogLine().text("dos: ").text(path).text(" started while a command runs").send();
        return false;
    }
    if (p.cli == 0) {
        LogLine().text("dos: ").text(path).text(" in a process with no CLI").send();
        return false;
    }
    // A shell process runs its own commands from its own task. Only the
    // boot task's command comes from the kernel, which sets that task.
    if (index != 0 && exec_->this_task() != p.process) {
        LogLine().text("dos: ").text(path).text(" started outside its process").send();
        return false;
    }
    u32 length = 0;
    while (args[length] != '\0') {
        if (++length > kMaxArgs) {
            LogLine().text("dos: the argument line of ").text(path).text(" is longer than ")
                .dec(kMaxArgs).text(" bytes").send();
            return false;
        }
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        LogLine().text("dos: cannot load ").text(path).send();
        return false;
    }

    // The argument line ends in a newline, as the shell passes it.
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length++] = '\n';
    }
    p.input_length = length;
    p.input_pos = 0;

    Bus b(*m_);
    // A CLI whose STACK asks for more than the process's own stack has the
    // command run on a stack of that size, as RunCommand gives one, with
    // the task's bounds and pr_StackSize set to it while it runs.
    const u32 wanted = b.r32(p.cli + cli_DefaultStack);
    u32 stack = p.stack;
    u32 stack_bytes = kStackBytes;
    u32 own_stack = 0;
    if (wanted > kStackBytes / 4 && wanted <= kMaxStackBytes / 4) {
        stack_bytes = wanted * 4;
        own_stack = exec_->alloc_mem(stack_bytes, MEMF_PUBLIC);
        if (own_stack == 0) {
            LogLine().text("dos: no memory for a stack of ").dec(stack_bytes)
                .text(" bytes for ").text(path).send();
            set_context_error(p, ERROR_NO_FREE_STORE);
            unload_seg(seglist);
            return false;
        }
        stack = own_stack;
        note_command_stack(p, own_stack, stack_bytes);
    }
    for (u32 i = 0; i < length; ++i) {
        b.w8(p.args + i, static_cast<u8>(p.input[i]));
    }
    b.w8(p.args + length, 0);
    put_bstr(b, p.command_name, path, 255);
    b.w32(p.cli + cli_CommandName, p.command_name >> 2);
    b.w32(p.cli + cli_Module, seglist);
    // The link out of the first segment, to see whether the program cut its
    // seglist to keep the rest of its code after it returns.
    const u32 first_link = b.r32(seglist << 2);
    b.w32(p.cli + cli_ReturnCode, 0);
    b.w32(p.process + pr_Result2, 0);
    b.w32(p.process + pr_Arguments, p.args);

    // The stack: its size at 4(SP), which pr_ReturnAddr points at, and the
    // return address call_guest pushes at (SP).
    const u32 saved_lower = b.r32(p.process + TC_SPLOWER);
    const u32 saved_upper = b.r32(p.process + TC_SPUPPER);
    const u32 saved_stack_size = b.r32(p.process + pr_StackSize);
    const u32 top = stack + stack_bytes;
    b.w32(top - 4, stack_bytes);
    b.w32(p.process + pr_ReturnAddr, top - 4);
    b.w32(p.process + TC_SPREG, top - 8);
    if (own_stack != 0) {
        b.w32(p.process + TC_SPLOWER, stack);
        b.w32(p.process + TC_SPUPPER, top);
        b.w32(p.process + pr_StackSize, stack_bytes);
    }
    const u32 saved_current_dir = b.r32(p.process + pr_CurrentDir);
    const u32 saved_dir_serial = DosOps::lock_serial(*this, saved_current_dir);
    const u32 saved_cis = b.r32(p.process + pr_CIS);
    const u32 saved_cos = b.r32(p.process + pr_COS);
    const u32 saved_home_dir = b.r32(p.process + pr_HomeDir);
    if (!b.ok()) {
        if (own_stack != 0) {
            forget_command_stack(p, own_stack);
            exec_->free_mem(own_stack, stack_bytes);
        }
        unload_seg(seglist);
        return false;
    }
    if (input != 0) {
        b.w32(p.process + pr_CIS, input);
    }
    if (output != 0) {
        b.w32(p.process + pr_COS, output);
    }
    p.start_in = input != 0 ? input : saved_cis;
    p.start_out = output != 0 ? output : saved_cos;
    // PROGDIR: is the directory the program was loaded from. Its lock is
    // the command's, so that the cleanup of the command, or of a process
    // removed while it runs, frees it.
    const u32 home_dir = DosOps::program_dir_lock(*this, b, path, p.process);
    if (const i64 slot = DosOps::lock_slot(*this, home_dir); home_dir != 0 && slot >= 0) {
        lock_slots_[slot].owner = index + 1;
    }
    b.w32(p.process + pr_HomeDir, home_dir);
    CpuState& cpu = m_->cpu;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = 0;
        cpu.a[i] = 0;
    }
    cpu.fpu = {};
    cpu.d[0] = length;
    cpu.d[2] = stack_bytes;  // as RunCommand leaves it
    cpu.a[0] = p.args;
    DosOps::bcpl_entry_registers(*this, cpu, stack);
    cpu.a[7] = top - 4;
    if (index == 0) {
        exec_->set_this_task(p.process);
    }

    // The command is a program of its own, which the caller ends with
    // Exec::end_program once all it left is cleaned up.
    exec_->begin_program(p.process, seglist, true);
    p.running = true;
    p.exited = false;
    const GuestRun guest(*exec_);
    const ExitReason why = m_->jit->call_guest((seglist << 2) + 4, max_blocks);
    // A process another processor removed is cleaned up already, its
    // command's stack with it, and its memory and context may be another's
    // by now.
    if (exec_->leave_if_removed()) {
        return false;
    }
    p.running = false;
    // A command that entered supervisor mode leaves it with its stacks: the
    // next one starts on one A7 in user mode, as a fresh task does.
    exec_->end_banked_stacks();
    // Nor is an exception its last floating-point instruction left taken in
    // the code that cleans up after it.
    m_->cpu.fpu = {};
    // The process is back on its own stack: what runs in it from here on
    // does not touch the command's, which goes at the end.
    if (own_stack != 0) {
        const u32 own_top = p.stack + kStackBytes;
        m_->mem.write32(p.process + TC_SPLOWER, saved_lower);
        m_->mem.write32(p.process + TC_SPUPPER, saved_upper);
        m_->mem.write32(p.process + pr_StackSize, saved_stack_size);
        m_->mem.write32(p.process + TC_SPREG, own_top - 8);
        m_->mem.write32(p.process + pr_ReturnAddr, own_top - 4);
        m_->mem.write32(own_top - 4, kStackBytes);
        m_->cpu.a[7] = own_top - 4;
    }
    DosOps::bcpl_command_ended(*this, p, true);
    // What the program locked and did not give back goes before its end is
    // seen to, which may wait for the same locks.
    exec_->release_program_locks(p.process);
    // A program that put another seglist in cli_Module, or cut the link out
    // of its first segment, keeps that code for the processes it started:
    // they outlive it, and only what cli_Module still holds is unloaded.
    u32 module = seglist;
    m_->mem.read32(p.cli + cli_Module, module);
    u32 link_now = first_link;
    m_->mem.read32(seglist << 2, link_now);
    const bool detached = module != seglist || link_now != first_link;
    if (detached) {
        exec_->detach_tasks_of(p.process);
    }
    // Ending the boot task's children and restoring its nest counts switches
    // back to the boot task, which is the kernel's call and no shell's.
    if (index == 0 && exec_->scheduler().current() == 0) {
        exec_->end_child_tasks();
        exec_->reset_nest_counts();
    }
    exec_->end_tasks_of(p.process);
    // The Interrupts the command put in ExecBase's IntVects go before its
    // code does, as nothing may call them after.
    exec_->give_back_vectors_of(p.process);
    exec_->reset_task_state(p.process);
    DosOps::cleanup_command(*this, p.process, saved_current_dir, saved_dir_serial,
                            saved_home_dir, saved_cis, saved_cos, index + 1);
    // A command that did not end by itself, as one the system monitor ended,
    // never reaches its FreeArgs. One whose processes outlive it may have
    // handed them its arguments.
    const bool ended_by_itself =
        why == ExitReason::Returned || (why == ExitReason::Halt && p.exited);
    DosOps::end_args_of(*this, index + 1, !ended_by_itself && !detached);
    if (input != 0) {
        m_->mem.write32(p.process + pr_CIS, saved_cis);
    }
    if (output != 0) {
        m_->mem.write32(p.process + pr_COS, saved_cos);
    }
    // cleanup_command freed the command's PROGDIR: lock with its others.
    m_->mem.write32(p.process + pr_HomeDir, saved_home_dir);
    drain_deferred();
    bool ok = false;
    if (why == ExitReason::Returned) {
        result = cpu.d[0];
        ok = true;
    } else if (why == ExitReason::Halt && p.exited) {
        result = p.exit_code;
        cpu.exit = ExitReason::None;
        ok = true;
    } else {
        LogLine().text("dos: ").text(path).text(" ended with ").text(exit_reason_name(why)).send();
    }
    p.exited = false;
    p.input_length = 0;
    p.input_pos = 0;
    m_->mem.write32(p.cli + cli_Module, 0);
    if (ok) {
        m_->mem.write32(p.cli + cli_ReturnCode, result);
        u32 io_err = 0;
        m_->mem.read32(p.process + pr_Result2, io_err);
        m_->mem.write32(p.cli + cli_Result2, io_err);
    }
    if (own_stack != 0) {
        forget_command_stack(p, own_stack);
        exec_->free_mem(own_stack, stack_bytes);
    }
    unload_seg(module);
    return ok;
}

bool Dos::target_runs(u32 process) const {
    if (exec_ == nullptr || exec_->this_task() == 0) {
        return false;
    }
    const u32 task = exec_->this_task();
    if (process == 0) {
        return task == procs_[0].process;
    }
    return proc_index_.find(process) >= 0 && task == process;
}

}
