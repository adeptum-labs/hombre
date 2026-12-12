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

namespace {

constexpr u32 kLowestFree = 0x408;  // past the Jit's Halt and Returned stubs
// exec's vector table spans every negative d16(A6) displacement, so a call
// to any vector exec does not implement reaches the unimplemented native.
constexpr u32 kExecNegSize = 32768;
constexpr u32 kExecStrings = 104;
constexpr u32 kExecBlock = kExecNegSize + SYSBASESIZE + kExecStrings;
constexpr char kExecName[] = "exec.library";
constexpr char kExecIdString[] = "exec 60.0 (Hombre)\r\n";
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

// --- lists ---------------------------------------------------------------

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

const char* bypass_reason(Bypass why) {
    switch (why) {
    case Bypass::NoStack: return "no stack";
    case Bypass::Scheduler: return "scheduler";
    case Bypass::TooDeep: return "nested too deep";
    case Bypass::RunEnded: return "run ended";
    case Bypass::Count: break;
    }
    return "?";
}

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
    native::set_result(m, (m.cpu.d[0] & 0xFFFF0000u) | (m.cpu.sr & 0xFFu));
}

// SetSR: the condition codes change and the old register comes back in
// D0. The supervisor bit and the interrupt level stay as the kernel has
// them: the model banks no A7 and delivers no guest interrupt, so a
// caller that switched either would only lock itself out of privileged
// instructions or belie the level translated code sees. The trace bit is
// not modelled either, so it stays too. Bits 5 to 7 are no 68000 bits.
void ExecOps::set_sr(void*, Machine& m) {
    const u32 old = m.cpu.sr;
    const u32 change = m.cpu.d[1] & 0x1F;
    m.cpu.sr = static_cast<u16>((old & ~change) | (m.cpu.d[0] & change));
    native::set_result(m, old);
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
// it is the same. A7 is not banked: the frame takes the return address's
// place on the caller's stack and reaches below it, and USP holds A7
// as the caller has it once the call is over. The registers are the
// function's to use and to give back. A frame that would go below the
// task's stack ends the run as the privilege violation exec could not
// deliver; a function at an odd address or outside memory ends it at
// the fetch, as on a 68000. With banked stacks, called in user mode, the
// frame lies on the supervisor stack instead, and the call's return
// address comes off the caller's.
void ExecOps::supervisor(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    CpuState& cpu = m.cpu;
    Bus b(m);
    const u32 sp = cpu.a[7];
    const bool banked = cpu.banked != 0 && (cpu.sr & 0x2000) == 0;
    const CpuModel model = exception_model(m);
    // The size of a format 0 frame, which the pc it stacks does not change.
    const u32 frame_bytes = m68k::exception_frame(model, 0, 0, 8, 0).bytes;
    // The frame replaces the return address and reaches below it.
    const u32 frame_at = banked ? cpu.ssp - frame_bytes : sp + 4 - frame_bytes;
    if (e.task_ != 0 && !banked) {
        const u32 lower = b.r32(e.task_ + TC_SPLOWER);
        const u32 upper = b.r32(e.task_ + TC_SPUPPER);
        if (b.ok() && sp >= lower && sp <= upper && frame_at < lower) {
            cpu.trap_number = 8;
            end_run(m, ExitReason::Privilege);
            return;
        }
    }
    const u32 caller = b.r32(sp);
    const m68k::ExceptionFrame frame = m68k::exception_frame(model, cpu.sr, caller, 8, 0);
    stack_frame(b, frame_at, frame);
    if (!b.ok() || m.jit == nullptr) {
        return;
    }
    const u16 sr = cpu.sr;
    if ((sr & 0x2000) == 0) {
        cpu.usp = sp + 4;
    }
    const u32 usp = cpu.usp;
    cpu.a[7] = frame_at;
    cpu.sr = static_cast<u16>((sr | 0x2000) & ~0x8000);
    if (!m.jit->continue_at(cpu.a[5])) {
        // Not from 68000 code: there is no caller to come back to.
        cpu.a[7] = sp;
        cpu.usp = usp;
        cpu.sr = sr;
        end_run(m, ExitReason::Unimplemented);
    }
}

// SuperState: supervisor mode on the caller's stack. A7 is not banked, so
// the stack the caller is on is the one it goes on with in supervisor
// mode, and USP holds it as the caller has it once the call is over, as
// after Supervisor. With no system stack apart from it, that stack is
// also what comes back as the old system stack, for UserState: never 0,
// which tells a caller that was in supervisor mode already. Called in
// supervisor mode, it changes nothing and gives 0. With banked stacks
// the caller's stack becomes the supervisor stack as well, and the
// supervisor stack pointer it had comes back.
void ExecOps::super_state(void*, Machine& m) {
    CpuState& cpu = m.cpu;
    if ((cpu.sr & 0x2000) != 0) {
        native::set_result(m, 0);
        return;
    }
    const u32 stack = cpu.a[7] + 4;
    const u32 system = cpu.banked != 0 && cpu.ssp != 0 ? cpu.ssp : stack;
    cpu.usp = stack;
    cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0x8000);
    native::set_result(m, system);
}

