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

#include "exec_internal.hpp"

namespace hombre {

using namespace exec_detail;

namespace {

void add_head(Bus& b, u32 list, u32 node) {
    const u32 head = b.r32(list + LH_HEAD);
    b.w32(node + LN_SUCC, head);
    b.w32(node + LN_PRED, list + LH_HEAD);
    b.w32(head + LN_PRED, node);
    b.w32(list + LH_HEAD, node);
}

// Inserts node after pred; a null pred means at the head, the tail
// sentinel as pred (its ln_Succ is null) at the tail.
void insert(Bus& b, u32 list, u32 node, u32 pred) {
    if (pred == 0) {
        add_head(b, list, node);
        return;
    }
    const u32 succ = b.r32(pred + LN_SUCC);
    if (!b.ok()) {
        return;
    }
    if (succ == 0) {
        add_tail(b, list, node);
        return;
    }
    b.w32(node + LN_SUCC, succ);
    b.w32(node + LN_PRED, pred);
    b.w32(succ + LN_PRED, node);
    b.w32(pred + LN_SUCC, node);
}

// What AttnFlags says of the processor: each one's flag comes with those of
// the ones before it. A 68040 has a floating-point unit of its own, which with
// what its support software adds does all a 68882 does.
constexpr u16 attn_flags(CpuModel model) {
    switch (model) {
    case CpuModel::M68020: return AFF_68010 | AFF_68020;
    case CpuModel::M68040:
        return AFF_68010 | AFF_68020 | AFF_68030 | AFF_68040 | AFF_68881 | AFF_68882 | AFF_FPU40;
    default: return 0;
    }
}

// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
constexpr u32 kIntCoper = 4;

constexpr u32 kLowestFree = 0x408;  // past the Jit's Halt and Returned stubs
// exec's vector table spans every negative d16(A6) displacement, so a call
// to any vector exec does not implement reaches the unimplemented native.
constexpr u32 kExecNegSize = 32768;
constexpr u32 kExecStrings = 104;
constexpr u32 kExecBlock = kExecNegSize + SYSBASESIZE + kExecStrings;
constexpr char kExecName[] = "exec.library";
constexpr char kExecIdString[] = "exec 60.1 (Hombre)\r\n";
constexpr char kChipName[] = "chip memory";
constexpr char kFastName[] = "expansion memory";
constexpr u8 kFastPriority = 0;

// Whether a host of several processors gives every service they need, and
// the caller is the first of them.
bool serves_several(const TaskHost& h) {
    return h.create != nullptr && h.switch_to != nullptr && h.destroy != nullptr &&
           h.core != nullptr && h.core_count != nullptr && h.kick != nullptr &&
           h.halt != nullptr && h.serialize != nullptr && h.relax != nullptr &&
           h.core(h.ctx) == 0;
}

// --- list helpers --------------------------------------------------------

u32 rem_head(Bus& b, u32 list) {
    const u32 head = b.r32(list + LH_HEAD);
    const u32 succ = b.r32(head + LN_SUCC);
    if (!b.ok() || succ == 0) {
        return 0;  // the head is the tail sentinel: empty
    }
    b.w32(list + LH_HEAD, succ);
    b.w32(succ + LN_PRED, list + LH_HEAD);
    return head;
}

u32 rem_tail(Bus& b, u32 list) {
    const u32 last = b.r32(list + LH_TAILPRED);
    const u32 pred = b.r32(last + LN_PRED);
    if (!b.ok() || pred == 0) {
        return 0;  // the last node is the head sentinel: empty
    }
    b.w32(list + LH_TAILPRED, pred);
    b.w32(pred + LN_SUCC, list + LH_TAIL);
    return last;
}

// --- 68000 calls ---------------------------------------------------------

// Where RawDoFmt sends its characters: the buffer in A3, or the 68000
// routine in A2 called with the character in D0 and A3 as it left it.
struct FormatOutput {
    Exec& exec;
    u32& depth;
    Bus& bus;
    u32 proc;
    u32 data;

