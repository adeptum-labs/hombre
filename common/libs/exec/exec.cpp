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

#include "exec.hpp"

#include "../../forbid_gate.hpp"
#include "../../hardware/address_map.hpp"
#include "../../hardware/rom_image.hpp"
#include "../../hardware/video_timing.hpp"
#include "../../m68k_frame.hpp"

#include <algorithm>
#include <utility>

namespace hombre {

using m68k::CpuModel;
using m68k::CpuState;
using m68k::ExitReason;
using m68k::GuestMemory;
using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;

namespace {

constexpr u32 kLowestFree = 0x408;  // past the Jit's Halt and Returned stubs
// exec's vector table spans every negative d16(A6) displacement, so a call
// to any vector exec does not implement reaches the unimplemented native.
constexpr u32 kExecNegSize = 32768;
constexpr u32 kExecStrings = 104;
constexpr u32 kExecBlock = kExecNegSize + SYSBASESIZE + kExecStrings;

// A memory pool's header, and the header in front of each pooled block.
constexpr u32 kPoolFlags = 0;
constexpr u32 kPoolPuddle = 4;
constexpr u32 kPoolThresh = 8;
constexpr u32 kPoolHead = 12;
constexpr u32 kPoolSize = 16;
constexpr u32 kPooledNext = 0;
constexpr u32 kPooledTotal = 4;
constexpr u32 kPooledPrev = 8;
constexpr u32 kPooledTag = 12;
constexpr u32 kPooledHeader = 16;
// The tag of a block is its pool's address with these bits flipped.
constexpr u32 kPooledTagMask = 0x504F4F4C;
// The longest chain of blocks a pool is followed through: a loop in guest
// memory ends there.
constexpr u32 kMaxPooledBlocks = 1u << 24;
constexpr u32 kGuestCallBlocks = 1u << 24;
// Calls into 68000 code nested in one another, at most. A level takes
// from under 1 KiB (a BOOPSI class) to about 5 KiB (a command or script
// inside another) of the host stack, so this count alone does not keep a
// task's stack from running out: each nested run also needs the host
// stack the Jit's probe reports to have Jit::kNestedRunStackBytes left.
constexpr u32 kMaxCallDepth = 12;
constexpr u32 kMaxLoadDepth = 3;
// How long a task waits at a time for another to load a provided library.
constexpr u64 kProviderWaitUs = 1000;
constexpr u32 kMaxListNodes = 1u << 20;
constexpr u32 kMaxVectors = 0xFFFC / LIB_VECTSIZE;  // lib_NegSize is a UWORD
constexpr u32 kMaxName = 256;
constexpr u32 kMaxSegments = 64;
constexpr u32 kMaxInitCommands = 1u << 16;
constexpr u32 kMaxQueued = 4096;

// The interrupts with server chains: PORTS, COPER, VERTB, EXTER and NMI.
constexpr u32 kServerInterrupts[] = {3, 4, 5, 13, 15};
constexpr u32 kIntVertb = 5;
// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
// The vertical blank task: its Task with its name after it, its stack, the
// signal that wakes it, and the blocks a server may run before it is taken
// off its chain.
constexpr char kVertbName[] = "vertical blank";
constexpr u32 kVertbNameAt = 92;
constexpr u32 kVertbTaskBytes = kVertbNameAt + sizeof kVertbName;
constexpr u32 kVertbStackBytes = 8192;
constexpr i8 kVertbPriority = 127;
constexpr u32 kVertbWake = 16;
constexpr u64 kServerBlocks = 1ull << 22;
constexpr u32 kMaxServers = 256;
constexpr u32 kCustomChips = 0xDFF000;
constexpr u32 kTaskMemEntry = 74;  // tc_MemEntry, which dos.hpp names
constexpr u32 kMaxMemLists = 4096;
// The highest address, plus one, that a 24-bit program reaches.
constexpr u32 kHeaderReach = 0x1000000;
// The MemEntries RemTask takes from a task's tc_MemEntry, at most.
constexpr u32 kMaxTaskMemEntries = 4096;
constexpr char kExecName[] = "exec.library";
constexpr char kCommodities[] = "commodities.library";
constexpr char kExecIdString[] = "exec 60.0 (Hombre)\r\n";
constexpr char kChipName[] = "chip memory";
constexpr char kFastName[] = "expansion memory";
constexpr u32 kMemoryTypes = MEMF_PUBLIC | MEMF_CHIP | MEMF_FAST;
constexpr u8 kChipPriority = static_cast<u8>(-10);
constexpr u8 kFastPriority = 0;
// CacheControl's instruction-cache clear bit.
constexpr u32 CACRF_ClearI = 1u << 3;

constexpr u32 round8(u32 v) {
    return (v + 7) & ~7u;
}

// Whether a host of several processors gives every service they need, and
// the caller is the first of them.
bool serves_several(const TaskHost& h) {
    return h.create != nullptr && h.switch_to != nullptr && h.destroy != nullptr &&
           h.core != nullptr && h.core_count != nullptr && h.kick != nullptr &&
           h.halt != nullptr && h.serialize != nullptr && h.relax != nullptr &&
           h.core(h.ctx) == 0;
}

// Ends the run unless it has ended already.
void end_run(Machine& m, ExitReason why) {
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.exit = why;
    }
}

// Ends the run with BusError when a native is given a null guest pointer.
void fault_null(Bus& b) {
    b.bytes_at(0, b.machine().mem.size + 1);
}

// Reads the free chunk at addr and checks it: 8-aligned, at or above floor,
// at least 8 bytes, and ending at or below upper.
bool read_chunk(const GuestMemory& mem, u32 addr, u32 floor, u32 upper, u32& next, u32& bytes) {
    if ((addr & 7) != 0 || addr < floor || addr >= upper) {
        return false;
    }
    if (!mem.read32(addr + MC_NEXT, next) || !mem.read32(addr + MC_BYTES, bytes)) {
        return false;
    }
    return bytes >= MC_SIZE && (bytes & 7) == 0 && static_cast<u64>(addr) + bytes <= upper;
}

// The blocks AllocAbs takes for the bytes at location: the start rounded
// down to a block, the size rounded up to cover the odd bytes below the
// location too. False for a request that cannot be a block.
bool abs_extent(const Machine& m, u32 location, u32 bytes, u32& start, u32& size) {
    const u32 at = native::guest_address(m, location);
    const u64 total = static_cast<u64>(bytes) + (at & 7);
    if (bytes == 0 || total > 0xFFFFFFF8u) {
        return false;
    }
    start = at & ~7u;
    size = round8(static_cast<u32>(total));
    return true;
}

void log_corrupt_memory_list() {
    LogLine().text("exec: memory list is corrupt").send();
}

void put_string(Bus& b, u32 at, const char* s) {
    for (u32 i = 0;; ++i) {
        b.w8(at + i, static_cast<u8>(s[i]));
        if (s[i] == '\0') {
            return;
        }
    }
}

void new_list(Bus& b, u32 list, u8 type) {
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
    b.w8(list + LH_TYPE, type);
}

// --- lists ---------------------------------------------------------------

void add_head(Bus& b, u32 list, u32 node) {
    const u32 head = b.r32(list + LH_HEAD);
    b.w32(node + LN_SUCC, head);
    b.w32(node + LN_PRED, list + LH_HEAD);
    b.w32(head + LN_PRED, node);
    b.w32(list + LH_HEAD, node);
}

void add_tail(Bus& b, u32 list, u32 node) {
    const u32 last = b.r32(list + LH_TAILPRED);
    b.w32(node + LN_SUCC, list + LH_TAIL);
    b.w32(node + LN_PRED, last);
    b.w32(last + LN_SUCC, node);
    b.w32(list + LH_TAILPRED, node);
}

void remove(Bus& b, u32 node) {
    const u32 succ = b.r32(node + LN_SUCC);
    const u32 pred = b.r32(node + LN_PRED);
    b.w32(pred + LN_SUCC, succ);
    b.w32(succ + LN_PRED, pred);
}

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

void log_endless_list(u32 list) {
    LogLine().text("exec: list at ").hex(list).text(" has no end").send();
}

// Inserts node before the first node of lower priority.
void enqueue(Bus& b, u32 list, u32 node) {
    const u32 pri = b.r8(node + LN_PRI) ^ 0x80;  // signed order as unsigned
    u32 n = b.r32(list + LH_HEAD);
    for (u32 count = 0;; ++count) {
        if (count == kMaxListNodes) {
            log_endless_list(list);
            return;
        }
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok()) {
            return;
        }
        if (succ == 0 || (b.r8(n + LN_PRI) ^ 0x80) < pri) {
            break;
        }
        n = succ;
    }
    const u32 pred = b.r32(n + LN_PRED);
    b.w32(node + LN_SUCC, n);
    b.w32(node + LN_PRED, pred);
    b.w32(pred + LN_SUCC, node);
    b.w32(n + LN_PRED, node);
}

// The first node after start (a list header or a node) whose name matches.
template <typename Match>
u32 find_node(Bus& b, u32 start, Match match) {
    u32 n = b.r32(start + LN_SUCC);
    for (u32 count = 0; count < kMaxListNodes; ++count) {
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return 0;
        }
        const u32 name = b.r32(n + LN_NAME);
        if (name != 0 && match(name)) {
            return n;
        }
        if (!b.ok()) {
            return 0;
        }
        n = succ;
    }
    log_endless_list(start);
    return 0;
}