// UserState: back to user mode on the stack the caller is on, with the
// interrupt level and condition codes as they are. The system stack in
// D0 has nothing to go back to, A7 not being banked. Called in user
// mode, which the autodoc forbids, it leaves the state alone.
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
    // With banked stacks the caller goes on on the stack it is on, and
    // the supervisor stack pointer is the one D0 gives back.
    if (cpu.banked != 0 && cpu.d[0] != 0) {
        cpu.ssp = cpu.d[0];
    }
}

// StackSwap: the task's stack bounds and A7 trade places with the
// StackSwapStruct at A0. The return address is taken off the old stack
// first, so the call returns on the new one, and the struct keeps the
// pointer as the caller has it once the call is over: the same struct
// swaps back. A7 is not banked, so supervisor mode swaps it alike. As
// documented, no bound is checked. A null struct, one the 68000 could
// not read, and a pointer it could not push on end the run at the call
// with nothing changed. The lock every native holds keeps the scheduler
// and the other processors from seeing the task half swapped.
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
    insert(b, m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]);
}

void ExecOps::add_head_node(void*, Machine& m) {
    Bus b(m);
    add_head(b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::add_tail_node(void*, Machine& m) {
    Bus b(m);
    add_tail(b, m.cpu.a[0], m.cpu.a[1]);
}

// NewMinList: a MinList is the three pointers of a List, with no type.
void ExecOps::new_min_list(void*, Machine& m) {
    Bus b(m);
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
    native::set_result(m, rem_head(b, m.cpu.a[0]));
}

void ExecOps::rem_tail_node(void*, Machine& m) {
    Bus b(m);
    native::set_result(m, rem_tail(b, m.cpu.a[0]));
}

// AddIntServer(intNum D0, interrupt A1): the Interrupt joins the server
// chain of the interrupt by its priority. Only the vertical blank chain
// is ever called, once a frame; nothing raises the others.
void ExecOps::add_int_server(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 num = m.cpu.d[0] & 0x1F;
    const u32 list = e.server_chain(num, true);
    if (list == 0) {
        return;
    }
    Bus b(m);
    enqueue(b, list, m.cpu.a[1]);
    if (b.ok() && num == kIntVertb) {
        e.wake_vertb();
    }
}

// RemIntServer(intNum D0, interrupt A1): takes the Interrupt off the
// chain. No server of the chain runs while it does.
void ExecOps::rem_int_server(void* ctx, Machine& m) {
    if (of(ctx).server_chain(m.cpu.d[0] & 0x1F, false) == 0) {
        return;
    }
    Bus b(m);
    remove(b, m.cpu.a[1]);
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
    enqueue(b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::find_name_node(void*, Machine& m) {
    Bus b(m);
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
    {exec_lvo::RemHead, ExecOps::rem_head_node, "RemHead"},
    {exec_lvo::RemTail, ExecOps::rem_tail_node, "RemTail"},
    {exec_lvo::Enqueue, ExecOps::enqueue_node, "Enqueue"},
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
};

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
    exception_declined_ = false;
    machine_owner_ = 0;
    poll_alone_ = false;
    off_first_wanted_ = 0;
    off_first_told_ = 0;
    if (!sched_.init(0) || !tasks_.reserve(0)) {
        LogLine().text("exec: no memory for the task table").send();
        m_ = nullptr;
        return false;
    }
    tasks_.clear();
    sleep_head_ = -1;
    for (TaskContext& tc : own_contexts_) {
        tc = TaskContext{};
        tc.run_state = m68k::Jit::RunState{~0ull, 0};
    }
    for (u32& slot : shown_) {
        slot = 0;
    }
    sem_queues_.clear();
    multi_ = false;
    for (u32 core = 0; core < Scheduler::kMaxCores; ++core) {
        pending_switch_[core] = false;
        kicks_[core] = 0;
    }
    idle_cores_ = 0;
    keeping_cores_ = 0;
    waiting_ = 0;
    gate_waiters_ = 0;
    lock_stats_ = LockStats{};
    forbid_scopes_ = 0;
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
    for (LibraryInfo& info : libraries_) {
        info = LibraryInfo{};
    }
    library_count_ = 0;
    for (ProviderSlot& provider : providers_) {
        provider = ProviderSlot{};
    }
    provider_count_ = 0;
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
    free_start_ = free_start;
    Bus b(m);
    if ((fast_end > chip_end &&
         !make_region(b, chip_end, fast_end, MEMF_FAST | MEMF_PUBLIC, kFastPriority)) ||
        !make_chip_regions(b, free_start, chip_end)) {
        m_ = nullptr;
        return false;
    }

    // Behind it, with several processors, a 68000 stack for each one's own.
    const u32 own_stacks =
        task_host_.lock == nullptr
            ? 0
            : std::clamp(task_host_.core_count(task_host_.ctx), 1u, Scheduler::kMaxCores);
    const u32 block = raw_alloc(round8(kExecBlock) + own_stacks * kOwnStackBytes,
                                MEMF_PUBLIC | MEMF_CLEAR);
    if (block == 0 || !b.ok()) {
        m_ = nullptr;
        return false;
    }
    base_ = block + kExecNegSize;
    libraries_[0] = LibraryInfo{this, base_, kExecName};
    library_count_ = 1;

    m68k::Jit& jit = *m.jit;
    const u16 trap = jit.add_native(ExecOps::unimplemented, &libraries_[0], "exec unimplemented");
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

    b.w8(base_ + LN_TYPE, NT_LIBRARY);
    b.w32(base_ + LN_NAME, name);
    b.w8(base_ + LIB_FLAGS, LIBF_SUMUSED);
    b.w16(base_ + LIB_NEGSIZE, kExecNegSize);
    b.w16(base_ + LIB_POSSIZE, SYSBASESIZE);
    b.w16(base_ + LIB_VERSION, kHombreLibVersion);
    b.w16(base_ + LIB_REVISION, kHombreLibRevision);
    b.w32(base_ + LIB_IDSTRING, id_string);
    b.w16(base_ + SoftVer, kHombreLibRevision);  // SoftVer is the revision
    b.w8(base_ + IDNestCnt, 0xFF);
    b.w8(base_ + TDNestCnt, 0xFF);
    b.w16(base_ + AttnFlags,
          jit.cpu_model() == CpuModel::M68020 ? AFF_68010 | AFF_68020 : 0);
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
                block + round8(kExecBlock) + (core + 1) * kOwnStackBytes;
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

u32 Exec::type_of_mem(u32 addr) {
    const FunctionSlot& s = slots_[kGateTypeOfMem];
    if (patched(s)) {
        const CallResult c = call_patched(s, kTypeOfMem, base_, args_of<kTypeOfMem>(addr));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return type_of_mem_body(addr);
}

void Exec::add_resource(u32 node) {
    const FunctionSlot& s = slots_[kGateAddResource];
    if (patched(s) &&
        call_patched(s, kAddResource, base_, args_of<kAddResource>(node)).state !=
            CallState::Refused) {
        return;
    }
    add_resource_body(node);
}

u32 Exec::open_library(const char* name, u16 version) {
    const FunctionSlot& s = slots_[kGateOpenLibrary];
    if (name != nullptr && patched(s)) {
        GuestArgs args(*this);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("exec: no memory to hand ").text(name).text(" to a patch").send();
            return 0;
        }
        const CallResult c =
            call_patched(s, kOpenLibrary, base_, args_of<kOpenLibrary>(copy, version));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return open_library_body(name, version);
}

void Exec::close_library(u32 base) {
    const FunctionSlot& s = slots_[kGateCloseLibrary];
    if (patched(s) &&
        call_patched(s, kCloseLibrary, base_, args_of<kCloseLibrary>(base)).state !=
            CallState::Refused) {
        return;
    }
    close_library_body(base);
}

u32 Exec::create_port() {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateCreateMsgPort];
    if (patched(s)) {
        const CallResult c = call_patched(s, kCreateMsgPort, base_, args_of<kCreateMsgPort>());
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_port_body();
}

void Exec::delete_port(u32 port) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateDeleteMsgPort];
    if (patched(s) &&
        call_patched(s, kDeleteMsgPort, base_, args_of<kDeleteMsgPort>(port)).state !=
            CallState::Refused) {
        return;
    }
    delete_port_body(port);
}

bool Exec::post_message(u32 port, u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGatePutMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kPutMsg, base_, args_of<kPutMsg>(port, message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return post_message_body(port, message);
}

u32 Exec::get_message(u32 port) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateGetMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kGetMsg, base_, args_of<kGetMsg>(port));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return get_message_body(port);
}

bool Exec::reply_message(u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGateReplyMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kReplyMsg, base_, args_of<kReplyMsg>(message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return reply_message_body(message);
}

bool Exec::reply_timer_message(u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGateReplyMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kReplyMsg, base_, args_of<kReplyMsg>(message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return reply_timer_message_body(message);
}

void Exec::signal_task(u32 task, u32 mask) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateSignal];
    if (patched(s) &&
        call_patched(s, kSignal, base_, args_of<kSignal>(task, mask)).state !=
            CallState::Refused) {
        return;
    }
    signal_task_body(task, mask);
}

u32 Exec::alloc_signal(u32 signal_num) {
    if (leave_if_removed()) {
        return 0xFFFFFFFF;
    }
    const FunctionSlot& s = slots_[kGateAllocSignal];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocSignal, base_, args_of<kAllocSignal>(signal_num));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_signal_body(signal_num);
}

void Exec::free_signal(u32 signal_num) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateFreeSignal];
    if (patched(s) &&
        call_patched(s, kFreeSignal, base_, args_of<kFreeSignal>(signal_num)).state !=
            CallState::Refused) {
        return;
    }
    free_signal_body(signal_num);
}

