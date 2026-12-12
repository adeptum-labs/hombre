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

namespace hombre {

namespace {

// Ends the run unless it has ended already.
void end_run(Machine& m, ExitReason why) {
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.exit = why;
    }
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

// A BCPL command's initial A5 points at this: its startup jumps through
// A5 before it does anything else, and there is no BCPL runtime here.
// The command ends with a message and return code 5, a warning, so that
// a script such as a Startup-Sequence goes on past it.
void DosOps::bcpl_program(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Dos::ProcContext& p = d.cur();
    Bus b(m);
    char name[kMaxName];
    read_cli_bstr_host(b, p.process, cli_CommandName, name, sizeof name);
    if (name[0] == '\0') {
        copy_cstr(name, "program", sizeof name);
    }
    constexpr char kSuffix[] = " is a BCPL program, which is not supported";
    char line[kMaxName + sizeof kSuffix];
    u32 at = 0;
    for (u32 i = 0; name[i] != '\0' && at + 1 < sizeof line; ++i) {
        line[at++] = name[i];
    }
    for (u32 i = 0; kSuffix[i] != '\0' && at + 1 < sizeof line; ++i) {
        line[at++] = kSuffix[i];
    }
    line[at] = '\0';
    LogLine().text("dos: ").text(line).send();
    const Dos::ConsoleBinding& c = d.consoles_[d.console_for_process(p.process)];
    if (c.write != nullptr) {
        c.write(c.write_ctx, reinterpret_cast<const u8*>(line), at);
        const u8 newline = '\n';
        c.write(c.write_ctx, &newline, 1);
    }
    p.exited = p.running;
    p.exit_code = 5;
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.d[0] = static_cast<u32>(p.exit_code);
    }
    end_run(m, ExitReason::Halt);
}

// --- loading ---------------------------------------------------------------

void DosOps::unload(Dos& d, u32 seglist) {
    const GuestMemory& mem = d.m_->mem;
    // Code a library vector jumps into (SetFunction) stays loaded, as
    // the program that patched it left it.
    {
        u32 at = seglist;
        for (u32 n = 0; at != 0 && n < kMaxHunks; ++n) {
            const u64 link = native::guest_address(*d.m_, at << 2);
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                break;
            }
            if (d.exec_->function_set_within(static_cast<u32>(link - 4),
                                             static_cast<u32>(link - 4) + size)) {
                LogLine().text("dos: seglist ").hex(seglist)
                    .text(" kept loaded, a library vector jumps into it").send();
                return;
            }
            at = next;
        }
    }
    u32 bptr = seglist;
    for (u32 n = 0; bptr != 0; ++n) {
        if (n == kMaxHunks) {
            LogLine().text("dos: unloaded only the first ").dec(kMaxHunks)
                .text(" segments of seglist ").hex(seglist).send();
            break;
        }
        // The seglist may come from the guest: the link goes through
        // the address mask as the 68000's would.
        const u64 link = native::guest_address(*d.m_, bptr << 2);
        u32 size = 0;
        u32 next = 0;
        if (link < 4 || link + 4 > mem.ram_size ||
            !mem.read32(static_cast<u32>(link - 4), size) ||
            !mem.read32(static_cast<u32>(link), next)) {
            break;
        }
        d.exec_->free_mem(static_cast<u32>(link - 4), size);
        bptr = next;
    }
    d.m_->jit->flush();
}

void DosOps::load_seg_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        native::set_result(m, 0);
        return;
    }
    const u32 seglist = d.load_seg_body(name);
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

// The next item of the tag list at item that is no control tag: TAG_IGNORE
// is passed over, TAG_MORE continues at the list in its ti_Data, TAG_SKIP
// passes over itself and ti_Data more items, and TAG_DONE or a null list
// ends it. item is left after the item returned.
u32 DosOps::next_tag(Bus& b, u32& item, u32& budget) {
    for (; budget != 0; --budget) {
        if (item == 0) {
            return 0;
        }
        const u32 tag = b.r32(item + ti_Tag);
        if (!b.ok()) {
            return 0;
        }
        switch (tag) {
        case TAG_DONE:
            return 0;
        case TAG_IGNORE:
            item += ti_SIZEOF;
            break;
        case TAG_MORE:
            item = b.r32(item + ti_Data);
            break;
        case TAG_SKIP:
            item += ti_SIZEOF * (b.r32(item + ti_Data) + 1);
            break;
        default: {
            const u32 found = item;
            item += ti_SIZEOF;
            --budget;
            return found;
        }
        }
    }
    return 0;
}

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
};

bool DosOps::read_proc_tags(Bus& b, u32 list, ProcTags& t) {
    u32 item = list;
    u32 budget = Utility::kMaxTagItems;
    for (;;) {
        const u32 found = next_tag(b, item, budget);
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
        default: break;
        }
    }
}

bool DosOps::read_sys_tags(Bus& b, u32 list, SysTags& t) {
    u32 item = list;
    u32 budget = Utility::kMaxTagItems;
    for (;;) {
        const u32 found = next_tag(b, item, budget);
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
    p.running = true;
    p.exited = false;
    p.exit_code = 0;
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
    cpu.d[0] = n;
    cpu.a[0] = p.args;
    // A BCPL command's first jump through A5 reaches the unsupported
    // stub; other programs never look at its initial value.
    cpu.a[5] = d.bcpl_stub_;
    cpu.a[7] = top - 4;
    const GuestRun guest(*d.exec_);
    // The command goes on as its caller's code does, preempted and without
    // the system's lock, unless something needs that held. A task with no
    // Process of its own runs it on the boot Process's state, which it has
    // to put back before that Process's own task goes on with it.
    const bool open = p.process == d.exec_->this_task() && d.exec_->may_open_run();
    const ExitReason why = d.m_->jit->call_guest((seglist << 2) + 4, ~0ull, open);
    // As after a command of run_command_in: the context may be another's.
    if (d.exec_->leave_if_removed()) {
        return 0xFFFFFFFF;
    }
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
    if (same_name(word, w, "RESIDENT")) {
        rc = d.resident_command(s);
        return true;
    }
    // The new shell reads its own window; the window and FROM script
    // the arguments may name are left to the shell's defaults.
    if (same_name(word, w, "NEWSHELL") && d.new_shell_ != nullptr) {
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
    char path[Dos::kMaxPath];
    if (!d.find_command(word, path, sizeof path, d.cur().process)) {
        return false;
    }
    const u32 seglist = d.load_seg(path);
    if (seglist == 0) {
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

void DosOps::system_tag_list(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    SysTags t{};
    if (!read_sys_tags(b, m.cpu.d[2], t)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    u32 rc = 0xFFFFFFFF;
    run_command_line(d, b, m.cpu.d[1], t.input, t.output, t.asynch, rc);
    native::set_result(m, rc);
}

void DosOps::execute_native(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 rc = 0;
    const bool ran = run_command_line(d, b, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], false, rc);
    native::set_result(m, ran ? DOSTRUE : 0);
}

void DosOps::cleanup_command(Dos& d, u32 process, u32 saved_current_dir, u32 saved_home_dir,
                             u32 saved_cis, u32 saved_cos, u32 owner) {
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
    constexpr u32 kPathNodeBytes = 8;
    for (u32 i = 0; i < p.path_count && i < Dos::kMaxPathDirs; ++i) {
        free_user_lock(d, p.path_locks[i]);
        if (p.path_nodes[i] != 0) {
            d.exec_->free_mem(p.path_nodes[i], kPathNodeBytes);
        }
    }
    p.path_count = 0;
}

}