// Whether two host strings are the same, byte for byte.
bool same_name_text(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// Whether a host library name fits in kMaxName bytes with its end.
bool fits_name(const char* name) {
    for (u32 i = 0; i < kMaxName; ++i) {
        if (name[i] == '\0') {
            return true;
        }
    }
    return false;
}

u32 find_name(Bus& b, u32 start, const char* name) {
    return find_node(b, start, [&](u32 node_name) { return b.equals(node_name, name); });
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

bool host_stack_short(const Machine& m) {
    return m.jit != nullptr && m.jit->host_stack_short();
}

void log_too_deep(bool by_count) {
    LogLine().text(by_count ? "exec: calls into 68000 code nested too deep"
                            : "exec: calls into 68000 code nested too deep for the host stack")
        .send();
}

// Calls 68000 code from a native. It saves the registers when made; the
// caller then sets the arguments in the CPU and calls run(), which on a
// return keeps D0, D1 and A3 and puts every register back as it was saved.
class GuestCall {
public:
    GuestCall(u32& depth, Bus& bus) : depth_(depth), bus_(bus), cpu_(bus.machine().cpu) {
        for (u32 i = 0; i < 8; ++i) {
            d_[i] = cpu_.d[i];
            a_[i] = cpu_.a[i];
        }
    }

    // False if the run ended in the called code or could not start; the
    // native must then return at once. The data and address registers are
    // put back either way; the exit, pc and fault stay as the run left them.
    bool run(u32 entry) {
        // A run that has ended stays ended: no call starts it again.
        if (!bus_.ok() || native::run_ended(bus_.machine())) {
            bus_.stop();
            return false;
        }
        if (depth_ >= kMaxCallDepth || host_stack_short(bus_.machine())) {
            log_too_deep(depth_ >= kMaxCallDepth);
            end_run(bus_.machine(), ExitReason::Unimplemented);
            bus_.stop();
            return false;
        }
        ++depth_;
        const ExitReason why = bus_.machine().jit->call_guest(entry, kGuestCallBlocks);
        --depth_;
        d0_ = cpu_.d[0];
        d1_ = cpu_.d[1];
        a3_ = cpu_.a[3];
        for (u32 i = 0; i < 8; ++i) {
            cpu_.d[i] = d_[i];
            cpu_.a[i] = a_[i];
        }
        if (why != ExitReason::Returned) {
            bus_.stop();
            return false;
        }
        return true;
    }

    u32 d0() const { return d0_; }
    u32 d1() const { return d1_; }
    u32 a3() const { return a3_; }

private:
    u32& depth_;
    Bus& bus_;
    CpuState& cpu_;
    u32 d_[8];
    u32 a_[8];
    u32 d0_ = 0;
    u32 d1_ = 0;
    u32 a3_ = 0;
};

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

void read_task_name(Machine& m, u32 task_addr, char (&out)[kMaxName]) {
    if (task_addr != 0) {
        Bus b(m);
        const u32 ptr = b.r32(task_addr + LN_NAME);
        if (b.ok() && ptr != 0 && b.string(ptr, out, sizeof out) && out[0] != '\0') {
            return;
        }
    }
    static constexpr char kUnnamed[] = "(unnamed)";
    for (u32 i = 0; i < sizeof kUnnamed; ++i) {
        out[i] = kUnnamed[i];
    }
}

}

// The exec natives. A member of no instance: each gets the Exec as its
// context (or a LibraryInfo for the unimplemented vectors).
struct ExecOps {
    static Exec& of(void* ctx) { return *static_cast<Exec*>(ctx); }

    // --- vectors exec itself fills ---------------------------------------

    static void unimplemented(void* ctx, Machine& m) {
        const Exec::LibraryInfo& info = *static_cast<const Exec::LibraryInfo*>(ctx);
        // Reached through the stub SetFunction made of a vector, the call is
        // that vector's.
        const u32 at = info.exec->vector_of_stub(m.cpu.pc - 2);
        LogLine().stem(info.name).text(": unimplemented LVO -").dec(info.base - at).send();
        m.cpu.pc = at;
        m.cpu.trap_number = 10;
        end_run(m, ExitReason::Unimplemented);
    }

    static void lib_open(void*, Machine& m) {
        Bus b(m);
        const u32 lib = m.cpu.a[6];
        b.w16(lib + LIB_OPENCNT, b.r16(lib + LIB_OPENCNT) + 1);
        b.w8(lib + LIB_FLAGS, b.r8(lib + LIB_FLAGS) & ~LIBF_DELEXP);
        native::set_result(m, lib);
    }

    static void lib_close(void*, Machine& m) {
        Bus b(m);
        const u32 lib = m.cpu.a[6];
        const u32 count = b.r16(lib + LIB_OPENCNT);
        if (count != 0) {
            b.w16(lib + LIB_OPENCNT, count - 1);
        }
        native::set_result(m, 0);
    }

    static void lib_null(void*, Machine& m) { native::set_result(m, 0); }

    // GetCC: what MOVE SR,D0 gives a 68000 program, with the system byte
    // left out: the condition codes in the low word of D0, which is all
    // that changes.
    static void get_cc(void*, Machine& m) {
        native::set_result(m, (m.cpu.d[0] & 0xFFFF0000u) | (m.cpu.sr & 0xFFu));
    }

    // SetSR: the condition codes change and the old register comes back in
    // D0. The supervisor bit and the interrupt level stay as the kernel has
    // them: the model banks no A7 and delivers no guest interrupt, so a
    // caller that switched either would only lock itself out of privileged
    // instructions or belie the level translated code sees. The trace bit is
    // not modelled either, so it stays too. Bits 5 to 7 are no 68000 bits.
    static void set_sr(void*, Machine& m) {
        const u32 old = m.cpu.sr;
        const u32 change = m.cpu.d[1] & 0x1F;
        m.cpu.sr = static_cast<u16>((old & ~change) | (m.cpu.d[0] & change));
        native::set_result(m, old);
    }

    // Debug: there is no ROMWack to run, so only the call is noted.
    static void debug(void*, Machine& m) {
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
    static void supervisor(void* ctx, Machine& m) {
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
    static void super_state(void*, Machine& m) {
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
    static void user_state(void* ctx, Machine& m) {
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
    static void stack_swap(void* ctx, Machine& m) {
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

    // --- memory ----------------------------------------------------------

    // The natives run exec's own code, the gates' bodies, and claim for the
    // calling program what it asked for.
    static void alloc_mem(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 block = e.alloc(m.cpu.d[0], m.cpu.d[1]);
        e.claim_for_program(block, m.cpu.d[0]);
        native::set_result(m, block);
    }

    static void free_mem(void* ctx, Machine& m) { of(ctx).free(m.cpu.a[1], m.cpu.d[0]); }

    static void allocate(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).allocate_body(m.cpu.a[0], m.cpu.d[0]));
    }

    static void deallocate(void* ctx, Machine& m) {
        of(ctx).deallocate_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]);
    }

    static void alloc_abs(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 block = e.alloc_abs_body(m.cpu.d[0], m.cpu.a[1]);
        u32 start = 0;
        u32 size = 0;
        if (block != 0 && abs_extent(m, block, m.cpu.d[0], start, size)) {
            e.claim_for_program(start, size);
        }
        native::set_result(m, block);
    }

    static void alloc_entry(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).alloc_entry_body(m.cpu.a[0]));
    }

    static void free_entry(void* ctx, Machine& m) { of(ctx).free_entry_body(m.cpu.a[0]); }

    static void avail_mem(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).avail_mem_body(m.cpu.d[1]));
    }

    static void type_of_mem(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).type_of_mem_body(m.cpu.a[1]));
    }

    static void alloc_vec(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 bytes = m.cpu.d[0];
        const u32 memory = e.alloc_vec_body(bytes, m.cpu.d[1]);
        if (memory != 0) {
            e.claim_for_program(memory - 8, bytes + 8);
        }
        native::set_result(m, memory);
    }

    static void free_vec(void* ctx, Machine& m) { of(ctx).free_vec_body(m.cpu.a[1]); }

    static void create_pool(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 pool = e.create_pool_body(m.cpu.d[0], m.cpu.d[1], m.cpu.d[2]);
        e.claim_for_program(pool, kPoolSize);
        native::set_result(m, pool);
    }

    static void delete_pool(void* ctx, Machine& m) { of(ctx).delete_pool_body(m.cpu.a[0]); }

    static void alloc_pooled(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 bytes = m.cpu.d[0];
        const u32 memory = e.alloc_pooled_body(m.cpu.a[0], bytes);
        if (memory != 0) {
            e.claim_for_program(memory - kPooledHeader, bytes + kPooledHeader);
        }
        native::set_result(m, memory);
    }

    static void free_pooled(void* ctx, Machine& m) {
        of(ctx).free_pooled_body(m.cpu.a[0], m.cpu.a[1]);
    }

    static void copy_mem(void*, Machine& m) {
        Bus b(m);
        const u32 src = m.cpu.a[0];
        const u32 dst = m.cpu.a[1];
        const u32 bytes = m.cpu.d[0];
        if (bytes == 0) {
            return;
        }
        const u8* from = b.bytes_at(src, bytes);
        u8* to = from != nullptr ? b.bytes_at(dst, bytes) : nullptr;
        if (to == nullptr) {
            return;
        }
        if (to < from) {
            for (u32 i = 0; i < bytes; ++i) {
                to[i] = from[i];
            }
        } else {
            for (u32 i = bytes; i > 0; --i) {
                to[i - 1] = from[i - 1];
            }
        }
        // Loaders copy code over code and jump to it without a cache clear.
        if (m.jit != nullptr) {
            m.jit->memory_written(dst, bytes);
        }
    }

    static void cache_clear(void*, Machine& m) { m.jit->flush(); }

    // The processor's caches are the host's, which keeps them coherent with
    // DMA: the address is the one to give the hardware, the whole length
    // can go at once, and after the DMA there is nothing to flush.
    static void cache_pre_dma(void*, Machine& m) { native::set_result(m, m.cpu.a[0]); }
    static void cache_post_dma(void*, Machine&) {}

    // CacheControl(bits D0, mask D1): the translations are the only cache,
    // so the bits are kept and the old ones come back. A 68020's CACR keeps
    // the enable and freeze bits, and ClearI drops the translations.
    static void cache_control(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 old = e.cache_bits_;
        const u32 bits = m.cpu.d[0] & m.cpu.d[1];
        e.cache_bits_ = (old & ~m.cpu.d[1]) | bits;
        if (m.jit != nullptr && m.jit->cpu_model() == CpuModel::M68020) {
            m.jit->control().cacr = e.cache_bits_ & 0x3;
        }
        if ((bits & CACRF_ClearI) != 0) {
            m.jit->flush();
        }
        native::set_result(m, old);
    }

    // AddMemList: the area at base becomes a region of its own, its header
    // and first free chunk at its start, and is put on MemList by its
    // priority. A range that is unaligned, too small for the header and a
    // chunk, outside guest memory, below the free memory, over the hardware
    // window or memory exec already hands out, or one the region table has
    // no room for is left alone. Chip memory out of the reach of 24 bits is
    // allocatable but stays off the list, as init leaves it.
    static void add_mem_list_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 size = m.cpu.d[0];
        const u32 base = native::guest_address(m, m.cpu.a[0]);
        const u64 end = static_cast<u64>(base) + size;
        if (base < e.free_start_ || (base & 7) != 0 || end > m.mem.ram_size ||
            (base < kHardwareEnd && end > kHardwareStart) ||
            e.region_count_ == Exec::kMaxRegions) {
            return;
        }
        for (u32 i = 0; i < e.region_count_; ++i) {
            if (base < e.regions_[i].upper && end > e.regions_[i].header) {
                return;
            }
        }
        Bus b(m);
        const u32 attributes = m.cpu.d[1] & 0xFFFF;
        const u8 priority = static_cast<u8>(m.cpu.d[2]);
        u32 at = 0;
        while (at < e.region_count_ &&
               static_cast<i8>(b.r8(e.regions_[at].header + LN_PRI)) >=
                   static_cast<i8>(priority)) {
            ++at;
        }
        if (!e.make_region(b, base, static_cast<u32>(end), attributes,
                           priority)) {
            return;
        }
        std::rotate(e.regions_ + at, e.regions_ + e.region_count_ - 1,
                    e.regions_ + e.region_count_);
        b.w32(base + LN_NAME, m.cpu.a[1]);
        if (!((attributes & MEMF_CHIP) != 0 && base + MH_SIZE >= kHeaderReach)) {
            enqueue(b, e.base_ + MemList, base);
        }
    }

    // SumKickData: the checksum of the KickMemPtr MemList chain and the
    // KickTagPtr arrays, as the ROM's delta list has them: each list adds
    // its address, its entry count and its entries' addresses and lengths;
    // each tag array adds its pointers up to its terminator, a pointer with
    // bit 31 set leading to the next array instead. Cycles and sizes past
    // the bounds end the walk with what was summed so far; each walk adds
    // at most kMaxListNodes entries or tags in all, so that long lists that
    // link back to themselves end it as soon as short ones do.
    static void sum_kick_data(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        u32 sum = 0;
        u32 list = b.r32(e.base_ + KickMemPtr);
        u32 summed = 0;
        for (u32 lists = 0; list != 0 && b.ok(); ++lists) {
            const u32 entries = b.r16(list + ML_NUMENTRIES);
            if (lists == kMaxMemLists || entries > kMaxListNodes - summed) {
                log_endless_list(list);
                break;
            }
            summed += entries;
            sum += list;
            sum += entries;
            for (u32 i = 0; i < entries; ++i) {
                const u32 at = list + ML_ME + i * ME_SIZE;
                sum += b.r32(at + ME_ADDR);
                sum += b.r32(at + ME_LENGTH);
            }
            list = b.r32(list + LN_SUCC);
        }
        u32 tags = b.r32(e.base_ + KickTagPtr);
        summed = 0;
        for (u32 arrays = 0; tags != 0 && b.ok(); ++arrays) {
            if (arrays == kMaxMemLists) {
                log_endless_list(tags);
                break;
            }
            const u32 array = tags;
            for (u32 i = 0;; ++i, ++summed) {
                if (summed == kMaxListNodes) {
                    log_endless_list(array);
                    tags = 0;
                    break;
                }
                const u32 tag = b.r32(array + i * 4);
                if (!b.ok() || tag == 0) {
                    tags = 0;
                    break;
                }
                if ((tag & 0x80000000u) != 0) {
                    tags = tag & 0x7FFFFFFFu;
                    break;
                }
                sum += tag;
            }
        }
        native::set_result(m, sum);
    }

    // --- lists -----------------------------------------------------------

    static void insert_node(void*, Machine& m) {
        Bus b(m);
        insert(b, m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]);
    }

    static void add_head_node(void*, Machine& m) {
        Bus b(m);
        add_head(b, m.cpu.a[0], m.cpu.a[1]);
    }

    static void add_tail_node(void*, Machine& m) {
        Bus b(m);
        add_tail(b, m.cpu.a[0], m.cpu.a[1]);
    }

    // NewMinList: a MinList is the three pointers of a List, with no type.
    static void new_min_list(void*, Machine& m) {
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

    static void remove_node(void*, Machine& m) {
        Bus b(m);
        remove(b, m.cpu.a[1]);
    }

    // --- resources -------------------------------------------------------

    // AddResource: the node at A1 goes on ResourceList by its priority.
    static void add_resource_lvo(void* ctx, Machine& m) {
        Bus b(m);
        enqueue(b, of(ctx).base_ + ResourceList, m.cpu.a[1]);
    }

    // RemResource: takes the node at A1 off ResourceList.
    static void rem_resource_lvo(void*, Machine& m) {
        Bus b(m);
        remove(b, m.cpu.a[1]);
    }

    // OpenResource: the resource named at A1 on ResourceList, or 0.
    static void open_resource_lvo(void* ctx, Machine& m) {
        Bus b(m);
        const u32 name = m.cpu.a[1];
        const u32 found =
            name == 0 ? 0
                      : find_node(b, of(ctx).base_ + ResourceList,
                                  [&](u32 n) { return b.equals(n, name); });
        native::set_result(m, found);
    }

    static void rem_head_node(void*, Machine& m) {
        Bus b(m);
        native::set_result(m, rem_head(b, m.cpu.a[0]));
    }

    static void rem_tail_node(void*, Machine& m) {
        Bus b(m);
        native::set_result(m, rem_tail(b, m.cpu.a[0]));
    }

    // AddIntServer(intNum D0, interrupt A1): the Interrupt joins the server
    // chain of the interrupt by its priority. Only the vertical blank chain
    // is ever called, once a frame; nothing raises the others.
    static void add_int_server(void* ctx, Machine& m) {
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
    static void rem_int_server(void* ctx, Machine& m) {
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
    static void cause(void* ctx, Machine& m) {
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

    static void enqueue_node(void*, Machine& m) {
        Bus b(m);
        enqueue(b, m.cpu.a[0], m.cpu.a[1]);
    }

    static void find_name_node(void*, Machine& m) {
        Bus b(m);
        const u32 name = m.cpu.a[1];
        const u32 found =
            name == 0 ? 0 : find_node(b, m.cpu.a[0], [&](u32 n) { return b.equals(n, name); });
        native::set_result(m, found);
    }

    // --- tasks and signals -----------------------------------------------

    static void preempt_hook(void* ctx) { of(ctx).maybe_preempt(); }
    static void attention_hook(void* ctx) { of(ctx).run_rescue(); }

    // The exit of the exception with a 68000 vector number.
    static ExitReason exit_of_vector(u32 vector) {
        switch (vector) {
        case 5: return ExitReason::DivideByZero;
        case 6: return ExitReason::Chk;
        case 8: return ExitReason::Privilege;
        case 4:
        case 10:
        case 11: return ExitReason::Illegal;
        default: return ExitReason::Trap;
        }
    }

    // The model exec takes its exceptions as.
    static CpuModel exception_model(const Machine& m) {
        return m.jit != nullptr ? m.jit->cpu_model() : CpuModel::M68000;
    }

    // Where the vector table lies: at vbr under a 68020, at 0 on a 68000.
    static u32 vector_table(const Machine& m) {
        return exception_model(m) == CpuModel::M68020 ? m.jit->control().vbr : 0;
    }

    // Writes the frame at the address.
    static void stack_frame(Bus& b, u32 at, const m68k::ExceptionFrame& frame) {
        for (u32 i = 0; i < frame.bytes; ++i) {
            b.w8(at + i, frame.data[i]);
        }
    }

    // An exception whose vector table entry a program took goes through the
    // vector table with the frame RTE expects of the model: 6 bytes on a
    // 68000, and on a 68020 the 8 or 12 of its format. The frame lies on
    // the task's current stack, or with banked stacks on the supervisor
    // stack. A vector that is missing or odd ends the run as the exception
    // would have.
    static bool machine_exception(Machine& m) {
        CpuState& cpu = m.cpu;
        const u32 vector = cpu.trap_number;
        const m68k::ExceptionFrame frame = m68k::exception_frame(
            exception_model(m), cpu.sr, cpu.pc, vector, cpu.insn_pc);
        const u32 sp = m68k::exception_stack(cpu) - frame.bytes;
        Bus b(m);
        const u32 handler = b.r32(vector_table(m) + vector * 4);
        if (!b.ok() || handler == 0 || (handler & 1) != 0 || (sp & 1) != 0 ||
            b.bytes_at(sp, frame.bytes) == nullptr) {
            LogLine().text("exec: exception ").dec(vector).text(" has no vector").send();
            return false;
        }
        stack_frame(b, sp, frame);
        if (!b.ok()) {
            return false;
        }
        if ((cpu.sr & 0x2000) == 0) {
            cpu.usp = cpu.a[7];
        }
        cpu.a[7] = sp;
        cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0x8000);
        cpu.pc = handler;
        return true;
    }

    // A processor exception either goes through the vector table, if the
    // vector holds a handler a program put there, or to the running task's
    // tc_TrapCode, which finds what exec gives it: supervisor mode, and on
    // A7 the vector number, then the frame of the model (6 bytes on a
    // 68000, 8 or 12 on a 68020). The handler takes the number off and
    // returns with RTE. A7 is not banked, so the frame lies on the task's
    // own stack; USP holds A7 as it was in user mode. A task with no handler
    // of its own ends, and so does one whose stack has no room for the
    // frame. On a boot-block machine only the program that owns the machine
    // takes the table: the tasks it starts keep their tc_TrapCode, as
    // before.
    static bool exception_hook(void* ctx) {
        Exec& e = of(ctx);
        if (e.exception_declined_) {
            e.exception_declined_ = false;
            return false;
        }
        if (e.m_ == nullptr || e.task_ == 0) {
            return false;
        }
        Machine& m = *e.m_;
        CpuState& cpu = m.cpu;
        Bus b(m);
        if (e.machine_owner_ == 0 || e.task_ == e.machine_owner_) {
            const u32 vector_handler = b.r32(vector_table(m) + cpu.trap_number * 4);
            if (!b.ok() || vector_handler != kSystemHandler) {
                return machine_exception(m);
            }
        }
        const u32 handler = b.r32(e.task_ + TC_TRAPCODE);
        const m68k::ExceptionFrame frame = m68k::exception_frame(
            exception_model(m), cpu.sr, cpu.pc, cpu.trap_number, cpu.insn_pc);
        const u32 top = m68k::exception_stack(cpu);
        const u32 sp = top - 4 - frame.bytes;
        const u32 lower = b.r32(e.task_ + TC_SPLOWER);
        const u32 upper = b.r32(e.task_ + TC_SPUPPER);
        // A handler that faults again would otherwise stack frames below the
        // task's stack until memory ran out.
        const bool overflows = top >= lower && top <= upper && sp < lower;
        if (!b.ok() || handler == 0 || handler == e.trap_stub_ || overflows || (sp & 1) != 0 ||
            b.bytes_at(sp, 4 + frame.bytes) == nullptr) {
            return false;
        }
        if ((cpu.sr & 0x2000) == 0) {
            cpu.usp = cpu.a[7];
        }
        b.w32(sp, cpu.trap_number);
        stack_frame(b, sp + 4, frame);
        cpu.a[7] = sp;
        cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0x8000);
        cpu.pc = handler;
        return true;
    }

    // What the translator asks of exec with several processors.
    static u32 core_hook(void* ctx) { return of(ctx).this_core(); }
    static bool may_release_hook(void* ctx) { return of(ctx).may_release(); }
    static void release_hook(void* ctx) { of(ctx).release_core(); }
    static bool acquire_hook(void* ctx) { return of(ctx).acquire_core(); }
    static void serialize_hook(void* ctx) {
        const TaskHost& host = of(ctx).task_host_;
        host.serialize(host.ctx);
    }
    static void relax_hook(void* ctx) {
        const TaskHost& host = of(ctx).task_host_;
        host.relax(host.ctx);
    }
    static void window_written_hook(void* ctx) { of(ctx).nest_changed(); }
    static u64 now_us_hook(void* ctx) {
        const TaskHost& host = of(ctx).task_host_;
        return host.now_us(host.ctx);
    }
    static void no_answer_hook(void* ctx, u32 cores) {
        const TaskHost& host = of(ctx).task_host_;
        host.no_answer(host.ctx, cores);
    }

    // Waits for something to become due, as the running task blocks: with
    // several processors the lock is dropped for the halt. False when
    // nothing outside can wake a task. may_switch is false where the task
    // keeps its processor whatever else is ready.
    static bool poll_idle(Exec& e, bool may_switch = true) {
        const SchedBusy busy(e);
        if (e.multi_) {
            // Blocking gives the others up, also what the code of a poll that
            // blocks here had claimed, which has it back as it goes on.
            const Exec::PollNest outer = std::exchange(e.poll_nest_, {});
            e.update_owner();
            if (e.task_host_.poll != nullptr) {
                const PollScope poll(e);
                e.task_host_.poll(e.task_host_.ctx);
            }
            e.run_rescue();
            bool input = true;
            if (e.m_->cpu.exit == ExitReason::None &&
                !(may_switch && e.next_task() != Exec::kNoTask)) {
                input = e.idle_core(may_switch);
                e.run_rescue();  // a request the halt ended for
            }
            e.poll_nest_ = outer;
            if (outer.active) {
                e.update_owner();
            }
            return input;
        }
        if (e.task_host_.idle != nullptr) {
            return e.task_host_.idle(e.task_host_.ctx);
        }
        if (e.idle_.poll != nullptr) {
            return e.idle_.poll(e.idle_.ctx);
        }
        return false;
    }

    static u32 sig_alloc_of(Exec& e, Bus& b, u32 addr) {
        return addr != 0 ? b.r32(addr + TC_SIGALLOC) : e.sig_alloc_;
    }

    static void store_sig_alloc_of(Exec& e, Bus& b, u32 addr, u32 value) {
        if (addr != 0) {
            b.w32(addr + TC_SIGALLOC, value);
        } else {
            e.sig_alloc_ = value;
        }
    }

    static u32 signals_of(Exec& e, Bus& b, u32 addr) {
        return addr != 0 ? b.r32(addr + TC_SIGRECVD) : e.signals_;
    }

    static void store_signals_of(Exec& e, Bus& b, u32 addr, u32 value) {
        if (addr != 0) {
            b.w32(addr + TC_SIGRECVD, value);
        } else {
            e.signals_ = value;
        }
    }

    static u32 sig_alloc(Exec& e, Bus& b) { return sig_alloc_of(e, b, e.task_); }
    static void store_sig_alloc(Exec& e, Bus& b, u32 value) {
        store_sig_alloc_of(e, b, e.task_, value);
    }
    static u32 signals(Exec& e, Bus& b) { return signals_of(e, b, e.task_); }
    static void store_signals(Exec& e, Bus& b, u32 value) {
        store_signals_of(e, b, e.task_, value);
    }

    // True for a task the scheduler holds or the boot task.
    static bool known_task(const Exec& e, u32 addr) {
        return addr != 0 && (e.sched_.find(addr) >= 0 || addr == e.tasks_[0].task_addr);
    }

    // Signals a task exec knows. An address that is not a scheduled task and
    // not the boot task may be freed memory and is only logged.
    static void signal_task(Exec& e, Bus& b, u32 task_addr, u32 mask) {
        const u32 addr = native::guest_address(*e.m_, task_addr);
        if (addr == 0) {
            return;
        }
        if (!known_task(e, addr)) {
            if (e.unknown_signal_addr_ != addr) {
                e.unknown_signal_addr_ = addr;
                LogLine().text("exec: Signal to unknown task ").hex(addr).send();
            }
            return;
        }
        const u32 old = b.r32(addr + TC_SIGRECVD);
        const u32 recvd = old | mask;
        b.w32(addr + TC_SIGRECVD, recvd);
        if (!b.ok()) {
            return;
        }
        const i32 id = e.sched_.find(addr);
        if (id < 0) {
            return;
        }
        if (e.sched_.slot(static_cast<u32>(id)).state == TaskState::Waiting) {
            const u32 wanted = b.r32(addr + TC_SIGWAIT);
            if (!b.ok()) {
                return;
            }
            const bool ctrl_c = (recvd & SIGBREAKF_CTRL_C) != 0;
            // Ctrl+C also cuts a non-boot task's Delay short.
            const bool wake = e.tasks_[id].sleeping
                                  ? ((ctrl_c && id != 0 && !e.tasks_[id].sleep_quiet) ||
                                     (recvd & e.tasks_[id].sleep_signals) != 0)
                                  : ((recvd & wanted) != 0 || (id == 0 && ctrl_c));
            if (wake) {
                wake_sleeper(e, b, addr, id);
            }
        }
    }

    // Makes the waiting task at addr, in slot id, ready to run.
    static void wake_sleeper(Exec& e, Bus& b, u32 addr, i32 id) {
        const bool linked = e.unlink_task(addr);
        b.w8(addr + TC_STATE, TS_READY);
        e.sched_.wake(id);
        if (linked) {
            enqueue(b, e.base_ + TaskReady, addr);
        } else {
            e.rebuild_task_lists();
        }
        if (e.sched_.should_switch_now()) {
            e.pending_switch() = true;
        }
        e.kick_cores();
    }

    static void forbid(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        b.w8(e.base_ + TDNestCnt, b.r8(e.base_ + TDNestCnt) + 1);
        (void)e.pass_forbid_gates(Exec::GateAt::Call);
        e.update_owner();
    }

    static void permit(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        nest(e, m, TDNestCnt, 0xFF);
        if (e.nest_count(TDNestCnt) < 0) {
            e.restart_forbid_clock(e.sched_.current());
        }
        if (!e.forbidden() && e.sched_.should_switch_now()) {
            e.pending_switch() = true;
        }
        e.kick_cores();
    }

    static void disable(void* ctx, Machine& m) { nest(of(ctx), m, IDNestCnt, 1); }

    static void enable(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        nest(e, m, IDNestCnt, 0xFF);
        if (e.softint_pending_ && e.at_open_native()) {
            e.run_softints();
        }
        if (!e.forbidden() && e.sched_.should_switch_now()) {
            e.pending_switch() = true;
        }
        e.kick_cores();
    }

    static void nest(Exec& e, Machine& m, u32 field, u32 step) {
        Bus b(m);
        b.w8(e.base_ + field, b.r8(e.base_ + field) + step);
        e.update_owner();
    }

    static void add_task_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 task_raw = m.cpu.a[1];
        const u32 task = native::guest_address(m, task_raw);
        const u32 spawned = e.spawn_body(task, m.cpu.a[2], m.cpu.a[3], false);
        native::set_result(m, spawned != 0 ? task_raw : 0);
    }

    static bool restore_task_from_wait(Exec& e, Bus& b, i32 cur, u32 cur_addr) {
        if (!e.sched_.valid(cur)) {
            b.stop();
            return false;
        }
        e.restart_forbid_clock(cur);
        if (e.sched_.slot(static_cast<u32>(cur)).suspended) {
            e.hold_while_suspended(false);
        }
        const TaskState st = e.sched_.slot(static_cast<u32>(cur)).state;
        if (st == TaskState::Running) {
            if (cur_addr != 0) {
                b.w32(cur_addr + TC_SIGWAIT, 0);
            }
            e.update_owner();
            return true;
        }
        if (st != TaskState::Waiting && st != TaskState::Ready) {
            b.stop();
            return false;
        }
        const bool linked = cur_addr == 0 || e.unlink_task(cur_addr);
        if (cur_addr != 0) {
            b.w8(cur_addr + TC_STATE, TS_RUN);
            b.w32(cur_addr + TC_SIGWAIT, 0);
        }
        if (st == TaskState::Waiting) {
            e.sched_.wake(cur);
        }
        if (!e.sched_.switch_to(cur)) {
            b.stop();
            return false;
        }
        if (!linked) {
            e.rebuild_task_lists();
        }
        e.kick_cores();
        e.update_owner();
        return true;
    }

    // Whether another processor removed the task in slot.
    static bool removed_elsewhere(const Exec& e, i32 slot) {
        return e.multi_ && slot >= 0 &&
               e.sched_.slot(static_cast<u32>(slot)).state == TaskState::Removed;
    }

    // Wakes the boot task, as every task waits: it takes over, to give its
    // command up.
    static void wake_boot_task(Exec& e, Bus& b) {
        e.abort_to_boot_task_ = true;
        if (e.sched_.slot(0).state == TaskState::Waiting) {
            const u32 boot_addr = e.tasks_[0].task_addr;
            if (boot_addr != 0) {
                e.unlink_task(boot_addr);
                b.w8(boot_addr + TC_STATE, TS_READY);
            }
            e.sched_.wake(0);
            if (boot_addr != 0) {
                enqueue(b, e.base_ + TaskReady, boot_addr);
            }
            e.kick_cores();
        }
    }

    // Says once that nothing is left to wake any task.
    static void note_every_task_waits(Exec& e) {
        if (!e.every_task_waits_logged_) {
            e.every_task_waits_logged_ = true;
            LogLine().text("exec: every task waits").send();
        }
    }

    static void switch_away_after_block(Exec& e, Bus& b, i32 cur, u32 cur_addr, bool is_remove) {
        Machine& m = b.machine();
        for (;;) {
            i32 next = e.next_task();
            while (next == Exec::kNoTask) {
                // With several processors a removed task with none to follow
                // it is left at once.
                if (is_remove && e.multi_) {
                    e.leave_removed(cur);
                    return;
                }
                e.expire_timers();
                if (!is_remove && m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return;
                }
                if (is_remove && m.cpu.exit != ExitReason::None) {
                    m.cpu.exit = ExitReason::None;
                }
                next = e.next_task();
                if (next != Exec::kNoTask) {
                    break;
                }
                const bool can_wake = poll_idle(e);
                // A task removed while it waited is left for good.
                is_remove = is_remove || removed_elsewhere(e, cur);
                if (!is_remove && m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return;
                }
                if (is_remove && m.cpu.exit != ExitReason::None) {
                    m.cpu.exit = ExitReason::None;
                }
                e.expire_timers();
                if (!is_remove && m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return;
                }
                if (is_remove && m.cpu.exit != ExitReason::None) {
                    m.cpu.exit = ExitReason::None;
                }
                if (!is_remove && cur == 0 && (signals(e, b) & SIGBREAKF_CTRL_C) != 0 &&
                    e.sched_.slot(0).state == TaskState::Waiting && !e.tasks_[0].sleeping) {
                    if (cur_addr != 0) {
                        e.unlink_task(cur_addr);
                        b.w8(cur_addr + TC_STATE, TS_READY);
                    }
                    e.sched_.wake(0);
                    if (cur_addr != 0) {
                        enqueue(b, e.base_ + TaskReady, cur_addr);
                    }
                }
                next = e.next_task();
                const bool timer_pending = e.task_host_.now_us != nullptr && e.has_pending_timers();
                if (next == Exec::kNoTask && !can_wake && !timer_pending && !e.others_may_run()) {
                    if (!is_remove && cur == 0 && e.sched_.active_count() == 1) {
                        if (restore_task_from_wait(e, b, 0, cur_addr)) {
                            LogLine().text("exec: Wait with no signals pending").send();
                            end_run(m, ExitReason::Unimplemented);
                        }
                        b.stop();
                        return;
                    }
                    note_every_task_waits(e);
                    if (cur == 0) {
                        if (restore_task_from_wait(e, b, 0, cur_addr)) {
                            end_run(m, ExitReason::Unimplemented);
                        }
                        b.stop();
                        return;
                    }
                    wake_boot_task(e, b);
                    if (e.boot_elsewhere()) {
                        e.evict(static_cast<u32>(e.core_elsewhere(0)));
                        continue;
                    }
                    next = 0;
                    break;
                }
            }
            if (e.task_host_.switch_to == nullptr) {
                if (is_remove) {
                    end_run(m, ExitReason::Returned);
                } else if (restore_task_from_wait(e, b, cur, cur_addr)) {
                    end_run(m, ExitReason::Unimplemented);
                }
                b.stop();
                return;
            }
            if (!is_remove && next == cur) {
                if (!restore_task_from_wait(e, b, cur, cur_addr)) {
                    b.stop();
                }
                return;
            }
            if (e.switch_to_task(next)) {
                return;
            }
            if (!is_remove) {
                restore_task_from_wait(e, b, cur, cur_addr);
                end_run(m, ExitReason::Unimplemented);
                b.stop();
                return;
            }
        }
    }

    // Notes the MemLists on a removed task's tc_MemEntry, which RemTask
    // frees; they may hold the task and its stack, so the memory goes only
    // when the slot is released. A task Hombre made starts with that list
    // zeroed rather than empty, and one whose tail pred is 0 has none. A
    // list that comes back to a node it passed, or holds more than
    // kMaxTaskMemEntries entries in all, is taken only that far.
    static void take_task_mem_entries(Exec& e, Bus& b, u32 slot, u32 task) {
        const u32 list = task + kTaskMemEntry;
        u32 node = b.r32(list + LH_HEAD);
        if (!b.ok() || node == 0 || b.r32(list + LH_TAILPRED) == 0) {
            return;
        }
        std::vector<Exec::TaskContext::Owned>& owned = e.tasks_[slot].owned;
        std::vector<u32> seen;
        u32 entries = 0;
        for (u32 n = 0; node != list + LH_TAIL && n < kMaxMemLists; ++n) {
            if (node == 0 || std::find(seen.begin(), seen.end(), node) != seen.end()) {
                LogLine().text("exec: tc_MemEntry of task ").hex(task).text(" loops").send();
                return;
            }
            seen.push_back(node);
            const u32 next = b.r32(node + LN_SUCC);
            const u32 count = b.r16(node + ML_NUMENTRIES);
            if (!b.ok()) {
                return;
            }
            if (entries + count > kMaxTaskMemEntries) {
                LogLine().text("exec: tc_MemEntry of task ").hex(task).text(" too long").send();
                return;
            }
            entries += count;
            for (u32 i = 0; i < count; ++i) {
                const u32 at = node + ML_ME + i * ME_SIZE;
                owned.push_back({b.r32(at), b.r32(at + ME_LENGTH)});
            }
            owned.push_back({node, ML_ME + count * ME_SIZE});
            node = next;
        }
    }

    static void rem_task_id(Exec& e, Bus& b, i32 target_id) {
        Machine& m = b.machine();
        const i32 cur = e.sched_.current();
        if (!e.sched_.valid(target_id)) {
            return;
        }
        if (target_id == 0) {
            LogLine().text("exec: refusing to RemTask the boot task").send();
            return;
        }
        const Scheduler::Slot slot = e.sched_.slot(static_cast<u32>(target_id));
        const u32 target_addr = slot.task_addr;
        if (removed_elsewhere(e, target_id)) {
            // All that is left for a task another processor removed is for
            // its own processor to leave it.
            if (target_id == cur) {
                switch_away_after_block(e, b, cur, target_addr, true);
            }
            return;
        }
        // A task another processor runs or stands on executes nothing more
        // from here on.
        const i32 other = target_id == cur ? -1 : e.core_elsewhere(target_id);
        if (other >= 0) {
            m.jit->pause_world();
        }
        // The reply ports of its bids go with the task.
        e.remove_sem_waiter(static_cast<u32>(target_id), true);
        // Another task's locks go before the ends of its libraries, which
        // may need them; a task's own, nested in them, once those are done.
        if (target_id != cur) {
            e.remove_sem_waiter(static_cast<u32>(target_id));
            e.release_holds(native::guest_address(m, target_addr), 0);
        }
        if (target_addr != 0) {
            e.drop_timer_requests_of(target_addr);
        }
        e.hide_task(static_cast<u32>(target_id));
        bool relink = false;
        if ((slot.state == TaskState::Ready || slot.state == TaskState::Waiting) &&
            target_addr != 0) {
            relink = !e.unlink_task(target_addr);
        }
        e.remove_sem_waiter(static_cast<u32>(target_id));
        if (target_addr != 0) {
            b.w8(target_addr + TC_STATE, TS_REMOVED);
        }
        e.sched_.remove(target_id);
        e.tasks_[target_id].removed_by_other = target_id != cur;
        if (relink) {
            e.rebuild_task_lists();
        }
        if (target_addr != 0) {
            take_task_mem_entries(e, b, static_cast<u32>(target_id), target_addr);
        }
        if (other >= 0) {
            e.evict(static_cast<u32>(other));
        }
        e.kick_cores();
        e.task_ended(target_addr, target_id == cur);
        if (target_id != cur) {
            e.reap_removed();
            return;
        }
        e.release_holds(native::guest_address(m, target_addr), 0);
        if (e.task_host_.switch_to == nullptr) {
            end_run(m, ExitReason::Returned);
            b.stop();
            return;
        }
        switch_away_after_block(e, b, cur, target_addr, true);
    }

    static void rem_task_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 arg = m.cpu.a[1];
        const i32 target = arg == 0 ? e.sched_.current()
                                    : e.sched_.find(native::guest_address(m, arg));
        rem_task_id(e, b, target);
    }

    // The trap handler exec gives a task: a program's handler passes it the
    // exceptions it does not want. The run ends as the exception would have
    // ended it. The frame after the vector number is 6 bytes on a 68000;
    // on a 68020 the word at sp + 10 says how much the format takes.
    static void default_trap(void* ctx, Machine& m) {
        Bus b(m);
        const u32 sp = m.cpu.a[7];
        const u32 vector = b.r32(sp);
        const u16 sr = b.r16(sp + 4);
        const u32 pc = b.r32(sp + 6);
        u32 frame = 6;
        if (exception_model(m) == CpuModel::M68020) {
            const u32 bytes = m68k::frame_bytes_for_format(static_cast<u16>(b.r16(sp + 10)));
            frame = bytes != 0 ? bytes : 8;
        }
        if (!b.ok()) {
            return;
        }
        m.cpu.a[7] = sp + 4 + frame;
        m.cpu.sr = sr;
        m68k::leave_supervisor_stack(m.cpu);
        m.cpu.pc = pc;
        m.cpu.trap_number = vector;
        of(ctx).exception_declined_ = true;
        end_run(m, exit_of_vector(vector));
    }

    static void task_exit_stub(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        rem_task_id(e, b, e.sched_.current());
    }

    static void set_task_pri_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 addr = native::guest_address(m, m.cpu.a[1]);
        if (addr == 0) {
            native::set_result(m, 0);
            return;
        }
        const i8 new_pri = static_cast<i8>(m.cpu.d[0] & 0xFF);
        const i8 old_pri = static_cast<i8>(b.r8(addr + LN_PRI));
        if (!b.ok()) {
            return;
        }
        b.w8(addr + LN_PRI, static_cast<u8>(new_pri));
        const i32 id = e.sched_.find(addr);
        if (id >= 0) {
            const TaskState st = e.sched_.slot(static_cast<u32>(id)).state;
            if (st == TaskState::Ready || e.shown(static_cast<u32>(id))) {
                e.unlink_task(addr);
                e.sched_.set_priority(id, new_pri);
                enqueue(b, e.base_ + TaskReady, addr);
            } else if (st == TaskState::Waiting) {
                e.unlink_task(addr);
                e.sched_.set_priority(id, new_pri);
                enqueue(b, e.base_ + TaskWait, addr);
            } else {
                e.sched_.set_priority(id, new_pri);
            }
            if (e.sched_.should_switch_now()) {
                e.pending_switch() = true;
            }
            e.kick_cores();
        }
        if (b.ok()) {
            native::set_result(m, static_cast<u32>(static_cast<i32>(old_pri)));
        }
    }

    // The task named name among those processors run, which are on no list
    // while nothing keeps their processors out. 0 for none.
    static u32 find_running(Exec& e, Bus& b, u32 name) {
        // The one in the lowest slot, where several have the name.
        i32 found = -1;
        for (u32 core = 0; core < Scheduler::kMaxCores && b.ok(); ++core) {
            const i32 id = e.sched_.running_on(core);
            if (id < 0 || (found >= 0 && id > found) || e.tasks_[id].task_addr == 0) {
                continue;
            }
            const u32 task_name = b.r32(e.tasks_[id].task_addr + LN_NAME);
            if (task_name != 0 && b.equals(task_name, name)) {
                found = id;
            }
        }
        return found >= 0 && b.ok() ? e.tasks_[found].task_addr : 0;
    }

    static void find_task(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 name = m.cpu.a[1];
        if (name == 0) {
            native::set_result(m, e.task_);
            return;
        }
        b.r8(name);
        if (!b.ok()) {
            return;
        }
        u32 found = 0;
        if (e.task_ != 0) {
            const u32 task_name = b.r32(e.task_ + LN_NAME);
            if (task_name != 0 && b.equals(task_name, name)) {
                found = e.task_;
            }
        }
        if (found == 0 && b.ok()) {
            found = find_node(b, e.base_ + TaskReady, [&](u32 n) { return b.equals(n, name); });
        }
        if (found == 0 && b.ok()) {
            found = find_node(b, e.base_ + TaskWait, [&](u32 n) { return b.equals(n, name); });
        }
        if (found == 0 && b.ok() && e.multi_) {
            found = find_running(e, b, name);
        }
        if (b.ok()) {
            native::set_result(m, found);
        }
    }

    static void set_signal(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 old = signals(e, b);
        const u32 mask = m.cpu.d[1];
        store_signals(e, b, (old & ~mask) | (m.cpu.d[0] & mask));
        native::set_result(m, old);
    }

    static void signal_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        signal_task(e, b, m.cpu.a[1], m.cpu.d[0]);
    }

    static u32 alloc_signal(Exec& e, Bus& b, u32 signal_num) {
        const u32 alloc = sig_alloc(e, b);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
        u32 chosen = 0xFFFFFFFF;
        if (signal_num == 0xFFFFFFFF || signal_num == 0xFF) {
            for (u32 bit = 16; bit < 32; ++bit) {
                if ((alloc & (1u << bit)) == 0) {
                    chosen = bit;
                    break;
                }
            }
        } else if (signal_num < 32 && (alloc & (1u << signal_num)) == 0) {
            chosen = signal_num;
        }
        if (chosen >= 32) {
            return 0xFFFFFFFF;
        }
        const u32 mask = 1u << chosen;
        store_sig_alloc(e, b, alloc | mask);
        store_signals(e, b, signals(e, b) & ~mask);
        return b.ok() ? chosen : 0xFFFFFFFF;
    }

    static void alloc_signal_lvo(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, alloc_signal(of(ctx), b, m.cpu.d[0]));
    }

    static void free_signal(Exec& e, Bus& b, u32 signal_num) {
        if (signal_num < 32) {
            store_sig_alloc(e, b, sig_alloc(e, b) & ~(1u << signal_num));
        }
    }

    static void alloc_trap(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).alloc_trap_body(m.cpu.d[0]));
    }

    static void free_trap(void* ctx, Machine& m) { of(ctx).free_trap_body(m.cpu.d[0]); }

    static void free_signal_lvo(void* ctx, Machine& m) {
        Bus b(m);
        free_signal(of(ctx), b, m.cpu.d[0]);
    }

    // Waits for any bit in wanted. While none is pending, polls idle or
    // switches to the next ready task; ends the run with Break on an unwanted
    // Ctrl+C for the boot task, or Unimplemented when nothing can wake.
    static u32 wait_signals(Exec& e, Bus& b, u32 wanted) {
        Machine& m = b.machine();
        for (;;) {
            if (e.abandon_if_removed(b)) {
                return 0;
            }
            e.expire_timers();
            if (m.cpu.exit != ExitReason::None) {
                b.stop();
                return 0;
            }
            const u32 pending = signals(e, b);
            const u32 got = pending & wanted;
            if (!b.ok()) {
                return 0;
            }
            if (got != 0) {
                store_signals(e, b, pending & ~got);
                return got;
            }
            const i32 cur = e.sched_.current();
            const u32 cur_addr = e.task_;
            const u32 raisable = e.port_signals_ | SIGBREAKF_CTRL_C;
            const bool timer_can_wake = e.task_host_.now_us != nullptr && e.has_pending_timers();
            if (cur == 0 && e.sched_.active_count() == 1 && (wanted & raisable) == 0 &&
                !(wanted != 0 && timer_can_wake)) {
                LogLine().text("exec: Wait with no signals pending").send();
                end_run(m, ExitReason::Unimplemented);
                b.stop();
                return 0;
            }
            if (cur == 0 && e.sched_.active_count() == 1 && e.task_host_.switch_to == nullptr) {
                const bool can_wake = poll_idle(e);
                if (m.cpu.exit != ExitReason::None) {
                    b.stop();
                    return 0;
                }
                e.expire_timers();
                if (m.cpu.exit != ExitReason::None) {
                    b.stop();
                    return 0;
                }
                if ((wanted & SIGBREAKF_CTRL_C) == 0) {
                    const u32 after = signals(e, b);
                    if (!b.ok()) {
                        return 0;
                    }
                    if ((after & SIGBREAKF_CTRL_C) != 0) {
                        store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                        LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                        end_run(m, ExitReason::Break);
                        b.stop();
                        return 0;
                    }
                }
                const bool still_timer = e.task_host_.now_us != nullptr && e.has_pending_timers();
                if (!can_wake && !still_timer && (signals(e, b) & wanted) == 0) {
                    if (m.cpu.exit == ExitReason::None) {
                        LogLine().text("exec: Wait with no signals pending").send();
                        end_run(m, ExitReason::Unimplemented);
                    }
                    b.stop();
                    return 0;
                }
                continue;
            }

            if (cur_addr != 0) {
                b.w32(cur_addr + TC_SIGWAIT, wanted);
                b.w8(cur_addr + TC_STATE, TS_WAIT);
                enqueue(b, e.base_ + TaskWait, cur_addr);
                if (!b.ok()) {
                    return 0;
                }
            }
            e.sched_.wait(cur);
            give_up_kept_holds(e, b);
            e.kick_cores();

            i32 next = e.next_task();
            while (next == Exec::kNoTask) {
                e.expire_timers();
                if (m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return 0;
                }
                next = e.next_task();
                if (next != Exec::kNoTask) {
                    break;
                }
                const bool can_wake = poll_idle(e);
                if (e.abandon_if_removed(b)) {
                    return 0;
                }
                if (m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return 0;
                }
                e.expire_timers();
                if (m.cpu.exit != ExitReason::None) {
                    restore_task_from_wait(e, b, cur, cur_addr);
                    b.stop();
                    return 0;
                }
                if (cur == 0 && (wanted & SIGBREAKF_CTRL_C) == 0) {
                    const u32 after = signals(e, b);
                    if ((after & SIGBREAKF_CTRL_C) != 0) {
                        store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                        restore_task_from_wait(e, b, 0, cur_addr);
                        LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                        end_run(m, ExitReason::Break);
                        b.stop();
                        return 0;
                    }
                }
                next = e.next_task();
                const bool still_timer = e.task_host_.now_us != nullptr && e.has_pending_timers();
                if (next == Exec::kNoTask && !can_wake && !still_timer && !e.others_may_run()) {
                    if (cur == 0 && e.sched_.active_count() == 1) {
                        if (restore_task_from_wait(e, b, 0, cur_addr)) {
                            LogLine().text("exec: Wait with no signals pending").send();
                            end_run(m, ExitReason::Unimplemented);
                        }
                        b.stop();
                        return 0;
                    }
                    note_every_task_waits(e);
                    if (cur == 0) {
                        if (restore_task_from_wait(e, b, 0, cur_addr)) {
                            end_run(m, ExitReason::Unimplemented);
                        }
                        b.stop();
                        return 0;
                    }
                    wake_boot_task(e, b);
                    if (e.boot_elsewhere()) {
                        e.evict(static_cast<u32>(e.core_elsewhere(0)));
                        continue;
                    }
                    next = 0;
                    break;
                }
            }

            if (next == cur) {
                if (!restore_task_from_wait(e, b, cur, cur_addr)) {
                    return 0;
                }
                // The boot task woken where it halted, as every task waited.
                if (e.multi_ && e.abort_to_boot_task_ && cur == 0) {
                    end_run(m, ExitReason::Unimplemented);
                    b.stop();
                    return 0;
                }
                continue;
            }
            if (e.task_host_.switch_to == nullptr || !e.switch_to_task(next)) {
                if (restore_task_from_wait(e, b, cur, cur_addr)) {
                    LogLine().text("exec: Wait with no signals pending").send();
                    end_run(m, ExitReason::Unimplemented);
                }
                b.stop();
                return 0;
            }
            if (e.sched_.current() != cur) {
                return 0;
            }
            if (cur_addr != 0) {
                b.w32(cur_addr + TC_SIGWAIT, 0);
            }
            if (e.abort_to_boot_task_ && cur == 0) {
                end_run(m, ExitReason::Unimplemented);
                b.stop();
                return 0;
            }
            if (cur == 0 && (wanted & SIGBREAKF_CTRL_C) == 0) {
                const u32 after = signals(e, b);
                if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
                    store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                    LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                    end_run(m, ExitReason::Break);
                    b.stop();
                    return 0;
                }
            }
        }
    }

    static void wait(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 got = wait_signals(e, b, m.cpu.d[0]);
        if (b.ok()) {
            native::set_result(m, got);
        }
    }

    // --- message ports ---------------------------------------------------

    static u32 peek_head(Bus& b, u32 port) {
        const u32 list = port + mp_MsgList;
        const u32 head = b.r32(list + LH_HEAD);
        if (!b.ok()) {
            return 0;
        }
        if (head == 0) {
            fault_null(b);
            return 0;
        }
        const u32 succ = b.r32(head + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return 0;
        }
        return head;
    }

    static u32 get_msg(Bus& b, u32 port) {
        const u32 head = peek_head(b, port);
        if (head == 0 || !b.ok()) {
            return 0;
        }
        const u32 list = port + mp_MsgList;
        const u32 succ = b.r32(head + LN_SUCC);
        b.w32(list + LH_HEAD, succ);
        b.w32(succ + LN_PRED, list + LH_HEAD);
        return b.ok() ? head : 0;
    }

    static bool queue_message(Exec& e, Bus& b, u32 port, u32 message, u8 type) {
        const u32 list = port + mp_MsgList;
        u32 n = b.r32(list + LH_HEAD);
        if (!b.ok()) {
            return false;
        }
        if (n == 0) {
            fault_null(b);
            return false;
        }
        for (u32 count = 0;; ++count) {
            const u32 succ = b.r32(n + LN_SUCC);
            if (!b.ok()) {
                return false;
            }
            if (succ == 0) {
                break;
            }
            if (count + 1 >= kMaxQueued) {
                LogLine().text("exec: message port at ").hex(port).text(" is full").send();
                return false;
            }
            n = succ;
        }
        const u32 flags = b.r8(port + mp_Flags);
        const u32 sig_bit = b.r8(port + mp_SigBit);
        const u32 sig_task = b.r32(port + mp_SigTask);
        b.w8(message + LN_TYPE, type);
        add_tail(b, list, message);
        if (!b.ok()) {
            return false;
        }
        const u32 pa = flags & 3;
        if (pa == PA_SIGNAL) {
            if (sig_bit < 32 && sig_task != 0) {
                e.signal_task(sig_task, 1u << sig_bit);
            }
        } else if (pa == PA_SOFTINT) {
            // mp_SoftInt shares its place with mp_SigTask. The dispatch waits
            // for the next safe place: the code queueing may be C++ that
            // holds what a handler's calls would come into.
            const u32 softint = native::guest_address(b.machine(), sig_task);
            if (softint != 0 && e.queue_softint(b, softint)) {
                e.wake_softint_host();
            } else if (b.ok() && softint == 0 && !e.softint_logged_) {
                e.softint_logged_ = true;
                LogLine().text("exec: PA_SOFTINT port without an Interrupt").send();
            }
        }
        return b.ok();
    }

    static void create_msg_port_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        const u32 port = e.create_port_body();
        e.claim_for_program(port, MP_SIZE);
        native::set_result(m, port);
    }

    static void delete_msg_port_lvo(void* ctx, Machine& m) {
        of(ctx).delete_port_body(m.cpu.a[0]);
    }

    static void add_port_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 port = m.cpu.a[1];
        if (native::guest_address(m, port) == 0) {
            fault_null(b);
            return;
        }
        add_tail(b, e.base_ + PortList, port);
    }

    static void rem_port_lvo(void*, Machine& m) {
        Bus b(m);
        const u32 port = m.cpu.a[1];
        if (native::guest_address(m, port) == 0) {
            fault_null(b);
            return;
        }
        remove(b, port);
    }

    static void find_port_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 name = m.cpu.a[1];
        if (native::guest_address(m, name) == 0) {
            fault_null(b);
            return;
        }
        b.r8(name);
        if (!b.ok()) {
            return;
        }
        const u32 found =
            find_node(b, e.base_ + PortList, [&](u32 n) { return b.equals(n, name); });
        native::set_result(m, found);
    }

    static void put_msg_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 port = m.cpu.a[0];
        const u32 message = m.cpu.a[1];
        if (native::guest_address(m, port) == 0 || native::guest_address(m, message) == 0) {
            fault_null(b);
            return;
        }
        if (e.message_hook_.take != nullptr && e.message_hook_.take(e.message_hook_.ctx, port, message)) {
            return;
        }
        queue_message(e, b, port, message, NT_MESSAGE);
    }

    static void get_msg_lvo(void*, Machine& m) {
        Bus b(m);
        const u32 port = m.cpu.a[0];
        if (native::guest_address(m, port) == 0) {
            fault_null(b);
            return;
        }
        const u32 msg = get_msg(b, port);
        if (b.ok()) {
            native::set_result(m, msg);
        }
    }

    static bool reply_msg(Exec& e, Bus& b, u32 message) {
        Machine& m = b.machine();
        if (native::guest_address(m, message) == 0) {
            fault_null(b);
            return false;
        }
        const u32 reply_port = b.r32(message + mn_ReplyPort);
        if (!b.ok()) {
            return false;
        }
        if (native::guest_address(m, reply_port) == 0) {
            b.w8(message + LN_TYPE, NT_FREEMSG);
            return b.ok();
        }
        for (const auto& h : e.reply_handlers_) {
            if (h.handler != nullptr && h.port != 0 &&
                native::guest_address(m, reply_port) == native::guest_address(m, h.port)) {
                h.handler(h.ctx, message);
                return true;
            }
        }
        return queue_message(e, b, reply_port, message, NT_REPLYMSG);
    }

    static void reply_msg_lvo(void* ctx, Machine& m) {
        Bus b(m);
        (void)reply_msg(of(ctx), b, m.cpu.a[1]);
    }

    static void wait_port_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 port = m.cpu.a[0];
        if (native::guest_address(m, port) == 0) {
            fault_null(b);
            return;
        }
        for (;;) {
            const u32 msg = peek_head(b, port);
            if (!b.ok()) {
                return;
            }
            if (msg != 0) {
                native::set_result(m, msg);
                return;
            }
            const u32 sig_bit = b.r8(port + mp_SigBit);
            if (!b.ok()) {
                return;
            }
            const u32 mask = sig_bit < 32 ? (1u << sig_bit) : 0;
            if (wait_signals(e, b, mask) == 0 || !b.ok()) {
                return;
            }
        }
    }

    // --- libraries -------------------------------------------------------

    static void sum_library(Bus& b, u32 lib) {
        const u32 flags = b.r8(lib + LIB_FLAGS);
        if (!b.ok() || (flags & LIBF_SUMUSED) == 0 || (flags & LIBF_SUMMING) != 0) {
            return;
        }
        b.w8(lib + LIB_FLAGS, flags & ~LIBF_CHANGED);
        u32 sum = 0;
        for (u32 off = b.r16(lib + LIB_NEGSIZE) & ~3u; off >= 4 && b.ok(); off -= 4) {
            sum += b.r32(lib - off);
        }
        if (!b.ok()) {
            return;
        }
        if ((flags & LIBF_CHANGED) == 0 && b.r32(lib + LIB_SUM) != sum) {
            LogLine().text("exec: checksum of the library at ").hex(lib).text(" changed").send();
        }
        b.w32(lib + LIB_SUM, sum);
    }

    static void add_library(Exec& e, Bus& b, u32 lib) {
        b.w8(lib + LN_TYPE, NT_LIBRARY);
        b.w8(lib + LIB_FLAGS, b.r8(lib + LIB_FLAGS) | LIBF_CHANGED);
        sum_library(b, lib);
        enqueue(b, e.base_ + LibList, lib);
    }

    // Writes JMP vectors below target from a table of addresses ended by
    // -1, or, with disp_base, of word offsets from it ended by -1 (an offset
    // of 0 leaves the vector's address alone). Returns the table size.
    static u32 make_functions(Exec& e, Bus& b, u32 target, u32 array, u32 disp_base) {
        u32 n = 0;
        for (u32 p = array;;) {
            u32 addr = 0;
            if (disp_base != 0) {
                const u32 v = b.r16(p);
                if (!b.ok() || v == 0xFFFF) {
                    break;
                }
                addr = v == 0 ? 0 : disp_base + v - ((v & 0x8000) != 0 ? 0x10000 : 0);
                p += 2;
            } else {
                addr = b.r32(p);
                if (!b.ok() || addr == 0xFFFFFFFF) {
                    break;
                }
                p += 4;
            }
            if (++n > kMaxVectors) {
                LogLine().text("exec: function table at ").hex(array).text(" has no end").send();
                end_run(*e.m_, ExitReason::Unimplemented);
                b.stop();
                return 0;
            }
            b.w16(target - LIB_VECTSIZE * n, native::kJmpAbsL);
            if (addr != 0) {
                b.w32(target - LIB_VECTSIZE * n + 2, addr);
            }
        }
        e.forget_vectors(target - LIB_VECTSIZE * n, target);
        e.m_->jit->flush();
        return b.ok() ? LIB_VECTSIZE * n : 0;
    }

    // Runs the InitStruct commands at table on memory, after clearing its
    // first size bytes. A command byte is ddssnnnn: dd copies the next
    // n + 1 items (0), repeats the next one n + 1 times (1), or first moves
    // the destination to a byte (2) or 24-bit (3) offset; ss is the item
    // size, long, word or byte (3 has no meaning on the 68000).
    static void init_struct(Bus& b, u32 table, u32 memory, u32 size) {
        size &= 0xFFFF;
        if (size != 0) {
            u8* clear = b.bytes_at(memory, size);
            if (clear == nullptr) {
                return;
            }
            for (u32 i = 0; i < size; ++i) {
                clear[i] = 0;
            }
        }
        u32 it = table;
        u32 dst = memory;
        for (u32 n = 0; n < kMaxInitCommands; ++n) {
            const u32 cmd = b.r8(it);
            if (!b.ok() || cmd == 0) {
                return;
            }
            const u32 action = (cmd >> 6) & 3;
            const u32 kind = (cmd >> 4) & 3;
            const u32 count = (cmd & 15) + 1;
            if (kind == 3) {
                LogLine().text("exec: InitStruct command ").hex(cmd).text(" has no size").send();
                end_run(b.machine(), ExitReason::Unimplemented);
                b.stop();
                return;
            }
            u32 offset = 0;
            if (action == 2) {
                offset = b.r8(it + 1);
                it += 2;
            } else if (action == 3) {
                offset = b.r32(it) & 0xFFFFFF;
                it += 4;
            } else {
                it += 1;
            }
            const u32 unit = kind == 0 ? 4 : kind == 1 ? 2 : 1;
            if (unit > 1) {
                it = (it + 1) & ~1u;
                dst = (dst + 1) & ~1u;
            }
            if (action >= 2) {
                dst = memory + offset;
            }
            if (action == 1) {
                for (u32 c = 0; c < count; ++c) {
                    for (u32 i = 0; i < unit; ++i) {
                        b.w8(dst++, b.r8(it + i));
                    }
                }
                it += unit;
            } else {
                for (u32 i = 0; i < unit * count; ++i) {
                    b.w8(dst++, b.r8(it++));
                }
            }
            it = (it + 1) & ~1u;
        }
    }

    static u32 make_library(Exec& e, Bus& b, u32 vectors, u32 structure, u32 init, u32 data_size,
                            u32 seglist) {
        const bool words = b.r16(vectors) == 0xFFFF;
        const u32 array = words ? vectors + 2 : vectors;
        u32 count = 0;
        for (u32 p = array;; p += words ? 2 : 4) {
            const u32 v = words ? b.r16(p) : b.r32(p);
            if (!b.ok()) {
                return 0;
            }
            if (v == (words ? 0xFFFFu : 0xFFFFFFFFu)) {
                break;
            }
            if (++count > kMaxVectors) {
                LogLine().text("exec: function table at ").hex(vectors).text(" has no end").send();
                end_run(*e.m_, ExitReason::Unimplemented);
                b.stop();
                return 0;
            }
        }
        if (data_size > 0xFFFF) {
            return 0;  // lib_PosSize is a UWORD
        }
        const u32 neg = (count * LIB_VECTSIZE + 3) & ~3u;
        const u32 pos = data_size < LIB_SIZE ? LIB_SIZE : data_size;
        const u32 block = e.alloc_mem(neg + pos, MEMF_PUBLIC | MEMF_CLEAR);
        if (block == 0) {
            return 0;
        }
        u32 lib = block + neg;
        make_functions(e, b, lib, array, words ? vectors : 0);
        b.w16(lib + LIB_NEGSIZE, neg);
        b.w16(lib + LIB_POSSIZE, pos);
        if (structure != 0) {
            init_struct(b, structure, lib, 0);
        }
        if (!b.ok()) {
            return 0;
        }
        if (init != 0) {
            const ForbidScope alone(e);
            const GuestRun guest(e);
            GuestCall call(e.call_depth_, b);
            e.m_->cpu.d[0] = lib;
            e.m_->cpu.a[0] = seglist;
            e.m_->cpu.a[6] = e.base_;
            if (!call.run(init)) {
                return 0;
            }
            lib = call.d0();
        }
        return lib;
    }

    // An RTF_AUTOINIT resident points rt_Init at {data size, vectors, init
    // struct, init routine}: the library is made, given the tag's type,
    // name, version and id string, then the init routine runs with D0 = the
    // library, A0 = seglist and A6 = ExecBase, and what it returns in D0 is
    // added to the system. Any other resident's rt_Init is called the same
    // way with D0 = 0.
    static u32 init_resident(Exec& e, Bus& b, u32 res, u32 seglist) {
        if (b.r16(res + RT_MATCHWORD) != RTC_MATCHWORD || b.r32(res + RT_MATCHTAG) != res ||
            !b.ok()) {
            return 0;
        }
        const u32 init = b.r32(res + RT_INIT);
        if ((b.r8(res + RT_FLAGS) & RTF_AUTOINIT) == 0) {
            if (init == 0 || !b.ok()) {
                return 0;
            }
            const ForbidScope alone(e);
            const GuestRun guest(e);
            GuestCall call(e.call_depth_, b);
            e.m_->cpu.d[0] = 0;
            e.m_->cpu.a[0] = seglist;
            e.m_->cpu.a[6] = e.base_;
            return call.run(init) ? call.d0() : 0;
        }
        const u32 data_size = b.r32(init);
        const u32 vectors = b.r32(init + 4);
        const u32 structure = b.r32(init + 8);
        const u32 routine = b.r32(init + 12);
        if (!b.ok()) {
            return 0;
        }
        u32 lib = make_library(e, b, vectors, structure, 0, data_size, seglist);
        if (lib == 0 || !b.ok()) {
            return 0;
        }
        const u32 type = b.r8(res + RT_TYPE);
        b.w8(lib + LN_TYPE, type);
        b.w32(lib + LN_NAME, b.r32(res + RT_NAME));
        b.w16(lib + LIB_VERSION, b.r8(res + RT_VERSION));
        b.w32(lib + LIB_IDSTRING, b.r32(res + RT_IDSTRING));
        b.w8(lib + LIB_FLAGS, LIBF_SUMUSED | LIBF_CHANGED);
        if (routine != 0) {
            const ForbidScope alone(e);
            const GuestRun guest(e);
            GuestCall call(e.call_depth_, b);
            e.m_->cpu.d[0] = lib;
            e.m_->cpu.a[0] = seglist;
            e.m_->cpu.a[6] = e.base_;
            if (!call.run(routine)) {
                return 0;
            }
            lib = call.d0();
        }
        if (lib == 0 || !b.ok()) {
            return 0;
        }
        if (type == NT_LIBRARY) {
            add_library(e, b, lib);
        } else if (type == NT_DEVICE || type == NT_RESOURCE) {
            b.w8(lib + LIB_FLAGS, b.r8(lib + LIB_FLAGS) | LIBF_CHANGED);
            sum_library(b, lib);
            enqueue(b, e.base_ + (type == NT_DEVICE ? DeviceList : ResourceList), lib);
        }
        return b.ok() ? lib : 0;
    }

    // The first Resident in the seglist's segments: an RTC_MATCHWORD whose
    // rt_MatchTag points at itself. Plain reads: a seglist that leaves
    // guest memory just ends the search.
    static u32 find_resident(const GuestMemory& mem, u32 seglist) {
        u32 bptr = seglist;
        for (u32 n = 0; bptr != 0; ++n) {
            if (n == kMaxSegments) {
                LogLine().text("exec: seglist ").hex(seglist).text(" has more than ")
                    .dec(kMaxSegments).text(" segments").send();
                return 0;
            }
            const u64 link = static_cast<u64>(bptr) << 2;
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                return 0;
            }
            u64 end = link - 4 + size;
            end = end > mem.ram_size ? mem.ram_size : end;
            for (u64 p = link + 4; p + RT_SIZE <= end; p += 2) {
                u32 word = 0;
                u32 tag = 0;
                if (mem.read16(static_cast<u32>(p), word) && word == RTC_MATCHWORD &&
                    mem.read32(static_cast<u32>(p + 2), tag) && tag == p) {
                    return static_cast<u32>(p);
                }
            }
            bptr = next;
        }
        return 0;
    }

    // Frees the segments of a seglist made by the segment loader.
    static void unload(Exec& e, u32 seglist) {
        const GuestMemory& mem = e.m_->mem;
        u32 bptr = seglist;
        for (u32 n = 0; bptr != 0; ++n) {
            if (n == kMaxSegments) {
                LogLine().text("exec: unloaded only the first ").dec(kMaxSegments)
                    .text(" segments of seglist ").hex(seglist).send();
                break;
            }
            const u64 link = static_cast<u64>(bptr) << 2;
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                break;
            }
            e.free_mem(static_cast<u32>(link - 4), size);
            bptr = next;
        }
        e.m_->jit->flush();
    }

    // Loads the file at path, initialises its resident and keeps its segments
    // for unloading. False when it cannot be, logged with one line saying
    // why.
    static bool load_library(Exec& e, Bus& b, const char* path) {
        u32 seglist = 0;
        if (!e.loader_.load(e.loader_.ctx, path, seglist) || seglist == 0) {
            LogLine().text("exec: cannot load ").text(path).send();
            return false;
        }
        e.m_->jit->flush();
        const u32 res = find_resident(e.m_->mem, seglist);
        if (res == 0) {
            LogLine().text("exec: no resident in ").text(path).send();
            unload(e, seglist);
            return false;
        }
        const u32 lib = init_resident(e, b, res, seglist);
        if (!b.ok()) {
            return false;
        }
        if (lib == 0) {
            LogLine().text("exec: the resident in ").text(path).text(" failed").send();
            unload(e, seglist);
            return false;
        }
        if (e.loaded_.size() < Exec::kMaxLoaded) {
            e.loaded_.push_back(seglist);
        } else {
            LogLine().text("exec: loaded library table full, ").text(path)
                .text(" will not be unloaded").send();
        }
        return true;
    }

    // The path a library or device name names: prefix before it unless it
    // names its device.
    static void named_path(const char* name, bool has_device, const char* prefix,
                           char (&path)[kMaxName + 8]) {
        u32 at = 0;
        if (!has_device) {
            for (const char* p = prefix; *p != '\0'; ++p) {
                path[at++] = *p;
            }
        }
        for (const char* p = name;; ++p) {
            path[at++] = *p;
            if (*p == '\0') {
                break;
            }
        }
    }

    static bool same_name_nocase(const char* a, const char* b) {
        const auto fold = [](char c) {
            return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        };
        while (*a != '\0' && fold(*a) == fold(*b)) {
            ++a;
            ++b;
        }
        return fold(*a) == fold(*b);
    }

    static Exec::ProviderSlot* find_provider(Exec& e, const char* leaf) {
        for (u32 i = 0; i < e.provider_count_; ++i) {
            if (same_name_nocase(e.providers_[i].provider.leaf, leaf)) {
                return &e.providers_[i];
            }
        }
        return nullptr;
    }

    // The provider's library made and found in the list, or 0.
    static u32 make_built_in(Exec& e, Bus& b, const LibraryProvider& provider) {
        (void)provider.make(provider.ctx);
        return b.ok() ? find_name(b, e.base_ + LibList, provider.leaf) : 0;
    }

    // Where a provider's disk copy is: LIBS:<dir><leaf>.
    static bool provider_path(const LibraryProvider& provider, char (&path)[2 * kMaxName]) {
        u32 at = 0;
        for (const char* part : {"LIBS:", provider.dir != nullptr ? provider.dir : "",
                                 provider.leaf}) {
            for (const char* p = part; *p != '\0'; ++p) {
                if (at + 1 >= sizeof path) {
                    return false;
                }
                path[at++] = *p;
            }
        }
        path[at] = '\0';
        return true;
    }

    // The disk copy when its resident is newer, named after the leaf and
    // starts; the built-in library otherwise. The version is read before any
    // of the disk copy's code runs, at any load depth: a newer copy too deep
    // to start leaves the library unopened, so the built-in one never stands
    // in for a newer disk copy by accident. fresh_disk tells that the
    // library is a disk copy loaded now.
    static u32 load_or_make(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk) {
        fresh_disk = false;
        const LibraryProvider& provider = slot.provider;
        char path[2 * kMaxName];
        if (slot.built_in_only || e.loader_.load == nullptr || !provider_path(provider, path)) {
            return make_built_in(e, b, provider);
        }
        u32 seglist = 0;
        if (!e.loader_.load(e.loader_.ctx, path, seglist) || seglist == 0) {
            // No disk copy is the usual case and is not worth a log line.
            return make_built_in(e, b, provider);
        }
        e.m_->jit->flush();
        const u32 res = find_resident(e.m_->mem, seglist);
        if (res == 0) {
            LogLine().text("exec: no resident in ").text(path).send();
            unload(e, seglist);
            return make_built_in(e, b, provider);
        }
        const u32 disk_version = b.r8(res + RT_VERSION);
        if (!b.ok()) {
            unload(e, seglist);
            return 0;
        }
        if (disk_version <= provider.version) {
            unload(e, seglist);
            return make_built_in(e, b, provider);
        }
        if (e.load_depth_ >= kMaxLoadDepth) {
            LogLine().text("exec: libraries nested too deep to load ").text(provider.leaf).send();
            unload(e, seglist);
            return 0;
        }
        ++e.load_depth_;
        const u32 lib = init_resident(e, b, res, seglist);
        --e.load_depth_;
        if (!b.ok()) {
            return 0;
        }
        if (lib == 0) {
            LogLine().text("exec: the resident in ").text(path).text(" failed").send();
            unload(e, seglist);
            return make_built_in(e, b, provider);
        }
        if (e.loaded_.size() < Exec::kMaxLoaded) {
            e.loaded_.push_back(seglist);
        } else {
            LogLine().text("exec: loaded library table full, ").text(path)
                .text(" will not be unloaded").send();
        }
        const u32 found = find_name(b, e.base_ + LibList, provider.leaf);
        if (found != lib) {
            // Its library stays where its init put it, under its own name.
            LogLine().text("exec: the resident in ").text(path).text(" is not ")
                .text(provider.leaf).send();
            slot.built_in_only = true;
            return found != 0 ? found : make_built_in(e, b, provider);
        }
        fresh_disk = true;
        return lib;
    }

    // The provided library, loaded or made once: an open from another task
    // while one task loads it waits for that, and one from the loading task
    // itself, as from the disk copy's own init, gets nothing.
    static u32 provide(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk) {
        fresh_disk = false;
        const u32 me = e.task_;
        if (slot.loading) {
            if (slot.loader == me) {
                LogLine().text("exec: ").text(slot.provider.leaf)
                    .text(" opened while it is being loaded").send();
                return 0;
            }
            // The loading task may be another processor's to run, which needs
            // the lock for that: with several, this one blocks.
            while (slot.loading && e.slot_of(slot.loader) >= 0) {
                if ((e.multi_ || !e.yield_in_native()) && !e.sleep_turn(kProviderWaitUs)) {
                    return 0;
                }
            }
            if (slot.loading && e.slot_of(slot.loader) >= 0) {
                return 0;
            }
            slot.loading = false;
            const u32 lib = find_name(b, e.base_ + LibList, slot.provider.leaf);
            if (lib != 0 || !b.ok()) {
                return lib;
            }
        }
        slot.loading = true;
        slot.loader = me;
        const u32 lib = load_or_make(e, b, slot, fresh_disk);
        slot.loading = false;
        slot.loader = 0;
        return lib;
    }

    static u32 call_open(Exec& e, Bus& b, u32 lib, u32 version, bool& ran) {
        ran = false;
        const ForbidScope alone(e);
        const GuestRun guest(e);
        GuestCall call(e.call_depth_, b);
        e.m_->cpu.d[0] = version;
        e.m_->cpu.a[6] = lib;
        if (!call.run(lib - lib_lvo::Open)) {
            return 0;
        }
        ran = true;
        return call.d0();
    }

    static u32 open_named(Exec& e, Bus& b, const char* name, u32 version) {
        const char* leaf = name;
        bool has_device = false;
        for (const char* p = name; *p != '\0'; ++p) {
            if (*p == ':' || *p == '/') {
                has_device = has_device || *p == ':';
                leaf = p + 1;
            }
        }
        // commodities.library keeps the ports of the programs that use it, in
        // a list exec cannot see.
        if (same_name_text(leaf, kCommodities)) {
            if (Exec::Program* program = e.find_program(e.calling_program())) {
                program->uses_commodities = true;
            }
        }
        const u32 list = e.base_ + LibList;
        Exec::ProviderSlot* provided = find_provider(e, leaf);
        u32 lib = find_name(b, list, provided != nullptr ? provided->provider.leaf : leaf);
        bool fresh_disk = false;
        if (lib == 0 && b.ok()) {
            const bool has_loader = e.loader_.load != nullptr;
            if (provided != nullptr) {
                lib = provide(e, b, *provided, fresh_disk);
            } else if (has_loader && e.load_depth_ >= kMaxLoadDepth) {
                LogLine().text("exec: libraries nested too deep to load ").text(name).send();
            } else if (has_loader) {
                char path[kMaxName + 8];
                named_path(name, has_device, "LIBS:", path);
                ++e.load_depth_;
                load_library(e, b, path);
                --e.load_depth_;
                if (b.ok()) {
                    lib = find_name(b, list, leaf);
                }
            }
        }
        if (lib == 0 || !b.ok() || b.r16(lib + LIB_VERSION) < version) {
            return 0;
        }
        bool ran = false;
        const u32 opened = call_open(e, b, lib, version, ran);
        if (opened != 0 || !ran || !fresh_disk) {
            return opened;
        }
        // A disk copy just loaded that will not open gives way to the
        // built-in library, for good; it leaves the list, its code stays.
        LogLine().text("exec: ").text(provided->provider.leaf)
            .text(" from disk did not open, the built-in one is used").send();
        remove(b, lib);
        provided->built_in_only = true;
        lib = make_built_in(e, b, provided->provider);
        if (lib == 0 || !b.ok() || b.r16(lib + LIB_VERSION) < version) {
            return 0;
        }
        return call_open(e, b, lib, version, ran);
    }

    static u32 open_library(Exec& e, Bus& b, u32 name_addr, u32 version) {
        char name[kMaxName];
        if (!b.string(name_addr, name, sizeof name)) {
            return 0;
        }
        return open_named(e, b, name, version);
    }

    static void open_library_lvo(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, open_library(of(ctx), b, m.cpu.a[1], m.cpu.d[0] & 0xFFFF));
    }

    static void old_open_library(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, open_library(of(ctx), b, m.cpu.a[1], 0));
    }

    // Calls the library's Close vector. What it returns is the seglist of a
    // library that expunged itself; exec unloads it if it loaded it. False
    // when the call could not be made.
    static bool close_library_base(Exec& e, Bus& b, u32 lib, u32& seglist) {
        seglist = 0;
        const GuestRun guest(e);
        {
            const ForbidScope alone(e);
            GuestCall call(e.call_depth_, b);
            e.m_->cpu.a[6] = lib;
            if (!call.run(lib - lib_lvo::Close)) {
                return false;
            }
            seglist = call.d0();
        }
        unload_expunged(e, seglist);
        return true;
    }

    // The seglist a library or device gave back from Close or Expunge,
    // having expunged itself: unloaded when exec loaded it.
    static void unload_expunged(Exec& e, u32 seglist) {
        if (seglist != 0 && std::erase(e.loaded_, seglist) != 0) {
            unload(e, seglist);
        }
    }

    static void close_library(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 lib = m.cpu.a[1];
        if (lib == 0) {
            native::set_result(m, 0);
            return;
        }
        u32 seglist = 0;
        if (close_library_base(e, b, lib, seglist)) {
            native::set_result(m, seglist);
        }
    }

    static void add_library_lvo(void* ctx, Machine& m) {
        Bus b(m);
        add_library(of(ctx), b, m.cpu.a[1]);
    }

    static void sum_library_lvo(void*, Machine& m) {
        Bus b(m);
        sum_library(b, m.cpu.a[1]);
    }

    // Alert(alertNum): logged. A recoverable alert returns to its caller; a
    // dead-end one (bit 31 set) ends the task that raised it.
    static void alert(void*, Machine& m) {
        const u32 number = m.cpu.d[7];
        const bool dead_end = (number & 0x80000000u) != 0;
        LogLine().text("exec: Alert ").hex(number).text(dead_end ? " (dead end)" : "").send();
        if (dead_end) {
            end_run(m, ExitReason::Halt);
        }
    }

    // SetFunction(library, offset, function): the vector at offset becomes a
    // JMP to function, and the old function comes back in D0. A native
    // vector is an A-line call and an RTS; the call moves to a stub of its
    // own, so the old function stays callable, and putting the stub back
    // restores the vector.
    static void set_function(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 lib = m.cpu.a[1];
        const i32 offset = static_cast<i32>(m.cpu.a[0]);
        const u32 function = m.cpu.d[0];
        const u32 vec = lib + static_cast<u32>(offset);
        native::set_result(m, 0);
        if (lib == 0 || offset >= 0) {
            return;
        }
        // An odd offset must not reach memory as a word access.
        const u32 down = 0u - static_cast<u32>(offset);
        if (function == 0 || (offset & 1) != 0 || down > b.r16(lib + LIB_NEGSIZE)) {
            LogLine().text("exec: SetFunction refused: no function at ").hex(vec).send();
            return;
        }
        const u32 old = e.set_vector(lib, vec, function, e.calling_program(), e.task_);
        if (old != 0) {
            native::set_result(m, old);
        }
    }

    static void run_patch(void* ctx, Machine& m) { of(ctx).run_native_patch(m); }

    // The stub of the native vector at vec, made on the first call. A vector
    // with no native of its own is A-line words without the RTS; its stub
    // gets one. 0 without memory or room for another.
    static u32 stand_in(Exec& e, Bus& b, u32 vec) {
        Exec::VectorStub* known = e.stub_of(vec);
        if (known == nullptr) {
            if (e.stub_count_ == Exec::kMaxVectorStubs) {
                LogLine().text("exec: SetFunction refused: patch list full").send();
                return 0;
            }
            const u32 stub = e.raw_alloc(4, MEMF_PUBLIC);
            if (stub == 0) {
                return 0;
            }
            known = &e.stubs_[e.stub_count_++];
            known->vector = vec;
            known->stub = stub;
        }
        known->original = b.r32(vec);
        known->tail = static_cast<u16>(b.r16(vec + 4));
        b.w16(known->stub, static_cast<u16>(known->original >> 16));
        b.w16(known->stub + 2, native::kRts);
        return known->stub;
    }

    static void make_library_lvo(void* ctx, Machine& m) {
        Bus b(m);
        const CpuState& c = m.cpu;
        native::set_result(m, make_library(of(ctx), b, c.a[0], c.a[1], c.a[2], c.d[0], c.d[1]));
    }

    static void make_functions_lvo(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, make_functions(of(ctx), b, m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]));
    }

    static void init_struct_lvo(void*, Machine& m) {
        Bus b(m);
        init_struct(b, m.cpu.a[1], m.cpu.a[2], m.cpu.d[0]);
    }

    static void init_resident_lvo(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, init_resident(of(ctx), b, m.cpu.a[1], m.cpu.d[1]));
    }

    // --- devices ---------------------------------------------------------

    static constexpr u32 sign_extend_byte(u32 v) {
        return static_cast<u32>(static_cast<i32>(static_cast<i8>(v & 0xFF)));
    }

    // The function at vector lvo of the library at base, with the registers
    // of args and A6 the base: a native vector straight from C++, any other
    // as a nested run of 68000 code. what names the kind of call in the log
    // line of calls nested too deep. A native vector called too deep for the
    // count or the host stack fails; when soft, the run goes on, so that a
    // caller in C++ can give up the work it was doing.
    static bool call_vector(Exec& e, Bus& b, u32 base, u32 lvo, const LibraryCall& args,
                            u32& d0_out, const char* what, bool soft,
                            u32* d1_out = nullptr) {
        CpuState& cpu = e.m_->cpu;
        if (native::run_ended(*e.m_)) {
            b.stop();
            return false;
        }
        const u32 vec = base - lvo;
        (void)b.r32(vec);
        if (!b.ok()) {
            return false;
        }
        const auto load = [&] {
            for (u32 i = 0; i < 8; ++i) {
                cpu.d[i] = args.d[i];
            }
            for (u32 i = 0; i < 6; ++i) {
                cpu.a[i] = args.a[i];
            }
            cpu.a[6] = base;
        };
        u32 target = 0;
        u16 line = 0;
        if (native_line(e, vec, target, line)) {
            u32 saved_d[8];
            u32 saved_a[8];
            for (u32 i = 0; i < 8; ++i) {
                saved_d[i] = cpu.d[i];
                saved_a[i] = cpu.a[i];
            }
            const u16 id = static_cast<u16>(line & 0x0FFFu);
            // A vector may name any native, OpenDevice itself included, so
            // direct calls nest under the same limit as calls into 68000
            // code.
            if (e.call_depth_ >= kMaxCallDepth || host_stack_short(*e.m_)) {
                LogLine().text("exec: ").text(what).text(" calls nested too deep").send();
                if (!soft) {
                    end_run(*e.m_, ExitReason::Unimplemented);
                    b.stop();
                }
                return false;
            }
            const ExitReason before = cpu.exit;
            // Outside any run, an exit is what the last one left: a native
            // would take it for its own run's and set no result.
            const bool outside = e.m_->jit->run_depth() == 0;
            const ExitReason during = outside ? ExitReason::None : before;
            cpu.exit = during;
            load();
            ++e.call_depth_;
            const bool called = call_aline(e, target, id);
            --e.call_depth_;
            if (called) {
                // Only an exit the call itself set means the run ended in it.
                if (cpu.exit != during) {
                    b.stop();
                    return false;
                }
                cpu.exit = before;
                d0_out = cpu.d[0];
                if (d1_out != nullptr) {
                    *d1_out = cpu.d[1];
                }
                for (u32 i = 0; i < 8; ++i) {
                    cpu.d[i] = saved_d[i];
                    cpu.a[i] = saved_a[i];
                }
                return true;
            }
            cpu.exit = before;
            for (u32 i = 0; i < 8; ++i) {
                cpu.d[i] = saved_d[i];
                cpu.a[i] = saved_a[i];
            }
        }
        GuestCall call(e.call_depth_, b);
        load();
        if (!call.run(vec)) {
            return false;
        }
        d0_out = call.d0();
        if (d1_out != nullptr) {
            *d1_out = call.d1();
        }
        return true;
    }

    // Whether the vector at vec leads to an A-line call and RTS, on the
    // vector itself or where it jumps to: such a function runs straight from
    // C++. Sets where it is and its A-line word.
    static bool native_line(const Exec& e, u32 vec, u32& target, u16& line) {
        const GuestMemory& mem = e.m_->mem;
        u32 code = 0;
        if ((vec & 1) != 0 || !mem.read32(vec, code)) {
            return false;
        }
        target = vec;
        if ((code >> 16) == native::kJmpAbsL) {
            if (!mem.read32(vec + 2, target) || (target & 1) != 0 || !mem.read32(target, code)) {
                return false;
            }
        }
        line = static_cast<u16>(code >> 16);
        return (line & 0xF000u) == native::kALine && (code & 0xFFFFu) == native::kRts;
    }

    // Runs native id as the A-line at target runs it, with the program
    // counter past it. A native that ends the run keeps the one it set.
    static bool call_aline(Exec& e, u32 target, u16 id) {
        CpuState& cpu = e.m_->cpu;
        const u32 pc = cpu.pc;
        const ExitReason before = cpu.exit;
        cpu.pc = target + 2;
        const bool called = e.m_->jit->call_native(id);
        if (cpu.exit == before) {
            cpu.pc = pc;
        }
        return called;
    }

    static bool call_device_vector(Exec& e, Bus& b, u32 dev, u32 lvo, u32 d0, u32 d1, u32 a1,
                                   u32& d0_out) {
        LibraryCall args;
        const CpuState& cpu = e.m_->cpu;
        for (u32 i = 0; i < 8; ++i) {
            args.d[i] = cpu.d[i];
        }
        for (u32 i = 0; i < 6; ++i) {
            args.a[i] = cpu.a[i];
        }
        args.d[0] = d0;
        args.d[1] = d1;
        args.a[1] = a1;
        if (lvo == dev_lvo::BeginIO || lvo == dev_lvo::AbortIO) {
            return call_vector(e, b, dev, lvo, args, d0_out, "device", false);
        }
        const ForbidScope alone(e);  // Open, Close and Expunge
        return call_vector(e, b, dev, lvo, args, d0_out, "device", false);
    }

    static bool is_queued_on_port(Bus& b, u32 port, u32 target) {
        Machine& m = b.machine();
        const u32 target_addr = native::guest_address(m, target);
        const u32 list = port + mp_MsgList;
        u32 n = b.r32(list + LH_HEAD);
        for (u32 count = 0; count < kMaxQueued; ++count) {
            const u32 succ = b.r32(n + LN_SUCC);
            if (!b.ok() || succ == 0) {
                return false;
            }
            if (native::guest_address(m, n) == target_addr) {
                return true;
            }
            n = succ;
        }
        return false;
    }

    static u32 wait_io(Exec& e, Bus& b, u32 io_raw) {
        Machine& m = b.machine();
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return 0;
        }
        const u32 flags = b.r8(io_raw + io_Flags);
        if (!b.ok()) {
            return 0;
        }
        if ((flags & IOF_QUICK) != 0) {
            return sign_extend_byte(b.r8(io_raw + io_Error));
        }
        const u32 port = b.r32(io_raw + mn_ReplyPort);
        if (!b.ok()) {
            return 0;
        }
        for (;;) {
            e.expire_timers();
            if (m.cpu.exit != ExitReason::None) {
                b.stop();
                return 0;
            }
            const u32 type = b.r8(io_raw + LN_TYPE);
            if (!b.ok()) {
                return 0;
            }
            if (type == NT_REPLYMSG) {
                break;
            }
            if (native::guest_address(m, port) == 0) {
                fault_null(b);
                return 0;
            }
            const u32 sig_bit = b.r8(port + mp_SigBit);
            if (!b.ok()) {
                return 0;
            }
            const u32 mask = sig_bit < 32 ? (1u << sig_bit) : 0;
            if (wait_signals(e, b, mask) == 0 || !b.ok()) {
                return 0;
            }
        }
        if (native::guest_address(m, port) != 0 && is_queued_on_port(b, port, io_raw)) {
            remove(b, io_raw);
        }
        return sign_extend_byte(b.r8(io_raw + io_Error));
    }

    // Whether the device named leaf is never loaded from disk: the disk's
    // serial.device drives the serial port of an Amiga, which is not here,
    // and its Open runs into code that is not there either. It stays no
    // device, as it was before devices came from DEVS:.
    static bool kept_from_disk(const char* leaf) {
        for (const char* name : {"serial.device"}) {
            if (same_name_nocase(leaf, name)) {
                return true;
            }
        }
        return false;
    }

    // The record of the device named leaf while a task loads it, or null.
    static Exec::DeviceLoad* device_load(Exec& e, const char* leaf) {
        for (Exec::DeviceLoad& load : e.device_loads_) {
            if (load.loading && same_name_text(load.leaf, leaf)) {
                return &load;
            }
        }
        return nullptr;
    }

    // The device named leaf into dev, loaded from DEVS: (or from the path
    // name gives) once: an open from another task while one task loads it
    // waits for that and looks again, and one from the loading task itself,
    // as from the device's own init, gets nothing. dev is 0 when there is
    // no device; false when the run ended.
    static bool load_device(Exec& e, Bus& b, const char* name, const char* leaf, bool has_device,
                            u32& dev) {
        dev = 0;
        const u32 me = e.task_;
        if (Exec::DeviceLoad* busy = device_load(e, leaf)) {
            const u32 loader = busy->task;
            if (loader == me) {
                LogLine().text("exec: ").text(leaf).text(" opened while it is being loaded").send();
                return true;
            }
            const auto still = [&] {
                return busy->loading && busy->task == loader && same_name_text(busy->leaf, leaf);
            };
            // As in provide, several processors make this one block.
            while (still() && e.slot_of(loader) >= 0) {
                if ((e.multi_ || !e.yield_in_native()) && !e.sleep_turn(kProviderWaitUs)) {
                    // Given up: with an exit set the open goes no further,
                    // without one there is no device.
                    return b.ok() && e.m_->cpu.exit == ExitReason::None;
                }
            }
            if (still()) {
                if (e.slot_of(loader) >= 0) {
                    return b.ok();
                }
                // The task that was loading it is gone; this one loads it.
                busy->loading = false;
            }
            dev = find_name(b, e.base_ + DeviceList, leaf);
            if (dev != 0 || !b.ok()) {
                return b.ok();
            }
        }
        if (e.load_depth_ >= kMaxLoadDepth) {
            LogLine().text("exec: devices nested too deep to load ").text(name).send();
            return true;
        }
        Exec::DeviceLoad* record = nullptr;
        for (Exec::DeviceLoad& load : e.device_loads_) {
            if (!load.loading) {
                record = &load;
                break;
            }
        }
        if (record != nullptr) {
            u32 n = 0;
            for (; leaf[n] != '\0' && n + 1 < sizeof record->leaf; ++n) {
                record->leaf[n] = leaf[n];
            }
            record->leaf[n] = '\0';
            record->loading = true;
            record->task = me;
        }
        char path[kMaxName + 8];
        named_path(name, has_device, "DEVS:", path);
        ++e.load_depth_;
        const bool loaded = load_library(e, b, path);
        --e.load_depth_;
        if (record != nullptr) {
            record->loading = false;
            record->task = 0;
        }
        if (!b.ok()) {
            return false;
        }
        if (loaded) {
            dev = find_name(b, e.base_ + DeviceList, leaf);
        }
        return b.ok();
    }

    static void open_device_fail(Bus& b, Machine& m, u32 io_raw) {
        b.w32(io_raw + io_Device, 0);
        b.w8(io_raw + io_Error, static_cast<u8>(IOERR_OPENFAIL));
        if (b.ok()) {
            native::set_result(m, static_cast<u32>(-1));
        }
    }

    static void open_device_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 name_raw = m.cpu.a[0];
        const u32 unit = m.cpu.d[0];
        const u32 io_raw = m.cpu.a[1];
        const u32 flags = m.cpu.d[1];
        if (native::guest_address(m, name_raw) == 0 || native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        char name[kMaxName];
        if (!b.string(name_raw, name, sizeof name)) {
            if (b.ok()) {
                LogLine().text("exec: device name too long").send();
                open_device_fail(b, m, io_raw);
            }
            return;
        }
        const char* leaf = name;
        bool has_device = false;
        for (const char* p = name; *p != '\0'; ++p) {
            if (*p == ':' || *p == '/') {
                has_device = has_device || *p == ':';
                leaf = p + 1;
            }
        }
        u32 dev = find_name(b, e.base_ + DeviceList, leaf);
        if (!b.ok()) {
            return;
        }
        // A device not in the list comes from DEVS: as a library from LIBS:.
        if (dev == 0 && e.loader_.load != nullptr && !kept_from_disk(leaf) &&
            !load_device(e, b, name, leaf, has_device, dev)) {
            return;
        }
        if (dev == 0) {
            LogLine().text("exec: no device ").text(name).send();
            open_device_fail(b, m, io_raw);
            return;
        }
        b.w32(io_raw + io_Device, dev);
        b.w8(io_raw + io_Error, 0);
        if (!b.ok()) {
            return;
        }
        u32 d0_out = 0;
        if (!call_device_vector(e, b, dev, dev_lvo::Open, unit, flags, io_raw, d0_out)) {
            return;
        }
        const u32 err = sign_extend_byte(b.r8(io_raw + io_Error));
        if (b.ok()) {
            native::set_result(m, err);
        }
    }

    static void close_device_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            return;
        }
        const u32 dev = b.r32(io_raw + io_Device);
        if (!b.ok()) {
            return;
        }
        u32 seglist = 0;
        if (native::guest_address(m, dev) != 0) {
            if (!call_device_vector(e, b, dev, dev_lvo::Close, 0, 0, io_raw, seglist)) {
                return;
            }
        }
        b.w32(io_raw + io_Device, 0);
        // A device that expunged on its last close gives its seglist back.
        unload_expunged(e, seglist);
    }

    // AddDevice(device A1): a device its own init made, as one without
    // RTF_AUTOINIT does, goes on DeviceList by its priority with its
    // vectors summed.
    static void add_device_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 dev = m.cpu.a[1];
        if (native::guest_address(m, dev) == 0) {
            fault_null(b);
            return;
        }
        b.w8(dev + LN_TYPE, NT_DEVICE);
        b.w8(dev + LIB_FLAGS, b.r8(dev + LIB_FLAGS) | LIBF_CHANGED);
        sum_library(b, dev);
        enqueue(b, e.base_ + DeviceList, dev);
    }

    // RemDevice(device A1): the device's Expunge vector asks it to remove
    // itself; the seglist it gives back when it did is unloaded when exec
    // loaded it.
    static void rem_device_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 dev = m.cpu.a[1];
        if (native::guest_address(m, dev) == 0) {
            fault_null(b);
            return;
        }
        u32 seglist = 0;
        if (call_device_vector(e, b, dev, dev_lvo::Expunge, 0, 0, dev, seglist)) {
            unload_expunged(e, seglist);
            native::set_result(m, seglist);
        }
    }

    // RemLibrary: its Expunge vector asks the library to remove itself, as a
    // device's does; what it gives back when it did is unloaded when exec
    // loaded it.
    static void rem_library_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 lib = m.cpu.a[1];
        if (native::guest_address(m, lib) == 0) {
            fault_null(b);
            return;
        }
        u32 seglist = 0;
        if (call_device_vector(e, b, lib, lib_lvo::Expunge, 0, 0, lib, seglist)) {
            unload_expunged(e, seglist);
            native::set_result(m, seglist);
        }
    }

    static void do_io_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        const u32 dev = b.r32(io_raw + io_Device);
        if (!b.ok()) {
            return;
        }
        if (native::guest_address(m, dev) == 0) {
            fault_null(b);
            return;
        }
        b.w8(io_raw + io_Flags, IOF_QUICK);
        b.w8(io_raw + LN_TYPE, NT_MESSAGE);
        if (!b.ok()) {
            return;
        }
        u32 d0_out = 0;
        if (!call_device_vector(e, b, dev, dev_lvo::BeginIO, 0, 0, io_raw, d0_out)) {
            return;
        }
        const u32 flags = b.r8(io_raw + io_Flags);
        if (!b.ok()) {
            return;
        }
        if ((flags & IOF_QUICK) != 0) {
            const u32 err = sign_extend_byte(b.r8(io_raw + io_Error));
            if (b.ok()) {
                native::set_result(m, err);
            }
            return;
        }
        const u32 err = wait_io(e, b, io_raw);
        if (b.ok()) {
            native::set_result(m, err);
        }
    }

    static void send_io_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        const u32 dev = b.r32(io_raw + io_Device);
        if (!b.ok()) {
            return;
        }
        if (native::guest_address(m, dev) == 0) {
            fault_null(b);
            return;
        }
        b.w8(io_raw + io_Flags, 0);
        b.w8(io_raw + LN_TYPE, NT_MESSAGE);
        if (!b.ok()) {
            return;
        }
        u32 d0_out = 0;
        (void)call_device_vector(e, b, dev, dev_lvo::BeginIO, 0, 0, io_raw, d0_out);
    }

    static void check_io_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        e.expire_timers();
        if (m.cpu.exit != ExitReason::None) {
            return;
        }
        const u32 flags = b.r8(io_raw + io_Flags);
        const u32 type = b.r8(io_raw + LN_TYPE);
        if (!b.ok()) {
            return;
        }
        const bool done = (flags & IOF_QUICK) != 0 || type == NT_REPLYMSG;
        native::set_result(m, done ? io_raw : 0);
    }

    static void wait_io_lvo(void* ctx, Machine& m) {
        Bus b(m);
        const u32 err = wait_io(of(ctx), b, m.cpu.a[1]);
        if (b.ok()) {
            native::set_result(m, err);
        }
    }

    static void abort_io_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        const u32 dev = b.r32(io_raw + io_Device);
        if (!b.ok()) {
            return;
        }
        if (native::guest_address(m, dev) == 0) {
            fault_null(b);
            return;
        }
        u32 d0_out = 0;
        if (!call_device_vector(e, b, dev, dev_lvo::AbortIO, 0, 0, io_raw, d0_out)) {
            return;
        }
        native::set_result(m, d0_out);
    }

    static void create_io_request_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 port = m.cpu.a[0];
        const u32 size = m.cpu.d[0];
        if (native::guest_address(m, port) == 0 || size < MN_SIZE || size > 0xFFFF) {
            native::set_result(m, 0);
            return;
        }
        const u32 req = e.alloc_mem(size, MEMF_PUBLIC | MEMF_CLEAR);
        if (req == 0) {
            native::set_result(m, 0);
            return;
        }
        b.w8(req + LN_TYPE, NT_REPLYMSG);
        b.w32(req + mn_ReplyPort, port);
        b.w16(req + mn_Length, size);
        if (!b.ok()) {
            e.free_mem(req, size);
            return;
        }
        e.claim_for_program(req, size);
        native::set_result(m, req);
    }

    static void delete_io_request_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[0];
        if (native::guest_address(m, io_raw) == 0) {
            return;
        }
        const u32 len = b.r16(io_raw + mn_Length);
        if (!b.ok() || len == 0) {
            return;
        }
        e.free_mem(io_raw, len);
    }

    // --- semaphores ------------------------------------------------------

    static void new_min_list(Bus& b, u32 list) {
        b.w32(list + MLH_HEAD, list + MLH_TAIL);
        b.w32(list + MLH_TAIL, 0);
        b.w32(list + MLH_TAILPRED, list + MLH_HEAD);
    }

    static void init_semaphore(Exec& e, Bus& b, u32 sem_raw) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        if (sem == 0) {
            fault_null(b);
            return;
        }
        b.w8(sem + LN_TYPE, NT_SIGNALSEM);
        b.w16(sem + SS_NESTCOUNT, 0);
        new_min_list(b, sem + SS_WAITQUEUE);
        new_min_list(b, sem + SS_MULTIPLELINK);
        b.w32(sem + SS_OWNER, 0);
        b.w16(sem + SS_QUEUECOUNT, 0xFFFF);
        if (!b.ok()) {
            return;
        }
        if (Exec::SemWaitQueue* q = e.sem_queue(sem, false)) {
            e.sem_queues_.remove(q);
        }
        std::erase_if(e.holds_, [sem](const Exec::Hold& h) { return h.sem == sem; });
    }

    // Counts a hold of the running task's.
    static bool taken(Exec& e, u32 sem) {
        const i32 cur = e.sched_.current();
        e.note_hold(sem, native::guest_address(*e.m_, e.task_),
                    cur >= 0 ? e.tasks_[cur].program : 0);
        return true;
    }

    // The wait for the semaphore failed: what a release handed the task
    // meanwhile goes back.
    static void give_back(Exec& e, i32 cur, u32 sem) {
        if (e.tasks_[cur].granted != sem) {
            return;
        }
        e.tasks_[cur].granted = 0;
        Bus b(*e.m_);
        release_semaphore(e, b, sem);
    }

    // Whether the task in slot id waits or is suspended; true for no task.
    static bool stuck(const Exec& e, i32 id) {
        if (id < 0) {
            return true;
        }
        const Scheduler::Slot& s = e.sched_.slot(static_cast<u32>(id));
        return s.state == TaskState::Waiting || s.state == TaskState::Removed || s.suspended;
    }

    // Whether a task that holds the semaphore cannot go on, or none can be
    // told to hold it.
    static bool holder_stuck(Exec& e, u32 sem) {
        if (e.semaphore_watched(sem)) {
            bool held = false;
            for (const Exec::Hold& h : e.holds_) {
                if (h.sem != sem) {
                    continue;
                }
                held = true;
                if (stuck(e, e.slot_of(h.task))) {
                    return true;
                }
            }
            return !held;
        }
        u32 owner = 0;
        return !e.m_->mem.read32(sem + SS_OWNER, owner) ||
               stuck(e, e.slot_of(native::guest_address(*e.m_, owner)));
    }

    // One hold the task in slot id has on the semaphore goes, if it has one.
    static void give_up_hold(Exec& e, Bus& b, u32 id, u32 sem_raw) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        const u32 task = native::guest_address(*e.m_, e.tasks_[id].task_addr);
        u32 nest = 0;
        u32 owner = 0;
        if (!e.m_->mem.read16(sem + SS_NESTCOUNT, nest) || static_cast<i16>(nest) <= 0 ||
            !e.m_->mem.read32(sem + SS_OWNER, owner)) {
            return;
        }
        const bool mine = e.semaphore_watched(sem)
                              ? std::any_of(e.holds_.begin(), e.holds_.end(),
                                            [&](const Exec::Hold& h) {
                                                return h.sem == sem && h.task == task;
                                            })
                              : owner == 0 || native::guest_address(*e.m_, owner) == task;
        if (mine) {
            e.drop_hold(sem, task);
            pass_semaphore_on(e, b, sem);
        }
    }

    // Run whenever a task begins to wait or is suspended: a task that cannot
    // go on may need what a waiting one keeps before it releases what that
    // one waits for, so that one's holds are given back for it.
    static void give_up_kept_holds(Exec& e, Bus& b) {
        for (u32 id = 0; id < e.sched_.size(); ++id) {
            Exec::TaskContext& tc = e.tasks_[id];
            if (tc.kept.empty() || !holder_stuck(e, tc.awaited)) {
                continue;
            }
            const std::vector<u32> kept = std::move(tc.kept);
            tc.kept.clear();
            for (auto sem = kept.rbegin(); sem != kept.rend(); ++sem) {
                give_up_hold(e, b, id, *sem);
            }
        }
    }

    // True once the running task has the semaphore. A breakable wait is a
    // program's ObtainSemaphore, which the boot task's Ctrl+C ends once it is
    // over. While it waits the task goes on holding those in kept, which it
    // has; what exec gives back for it leaves kept.
    static bool obtain_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared, bool breakable,
                                 std::vector<u32>* kept = nullptr) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        if (sem == 0) {
            fault_null(b);
            return false;
        }
        if (e.abandon_if_removed(b)) {
            return false;
        }
        const i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
        const u32 owner = native::guest_address(*e.m_, b.r32(sem + SS_OWNER));
        const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
        if (!b.ok()) {
            return false;
        }
        const i32 cur = e.sched_.current();
        const u32 cur_addr = native::guest_address(*e.m_, e.task_);

        if (nest == 0) {
            b.w32(sem + SS_OWNER, shared ? 0 : e.task_);
            b.w16(sem + SS_NESTCOUNT, 1);
            b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
            return b.ok() && taken(e, sem);
        }
        if ((owner != 0 && owner == cur_addr) || (shared && owner == 0)) {
            b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest + 1));
            b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
            return b.ok() && taken(e, sem);
        }

        Exec::SemWaitQueue* q = cur >= 0 ? e.sem_queue(sem, true) : nullptr;
        // Room for the waiter first, so that nothing has to be taken back.
        if (q == nullptr || !q->waiters.reserve(q->waiters.size() + 1)) {
            if (q != nullptr && q->waiters.empty()) {
                e.sem_queues_.remove(q);
            }
            LogLine().text("exec: no memory to wait for a semaphore").send();
            end_run(b.machine(), ExitReason::Unimplemented);
            b.stop();
            return false;
        }
        if (cur_addr != 0) {
            b.w32(cur_addr + TC_SIGWAIT, 0);
            b.w8(cur_addr + TC_STATE, TS_WAIT);
            enqueue(b, e.base_ + TaskWait, cur_addr);
            if (!b.ok()) {
                return false;
            }
        }
        (void)q->waiters.push_back({static_cast<u32>(cur), shared});
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        if (!b.ok()) {
            e.remove_sem_waiter(static_cast<u32>(cur));
            return false;
        }
        e.tasks_[cur].granted = 0;
        e.tasks_[cur].abandoned = 0;
        if (kept != nullptr) {
            e.tasks_[cur].kept = *kept;
            e.tasks_[cur].awaited = sem;
        }
        e.sched_.wait(cur);
        give_up_kept_holds(e, b);
        e.kick_cores();
        switch_away_after_block(e, b, cur, cur_addr, false);

        Machine& m = b.machine();
        if (kept != nullptr) {
            *kept = std::move(e.tasks_[cur].kept);
            e.tasks_[cur].kept.clear();
        }
        if (e.sched_.current() != cur && m.cpu.exit == ExitReason::None) {
            return false;
        }
        if (e.tasks_[cur].abandoned == sem) {
            e.tasks_[cur].abandoned = 0;
            return false;
        }
        if (e.abort_to_boot_task_ && cur == 0) {
            e.remove_sem_waiter(static_cast<u32>(cur));
            give_back(e, cur, sem);
            end_run(m, ExitReason::Unimplemented);
            b.stop();
            return false;
        }
        if (m.cpu.exit != ExitReason::None) {
            e.remove_sem_waiter(static_cast<u32>(cur));
            give_back(e, cur, sem);
            b.stop();
            return false;
        }
        if (breakable && cur == 0) {
            const u32 after = signals(e, b);
            if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
                store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                e.remove_sem_waiter(0);
                give_back(e, cur, sem);
                LogLine().text("exec: ObtainSemaphore interrupted by Ctrl+C").send();
                end_run(m, ExitReason::Break);
                b.stop();
                return false;
            }
        }
        if (e.has_sem_waiter(sem, static_cast<u32>(cur))) {
            e.remove_sem_waiter(static_cast<u32>(cur));
            restore_task_from_wait(e, b, cur, cur_addr);
            end_run(m, ExitReason::Unimplemented);
            b.stop();
            return false;
        }
        e.tasks_[cur].granted = 0;
        return true;
    }

    // Wakes those that wait for a semaphore that goes, without it.
    static void abandon_waiters(Exec& e, u32 sem) {
        for (u32 id = 0; id < e.sched_.size(); ++id) {
            Exec::TaskContext& tc = e.tasks_[id];
            if (tc.granted == sem) {
                tc.granted = 0;
                tc.abandoned = sem;
            }
        }
        Exec::SemWaitQueue* q = e.sem_queue(sem, false);
        if (q == nullptr) {
            return;
        }
        Bus b(*e.m_);
        std::vector<u32> bids;
        while (!q->waiters.empty()) {
            const Exec::SemWaitQueue::Waiter w = q->waiters[0];
            q->waiters.erase(0);
            if (w.bid != 0) {
                bids.push_back(w.bid);
            } else if (e.sched_.valid(static_cast<i32>(w.id))) {
                e.tasks_[w.id].abandoned = sem;
                wake_sem_waiter(e, b, w.id);
            }
        }
        e.sem_queues_.remove(q);
        // A bid is answered without the semaphore, which it still names as 0.
        for (const u32 bid : bids) {
            (void)reply_msg(e, b, bid);
        }
        if (e.sched_.should_switch_now()) {
            e.pending_switch() = true;
        }
    }

    static u32 attempt_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        if (sem == 0) {
            fault_null(b);
            return 0;
        }
        const i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
        const u32 owner = native::guest_address(*e.m_, b.r32(sem + SS_OWNER));
        const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
        if (!b.ok()) {
            return 0;
        }
        const u32 cur_addr = native::guest_address(*e.m_, e.task_);

        if (nest == 0) {
            b.w32(sem + SS_OWNER, shared ? 0 : e.task_);
            b.w16(sem + SS_NESTCOUNT, 1);
            b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
            return b.ok() && taken(e, sem) ? 1 : 0;
        }
        if ((owner != 0 && owner == cur_addr) || (shared && owner == 0)) {
            b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest + 1));
            b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
            return b.ok() && taken(e, sem) ? 1 : 0;
        }
        return 0;
    }

    // Bids for the semaphore without waiting: the message comes back to its
    // reply port once the semaphore is the caller's.
    static void procure(Exec& e, Bus& b, u32 sem_raw, u32 message_raw) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        const u32 message = native::guest_address(*e.m_, message_raw);
        if (sem == 0 || message == 0) {
            fault_null(b);
            return;
        }
        const bool shared = b.r32(message + LN_NAME) == SM_SHARED;
        b.w32(message + ssm_Semaphore, 0);
        if (!b.ok()) {
            return;
        }
        if (attempt_semaphore(e, b, sem, shared) != 0) {
            b.w32(message + ssm_Semaphore, sem);
            (void)reply_msg(e, b, message);
            return;
        }
        if (!b.ok()) {
            return;
        }
        const i32 cur = e.sched_.current();
        Exec::SemWaitQueue* q = cur >= 0 ? e.sem_queue(sem, true) : nullptr;
        if (q == nullptr || !q->waiters.reserve(q->waiters.size() + 1)) {
            if (q != nullptr && q->waiters.empty()) {
                e.sem_queues_.remove(q);
            }
            LogLine().text("exec: no memory to wait for a semaphore").send();
            (void)reply_msg(e, b, message);
            return;
        }
        const u16 qcount = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT));
        b.w8(message + LN_TYPE, NT_MESSAGE);
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        if (b.ok()) {
            (void)q->waiters.push_back({static_cast<u32>(cur), shared, message});
        } else if (q->waiters.empty()) {
            e.sem_queues_.remove(q);
        }
    }

    // Takes a bid back: one still waiting is answered without the semaphore,
    // and one that got it gives it up.
    static void vacate(Exec& e, Bus& b, u32 sem_raw, u32 message_raw) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        const u32 message = native::guest_address(*e.m_, message_raw);
        if (sem == 0 || message == 0) {
            fault_null(b);
            return;
        }
        Exec::SemWaitQueue* q = e.sem_queue(sem, false);
        for (u32 i = 0; q != nullptr && i < q->waiters.size(); ++i) {
            if (q->waiters[i].bid != message) {
                continue;
            }
            q->waiters.erase(i);
            if (q->waiters.empty()) {
                e.sem_queues_.remove(q);
            }
            b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1));
            b.w32(message + ssm_Semaphore, 0);
            (void)reply_msg(e, b, message);
            return;
        }
        if (b.r32(message + ssm_Semaphore) == sem && b.ok()) {
            b.w32(message + ssm_Semaphore, 0);
            release_semaphore(e, b, sem);
        }
    }

    static void procure_lvo(void* ctx, Machine& m) {
        Bus b(m);
        procure(of(ctx), b, m.cpu.a[0], m.cpu.a[1]);
    }

    static void vacate_lvo(void* ctx, Machine& m) {
        Bus b(m);
        vacate(of(ctx), b, m.cpu.a[0], m.cpu.a[1]);
    }

    static void wake_sem_waiter(Exec& e, Bus& b, u32 wid) {
        if (e.sched_.slot(wid).state != TaskState::Waiting) {
            return;
        }
        const u32 waddr = e.tasks_[wid].task_addr;
        if (waddr != 0) {
            remove(b, waddr);
            b.w8(waddr + TC_STATE, TS_READY);
        }
        e.sched_.wake(static_cast<i32>(wid));
        if (waddr != 0) {
            enqueue(b, e.base_ + TaskReady, waddr);
        }
        e.kick_cores();
    }

    // One hold of the running task's goes.
    static void release_semaphore(Exec& e, Bus& b, u32 sem_raw) {
        const u32 sem = native::guest_address(*e.m_, sem_raw);
        if (sem == 0) {
            fault_null(b);
            return;
        }
        e.drop_hold(sem, native::guest_address(*e.m_, e.task_));
        pass_semaphore_on(e, b, sem);
        // A Forbid waits for this list's writer to let go.
        for (u32 core = 0, waiters = e.gate_waiters_; waiters != 0; ++core, waiters >>= 1) {
            if ((waiters & 1) != 0) {
                e.kick_core(core);
            }
        }
    }

    // The waiter at wid has the semaphore: its hold counts from here on.
    static void grant(Exec& e, u32 wid, u32 sem) {
        e.tasks_[wid].granted = sem;
        e.note_hold(sem, native::guest_address(*e.m_, e.tasks_[wid].task_addr),
                    e.tasks_[wid].program);
    }

    // Gives the waiter the semaphore, whose owner and count say so already:
    // a sleeper is woken, and a bid is sent back.
    static void hand_over(Exec& e, Bus& b, const Exec::SemWaitQueue::Waiter& w, u32 sem) {
        if (w.bid == 0) {
            grant(e, w.id, sem);
            wake_sem_waiter(e, b, w.id);
            return;
        }
        e.note_hold(sem, native::guest_address(*e.m_, e.tasks_[w.id].task_addr),
                    e.tasks_[w.id].program);
        b.w32(w.bid + ssm_Semaphore, sem);
        (void)reply_msg(e, b, w.bid);
    }

    // A waiter no longer asleep has given up; a bid stands while its task is
    // there.
    static bool still_wants(Exec& e, const Exec::SemWaitQueue::Waiter& w) {
        return w.bid != 0 ? e.sched_.valid(static_cast<i32>(w.id))
                          : e.sched_.slot(w.id).state == TaskState::Waiting;
    }

    // Tells the task that asked that a watched semaphore is free.
    static void came_free(Exec& e, Bus& b, u32 sem) {
        if (e.release_wake_task_ != 0 && e.semaphore_watched(sem) &&
            e.release_wake_task_ != native::guest_address(*e.m_, e.task_)) {
            signal_task(e, b, e.release_wake_task_, e.release_wake_mask_);
        }
    }

    // One hold fewer; the last one hands the semaphore to those waiting.
    static void pass_semaphore_on(Exec& e, Bus& b, u32 sem) {
        i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
        const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
        if (!b.ok() || nest <= 0) {
            return;
        }
        --nest;
        b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest));
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount - 1));
        if (nest > 0 || !b.ok()) {
            return;
        }

        Exec::SemWaitQueue* q = e.sem_queue(sem, false);
        while (q != nullptr && !q->waiters.empty()) {
            if (!still_wants(e, q->waiters[0])) {
                q->waiters.erase(0);
                const u16 qc = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1);
                b.w16(sem + SS_QUEUECOUNT, qc);
                continue;
            }
            if (!q->waiters[0].shared) {
                const Exec::SemWaitQueue::Waiter w = q->waiters[0];
                q->waiters.erase(0);
                if (q->waiters.empty()) {
                    e.sem_queues_.remove(q);
                }
                b.w32(sem + SS_OWNER, e.tasks_[w.id].task_addr);
                b.w16(sem + SS_NESTCOUNT, 1);
                hand_over(e, b, w, sem);
                if (e.sched_.should_switch_now()) {
                    e.pending_switch() = true;
                }
                return;
            }
            // Every shared waiter up to the next exclusive one gets it. The
            // count is whole before any is told, as a reply can run code.
            std::vector<Exec::SemWaitQueue::Waiter> takers;
            while (!q->waiters.empty() && q->waiters[0].shared) {
                const Exec::SemWaitQueue::Waiter w = q->waiters[0];
                q->waiters.erase(0);
                if (!still_wants(e, w)) {
                    const u16 qc = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1);
                    b.w16(sem + SS_QUEUECOUNT, qc);
                    continue;
                }
                takers.push_back(w);
            }
            if (!takers.empty()) {
                if (q->waiters.empty()) {
                    e.sem_queues_.remove(q);
                }
                b.w32(sem + SS_OWNER, 0);
                b.w16(sem + SS_NESTCOUNT, static_cast<u16>(takers.size()));
                for (const Exec::SemWaitQueue::Waiter& w : takers) {
                    hand_over(e, b, w, sem);
                }
                if (e.sched_.should_switch_now()) {
                    e.pending_switch() = true;
                }
                return;
            }
        }
        b.w32(sem + SS_OWNER, 0);
        if (q != nullptr) {
            e.sem_queues_.remove(q);
        }
        came_free(e, b, sem);
    }

    static void init_semaphore_lvo(void* ctx, Machine& m) {
        Bus b(m);
        init_semaphore(of(ctx), b, m.cpu.a[0]);
    }

    static void obtain_semaphore_lvo(void* ctx, Machine& m) {
        Bus b(m);
        obtain_semaphore(of(ctx), b, m.cpu.a[0], false, true);
    }

    static void release_semaphore_lvo(void* ctx, Machine& m) {
        Bus b(m);
        release_semaphore(of(ctx), b, m.cpu.a[0]);
    }

    static void attempt_semaphore_lvo(void* ctx, Machine& m) {
        Bus b(m);
        const u32 got = attempt_semaphore(of(ctx), b, m.cpu.a[0], false);
        if (b.ok()) {
            native::set_result(m, got);
        }
    }

    static void obtain_semaphore_shared_lvo(void* ctx, Machine& m) {
        Bus b(m);
        obtain_semaphore(of(ctx), b, m.cpu.a[0], true, true);
    }

    static void attempt_semaphore_shared_lvo(void* ctx, Machine& m) {
        Bus b(m);
        const u32 got = attempt_semaphore(of(ctx), b, m.cpu.a[0], true);
        if (b.ok()) {
            native::set_result(m, got);
        }
    }

    static void obtain_semaphore_list_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 list = native::guest_address(m, m.cpu.a[0]);
        if (list == 0) {
            fault_null(b);
            return;
        }
        for (u32 attempt = 0; attempt < kMaxListNodes; ++attempt) {
            u32 acquired[64]{};
            u32 acq_count = 0;
            u32 failed_sem = 0;
            u32 n = b.r32(list + LH_HEAD);
            for (u32 count = 0;; ++count) {
                if (count == kMaxListNodes) {
                    log_endless_list(list);
                    break;
                }
                const u32 succ = b.r32(n + LN_SUCC);
                if (!b.ok() || succ == 0) {
                    break;
                }
                if (attempt_semaphore(e, b, n, false) != 0) {
                    if (acq_count < 64) {
                        acquired[acq_count++] = n;
                    }
                } else {
                    failed_sem = n;
                    break;
                }
                n = succ;
            }
            if (!b.ok()) {
                return;
            }
            if (failed_sem == 0) {
                return;
            }
            for (u32 i = acq_count; i > 0; --i) {
                release_semaphore(e, b, acquired[i - 1]);
            }
            obtain_semaphore(e, b, failed_sem, false, true);
            if (!b.ok()) {
                return;
            }
            release_semaphore(e, b, failed_sem);
            if (!b.ok()) {
                return;
            }
        }
    }

    static void release_semaphore_list_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 list = native::guest_address(m, m.cpu.a[0]);
        if (list == 0) {
            fault_null(b);
            return;
        }
        u32 n = b.r32(list + LH_HEAD);
        for (u32 count = 0;; ++count) {
            if (count == kMaxListNodes) {
                log_endless_list(list);
                return;
            }
            const u32 succ = b.r32(n + LN_SUCC);
            if (!b.ok() || succ == 0) {
                return;
            }
            release_semaphore(e, b, n);
            n = succ;
        }
    }

    static void find_semaphore_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 name = m.cpu.a[1];
        if (native::guest_address(m, name) == 0) {
            fault_null(b);
            return;
        }
        b.r8(name);
        if (!b.ok()) {
            return;
        }
        const u32 found =
            find_node(b, e.base_ + SemaphoreList, [&](u32 n) { return b.equals(n, name); });
        if (b.ok()) {
            native::set_result(m, found);
        }
    }

    static void add_semaphore_lvo(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        const u32 sem = m.cpu.a[1];
        if (native::guest_address(m, sem) == 0) {
            fault_null(b);
            return;
        }
        init_semaphore(e, b, sem);
        if (b.ok()) {
            enqueue(b, e.base_ + SemaphoreList, sem);
        }
    }

    static void rem_semaphore_lvo(void*, Machine& m) {
        Bus b(m);
        const u32 sem = m.cpu.a[1];
        if (native::guest_address(m, sem) == 0) {
            fault_null(b);
            return;
        }
        remove(b, sem);
    }

    // --- RawDoFmt --------------------------------------------------------

    // Formats as native::raw_format describes. Each character goes to the
    // routine in A2, or into the buffer in A3 when A2 is 0, the closing NUL
    // too. D0 returns the data stream pointer past the last argument used.
    static void raw_do_fmt(void* ctx, Machine& m) {
        Exec& e = of(ctx);
        Bus b(m);
        u32 data = m.cpu.a[1];
        FormatOutput out{e, e.call_depth_, b, m.cpu.a[2], m.cpu.a[3]};
        if (native::raw_format(b, m.cpu.a[0], data, out) && out.put(0)) {
            native::set_result(m, data);
        }
    }
};