u32 Exec::set_signal(u32 value, u32 mask) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateSetSignal];
    if (patched(s)) {
        const CallResult c = call_patched(s, kSetSignal, base_, args_of<kSetSignal>(value, mask));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return set_signal_body(value, mask);
}

u32 Exec::spawn(u32 task, u32 init_pc, u32 final_pc, bool detached) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateAddTask];
    if (patched(s)) {
        const CallResult c =
            call_patched(s, kAddTask, base_, args_of<kAddTask>(task, init_pc, final_pc));
        if (c.state != CallState::Refused) {
            if (detached && c.d0 != 0) {
                detach_spawned(task);
            }
            return c.d0;
        }
    }
    return spawn_body(task, init_pc, final_pc, detached);
}

void Exec::detach_spawned(u32 task) {
    const i32 id = sched_.find(task);
    if (id < 0) {
        return;
    }
    tasks_[id].detached = true;
    tasks_[id].cpu.d[0] = m_->cpu.d[0];
    tasks_[id].cpu.a[0] = m_->cpu.a[0];
}

// body of: AllocSignal
u32 Exec::alloc_signal_body(u32 signal_num) {
    if (m_ == nullptr) {
        return 0xFFFFFFFF;
    }
    Bus b(*m_);
    return ExecOps::alloc_signal(*this, b, signal_num);
}