    bool put(u32 c) {
        if (proc == 0) {
            bus.w8(data, c);
            ++data;
            return bus.ok();
        }
        const GuestRun guest(exec);
        GuestCall call(depth, bus);
        CpuState& cpu = bus.machine().cpu;
        cpu.d[0] = c & 0xFF;
        cpu.a[3] = data;
        if (!call.run(proc)) {
            return false;
        }
        data = call.a3();
        return true;
    }
};

}

// --- vectors exec itself fills -------------------------------------------

void ExecOps::unimplemented(void* ctx, Machine& m) {
    const Exec::LibraryInfo& info = *static_cast<const Exec::LibraryInfo*>(ctx);
    // Reached through the stub SetFunction made of a vector, the call is
    // that vector's.
    const u32 at = info.exec->vector_of_stub(m.cpu.pc - 2);
    LogLine().stem(info.name).text(": unimplemented LVO -").dec(info.base - at).send();
    m.cpu.pc = at;
    m.cpu.trap_number = 10;
    end_run(m, ExitReason::Unimplemented);
}

void ExecOps::lib_open(void*, Machine& m) {
    Bus b(m);
    const u32 lib = m.cpu.a[6];
    b.w16(lib + LIB_OPENCNT, b.r16(lib + LIB_OPENCNT) + 1);
    b.w8(lib + LIB_FLAGS, b.r8(lib + LIB_FLAGS) & ~LIBF_DELEXP);
    native::set_result(m, lib);
}

void ExecOps::lib_close(void*, Machine& m) {
    Bus b(m);
    const u32 lib = m.cpu.a[6];
    const u32 count = b.r16(lib + LIB_OPENCNT);
    if (count != 0) {
        b.w16(lib + LIB_OPENCNT, count - 1);
    }
    native::set_result(m, 0);
}

// GetCC: what MOVE SR,D0 gives a 68000 program, with the system byte
// left out: the condition codes in the low word of D0, which is all
// that changes.
void ExecOps::get_cc(void*, Machine& m) {
    m.cpu.d[0] = (m.cpu.d[0] & 0xFFFF0000u) | (m.cpu.sr & 0xFFu);
}

// SetSR: the condition codes change and the old register comes back in
// D0. The supervisor bit and the interrupt level stay as the kernel has
// them: a caller that switched either would only lock itself out of
// privileged instructions or belie the level translated code sees. The
// trace bit is not modelled either, so it stays too. Bits 5 to 7 are no
// 68000 bits.
void ExecOps::set_sr(void*, Machine& m) {
    const u32 old = m.cpu.sr;
    const u32 change = m.cpu.d[1] & 0x1F;
    m.cpu.sr = static_cast<u16>((old & ~change) | (m.cpu.d[0] & change));
    m.cpu.d[0] = old;
}

// Debug: there is no ROMWack to run, so only the call is noted.
void ExecOps::debug(void*, Machine& m) {
    LogLine().text("exec: Debug ").hex(m.cpu.d[0]).send();
}

// Supervisor: the function at A5 runs as the handler of an exception the
// model takes: in supervisor mode with T clear, and on A7 the frame of
// the caller's SR and its return address, so that its RTE goes back to
// the caller with that SR. That is a 68000's 6-byte frame; a 68020's
// answer is format 0 with vector 8, 8 bytes. Called in supervisor mode,
// it is the same. Called in user mode, the frame lies on the task's
// supervisor stack, which exec gives it the first time, and the call's
// return address comes off the caller's stack, which USP then holds; a
// frame that would go below that supervisor stack ends the run as the
// privilege violation exec could not deliver. Called in supervisor
// mode, or by a task no supervisor stack could be had for, the frame
// takes the return address's place on the caller's stack and reaches
// below it, and one that would go below the task's stack, or below the
// supervisor stack when A7 is on it, ends the run the same way. The
// registers are the function's to use and to give back. A function at
// an odd address or outside memory ends it at the fetch, as on a 68000.
void ExecOps::supervisor(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    CpuState& cpu = m.cpu;
    Bus b(m);
    const u32 sp = cpu.a[7];
    const bool from_user = (cpu.sr & 0x2000) == 0;
    const u32 was_banked = cpu.banked;
    const u32 was_ssp = cpu.ssp;
    if (from_user) {
        (void)e.bank_stacks(cpu);
    }
    const bool banked = cpu.banked != 0 && from_user;
    const CpuModel model = exception_model(m);
    // The size of a format 0 frame, which the pc it stacks does not change.
    const u32 frame_bytes = m68k::exception_frame(model, 0, 0, 8, 0).bytes;
    // The frame replaces the return address and reaches below it.
    const u32 frame_at = banked ? cpu.ssp - frame_bytes : sp + 4 - frame_bytes;
    bool full = banked ? e.overflows_supervisor_stack(cpu.ssp, frame_bytes)
                       : e.overflows_supervisor_stack(sp + 4, frame_bytes);
    if (e.task_ != 0 && !banked) {
        const u32 lower = b.r32(e.task_ + TC_SPLOWER);
        const u32 upper = b.r32(e.task_ + TC_SPUPPER);
        full = full || (b.ok() && sp >= lower && sp <= upper && frame_at < lower);
    }
    if (full) {
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        cpu.trap_number = 8;
        end_run(m, ExitReason::Privilege);
        return;
    }
    const u32 caller = b.r32(sp);
    const m68k::ExceptionFrame frame = m68k::exception_frame(model, cpu.sr, caller, 8, 0);
    stack_frame(b, frame_at, frame);
    if (!b.ok() || m.jit == nullptr) {
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return;
    }
    const u16 sr = cpu.sr;
    if ((sr & 0x2000) == 0) {
        cpu.usp = sp + 4;
    }
    const u32 usp = cpu.usp;
    cpu.a[7] = frame_at;
    cpu.sr = static_cast<u16>((sr | 0x2000) & ~0xC000);
    if (!m.jit->continue_at(cpu.a[5])) {
        // Not from 68000 code: there is no caller to come back to.
        cpu.a[7] = sp;
        cpu.usp = usp;
        cpu.sr = sr;
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        end_run(m, ExitReason::Unimplemented);
    }
}

// SuperState: supervisor mode on the caller's stack. The stack the
// caller is on is the one it goes on with in supervisor mode, and USP
// holds it as the caller has it once the call is over, as after
// Supervisor. What comes back for UserState is the task's supervisor
// stack pointer, at the top of the stack exec gives it the first time;
// the caller's stack where none could be had. Never 0, which tells a
// caller that was in supervisor mode already. Called in supervisor
// mode, it changes nothing and gives 0.
void ExecOps::super_state(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    CpuState& cpu = m.cpu;
    if ((cpu.sr & 0x2000) != 0) {
        native::set_result(m, 0);
        return;
    }
    const u32 stack = cpu.a[7] + 4;
    const u32 system = e.bank_stacks(cpu) && cpu.ssp != 0 ? cpu.ssp : stack;
    cpu.usp = stack;
    cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0xC000);
    native::set_result(m, system);
}

// UserState: back to user mode on the stack the caller is on, with the
// interrupt level and condition codes as they are. The system stack in
// D0 becomes the supervisor stack pointer. Called in user mode, which
// the autodoc forbids, it leaves the state alone.
void ExecOps::user_state(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    CpuState& cpu = m.cpu;
    if ((cpu.sr & 0x2000) == 0) {
        if (!e.user_state_logged_) {
            e.user_state_logged_ = true;
            LogLine().text("exec: UserState in user mode").send();
        }
        return;
    }
    cpu.usp = cpu.a[7] + 4;
    cpu.sr = static_cast<u16>(cpu.sr & ~0x2000);
    // With banked stacks the caller goes on on the stack it is on.
    if (cpu.banked != 0 && cpu.d[0] != 0) {
        cpu.ssp = cpu.d[0];
    }
}

// StackSwap: the task's stack bounds and A7 trade places with the
// StackSwapStruct at A0. The return address is taken off the old stack
// first, so the call returns on the new one, and the struct keeps the
// pointer as the caller has it once the call is over: the same struct
// swaps back. Called in supervisor mode it swaps the supervisor stack
// pointer alike. As documented, no bound is checked. A null struct, one
// the 68000 could not read, and a pointer it could not push on end the
// run at the call with nothing changed. The lock every native holds
// keeps the scheduler and the other processors from seeing the task
// half swapped.
void ExecOps::stack_swap(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    CpuState& cpu = m.cpu;
    Bus b(m);
    const u32 swap = cpu.a[0];
    if (native::guest_address(m, swap) == 0) {
        fault_null(b);
        return;
    }
    const u32 lower = b.r32(swap + STK_LOWER);
    const u32 upper = b.r32(swap + STK_UPPER);
    const u32 pointer = b.r32(swap + STK_POINTER);
    b.r32(pointer - 4);  // where the caller pushes next
    const u32 caller = b.r32(cpu.a[7]);
    const u32 old_lower = e.task_ != 0 ? b.r32(e.task_ + TC_SPLOWER) : 0;
    const u32 old_upper = e.task_ != 0 ? b.r32(e.task_ + TC_SPUPPER) : 0;
    // Not from 68000 code: there is no stack of the caller's to swap.
    if (!b.ok() || m.jit == nullptr || !m.jit->can_continue()) {
        return;
    }
    b.w32(swap + STK_LOWER, old_lower);
    b.w32(swap + STK_UPPER, old_upper);
    b.w32(swap + STK_POINTER, cpu.a[7] + 4);
    if (e.task_ != 0) {
        b.w32(e.task_ + TC_SPLOWER, lower);
        b.w32(e.task_ + TC_SPUPPER, upper);
    }
    if (b.ok()) {
        cpu.a[7] = pointer;
        m.jit->continue_at(caller);
    }
}