namespace {

struct ExecFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

// exec's gated functions.
namespace {

constexpr FunctionDef kAllocMem{exec_lvo::AllocMem, "AllocMem", ExecOps::alloc_mem, 2,
                                {Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kFreeMem{exec_lvo::FreeMem, "FreeMem", ExecOps::free_mem, 2,
                               {Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kAvailMem{exec_lvo::AvailMem, "AvailMem", ExecOps::avail_mem, 1,
                                {Reg::D1}, false, 0, true};
constexpr FunctionDef kAllocAbs{exec_lvo::AllocAbs, "AllocAbs", ExecOps::alloc_abs, 2,
                                {Reg::D0, Reg::A1}, false, 0, false};
constexpr FunctionDef kAllocate{exec_lvo::Allocate, "Allocate", ExecOps::allocate, 2,
                                {Reg::A0, Reg::D0}, false, 0, false};
constexpr FunctionDef kDeallocate{exec_lvo::Deallocate, "Deallocate", ExecOps::deallocate, 3,
                                  {Reg::A0, Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kAllocTrap{exec_lvo::AllocTrap, "AllocTrap", ExecOps::alloc_trap, 1,
                                 {Reg::D0}, false, 0xFFFFFFFFu, false};
constexpr FunctionDef kFreeTrap{exec_lvo::FreeTrap, "FreeTrap", ExecOps::free_trap, 1,
                                {Reg::D0}, false, 0, true};
constexpr FunctionDef kAllocVec{exec_lvo::AllocVec, "AllocVec", ExecOps::alloc_vec, 2,
                                {Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kFreeVec{exec_lvo::FreeVec, "FreeVec", ExecOps::free_vec, 1,
                               {Reg::A1}, false, 0, true};
constexpr FunctionDef kAllocEntry{exec_lvo::AllocEntry, "AllocEntry", ExecOps::alloc_entry, 1,
                                  {Reg::A0}, false, 0x80000000u, false};
constexpr FunctionDef kFreeEntry{exec_lvo::FreeEntry, "FreeEntry", ExecOps::free_entry, 1,
                                 {Reg::A0}, false, 0, true};
constexpr FunctionDef kCreatePool{exec_lvo::CreatePool, "CreatePool", ExecOps::create_pool, 3,
                                  {Reg::D0, Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kDeletePool{exec_lvo::DeletePool, "DeletePool", ExecOps::delete_pool, 1,
                                  {Reg::A0}, false, 0, true};
constexpr FunctionDef kAllocPooled{exec_lvo::AllocPooled, "AllocPooled", ExecOps::alloc_pooled, 2,
                                   {Reg::A0, Reg::D0}, false, 0, false};
constexpr FunctionDef kFreePooled{exec_lvo::FreePooled, "FreePooled", ExecOps::free_pooled, 3,
                                  {Reg::A0, Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kTypeOfMem{exec_lvo::TypeOfMem, "TypeOfMem", ExecOps::type_of_mem, 1,
    {Reg::A1}, false, 0, true};
constexpr FunctionDef kAddResource{exec_lvo::AddResource, "AddResource", ExecOps::add_resource_lvo, 1,
    {Reg::A1}, false, 0, true};
constexpr FunctionDef kOpenLibrary{exec_lvo::OpenLibrary, "OpenLibrary", ExecOps::open_library_lvo, 2,
    {Reg::A1, Reg::D0}, false, 0, false};
constexpr FunctionDef kCloseLibrary{exec_lvo::CloseLibrary, "CloseLibrary", ExecOps::close_library, 1,
    {Reg::A1}, false, 0, false};
constexpr FunctionDef kCreateMsgPort{exec_lvo::CreateMsgPort, "CreateMsgPort", ExecOps::create_msg_port_lvo, 0,
    {}, false, 0, false};
constexpr FunctionDef kDeleteMsgPort{exec_lvo::DeleteMsgPort, "DeleteMsgPort", ExecOps::delete_msg_port_lvo, 1,
    {Reg::A0}, false, 0, true};
constexpr FunctionDef kPutMsg{exec_lvo::PutMsg, "PutMsg", ExecOps::put_msg_lvo, 2,
    {Reg::A0, Reg::A1}, false, 0, true};
constexpr FunctionDef kGetMsg{exec_lvo::GetMsg, "GetMsg", ExecOps::get_msg_lvo, 1,
    {Reg::A0}, false, 0, true};
constexpr FunctionDef kReplyMsg{exec_lvo::ReplyMsg, "ReplyMsg", ExecOps::reply_msg_lvo, 1,
    {Reg::A1}, false, 0, true};
constexpr FunctionDef kSignal{exec_lvo::Signal, "Signal", ExecOps::signal_lvo, 2,
    {Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kAllocSignal{exec_lvo::AllocSignal, "AllocSignal", ExecOps::alloc_signal_lvo, 1,
    {Reg::D0}, false, 0xFFFFFFFFu, true};
constexpr FunctionDef kFreeSignal{exec_lvo::FreeSignal, "FreeSignal", ExecOps::free_signal_lvo, 1,
    {Reg::D0}, false, 0, true};
constexpr FunctionDef kSetSignal{exec_lvo::SetSignal, "SetSignal", ExecOps::set_signal, 2,
    {Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kAddTask{exec_lvo::AddTask, "AddTask", ExecOps::add_task_lvo, 3,
    {Reg::A1, Reg::A2, Reg::A3}, false, 0, true};

// In the order of Exec::Gate.
constexpr const FunctionDef* kExecGates[] = {&kAllocMem, &kFreeMem, &kAvailMem, &kAllocVec,
                                             &kFreeVec, &kAllocEntry, &kFreeEntry,
    &kCreatePool,
    &kDeletePool,
    &kAllocPooled,
    &kFreePooled,
    &kAllocAbs,
    &kAllocate,
    &kDeallocate,
    &kAllocTrap,
    &kFreeTrap,
    &kTypeOfMem,
    &kAddResource,
    &kOpenLibrary,
    &kCloseLibrary,
    &kCreateMsgPort,
    &kDeleteMsgPort,
    &kPutMsg,
    &kGetMsg,
    &kReplyMsg,
    &kSignal,
    &kAllocSignal,
    &kFreeSignal,
    &kSetSignal,
    &kAddTask};

}  // namespace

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

bool Exec::enter_interrupt(u32 level) {
    constexpr u32 kAutovectors = 0x60;
    constexpr u32 kHandlerBytes = 2;
    if (m_ == nullptr || task_ == 0 || level < 1 || level > 7) {
        return false;
    }
    CpuState& cpu = m_->cpu;
    const u32 mask = (cpu.sr >> 8) & 7;
    if (level <= mask && level != 7) {
        return false;
    }
    // Disable turns INTENA's master bit off, which holds off every level
    // but the non-maskable one.
    if (level != 7 && nest_count(IDNestCnt) >= 0) {
        return false;
    }
    Bus b(*m_);
    const u32 vector = 24 + level;
    const u32 handler = b.r32(ExecOps::vector_table(*m_) + kAutovectors + level * 4);
    const m68k::ExceptionFrame frame = m68k::exception_frame(
        ExecOps::exception_model(*m_), cpu.sr, cpu.pc, vector, cpu.insn_pc);
    const u32 top = m68k::exception_stack(cpu);
    const u32 sp = top - frame.bytes;
    const u32 lower = b.r32(task_ + TC_SPLOWER);
    const u32 upper = b.r32(task_ + TC_SPUPPER);
    const bool overflows = top >= lower && top <= upper && sp < lower;
    if (!b.ok() || handler == 0 ||
        (handler >= kSystemHandler && handler < kSystemHandlersEnd) || (handler & 1) != 0 ||
        b.bytes_at(handler, kHandlerBytes) == nullptr || overflows || (sp & 1) != 0 ||
        b.bytes_at(sp, frame.bytes) == nullptr) {
        return false;
    }
    if ((cpu.sr & 0x2000) == 0) {
        cpu.usp = cpu.a[7];
    }
    ExecOps::stack_frame(b, sp, frame);
    cpu.a[7] = sp;
    cpu.sr = static_cast<u16>(((cpu.sr | 0x2000) & ~0x8700) | (level << 8));
    cpu.pc = handler;
    return true;
}

bool Exec::accepts(const Region& region, u32 flags) {
    return (region.attributes & flags & kMemoryTypes) == (flags & kMemoryTypes);
}

bool Exec::make_region(Bus& b, u32 from, u32 until, u32 attributes, u8 priority) {
    const u64 start = (static_cast<u64>(from) + 7) & ~static_cast<u64>(7);
    const u32 end = until & ~7u;
    if (start + MH_SIZE + MC_SIZE > end) {
        return false;
    }
    Region& region = regions_[region_count_++];
    region.header = static_cast<u32>(start);
    region.lower = region.header + MH_SIZE;
    region.upper = end;
    region.free_bytes = end - region.lower;
    region.attributes = attributes;
    for (u32 i = 0; i < MH_SIZE; ++i) {
        b.w8(region.header + i, 0);
    }
    b.w8(region.header + LN_TYPE, NT_MEMORY);
    b.w8(region.header + LN_PRI, priority);
    b.w16(region.header + MH_ATTRIBUTES, static_cast<u16>(attributes));
    b.w32(region.header + MH_FIRST, region.lower);
    b.w32(region.header + MH_LOWER, region.lower);
    b.w32(region.header + MH_UPPER, region.upper);
    b.w32(region.header + MH_FREE, region.free_bytes);
    b.w32(region.lower + MC_NEXT, 0);
    b.w32(region.lower + MC_BYTES, region.free_bytes);
    return b.ok();
}

void Exec::hide_system_memory() {
    const u32 at = m_ == nullptr ? region_count_ : region_holding(base_, 1);
    if (at >= region_count_ || (regions_[at].attributes & MEMF_CHIP) != 0 ||
        region_count_ == kMaxRegions) {
        return;
    }
    Region& system = regions_[at];
    GuestMemory& mem = m_->mem;
    // The last free chunk, and the link that leads to it.
    u32 link = system.header + MH_FIRST;
    u32 before = link;
    u32 last = 0;
    u32 bytes = 0;
    u32 floor = system.lower;
    u32 chunk = 0;
    mem.read32(link, chunk);
    while (chunk != 0) {
        u32 next = 0;
        if (!read_chunk(mem, chunk, floor, system.upper, next, bytes)) {
            log_corrupt_memory_list();
            return;
        }
        last = chunk;
        before = link;
        floor = chunk + bytes;
        link = chunk + MC_NEXT;
        chunk = next;
    }
    if (last == 0 || last + bytes != system.upper || bytes < MH_SIZE + MC_SIZE) {
        return;
    }

    Bus b(*m_);
    Region open = system;
    open.header = last;
    open.lower = last + MH_SIZE;
    open.free_bytes = open.upper - open.lower;
    for (u32 i = 0; i < MH_SIZE; ++i) {
        b.w8(open.header + i, b.r8(system.header + i));
    }
    b.w32(open.header + MH_FIRST, open.lower);
    b.w32(open.header + MH_LOWER, open.lower);
    b.w32(open.header + MH_FREE, open.free_bytes);
    b.w32(open.lower + MC_NEXT, 0);
    b.w32(open.lower + MC_BYTES, open.free_bytes);
    // The new header takes the old one's place in MemList.
    b.w32(b.r32(system.header + LN_PRED) + LN_SUCC, open.header);
    b.w32(b.r32(system.header + LN_SUCC) + LN_PRED, open.header);

    system.upper = last;
    system.free_bytes -= bytes;
    b.w32(before, 0);
    b.w32(system.header + MH_UPPER, system.upper);
    b.w32(system.header + MH_FREE, system.free_bytes);
    regions_[region_count_++] = system;
    system = open;
}

bool Exec::make_chip_regions(Bus& b, u32 from, u32 until) {
    constexpr u32 kAttributes = MEMF_CHIP | MEMF_PUBLIC;
    const u32 below = std::min(until, kHardwareStart);
    const u32 above = std::max(from, kHardwareEnd);
    bool made = from < below && make_region(b, from, below, kAttributes, kChipPriority);
    if (above < until) {
        made = make_region(b, above, until, kAttributes, kChipPriority) || made;
    }
    return made;
}

u32 Exec::region_holding(u32 addr, u32 bytes) const {
    for (u32 i = 0; i < region_count_; ++i) {
        const Region& region = regions_[i];
        if (bytes <= region.upper - region.lower && addr >= region.lower &&
            static_cast<u64>(addr) + round8(bytes) <= region.upper) {
            return i;
        }
    }
    return region_count_;
}

u32 Exec::free_bytes(u32 attributes) const {
    u32 total = 0;
    for (u32 i = 0; i < region_count_; ++i) {
        total += accepts(regions_[i], attributes) ? regions_[i].free_bytes : 0;
    }
    return total;
}

u32 Exec::total_bytes(u32 attributes) const {
    u32 total = 0;
    for (u32 i = 0; i < region_count_; ++i) {
        total += accepts(regions_[i], attributes) ? regions_[i].upper - regions_[i].lower : 0;
    }
    return total;
}

// body of: TypeOfMem
u32 Exec::type_of_mem_body(u32 addr) const {
    if (m_ == nullptr) {
        return 0;
    }
    const u32 i = region_holding(native::guest_address(*m_, addr), 1);
    return i < region_count_ ? regions_[i].attributes : 0;
}

u32 Exec::largest_free(const Region& region) const {
    u32 largest = 0;
    u32 chunk = 0;
    u32 floor = region.lower;
    m_->mem.read32(region.header + MH_FIRST, chunk);
    while (chunk != 0) {
        u32 next = 0;
        u32 bytes = 0;
        if (!read_chunk(m_->mem, chunk, floor, region.upper, next, bytes)) {
            log_corrupt_memory_list();
            break;
        }
        largest = bytes > largest ? bytes : largest;
        floor = chunk + bytes;
        chunk = next;
    }
    return largest;
}

u32 Exec::alloc(u32 bytes, u32 flags) {
    if (m_ == nullptr || bytes == 0) {
        return 0;
    }
    for (u32 i = 0; i < region_count_; ++i) {
        if (!accepts(regions_[i], flags) || bytes > regions_[i].upper - regions_[i].lower) {
            continue;
        }
        const u32 size = round8(bytes);
        const u32 block = (flags & MEMF_REVERSE) != 0 ? alloc_from_top(regions_[i], size)
                                                       : alloc_from(regions_[i], size);
        if (block == 0) {
            continue;
        }
        if ((flags & MEMF_CLEAR) != 0) {
            for (u32 j = 0; j < size; ++j) {
                m_->mem.base[block + j] = 0;
            }
        }
        return block;
    }
    return 0;
}

// Takes size bytes off the region's count of free bytes, here and in its
// header.
void Exec::take_from_count(Region& region, u32 size) {
    region.free_bytes = region.free_bytes >= size ? region.free_bytes - size : 0;
    m_->mem.write32(region.header + MH_FREE, region.free_bytes);
}

// As alloc_from, but from the top of the highest chunk that holds size.
u32 Exec::alloc_from_top(Region& region, u32 size) {
    GuestMemory& mem = m_->mem;
    u32 link = region.header + MH_FIRST;
    u32 chunk = 0;
    u32 floor = region.lower;
    u32 found_link = 0;
    u32 found = 0;
    u32 found_next = 0;
    u32 found_avail = 0;
    mem.read32(link, chunk);
    while (chunk != 0) {
        u32 next = 0;
        u32 avail = 0;
        if (!read_chunk(mem, chunk, floor, region.upper, next, avail)) {
            log_corrupt_memory_list();
            return 0;
        }
        if (avail >= size) {
            found_link = link;
            found = chunk;
            found_next = next;
            found_avail = avail;
        }
        floor = chunk + avail;
        link = chunk + MC_NEXT;
        chunk = next;
    }
    if (found == 0) {
        return 0;
    }
    if (found_avail == size) {
        mem.write32(found_link, found_next);
    } else {
        mem.write32(found + MC_BYTES, found_avail - size);
    }
    take_from_count(region, size);
    return found + found_avail - size;
}

u32 Exec::alloc_from(Region& region, u32 size) {
    GuestMemory& mem = m_->mem;
    u32 link = region.header + MH_FIRST;
    u32 chunk = 0;
    u32 floor = region.lower;
    mem.read32(link, chunk);
    while (chunk != 0) {
        u32 next = 0;
        u32 avail = 0;
        if (!read_chunk(mem, chunk, floor, region.upper, next, avail)) {
            log_corrupt_memory_list();
            return 0;
        }
        if (avail >= size) {
            if (avail == size) {
                mem.write32(link, next);
            } else {
                const u32 rest = chunk + size;
                mem.write32(rest + MC_NEXT, next);
                mem.write32(rest + MC_BYTES, avail - size);
                mem.write32(link, rest);
            }
            take_from_count(region, size);
            return chunk;
        }
        floor = chunk + avail;
        link = chunk + MC_NEXT;
        chunk = next;
    }
    return 0;
}

bool Exec::free(u32 addr, u32 bytes) {
    if (m_ == nullptr) {
        return false;
    }
    addr = native::guest_address(*m_, addr);
    if (addr == 0 || bytes == 0) {
        return true;
    }
    const u32 given = addr;
    if (free_guard_ != nullptr && free_guard_(free_guard_ctx_, given, bytes)) {
        LogLine().text("exec: kept ").dec(bytes).text(" bytes at ").hex(given)
            .text(", the planes of a live bitmap").send();
        return true;
    }
    // As with every allocation call, an address off the 8-byte blocks is
    // rounded down and the size up to cover what was asked for: AllocAbs
    // gives the location back as the program gave it.
    const u64 covered = (static_cast<u64>(bytes) + (addr & 7) + 7) & ~u64(7);
    const u32 size = static_cast<u32>(covered);
    addr &= ~7u;
    const u32 held_by = covered > 0xFFFFFFF8u ? region_count_ : region_holding(addr, size);
    if (held_by == region_count_) {
        LogLine().text("exec: FreeMem of a bad block at ").hex(given).text(", ").dec(bytes)
            .text(" bytes").send();
        return false;
    }
    Region& region = regions_[held_by];
    GuestMemory& mem = m_->mem;

    // The last free chunk below the block (prev) and the first at or above it.
    u32 link = region.header + MH_FIRST;
    u32 prev = 0;
    u32 prev_bytes = 0;
    u32 chunk = 0;
    u32 chunk_next = 0;
    u32 chunk_bytes = 0;
    u32 floor = region.lower;
    mem.read32(link, chunk);
    while (chunk != 0) {
        if (!read_chunk(mem, chunk, floor, region.upper, chunk_next, chunk_bytes)) {
            log_corrupt_memory_list();
            return false;
        }
        if (chunk >= addr) {
            break;
        }
        prev = chunk;
        prev_bytes = chunk_bytes;
        floor = chunk + chunk_bytes;
        link = chunk + MC_NEXT;
        chunk = chunk_next;
    }
    if ((prev != 0 && prev + prev_bytes > addr) || (chunk != 0 && addr + size > chunk)) {
        LogLine().text("exec: FreeMem of a free block at ").hex(addr).text(", ").dec(bytes)
            .text(" bytes").send();
        return false;
    }
    // Whatever frees a recorded block, or part of one, ends its record: a
    // program's end never frees it a second time.
    drop_program_blocks(addr, size);
    // A library freeing itself takes its vectors, and their patches, along.
    forget_vectors(addr, addr + size);
    forget_semaphores(addr, addr + size);
    u32 merged = size;
    u32 after = chunk;
    if (chunk != 0 && addr + size == chunk) {
        merged += chunk_bytes;
        after = chunk_next;
    }
    if (prev != 0 && prev + prev_bytes == addr) {
        mem.write32(prev + MC_BYTES, prev_bytes + merged);
        mem.write32(prev + MC_NEXT, after);
    } else {
        mem.write32(addr + MC_NEXT, after);
        mem.write32(addr + MC_BYTES, merged);
        mem.write32(link, addr);
    }
    region.free_bytes += size;
    mem.write32(region.header + MH_FREE, region.free_bytes);
    return true;
}

// body of: AddResource
void Exec::add_resource_body(u32 node) {
    if (m_ == nullptr || node == 0) {
        return;
    }
    Bus b(*m_);
    enqueue(b, base_ + ResourceList, node);
}

u32 Exec::make_native_node(const char* name, u16 version, u8 node_type, u32 list_offset,
                           const NativeVector* fns, u32 count, void* ctx, u32 pos_size, FunctionSlot* slots) {
    if (m_ == nullptr || name == nullptr || (count != 0 && fns == nullptr) || pos_size > 0xFFFF) {
        return 0;
    }
    const u32 pos = pos_size < LIB_SIZE ? LIB_SIZE : pos_size;
    if (library_count_ == kMaxLibraries) {
        LogLine().text("exec: native library table full, ").text(name).text(" not made").send();
        return 0;
    }
    if (count > kMaxVectors) {
        LogLine().text("exec: ").text(name).text(" has more than ").dec(kMaxVectors)
            .text(" vectors").send();
        return 0;
    }
    u32 name_bytes = 0;
    while (name[name_bytes] != '\0') {
        if (++name_bytes == kMaxName) {
            LogLine().text("exec: library name longer than ").dec(kMaxName - 1)
                .text(" bytes").send();
            return 0;
        }
    }
    ++name_bytes;
    const u32 vectors = count < 4 ? 4 : count;
    const u32 neg = (vectors * LIB_VECTSIZE + 3) & ~3u;
    const u32 block = alloc_mem(neg + pos + name_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    const u32 lib = block + neg;
    LibraryInfo& info = libraries_[library_count_];
    info = LibraryInfo{this, lib, name};
    m68k::Jit& jit = *m_->jit;
    Bus b(*m_);
    const u16 trap = jit.add_native(ExecOps::unimplemented, &info, name);
    if (trap == 0) {
        LogLine().text("exec: no native ids left for ").text(name).send();
        free_mem(block, neg + pos + name_bytes);
        return 0;
    }
    native::fill_with_native(b, lib, neg, trap);
    const u16 standard[] = {open_id_, close_id_, expunge_id_, reserved_id_};
    for (u32 n = 1; n <= vectors; ++n) {
        const NativeVector* v = n <= count ? &fns[n - 1] : nullptr;
        if (v != nullptr && v->fn != nullptr) {
            const u16 id = jit.add_native(v->fn, ctx, v->name != nullptr ? v->name : name);
            if (id == 0) {
                LogLine().text("exec: no native ids left for ").text(name).send();
                free_mem(block, neg + pos + name_bytes);
                return 0;
            }
            native::put_native_vector(b, lib, LIB_VECTSIZE * n, id);
        } else if (n <= 4) {
            native::put_native_vector(b, lib, LIB_VECTSIZE * n, standard[n - 1]);
        }
    }
    put_string(b, lib + pos, name);
    b.w32(lib + LN_NAME, lib + pos);
    b.w8(lib + LN_TYPE, node_type);
    b.w8(lib + LIB_FLAGS, LIBF_SUMUSED | LIBF_CHANGED);
    b.w16(lib + LIB_NEGSIZE, neg);
    b.w16(lib + LIB_POSSIZE, pos);
    b.w16(lib + LIB_VERSION, version);
    ExecOps::sum_library(b, lib);
    enqueue(b, base_ + list_offset, lib);
    jit.flush();
    if (!b.ok()) {
        return 0;
    }
    for (u32 i = 0; slots != nullptr && i < count; ++i) {
        const u32 vec = lib - LIB_VECTSIZE * (i + 1);
        slots[i] = FunctionSlot{vec, b.r32(vec), 0};
    }
    ++library_count_;
    return lib;
}

u32 Exec::make_native_library(const char* name, u16 version, const NativeVector* fns, u32 count,
                              void* ctx, u32 pos_size, FunctionSlot* slots) {
    return make_native_node(name, version, NT_LIBRARY, LibList, fns, count, ctx, pos_size, slots);
}

u32 Exec::make_native_device(const char* name, u16 version, const NativeVector* fns, u32 count,
                             void* ctx, u32 pos_size, FunctionSlot* slots) {
    return make_native_node(name, version, NT_DEVICE, DeviceList, fns, count, ctx, pos_size, slots);
}

u32 Exec::make_native_resource(const char* name, u16 version, const NativeVector* fns, u32 count,
                               void* ctx, u32 pos_size, FunctionSlot* slots) {
    return make_native_node(name, version, NT_RESOURCE, ResourceList, fns, count, ctx, pos_size,
                            slots);
}

bool Exec::add_library_provider(const LibraryProvider& provider) {
    if (provider.leaf == nullptr || provider.make == nullptr ||
        provider_count_ == kMaxLibraryProviders) {
        return false;
    }
    providers_[provider_count_++] = ProviderSlot{provider, false, 0, false};
    return true;
}

// body of: OpenLibrary
u32 Exec::open_library_body(const char* name, u16 version) {
    if (m_ == nullptr || name == nullptr || !fits_name(name)) {
        return 0;
    }
    Bus b(*m_);
    return ExecOps::open_named(*this, b, name, version);
}

// body of: CloseLibrary
void Exec::close_library_body(u32 base) {
    if (m_ == nullptr || base == 0) {
        return;
    }
    Bus b(*m_);
    u32 seglist = 0;
    (void)ExecOps::close_library_base(*this, b, base, seglist);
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

// body of: AvailMem
u32 Exec::avail_mem_body(u32 flags) const {
    u32 result = 0;
    for (u32 i = 0; i < region_count_; ++i) {
        const Region& region = regions_[i];
        if (!accepts(region, flags)) {
            continue;
        }
        if ((flags & MEMF_TOTAL) != 0) {
            result += region.upper - region.lower;
        } else if ((flags & MEMF_LARGEST) != 0) {
            const u32 largest = largest_free(region);
            result = largest > result ? largest : result;
        } else {
            result += region.free_bytes;
        }
    }
    return result;
}

// AllocVec keeps the size of the whole block, its 8-byte header included, in
// the longword just below the pointer it returns.
// body of: AllocVec
u32 Exec::alloc_vec_body(u32 bytes, u32 flags) {
    if (bytes == 0 || bytes > 0xFFFFFFFFu - 8) {
        return 0;
    }
    const u32 block = alloc_mem(bytes + 8, flags);
    if (block == 0 || !m_->mem.write32(block + 4, bytes + 8)) {
        return 0;
    }
    return block + 8;
}

// body of: FreeVec
void Exec::free_vec_body(u32 addr) {
    addr = native::guest_address(*m_, addr);
    if (addr == 0) {
        return;
    }
    u32 total = 0;
    if (addr < 8 || !m_->mem.read32(addr - 4, total) || total <= 8) {
        LogLine().text("exec: FreeMem of a bad block at ").hex(addr).send();
        return;
    }
    free_mem(addr - 8, total);
}

// A memory pool is a header made with the pool's requirements: those
// flags, the puddle size, the threshold size and the head of the chain of
// the blocks allocated from it. Every pooled block is an ordinary block with
// the links to the next and the previous one, its whole size, the 16 bytes of
// the header included, and the tag of its pool in front of the address it
// gives out. The tag and the links let FreePooled check what it is given and
// take it off the chain at once, and DeletePool free what is left.
u32 Exec::checked_pool(u32 pool) const {
    pool = native::guest_address(*m_, pool);
    if (pool == 0) {
        return 0;
    }
    if ((pool & 7) != 0 || !m_->mem.range_ok(pool, kPoolSize)) {
        LogLine().text("exec: bad pool at ").hex(pool).send();
        return 0;
    }
    return pool;
}

// body of: CreatePool
u32 Exec::create_pool_body(u32 flags, u32 puddle, u32 thresh) {
    if (thresh > puddle) {
        return 0;
    }
    // The header asks for no memory type: the pool's flags are for its blocks.
    const u32 pool = alloc_mem(kPoolSize, MEMF_ANY);
    GuestMemory& mem = m_->mem;
    if (pool == 0 || !mem.write32(pool + kPoolFlags, flags) ||
        !mem.write32(pool + kPoolPuddle, puddle) || !mem.write32(pool + kPoolThresh, thresh) ||
        !mem.write32(pool + kPoolHead, 0)) {
        return 0;
    }
    return pool;
}

// body of: DeletePool
void Exec::delete_pool_body(u32 pool) {
    pool = checked_pool(pool);
    if (pool == 0) {
        return;
    }
    GuestMemory& mem = m_->mem;
    u32 block = 0;
    mem.read32(pool + kPoolHead, block);
    for (u32 count = 0; block != 0 && count < kMaxPooledBlocks; ++count) {
        u32 next = 0;
        u32 total = 0;
        u32 tag = 0;
        if (!mem.range_ok(block, kPooledHeader) || !mem.read32(block + kPooledNext, next) ||
            !mem.read32(block + kPooledTotal, total) || !mem.read32(block + kPooledTag, tag) ||
            tag != (pool ^ kPooledTagMask) || total <= kPooledHeader) {
            LogLine().text("exec: FreeMem of a bad block at ").hex(block).send();
            break;
        }
        // The tag goes first: a chain that comes back here meets a bad block.
        mem.write32(block + kPooledTag, 0);
        // A refused block has been logged: the walk ends with it.
        if (!free_mem(block, total)) {
            break;
        }
        block = next;
    }
    free_mem(pool, kPoolSize);
}

// body of: AllocPooled
u32 Exec::alloc_pooled_body(u32 pool, u32 bytes) {
    if (bytes == 0 || bytes > 0xFFFFFFFFu - 8 - kPooledHeader) {
        return 0;
    }
    pool = checked_pool(pool);
    GuestMemory& mem = m_->mem;
    u32 flags = 0;
    u32 head = 0;
    if (pool == 0 || !mem.read32(pool + kPoolFlags, flags) ||
        !mem.read32(pool + kPoolHead, head)) {
        return 0;
    }
    const u32 block = alloc_mem(bytes + kPooledHeader, flags);
    if (block == 0 || !mem.write32(block + kPooledNext, head) ||
        !mem.write32(block + kPooledTotal, bytes + kPooledHeader) ||
        !mem.write32(block + kPooledPrev, 0) ||
        !mem.write32(block + kPooledTag, pool ^ kPooledTagMask) ||
        (head != 0 && !mem.write32(head + kPooledPrev, block)) ||
        !mem.write32(pool + kPoolHead, block)) {
        return 0;
    }
    return block + kPooledHeader;
}

// body of: FreePooled
void Exec::free_pooled_body(u32 pool, u32 memory) {
    memory = native::guest_address(*m_, memory);
    if (memory == 0) {
        return;
    }
    pool = checked_pool(pool);
    if (pool == 0) {
        return;
    }
    if (!unlink_pooled(pool, memory - kPooledHeader, memory)) {
        LogLine().text("exec: FreeMem of a bad block at ").hex(memory).send();
    }
}

// Takes the block of memory off the chain of pool and frees it, when its tag
// names the pool and the chain's links agree with where it lies.
bool Exec::unlink_pooled(u32 pool, u32 block, u32 memory) {
    GuestMemory& mem = m_->mem;
    u32 next = 0;
    u32 total = 0;
    u32 prev = 0;
    u32 tag = 0;
    if ((memory & 7) != 0 || memory < kPooledHeader || !mem.range_ok(block, kPooledHeader) ||
        !mem.read32(block + kPooledNext, next) || !mem.read32(block + kPooledTotal, total) ||
        !mem.read32(block + kPooledPrev, prev) || !mem.read32(block + kPooledTag, tag) ||
        tag != (pool ^ kPooledTagMask) || total <= kPooledHeader ||
        region_holding(block, total) == region_count_) {
        return false;
    }
    // What the neighbours say must be what the block says.
    u32 behind = 0;
    u32 ahead = 0;
    const u32 prev_link = prev != 0 ? prev + kPooledNext : pool + kPoolHead;
    if (!mem.read32(prev_link, behind) || behind != block ||
        (next != 0 && (!mem.read32(next + kPooledPrev, ahead) || ahead != block))) {
        return false;
    }
    if (!mem.write32(prev_link, next) || (next != 0 && !mem.write32(next + kPooledPrev, prev))) {
        return false;
    }
    mem.write32(block + kPooledTag, 0);
    free_mem(block, total);
    return true;
}

// AllocAbs: the free chunk of a region that holds the whole block, cut
// into what lies below the block and what lies above it. A block that is
// not in one region, as one across the hardware's addresses, is not free
// memory. What is given back is the location as the program gave it.
// body of: AllocAbs
u32 Exec::alloc_abs_body(u32 bytes, u32 location) {
    u32 start = 0;
    u32 size = 0;
    if (m_ == nullptr || !abs_extent(*m_, location, bytes, start, size)) {
        return 0;
    }
    const u32 held_by = region_holding(start, size);
    if (held_by == region_count_) {
        return 0;
    }
    Region& region = regions_[held_by];
    GuestMemory& mem = m_->mem;
    const u32 end = start + size;
    u32 link = region.header + MH_FIRST;
    u32 chunk = 0;
    u32 floor = region.lower;
    mem.read32(link, chunk);
    while (chunk != 0 && chunk <= start) {
        u32 next = 0;
        u32 avail = 0;
        if (!read_chunk(mem, chunk, floor, region.upper, next, avail)) {
            log_corrupt_memory_list();
            return 0;
        }
        if (end <= chunk + avail) {
            u32 after = next;
            if (chunk + avail > end) {
                mem.write32(end + MC_NEXT, next);
                mem.write32(end + MC_BYTES, chunk + avail - end);
                after = end;
            }
            if (start > chunk) {
                mem.write32(chunk + MC_BYTES, start - chunk);
                mem.write32(chunk + MC_NEXT, after);
            } else {
                mem.write32(link, after);
            }
            take_from_count(region, size);
            return location;
        }
        floor = chunk + avail;
        link = chunk + MC_NEXT;
        chunk = next;
    }
    return 0;
}

// The MemHeader at addr as a guest address, 0 when it cannot be one.
u32 Exec::checked_header(u32 header) const {
    header = native::guest_address(*m_, header);
    if (header == 0) {
        return 0;
    }
    if ((header & 1) != 0 || !m_->mem.range_ok(header, MH_SIZE)) {
        LogLine().text("exec: bad memory header at ").hex(header).send();
        return 0;
    }
    return header;
}

// Allocate: the first free chunk of the header's list that is big enough,
// from its start. The header may be any in guest memory, a pool of the
// program's own; one of exec's regions keeps its count too.
// body of: Allocate allocate_in
u32 Exec::allocate_body(u32 header, u32 bytes) {
    header = m_ != nullptr ? checked_header(header) : 0;
    if (header == 0 || bytes == 0 || bytes > 0xFFFFFFF8u) {
        return 0;
    }
    const u32 size = round8(bytes);
    for (u32 i = 0; i < region_count_; ++i) {
        if (regions_[i].header == header) {
            return alloc_from(regions_[i], size);
        }
    }
    GuestMemory& mem = m_->mem;
    u32 link = header + MH_FIRST;
    u32 chunk = 0;
    u32 floor = MC_SIZE;
    mem.read32(link, chunk);
    while (chunk != 0) {
        u32 next = 0;
        u32 avail = 0;
        if (!read_chunk(mem, chunk, floor, mem.ram_size, next, avail)) {
            log_corrupt_memory_list();
            return 0;
        }
        if (avail >= size) {
            u32 after = next;
            if (avail > size) {
                after = chunk + size;
                mem.write32(after + MC_NEXT, next);
                mem.write32(after + MC_BYTES, avail - size);
            }
            mem.write32(link, after);
            u32 left = 0;
            mem.read32(header + MH_FREE, left);
            mem.write32(header + MH_FREE, left >= size ? left - size : 0);
            return chunk;
        }
        floor = chunk + avail;
        link = chunk + MC_NEXT;
        chunk = next;
    }
    return 0;
}

// Deallocate: the block, from its start rounded down to a block to its end
// rounded up, goes back into the header's list in address order, and joins
// the chunks it touches. A chunk anywhere in guest memory is welcome, in or
// out of the limits the header gives. A region of exec's own takes it as
// FreeMem does.
// body of: Deallocate deallocate_in
void Exec::deallocate_body(u32 header, u32 memory, u32 bytes) {
    header = m_ != nullptr ? checked_header(header) : 0;
    memory = m_ != nullptr ? native::guest_address(*m_, memory) : 0;
    const u64 total = static_cast<u64>(bytes) + (memory & 7);
    if (header == 0 || bytes == 0 || memory == 0 || total > 0xFFFFFFF8u) {
        return;
    }
    const u32 addr = memory & ~7u;
    const u32 size = round8(static_cast<u32>(total));
    for (u32 i = 0; i < region_count_; ++i) {
        if (regions_[i].header == header) {
            free(addr, size);
            return;
        }
    }
    GuestMemory& mem = m_->mem;
    if (!mem.range_ok(addr, size)) {
        LogLine().text("exec: Deallocate of a bad block at ").hex(addr).send();
        return;
    }
    // The last free chunk below the block (prev) and the first at or above it.
    u32 link = header + MH_FIRST;
    u32 prev = 0;
    u32 prev_bytes = 0;
    u32 chunk = 0;
    u32 chunk_next = 0;
    u32 chunk_bytes = 0;
    u32 floor = MC_SIZE;
    mem.read32(link, chunk);
    while (chunk != 0) {
        if (!read_chunk(mem, chunk, floor, mem.ram_size, chunk_next, chunk_bytes)) {
            log_corrupt_memory_list();
            return;
        }
        if (chunk >= addr) {
            break;
        }
        prev = chunk;
        prev_bytes = chunk_bytes;
        floor = chunk + chunk_bytes;
        link = chunk + MC_NEXT;
        chunk = chunk_next;
    }
    if ((prev != 0 && prev + prev_bytes > addr) || (chunk != 0 && addr + size > chunk)) {
        LogLine().text("exec: Deallocate of a free block at ").hex(addr).send();
        return;
    }
    u32 merged = size;
    u32 after = chunk;
    if (chunk != 0 && addr + size == chunk) {
        merged += chunk_bytes;
        after = chunk_next;
    }
    if (prev != 0 && prev + prev_bytes == addr) {
        mem.write32(prev + MC_BYTES, prev_bytes + merged);
        mem.write32(prev + MC_NEXT, after);
    } else {
        mem.write32(addr + MC_NEXT, after);
        mem.write32(addr + MC_BYTES, merged);
        mem.write32(link, addr);
    }
    u32 left = 0;
    mem.read32(header + MH_FREE, left);
    mem.write32(header + MH_FREE, left + size);
}

// AllocTrap: a trap of the running task's own pool, tc_TrapAlloc. A task
// whose pool is empty has the trap the system keeps, trap 15, and no other.
// Traps 0 to 15 are the TRAP instructions; -1 asks for
// the lowest that is free. Where there is none the answer is -1.
// body of: AllocTrap alloc_trap
u32 Exec::alloc_trap_body(u32 number) {
    if (m_ == nullptr || task_ == 0) {
        return 0xFFFFFFFFu;
    }
    Bus b(*m_);
    u32 pool = b.r16(task_ + TC_TRAPALLOC);
    pool = pool != 0 ? pool : SYS_TRAPALLOC;
    u32 chosen = number;
    if (number == 0xFFFFFFFFu) {
        chosen = 0;
        while (chosen < 16 && (pool & (1u << chosen)) != 0) {
            ++chosen;
        }
    }
    if (chosen >= 16 || (pool & (1u << chosen)) != 0 || !b.ok()) {
        return 0xFFFFFFFFu;
    }
    b.w16(task_ + TC_TRAPALLOC, static_cast<u16>(pool | (1u << chosen)));
    return b.ok() ? chosen : 0xFFFFFFFFu;
}

// FreeTrap: the trap goes back to the running task's pool. A trap that was
// not allocated, the system's, and a number that is no trap change nothing.
// body of: FreeTrap free_trap
void Exec::free_trap_body(u32 number) {
    if (m_ == nullptr || task_ == 0 || number >= 16) {
        return;
    }
    Bus b(*m_);
    const u32 pool = b.r16(task_ + TC_TRAPALLOC);
    const u32 freed = (pool & ~(1u << number)) | SYS_TRAPALLOC;
    if (b.ok() && pool != 0 && freed != pool) {
        b.w16(task_ + TC_TRAPALLOC, static_cast<u16>(freed));
    }
}

// AllocEntry: the memory each MemEntry asks for, in a MemList of this call's
// own. A failed allocation frees what it got and answers the requirements it
// failed on, with bit 31 set.
// body of: AllocEntry
u32 Exec::alloc_entry_body(u32 list) {
    Bus b(*m_);
    if (list == 0) {
        return 0;
    }
    const u32 count = b.r16(list + ML_NUMENTRIES);
    if (!b.ok()) {
        return 0;
    }
    const u32 list_bytes = ML_ME + count * ME_SIZE;
    const u32 table = alloc_mem(list_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 failed = count != 0 ? b.r32(list + ML_ME) : 0;
    u32 made = 0;
    for (; table != 0 && made < count; ++made) {
        const u32 at = list + ML_ME + made * ME_SIZE;
        const u32 reqs = b.r32(at);
        const u32 length = b.r32(at + ME_LENGTH);
        if (!b.ok()) {
            break;
        }
        const u32 block = alloc_mem(length, reqs);
        if (block == 0) {
            failed = reqs;
            break;
        }
        b.w32(table + ML_ME + made * ME_SIZE, block);
        b.w32(table + ML_ME + made * ME_SIZE + ME_LENGTH, length);
    }
    if (table == 0 || !b.ok() || made < count) {
        for (u32 i = 0; i < made; ++i) {
            const u32 at = table + ML_ME + i * ME_SIZE;
            free_mem(b.r32(at), b.r32(at + ME_LENGTH));
        }
        if (table != 0) {
            free_mem(table, list_bytes);
        }
        return failed | 0x80000000u;
    }
    b.w16(table + ML_NUMENTRIES, count);
    b.w8(table + LN_TYPE, NT_MEMORY);
    return table;
}

// FreeEntry: every entry of an AllocEntry list, then the MemList itself.
// body of: FreeEntry
void Exec::free_entry_body(u32 list) {
    if (list == 0) {
        return;
    }
    Bus b(*m_);
    const u32 count = b.r16(list + ML_NUMENTRIES);
    if (!b.ok()) {
        return;
    }
    for (u32 i = 0; i < count; ++i) {
        const u32 at = list + ML_ME + i * ME_SIZE;
        free_mem(b.r32(at), b.r32(at + ME_LENGTH));
    }
    free_mem(list, ML_ME + count * ME_SIZE);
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

// body of: AddTask add_task_lvo spawn
u32 Exec::spawn_body(u32 task, u32 init_pc, u32 final_pc, bool detached) {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    if (task == 0) {
        fault_null(b);
        return 0;
    }
    if (sched_.find(task) >= 0) {
        LogLine().text("exec: AddTask of already scheduled task at ").hex(task).send();
        return 0;
    }
    const i8 pri = static_cast<i8>(b.r8(task + LN_PRI));
    const u32 sp_reg = b.r32(task + TC_SPREG);
    const u32 existing_alloc = b.r32(task + TC_SIGALLOC);
    if (!b.ok()) {
        return 0;
    }
    if (!reserve_slot()) {
        LogLine().text("exec: no memory for another task (").dec(sched_.active_count())
            .text(" live)").send();
        return 0;
    }
    const u32 child_sp = sp_reg - 4;
    b.w32(child_sp, final_pc != 0 ? final_pc : task_exit_stub_);
    if (!b.ok()) {
        return 0;
    }
    const i32 id = sched_.add(task, pri);
    if (id < 0) {
        return 0;
    }
    if (task_host_.create != nullptr &&
        !task_host_.create(task_host_.ctx, static_cast<u32>(id))) {
        sched_.remove(id);
        sched_.release(id);
        char name[kMaxName];
        read_task_name(*m_, task, name);
        LogLine().text("exec: no stack for ").text(name).send();
        return 0;
    }
    if (b.r8(task + LN_TYPE) == 0) {
        b.w8(task + LN_TYPE, NT_TASK);
    }
    b.w8(task + TC_STATE, TS_READY);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    if (existing_alloc == 0) {
        b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    }
    if (b.r32(task + TC_TRAPCODE) == 0) {
        b.w32(task + TC_TRAPCODE, trap_stub_);
    }
    b.w32(task + TC_SIGWAIT, 0);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SPREG, child_sp);
    enqueue(b, base_ + TaskReady, task);
    if (!b.ok()) {
        sched_.remove(id);
        reap_removed();
        return 0;
    }
    end_sleep(static_cast<u32>(id));
    TaskContext& tc = tasks_[id];
    tc = TaskContext{};
    tc.cpu.pc = init_pc;
    tc.cpu.a[7] = child_sp;
    tc.run_state = m68k::Jit::RunState{~0ull, 0};
    tc.call_depth = 0;
    tc.sched_busy = 0;
    tc.switch_hold = 0;
    tc.internal_calls = 0;
    tc.task_addr = task;
    tc.parent = task_;
    tc.budget = ~0ull;
    tc.td_nest = 0xFF;
    tc.id_nest = 0xFF;
    tc.detached = detached;
    // A task a program starts is part of it, unless a library being loaded
    // starts it for itself.
    const i32 creator = sched_.current();
    if (creator >= 0 && creator != id && load_depth_ == 0) {
        tc.program = tasks_[creator].program;
    }
    // A detached task starts with the caller's D0 and A0, which carry a
    // command's argument line.
    if (detached) {
        tc.cpu.d[0] = m_->cpu.d[0];
        tc.cpu.a[0] = m_->cpu.a[0];
    }
    if (sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
    return task;
}

u32 Exec::spawn_native(u32 task, void (*body)(void* arg), void* arg, i8 pri, bool detached) {
    if (m_ == nullptr || body == nullptr || leave_if_removed()) {
        return 0;
    }
    Bus b(*m_);
    if (task == 0) {
        fault_null(b);
        return 0;
    }
    if (sched_.find(task) >= 0) {
        LogLine().text("exec: AddTask of already scheduled task at ").hex(task).send();
        return 0;
    }
    const u32 sp_reg = b.r32(task + TC_SPREG);
    const u32 existing_alloc = b.r32(task + TC_SIGALLOC);
    if (!b.ok()) {
        return 0;
    }
    if (!reserve_slot()) {
        LogLine().text("exec: no memory for another task (").dec(sched_.active_count())
            .text(" live)").send();
        return 0;
    }
    const u32 child_sp = sp_reg - 4;
    b.w32(child_sp, task_exit_stub_);
    if (!b.ok()) {
        return 0;
    }
    const i32 id = sched_.add(task, pri);
    if (id < 0) {
        return 0;
    }
    if (task_host_.create != nullptr &&
        !task_host_.create(task_host_.ctx, static_cast<u32>(id))) {
        sched_.remove(id);
        sched_.release(id);
        char name[kMaxName];
        read_task_name(*m_, task, name);
        LogLine().text("exec: no stack for ").text(name).send();
        return 0;
    }
    if (b.r8(task + LN_TYPE) == 0) {
        b.w8(task + LN_TYPE, NT_TASK);
    }
    b.w8(task + LN_PRI, static_cast<u8>(pri));
    b.w8(task + TC_STATE, TS_READY);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    if (existing_alloc == 0) {
        b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    }
    if (b.r32(task + TC_TRAPCODE) == 0) {
        b.w32(task + TC_TRAPCODE, trap_stub_);
    }
    b.w32(task + TC_SIGWAIT, 0);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SPREG, child_sp);
    enqueue(b, base_ + TaskReady, task);
    if (!b.ok()) {
        sched_.remove(id);
        reap_removed();
        return 0;
    }
    end_sleep(static_cast<u32>(id));
    TaskContext& tc = tasks_[id];
    tc = TaskContext{};
    tc.cpu.a[7] = child_sp;
    tc.run_state = m68k::Jit::RunState{~0ull, 0};
    tc.task_addr = task;
    tc.parent = task_;
    tc.budget = ~0ull;
    tc.detached = detached;
    tc.native_body = body;
    tc.native_arg = arg;
    tc.native_task = true;
    if (sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
    return task;
}

bool Exec::reserve_slot() {
    const i32 id = sched_.next_free();
    if (id < 0) {
        return false;
    }
    const u32 slot = static_cast<u32>(id);
    // The scheduler last: its slots are gone over and each one's record
    // read, so it has no slot before the record is there.
    return tasks_.reserve(slot) &&
           (task_host_.reserve == nullptr || task_host_.reserve(task_host_.ctx, slot)) &&
           sched_.reserve(slot);
}

void Exec::set_task_end_hook(void (*hook)(void* ctx, u32 task, bool self), void* ctx) {
    TaskEndHook* free_slot = nullptr;
    for (TaskEndHook& h : task_end_hooks_) {
        if (h.hook != nullptr && h.ctx == ctx) {
            h = hook != nullptr ? TaskEndHook{hook, ctx} : TaskEndHook{};
            return;
        }
        if (h.hook == nullptr && free_slot == nullptr) {
            free_slot = &h;
        }
    }
    if (hook == nullptr) {
        return;
    }
    if (free_slot == nullptr) {
        LogLine().text("exec: task end hooks full").send();
        return;
    }
    *free_slot = TaskEndHook{hook, ctx};
}

void Exec::task_ended(u32 task, bool self) {
    const NoWait ending(*this);
    if (release_wake_task_ == native::guest_address(*m_, task)) {
        release_wake_task_ = 0;
    }
    for (const TaskEndHook& h : task_end_hooks_) {
        if (h.hook != nullptr) {
            h.hook(h.ctx, task, self);
        }
    }
}

bool Exec::add_timer_hook(const TimerHook& hook) {
    for (TimerHook& h : timer_hooks_) {
        if (h.expire == nullptr || h.ctx == hook.ctx) {
            h = hook;
            return true;
        }
    }
    return false;
}

bool Exec::add_timer_drop_hook(void (*hook)(void* ctx, u32 task), void* ctx) {
    for (DropHook& h : timer_drop_hooks_) {
        if (h.fn == nullptr || (h.fn == hook && h.ctx == ctx)) {
            h = DropHook{hook, ctx};
            return true;
        }
    }
    return false;
}

void Exec::drop_timer_requests_of(u32 task) {
    const NoWait ending(*this);
    for (const DropHook& h : timer_drop_hooks_) {
        if (h.fn != nullptr) {
            h.fn(h.ctx, task);
        }
    }
}

void Exec::set_this_task(u32 task_addr) {
    // With several processors the boot task may be another's: then only its
    // record changes, and what this processor's task is loaded with stays.
    if (multi_ && sched_.current() != 0) {
        const bool listed = shown(0);
        hide_task(0);
        tasks_[0].task_addr = task_addr;
        sched_.set_task_addr(0, task_addr);
        if (listed) {
            show_task(0);
        }
        return;
    }
    task_ = task_addr;
    if (m_ != nullptr) {
        m_->mem.write32(base_ + ThisTask, task_addr);
        tasks_[0].task_addr = task_addr;
        sched_.set_task_addr(0, task_addr);
        if (task_addr != 0) {
            Bus b(*m_);
            b.w8(task_addr + TC_STATE, TS_RUN);
            b.w8(task_addr + TC_TDNESTCNT, b.r8(base_ + TDNestCnt));
            b.w8(task_addr + TC_IDNESTCNT, b.r8(base_ + IDNestCnt));
        }
    }
}

void Exec::set_machine_owner(u32 task_addr) {
    machine_owner_ = task_addr;
}

bool Exec::task_info(u32 slot, TaskInfo& out) const {
    const Scheduler::Slot& s = sched_.slot(slot);
    const TaskContext* const tc = tasks_.get(slot);
    if (m_ == nullptr || tc == nullptr ||
        (s.state != TaskState::Ready && s.state != TaskState::Running &&
         s.state != TaskState::Waiting)) {
        return false;
    }
    out = TaskInfo{};
    out.task_addr = s.task_addr;
    out.state = s.state;
    out.priority = s.priority;
    out.suspended = s.suspended;
    // A task that waits where its processor halts is no longer run by it.
    out.core = s.state == TaskState::Running ? s.core : static_cast<i8>(-1);
    out.last_core = s.last_core;

    // The monitor reads from the interrupt: a fault must not reach the CPU
    // of the code it interrupted, so it lands in a copy.
    m68k::Machine probe = *m_;
    u32 td = 0xFF;
    u32 id = 0xFF;
    if (s.state == TaskState::Running && (!multi_ || static_cast<i32>(slot) == sched_.current())) {
        probe.mem.read8(base_ + TDNestCnt, td);
        probe.mem.read8(base_ + IDNestCnt, id);
    } else {
        td = tc->td_nest;
        id = tc->id_nest;
    }
    out.forbid = td != 0xFF;
    out.disable = id != 0xFF;

    native::Bus b(probe);
    const u32 name = s.task_addr != 0 ? b.r32(s.task_addr + LN_NAME) : 0;
    if (name != 0 && !b.string(name, out.name, sizeof out.name - 1) && !b.ok()) {
        out.name[0] = '\0';
    }
    return true;
}

bool Exec::task_context(u32 slot, m68k::CpuState& cpu, const char*& native) const {
    TaskInfo info;
    if (!task_info(slot, info)) {
        return false;
    }
    // Only the task of this processor is in the machine.
    const bool running = info.state == TaskState::Running &&
                         (!multi_ || static_cast<i32>(slot) == sched_.current());
    cpu = running ? m_->cpu : tasks_[slot].cpu;
    native = running ? m_->jit->current_native() : tasks_[slot].run_state.native;
    return true;
}

// body of: CreateMsgPort create_msg_port_lvo create_port
u32 Exec::create_port_body() {
    if (m_ == nullptr) {
        return 0;
    }
    const u32 port = alloc_mem(MP_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    if (port == 0) {
        return 0;
    }
    Bus b(*m_);
    const u32 sig = alloc_signal(0xFFFFFFFF);
    if (sig >= 32 || !b.ok()) {
        free_mem(port, MP_SIZE);
        return 0;
    }
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + mp_Flags, PA_SIGNAL);
    b.w8(port + mp_SigBit, sig);
    b.w32(port + mp_SigTask, task_);
    new_list(b, port + mp_MsgList, NT_MESSAGE);
    if (!b.ok()) {
        free_signal(sig);
        free_mem(port, MP_SIZE);
        return 0;
    }
    port_signals_ |= 1u << sig;
    return port;
}

// body of: DeleteMsgPort delete_msg_port_lvo delete_port
void Exec::delete_port_body(u32 port) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0) {
        return;
    }
    Bus b(*m_);
    const u32 sig = b.r8(port + mp_SigBit);
    if (!b.ok()) {
        return;
    }
    if (sig < 32) {
        port_signals_ &= ~(1u << sig);
    }
    // The bit belongs to the task the port signals, which need not be the
    // one deleting it: IPrefs closes the windows the Workbench opened. A
    // task that has ended keeps nothing to free.
    const u32 owner = b.r32(port + mp_SigTask);
    if (owner == task_) {
        free_signal(sig);
    } else if (sig < 32 && ExecOps::known_task(*this, owner)) {
        ExecOps::store_sig_alloc_of(*this, b, owner,
                                    ExecOps::sig_alloc_of(*this, b, owner) & ~(1u << sig));
    }
    free_mem(port, MP_SIZE);
}

// body of: PutMsg post_message
bool Exec::post_message_body(u32 port, u32 message) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0 ||
        native::guest_address(*m_, message) == 0) {
        return false;
    }
    Bus b(*m_);
    return ExecOps::queue_message(*this, b, port, message, NT_MESSAGE);
}

// body of: GetMsg get_message
u32 Exec::get_message_body(u32 port) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0) {
        return 0;
    }
    Bus b(*m_);
    return ExecOps::get_msg(b, port);
}

// body of: ReplyMsg reply_message
bool Exec::reply_message_body(u32 message) {
    if (m_ == nullptr) {
        return false;
    }
    Bus b(*m_);
    return ExecOps::reply_msg(*this, b, message);
}

// body of: ReplyMsg reply_timer_message
bool Exec::reply_timer_message_body(u32 message) {
    if (m_ == nullptr) {
        return false;
    }
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    m_->cpu.exit = ExitReason::None;
    Bus b(*m_);
    const u32 port = b.r32(message + mn_ReplyPort);
    bool replyable = port == 0;
    if (b.ok() && port != 0) {
        replyable = ExecOps::known_task(*this, b.r32(port + mp_SigTask));
    }
    const bool replied = b.ok() && replyable && ExecOps::reply_msg(*this, b, message);
    if (!b.ok()) {
        LogLine().text("exec: timer reply faulted at ").hex(m_->cpu.fault_addr).send();
    }
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
    return replied;
}

u32 Exec::server_chain(u32 num, bool make) {
    u32 index = 0;
    while (index < sizeof kServerInterrupts / sizeof kServerInterrupts[0] &&
           kServerInterrupts[index] != num) {
        ++index;
    }
    if (index == sizeof kServerInterrupts / sizeof kServerInterrupts[0] || m_ == nullptr ||
        base_ == 0) {
        return 0;
    }
    Bus b(*m_);
    if (server_lists_ == 0) {
        if (!make) {
            return 0;
        }
        constexpr u32 count = sizeof kServerInterrupts / sizeof kServerInterrupts[0];
        server_lists_ = alloc_mem(count * LH_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
        if (server_lists_ == 0) {
            return 0;
        }
        // Each chain's list is the iv_Data of its IntVects entry.
        for (u32 i = 0; i < count; ++i) {
            const u32 list = server_lists_ + i * LH_SIZE;
            new_list(b, list, NT_INTERRUPT);
            b.w32(base_ + IntVects + kServerInterrupts[i] * IV_SIZE, list);
        }
    }
    return server_lists_ + index * LH_SIZE;
}

void Exec::wake_vertb() {
    if (vertb_task_ != 0) {
        signal_task(vertb_task_, 1u << kVertbWake);
        return;
    }
    const u32 task = alloc_mem(kVertbTaskBytes, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 stack = alloc_mem(kVertbStackBytes, MEMF_PUBLIC | MEMF_CLEAR);
    Bus b(*m_);
    if (task != 0 && stack != 0) {
        for (u32 i = 0; i < sizeof kVertbName; ++i) {
            b.w8(task + kVertbNameAt + i, static_cast<u8>(kVertbName[i]));
        }
        b.w8(task + LN_TYPE, NT_TASK);
        b.w8(task + LN_PRI, static_cast<u8>(kVertbPriority));
        b.w32(task + LN_NAME, task + kVertbNameAt);
        b.w32(task + TC_SIGALLOC, 0x0000FFFF | (1u << kVertbWake));
        b.w32(task + TC_SPLOWER, stack);
        b.w32(task + TC_SPUPPER, stack + kVertbStackBytes);
        b.w32(task + TC_SPREG, stack + kVertbStackBytes);
        vertb_stack_top_ = stack + kVertbStackBytes;
        if (b.ok() && spawn_native(task, vertb_body, this, kVertbPriority, true) != 0) {
            vertb_task_ = task;
            return;
        }
    }
    LogLine().text("exec: cannot start the vertical blank task").send();
    if (task != 0) {
        free_mem(task, kVertbTaskBytes);
    }
    if (stack != 0) {
        free_mem(stack, kVertbStackBytes);
    }
}

// Waits for a server while the chain is empty, and otherwise for the start
// of each frame of the standard the machine runs at. Woken meanwhile, it
// runs the software interrupts that no other place has run yet.
void Exec::vertb_body(void* arg) {
    Exec& e = *static_cast<Exec*>(arg);
    for (;;) {
        e.run_softints();
        e.m_->cpu.exit = ExitReason::None;
        Bus b(*e.m_);
        const u32 list = e.server_chain(kIntVertb, false);
        if (list == 0 || b.r32(b.r32(list + LH_HEAD) + LN_SUCC) == 0) {
            e.wait_for(1u << kVertbWake, ~u64(0));
        } else {
            const u64 now = e.now_us();
            const u64 next = g_video_timing.next_frame_us(now);
            if (next > now) {
                (void)e.wait_for(1u << kVertbWake, next - now);
            }
            e.m_->cpu.exit = ExitReason::None;
            // Woken early, the frame is not due yet and is not claimed; at
            // or after it, a wake on the way does not keep the servers out.
            if (e.claim_vertb_frame()) {
                e.call_vertb_servers();
            }
        }
        e.m_->cpu.exit = ExitReason::None;
    }
}

bool Exec::claim_vertb_frame() {
    const u64 frame = g_video_timing.at(now_us()).frames;
    u64 served = __atomic_load_n(&vertb_frame_, __ATOMIC_RELAXED);
    while (frame > served) {
        if (__atomic_compare_exchange_n(&vertb_frame_, &served, frame, false, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
            return true;
        }
    }
    return false;
}

void Exec::call_vertb_servers(bool others_out) {
    const u32 list = server_chain(kIntVertb, false);
    if (list == 0 || m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    // No other task runs while the chain does, as with interrupts off.
    const u32 id = b.r8(base_ + IDNestCnt);
    const u32 td = b.r8(base_ + TDNestCnt);
    if (!others_out) {
        b.w8(base_ + IDNestCnt, id + 1);
        update_owner();
    }
    const bool servers_outside = servers_running_;
    servers_running_ = true;
    u32 node = b.r32(list + LH_HEAD);
    for (u32 count = 0; b.ok() && count < kMaxServers; ++count) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            break;
        }
        const u32 code = b.r32(node + kIsCode);
        const u32 data = b.r32(node + kIsData);
        if (b.ok() && code != 0 && enter_nested_run()) {
            const m68k::CpuState saved = m_->cpu;
            m_->cpu.exit = ExitReason::None;
            m_->cpu.a[0] = kCustomChips;
            m_->cpu.a[1] = data;
            m_->cpu.a[5] = code;
            m_->cpu.a[6] = base_;
            m_->cpu.a[7] = vertb_stack_top_ != 0 ? vertb_stack_top_ : saved.a[7];
            ExitReason why = ExitReason::None;
            {
                const GuestRun guest(*this);
                why = m_->jit->call_guest(code, kServerBlocks);
            }
            leave_nested_run();
            m_->cpu = saved;
            if (why != ExitReason::Returned) {
                LogLine().text("exec: took the vertical blank server at ").hex(node)
                    .text(" off its chain: ").text(m68k::exit_reason_name(why)).send();
                remove(b, node);
            }
        }
        node = succ;
    }
    // Forbid and Disable do not outlast the chain.
    b.w8(base_ + IDNestCnt, id);
    b.w8(base_ + TDNestCnt, td);
    if (!others_out) {
        update_owner();
    }
    servers_running_ = servers_outside;
    run_softints();
}

// A node of a list that is not in memory, or that leads out of it, would
// otherwise keep the dispatch from ever ending; the list starts over empty.
bool Exec::queue_softint(Bus& b, u32 node) {
    const u32 type = b.r8(node + LN_TYPE);
    if (!b.ok() || type == NT_SOFTINT) {
        return b.ok();
    }
    const i32 pri = std::clamp(static_cast<i32>(static_cast<i8>(b.r8(node + LN_PRI))), -32, 32);
    const u32 queue = static_cast<u32>((pri + 32) / 16);
    b.w8(node + LN_TYPE, NT_SOFTINT);
    add_tail(b, base_ + SoftInts + queue * SH_SIZE, node);
    if (!b.ok()) {
        return false;
    }
    softint_pending_ = true;
    return true;
}

void Exec::wake_softint_host() {
    // From a native's own code the preempt hook comes right after it returns,
    // unless the caller has interrupts off and may Wait before an Enable.
    if (!softint_pending_ || softint_running_ || servers_running_ ||
        (at_open_native() && sched_busy_ == 0 && nest_count(IDNestCnt) < 0)) {
        return;
    }
    wake_vertb();
}

bool Exec::at_open_native() const {
    if (m_ == nullptr || m_->jit == nullptr) {
        return false;
    }
    const m68k::Jit::RunState state = m_->jit->save_run_state();
    return state.run_depth > 0 && state.open && state.in_block_native;
}

// Runs the software interrupts that wait, highest priority first and in the
// order they came within one. A handler runs as an interrupt at level 1
// does, in supervisor mode with interrupts off for the rest, so a Cause it
// makes, of itself too, waits for this loop rather than nesting. Nothing
// runs while the processor is at level 1 or above, has interrupts off, or
// serves the vertical blank; the next place that allows it runs them. One
// call runs a bounded number, so a handler that causes itself again and
// again leaves the tasks to run in between.
void Exec::run_softints() {
    constexpr u32 kMaxPerRun = 64;
    if (m_ == nullptr || base_ == 0 || !softint_pending_ || softint_running_ ||
        servers_running_ || (m_->cpu.sr & 0x0700) != 0 || nest_count(IDNestCnt) >= 0) {
        return;
    }
    // A fault in a list, or in a handler's node, is no fault of the code the
    // dispatch comes between.
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    const u32 id = nest_count(IDNestCnt) & 0xFFu;
    const u32 td = nest_count(TDNestCnt) & 0xFFu;
    m_->mem.write8(base_ + IDNestCnt, id + 1);
    update_owner();
    softint_running_ = true;
    // The handlers run on the vertical blank servers' stack where there is
    // one, as the Amiga runs them on the system stack: never while a server
    // runs, nor on another processor meanwhile, as the raised Disable keeps
    // the others out. A task's own stack may be too small for them.
    const u32 stack = vertb_stack_top_ != 0 ? vertb_stack_top_ : m_->cpu.a[7];
    bool drained = false;
    for (u32 count = 0; count < kMaxPerRun; ++count) {
        u32 node = 0;
        for (u32 q = SIH_QUEUES; q-- > 0 && node == 0;) {
            Bus b(*m_);
            const u32 list = base_ + SoftInts + q * SH_SIZE;
            const u32 head = b.r32(list + LH_HEAD);
            const u32 succ = b.r32(head + LN_SUCC);
            if (!b.ok()) {
                m_->cpu.exit = ExitReason::None;
                LogLine().text("exec: SoftInts list ").dec(q).text(" broken, emptied").send();
                Bus fresh(*m_);
                new_list(fresh, list, NT_INTERRUPT);
                continue;
            }
            if (succ != 0) {
                node = head;
            }
        }
        if (node == 0) {
            drained = true;
            break;
        }
        // One that cannot run now stays where it waits, for the next place.
        if (m_->jit->save_run_state().stop || !enter_nested_run()) {
            break;
        }
        Bus b(*m_);
        const u32 code = b.r32(node + kIsCode);
        const u32 data = b.r32(node + kIsData);
        remove(b, node);
        b.w8(node + LN_TYPE, NT_INTERRUPT);
        if (!b.ok() || code == 0) {
            // Taken off as far as it goes; a list it broke starts over above.
            m_->cpu.exit = ExitReason::None;
            leave_nested_run();
            continue;
        }
        const m68k::CpuState saved = m_->cpu;
        m_->cpu.exit = ExitReason::None;
        if ((saved.sr & 0x2000) == 0) {
            m_->cpu.usp = saved.a[7];
        }
        m_->cpu.sr = static_cast<u16>((saved.sr & ~0x8700u) | 0x2100u);
        m_->cpu.a[0] = kCustomChips;
        m_->cpu.a[1] = data;
        m_->cpu.a[5] = code;
        m_->cpu.a[6] = base_;
        m_->cpu.a[7] = stack;
        ExitReason why = ExitReason::None;
        {
            const GuestRun guest(*this);
            why = m_->jit->call_guest(code, kServerBlocks);
        }
        leave_nested_run();
        m_->cpu = saved;
        if (why != ExitReason::Returned) {
            LogLine().text("exec: software interrupt at ").hex(node)
                .text(" ended: ").text(m68k::exit_reason_name(why)).send();
        }
    }
    if (drained) {
        softint_pending_ = false;
    }
    softint_running_ = false;
    // Forbid and Disable do not outlast the handlers.
    m_->mem.write8(base_ + IDNestCnt, id);
    m_->mem.write8(base_ + TDNestCnt, td);
    update_owner();
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
}

void Exec::publish_video_standard() {
    if (m_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*m_);
    const VideoStandard standard = g_video_timing.standard();
    const StandardTiming& timing = timing_of(standard);
    b.w8(base_ + VBlankFrequency, timing.vblank_hz);
    b.w8(base_ + PowerSupplyFrequency, timing.supply_hz);
    b.w32(base_ + ex_EClockFrequency, eclock_hz(standard));
}

u64 Exec::now_us() const {
    return task_host_.now_us != nullptr ? task_host_.now_us(task_host_.ctx) : 0;
}

void Exec::begin_sleep(u32 slot, u64 deadline_us) {
    end_sleep(slot);
    TaskContext& tc = tasks_[slot];
    tc.sleeping = true;
    tc.sleep_deadline_us = deadline_us;
    // Behind those due at the same time.
    i32* link = &sleep_head_;
    while (*link >= 0 && tasks_[*link].sleep_deadline_us <= deadline_us) {
        link = &tasks_[*link].sleep_next;
    }
    tc.sleep_next = *link;
    *link = static_cast<i32>(slot);
}

void Exec::end_sleep(u32 slot) {
    TaskContext& tc = tasks_[slot];
    if (!tc.sleeping) {
        return;
    }
    i32* link = &sleep_head_;
    while (*link >= 0 && *link != static_cast<i32>(slot)) {
        link = &tasks_[*link].sleep_next;
    }
    if (*link >= 0) {
        *link = tc.sleep_next;
    }
    tc.sleeping = false;
    tc.sleep_next = -1;
}

bool Exec::has_pending_timers() const {
    if (sleep_head_ >= 0) {
        return true;
    }
    for (const TimerHook& h : timer_hooks_) {
        if (h.has_pending != nullptr && h.has_pending(h.ctx)) {
            return true;
        }
    }
    return false;
}

u64 Exec::next_deadline_us() const {
    u64 next = sleep_head_ >= 0 ? tasks_[sleep_head_].sleep_deadline_us : ~u64{0};
    for (const TimerHook& h : timer_hooks_) {
        if (h.next_due_us == nullptr) {
            continue;
        }
        const u64 due = h.next_due_us(h.ctx);
        next = due < next ? due : next;
    }
    return next;
}

void Exec::expire_timers() {
    const SchedBusy busy(*this);
    if (m_ == nullptr || base_ == 0 || task_host_.now_us == nullptr) {
        return;
    }
    const PollScope poll(*this);
    const u64 now = task_host_.now_us(task_host_.ctx);
    // Timers belong to every task, not to the one that happens to be running:
    // a fault while completing one is dropped instead of ending that run.
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    m_->cpu.exit = ExitReason::None;
    Bus b(*m_);
    while (sleep_head_ >= 0 && now >= tasks_[sleep_head_].sleep_deadline_us) {
        const u32 i = static_cast<u32>(sleep_head_);
        end_sleep(i);
        if (sched_.slot(i).state == TaskState::Waiting) {
            const u32 addr = tasks_[i].task_addr;
            if (addr != 0) {
                unlink_task(addr);
                b.w8(addr + TC_STATE, TS_READY);
            }
            sched_.wake(static_cast<i32>(i));
            if (addr != 0) {
                enqueue(b, base_ + TaskReady, addr);
            }
            if (sched_.should_switch_now()) {
                pending_switch() = true;
            }
            kick_cores();
        }
    }
    bool faulted = !b.ok();
    for (const TimerHook& h : timer_hooks_) {
        if (h.expire != nullptr) {
            h.expire(h.ctx, now);
            faulted = faulted || m_->cpu.exit != ExitReason::None;
        }
    }
    if (faulted) {
        LogLine().text("exec: timer reply faulted at ").hex(m_->cpu.fault_addr).send();
    }
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
}

void Exec::sleep_us(u64 us) {
    sleep_task(us, false);
}

void Exec::sleep_task(u64 us, bool quiet) {
    if (m_ == nullptr || us == 0 || task_host_.now_us == nullptr) {
        return;
    }
    const i32 cur = sched_.current();
    if (!sched_.valid(cur)) {
        return;
    }
    Bus gone(*m_);
    if (abandon_if_removed(gone)) {
        return;
    }
    // With an exit set nothing is waited for, and a task left Waiting here
    // would be queued once more by its next sleep.
    if (m_->cpu.exit != ExitReason::None) {
        return;
    }
    const u64 now = task_host_.now_us(task_host_.ctx);
    const u64 deadline = (~u64(0) - now < us) ? ~u64(0) : now + us;
    begin_sleep(static_cast<u32>(cur), deadline);
    tasks_[cur].sleep_quiet = quiet;

    const u32 cur_addr = tasks_[cur].task_addr;
    Bus b(*m_);
    if (cur != 0 && cur_addr != 0 && !quiet) {
        const u32 recvd = b.r32(cur_addr + TC_SIGRECVD);
        if (b.ok() && (recvd & SIGBREAKF_CTRL_C) != 0) {
            b.w32(cur_addr + TC_SIGRECVD, recvd & ~SIGBREAKF_CTRL_C);
            end_sleep(static_cast<u32>(cur));
            end_run(*m_, ExitReason::Break);
            return;
        }
    }
    if (cur_addr != 0) {
        b.w32(cur_addr + TC_SIGWAIT, 0);
        b.w8(cur_addr + TC_STATE, TS_WAIT);
        enqueue(b, base_ + TaskWait, cur_addr);
        if (!b.ok()) {
            end_sleep(static_cast<u32>(cur));
            return;
        }
    }
    sched_.wait(cur);
    ExecOps::give_up_kept_holds(*this, b);
    kick_cores();

    // Ctrl+C wakes a non-boot task out of its sleep so that Break ends its
    // command; the boot task keeps its old end-of-delay check below.
    auto ctrl_c_break = [&]() -> bool {
        if (cur == 0 || cur_addr == 0 || quiet) {
            return false;
        }
        const u32 recvd = b.r32(cur_addr + TC_SIGRECVD);
        if (!b.ok() || (recvd & SIGBREAKF_CTRL_C) == 0) {
            return false;
        }
        b.w32(cur_addr + TC_SIGRECVD, recvd & ~SIGBREAKF_CTRL_C);
        end_sleep(static_cast<u32>(cur));
        end_run(*m_, ExitReason::Break);
        return true;
    };

    // A signal wait_for waits on ends the sleep before its time, as does
    // wake_native for a wait_native.
    auto signalled = [&]() -> bool {
        if (tasks_[cur].native_sleep && tasks_[cur].native_wake) {
            return true;
        }
        const u32 wanted = tasks_[cur].sleep_signals;
        return wanted != 0 && (ExecOps::signals(*this, b) & wanted) != 0 && b.ok();
    };

    while (tasks_[cur].sleeping && m_->cpu.exit == ExitReason::None) {
        expire_timers();
        if (tasks_[cur].sleeping && signalled()) {
            end_sleep(static_cast<u32>(cur));
        }
        if (!tasks_[cur].sleeping) {
            if (sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            }
            break;
        }
        i32 next = next_task();
        while (next == kNoTask) {
            expire_timers();
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            next = next_task();
            if (next != kNoTask) {
                break;
            }
            const bool can_wake = ExecOps::poll_idle(*this);
            if (abandon_if_removed(b)) {
                return;
            }
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            expire_timers();
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            next = next_task();
            const bool still_timer = task_host_.now_us != nullptr && has_pending_timers();
            if (next == kNoTask && !can_wake && !still_timer && !others_may_run()) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
        }
        if (!tasks_[cur].sleeping) {
            if (sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            }
            break;
        }
        if (next == cur) {
            ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            if (ctrl_c_break()) {
                return;
            }
            if (multi_ && abort_to_boot_task_ && cur == 0) {
                end_sleep(static_cast<u32>(cur));
                end_run(*m_, ExitReason::Unimplemented);
                return;
            }
            continue;
        }
        if (task_host_.switch_to == nullptr || !switch_to_task(next)) {
            end_sleep(static_cast<u32>(cur));
            ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            return;
        }
        if (sched_.current() != cur) {
            return;
        }
        if (ctrl_c_break()) {
            return;
        }
        if (abort_to_boot_task_ && cur == 0) {
            end_sleep(static_cast<u32>(cur));
            end_run(*m_, ExitReason::Unimplemented);
            return;
        }
        if (m_->cpu.exit != ExitReason::None) {
            end_sleep(static_cast<u32>(cur));
            return;
        }
    }

    if (cur == 0 && !quiet && m_->cpu.exit == ExitReason::None) {
        const u32 after = ExecOps::signals(*this, b);
        if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
            ExecOps::store_signals(*this, b, after & ~SIGBREAKF_CTRL_C);
            LogLine().text("exec: Delay interrupted by Ctrl+C").send();
            end_run(*m_, ExitReason::Break);
        }
    }
}

bool Exec::sleep_turn(u64 us) {
    return sleep_keeping_exit(us, false);
}

bool Exec::sleep_keeping_exit(u64 us, bool quiet) {
    if (m_ == nullptr || now_us() == 0 || sched_.current() < 0 || native::run_ended(*m_)) {
        return false;
    }
    // Outside any run, an exit left for the caller to report stays, as in
    // lock_semaphore. One the sleep itself sets ends the wait there too.
    CpuState& cpu = m_->cpu;
    const bool outside = m_->jit->run_depth() == 0;
    const CpuState before = cpu;
    if (outside) {
        cpu.exit = ExitReason::None;
    }
    sleep_task(us, quiet);
    if (cpu.exit != ExitReason::None) {
        return false;
    }
    if (outside) {
        cpu.exit = before.exit;
        cpu.pc = before.pc;
        cpu.trap_number = before.trap_number;
        cpu.fault_addr = before.fault_addr;
    }
    return true;
}

u32 Exec::wait_for(u32 mask, u64 us) {
    if (m_ == nullptr || leave_if_removed()) {
        return 0;
    }
    const i32 cur = sched_.current();
    if (!sched_.valid(cur)) {
        return 0;
    }
    Bus b(*m_);
    auto take = [&]() -> u32 {
        const u32 pending = ExecOps::signals(*this, b);
        const u32 got = b.ok() ? pending & mask : 0;
        if (got != 0) {
            ExecOps::store_signals(*this, b, pending & ~got);
        }
        return got;
    };
    const u32 got = take();
    if (got != 0 || us == 0 || !b.ok()) {
        return got;
    }
    tasks_[cur].sleep_signals = mask;
    sleep_us(us);
    tasks_[cur].sleep_signals = 0;
    if (m_->cpu.exit != ExitReason::None || sched_.current() != cur) {
        return 0;
    }
    return take();
}

bool Exec::await_signals(u32 mask, u64 us) {
    if (m_ == nullptr || leave_if_removed() || now_us() == 0 || !may_wait()) {
        return false;
    }
    const i32 cur = sched_.current();
    Bus b(*m_);
    if ((ExecOps::signals(*this, b) & mask) == 0) {
        tasks_[cur].sleep_signals = mask;
        const bool slept = sleep_keeping_exit(us, true);
        tasks_[cur].sleep_signals = 0;
        if (!slept || sched_.current() != cur) {
            return false;
        }
    }
    const u32 pending = ExecOps::signals(*this, b);
    if (b.ok()) {
        ExecOps::store_signals(*this, b, pending & ~mask);
    }
    return b.ok();
}

bool Exec::wait_native(u32 mask, u64 us, NativeWait& out) {
    out = NativeWait{};
    if (m_ == nullptr || leave_if_removed() || now_us() == 0 || !may_wait()) {
        return false;
    }
    const i32 cur = sched_.current();
    Bus b(*m_);
    const u32 before = ExecOps::signals(*this, b);
    if (!b.ok()) {
        return false;
    }
    if (!tasks_[cur].native_wake && (before & mask) == 0 && us != 0) {
        tasks_[cur].sleep_signals = mask;
        tasks_[cur].native_sleep = true;
        const bool slept = sleep_keeping_exit(us, true);
        tasks_[cur].sleep_signals = 0;
        tasks_[cur].native_sleep = false;
        if (!slept || sched_.current() != cur) {
            return false;
        }
    }
    const u32 pending = ExecOps::signals(*this, b);
    if (!b.ok()) {
        return false;
    }
    out.woken = tasks_[cur].native_wake;
    tasks_[cur].native_wake = false;
    out.signals = pending & mask;
    out.timed_out = !out.woken && out.signals == 0;
    return true;
}

void Exec::wake_native(u32 task_addr) {
    if (m_ == nullptr || base_ == 0) {
        return;
    }
    const u32 addr = native::guest_address(*m_, task_addr);
    const i32 id = addr != 0 ? sched_.find(addr) : -1;
    if (id < 0) {
        return;
    }
    tasks_[id].native_wake = true;
    if (tasks_[id].native_sleep && tasks_[id].sleeping &&
        sched_.slot(static_cast<u32>(id)).state == TaskState::Waiting) {
        Bus b(*m_);
        ExecOps::wake_sleeper(*this, b, addr, id);
    }
}

void Exec::signal_current_task(u32 mask) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    Bus b(*m_);
    if (tasks_[0].task_addr != 0) {
        ExecOps::signal_task(*this, b, tasks_[0].task_addr, mask);
    } else {
        signals_ |= mask;
        if (sched_.slot(0).state == TaskState::Waiting && (mask & SIGBREAKF_CTRL_C) != 0) {
            sched_.wake(0);
            kick_cores();
        }
    }
}

// body of: Signal signal_task
void Exec::signal_task_body(u32 task, u32 mask) {
    if (m_ == nullptr || task == 0) {
        return;
    }
    Bus b(*m_);
    ExecOps::signal_task(*this, b, task, mask);
}

void Exec::reset_task_signals() {
    if (leave_if_removed()) {
        return;
    }
    sig_alloc_ = 0x0000FFFF;
    signals_ = 0;
    port_signals_ = 0;
    every_task_waits_logged_ = false;
    abort_to_boot_task_ = false;
    end_sleep(0);
    tasks_[0].sleep_deadline_us = 0;
    reset_task_state(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
}

void Exec::set_reply_handler(u32 port, void (*handler)(void* ctx, u32 message), void* ctx) {
    ReplyHandler* free_slot = nullptr;
    for (ReplyHandler& h : reply_handlers_) {
        if (h.port == port) {
            h = ReplyHandler{port, handler, ctx};
            return;
        }
        if (free_slot == nullptr && h.port == 0) {
            free_slot = &h;
        }
    }
    if (free_slot != nullptr) {
        *free_slot = ReplyHandler{port, handler, ctx};
    } else {
        LogLine().text("exec: no room for the reply handler of port ").hex(port).send();
    }
}

bool Exec::forbidden() const {
    if (m_ == nullptr || base_ == 0) {
        return true;
    }
    u32 td = 0;
    u32 id = 0;
    if (!m_->mem.read8(base_ + TDNestCnt, td) || !m_->mem.read8(base_ + IDNestCnt, id)) {
        return true;
    }
    return td != 0xFF || id != 0xFF;
}

void Exec::request_rescue(Rescue op, u32 slot, u32 task_addr) {
    // A slot too large to keep names no task, as the one asked for.
    const u64 request = op == Rescue::None
                            ? 0
                            : static_cast<u64>(op) << kRescueOpShift |
                                  static_cast<u64>(std::min(slot, kRescueSlotMask))
                                      << kRescueSlotShift |
                                  task_addr;
    __atomic_store_n(&rescue_, request, __ATOMIC_RELEASE);
    if (m_ != nullptr) {
        m_->jit->raise_attention();
    }
}

void Exec::run_rescue() {
    const SchedBusy busy(*this);
    if (rescue_source_ != nullptr && m_ != nullptr &&
        __atomic_load_n(&rescue_, __ATOMIC_ACQUIRE) == 0) {
        rescue_source_(rescue_source_ctx_);
    }
    if (__atomic_load_n(&rescue_, __ATOMIC_ACQUIRE) == 0 || m_ == nullptr) {
        return;
    }
    // The rescue runs on whatever task is running: a task whose Task or
    // lists are damaged must not fault that one. A fault on the way stays
    // the rescue's; only the Stopped of the running task's own end counts.
    CpuState& cpu = m_->cpu;
    const ExitReason exit = cpu.exit;
    const u32 trap_number = cpu.trap_number;
    const u32 fault_addr = cpu.fault_addr;
    run_rescue_now();
    if (cpu.exit != exit && cpu.exit != ExitReason::Stopped) {
        LogLine().text("exec: a fault while ending a task, at ").hex(cpu.fault_addr)
            .text(", was ignored").send();
        cpu.exit = exit;
        cpu.trap_number = trap_number;
        cpu.fault_addr = fault_addr;
    }
}

void Exec::run_rescue_now() {
    const SchedBusy busy(*this);
    // Taken at once: what an interrupt asks from here on is the next request.
    const u64 request = __atomic_exchange_n(&rescue_, 0, __ATOMIC_ACQ_REL);
    const Rescue op = static_cast<Rescue>(request >> kRescueOpShift);
    if (op == Rescue::None) {
        return;
    }
    if (op == Rescue::OneCore || op == Rescue::AllCores) {
        use_one_core(op == Rescue::OneCore);
        return;
    }
    const u32 slot = static_cast<u32>(request >> kRescueSlotShift) & kRescueSlotMask;
    const u32 task = static_cast<u32>(request);
    TaskInfo info;
    const bool found = task_info(slot, info) && info.task_addr == task;
    const i32 id = static_cast<i32>(slot);
    // A task another processor runs or stands on leaves translated code
    // before anything is done to it. One that only has its code ended, and
    // whose processor halts on its stack, is ended there, in the wait or the
    // halt it is in: the request is that processor's.
    const i32 other = found ? core_elsewhere(id) : -1;
    if (other >= 0) {
        m_->jit->pause_world();
        const TaskContext& tc = tasks_[slot];
        if (op == Rescue::End && sched_.slot(slot).core < 0 && (slot == 0 || tc.native_task) &&
            tc.run_state.run_depth != 0) {
            // Left pending for it, unless a newer request has come meanwhile.
            u64 none = 0;
            (void)__atomic_compare_exchange_n(&rescue_, &none, request, false, __ATOMIC_ACQ_REL,
                                              __ATOMIC_RELAXED);
            m_->jit->raise_attention(static_cast<u32>(other));
            evict(static_cast<u32>(other));
            return;
        }
    }
    if (!found) {
        return;
    }
    if (op == Rescue::End) {
        sched_.resume(id);
        end_for_rescue(slot, info);
        kick_cores();
        return;
    }
    if (op == Rescue::Suspend) {
        sched_.suspend(id);
        Bus b(*m_);
        ExecOps::give_up_kept_holds(*this, b);
    } else {
        sched_.resume(id);
        pending_switch() = true;
    }
    if (other >= 0) {
        evict(static_cast<u32>(other));
    }
    kick_cores();
    LogLine()
        .text(op == Rescue::Suspend ? "exec: suspended " : "exec: resumed ")
        .text(info.name)
        .send();
}

void Exec::end_for_rescue(u32 slot, const TaskInfo& info) {
    const i32 id = static_cast<i32>(slot);
    const bool current = id == sched_.current();
    const TaskContext& tc = tasks_[slot];
    // The running task, the boot task, which is never removed, and a shell
    // or the Workbench, whose task outlives the command it runs, only have
    // their 68000 code ended. A task that runs none is left alone.
    if (current && m_->jit->run_depth() != 0) {
        doom_program_of(slot);
        m_->jit->request_stop();
        if (info.state == TaskState::Waiting) {
            end_run(*m_, ExitReason::Stopped);
        }
    } else if (!current && slot == 0 && tc.run_state.run_depth != 0) {
        doom_program_of(slot);
        tasks_[0].run_state.stop = true;
        // A quiet wait, which Ctrl+C leaves alone, ends as well.
        const TaskContext& boot = tasks_[0];
        const u32 quiet = boot.sleeping && boot.sleep_quiet ? boot.sleep_signals : 0;
        signal_task(info.task_addr, SIGBREAKF_CTRL_C | quiet);
    } else if (!current && slot != 0 && tc.native_task && tc.run_state.run_depth != 0) {
        doom_program_of(slot);
        stop_command_of(slot);
    } else if (!current && slot != 0 && !tc.native_task) {
        LogLine().text("exec: removing ").text(info.name).send();
        doom_program_of(slot);
        Bus b(*m_);
        ExecOps::rem_task_id(*this, b, id);
        return;
    } else if ((slot == 0 || tc.native_task) && end_hook_ != nullptr &&
               end_hook_(end_hook_ctx_, info.task_addr)) {
        LogLine().text("exec: closing ").text(info.name).send();
        return;
    } else {
        LogLine().text("exec: cannot end ").text(info.name).send();
        return;
    }
    LogLine().text("exec: ending ").text(info.name).send();
}

// Ends the 68000 code a task that is not running is in, as request_stop
// ends the running task's: the task's next block, or the wait it is in,
// ends with Stopped. A waiting task is woken for it.
void Exec::stop_command_of(u32 slot) {
    TaskContext& tc = tasks_[slot];
    tc.run_state.stop = true;
    tc.cpu.exit = ExitReason::Stopped;
    const i32 id = static_cast<i32>(slot);
    if (sched_.slot(slot).state != TaskState::Waiting) {
        return;
    }
    Bus b(*m_);
    const bool linked = tc.task_addr != 0 && unlink_task(tc.task_addr);
    if (tc.task_addr != 0) {
        b.w8(tc.task_addr + TC_STATE, TS_READY);
    }
    sched_.wake(id);
    if (!linked) {
        rebuild_task_lists();
    } else {
        enqueue(b, base_ + TaskReady, tc.task_addr);
    }
    kick_cores();
}

// Takes a task's node off TaskReady or TaskWait. When its links do not
// lead back to it, as when a program wrote over its Task, nothing is
// written through them: the lists are built again without the task, and
// the answer is false.
bool Exec::unlink_task(u32 addr) {
    const GuestMemory& mem = m_->mem;
    u32 succ = 0;
    u32 pred = 0;
    u32 back = 0;
    u32 forth = 0;
    if (!mem.read32(addr + LN_SUCC, succ) || !mem.read32(addr + LN_PRED, pred) || succ == 0 ||
        pred == 0 || (succ & 1) != 0 || (pred & 1) != 0 || !mem.read32(succ + LN_PRED, back) ||
        !mem.read32(pred + LN_SUCC, forth) || back != addr || forth != addr) {
        LogLine().text("exec: task at ").hex(addr).text(" is off its list").send();
        rebuild_task_lists(addr);
        return false;
    }
    Bus b(*m_);
    remove(b, addr);
    return b.ok();
}

// Builds TaskReady and TaskWait again from the scheduler, each task by its
// priority, as they would be had nothing written over them; the task at
// leave_out, whose node the caller takes care of, is left off.
void Exec::rebuild_task_lists(u32 leave_out) {
    Bus b(*m_);
    new_list(b, base_ + TaskReady, NT_TASK);
    new_list(b, base_ + TaskWait, NT_TASK);
    for (u32 i = 0; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        const u32 addr = tasks_[i].task_addr != 0 ? tasks_[i].task_addr : s.task_addr;
        // The scheduler's state alone decides: the running task may be
        // waiting, when the rescue runs from its idle poll.
        if (addr == 0 || addr == leave_out) {
            continue;
        }
        if (s.state == TaskState::Ready || shown(i)) {
            enqueue(b, base_ + TaskReady, addr);
        } else if (s.state == TaskState::Waiting) {
            enqueue(b, base_ + TaskWait, addr);
        }
    }
}

void Exec::show_task(u32 slot) {
    const u32 addr = tasks_[slot].task_addr;
    if (addr == 0) {
        return;
    }
    Bus b(*m_);
    b.w8(addr + TC_STATE, TS_READY);
    enqueue(b, base_ + TaskReady, addr);
    for (u32& place : shown_) {
        if (place == 0 || place == slot + 1) {
            place = slot + 1;
            break;
        }
    }
}

bool Exec::shown(u32 slot) const {
    for (const u32 place : shown_) {
        if (place == slot + 1) {
            return true;
        }
    }
    return false;
}

void Exec::hide_task(u32 slot) {
    if (!shown(slot)) {
        return;
    }
    for (u32& place : shown_) {
        if (place == slot + 1) {
            place = 0;
        }
    }
    const u32 addr = tasks_[slot].task_addr;
    unlink_task(addr);
    Bus b(*m_);
    b.w8(addr + TC_STATE, TS_RUN);
}

void Exec::list_tasks_elsewhere(bool listed) {
    // A damaged list or Task must not fault the running task.
    CpuState& cpu = m_->cpu;
    const ExitReason exit = cpu.exit;
    const u32 trap_number = cpu.trap_number;
    const u32 fault_addr = cpu.fault_addr;
    if (listed) {
        // In the order of their slots.
        u32 running[Scheduler::kMaxCores];
        u32 count = 0;
        for (u32 core = 0; core < Scheduler::kMaxCores; ++core) {
            const i32 id = sched_.running_on(core);
            if (id < 0 || core == this_core()) {
                continue;
            }
            u32 at = count++;
            while (at > 0 && running[at - 1] > static_cast<u32>(id)) {
                running[at] = running[at - 1];
                --at;
            }
            running[at] = static_cast<u32>(id);
        }
        for (u32 i = 0; i < count; ++i) {
            show_task(running[i]);
        }
    } else {
        for (const u32 place : shown_) {
            if (place != 0) {
                hide_task(place - 1);
            }
        }
    }
    if (cpu.exit != exit) {
        LogLine().text("exec: a fault on a task list, at ").hex(cpu.fault_addr)
            .text(", was ignored").send();
        cpu.exit = exit;
        cpu.trap_number = trap_number;
        cpu.fault_addr = fault_addr;
    }
}

// The program the task in slot started, marked to have its blocks freed
// once its last task is gone. A task that only took its program over from
// its parent is not the program: ending it frees nothing.
void Exec::doom_program_of(u32 slot) {
    const TaskContext& tc = tasks_[slot];
    if (!tc.program_root) {
        return;
    }
    if (Program* p = find_program(tc.program)) {
        p->doomed = true;
        // Before anything of the program is freed.
        take_patches_off(p->id);
        tell_program_ended(p->id);
    }
}

void Exec::tell_program_ended(u32 id) {
    for (const EndHook& h : end_hooks_) {
        if (h.fn != nullptr) {
            h.fn(h.ctx, id);
        }
    }
}

bool Exec::add_program_end_hook(void (*hook)(void* ctx, u32 program), void* ctx) {
    if (hook == nullptr) {
        return false;
    }
    for (EndHook& h : end_hooks_) {
        if (h.fn == hook && h.ctx == ctx) {
            return true;
        }
        if (h.fn == nullptr) {
            h = EndHook{hook, ctx};
            return true;
        }
    }
    return false;
}

bool Exec::program_holds(u32 program, u32 addr) const {
    const i32 entry = program_index_.find(program);
    const Program* const p =
        entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
    if (p == nullptr || m_ == nullptr) {
        return false;
    }
    if (in_program_code(*p, addr)) {
        return true;
    }
    u32 lo = 0;
    u32 hi = program_blocks_.size();
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (program_blocks_[mid].addr <= addr) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return false;
    }
    const ProgramBlock& block = program_blocks_[lo - 1];
    return block.program == program && static_cast<u64>(block.addr) + block.bytes > addr;
}

void Exec::stop_code_of(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0) {
        return;
    }
    if (id == sched_.current()) {
        if (m_->jit->run_depth() != 0) {
            m_->jit->request_stop();
        }
        return;
    }
    if (tasks_[id].run_state.run_depth != 0) {
        // On another processor the code runs no further once it is paused.
        const i32 other = core_elsewhere(id);
        if (other >= 0) {
            m_->jit->pause_world();
        }
        stop_command_of(static_cast<u32>(id));
        if (other >= 0) {
            evict(static_cast<u32>(other));
        }
    }
}

bool Exec::let_run(u32 task) {
    if (m_ == nullptr || task_host_.switch_to == nullptr || sched_.current() < 0 ||
        leave_if_removed()) {
        return false;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0 || id == sched_.current() ||
        sched_.slot(static_cast<u32>(id)).state != TaskState::Ready || must_leave()) {
        return false;
    }
    // No processor takes a task below one that another runs.
    if (multi_) {
        const i8 pri = sched_.slot(static_cast<u32>(id)).priority;
        for (u32 core = 0; core < Scheduler::kMaxCores; ++core) {
            const i32 other = sched_.running_on(core);
            if (other < 0 || core == this_core()) {
                continue;
            }
            const Scheduler::Slot& s = sched_.slot(static_cast<u32>(other));
            if (!s.suspended && s.priority > pri) {
                return false;
            }
        }
    }
    return switch_to_task(id);
}

i32 Exec::slot_of(u32 task) const {
    if (task == 0) {
        return -1;
    }
    const i32 id = sched_.find(task);
    if (id >= 0) {
        return id;
    }
    return task == tasks_[0].task_addr ? 0 : -1;
}

Exec::Program* Exec::find_program(u32 id) {
    // No entry is indexed under 0, which stands for no program.
    const i32 entry = program_index_.find(id);
    return entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
}

// A task that removed itself still runs until another takes over: its
// program is not over before then. Nor is that of a removed task a processor
// still runs or stands on.
bool Exec::program_alive(u32 id) const {
    for (u32 i = 0; i < sched_.size(); ++i) {
        const TaskState st = sched_.slot(i).state;
        const bool alive = st == TaskState::Ready || st == TaskState::Running ||
                           st == TaskState::Waiting ||
                           (st == TaskState::Removed && sched_.in_use(static_cast<i32>(i)));
        if (alive && tasks_[i].program == id) {
            return true;
        }
    }
    return false;
}

bool Exec::in_program_code(const Program& p, u32 pc) const {
    const GuestMemory& mem = m_->mem;
    for (u32 seglist : p.code) {
        u32 bptr = seglist;
        for (u32 n = 0; bptr != 0 && n < kMaxSegments; ++n) {
            const u64 link = static_cast<u64>(bptr) << 2;
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                break;
            }
            if (pc >= link + 4 && pc < link - 4 + static_cast<u64>(size)) {
                return true;
            }
            bptr = next;
        }
    }
    return false;
}

// The program whose code called the native that runs: the running task's,
// when the return address on its stack lies in the program's seglists and
// no library is being loaded. 0 otherwise.
u32 Exec::calling_program() const {
    if (load_depth_ != 0) {
        return 0;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return 0;
    }
    const u32 id = tasks_[cur].program;
    if (id == 0) {
        return 0;
    }
    const i32 entry = program_index_.find(id);
    const Program* const program =
        entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
    const u32 mask = m_->jit->address_mask();
    u32 ret = 0;
    if (program == nullptr || !m_->mem.read32(m_->cpu.a[7] & mask, ret)) {
        return 0;
    }
    return in_program_code(*program, ret & mask) ? id : 0;
}

u32 Exec::begin_program(u32 task, u32 seglist, bool fresh) {
    if (m_ == nullptr || leave_if_removed()) {
        return 0;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0) {
        return 0;
    }
    TaskContext& tc = tasks_[id];
    if (tc.program != 0 && fresh) {
        if (tc.program_root) {
            end_program(task);
        } else {
            tc.program = 0;
        }
    }
    if (tc.program != 0) {
        if (Program* p = find_program(tc.program)) {
            for (u32& code : p->code) {
                if (code == seglist) {
                    break;
                }
                if (code == 0) {
                    code = seglist;
                    break;
                }
            }
        }
        return 0;
    }
    u32 entry = 0;
    while (entry < programs_.size() && programs_[entry].id != 0) {
        ++entry;
    }
    if (!programs_.reserve(entry) || !program_index_.reserve(program_index_.size() + 1)) {
        LogLine().text("exec: no memory for another program").send();
        return 0;
    }
    Program& p = programs_[entry];
    p = Program{};
    p.id = next_program_++;
    if (next_program_ == 0) {
        next_program_ = 1;
    }
    p.code[0] = seglist;
    (void)program_index_.add(p.id, entry);
    tc.program = p.id;
    tc.program_root = true;
    return p.id;
}

void Exec::end_program(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0 || !tasks_[id].program_root) {
        return;
    }
    const u32 program = tasks_[id].program;
    tasks_[id].program = 0;
    tasks_[id].program_root = false;
    // The task outlives a command the system monitor ended, so what a
    // task's end drops goes now: a device would otherwise reply a request
    // into the command's memory after it is freed. A command that ends by
    // itself leaves its requests as before.
    const Program* p = find_program(program);
    if (p != nullptr && p->doomed) {
        drop_timer_requests_of(tasks_[id].task_addr);
    }
    release_holds(native::guest_address(*m_, tasks_[id].task_addr), program);
    settle_program(program);
}

void Exec::claim_for_program(u32 addr, u32 bytes, u8 release) {
    if (m_ == nullptr || addr == 0 || bytes == 0 || bytes > 0xFFFFFFF0u ||
        release > kMaxReleasers || (release != 0 && releasers_[release].fn == nullptr) ||
        internal_calls_ != 0) {
        return;
    }
    const u32 program = calling_program();
    if (program != 0) {
        record_program_block(addr, round8(bytes), program, release);
    }
}

u8 Exec::add_program_releaser(void (*release)(void* ctx, u32 addr), void* ctx) {
    if (release == nullptr) {
        return 0;
    }
    for (u32 i = 1; i <= kMaxReleasers; ++i) {
        if (releasers_[i].fn == release && releasers_[i].ctx == ctx) {
            return static_cast<u8>(i);
        }
        if (releasers_[i].fn == nullptr) {
            releasers_[i] = Releaser{release, ctx};
            return static_cast<u8>(i);
        }
    }
    return 0;
}

bool Exec::add_kept_list(u32 head, bool bptr_chain) {
    if (head == 0 || kept_list_count_ == kMaxKeptLists) {
        return false;
    }
    kept_lists_[kept_list_count_++] = KeptList{head, bptr_chain};
    return true;
}

bool Exec::add_program_keeper(void (*keep)(void* ctx), void* ctx) {
    if (keep == nullptr) {
        return false;
    }
    for (Keeper& k : keepers_) {
        if (k.keep == keep && k.ctx == ctx) {
            return true;
        }
        if (k.keep == nullptr) {
            k = Keeper{keep, ctx};
            return true;
        }
    }
    return false;
}

// The index of the first block at or above addr, program_blocks_.size() if
// none is.
u32 Exec::first_block_at_or_after(u32 addr) const {
    u32 lo = 0;
    u32 hi = program_blocks_.size();
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (program_blocks_[mid].addr < addr) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

void Exec::erase_program_block(u32 index) {
    program_blocks_.erase(index);
}

// A block that overlaps one already recorded means the record is wrong
// somewhere: neither stays, so that neither can be freed.
void Exec::record_program_block(u32 addr, u32 bytes, u32 program, u8 release) {
    const u64 end = static_cast<u64>(addr) + bytes;
    u32 at = first_block_at_or_after(addr);
    bool overlapped = false;
    if (at < program_blocks_.size() && program_blocks_[at].addr < end) {
        erase_program_block(at);
        overlapped = true;
    }
    if (at > 0 && static_cast<u64>(program_blocks_[at - 1].addr) + program_blocks_[at - 1].bytes >
                      addr) {
        erase_program_block(at - 1);
        --at;
        overlapped = true;
    }
    if (!overlapped &&
        !program_blocks_.insert(at, ProgramBlock{addr, bytes, program, release, false}) &&
        !blocks_unrecorded_logged_) {
        blocks_unrecorded_logged_ = true;
        LogLine().text("exec: no memory to record a program's blocks").send();
    }
}

void Exec::drop_program_blocks(u32 addr, u32 bytes) {
    if (program_blocks_.empty()) {
        return;
    }
    const u64 end = static_cast<u64>(addr) + ((static_cast<u64>(bytes) + 7) & ~u64(7));
    u32 i = end > 0xFFFFFFFFull ? program_blocks_.size()
                                : first_block_at_or_after(static_cast<u32>(end));
    while (i > 0) {
        const ProgramBlock& block = program_blocks_[i - 1];
        if (static_cast<u64>(block.addr) + block.bytes <= addr) {
            break;
        }
        erase_program_block(i - 1);
        --i;
    }
}

// Frees or forgets the blocks of a program that has no task left.
void Exec::settle_program(u32 id) {
    Program* p = find_program(id);
    if (p == nullptr || program_alive(id)) {
        return;
    }
    const bool doomed = p->doomed;
    const bool keep_ports = p->uses_commodities;
    if (doomed) {
        // What a device took from the program after the End goes too,
        // while its code and blocks are still known.
        tell_program_ended(id);
        p = find_program(id);
        if (p == nullptr) {
            return;
        }
    }
    program_index_.erase(id, static_cast<u32>(program_index_.find(id)));
    *p = Program{};
    if (doomed) {
        free_program_blocks(id, keep_ports);
        return;
    }
    for (u32 i = 0; i < program_blocks_.size();) {
        if (program_blocks_[i].program == id) {
            erase_program_block(i);
        } else {
            ++i;
        }
    }
}

void Exec::keep_block_holding(u32 addr) {
    const u32 at = first_block_at_or_after(addr == 0xFFFFFFFFu ? addr : addr + 1);
    if (at == 0) {
        return;
    }
    ProgramBlock& block = program_blocks_[at - 1];
    if (static_cast<u64>(block.addr) + block.bytes > addr) {
        block.keep = true;
    }
}

void Exec::keep_blocks_within(u32 lo, u32 hi) {
    if (hi <= lo) {
        return;
    }
    u32 at = first_block_at_or_after(hi);
    while (at > 0) {
        ProgramBlock& block = program_blocks_[at - 1];
        if (static_cast<u64>(block.addr) + block.bytes <= lo) {
            break;
        }
        block.keep = true;
        --at;
    }
}

// Keeps the blocks that hold a node of the exec List at list, and with
// with_messages those that hold a message queued on a port of it.
void Exec::keep_list_nodes(u32 list, bool with_messages) {
    constexpr u32 kMaxNodes = 4096;
    const GuestMemory& mem = m_->mem;
    u32 node = 0;
    if (!mem.read32(list + LH_HEAD, node)) {
        return;
    }
    for (u32 n = 0; n < kMaxNodes; ++n) {
        u32 next = 0;
        if (node == 0 || !mem.read32(node + LN_SUCC, next) || next == 0) {
            return;
        }
        keep_block_holding(node);
        if (with_messages) {
            u32 message = 0;
            mem.read32(node + mp_MsgList + LH_HEAD, message);
            for (u32 k = 0; k < kMaxNodes; ++k) {
                u32 after = 0;
                if (message == 0 || !mem.read32(message + LN_SUCC, after) || after == 0) {
                    break;
                }
                keep_block_holding(message);
                message = after;
            }
        }
        node = next;
    }
}

// What may not go with a program's blocks: a task still alive and its
// stack, a node on a system list, a message on a public port, a semaphore
// another task waits for, a port with a reply handler, code a library
// vector was set to and whatever a library's keeper names.
void Exec::mark_kept_blocks() {
    for (ProgramBlock& block : program_blocks_) {
        block.keep = false;
    }
    const GuestMemory& mem = m_->mem;
    for (u32 i = 0; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        if (s.state == TaskState::Free ||
            (s.state == TaskState::Removed && !sched_.in_use(static_cast<i32>(i)))) {
            continue;
        }
        const u32 task = tasks_[i].task_addr != 0 ? tasks_[i].task_addr : s.task_addr;
        if (task == 0) {
            continue;
        }
        keep_block_holding(task);
        u32 lower = 0;
        u32 upper = 0;
        if (mem.read32(task + TC_SPLOWER, lower) && mem.read32(task + TC_SPUPPER, upper)) {
            keep_blocks_within(lower, upper);
        }
    }
    for (u32 list : {LibList, DeviceList, ResourceList, SemaphoreList, IntrList, TaskReady,
                     TaskWait}) {
        keep_list_nodes(base_ + list, false);
    }
    keep_list_nodes(base_ + PortList, true);
    for (u32 k = 0; k < kept_list_count_; ++k) {
        const KeptList& kept = kept_lists_[k];
        if (!kept.bptr_chain) {
            keep_list_nodes(kept.head, false);
            continue;
        }
        u32 bptr = 0;
        mem.read32(kept.head, bptr);
        for (u32 n = 0; bptr != 0 && n < 4096; ++n) {
            const u64 node = static_cast<u64>(bptr) << 2;
            if (node + 4 > mem.ram_size) {
                break;
            }
            keep_block_holding(static_cast<u32>(node));
            if (!mem.read32(static_cast<u32>(node), bptr)) {
                break;
            }
        }
    }
    for (const SemWaitQueue& q : sem_queues_) {
        keep_block_holding(q.addr);
    }
    for (const ReplyHandler& h : reply_handlers_) {
        if (h.port != 0) {
            keep_block_holding(h.port);
        }
    }
    for (u32 i = 0; i < patches_.size(); ++i) {
        keep_block_holding(patches_.at(i).function);
        keep_block_holding(patches_.at(i).replaced);
    }
    for (const u32 function : retired_) {
        keep_block_holding(function);
    }
    for (const Keeper& k : keepers_) {
        if (k.keep != nullptr) {
            k.keep(k.ctx);
        }
    }
}

// The message ports among the program's blocks stay, deaf: what still sends
// to one queues on it and signals no task.
void Exec::keep_deaf_ports(u32 id) {
    Bus b(*m_);
    for (u32 i = 0; i < program_blocks_.size(); ++i) {
        ProgramBlock& block = program_blocks_[i];
        if (block.program == id && block.bytes == round8(MP_SIZE) &&
            b.r8(block.addr + LN_TYPE) == NT_MSGPORT) {
            b.w8(block.addr + mp_Flags, PA_IGNORE);
            b.w32(block.addr + mp_SigTask, 0);
            block.keep = true;
        }
    }
}

void Exec::free_program_blocks(u32 id, bool keep_ports) {
    mark_kept_blocks();
    if (keep_ports) {
        keep_deaf_ports(id);
    }
    u32 kept = 0;
    for (u32 i = 0; i < program_blocks_.size();) {
        if (program_blocks_[i].program == id && program_blocks_[i].keep) {
            erase_program_block(i);
            ++kept;
        } else {
            ++i;
        }
    }
    u32 freed = 0;
    u64 freed_bytes = 0;
    // A library's release may free other blocks, and so drop their records:
    // each round looks the next block up again.
    for (;;) {
        u32 i = 0;
        while (i < program_blocks_.size() && program_blocks_[i].program != id) {
            ++i;
        }
        if (i == program_blocks_.size()) {
            break;
        }
        const ProgramBlock block = program_blocks_[i];
        erase_program_block(i);
        ++freed;
        freed_bytes += block.bytes;
        if (block.release == 0) {
            free(block.addr, block.bytes);
        } else {
            const Releaser& r = releasers_[block.release];
            r.fn(r.ctx, block.addr);
        }
    }
    if (freed != 0 || kept != 0) {
        LogLine().text("exec: freed ").dec(freed).text(" blocks, ").dec(static_cast<u32>(freed_bytes))
            .text(" bytes, of an ended program; kept ").dec(kept).send();
    }
}

// Runs whatever else can, or waits, until the running slot is resumed.
// Returns with it still suspended only when something ends its run, nothing
// can resume it, or the host switched away for good. With several
// processors one that finds nothing else to run halts on the task's stack;
// where the task was preempted in a patch run, it keeps the others out
// meanwhile. A task that waited in one had let them run on.
void Exec::hold_while_suspended(bool preempted) {
    const SchedBusy busy(*this);
    const i32 cur = sched_.current();
    if (cur < 0) {
        return;
    }
    const bool held_before = tasks_[cur].held_in_patch;
    tasks_[cur].held_in_patch = held_before || (preempted && switch_hold_ != 0);
    Bus b(*m_);
    bool held = false;
    while (sched_.slot(static_cast<u32>(cur)).suspended && m_->cpu.exit == ExitReason::None) {
        // Letting another task run would let it into what the patch's
        // caller holds.
        if (switch_hold_ != 0 && !held) {
            held = true;
            TaskInfo info;
            LogLine().text("exec: ")
                .text(task_info(static_cast<u32>(cur), info) ? info.name : "?")
                .text(" suspended in a patch run, other tasks wait").send();
        }
        const i32 next = switch_hold_ != 0 ? kNoTask : next_task();
        if (next != kNoTask && task_host_.switch_to != nullptr) {
            if (!switch_to_task(next) || sched_.current() != cur) {
                return;
            }
            continue;
        }
        if (multi_) {
            queue_current(b);
            sched_.park();
        }
        const bool input = ExecOps::poll_idle(*this, switch_hold_ == 0);
        if (abandon_if_removed(b)) {
            return;
        }
        if (!input && !others_may_run()) {
            break;
        }
        expire_timers();
        run_rescue();
    }
    if (multi_) {
        resume_current(b);
    }
    tasks_[cur].held_in_patch = held_before;
}

void Exec::maybe_preempt() {
    // The scheduler's own code, such as a poll, may run guest code too.
    const bool scheduler_run = sched_busy_ != 0;
    const SchedBusy busy(*this);
    run_rescue();
    follow_off_first();
    const i32 cur = sched_.current();
    // A task another processor removed runs no more. What the scheduler runs
    // while its processor stands on the task's stack still does.
    if (ExecOps::removed_elsewhere(*this, cur)) {
        if (!scheduler_run) {
            end_run(*m_, ExitReason::Stopped);
        }
        return;
    }
    // On a processor's own stack, what a poll runs is no task's to preempt.
    if (cur < 0) {
        return;
    }
    if (sched_.slot(static_cast<u32>(cur)).suspended) {
        hold_while_suspended(!scheduler_run);
    }
    // A Forbid that hands its processor to a gated list's writer does so
    // here, before the task's next instruction.
    if (!scheduler_run && tasks_[cur].forbid_gated &&
        !pass_forbid_gates(GateAt::PreemptHook)) {
        return;
    }
    update_owner();
    if (softint_pending_) {
        run_softints();
    }
    // A Forbid that keeps a pressed gadget from the input it waits for is
    // ended, unlike on AmigaOS (see set_forbid_watch): the task runs on as
    // after a Permit, and the poll below reads the input.
    if (!scheduler_run && forbid_overdue(cur)) {
        end_stuck_forbid(cur);
    }
    // With several processors a library's code run as under Forbid is not
    // preempted either.
    if (forbidden() || (multi_ && forbid_scopes_ != 0)) {
        // Forbid keeps the vertical blank task out but not the interrupt:
        // the servers run here, in the task that holds it, unless it has
        // interrupts off too.
        if (server_lists_ != 0 && nest_count(IDNestCnt) < 0 && claim_vertb_frame()) {
            call_vertb_servers(true);
        }
        if (!scheduler_run && task_host_.forbidden_poll != nullptr &&
            task_host_.slice_over != nullptr && task_host_.slice_over(task_host_.ctx)) {
            const PollScope poll(*this);
            task_host_.forbidden_poll(task_host_.ctx);
        }
        // One processor has no window to tell of an instruction that permits.
        // The chain of blocks ends there, for what is owed then: a switch, or
        // the poll and the preemption of a time slice that has ended.
        if (!multi_) {
            m_->jit->end_chain_at_permit(base_ + IDNestCnt);
        }
        return;
    }
    restart_forbid_clock(cur);
    const bool has_timers = has_pending_timers();
    if (sched_.active_count() <= 1 && !has_timers && !pending_switch() && !must_leave() &&
        !poll_alone_) {
        return;
    }
    const bool slice_ended = poll_at_slice_end();
    if (slice_ended) {
        expire_timers();
    }
    // A switch that is due waits for the patch run to end.
    if (switch_hold_ != 0) {
        return;
    }
    if (must_leave()) {
        pending_switch() = false;
        (void)switch_to_task(kOwnStack);
        return;
    }
    if (task_host_.switch_to == nullptr || sched_.active_count() <= 1) {
        pending_switch() = false;
        return;
    }
    // With tasks on one processor, as the monitor's One core leaves them,
    // a task that writes a gated list keeps its processor from the tasks of
    // its own priority until it lets go, and from every task while a Forbid
    // that handed it the processor waits: as on AmigaOS, where the lock
    // call forbids, the change is done before such a Forbid takes effect.
    // A switch that has to wait is due again at the next look.
    bool looked = false;
    GateHold hold = GateHold::None;
    const auto holding = [&] {
        if (!looked) {
            hold = gate_hold();
            looked = true;
        }
        return hold;
    };
    bool do_switch = false;
    if (pending_switch()) {
        pending_switch() = false;
        if (sched_.should_switch_now()) {
            if (holding() == GateHold::All) {
                pending_switch() = true;
            } else {
                do_switch = true;
            }
        }
    }
    if (!do_switch && slice_ended && sched_.should_preempt() && holding() == GateHold::None) {
        do_switch = true;
    }
    if (!do_switch && multi_ && slice_ended && sched_.should_switch_now() &&
        holding() != GateHold::All) {
        do_switch = true;
    }
    if (do_switch) {
        const i32 next = sched_.pick_next();
        if (next >= 0) {
            switch_to_task(next);
        } else if (multi_) {
            // Another processor runs a higher task, and there is nothing
            // this one may take.
            give_way();
        }
    }
}

bool Exec::poll_at_slice_end() {
    if (task_host_.slice_over == nullptr || !task_host_.slice_over(task_host_.ctx)) {
        return false;
    }
    if (task_host_.poll != nullptr) {
        const PollScope poll(*this);
        task_host_.poll(task_host_.ctx);
    }
    return true;
}

bool Exec::forbid_overdue(i32 cur) {
    if (forbid_watch_.gadget_pressed == nullptr || forbid_watch_.input_waiting == nullptr ||
        task_host_.now_us == nullptr || task_ == 0) {
        return false;
    }
    if (nest_count(TDNestCnt) < 0) {
        restart_forbid_clock(cur);
        return false;
    }
    // The task's own Forbid only: not with Disable as well, nor a library's
    // code run as under Forbid or a patch run.
    if (nest_count(IDNestCnt) >= 0 || forbid_scopes_ != 0 || switch_hold_ != 0) {
        return false;
    }
    TaskContext& tc = tasks_[cur];
    const u64 now = task_host_.now_us(task_host_.ctx);
    if (!tc.forbid_timed) {
        tc.forbid_timed = true;
        tc.forbid_since_us = now;
        return false;
    }
    return now - tc.forbid_since_us > kForbidWatchUs &&
           forbid_watch_.gadget_pressed(forbid_watch_.ctx, task_) &&
           forbid_watch_.input_waiting(forbid_watch_.ctx);
}

void Exec::end_stuck_forbid(i32 cur) {
    Bus b(*m_);
    b.w8(base_ + TDNestCnt, 0xFF);
    b.w8(task_ + TC_TDNESTCNT, 0xFF);
    TaskContext& tc = tasks_[cur];
    tc.td_nest = 0xFF;
    tc.forbid_timed = false;
    if (!tc.forbid_broken) {
        tc.forbid_broken = true;
        TaskInfo info;
        LogLine()
            .text("exec: Forbid of ")
            .text(task_info(static_cast<u32>(cur), info) ? info.name : "?")
            .text(" broken: gadget press waiting for input")
            .send();
    }
    update_owner();
    if (!forbidden() && sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
}

void Exec::restart_forbid_clock(i32 slot) {
    if (slot >= 0 && static_cast<u32>(slot) < tasks_.size()) {
        tasks_[slot].forbid_timed = false;
    }
}

bool Exec::switch_to_task(i32 next_id) {
    const SchedBusy busy(*this);
    // A processor without a task leaves its own stack, and is back there
    // once its task is removed and it may take no other, or once it is to run
    // no task and leaves its one for kOwnStack.
    const i32 from = sched_.current();
    const bool leaves = next_id == kOwnStack;
    const bool takes = next_id >= 0 && from != next_id &&
                       sched_.slot(static_cast<u32>(next_id)).state == TaskState::Ready;
    if ((from < 0 && !multi_) || (leaves ? from < 0 : !takes)) {
        return false;
    }
    Bus b(*m_);
    const u32 from_addr = from >= 0 ? tasks_[from].task_addr : 0;
    // A task that was woken while it could not run, as a suspended one is,
    // is Ready and on TaskReady already.
    const bool was_running =
        from >= 0 && sched_.slot(static_cast<u32>(from)).state == TaskState::Running;
    restart_forbid_clock(from);

    if (leaves) {
        sched_.leave();
    } else if (!sched_.switch_to(next_id)) {
        return false;
    }
    kick_cores();

    if (!store_context(from)) {
        b.stop();
    }

    if (was_running && from_addr != 0) {
        b.w8(from_addr + TC_STATE, TS_READY);
        enqueue(b, base_ + TaskReady, from_addr);
    }
    if (leaves) {
        load_context(-1);
        update_owner();
    } else {
        const u32 to_addr = tasks_[next_id].task_addr;
        if (to_addr != 0) {
            unlink_task(to_addr);
            b.w8(to_addr + TC_STATE, TS_RUN);
        }
        load_identity(b, tasks_[next_id]);
    }

    if (task_host_.slice_over != nullptr) {
        (void)task_host_.slice_over(task_host_.ctx);
    }
    if (task_host_.switch_to != nullptr) {
        const u32 own = TaskHost::kCoreContext + this_core();
        task_host_.switch_to(task_host_.ctx, from >= 0 ? static_cast<u32>(from) : own,
                             leaves ? own : static_cast<u32>(next_id));
    }

    if (from >= 0 && sched_.current() == from) {
        reap_removed();
        load_context(from);
        // Ownership follows the task now loaded, as for a new one in
        // task_main: the Forbid of the task left ends with the switch.
        update_owner();
    }
    return true;
}

bool Exec::store_context(i32 slot) {
    TaskContext& tc = context_of(slot);
    tc.cpu = m_->cpu;
    tc.run_state = m_->jit->save_run_state();
    tc.call_depth = call_depth_;
    tc.sched_busy = sched_busy_;
    tc.switch_hold = switch_hold_;
    tc.internal_calls = internal_calls_;
    tc.load_depth = load_depth_;
    tc.forbid_scopes = forbid_scopes_;
    tc.no_wait = no_wait_;
    tc.poll_nest = poll_nest_;
    Bus b(*m_);
    tc.td_nest = static_cast<u8>(b.r8(base_ + TDNestCnt));
    tc.id_nest = static_cast<u8>(b.r8(base_ + IDNestCnt));
    // Another processor that removed the task may have freed its memory.
    if (tc.task_addr != 0 && !ExecOps::removed_elsewhere(*this, slot)) {
        b.w8(tc.task_addr + TC_TDNESTCNT, tc.td_nest);
        b.w8(tc.task_addr + TC_IDNESTCNT, tc.id_nest);
    }
    return b.ok();
}

void Exec::load_context(i32 slot) {
    const TaskContext& tc = context_of(slot);
    m_->cpu = tc.cpu;
    m_->jit->restore_run_state(tc.run_state);
    call_depth_ = tc.call_depth;
    sched_busy_ = tc.sched_busy;
    switch_hold_ = tc.switch_hold;
    internal_calls_ = tc.internal_calls;
    load_depth_ = tc.load_depth;
    forbid_scopes_ = tc.forbid_scopes;
    no_wait_ = tc.no_wait;
    poll_nest_ = tc.poll_nest;
    Bus b(*m_);
    load_identity(b, tc);
}

void Exec::load_identity(Bus& b, const TaskContext& tc) {
    task_ = tc.task_addr;
    b.w32(base_ + ThisTask, task_);
    b.w8(base_ + TDNestCnt, tc.td_nest);
    b.w8(base_ + IDNestCnt, tc.id_nest);
}

void Exec::reap_removed() {
    const SchedBusy busy(*this);
    // A removed task's stack and memory go once no processor runs it or
    // stands on its stack.
    bool lost = false;
    for (i32 id = sched_.next_to_release(); id >= 0; id = sched_.next_to_release()) {
        const u32 i = static_cast<u32>(id);
        if (task_host_.destroy != nullptr) {
            task_host_.destroy(task_host_.ctx, i);
        }
        end_sleep(i);
        sched_.release(id);
        for (const TaskContext::Owned& block : tasks_[i].owned) {
            free(block.address, block.bytes);
        }
        tasks_[i].owned.clear();
        if (Program* p = find_program(tasks_[i].program)) {
            p->lost_task = true;
            lost = true;
        }
        tasks_[i].program = 0;
        tasks_[i].program_root = false;
    }
    // A program whose last task is gone is over: once all the memory the
    // tasks themselves held is back.
    for (u32 entry = 0; lost && entry < programs_.size(); ++entry) {
        Program& p = programs_[entry];
        if (p.id != 0 && p.lost_task) {
            p.lost_task = false;
            settle_program(p.id);
        }
    }
}

void Exec::remove_sem_waiter(u32 task_id, bool bids) {
    if (!bids && sched_.valid(static_cast<i32>(task_id))) {
        tasks_[task_id].kept.clear();
    }
    for (usize i = 0; i < sem_queues_.size();) {
        SemWaitQueue& q = sem_queues_[i];
        for (u32 j = 0; j < q.waiters.size();) {
            if (q.waiters[j].id == task_id && (q.waiters[j].bid != 0) == bids) {
                q.waiters.erase(j);
                if (m_ != nullptr) {
                    u32 qc = 0;
                    if (m_->mem.read16(q.addr + SS_QUEUECOUNT, qc)) {
                        m_->mem.write16(q.addr + SS_QUEUECOUNT, static_cast<u16>(qc - 1));
                    }
                }
            } else {
                ++j;
            }
        }
        if (q.waiters.empty()) {
            sem_queues_.remove(&q);
        } else {
            ++i;
        }
    }
}

bool Exec::has_sem_waiter(u32 sem_addr, u32 task_id) const {
    for (const SemWaitQueue& q : sem_queues_) {
        if (q.addr != sem_addr) {
            continue;
        }
        for (const SemWaitQueue::Waiter& waiter : q.waiters) {
            if (waiter.id == task_id && waiter.bid == 0) {
                return true;
            }
        }
    }
    return false;
}

Exec::SemWaitQueue* Exec::sem_queue(u32 sem_addr, bool create) {
    SemWaitQueue* q = sem_queues_.find_if(
        [sem_addr](const SemWaitQueue& queue) { return queue.addr == sem_addr; });
    if (q != nullptr || !create) {
        return q;
    }
    q = sem_queues_.add();
    if (q == nullptr) {
        return nullptr;
    }
    q->addr = sem_addr;
    return q;
}

// --- the locks of the system's libraries ---------------------------------

void Exec::watch_semaphore(u32 sem) {
    if (m_ == nullptr) {
        return;
    }
    const u32 at = native::guest_address(*m_, sem);
    if (at == 0) {
        return;
    }
    const auto place = std::lower_bound(watched_.begin(), watched_.end(), at);
    if (place == watched_.end() || *place != at) {
        watched_.insert(place, at);
    }
    Bus b(*m_);
    ExecOps::init_semaphore(*this, b, at);
}

void Exec::unwatch_semaphore(u32 sem) {
    if (m_ == nullptr) {
        return;
    }
    const u32 at = native::guest_address(*m_, sem);
    const auto place = std::lower_bound(watched_.begin(), watched_.end(), at);
    if (place == watched_.end() || *place != at) {
        return;
    }
    watched_.erase(place);
    std::erase_if(holds_, [at](const Hold& h) { return h.sem == at; });
    // What is left of it in memory is no semaphore to lock, and nobody
    // holds it, so that a late release writes nothing.
    m_->mem.write8(at + LN_TYPE, 0);
    m_->mem.write16(at + SS_NESTCOUNT, 0);
    m_->mem.write32(at + SS_OWNER, 0);
    ExecOps::abandon_waiters(*this, at);
}

bool Exec::semaphore_watched(u32 sem) const {
    return m_ != nullptr && std::binary_search(watched_.begin(), watched_.end(),
                                               native::guest_address(*m_, sem));
}

bool Exec::lockable(u32 sem) const {
    if (m_ == nullptr) {
        return false;
    }
    const u32 at = native::guest_address(*m_, sem);
    u32 type = 0;
    return at != 0 && (semaphore_watched(at) ||
                       (m_->mem.read8(at + LN_TYPE, type) && type == NT_SIGNALSEM));
}

bool Exec::holds_semaphore(u32 sem) const {
    if (m_ == nullptr) {
        return false;
    }
    const u32 at = native::guest_address(*m_, sem);
    const u32 task = native::guest_address(*m_, task_);
    if (std::any_of(holds_.begin(), holds_.end(),
                    [&](const Hold& h) { return h.sem == at && h.task == task; })) {
        return true;
    }
    // One exec does not watch names its exclusive owner.
    u32 nest = 0;
    u32 owner = 0;
    return task_runs() && !semaphore_watched(at) &&
           m_->mem.read16(at + SS_NESTCOUNT, nest) && static_cast<i16>(nest) > 0 &&
           m_->mem.read32(at + SS_OWNER, owner) &&
           native::guest_address(*m_, owner) == task;
}

bool Exec::semaphore_free(u32 sem) const {
    u32 nest = 0;
    return m_ != nullptr &&
           m_->mem.read16(native::guest_address(*m_, sem) + SS_NESTCOUNT, nest) &&
           static_cast<i16>(nest) <= 0;
}

bool Exec::may_wait() const {
    if (m_ == nullptr || task_ == 0 || task_host_.switch_to == nullptr || sched_busy_ != 0 ||
        switch_hold_ != 0 || no_wait_ != 0 || poll_nest_.active || native::run_ended(*m_)) {
        return false;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    return s.state == TaskState::Running && !s.suspended;
}

bool Exec::obtain_semaphore(u32 sem, bool shared, std::vector<u32>* kept) {
    if (m_ == nullptr || leave_if_removed()) {
        return false;
    }
    if (!task_runs()) {
        return try_semaphore(sem, shared) != SemaphoreTake::Busy;
    }
    Bus b(*m_);
    return ExecOps::obtain_semaphore(*this, b, sem, shared, false, kept);
}

bool Exec::attempt_semaphore(u32 sem, bool shared) {
    if (m_ == nullptr || leave_if_removed()) {
        return false;
    }
    if (!task_runs()) {
        return try_semaphore(sem, shared) != SemaphoreTake::Busy;
    }
    Bus b(*m_);
    return ExecOps::attempt_semaphore(*this, b, sem, shared) != 0;
}

SemaphoreTake Exec::try_semaphore(u32 sem, bool shared) {
    if (m_ == nullptr) {
        return SemaphoreTake::Busy;
    }
    const i32 cur = sched_.current();
    if (task_runs()) {
        return attempt_semaphore(sem, shared) ? SemaphoreTake::Held : SemaphoreTake::Busy;
    }
    // On a processor's own stack no task holds anything; before the first
    // task, whatever holds one without an owner is this code.
    const u32 at = native::guest_address(*m_, sem);
    u32 nest = 0;
    u32 owner = 0;
    const bool open = m_->mem.read16(at + SS_NESTCOUNT, nest) &&
                      m_->mem.read32(at + SS_OWNER, owner) &&
                      (static_cast<i16>(nest) <= 0 || (cur >= 0 && owner == 0));
    return open ? SemaphoreTake::Open : SemaphoreTake::Busy;
}

SemaphoreTake Exec::lock_semaphore(u32 sem, bool shared, std::vector<u32>* kept) {
    const SemaphoreTake tried = try_semaphore(sem, shared);
    if (tried != SemaphoreTake::Busy || !may_wait() || leave_if_removed()) {
        return tried;
    }
    // Outside any run, an exit left for the caller to report stays, and a wait
    // that ends a run has none to end.
    CpuState& cpu = m_->cpu;
    const bool outside = m_->jit->run_depth() == 0;
    const CpuState before = cpu;
    if (outside) {
        cpu.exit = ExitReason::None;
    }
    Bus b(*m_);
    const bool got = ExecOps::obtain_semaphore(*this, b, sem, shared, false, kept);
    if (outside) {
        cpu.exit = before.exit;
        cpu.pc = before.pc;
        cpu.trap_number = before.trap_number;
        cpu.fault_addr = before.fault_addr;
    }
    return got ? SemaphoreTake::Held : SemaphoreTake::Busy;
}

void Exec::release_semaphore(u32 sem) {
    if (m_ == nullptr || leave_if_removed() || !holds_semaphore(sem)) {
        return;
    }
    Bus b(*m_);
    ExecOps::release_semaphore(*this, b, sem);
}

void Exec::release_program_locks(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id >= 0 && tasks_[id].program_root) {
        remove_sem_waiter(static_cast<u32>(id), true);
        release_holds(native::guest_address(*m_, tasks_[id].task_addr), tasks_[id].program);
    }
}

u32 Exec::program_of(u32 task) const {
    const i32 id = m_ != nullptr ? slot_of(native::guest_address(*m_, task)) : -1;
    return id >= 0 ? tasks_[id].program : 0;
}

bool Exec::task_ends_program(u32 task) const {
    const i32 id = m_ != nullptr ? slot_of(native::guest_address(*m_, task)) : -1;
    if (id < 0 || !tasks_[id].program_root) {
        return false;
    }
    const i32 entry = program_index_.find(tasks_[id].program);
    return entry < 0 || !programs_[static_cast<u32>(entry)].detached;
}

void Exec::note_hold(u32 sem, u32 task, u32 program) {
    if (!semaphore_watched(sem)) {
        return;
    }
    for (Hold& h : holds_) {
        if (h.sem == sem && h.task == task && h.program == program) {
            ++h.count;
            return;
        }
    }
    holds_.push_back(Hold{sem, task, program, 1});
}

// The latest taken goes first, as nested holds do. A task that gives back a
// shared hold another took ends one of those instead, so that no more holds
// are counted than the semaphore has.
void Exec::drop_hold(u32 sem, u32 task) {
    auto h = std::find_if(holds_.rbegin(), holds_.rend(), [&](const Hold& hold) {
        return hold.sem == sem && hold.task == task;
    });
    if (h == holds_.rend()) {
        h = std::find_if(holds_.rbegin(), holds_.rend(),
                         [sem](const Hold& hold) { return hold.sem == sem; });
    }
    if (h != holds_.rend() && --h->count == 0) {
        holds_.erase(std::next(h).base());
    }
}

void Exec::wake_on_release(u32 task, u32 mask) {
    release_wake_task_ = m_ != nullptr ? native::guest_address(*m_, task) : 0;
    release_wake_mask_ = mask;
}

void Exec::release_holds(u32 task, u32 program) {
    if (m_ == nullptr || task == 0) {
        return;
    }
    bool released = false;
    for (;;) {
        const auto held = std::find_if(holds_.begin(), holds_.end(), [&](const Hold& h) {
            return h.task == task && (program == 0 || h.program == program);
        });
        if (held == holds_.end()) {
            break;
        }
        const Hold h = *held;
        holds_.erase(held);
        Bus b(*m_);
        for (u32 i = 0; i < h.count; ++i) {
            const u32 owner = native::guest_address(*m_, b.r32(h.sem + SS_OWNER));
            if (static_cast<i16>(b.r16(h.sem + SS_NESTCOUNT)) <= 0 ||
                (owner != task && owner != 0) || !b.ok()) {
                break;
            }
            ExecOps::pass_semaphore_on(*this, b, h.sem);
            released = true;
        }
    }
    if (released) {
        LogLine().text("exec: released locks the task at ").hex(task).text(" left held").send();
    }
}

void Exec::forget_semaphores(u32 lo, u32 hi) {
    for (;;) {
        const auto at = std::lower_bound(watched_.begin(), watched_.end(), lo);
        if (at == watched_.end() || *at >= hi) {
            return;
        }
        unwatch_semaphore(*at);
    }
}

void Exec::task_main(u32 id) {
    if (m_ == nullptr) {
        return;
    }
    if (id >= TaskHost::kCoreContext) {
        // The processor's own stack, which holds the lock and is loaded.
        if (multi_ && id == TaskHost::kCoreContext + this_core()) {
            idle_loop();
        }
        return;
    }
    if (id >= tasks_.size()) {
        return;
    }
    reap_removed();
    load_context(static_cast<i32>(id));
    update_owner();

    char name[kMaxName];
    if (tasks_[id].native_body != nullptr) {
        void (*body)(void*) = tasks_[id].native_body;
        void* arg = tasks_[id].native_arg;
        tasks_[id].native_body = nullptr;
        tasks_[id].native_arg = nullptr;
        body(arg);
        if (!ExecOps::removed_elsewhere(*this, static_cast<i32>(id))) {
            read_task_name(*m_, task_, name);
            LogLine().text("exec: task ").text(name).text(" ended").send();
        }
    } else if (const ExitReason why = m_->jit->run(tasks_[id].budget);
               !ExecOps::removed_elsewhere(*this, static_cast<i32>(id))) {
        read_task_name(*m_, task_, name);
        LogLine().text("exec: task ").text(name).text(" ended with ")
            .text(m68k::exit_reason_name(why)).send();
        // A task that crashed cannot answer the boot task's command that
        // started it, which may wait for it for good: Ctrl+C, which ends the
        // boot task's Wait, tells that command to give up. Other tasks, the
        // Workbench's among them, see crashed children for themselves.
        const bool crashed = why != ExitReason::None && why != ExitReason::Halt &&
                             why != ExitReason::Returned && why != ExitReason::Break &&
                             why != ExitReason::Stopped;
        if (crashed) {
            LogLine().text("exec: task ").text(name).text(" stopped at pc=").hex(m_->cpu.pc).send();
        }
        const u32 boot_task = tasks_[0].task_addr;
        if (crashed && boot_task != 0 && tasks_[id].parent == boot_task) {
            signal_task(tasks_[id].parent, SIGBREAKF_CTRL_C);
        }
    }
    m_->cpu.exit = ExitReason::None;
    Bus eb(*m_);
    ExecOps::rem_task_id(*this, eb, static_cast<i32>(id));
}

// --- several processors -------------------------------------------------

u32 Exec::this_core() const {
    return multi_ ? task_host_.core(task_host_.ctx) : 0;
}

void Exec::enter_core() {
    if (!multi_) {
        return;
    }
    (void)acquire_core();  // no task yet
    idle_loop();
}

void Exec::idle_loop() {
    while (sched_.current() < 0) {
        const SchedBusy busy(*this);
        // A removed task the processor just left for this stack goes now.
        reap_removed();
        // What a poll's code left behind ends with it.
        m_->cpu.exit = ExitReason::None;
        m_->mem.write8(base_ + TDNestCnt, 0xFF);
        m_->mem.write8(base_ + IDNestCnt, 0xFF);
        expire_timers();
        const i32 next = sched_.pick_next();
        if (next >= 0 && switch_to_task(next)) {
            continue;
        }
        const bool input = ExecOps::poll_idle(*this);
        expire_timers();
        const bool timer_pending = task_host_.now_us != nullptr && has_pending_timers();
        // A processor that is to run no task cannot tell: its pick is none
        // whatever is ready.
        if (!input && !timer_pending && sched_.allows(this_core()) && sched_.pick_next() < 0 &&
            !others_may_run()) {
            ExecOps::note_every_task_waits(*this);
            Bus b(*m_);
            ExecOps::wake_boot_task(*this, b);
            if (boot_elsewhere()) {
                evict(static_cast<u32>(core_elsewhere(0)));
            }
        }
    }
}

void Exec::leave_removed(i32 slot) {
    sched_.leave();
    load_context(-1);
    update_owner();
    kick_cores();
    task_host_.switch_to(task_host_.ctx, static_cast<u32>(slot),
                         TaskHost::kCoreContext + this_core());
}

bool Exec::idle_unlocked() {
    if (!multi_) {
        return false;
    }
    const SchedBusy busy(*this);
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    Bus b(*m_);
    if (abandon_if_removed(b)) {
        return true;
    }
    if (!must_leave()) {
        queue_current(b);
        (void)idle_core(false);
        run_rescue();  // a request the halt ended for
        // The halted processors leave the timers to those that go on.
        expire_timers();
        if (abandon_if_removed(b)) {
            return true;
        }
        if (sched_.slot(static_cast<u32>(cur)).suspended) {
            hold_while_suspended(false);
        }
        if (!must_leave()) {
            resume_current(b);
            return true;
        }
    }
    // Back once the first processor picks the task.
    (void)switch_to_task(kOwnStack);
    return true;
}

// Adds to a counter that only the lock's holder writes and others read.
static void count_up(u64& counter, u64 by) {
    __atomic_store_n(&counter, counter + by, __ATOMIC_RELAXED);
}

void Exec::lock_core() {
    const u32 core = this_core();
    if (!task_host_.lock->try_lock(core)) {
        const u64 from = now_us();
        wait_for_lock(core, from);
        const u64 waited = now_us() - from;
        count_up(lock_stats_.waits, 1);
        count_up(lock_stats_.waited_us, waited);
        if (waited > lock_stats_.longest_us) {
            __atomic_store_n(&lock_stats_.longest_us, waited, __ATOMIC_RELAXED);
        }
    }
    count_up(lock_stats_.takes, 1);
}

// A holder is soon done as a rule, and an owner is not: a processor looks for
// the lock a short while unless another owns it, and then halts, so that it
// takes no time of the host's. Woken by a release that named it, it looks as
// long again, as the lock may soon be let go once more. One that has waited
// long has a turn.
void Exec::wait_for_lock(u32 core, u64 from) {
    LibraryLock<>& lock = *task_host_.lock;
    __atomic_fetch_or(&waiting_, 1u << core, __ATOMIC_RELAXED);
    u64 looking_from = from;
    do {
        const u64 now = now_us();
        if (now - from >= kTurnAfterUs) {
            lock.give_turn(core);
        }
        if (task_host_.park == nullptr ||
            (now - looking_from < kLookUs && !lock.owned_elsewhere(core))) {
            task_host_.relax(task_host_.ctx);
        } else if (lock.note_waiter(core)) {
            task_host_.park(task_host_.ctx, core);
            if (!lock.noted(core)) {
                looking_from = now_us();
            }
        }
    } while (!lock.try_lock(core));
    __atomic_fetch_and(&waiting_, ~(1u << core), __ATOMIC_RELAXED);
}

void Exec::unlock_core() {
    const u32 next = task_host_.lock->unlock();
    if (next != LibraryLock<>::kNobody) {
        task_host_.kick(task_host_.ctx, next);
    }
}

bool Exec::waits_for_lock(u32 core) const {
    return (__atomic_load_n(&waiting_, __ATOMIC_RELAXED) >> core & 1u) != 0;
}

Exec::LockStats Exec::lock_stats() const {
    return {__atomic_load_n(&lock_stats_.takes, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.waits, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.waited_us, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.longest_us, __ATOMIC_RELAXED)};
}

void Exec::let_others_in() {
    if (!multi_ || __atomic_load_n(&waiting_, __ATOMIC_RELAXED) == 0) {
        return;
    }
    // One that halts for the lock takes a while to wake: it has a turn, so
    // that the lock stays its to take.
    task_host_.lock->give_waiter_turn();
    release_core();
    // The lock has no queue: taken back at once, it would be gone again before
    // a processor that looks for it saw it free.
    for (u32 turn = 0; turn < kLetInTurns && !task_host_.lock->held() &&
                       __atomic_load_n(&waiting_, __ATOMIC_RELAXED) != 0;
         ++turn) {
        task_host_.relax(task_host_.ctx);
    }
    (void)acquire_core();
}

void Exec::release_core() {
    // A Task that cannot be written leaves the saved context whole.
    (void)store_context(sched_.current());
    sched_.unbind();
    unlock_core();
}

bool Exec::acquire_core() {
    lock_core();
    sched_.bind(this_core());
    const i32 cur = sched_.current();
    load_context(cur);
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state == TaskState::Removed) {
        return false;
    }
    update_owner();
    return true;
}

bool Exec::may_release() const {
    return switch_hold_ == 0 && sched_busy_ == 0 &&
           ((!forbidden() && forbid_scopes_ == 0) || task_host_.lock->owned_by(this_core()));
}

void Exec::nest_changed() {
    if (nest_count(TDNestCnt) < 0) {
        restart_forbid_clock(sched_.current());
    }
    (void)pass_forbid_gates(GateAt::InlineStore);
    update_owner();
    if (!forbidden() && sched_.should_switch_now()) {
        pending_switch() = true;
        m_->jit->request_resched(this_core());
    }
    kick_cores();
}

i8 Exec::nest_count(u32 field) const {
    u32 count = 0xFF;
    m_->mem.read8(base_ + field, count);
    return static_cast<i8>(count);
}

// A running task keeps the others out under Forbid, Disable and a library
// call made as under Forbid. A suspended one does so only while held where it
// was preempted in a patch run, which no other task may come into. The code of
// a poll or a timer expiry does while it holds a nest count above what the
// poll found, whether a task runs, waits or there is none.
bool Exec::keeps_others_out() const {
    if (poll_nest_.active && (nest_count(TDNestCnt) > poll_nest_.td ||
                              nest_count(IDNestCnt) > poll_nest_.id)) {
        return true;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    if (s.suspended) {
        return tasks_[cur].held_in_patch && s.state != TaskState::Waiting &&
               s.state != TaskState::Removed;
    }
    if (s.state != TaskState::Running) {
        return false;
    }
    // A Forbid that waits for a gated list's writer is not in force yet.
    return forbid_scopes_ != 0 ||
           (forbidden() && (!tasks_[cur].forbid_gated || nest_count(IDNestCnt) >= 0));
}

void Exec::update_owner() {
    if (!multi_) {
        return;
    }
    const u32 core = this_core();
    const bool want = keeps_others_out();
    if (want == task_host_.lock->owned_by(core)) {
        return;
    }
    if (want) {
        (void)task_host_.lock->claim(core);
        m_->jit->pause_world();
        list_tasks_elsewhere(true);
    } else {
        list_tasks_elsewhere(false);
        (void)task_host_.lock->disclaim(core);
    }
}

bool Exec::add_forbid_gate(const ForbidGate& gate) {
    if (gate.semaphores == nullptr) {
        return false;
    }
    for (u32 i = 0; i < forbid_gate_count_; ++i) {
        if (forbid_gates_[i].semaphores == gate.semaphores && forbid_gates_[i].ctx == gate.ctx) {
            forbid_gates_[i] = gate;
            return true;
        }
    }
    if (forbid_gate_count_ == kForbidGates) {
        return false;
    }
    forbid_gates_[forbid_gate_count_++] = gate;
    return true;
}

void Exec::remove_forbid_gate(void* ctx) {
    u32 kept = 0;
    for (u32 i = 0; i < forbid_gate_count_; ++i) {
        if (forbid_gates_[i].ctx != ctx) {
            forbid_gates_[kept++] = forbid_gates_[i];
        }
    }
    for (u32 i = kept; i < forbid_gate_count_; ++i) {
        forbid_gates_[i] = ForbidGate{};
    }
    forbid_gate_count_ = kept;
}

bool Exec::semaphore_state(u32 sem, i16& nest, u32& owner) const {
    const u32 at = native::guest_address(*m_, sem);
    u32 count = 0;
    u32 raw = 0;
    if (at == 0 || !m_->mem.read16(at + SS_NESTCOUNT, count) ||
        !m_->mem.read32(at + SS_OWNER, raw)) {
        return false;
    }
    nest = static_cast<i16>(count);
    owner = native::guest_address(*m_, raw);
    return true;
}

u32 Exec::gated_writer(const char** list) const {
    const u32 self = native::guest_address(*m_, task_);
    for (u32 g = 0; g < forbid_gate_count_; ++g) {
        const ForbidGate& gate = forbid_gates_[g];
        u32 semaphores[kGateSemaphores];
        const u32 count = std::min(gate.semaphores(gate.ctx, semaphores, kGateSemaphores),
                                   kGateSemaphores);
        for (u32 i = 0; i < count; ++i) {
            i16 nest = 0;
            u32 owner = 0;
            if (!semaphore_state(semaphores[i], nest, owner) ||
                !forbid_gate::held_for_writing_by_other(nest, owner, self)) {
                continue;
            }
            const i32 id = slot_of(owner);
            if (id < 0) {
                continue;
            }
            const Scheduler::Slot& s = sched_.slot(static_cast<u32>(id));
            if (forbid_gate::keeps_forbid_back(
                    s.state == TaskState::Running || s.state == TaskState::Ready, s.suspended,
                    owner == gate_given_up_)) {
                if (list != nullptr) {
                    *list = gate.list != nullptr ? gate.list : "a list";
                }
                return owner;
            }
        }
    }
    return 0;
}

bool Exec::tasks_on_one_core() const {
    return multi_ && (one_core() || cores() <= 1);
}

bool Exec::holds_gated_list(u32 task) const {
    for (u32 g = 0; g < forbid_gate_count_; ++g) {
        const ForbidGate& gate = forbid_gates_[g];
        u32 semaphores[kGateSemaphores];
        const u32 count = std::min(gate.semaphores(gate.ctx, semaphores, kGateSemaphores),
                                   kGateSemaphores);
        for (u32 i = 0; i < count; ++i) {
            i16 nest = 0;
            u32 owner = 0;
            if (semaphore_state(semaphores[i], nest, owner) && nest > 0 && owner == task) {
                return true;
            }
        }
    }
    return false;
}

bool Exec::in_open_run(bool inline_store) const {
    if (!inline_store) {
        return at_open_native();
    }
    const m68k::Jit::RunState state = m_->jit->save_run_state();
    return state.run_depth > 0 && state.open;
}

// The look and the claim of update_owner that follows are under one hold of
// the lock: a writer takes a list's semaphore only in a call, which needs it.
// With tasks on one processor alone a writer that is Ready can go on only on
// this one: it is handed the processor, which it keeps from every task until
// it lets go (see gate_hold). That switch waits for the preempt hook of the
// task's open run, before its next instruction, where it may be switched
// from. Only the task's own code in an open run waits: what a native runs in
// a closed one, as a hook, a BOOPSI dispatcher or a BeginIO, keeps the lock
// that native holds. The clock bounds the wait; one that reads 0 has no
// rate, as the kernel's when it could not measure the processor's counter,
// or a host without one, and would let the wait go on for good: then no
// Forbid waits.
bool Exec::pass_forbid_gates(GateAt at) {
    const i32 cur = sched_.current();
    if (cur < 0 || m_ == nullptr) {
        return true;
    }
    // At the preempt hook, maybe_preempt's own hold of the scheduler counts.
    const u32 busy = at == GateAt::PreemptHook ? 1 : 0;
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    if (!multi_ || forbid_gate_count_ == 0 || task_ == 0 || nest_count(TDNestCnt) < 0 ||
        nest_count(IDNestCnt) >= 0 || forbid_scopes_ != 0 || poll_nest_.active ||
        switch_hold_ != 0 || sched_busy_ != busy || no_wait_ != 0 ||
        task_host_.lock->owned_by(this_core()) || now_us() == 0 ||
        (at != GateAt::PreemptHook && !in_open_run(at == GateAt::InlineStore)) ||
        s.state != TaskState::Running || s.suspended) {
        tasks_[cur].forbid_gated = false;
        return true;
    }
    forget_given_up();
    const char* list = nullptr;
    u32 writer = gated_writer(&list);
    // Only the time with the lock free counts: while another task's Forbid
    // keeps it, the writer cannot go on either. The time a writer has the
    // processor this one handed it counts from the first time it had it.
    u64 waited = 0;
    u32 handed = 0;
    const u32 me = this_core();
    tasks_[cur].forbid_gated = writer != 0;
    for (;;) {
        const u64 held = writer != 0 && writer == gate_handoff_ ? now_us() - gate_handoff_us_ : 0;
        const forbid_gate::Step step =
            forbid_gate::next_step(writer != 0, waited + held, kForbidGateUs);
        if (step == forbid_gate::Step::Pass) {
            break;
        }
        if (step == forbid_gate::Step::GiveUp) {
            give_up_on(writer, list);
            break;
        }
        const i32 id = slot_of(writer);
        if (tasks_on_one_core() && id >= 0 &&
            sched_.slot(static_cast<u32>(id)).state == TaskState::Ready &&
            sched_.may_take_now(id)) {
            if (at != GateAt::PreemptHook) {
                return true;
            }
            if (gate_handoff_ != writer) {
                gate_handoff_ = writer;
                gate_handoff_us_ = now_us();
                gate_handoff_list_ = list;
            }
            handed = writer;
            if (switch_to_task(id)) {
                if (ExecOps::removed_elsewhere(*this, cur)) {
                    tasks_[cur].forbid_gated = false;
                    end_run(*m_, ExitReason::Stopped);
                    return false;
                }
                writer = gated_writer(&list);
                continue;
            }
        }
        // As in let_others_in: one that halts for the lock, as the writer
        // on its way to let go, has a turn, and the lock stays free until a
        // waiting processor took it.
        if (__atomic_load_n(&waiting_, __ATOMIC_RELAXED) != 0) {
            task_host_.lock->give_waiter_turn();
        }
        // Read under the lock: the release of the list that kicks this
        // processor comes after it.
        const u32 seen = kicks_[me];
        gate_waiters_ |= 1u << me;
        const u64 freed = now_us();
        release_core();
        (void)task_host_.halt(task_host_.ctx, &kicks_[me], seen);
        const u64 now = now_us();
        waited += now > freed ? now - freed : 0;
        if (!acquire_core()) {
            gate_waiters_ &= ~(1u << me);
            tasks_[cur].forbid_gated = false;
            if (at == GateAt::Call) {
                Bus b(*m_);
                (void)abandon_if_removed(b);
            } else {
                end_run(*m_, ExitReason::Stopped);
            }
            return false;
        }
        gate_waiters_ &= ~(1u << me);
        writer = gated_writer(&list);
    }
    tasks_[cur].forbid_gated = false;
    if (handed != 0 && handed == gate_handoff_) {
        gate_handoff_ = 0;
    }
    return true;
}

// The writer keeps its processor from every task only while a Forbid that
// handed it over waits, and for kForbidGateUs at most, after which the
// Forbid gives up on it.
Exec::GateHold Exec::gate_hold() {
    if (!tasks_on_one_core() || forbid_gate_count_ == 0 || m_ == nullptr || task_ == 0) {
        return GateHold::None;
    }
    const u32 self = native::guest_address(*m_, task_);
    if (!holds_gated_list(self)) {
        if (gate_handoff_ == self) {
            gate_handoff_ = 0;
        }
        return GateHold::None;
    }
    if (gate_handoff_ == self && now_us() - gate_handoff_us_ >= kForbidGateUs) {
        gate_handoff_ = 0;
        give_up_on(self, gate_handoff_list_);
    }
    if (gate_given_up_ == self) {
        return GateHold::None;
    }
    return gate_handoff_ == self ? GateHold::All : GateHold::OwnPriority;
}

void Exec::give_up_on(u32 writer, const char* list) {
    gate_given_up_ = writer;
    if (writer == gate_logged_) {
        return;
    }
    gate_logged_ = writer;
    TaskInfo info;
    const i32 id = slot_of(writer);
    const bool named = id >= 0 && task_info(static_cast<u32>(id), info);
    LogLine().text("exec: Forbid went ahead while ")
        .text(named ? info.name : "a task").text(" still wrote ")
        .text(list != nullptr ? list : "a list").send();
}

// A writer given up on once is waited for again only after it let go of
// every gated list, not while it merely waits or another writer comes first.
void Exec::forget_given_up() {
    if (gate_given_up_ != 0 && !holds_gated_list(gate_given_up_)) {
        gate_given_up_ = 0;
    }
}

void Exec::kick_core(u32 core) {
    __atomic_add_fetch(&kicks_[core], 1, __ATOMIC_RELEASE);
    idle_cores_ &= ~(1u << core);
    task_host_.kick(task_host_.ctx, core);
}

void Exec::evict(u32 core) {
    m_->jit->request_resched(core);
    kick_core(core);
}

void Exec::kick_cores() {
    if (!multi_) {
        return;
    }
    const u32 me = this_core();
    const u32 count = cores();
    const auto idle = [&](u32 core) { return (idle_cores_ >> core & 1u) != 0; };
    // A Ready task only one processor may take wakes that one; for each of
    // the others an idle processor wakes, one that would take it.
    const i32 top = sched_.top_priority();
    u32 open = 0;
    sched_.for_each_ready([&](u32, const Scheduler::Slot& s) {
        if (s.suspended || s.priority < top) {
            return;
        }
        const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
        if (claim < 0) {
            ++open;
        } else if (static_cast<u32>(claim) != me && idle(static_cast<u32>(claim))) {
            kick_core(static_cast<u32>(claim));
        }
    });
    for (u32 core = 0; core < count && open != 0; ++core) {
        if (core != me && idle(core) && (keeping_cores_ >> core & 1u) == 0 &&
            sched_.allows(core)) {
            kick_core(core);
            --open;
        }
    }
    // A processor whose task has to give way does so at once.
    for (u32 core = 0; core < count; ++core) {
        sched_.bind(core);
        const i32 cur = sched_.current();
        if (cur >= 0 && sched_.slot(static_cast<u32>(cur)).core == static_cast<i8>(core) &&
            sched_.should_switch_now()) {
            pending_switch_[core] = true;
            if (core != me) {
                evict(core);
            }
        }
    }
    sched_.bind(me);
}

u32 Exec::cores() const {
    return multi_ ? std::min(task_host_.core_count(task_host_.ctx), Scheduler::kMaxCores) : 1;
}

void Exec::use_one_core(bool one) {
    if (!multi_ || one == one_core()) {
        return;
    }
    sched_.limit_cores(one ? 1 : Scheduler::kMaxCores);
    LogLine().text(one ? "exec: tasks run on core 0 only" : "exec: tasks run on all cores").send();
    // Each of the others looks again, at its next block or out of its halt.
    for (u32 core = 1; one && core < cores(); ++core) {
        evict(core);
    }
    kick_cores();
}

void Exec::follow_off_first() {
    const u32 wanted = __atomic_load_n(&off_first_wanted_, __ATOMIC_ACQUIRE);
    if (wanted == off_first_told_) {
        return;
    }
    off_first_told_ = wanted;
    sched_.keep_off_first(wanted != 0 && multi_ && cores() > 1 ? sched_.find(wanted) : -1);
    // The first processor, should it run the task, leaves it at its next
    // look, and an idle one wakes for it.
    kick_cores();
}

bool Exec::must_leave() const {
    const i32 cur = sched_.current();
    return multi_ && cur >= 0 && !sched_.allows_task(cur, this_core());
}

i32 Exec::next_task() const {
    return must_leave() ? kOwnStack : sched_.pick_next();
}

i32 Exec::core_elsewhere(i32 slot) const {
    if (!multi_) {
        return -1;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(slot));
    const i32 core = s.core >= 0 ? s.core : s.stack_core;
    return core == static_cast<i32>(this_core()) ? -1 : core;
}

bool Exec::idle_core(bool may_switch) {
    const u32 me = this_core();
    sched_.park();
    update_owner();  // blocking gives it up
    kick_cores();
    // Read under the lock: a later kick finds this processor halting.
    const u32 seen = kicks_[me];
    idle_cores_ |= 1u << me;
    keeping_cores_ = (keeping_cores_ & ~(1u << me)) | (may_switch ? 0u : 1u << me);
    // The first processor polls the devices and looks after the timers, and
    // whatever wakes a task for another kicks it. An owner keeps the others
    // out, so only it can carry out what is asked of it meanwhile. One that
    // keeps its task may resume it itself, which kicks nobody.
    const bool stays = may_switch && me != 0 && !task_host_.lock->owned_by(me);
    // The first processor's tick keeps the devices and the display going;
    // it comes slow only while every processor waits and none of that is
    // needed before the slow tick.
    const u32 all = cores() >= 32 ? ~0u : (1u << cores()) - 1;
    const bool all_idle = ((idle_cores_ | (1u << me)) & all) == all;
    const bool slowed = task_host_.slow_tick != nullptr &&
        (stays || (me == 0 && task_host_.may_slow_first != nullptr &&
                   task_host_.may_slow_first(task_host_.ctx, all_idle)));
    release_core();
    if (slowed) {
        task_host_.slow_tick(task_host_.ctx, true);
    }
    bool input = false;
    do {
        input = task_host_.halt(task_host_.ctx, &kicks_[me], seen);
        // With no input to come, every processor looks whether every task
        // waits.
    } while (stays && input && __atomic_load_n(&kicks_[me], __ATOMIC_ACQUIRE) == seen);
    if (slowed) {
        task_host_.slow_tick(task_host_.ctx, false);
    }
    (void)acquire_core();
    idle_cores_ &= ~(1u << me);
    return input;
}

bool Exec::others_may_run() const {
    if (!multi_) {
        return false;
    }
    if (sched_.running_elsewhere()) {
        return true;
    }
    const i32 me = static_cast<i32>(this_core());
    return sched_.find_ready([&](u32, const Scheduler::Slot& s) {
        const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
        return !s.suspended && claim >= 0 && claim != me;
    }) >= 0;
}

bool Exec::boot_elsewhere() const {
    if (!multi_) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(0);
    const i32 me = static_cast<i32>(this_core());
    return (s.core >= 0 && s.core != me) || (s.stack_core >= 0 && s.stack_core != me) ||
           (s.start_core >= 0 && s.start_core != me);
}

bool Exec::leave_if_removed() {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_busy_ != 0 || !tasks_[cur].removed_by_other) {
        return false;
    }
    Bus b(*m_);
    return abandon_if_removed(b);
}

bool Exec::abandon_if_removed(Bus& b) {
    const i32 cur = sched_.current();
    if (!ExecOps::removed_elsewhere(*this, cur)) {
        return false;
    }
    ExecOps::switch_away_after_block(*this, b, cur, tasks_[cur].task_addr, true);
    // Back only from a host whose switch returns.
    end_run(*m_, ExitReason::Stopped);
    b.stop();
    return true;
}

void Exec::queue_current(Bus& b) {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
        return;
    }
    const u32 addr = tasks_[cur].task_addr;
    if (addr != 0) {
        b.w8(addr + TC_STATE, TS_READY);
        enqueue(b, base_ + TaskReady, addr);
    }
}

void Exec::resume_current(Bus& b) {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Ready) {
        return;
    }
    const u32 addr = tasks_[cur].task_addr;
    if (addr != 0) {
        unlink_task(addr);
        b.w8(addr + TC_STATE, TS_RUN);
    }
    // A task still suspended goes on only until it looks again.
    const bool suspended = sched_.slot(static_cast<u32>(cur)).suspended;
    sched_.resume(cur);
    (void)sched_.switch_to(cur);
    if (suspended) {
        sched_.suspend(cur);
    }
    kick_cores();
    update_owner();
}

void Exec::give_way() {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
        return;
    }
    Bus b(*m_);
    queue_current(b);
    sched_.park();
    for (;;) {
        const i32 next = next_task();
        if (next == cur || m_->cpu.exit != ExitReason::None) {
            break;
        }
        if (next != kNoTask) {
            // Back here once a processor picks the task again.
            if (switch_to_task(next)) {
                return;
            }
            break;
        }
        const bool input = ExecOps::poll_idle(*this);
        if (abandon_if_removed(b)) {
            return;
        }
        if (!input && !others_may_run() && sched_.slot(static_cast<u32>(cur)).suspended) {
            break;
        }
        expire_timers();
    }
    resume_current(b);
}

bool Exec::yield_in_native() {
    const SchedBusy busy(*this);
    if (m_ == nullptr || sched_.current() < 0 || forbidden() ||
        (multi_ && forbid_scopes_ != 0)) {
        return false;
    }
    Bus gone(*m_);
    if (abandon_if_removed(gone)) {
        return false;
    }
    // Code that cannot be switched away from here keeps the lock: a poll, or
    // a patch run from outside any 68000 run.
    if (switch_hold_ == 0 && !poll_nest_.active) {
        let_others_in();
        if (abandon_if_removed(gone)) {
            return false;
        }
        // No 68000 block ends in this code, and every other task may wait: here
        // the devices are looked after, as at a preemption.
        if (poll_at_slice_end()) {
            if (abandon_if_removed(gone)) {
                return false;
            }
            if (sched_.slot(static_cast<u32>(sched_.current())).suspended) {
                hold_while_suspended(false);
            }
            // An End of this task ends its run here: the caller's work may be
            // long in reaching a 68000 block.
            if (m_->jit->stop_requested()) {
                end_run(*m_, ExitReason::Stopped);
            }
        }
    }
    expire_timers();
    if (task_host_.switch_to == nullptr) {
        return false;
    }
    const i32 next = next_task();
    if (next == kNoTask) {
        return false;
    }
    return switch_to_task(next);
}

void Exec::yield_if_ready() {
    (void)yield_in_native();
}

void Exec::end_child_tasks() {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    pending_switch() = false;
    end_sleep(0);
    tasks_[0].sleep_deadline_us = 0;
    if (multi_ && sched_.current() != 0) {
        // The boot task may be another processor's to run: it is woken to
        // take over there, not here.
        Bus b(*m_);
        const u32 boot = tasks_[0].task_addr;
        if (sched_.slot(0).state == TaskState::Waiting) {
            if (boot != 0) {
                unlink_task(boot);
                b.w8(boot + TC_STATE, TS_READY);
                b.w32(boot + TC_SIGWAIT, 0);
            }
            sched_.wake(0);
            if (boot != 0) {
                enqueue(b, base_ + TaskReady, boot);
            }
        }
        kick_cores();
        const i32 core = core_elsewhere(0);
        if (core >= 0) {
            evict(static_cast<u32>(core));
        }
    } else if (sched_.current() != 0) {
        if (sched_.slot(0).state == TaskState::Waiting) {
            if (tasks_[0].task_addr != 0) {
                Bus b(*m_);
                unlink_task(tasks_[0].task_addr);
            }
            sched_.wake(0);
        }
        if (sched_.slot(0).state == TaskState::Ready) {
            if (tasks_[0].task_addr != 0) {
                Bus b(*m_);
                unlink_task(tasks_[0].task_addr);
            }
            sched_.switch_to(0);
        }
        if (tasks_[0].task_addr != 0) {
            Bus b(*m_);
            b.w8(tasks_[0].task_addr + TC_STATE, TS_RUN);
            b.w32(tasks_[0].task_addr + TC_SIGWAIT, 0);
        }
        task_ = tasks_[0].task_addr;
        m_->mem.write32(base_ + ThisTask, task_);
    }
    end_tasks_of(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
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

void Exec::detach_tasks_of(u32 parent) {
    if (parent == 0 || leave_if_removed()) {
        return;
    }
    const i32 root = m_ != nullptr ? slot_of(native::guest_address(*m_, parent)) : -1;
    if (root >= 0 && tasks_[root].program_root) {
        if (Program* p = find_program(tasks_[root].program)) {
            p->detached = true;
        }
    }
    for (u32 i = 1; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        if (s.state != TaskState::Free && s.state != TaskState::Removed &&
            tasks_[i].parent == parent) {
            tasks_[i].detached = true;
        }
    }
}

void Exec::end_tasks_of(u32 parent) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    // Marks the tasks that the task at addr started.
    auto mark_children = [&](u32 addr) {
        for (u32 i = 1; i < sched_.size(); ++i) {
            if (tasks_[i].parent == addr) {
                tasks_[i].parent_ended = true;
            }
        }
    };
    mark_children(parent);
    // Pass after pass, for the children of the ones a pass ended.
    for (bool found = true; found;) {
        found = false;
        for (u32 i = 1; i < sched_.size(); ++i) {
            const Scheduler::Slot s = sched_.slot(i);
            if (s.state == TaskState::Free || s.state == TaskState::Removed ||
                tasks_[i].detached ||
                (!tasks_[i].parent_ended && tasks_[i].parent != parent)) {
                continue;
            }
            // A child another processor runs executes nothing more from
            // here on.
            const i32 other = core_elsewhere(static_cast<i32>(i));
            if (other >= 0) {
                m_->jit->pause_world();
            }
            end_sleep(i);
            tasks_[i].sleep_deadline_us = 0;
            char name[kMaxName];
            read_task_name(*m_, s.task_addr, name);
            LogLine().text("exec: ended task ").text(name).send();
            hide_task(i);
            bool relink = false;
            if (s.task_addr != 0) {
                Bus b(*m_);
                if (s.state == TaskState::Ready || s.state == TaskState::Waiting) {
                    relink = !unlink_task(s.task_addr);
                }
                b.w8(s.task_addr + TC_STATE, TS_REMOVED);
            }
            remove_sem_waiter(i);
            remove_sem_waiter(i, true);
            release_holds(native::guest_address(*m_, s.task_addr), 0);
            if (s.task_addr != 0) {
                drop_timer_requests_of(s.task_addr);
            }
            sched_.remove(static_cast<i32>(i));
            tasks_[i].removed_by_other = static_cast<i32>(i) != sched_.current();
            if (relink) {
                rebuild_task_lists();
            }
            if (other >= 0) {
                evict(static_cast<u32>(other));
            }
            kick_cores();
            task_ended(s.task_addr, false);
            if (s.task_addr != 0) {
                mark_children(s.task_addr);
            }
            found = true;
        }
    }
    reap_removed();
}

void Exec::reset_task_state(u32 task) {
    if (leave_if_removed()) {
        return;
    }
    i32 id = sched_.find(task);
    if (id < 0 && task == tasks_[0].task_addr) {
        id = 0;
    }
    if (id >= 0) {
        tasks_[id].td_nest = 0xFF;
        tasks_[id].id_nest = 0xFF;
    }
    if (m_ == nullptr || base_ == 0 || task == 0) {
        return;
    }
    Bus b(*m_);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    if (id >= 0 && id == sched_.current()) {
        b.w8(base_ + TDNestCnt, 0xFF);
        b.w8(base_ + IDNestCnt, 0xFF);
        update_owner();
    }
}

void Exec::reset_nest_counts() {
    reset_task_state(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
}

bool Exec::enter_nested_run() {
    // Two levels stay free, so the innermost program can still make calls
    // that go into 68000 code, such as opening a library.
    const bool by_count = call_depth_ + 2 >= kMaxCallDepth;
    if (by_count || (m_ != nullptr && host_stack_short(*m_))) {
        log_too_deep(by_count);
        return false;
    }
    ++call_depth_;
    return true;
}

void Exec::leave_nested_run() {
    if (call_depth_ > 0) {
        --call_depth_;
    }
}

bool Exec::may_open_run() const {
    return switch_hold_ == 0 && sched_busy_ == 0 && forbid_scopes_ == 0 && no_wait_ == 0 &&
           !poll_nest_.active && !forbidden();
}

}