// body of: SetSignal
u32 Exec::set_signal_body(u32 value, u32 mask) {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    const u32 old = ExecOps::signals(*this, b);
    ExecOps::store_signals(*this, b, (old & ~mask) | (value & mask));
    return old;
}

// body of: FreeSignal
void Exec::free_signal_body(u32 signal_num) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    ExecOps::free_signal(*this, b, signal_num);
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

// --- exec's memory functions and their gates ------------------------------

u32 Exec::alloc_mem(u32 bytes, u32 flags) {
    const FunctionSlot& s = slots_[kGateAllocMem];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocMem, base_, args_of<kAllocMem>(bytes, flags));
        if (c.state != CallState::Refused) {
            return checked_block(c.d0, bytes, kAllocMem.name);
        }
    }
    return alloc(bytes, flags);
}

u32 Exec::checked_block(u32 block, u32 bytes, const char* function, u32 alignment) const {
    if (block == 0 || ((block & (alignment - 1)) == 0 && m_->mem.range_ok(block, bytes))) {
        return block;
    }
    LogLine().text("exec: patch on ").text(function).text(" gave a bad block at ").hex(block)
        .send();
    return 0;
}

bool Exec::free_mem(u32 addr, u32 bytes) {
    const FunctionSlot& s = slots_[kGateFreeMem];
    if (patched(s) &&
        call_patched(s, kFreeMem, base_, args_of<kFreeMem>(addr, bytes)).state !=
            CallState::Refused) {
        return true;
    }
    return free(addr, bytes);
}

u32 Exec::avail_mem(u32 flags) {
    const FunctionSlot& s = slots_[kGateAvailMem];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAvailMem, base_, args_of<kAvailMem>(flags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return avail_mem_body(flags);
}

u32 Exec::alloc_vec(u32 bytes, u32 flags) {
    const FunctionSlot& s = slots_[kGateAllocVec];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocVec, base_, args_of<kAllocVec>(bytes, flags));
        if (c.state != CallState::Refused) {
            return checked_block(c.d0, bytes, kAllocVec.name);
        }
    }
    return alloc_vec_body(bytes, flags);
}