// --- lists ---------------------------------------------------------------

void ExecOps::insert_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    insert(b, m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]);
}

void ExecOps::add_head_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    add_head(b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::add_tail_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    add_tail(b, m.cpu.a[0], m.cpu.a[1]);
}

// NewMinList: a MinList is the three pointers of a List, with no type.
void ExecOps::new_min_list(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    const u32 list = m.cpu.a[0];
    if (list == 0) {
        fault_null(b);
        return;
    }
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
}

void ExecOps::remove_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    remove(b, m.cpu.a[1]);
}

// --- resources -----------------------------------------------------------

// AddResource: the node at A1 goes on ResourceList by its priority.
void ExecOps::add_resource_lvo(void* ctx, Machine& m) {
    Bus b(m);
    enqueue(b, of(ctx).base_ + ResourceList, m.cpu.a[1]);
}

// RemResource: takes the node at A1 off ResourceList.
void ExecOps::rem_resource_lvo(void*, Machine& m) {
    Bus b(m);
    remove(b, m.cpu.a[1]);
}

// OpenResource: the resource named at A1 on ResourceList, or 0.
void ExecOps::open_resource_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const u32 name = m.cpu.a[1];
    const u32 found =
        name == 0 ? 0
                  : find_node(b, of(ctx).base_ + ResourceList,
                              [&](u32 n) { return b.equals(n, name); });
    native::set_result(m, found);
}

void ExecOps::rem_head_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    native::set_result(m, rem_head(b, m.cpu.a[0]));
}

void ExecOps::rem_tail_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    native::set_result(m, rem_tail(b, m.cpu.a[0]));
}

// SetIntVector(intNum D0, interrupt A1): the Interrupt's code and data
// become the handler of the interrupt, and D0 the Interrupt that had it.
// A null Interrupt leaves the interrupt without code. The system calls the
// handler when the chips ask for the interrupt, while the level's
// autovector is the system's own, and takes it off again when the task it
// belongs to ends: the task that set it, or the one that started the
// program whose code it is when interrupt code sets it.
void ExecOps::set_int_vector(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 line = m.cpu.d[0];
    if (line >= Exec::kIntVectors || e.base_ == 0) {
        native::set_result(m, 0);
        return;
    }
    Bus b(m);
    const u32 node = m.cpu.a[1];
    const u32 data = node != 0 ? b.r32(node + kIsData) : 0;
    const u32 code = node != 0 ? b.r32(node + kIsCode) : 0;
    if (!b.ok()) {
        return;
    }
    const u32 old = e.set_int_vector(line, data, code, node, e.vector_owner(code));
    e.wake_interrupts();
    native::set_result(m, old);
}

// AddIntServer(intNum D0, interrupt A1): the Interrupt joins the server
// chain of the interrupt by its priority. The vertical blank's chain is
// called once a frame and the copper's when it asks for its interrupt;
// nothing raises the others.
void ExecOps::add_int_server(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 num = m.cpu.d[0] & 0x1F;
    const u32 list = e.server_chain(num, true);
    if (list == 0) {
        return;
    }
    Bus b(m);
    enqueue(b, list, m.cpu.a[1]);
    if (!b.ok()) {
        return;
    }
    if (num == kIntVertb) {
        e.wake_vertb();
    } else if (num == kIntCoper) {
        e.update_vector_lines();
        e.set_copper_line(true);
    }
}

// RemIntServer(intNum D0, interrupt A1): takes the Interrupt off the
// chain. No server of the chain runs while it does.
void ExecOps::rem_int_server(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 num = m.cpu.d[0] & 0x1F;
    if (e.server_chain(num, false) == 0) {
        return;
    }
    Bus b(m);
    remove(b, m.cpu.a[1]);
    if (b.ok() && num == kIntCoper) {
        e.update_vector_lines();
        if (!e.server_chain_has_server(kIntCoper)) {
            e.set_copper_line(false);
        }
    }
}

// Cause: the Interrupt at A1 waits on the SoftInts list its priority
// truncates to, and runs once, highest first, as soon as interrupts
// allow: before the call returns when the caller is a task's code with
// them on.
void ExecOps::cause(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 node = native::guest_address(m, m.cpu.a[1]);
    if (node == 0) {
        fault_null(b);
        return;
    }
    if (!e.queue_softint(b, node)) {
        return;
    }
    if (e.at_open_native()) {
        e.run_softints();
    }
    // Held off by the caller's Disable, which a Wait may end with every
    // task waiting, or called where no task's code goes on, the vertical
    // blank task runs it unless an Enable or this dispatch comes first.
    // At level 1 or above the end of the handler lets it run.
    if (e.softint_pending_ && !e.softint_running_ && !e.servers_running_ &&
        (m.cpu.sr & 0x0700) == 0) {
        e.wake_vertb();
    }
}