void Exec::free_vec(u32 addr) {
    const FunctionSlot& s = slots_[kGateFreeVec];
    if (patched(s) &&
        call_patched(s, kFreeVec, base_, args_of<kFreeVec>(addr)).state != CallState::Refused) {
        return;
    }
    free_vec_body(addr);
}

u32 Exec::create_pool(u32 flags, u32 puddle, u32 thresh) {
    const FunctionSlot& s = slots_[kGateCreatePool];
    if (patched(s)) {
        const CallResult c =
            call_patched(s, kCreatePool, base_, args_of<kCreatePool>(flags, puddle, thresh));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_pool_body(flags, puddle, thresh);
}

void Exec::delete_pool(u32 pool) {
    const FunctionSlot& s = slots_[kGateDeletePool];
    if (patched(s) &&
        call_patched(s, kDeletePool, base_, args_of<kDeletePool>(pool)).state !=
            CallState::Refused) {
        return;
    }
    delete_pool_body(pool);
}

u32 Exec::alloc_pooled(u32 pool, u32 bytes) {
    const FunctionSlot& s = slots_[kGateAllocPooled];
    if (patched(s)) {
        const CallResult c =
            call_patched(s, kAllocPooled, base_, args_of<kAllocPooled>(pool, bytes));
        if (c.state != CallState::Refused) {
            return checked_block(c.d0, bytes, kAllocPooled.name);
        }
    }
    return alloc_pooled_body(pool, bytes);
}

void Exec::free_pooled(u32 pool, u32 memory, u32 bytes) {
    const FunctionSlot& s = slots_[kGateFreePooled];
    if (patched(s) &&
        call_patched(s, kFreePooled, base_, args_of<kFreePooled>(pool, memory, bytes)).state !=
            CallState::Refused) {
        return;
    }
    free_pooled_body(pool, memory);
}

u32 Exec::alloc_abs(u32 bytes, u32 location) {
    const FunctionSlot& s = slots_[kGateAllocAbs];
    if (patched(s)) {
        const CallResult c =
            call_patched(s, kAllocAbs, base_, args_of<kAllocAbs>(bytes, location));
        if (c.state != CallState::Refused) {
            return checked_block(c.d0, bytes, kAllocAbs.name, 1);
        }
    }
    return alloc_abs_body(bytes, location);
}

u32 Exec::allocate_in(u32 header, u32 bytes) {
    const FunctionSlot& s = slots_[kGateAllocate];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocate, base_, args_of<kAllocate>(header, bytes));
        if (c.state != CallState::Refused) {
            return checked_block(c.d0, bytes, kAllocate.name);
        }
    }
    return allocate_body(header, bytes);
}

void Exec::deallocate_in(u32 header, u32 memory, u32 bytes) {
    const FunctionSlot& s = slots_[kGateDeallocate];
    if (patched(s) &&
        call_patched(s, kDeallocate, base_, args_of<kDeallocate>(header, memory, bytes)).state !=
            CallState::Refused) {
        return;
    }
    deallocate_body(header, memory, bytes);
}

u32 Exec::alloc_trap(u32 number) {
    const FunctionSlot& s = slots_[kGateAllocTrap];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocTrap, base_, args_of<kAllocTrap>(number));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_trap_body(number);
}

void Exec::free_trap(u32 number) {
    const FunctionSlot& s = slots_[kGateFreeTrap];
    if (patched(s) &&
        call_patched(s, kFreeTrap, base_, args_of<kFreeTrap>(number)).state !=
            CallState::Refused) {
        return;
    }
    free_trap_body(number);
}

u32 Exec::alloc_entry(u32 list) {
    const FunctionSlot& s = slots_[kGateAllocEntry];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocEntry, base_, args_of<kAllocEntry>(list));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_entry_body(list);
}

void Exec::free_entry(u32 list) {
    const FunctionSlot& s = slots_[kGateFreeEntry];
    if (patched(s) &&
        call_patched(s, kFreeEntry, base_, args_of<kFreeEntry>(list)).state !=
            CallState::Refused) {
        return;
    }
    free_entry_body(list);
}

bool Exec::call_library(u32 base, u32 lvo, const LibraryCall& args, u32& d0) {
    if (m_ == nullptr || base == 0 || leave_if_removed()) {
        return false;
    }
    Bus b(*m_);
    // A native function takes the path with its own limits.
    u32 target = 0;
    u16 line = 0;
    Bypass why = Bypass::Count;
    if (!ExecOps::native_line(*this, base - lvo, target, line) && refused(base - lvo, why)) {
        LogLine().text("exec: library call refused: ").text(bypass_reason(why)).send();
        return false;
    }
    return ExecOps::call_vector(*this, b, base, lvo, args, d0, "library", true);
}

bool Exec::refused(u32 vec, Bypass& why) const {
    u32 target = 0;
    u16 line = 0;
    const bool native_code = ExecOps::native_line(*this, vec, target, line);
    // A native needs no 68000 stack and one level of nesting, 68000 code a
    // run of its own.
    const bool deep = call_depth_ + (native_code ? 0 : 2) >= kMaxCallDepth;
    if (native::run_ended(*m_)) {
        why = Bypass::RunEnded;
    } else if (sched_busy_ != 0) {
        why = Bypass::Scheduler;
    } else if (deep || host_stack_short(*m_)) {
        why = Bypass::TooDeep;
    } else if (!native_code && !has_stack_room()) {
        why = Bypass::NoStack;
    } else {
        return false;
    }
    return true;
}

bool Exec::has_stack_room() const {
    const u32 sp = m_->cpu.a[7];
    u32 word = 0;
    if (sp < kPatchStackRoom || (sp & 1) != 0 ||
        !m_->mem.read32(sp - kPatchStackRoom, word) || !m_->mem.read32(sp - 4, word)) {
        return false;
    }
    // Inside the stack the task declares, the room must be inside it too.
    u32 lower = 0;
    u32 upper = 0;
    return task_ == 0 || !m_->mem.read32(task_ + TC_SPLOWER, lower) ||
           !m_->mem.read32(task_ + TC_SPUPPER, upper) || sp <= lower || sp > upper ||
           sp - kPatchStackRoom >= lower;
}

CallResult Exec::call_patched(const FunctionSlot& slot, const FunctionDef& f, u32 base,
                              const LibraryCall& regs) {
    Bus b(*m_);
    Bypass why = Bypass::Count;
    if (refused(slot.vector, why)) {
        ++bypasses_[static_cast<u32>(why)];
        const u8 bit = static_cast<u8>(1u << static_cast<u32>(why));
        if ((slot.logged & bit) == 0) {
            slot.logged = static_cast<u8>(slot.logged | bit);
            char library[kMaxName];
            const bool named = b.string(b.r32(base + LN_NAME), library, sizeof library);
            LogLine().text("exec: ").text(named ? library : "?").text(" ").text(f.name)
                .text(" patched, original run: ").text(bypass_reason(why)).send();
        }
        return {CallState::Refused, 0, 0};
    }
    // The run gets a clean CPU state and a budget of its own, and the
    // caller's come back after it: a patch may run in a native, or while the
    // exit of an ended command is still to be reported.
    CpuState& cpu = m_->cpu;
    m68k::Jit& jit = *m_->jit;
    const ExitReason exit = cpu.exit;
    const u32 pc = cpu.pc;
    const u32 trap = cpu.trap_number;
    const u32 fault = cpu.fault_addr;
    cpu.exit = ExitReason::None;
    cpu.trap_number = 0;
    cpu.fault_addr = 0;
    const u32 depth = jit.run_depth();
    const u64 budget = jit.block_budget();
    jit.set_block_budget(kGuestCallBlocks);
    u32 d0 = 0;
    u32 d1 = 0;
    bool ran = false;
    {
        const InternalCall inside(*this);
        switch_hold_ += depth == 0 ? 1 : 0;
        ran = ExecOps::call_vector(*this, b, base, base - slot.vector, regs, d0, "library",
                                   true, &d1);
        switch_hold_ -= depth == 0 ? 1 : 0;
    }
    const u64 used = kGuestCallBlocks - jit.block_budget();
    jit.set_block_budget(ran && used < budget ? budget - used : ran ? 0 : budget);
    // A monitor ending the task's own 68000 code goes on to end it.
    const bool stopping = !ran && cpu.exit == ExitReason::Stopped && depth != 0;
    if (!ran && !stopping) {
        // The call's bus stopped with the run.
        Bus names(*m_);
        char library[kMaxName];
        const bool named = names.string(names.r32(base + LN_NAME), library, sizeof library);
        LogLine().text("exec: patch on ").text(named ? library : "?").text(" ").text(f.name)
            .text(" ended with ").text(m68k::exit_reason_name(cpu.exit)).text(" at ").hex(cpu.pc)
            .text(" address ").hex(cpu.fault_addr).send();
        quarantine(slot, base);
    }
    cpu.exit = stopping ? ExitReason::Stopped : exit;
    cpu.pc = pc;
    cpu.trap_number = trap;
    cpu.fault_addr = fault;
    if (!ran) {
        return {CallState::Failed, f.failure, 0};
    }
    return {CallState::Ran, d0, f.result_d1 ? d1 : 0};
}