void ExecOps::enqueue_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    enqueue(b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::find_name_node(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
    const u32 name = m.cpu.a[1];
    const u32 found =
        name == 0 ? 0 : find_node(b, m.cpu.a[0], [&](u32 n) { return b.equals(n, name); });
    native::set_result(m, found);
}

// --- RawDoFmt ------------------------------------------------------------

// Formats as native::raw_format describes. Each character goes to the
// routine in A2, or into the buffer in A3 when A2 is 0, the closing NUL
// too. D0 returns the data stream pointer past the last argument used.
void ExecOps::raw_do_fmt(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    u32 data = m.cpu.a[1];
    FormatOutput out{e, e.call_depth_, b, m.cpu.a[2], m.cpu.a[3]};
    if (native::raw_format(b, m.cpu.a[0], data, out) && out.put(0)) {
        native::set_result(m, data);
    }
}

namespace {

// The text a patched RawDoFmt has given so far: the block at kTextBlock,
// of kTextRoom bytes, holds the first kTextLength characters.
constexpr u32 kTextBlock = 0;
constexpr u32 kTextRoom = 4;
constexpr u32 kTextLength = 8;
constexpr u32 kCollectedText_SIZEOF = 12;
constexpr u32 kFirstTextRoom = 256;

}

// The character routine format_text gives a patched RawDoFmt: the character
// in D0 joins the text at A3, whose block doubles when it is full. Past the
// characters one format gives at most, or without memory, it is dropped.
void ExecOps::collect_character(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 text = m.cpu.a[3];
    const u32 length = b.r32(text + kTextLength);
    u32 room = b.r32(text + kTextRoom);
    u32 block = b.r32(text + kTextBlock);
    if (length >= room) {
        const u32 grown = b.ok() && room <= native::format_detail::kMaxOutput
                              ? e.raw_alloc(room * 2, MEMF_PUBLIC)
                              : 0;
        if (grown == 0) {
            return;
        }
        for (u32 i = 0; i < length; ++i) {
            b.w8(grown + i, b.r8(block + i));
        }
        e.raw_free(block, room);
        block = grown;
        room *= 2;
        b.w32(text + kTextBlock, block);
        b.w32(text + kTextRoom, room);
    }
    b.w8(block + length, m.cpu.d[0]);
    b.w32(text + kTextLength, length + 1);
}

namespace {

struct ExecFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr ExecFunction kExecFunctions[] = {
    {exec_lvo::Supervisor, ExecOps::supervisor, "Supervisor"},
    {exec_lvo::InitStruct, ExecOps::init_struct_lvo, "InitStruct"},
    {exec_lvo::MakeLibrary, ExecOps::make_library_lvo, "MakeLibrary"},
    {exec_lvo::MakeFunctions, ExecOps::make_functions_lvo, "MakeFunctions"},
    {exec_lvo::FindResident, ExecOps::find_resident_lvo, "FindResident"},
    {exec_lvo::InitResident, ExecOps::init_resident_lvo, "InitResident"},
    {exec_lvo::Disable, ExecOps::disable, "Disable"},
    {exec_lvo::Enable, ExecOps::enable, "Enable"},
    {exec_lvo::Forbid, ExecOps::forbid, "Forbid"},
    {exec_lvo::Permit, ExecOps::permit, "Permit"},
    {exec_lvo::SetSR, ExecOps::set_sr, "SetSR"},
    {exec_lvo::SuperState, ExecOps::super_state, "SuperState"},
    {exec_lvo::UserState, ExecOps::user_state, "UserState"},
    {exec_lvo::AllocMem, ExecOps::alloc_mem, "AllocMem"},
    {exec_lvo::FreeMem, ExecOps::free_mem, "FreeMem"},
    {exec_lvo::AllocAbs, ExecOps::alloc_abs, "AllocAbs"},
    {exec_lvo::Allocate, ExecOps::allocate, "Allocate"},
    {exec_lvo::Deallocate, ExecOps::deallocate, "Deallocate"},
    {exec_lvo::AvailMem, ExecOps::avail_mem, "AvailMem"},
    {exec_lvo::AllocEntry, ExecOps::alloc_entry, "AllocEntry"},
    {exec_lvo::FreeEntry, ExecOps::free_entry, "FreeEntry"},
    {exec_lvo::TypeOfMem, ExecOps::type_of_mem, "TypeOfMem"},
    {exec_lvo::Insert, ExecOps::insert_node, "Insert"},
    {exec_lvo::AddHead, ExecOps::add_head_node, "AddHead"},
    {exec_lvo::AddTail, ExecOps::add_tail_node, "AddTail"},
    {exec_lvo::Remove, ExecOps::remove_node, "Remove"},
    {exec_lvo::NewMinList, ExecOps::new_min_list, "NewMinList"},
    {exec_lvo::AllocPrivate, ExecOps::alloc_private, "AllocPrivate"},
    {exec_lvo::FreePrivate, ExecOps::free_private, "FreePrivate"},
    {exec_lvo::CreatePrivateStore, ExecOps::create_private_store, "CreatePrivateStore"},
    {exec_lvo::DeletePrivateStore, ExecOps::delete_private_store, "DeletePrivateStore"},
    {exec_lvo::MapPrivate, ExecOps::map_private, "MapPrivate"},
    {exec_lvo::UnmapPrivate, ExecOps::unmap_private, "UnmapPrivate"},
    {exec_lvo::PrivateInfo, ExecOps::private_info, "PrivateInfo"},
    {exec_lvo::RemHead, ExecOps::rem_head_node, "RemHead"},
    {exec_lvo::RemTail, ExecOps::rem_tail_node, "RemTail"},
    {exec_lvo::Enqueue, ExecOps::enqueue_node, "Enqueue"},
    {exec_lvo::SetIntVector, ExecOps::set_int_vector, "SetIntVector"},
    {exec_lvo::AddIntServer, ExecOps::add_int_server, "AddIntServer"},
    {exec_lvo::RemIntServer, ExecOps::rem_int_server, "RemIntServer"},
    {exec_lvo::Cause, ExecOps::cause, "Cause"},
    {exec_lvo::FindName, ExecOps::find_name_node, "FindName"},
    {exec_lvo::AddTask, ExecOps::add_task_lvo, "AddTask"},
    {exec_lvo::RemTask, ExecOps::rem_task_lvo, "RemTask"},
    {exec_lvo::FindTask, ExecOps::find_task, "FindTask"},
    {exec_lvo::SetTaskPri, ExecOps::set_task_pri_lvo, "SetTaskPri"},
    {exec_lvo::SetSignal, ExecOps::set_signal, "SetSignal"},
    {exec_lvo::Wait, ExecOps::wait, "Wait"},
    {exec_lvo::Signal, ExecOps::signal_lvo, "Signal"},
    {exec_lvo::AllocSignal, ExecOps::alloc_signal_lvo, "AllocSignal"},
    {exec_lvo::FreeSignal, ExecOps::free_signal_lvo, "FreeSignal"},
    {exec_lvo::AllocTrap, ExecOps::alloc_trap, "AllocTrap"},
    {exec_lvo::FreeTrap, ExecOps::free_trap, "FreeTrap"},
    {exec_lvo::AddPort, ExecOps::add_port_lvo, "AddPort"},
    {exec_lvo::RemPort, ExecOps::rem_port_lvo, "RemPort"},
    {exec_lvo::PutMsg, ExecOps::put_msg_lvo, "PutMsg"},
    {exec_lvo::GetMsg, ExecOps::get_msg_lvo, "GetMsg"},
    {exec_lvo::ReplyMsg, ExecOps::reply_msg_lvo, "ReplyMsg"},
    {exec_lvo::WaitPort, ExecOps::wait_port_lvo, "WaitPort"},
    {exec_lvo::FindPort, ExecOps::find_port_lvo, "FindPort"},
    {exec_lvo::AddLibrary, ExecOps::add_library_lvo, "AddLibrary"},
    {exec_lvo::RemLibrary, ExecOps::rem_library_lvo, "RemLibrary"},
    {exec_lvo::OldOpenLibrary, ExecOps::old_open_library, "OldOpenLibrary"},
    {exec_lvo::CloseLibrary, ExecOps::close_library, "CloseLibrary"},
    {exec_lvo::SumLibrary, ExecOps::sum_library_lvo, "SumLibrary"},
    {exec_lvo::SetFunction, ExecOps::set_function, "SetFunction"},
    {exec_lvo::Alert, ExecOps::alert, "Alert"},
    {exec_lvo::Debug, ExecOps::debug, "Debug"},
    {exec_lvo::AddDevice, ExecOps::add_device_lvo, "AddDevice"},
    {exec_lvo::RemDevice, ExecOps::rem_device_lvo, "RemDevice"},
    {exec_lvo::OpenDevice, ExecOps::open_device_lvo, "OpenDevice"},
    {exec_lvo::CloseDevice, ExecOps::close_device_lvo, "CloseDevice"},
    {exec_lvo::DoIO, ExecOps::do_io_lvo, "DoIO"},
    {exec_lvo::SendIO, ExecOps::send_io_lvo, "SendIO"},
    {exec_lvo::CheckIO, ExecOps::check_io_lvo, "CheckIO"},
    {exec_lvo::WaitIO, ExecOps::wait_io_lvo, "WaitIO"},
    {exec_lvo::AbortIO, ExecOps::abort_io_lvo, "AbortIO"},
    {exec_lvo::AddResource, ExecOps::add_resource_lvo, "AddResource"},
    {exec_lvo::RemResource, ExecOps::rem_resource_lvo, "RemResource"},
    {exec_lvo::OpenResource, ExecOps::open_resource_lvo, "OpenResource"},
    {exec_lvo::RawDoFmt, ExecOps::raw_do_fmt, "RawDoFmt"},
    {exec_lvo::GetCC, ExecOps::get_cc, "GetCC"},
    {exec_lvo::Procure, ExecOps::procure_lvo, "Procure"},
    {exec_lvo::Vacate, ExecOps::vacate_lvo, "Vacate"},
    {exec_lvo::OpenLibrary, ExecOps::open_library_lvo, "OpenLibrary"},
    {exec_lvo::InitSemaphore, ExecOps::init_semaphore_lvo, "InitSemaphore"},
    {exec_lvo::ObtainSemaphore, ExecOps::obtain_semaphore_lvo, "ObtainSemaphore"},
    {exec_lvo::ReleaseSemaphore, ExecOps::release_semaphore_lvo, "ReleaseSemaphore"},
    {exec_lvo::AttemptSemaphore, ExecOps::attempt_semaphore_lvo, "AttemptSemaphore"},
    {exec_lvo::ObtainSemaphoreList, ExecOps::obtain_semaphore_list_lvo, "ObtainSemaphoreList"},
    {exec_lvo::ReleaseSemaphoreList, ExecOps::release_semaphore_list_lvo, "ReleaseSemaphoreList"},
    {exec_lvo::FindSemaphore, ExecOps::find_semaphore_lvo, "FindSemaphore"},
    {exec_lvo::AddSemaphore, ExecOps::add_semaphore_lvo, "AddSemaphore"},
    {exec_lvo::RemSemaphore, ExecOps::rem_semaphore_lvo, "RemSemaphore"},
    {exec_lvo::SumKickData, ExecOps::sum_kick_data, "SumKickData"},
    {exec_lvo::AddMemList, ExecOps::add_mem_list_lvo, "AddMemList"},
    {exec_lvo::CopyMem, ExecOps::copy_mem, "CopyMem"},
    {exec_lvo::CopyMemQuick, ExecOps::copy_mem, "CopyMemQuick"},
    {exec_lvo::CacheClearU, ExecOps::cache_clear, "CacheClearU"},
    {exec_lvo::CacheClearE, ExecOps::cache_clear, "CacheClearE"},
    {exec_lvo::CacheControl, ExecOps::cache_control, "CacheControl"},
    {exec_lvo::ColdReboot, ExecOps::cold_reboot, "ColdReboot"},
    {exec_lvo::CreateIORequest, ExecOps::create_io_request_lvo, "CreateIORequest"},
    {exec_lvo::DeleteIORequest, ExecOps::delete_io_request_lvo, "DeleteIORequest"},
    {exec_lvo::CreateMsgPort, ExecOps::create_msg_port_lvo, "CreateMsgPort"},
    {exec_lvo::DeleteMsgPort, ExecOps::delete_msg_port_lvo, "DeleteMsgPort"},
    {exec_lvo::ObtainSemaphoreShared, ExecOps::obtain_semaphore_shared_lvo,
     "ObtainSemaphoreShared"},
    {exec_lvo::AllocVec, ExecOps::alloc_vec, "AllocVec"},
    {exec_lvo::FreeVec, ExecOps::free_vec, "FreeVec"},
    {exec_lvo::CreatePool, ExecOps::create_pool, "CreatePool"},
    {exec_lvo::DeletePool, ExecOps::delete_pool, "DeletePool"},
    {exec_lvo::AllocPooled, ExecOps::alloc_pooled, "AllocPooled"},
    {exec_lvo::FreePooled, ExecOps::free_pooled, "FreePooled"},
    {exec_lvo::AttemptSemaphoreShared, ExecOps::attempt_semaphore_shared_lvo,
     "AttemptSemaphoreShared"},
    {exec_lvo::StackSwap, ExecOps::stack_swap, "StackSwap"},
    {exec_lvo::CachePreDMA, ExecOps::cache_pre_dma, "CachePreDMA"},
    {exec_lvo::CachePostDMA, ExecOps::cache_post_dma, "CachePostDMA"},
    {exec_lvo::AddMemHandler, ExecOps::add_mem_handler, "AddMemHandler"},
    {exec_lvo::RemMemHandler, ExecOps::rem_mem_handler, "RemMemHandler"},
};

}

bool Exec::reserve_cores() {
    const TaskHost& host = task_host_;
    const u32 count =
        host.lock != nullptr && host.core_count != nullptr ? host.core_count(host.ctx) : 1;
    return sched_.reserve_cores(count) && own_contexts_.reserve(count) && shown_.reserve(count) &&
           running_.reserve(count) && pending_switch_.reserve(count) && kicks_.reserve(count) &&
           waiting_.reserve(count) && gate_waiters_.reserve(count) &&
           idle_cores_.reserve(count) && keeping_cores_.reserve(count) &&
           free_cores_.reserve(count) &&
           (host.lock == nullptr || host.lock->reserve(count));
}

bool Exec::init(Machine& m, u32 free_start, u32 chip_end, u32 fast_end) {
    // The task, the segment loader, the idle hook and the task host may be
    // set before init; reset the remaining state in place so the kernel
    // stack never holds a full Exec temporary.
    m_ = nullptr;
    base_ = 0;
    free_guard_ = nullptr;
    free_guard_ctx_ = nullptr;
    server_lists_ = 0;
    vertb_task_ = 0;
    vertb_stack_top_ = 0;
    vertb_frame_ = 0;
    interrupt_source_ = InterruptSource{};
    interrupt_task_ = 0;
    interrupt_stack_top_ = 0;
    interrupts_serving_ = 0;
    interrupts_asked_ = 0;
    for (VectorHold& hold : vector_holds_) {
        hold = VectorHold{};
    }
    chip_lines_ = ChipLines{};
    vector_lines_ = 0;
    stuck_lines_ = 0;
    stuck_writes_ = 0;
    for (Region& region : regions_) {
        region = Region{};
    }
    region_count_ = 0;
    free_start_ = 0;
    patches_.clear();
    retired_.clear();
    stub_count_ = 0;
    native_patch_count_ = 0;
    cache_bits_ = 0;
    sig_alloc_ = 0x0000FFFF;
    signals_ = 0;
    port_signals_ = 0;
    call_depth_ = 0;
    load_depth_ = 0;
    sched_busy_ = 0;
    switch_hold_ = 0;
    internal_calls_ = 0;
    for (u32& count : bypasses_) {
        count = 0;
    }
    open_id_ = 0;
    close_id_ = 0;
    expunge_id_ = 0;
    reserved_id_ = 0;
    task_exit_stub_ = 0;
    trap_stub_ = 0;
    collect_stub_ = 0;
    exception_declined_ = false;
    machine_owner_ = 0;
    poll_alone_ = false;
    off_first_wanted_ = 0;
    off_first_told_ = 0;
    servers_off_first_wanted_ = 0;
    servers_off_first_told_ = 0;
    server_tasks_told_[0] = 0;
    server_tasks_told_[1] = 0;
    if (!reserve_cores() || !sched_.init(0) || !tasks_.reserve(0)) {
        LogLine().text("exec: no memory for the task table").send();
        m_ = nullptr;
        return false;
    }
    tasks_.clear();
    sleep_head_ = -1;
    own_contexts_.for_each([](TaskContext& tc) {
        tc = TaskContext{};
        tc.run_state = m68k::Jit::RunState{~0ull, 0};
    });
    shown_count_ = 0;
    sem_queues_.clear();
    multi_ = false;
    pending_switch_.clear();
    kicks_.clear();
    idle_cores_.clear();
    keeping_cores_.clear();
    free_cores_.clear();
    moving_ = -1;
    waiting_.clear();
    gate_waiters_.clear();
    lock_stats_ = LockStats{};
    forbid_scopes_ = 0;
    mem_handler_runs_ = 0;
    mem_handler_walks_ = 0;
    mem_handler_at_ = 0;
    mem_handler_next_ = 0;
    for (ForbidGate& gate : forbid_gates_) {
        gate = ForbidGate{};
    }
    forbid_gate_count_ = 0;
    gate_given_up_ = 0;
    gate_logged_ = 0;
    gate_handoff_ = 0;
    gate_handoff_us_ = 0;
    gate_handoff_list_ = nullptr;
    no_wait_ = 0;
    watched_.clear();
    holds_.clear();
    release_wake_task_ = 0;
    release_wake_mask_ = 0;
    poll_nest_ = PollNest{};
    softint_logged_ = false;
    user_state_logged_ = false;
    softint_pending_ = false;
    softint_running_ = false;
    servers_running_ = false;
    unknown_signal_addr_ = 0;
    every_task_waits_logged_ = false;
    abort_to_boot_task_ = false;
    for (ReplyHandler& h : reply_handlers_) {
        h = ReplyHandler{};
    }
    for (TaskEndHook& h : task_end_hooks_) {
        h = TaskEndHook{};
    }
    for (TimerHook& h : timer_hooks_) {
        h = TimerHook{};
    }
    for (DropHook& h : timer_drop_hooks_) {
        h = DropHook{};
    }
    libraries_.clear();
    residents_ = 0;
    resident_count_ = 0;
    for (RomResident& r : rom_residents_) {
        r = RomResident{};
    }
    rom_resident_count_ = 0;
    providers_.clear();
    for (DeviceLoad& load : device_loads_) {
        load = DeviceLoad{};
    }
    loaded_.clear();
    programs_.clear();
    program_index_.clear();
    next_program_ = 1;
    program_blocks_.clear();
    blocks_unrecorded_logged_ = false;
    for (Releaser& r : releasers_) {
        r = Releaser{};
    }
    for (KeptList& k : kept_lists_) {
        k = KeptList{};
    }
    kept_list_count_ = 0;
    for (Keeper& k : keepers_) {
        k = Keeper{};
    }
    set_view_program_gone(nullptr, nullptr);
    for (EndHook& h : end_hooks_) {
        h = EndHook{};
    }
    if (m.jit == nullptr || m.mem.base == nullptr || free_start < kLowestFree ||
        chip_end <= free_start || fast_end < chip_end || fast_end > m.mem.ram_size) {
        return false;
    }
    if (task_host_.lock != nullptr && !serves_several(task_host_)) {
        LogLine().text("exec: a host of several processors lacks a service, or is not at the first")
            .send();
        return false;
    }
    m_ = &m;
    set_private_host(PrivateHost{}, 0);
    free_start_ = free_start;
    Bus b(m);
    if ((fast_end > chip_end &&
         !make_region(b, chip_end, fast_end, MEMF_FAST | MEMF_PUBLIC, kFastPriority)) ||
        !make_chip_regions(b, free_start, chip_end)) {
        m_ = nullptr;
        return false;
    }

    // Behind it, with several processors, a 68000 stack for each one's own.
    const u32 own_stacks = task_host_.lock == nullptr ? 0 : sched_.core_count();
    const u32 exec_bytes = round8(kExecBlock + kResidentsBytes);
    const u32 block = raw_alloc(exec_bytes + own_stacks * kOwnStackBytes,
                                MEMF_PUBLIC | MEMF_CLEAR);
    if (block == 0 || !b.ok()) {
        m_ = nullptr;
        return false;
    }
    base_ = block + kExecNegSize;
    own_info_ = LibraryInfo{this, base_, kExecName};

    m68k::Jit& jit = *m.jit;
    const u16 trap = jit.add_native(ExecOps::unimplemented, &own_info_, "exec unimplemented");
    open_id_ = jit.add_native(ExecOps::lib_open, this, "Open");
    close_id_ = jit.add_native(ExecOps::lib_close, this, "Close");
    expunge_id_ = jit.add_native(ExecOps::lib_null, this, "Expunge");
    reserved_id_ = jit.add_native(ExecOps::lib_null, this, "Reserved");
    if (trap == 0 || open_id_ == 0 || close_id_ == 0 || expunge_id_ == 0 || reserved_id_ == 0) {
        LogLine().text("exec: no native ids left for ").text(kExecName).send();
        m_ = nullptr;
        return false;
    }
    native::fill_with_native(b, base_, kExecNegSize, trap);
    native::put_native_vector(b, base_, lib_lvo::Open, open_id_);
    native::put_native_vector(b, base_, lib_lvo::Close, close_id_);
    native::put_native_vector(b, base_, lib_lvo::Expunge, expunge_id_);
    native::put_native_vector(b, base_, lib_lvo::Reserved, reserved_id_);
    for (const ExecFunction& f : kExecFunctions) {
        const u16 id = jit.add_native(f.fn, this, f.name);
        if (id == 0) {
            LogLine().text("exec: no native ids left for ").text(kExecName).send();
            m_ = nullptr;
            return false;
        }
        native::put_native_vector(b, base_, f.lvo, id);
    }
    patch_native_id_ = jit.add_native(ExecOps::run_patch, this, "x86-64 patch");
    if (patch_native_id_ == 0) {
        LogLine().text("exec: no native ids left for ").text(kExecName).send();
        m_ = nullptr;
        return false;
    }
    bind_patch_api();
    for (u32 i = 0; i < kGates; ++i) {
        const u32 vec = base_ - kExecGates[i]->lvo;
        slots_[i] = FunctionSlot{vec, b.r32(vec), 0};
    }

    const u32 name = base_ + SYSBASESIZE;
    const u32 id_string = name + sizeof kExecName;
    const u32 chip_name = id_string + sizeof kExecIdString;
    const u32 fast_name = chip_name + sizeof kChipName;
    task_exit_stub_ = (fast_name + sizeof kFastName + 1) & ~1u;
    put_string(b, name, kExecName);
    put_string(b, id_string, kExecIdString);
    put_string(b, chip_name, kChipName);
    put_string(b, fast_name, kFastName);
    const u16 exit_id = jit.add_native(ExecOps::task_exit_stub, this, "TaskExit");
    if (exit_id == 0) {
        LogLine().text("exec: no native ids left for ").text(kExecName).send();
        m_ = nullptr;
        return false;
    }
    b.w16(task_exit_stub_, native::kALine | exit_id);
    b.w16(task_exit_stub_ + 2, native::kRts);
    const u16 trap_id = jit.add_native(ExecOps::default_trap, this, "TaskTrap");
    if (trap_id == 0) {
        LogLine().text("exec: no native ids left for ").text(kExecName).send();
        m_ = nullptr;
        return false;
    }
    trap_stub_ = task_exit_stub_ + 4;
    b.w16(trap_stub_, native::kALine | trap_id);
    b.w16(trap_stub_ + 2, native::kRts);
    const u16 collect_id = jit.add_native(ExecOps::collect_character, this, "RawDoFmt text");
    if (collect_id == 0) {
        LogLine().text("exec: no native ids left for ").text(kExecName).send();
        m_ = nullptr;
        return false;
    }
    collect_stub_ = trap_stub_ + 4;
    b.w16(collect_stub_, native::kALine | collect_id);
    b.w16(collect_stub_ + 2, native::kRts);

    // The resident modules, after the strings: exec's own tag first.
    residents_ = base_ + SYSBASESIZE + kExecStrings;
    b.w32(base_ + ResModules, residents_);
    add_resident(b, 0, name, id_string, static_cast<u8>(kHombreLibVersion), NT_LIBRARY);

    b.w8(base_ + LN_TYPE, NT_LIBRARY);
    b.w32(base_ + LN_NAME, name);
    b.w8(base_ + LIB_FLAGS, LIBF_SUMUSED);
    b.w16(base_ + LIB_NEGSIZE, kExecNegSize);
    b.w16(base_ + LIB_POSSIZE, SYSBASESIZE);
    b.w16(base_ + LIB_VERSION, kHombreLibVersion);
    b.w16(base_ + LIB_REVISION, kExecRevision);
    b.w32(base_ + LIB_IDSTRING, id_string);
    b.w16(base_ + SoftVer, kExecRevision);  // SoftVer is the revision
    b.w8(base_ + IDNestCnt, 0xFF);
    b.w8(base_ + TDNestCnt, 0xFF);
    b.w16(base_ + AttnFlags, attn_flags(jit.cpu_model()));
    b.w32(base_ + TaskTrapCode, trap_stub_);
    publish_video_standard();
    new_list(b, base_ + MemList, NT_MEMORY);
    new_list(b, base_ + ResourceList, NT_RESOURCE);
    new_list(b, base_ + DeviceList, NT_DEVICE);
    new_list(b, base_ + IntrList, 0);
    new_list(b, base_ + LibList, NT_LIBRARY);
    new_list(b, base_ + PortList, NT_MSGPORT);
    new_list(b, base_ + TaskReady, NT_TASK);
    new_list(b, base_ + TaskWait, NT_TASK);
    new_list(b, base_ + SemaphoreList, 0);
    for (u32 q = 0; q < SIH_QUEUES; ++q) {
        new_list(b, base_ + SoftInts + q * SH_SIZE, NT_INTERRUPT);
    }
    ExecOps::new_min_list(b, base_ + ex_MemHandlers);

    for (u32 i = 0; i < region_count_; ++i) {
        const u32 header = regions_[i].header;
        b.w32(header + LN_NAME, (regions_[i].attributes & MEMF_CHIP) != 0 ? chip_name : fast_name);
        // Chip memory out of the reach of 24 bits stays allocatable, but is
        // left off the list: programs that walk it keep a table of the first
        // 16 MiB and overwrite their own data on a header beyond it.
        const bool out_of_reach = (regions_[i].attributes & MEMF_CHIP) != 0 &&
                                  regions_[i].lower >= kHeaderReach;
        if (!out_of_reach) {
            enqueue(b, base_ + MemList, header);
        }
    }
    ExecOps::add_library(*this, b, base_);
    b.w32(base_ + ThisTask, task_);
    b.w32(4, base_);
    // The table has the boot task's slot already.
    (void)sched_.init(task_);
    tasks_[0].task_addr = task_;
    if (task_ != 0) {
        b.w8(task_ + TC_STATE, TS_RUN);
        b.w8(task_ + TC_TDNESTCNT, 0xFF);
        b.w8(task_ + TC_IDNESTCNT, 0xFF);
    }
    jit.set_preempt_hook(&ExecOps::preempt_hook, this);
    jit.set_attention_hook(&ExecOps::attention_hook, this);
    jit.set_exception_hook(&ExecOps::exception_hook, this);
    __atomic_store_n(&rescue_, 0, __ATOMIC_RELAXED);
    if (task_host_.lock != nullptr) {
        if (!task_host_.create(task_host_.ctx, TaskHost::kCoreContext)) {
            LogLine().text("exec: no stack of its own for the first processor").send();
            m_ = nullptr;
            return false;
        }
        for (u32 core = 0; core < own_stacks; ++core) {
            own_contexts_[core].cpu.a[7] =
                block + exec_bytes + (core + 1) * kOwnStackBytes;
        }
        // From here on the processor holds the lock whenever it calls the
        // translator, and ThisTask and the nest counts are each task's own.
        multi_ = true;
        if (!task_host_.lock->held_by(0)) {
            lock_core();
        }
        m68k::Jit::CoreHost host{ExecOps::core_hook,      ExecOps::may_release_hook,
                                 ExecOps::release_hook,   ExecOps::acquire_hook,
                                 ExecOps::serialize_hook, ExecOps::relax_hook,
                                 this};
        host.cores = own_stacks;
        host.window = base_ + ThisTask;
        host.window_written = ExecOps::window_written_hook;
        if (task_host_.now_us != nullptr) {
            host.now_us = ExecOps::now_us_hook;
        }
        if (task_host_.no_answer != nullptr) {
            host.no_answer = ExecOps::no_answer_hook;
        }
        if (!jit.set_core_host(host)) {
            LogLine().text("exec: the translator cannot serve several processors").send();
            unlock_core();
            multi_ = false;
            m_ = nullptr;
            return false;
        }
    }
    jit.flush();
    if (!b.ok()) {
        m_ = nullptr;
        return false;
    }
    return true;
}

// --- exec's other functions and their gates -------------------------------

void Exec::add_resource(u32 node) {
    const FunctionSlot& s = slots_[kGateAddResource];
    if (patched(s) &&
        call_patched(s, kAddResource, base_, args_of<kAddResource>(node)).state !=
            CallState::Refused) {
        return;
    }
    add_resource_body(node);
}

bool Exec::format_text(Bus& b, u32 format, u32& data, FormatSink out) {
    const FunctionSlot& s = slots_[kGateRawDoFmt];
    GuestArgs args(*this);
    const u32 text = b.ok() && patched(s) ? args.buffer(kCollectedText_SIZEOF) : 0;
    const u32 first = text != 0 ? raw_alloc(kFirstTextRoom, MEMF_PUBLIC) : 0;
    if (first == 0) {
        return native::raw_format(b, format, data, out);
    }
    b.w32(text + kTextBlock, first);
    b.w32(text + kTextRoom, kFirstTextRoom);
    const CallResult c = call_patched(
        s, kRawDoFmt, base_, args_of<kRawDoFmt>(format, data, collect_stub_, text));
    const u32 block = b.r32(text + kTextBlock);
    const u32 room = b.r32(text + kTextRoom);
    bool all = c.state == CallState::Ran;
    if (all) {
        data = c.d0;
        // The last character is the NUL that ends the text.
        const u32 length = b.r32(text + kTextLength);
        for (u32 i = 0; all && i + 1 < length; ++i) {
            const u32 character = b.r8(block + i);
            all = b.ok() && out.put(character);
        }
    }
    raw_free(block, room);
    return c.state == CallState::Refused ? native::raw_format(b, format, data, out) : all;
}

GuestArgs::~GuestArgs() { release(); }

u32 GuestArgs::allocate(u32 n, bool clear) {
    if (count_ == kBlocks) {
        return 0;
    }
    const u32 block = e_.raw_alloc(n, MEMF_PUBLIC | (clear ? MEMF_CLEAR : 0));
    if (block == 0) {
        return 0;
    }
    blocks_[count_++] = Block{block, n};
    return block;
}

void GuestArgs::release() {
    for (u32 i = 0; i < count_; ++i) {
        e_.raw_free(blocks_[i].addr, blocks_[i].bytes);
    }
    count_ = 0;
}

u32 GuestArgs::string(const char* s) {
    u32 length = 0;
    while (s[length] != '\0') {
        ++length;
    }
    const u32 block = allocate(length + 1, false);
    if (block == 0) {
        return 0;
    }
    uint8_t* copy = e_.guest_pointer(block, length + 1);
    if (copy == nullptr) {
        return 0;
    }
    for (u32 i = 0; i <= length; ++i) {
        copy[i] = static_cast<uint8_t>(s[i]);
    }
    return block;
}

u32 GuestArgs::bytes(const void* p, u32 n) {
    const u32 block = allocate(n != 0 ? n : 1, false);
    if (block == 0) {
        return 0;
    }
    const uint8_t* source = static_cast<const uint8_t*>(p);
    uint8_t* copy = e_.guest_pointer(block, n);
    if (copy == nullptr) {
        return 0;
    }
    for (u32 i = 0; i < n; ++i) {
        copy[i] = source[i];
    }
    return block;
}

u32 GuestArgs::buffer(u32 n) { return allocate(n != 0 ? n : 1, true); }

bool GuestArgs::copy_out(u32 guest, void* host, u32 n) {
    const uint8_t* from = e_.guest_pointer(guest, n);
    if (from == nullptr || (host == nullptr && n != 0)) {
        return false;
    }
    uint8_t* to = static_cast<uint8_t*>(host);
    for (u32 i = 0; i < n; ++i) {
        to[i] = from[i];
    }
    return true;
}

}