void Exec::quarantine(const FunctionSlot& slot, u32 base) {
    take_vector_back(slot, base);
    // A patched allocator and its patched free function belong together:
    // one left on would meet blocks the other side never made. A group is
    // the functions that share one kind of block, closed by kGates. AllocAbs
    // makes the blocks FreeMem frees, so it goes with AllocMem and FreeMem.
    constexpr Gate kGroups[][5] = {
        {kGateAllocMem, kGateFreeMem, kGateAllocAbs, kGates, kGates},
        {kGateAllocVec, kGateFreeVec, kGates, kGates, kGates},
        {kGateAllocEntry, kGateFreeEntry, kGates, kGates, kGates},
        {kGateAllocate, kGateDeallocate, kGates, kGates, kGates},
        {kGateAllocTrap, kGateFreeTrap, kGates, kGates, kGates},
        {kGateCreatePool, kGateDeletePool, kGateAllocPooled, kGateFreePooled, kGates},
        {kGateAllocSignal, kGateFreeSignal, kGates, kGates, kGates}};
    for (const auto& group : kGroups) {
        bool member = false;
        for (const Gate gate : group) {
            member = member || (gate != kGates && &slot == &slots_[gate]);
        }
        for (const Gate other : group) {
            if (member && other != kGates && &slot != &slots_[other] && patched(slots_[other])) {
                LogLine().text("exec: patch on ").text(kExecGates[other]->name)
                    .text(" taken off with it").send();
                take_vector_back(slots_[other], base_);
            }
        }
    }
}

void Exec::take_vector_back(const FunctionSlot& slot, u32 base) {
    if (const VectorStub* stands = stub_of(slot.vector)) {
        write_vector(base, slot.vector, stands->stub);
        return;
    }
    // Written over without SetFunction.
    Bus b(*m_);
    b.w32(slot.vector, slot.original);
    m_->jit->flush();
}

bool Exec::function_set_within(u32 lo, u32 hi) const {
    return patches_.references(lo, hi) ||
           std::any_of(retired_.begin(), retired_.end(),
                       [&](u32 function) { return function >= lo && function < hi; });
}

Exec::VectorStub* Exec::stub_of(u32 vec) {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector == vec) {
            return &stubs_[i];
        }
    }
    return nullptr;
}

u32 Exec::vector_stub(u32 vec) const {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector == vec) {
            return stubs_[i].stub;
        }
    }
    return 0;
}

u32 Exec::vector_of_stub(u32 at) const {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].stub == at) {
            return stubs_[i].vector;
        }
    }
    return at;
}

void Exec::take_patches_off(u32 program) {
    Bus b(*m_);
    bool taken = true;
    // Taking one off can bring another of the program's to the top.
    while (taken) {
        taken = false;
        for (u32 i = patches_.size(); i > 0 && !taken; --i) {
            const PatchRecord record = patches_.at(i - 1);
            if (record.program != program ||
                b.r16(record.vector) != native::kJmpAbsL ||
                b.r32(record.vector + 2) != record.function) {
                continue;
            }
            LogLine().text("exec: taking a patch off ").hex(record.vector).send();
            // A task may be inside the patch: its code stays loaded.
            retired_.push_back(record.function);
            patches_.erase(&patches_.at(i - 1));
            write_vector(record.library, record.vector, record.replaced);
            taken = true;
        }
    }
}

void Exec::forget_vectors(u32 lo, u32 hi) {
    patches_.drop_vectors(lo, hi);
    u32 kept = 0;
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector < lo || stubs_[i].vector >= hi) {
            stubs_[kept++] = stubs_[i];
        }
    }
    stub_count_ = kept;
}

u32 Exec::set_vector(u32 lib, u32 vec, u32 function, u32 program, u32 task) {
    Bus b(*m_);
    const u32 w0 = b.r16(vec);
    if (!b.ok()) {
        return 0;
    }
    u32 old = 0;
    if (w0 == native::kJmpAbsL) {
        old = b.r32(vec + 2);
    } else if ((w0 & 0xF000u) == native::kALine) {
        old = ExecOps::stand_in(*this, b, vec);
    } else {
        LogLine().text("exec: SetFunction of an unknown vector at ").hex(vec).send();
    }
    if (old == 0) {
        return 0;
    }
    if (patches_.full() && !patches_.undoes(vec, function, old)) {
        LogLine().text("exec: SetFunction refused: patch list full").send();
        return 0;
    }
    patches_.note({vec, function, old, program, task, lib});
    write_vector(lib, vec, function);
    return old;
}

const FunctionDef* Exec::def_of(u32 vec) const {
    for (u32 i = 0; i < kGates; ++i) {
        if (slots_[i].vector == vec) {
            return kExecGates[i];
        }
    }
    return nullptr;
}

u32 Exec::library_base(const char* name) {
    if (m_ == nullptr || name == nullptr) {
        return 0;
    }
    Bus b(*m_);
    return find_name(b, base_ + LibList, name);
}

i32 Exec::run_target(u32 target, HombreRegs& regs) {
    CpuState& cpu = m_->cpu;
    const CpuState caller = cpu;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = regs.d[i];
        if (i < 7) {
            cpu.a[i] = regs.a[i];
        }
    }
    cpu.sr = static_cast<u16>((cpu.sr & ~0x1Fu) | (regs.ccr & 0x1Fu));
    u32 at = 0;
    u16 line = 0;
    bool ran = false;
    ++call_depth_;
    if (ExecOps::native_line(*this, target, at, line)) {
        ran = ExecOps::call_aline(*this, at, static_cast<u16>(line & 0x0FFFu)) &&
              cpu.exit == caller.exit;
    } else {
        ran = m_->jit->call_guest(target, kGuestCallBlocks) == ExitReason::Returned;
    }
    --call_depth_;
    for (u32 i = 0; i < 8; ++i) {
        regs.d[i] = cpu.d[i];
        if (i < 7) {
            regs.a[i] = cpu.a[i];
        }
    }
    regs.ccr = cpu.sr & 0x1Fu;
    // A run that ended stays ended, as it did.
    const ExitReason exit = cpu.exit;
    const u32 trap = cpu.trap_number;
    const u32 fault = cpu.fault_addr;
    cpu = caller;
    if (!ran) {
        cpu.exit = exit;
        cpu.trap_number = trap;
        cpu.fault_addr = fault;
        return HOMBRE_E_FAILED;
    }
    return HOMBRE_OK;
}

i32 Exec::run_for_patch(u32 target, u32 vec, HombreRegs& regs) {
    const u32 original = vector_stub(vec);
    // A patch starts with no exit set: one here ended a call the patch
    // made.
    if (m_->cpu.exit != ExitReason::None) {
        // No 68000 code starts for a run that has ended; a function that
        // starts none still runs, so that cleanup frees what it holds.
        const FunctionDef* def = def_of(vec);
        if (def == nullptr || !def->guest_free || original == 0) {
            regs.d[0] = def != nullptr ? def->failure : 0;
            return HOMBRE_E_FAILED;
        }
        const ExitReason ended = m_->cpu.exit;
        m_->cpu.exit = ExitReason::None;
        const i32 status = run_target(original, regs);
        m_->cpu.exit = ended;
        return status == HOMBRE_OK ? HOMBRE_RAN_ORIGINAL : status;
    }
    u32 at = 0;
    u16 line = 0;
    Bypass why = Bypass::Count;
    const bool native_code = ExecOps::native_line(*this, target, at, line);
    if (native_code ? host_stack_short(*m_) : refused(target, why)) {
        if (original == 0 || host_stack_short(*m_)) {
            return HOMBRE_E_FAILED;
        }
        const i32 status = run_target(original, regs);
        return status == HOMBRE_OK ? HOMBRE_RAN_ORIGINAL : status;
    }
    return run_target(target, regs);
}

i32 Exec::patch_call_old(const NativePatch& patch, u32 outside, HombreRegs& regs) {
    // The call carries on the caller's own request, and claims as it would.
    const u32 inside = internal_calls_;
    internal_calls_ = outside;
    const i32 status = run_for_patch(patch.replaced, patch.vector, regs);
    internal_calls_ = inside;
    return status;
}

i32 Exec::patch_call(u32 library, i32 offset, HombreRegs& regs) {
    Bus b(*m_);
    const u32 down = 0u - static_cast<u32>(offset);
    if (library == 0 || offset >= 0 || (offset & 1) != 0 ||
        down > b.r16(library + LIB_NEGSIZE) || !b.ok()) {
        return HOMBRE_E_VECTOR;
    }
    return run_for_patch(library - down, library - down, regs);
}

void Exec::write_vector(u32 lib, u32 vec, u32 function) {
    Bus b(*m_);
    const VectorStub* stands = stub_of(vec);
    if (stands != nullptr && stands->stub == function) {
        b.w32(vec, stands->original);
        b.w16(vec + 4, stands->tail);
    } else {
        b.w16(vec, native::kJmpAbsL);
        b.w32(vec + 2, function);
    }
    b.w8(lib + LIB_FLAGS, static_cast<u8>(b.r8(lib + LIB_FLAGS) | LIBF_CHANGED));
    ExecOps::sum_library(b, lib);
    m_->jit->flush();
}

}
