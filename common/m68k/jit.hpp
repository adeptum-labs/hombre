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

#include "../core_set.hpp"
#include "../per_core.hpp"
#include "../sched.hpp"
#include "../types.hpp"
#include "cpu.hpp"
#include "idle.hpp"
#include "pace.hpp"

// Translates 68000, 68020 or 68040 code (set_cpu_model) to x86-64, one block at a
// time, and runs it.
//
// A block is straight-line guest code up to a branch, jump, return, A-line
// opcode or an instruction that ends the run, or up to the block limit (64
// instructions by default). Generated code keeps the guest registers in
// CpuState and loads them per instruction. While it runs, RBX holds the
// CpuState, R12 the guest memory base, R13 the guest memory size, R15 the
// address of the instruction being run and RBP the host stack pointer to
// unwind to when an access faults. R14 keeps an address across the calls
// to the C++ helpers (BCD, ROXL/ROXR, DIVU/DIVS, CHK), which generated
// code makes from block level with the stack 16-byte aligned.
//
// On a 68000 every word and long access is checked for alignment
// (AddressError); a 68020 or 68040 reaches data at odd addresses, and the hardware
// gets such an access as the bytes and words it is made of. On both, every
// access is checked, after the address mask, for addr + size <= mem.size
// (BusError, but for a write the hardware's hooks let be lost). Either fault ends the run with fault_addr set and pc at the
// instruction, and an odd pc is an address error on both. An
// instruction fetched at or above the code limit (set_code_limit) is a bus
// error as well, though data accesses may go on past it. The condition
// codes are computed after every instruction that sets them; X is bit 4 of
// sr.
//
// Several processors may share guest memory. Each byte, word or long is one
// host access (MOVEM makes one for each register, MOVEP one for each byte),
// and TAS, BCHG, BCLR and BSET on memory each change their byte with a locked
// exchange, as CAS does its operand. CAS2, a CAS of a word or long at an odd
// address and a CAS.L across a cache line instead pause the other processors
// that share the Jit. Other instructions that read and then write memory can
// have another processor's store come between.
//
// Several processors may also share one Jit, and its translations, through a
// Jit::CoreHost. A lock of the host's covers the Jit and the machine; run()
// lets it go while it chains translated blocks. There is one ExecBase for
// all of them, so the host may name a window in it whose ThisTask and nest
// counts translated code reaches through a pointer of its processor.
//
// Exceptions are not delivered to the guest: where the processor would take
// one, the run ends with trap_number set to its vector and, for those below
// but A-line, insn_pc at the instruction.
//  - TRAP #n (Trap, vector 32 + n), TRAPV with V set (Trap, 7), CHK out
//    of bounds (Chk, 6) and division by zero (DivideByZero, 5) leave pc at
//    the next instruction, as the 68000 stacks it.
//  - Trace (Trap, 9): while T is set (68020 on: T1, or T0 on an instruction
//    that changed the flow), one instruction runs at a time and the trace
//    exception follows it with pc at the next instruction. An instruction
//    that sets T is not itself traced.
//  - Bus and address errors (2, 3), ILLEGAL and 68010+ opcodes (Illegal,
//    4), F-line opcodes (Illegal, 11), A-line opcodes without a native
//    (Unimplemented, 10) and privilege violations (Privilege, 8) leave pc
//    at the instruction.
//
// SR is plain data, but for its trace bits (above), and there is one A7. The
// S bit only decides whether the privileged instructions run: with S clear
// MOVE to SR, ANDI/ORI/EORI to SR, MOVE USP, MOVEC, MOVES, RESET, STOP and
// RTE end the run with Privilege. With S set the SR writes write SR (only
// the bits the processor has) and MOVE USP moves between An and cpu.usp,
// which A7 never sees, unless cpu.banked is set: then an SR write or RTE
// that clears S keeps A7 in cpu.ssp and takes A7 from cpu.usp
// (cpu.hpp). RESET ends the run with Reset, pc at the next
// instruction; whatever owns the machine decides what a reset does. STOP
// with S set loads SR, goes on at the next instruction and waits, halted
// when the run may halt, until an interrupt hook enters a handler. MOVE
// from SR is not privileged on the 68000, and stays so for the 68020, as
// programs written for the former use it in user mode.
//
// RTE takes the 6-byte frame of a 68000. Under a 68020 it reads the format
// and vector word at A7 + 6 first and takes the format 0 frame of 8 bytes
// or the format 2 frame of 12 bytes; any other format ends the run with
// Illegal, vector 14, at the RTE, and nothing popped. A 68040 also takes
// formats 1, 3, 4 and 7 (frame.hpp).
//
// MOVEC moves between a general register and one of the machine's control
// registers (control()); a MOVEC to CACR that sets C or CE has the translator
// check which blocks' source bytes changed and drop them, or every block
// without the code watch, before the next one runs, since the program may
// have changed code behind the watch. With cpu.banked set ISP is A7,
// the supervisor stack pointer while MOVEC runs; MSP is a register of its
// own either way, as SR keeps M as data and no exception stacks on a
// master stack. On a 68040 it is CINV and CPUSH of the instruction cache
// that have the blocks checked. Its translation registers keep what is
// written to them, but no table is ever walked: PFLUSH does nothing and PTEST
// finds every address in a page at itself. MOVES moves between a register and memory with the
// function codes ignored and the flags unchanged.
//
// The code region is one set of pages seen through two views: generated
// code is written through `write` and run from `exec`. When it is full, or
// the block table is, everything is dropped and translation starts over.
//
// A-line opcodes 0xA000 | id dispatch to natives. The block ends at the
// opcode; run() calls the native from C++, so a native may call_guest() or
// flush(), and then goes on at the instruction after the opcode (an RTS in a
// library vector). Ids 0 and 1 are Halt and Returned.
//
// With idle hooks (set_idle_hooks) an open run may halt its processor in a
// loop that only waits (idle.hpp) until something could change the
// loop's outcome. A halt consumes no blocks, so only a run with an unlimited
// budget halts.

namespace hombre::m68k {

struct CodeRegion {
    u8* write;
    const u8* exec;
    usize bytes;
};

class Jit;
struct Machine;

// Whether run() calls the block watch: only in a kernel built with
// -DHOMBRE_BOOPSI_TRACE.
#if defined(HOMBRE_BOOPSI_TRACE)
inline constexpr bool kBlockWatch = true;
#else
inline constexpr bool kBlockWatch = false;
#endif

using NativeFn = void (*)(void* ctx, Machine& m);

struct NativeSlot {
    NativeFn fn;
    void* ctx;
    const char* name;
};

// Guest address holding A-line id 0 + RTS (Halt).
constexpr u32 kHaltStub = 0x00000400;
// A-line id 1 + RTS (Returned). Both sit just past the 256-vector table.
constexpr u32 kReturnStub = 0x00000404;

// The window: kWindowBytes bytes of ExecBase from ThisTask on, which is at
// kWindowInExecBase. Each task has its own ThisTask, the first four bytes of
// it, and its own IDNestCnt and TDNestCnt, the two from kWindowNestCounts on.
constexpr u32 kWindowInExecBase = 276;
constexpr u32 kWindowBytes = 20;
constexpr u32 kWindowNestCounts = 18;

// Whether the byte at the offset in the window is one a task has of its own.
constexpr bool window_own(u32 offset) {
    return offset < 4 || offset - kWindowNestCounts < 2;
}

// What a wait loop does with one value read: true when it goes round
// again. keeps(ctx, value) may be called many times. bits are those of the
// value it looks at: it answers the same for two values that agree in them.
struct IdleKeep {
    bool (*keeps)(const void* ctx, u32 value);
    const void* ctx;
    u32 bits = ~0u;
    bool operator()(u32 value) const { return keeps(ctx, value); }
};

// A range of guest addresses, [start, end), that holds hardware registers
// instead of memory. An access that starts in it calls read or write with the
// guest address and 1, 2 or 4 bytes; a value is in the low bits, its first
// byte the most significant. They are called from any processor, with or
// without the lock, so they must not use the Jit or take the lock.
struct HardwareHooks {
    u32 (*read)(void* ctx, u32 address, u32 bytes) = nullptr;
    void (*write)(void* ctx, u32 address, u32 bytes, u32 value) = nullptr;
    void* ctx = nullptr;
    u32 start = 0;
    u32 end = 0;
    // For a loop that each turn reads bytes (1, 2 or 4) at address, in the
    // range, and goes round again exactly when keep(value) holds for the
    // value read: the moment, in the idle hooks' clock, until which every
    // read keeps it going as far as time alone goes; 0 when that is not so
    // now, not known, or a read of it changes the hardware; ~0 for no end by
    // time. What changes it other than by time comes with
    // Jit::hardware_changed. Optional; without it no loop that reads the
    // range halts.
    u64 (*steady_while)(void* ctx, u32 address, u32 bytes, const IdleKeep& keep) = nullptr;
    // Whether a word stored there goes to the interrupt enables, which does
    // nothing but enable and disable interrupts. Optional; without it no
    // loop that stores to the range halts.
    bool (*is_interrupt_enables)(void* ctx, u32 address) = nullptr;
    // For a loop that each turn writes values, count of them in their order,
    // to the interrupt enables: the moment, in the idle hooks' clock, before
    // which no interrupt comes due by time alone with the enables as they
    // are, ~0 when none can. 0 when the loop must run on: a turn would not
    // leave the enables as they are, or would on the way enable what they
    // do not, or an interrupt is due now, or that is not known. Optional;
    // needed by every loop that writes the enables.
    u64 (*quiet_until)(void* ctx, const u16* values, u32 count) = nullptr;
    // For the task the calling processor runs: the moment, in the idle hooks'
    // clock, at which an interrupt of its own may come due by time alone; ~0
    // for none, or for a task that takes none; 0 when one is due now.
    u64 (*interrupt_due)(void* ctx) = nullptr;
    // For a write of 1, 2 or 4 bytes at address that reaches past the end of
    // guest memory: true when it is lost and the program goes on, as on an
    // Amiga where nothing answers there; false for a bus error. Optional;
    // without it every such write is a bus error, as every read is and every
    // change of a byte with one locked exchange.
    bool (*write_lost)(void* ctx, u32 address, u32 bytes) = nullptr;

    // Whether there is any: a range that ends at 0 is none.
    bool present() const { return end != 0; }
};

namespace detail {

// What the translated code of one of several processors works on: RBX points
// at it, and so at the registers, which come first.
struct ChainState {
    CpuState cpu;
    u8* window;     // where the processor's own bytes of the window are
    u32 window_at;  // the window's offset in guest memory
    u32 written;    // a bit for each byte of the window the chain stored to
    bool code_written;  // whether the chain stored to code it translated
    // Where it did: the bytes [code_low, code_high) hold every such store.
    u32 code_low;
    u32 code_high;
    // For the routine that goes from block to block (Prelude::next): how many
    // more blocks it may enter, 0 for none; the events that end the chain; the
    // lanes it charges; and the count of blocks the processor serialized for.
    u32 next_events;
    u64 next_left;
    u64 next_lanes;
    u64 next_published;
    // Where the memory ends whose accesses the counted routines charge to the
    // chip lane as they are made, 0 while the chain is not charged for them.
    u32 chip_data_end;
    // Where an instruction of the 68040 whose operand is more than one long
    // keeps it between its accesses, in the order of memory.
    u32 operand[25] = {};
};

// Where the routine that goes from block to block finds what it looks at.
struct NextBlock {
    u64 jit = 0;
    u64 cache = 0;
    u64 costs = 0;
    u64 lanes = 0;
    u64 idle = 0;
    u64 stale = 0;
    u64 published = 0;
    u64 exec = 0;
    u32 slot_bits = 0;
    // From the chain's state to what its processor keeps beside it.
    __INT32_TYPE__ events = 0;
    __INT32_TYPE__ entered = 0;
    __INT32_TYPE__ ran_cycles = 0;
    __INT32_TYPE__ raw = 0;
};

// Offsets of the shared routines at the start of the code region.
struct Prelude {
    usize enter;
    usize leave;
    usize bus_error;
    usize address_error;
    usize helper_exit;
    usize next;
    usize next_end;
    usize read[3];   // byte, word, long
    usize write[3];
    usize update_byte;
    usize cas[3];  // byte, word, long
    // The same for blocks whose lanes leave out their chip data accesses:
    // each counts its access before it goes on as the one above.
    usize read_counted[3];
    usize write_counted[3];
    usize update_byte_counted;
    usize cas_counted[3];
    usize ccr_nzvc;
    usize ccr_nzvcx;
    usize ccr_extend;
    usize ccr_shift;
    usize ccr_shift_x;
    usize end;
};

}

class Jit {
public:
    // What a native keeps for the natives it calls, inside it, to find:
    // the frame and the tag of its owner, which only that owner asks for.
    struct NativeFrame {
        const void* tag = nullptr;
        void* frame = nullptr;
    };

    struct RunState {
        u64 budget_left = 0;
        u32 run_depth = 0;
        const char* native = nullptr;
        bool stop = false;
        NativeFrame native_frame{};
        bool in_block_native = false;
        bool open = false;
        u64 pace_epoch_us = 0;
        u64 pace_cycles = 0;
        u32 pace_hz = 0;
        bool pace_paced = false;  // whether the task's clock was charged paced
        u64 aside_us = 0;
        u32 aside_mask = 0;
    };

    using PreemptHook = void (*)(void* ctx);

    // How long pause_world waits before it reports the processors that stay,
    // and the most of it that one reading of the clock after another adds.
    static constexpr u64 kPauseLimitUs = 5000000;
    static constexpr u64 kPauseStepUs = 1000;

    // What several processors that share the Jit need of their host. The
    // host has a lock that covers the Jit and its machine, and a processor
    // holds it whenever it calls the Jit, run() included. Only
    // request_resched, raise_attention and in_translated_code need no lock,
    // and an interrupt may call them. Each processor runs the code of one
    // task at a time, whose registers and run state the host has in the
    // machine and the Jit while that processor holds the lock.
    //
    // A run chains blocks on a copy of the registers its processor keeps. A
    // chain ends for a native, an exit, the end of the budget, a block not yet
    // translated, a store to the window, an event for the processor or what
    // end_chain_at_permit asked for. An open run (see call_guest) chains
    // without the lock if may_release allows it, and takes it again as the
    // chain ends. Without a host the one processor chains the same way.
    struct CoreHost {
        // The calling processor, below cores.
        u32 (*core)(void* ctx) = nullptr;
        // Whether the running task's code may go on without the lock. Asked
        // with the lock held before each chain of an open run; any other run
        // keeps the lock.
        bool (*may_release)(void* ctx) = nullptr;
        // Puts the running task's registers (machine.cpu) and run state
        // (save_run_state) away and drops the lock.
        void (*release)(void* ctx) = nullptr;
        // Takes the lock and puts them back, for the same task on the same
        // processor. False if the task was removed meanwhile: they are put
        // back all the same, and the run ends with Stopped.
        bool (*acquire)(void* ctx) = nullptr;
        // Executes a serializing instruction. A processor calls it before it
        // enters a block if any was translated since it last did.
        void (*serialize)(void* ctx) = nullptr;
        // One turn of a wait, with the lock held, for other processors.
        void (*relax)(void* ctx) = nullptr;
        void* ctx = nullptr;
        // The guest address of the window (ExecBase's ThisTask), 0 for none.
        // Translated code reaches the bytes a task has of its own in it
        // through a pointer of its processor, and the others as plain
        // memory. While the processor holds the lock the pointer aims at the
        // bytes in guest memory, which are then the running task's: acquire
        // puts them there, and release and the natives find them there. For
        // a chain run without the lock it aims at a copy, which the Jit
        // takes before it calls release; after acquire the Jit puts the
        // bytes the chain stored to back into guest memory.
        u32 window = 0;
        // Called with the lock held after a chain that stored to one of those
        // bytes, before the run goes on, when guest memory holds what was
        // stored: a nest count may have changed. Such a store ends the chain
        // after its block, and a (d16,An) store that may reach a nest count
        // ends its block too. Not called, and nothing is put back, for a task
        // acquire finds removed. It must not switch tasks. Needed with a
        // window.
        void (*window_written)(void* ctx) = nullptr;
        // Monotonic microseconds, from which pause_world counts its wait. It
        // is called with the lock held. A clock that stands still, or a host
        // without it or without no_answer, leaves that wait without a limit.
        u64 (*now_us)(void* ctx) = nullptr;
        // Called with the lock held once pause_world has waited five seconds,
        // with the processors still in translated code. It is meant to end
        // the machine; should it return, the wait starts over.
        void (*no_answer)(void* ctx, const CoreSet& cores) = nullptr;
        // How many processors there are, numbered from 0.
        u32 cores = 1;
    };

    // What a processor needs of its host to halt in a loop that only waits.
    struct IdleHooks {
        // Halts the calling processor until an interrupt, unless, looking
        // with interrupts off, it finds (*events & wanted) != 0, or that its
        // next timer interrupt might come too late for until_us (~0: no
        // bound). watch is the host address of the memory the loop reads, or
        // null. Called without the lock, or where there is none; must not
        // halt with interrupts off. True when it halted.
        bool (*halt)(void* ctx, const u32* events, u32 wanted, u64 until_us,
                     const void* watch) = nullptr;
        // Ends the halt of the processor, if it is halted. Any processor, or
        // an interrupt, may call it.
        void (*wake)(void* ctx, u32 core) = nullptr;
        // Monotonic microseconds, without the lock.
        u64 (*now_us)(void* ctx) = nullptr;
        void* ctx = nullptr;
        // Whether the calling processor ever halts: one that does not neither
        // calls the others nor draws their wakes. Null: every processor may.
        bool (*may_halt)(void* ctx) = nullptr;
        // Halts the calling processor until about until_us, or until
        // (*events & wanted) != 0 or any interrupt; it may end late, never
        // spins, and refuses (false) when it cannot halt (interrupts off, or
        // a wait it cannot time); called without the lock. True when it
        // halted.
        bool (*pace)(void* ctx, const u32* events, u32 wanted, u64 until_us) = nullptr;
    };

    // Takes the code region and the machine, writes the Halt and Returned
    // stubs into guest memory and drops all natives and translations. False
    // if the region is too small or guest memory cannot hold the stubs.
    bool init(const CodeRegion& region, Machine& machine);

    // The processor to translate for. Call it after init, which goes back to
    // the 68000, and before set_core_host. Drops every block.
    void set_cpu_model(CpuModel model);
    CpuModel cpu_model() const { return model_; }

    // The processor's clock in Hz, for the time a counted wait takes and for
    // pacing; 0 when unknown, which keeps a counted wait from halting and
    // paces nothing. Other processors may read it while it is set. init sets
    // it to 0.
    void set_cpu_clock(u32 hz);

    // The processor's share of the chip bus's even slots in 1/1024, as the
    // chip set's last finished frame left it; read when a chain folds its
    // work.
    void set_bus_free(u32 free) {
        __atomic_store_n(&bus_free_, detail::clamp_free(free), __ATOMIC_RELAXED);
    }
    u32 bus_free() const { return __atomic_load_n(&bus_free_, __ATOMIC_RELAXED); }

    // Whether chains meter the chip bus, paced and unpaced; off, everything is
    // as before. Set it before any processor runs translated code.
    void set_bus_model(bool on) { bus_model_ = on; }

    // The machine's control registers. The vector table lies at vbr from the
    // 68020 on; cacr keeps the cache enables and freeze bits CacheControl sets.
    ControlRegs& control() { return control_; }
    const ControlRegs& control() const { return control_; }

    // Lets processors halt in loops that only wait: all three functions, or
    // none, which turns halting off. Call it after init and before any
    // processor runs translated code.
    void set_idle_hooks(const IdleHooks& hooks);

    // Called at the start of each chain, with the lock held where there is
    // one: whether the running task's code runs at the processor's clock.
    // Null: none does. Asked only while the idle hooks give the time.
    using PaceHook = bool (*)(void* ctx);
    void set_pace_hook(PaceHook fn, void* ctx) {
        pace_hook_ = fn;
        pace_ctx_ = ctx;
    }

    // Asked as the pace hook is, of a chain the pace hook does not pace:
    // whether the running task's code outside chip memory waits for the chip
    // bus where it reads and writes chip memory. Null: none does.
    void set_chip_data_hook(PaceHook fn, void* ctx) {
        chip_data_hook_ = fn;
        chip_data_ctx_ = ctx;
    }

    // Ids 0 (Halt) and 1 (Returned) are reserved; user ids start at 2, at
    // most 4094 of them. Returns the A-line id, 0 if full.
    u16 add_native(NativeFn fn, void* ctx, const char* name);

    // Calls registered native id directly. False if id is out of range or
    // not registered.
    bool call_native(u16 id);

    // Drops every translated block, once no processor runs one without the
    // lock.
    void flush();

    // The code watch's tables: a bit for each guest page a translation
    // reaches and, for each such page, a bit for each guest word it covers.
    // Too large to lie in the kernel's image, so the caller brings them.
    struct CodeMarks {
        static constexpr u32 kPageBytes = 4096;
        static constexpr u32 kPages = (kGuestBytes + kPageBytes - 1) / kPageBytes;
        static constexpr u32 kWordMapBytes = kPageBytes / 2 / 8;
        static constexpr u32 kMaxCodePages = 1024;
        static constexpr u16 kNoSlot = 0xFFFF;
        u32 count;
        u8 page_marks[(kPages + 7) / 8];
        u16 page_slot[kPages];
        u8 words[kMaxCodePages][kWordMapBytes];
    };

    // Watches the stores translated code makes for writes to guest words it
    // translated, and drops the blocks that reach those words after a chain
    // that makes one: the store changed the code they came from. Other
    // processors are not stopped for it, as a 68000's caches would not be;
    // one inside such a block goes on to its end. marks, which
    // must outlive the Jit, holds what is watched; null turns the watch off.
    // False, changing nothing, if the region has no room for the routines or
    // the translator is not initialised. Off after init; call it before a
    // program runs, since any program may change its own code.
    bool set_code_watch(CodeMarks* marks);

    // Tells the code watch of bytes the host or the hardware wrote into guest
    // memory: if they reach translated code, every block is dropped before
    // the next one runs. May be called from a native or a hardware hook.
    void memory_written(u32 address, u32 bytes);

    // A cache clear asks the translator to check for code a program changed
    // behind the code watch's back: with the watch only the blocks whose
    // source bytes changed are dropped before the next block runs, without it
    // every translation is. MOVEC to CACR calls it with C or CE set.
    void cache_cleared();

    // How often flush() ran, how often cache_cleared() was called, and how
    // many blocks were dropped, ever. For the figures only.
    u64 flush_count() const { return __atomic_load_n(&flushes_, __ATOMIC_RELAXED); }
    u64 cache_clear_count() const { return __atomic_load_n(&cache_clears_, __ATOMIC_RELAXED); }
    u64 dropped_block_count() const { return __atomic_load_n(&dropped_, __ATOMIC_RELAXED); }

    // The hardware changed in a way no time given by the hardware hooks
    // foretold: an input, a request or enable another processor or the copper
    // wrote, a CIA register written. Ends the halt of every processor that
    // waits in a loop, and keeps one about to halt from halting. Any
    // processor, or an interrupt, may call it.
    void hardware_changed();

    // The answer of the pace hook changed (the host stored the new policy
    // first). Ends every processor's chain after its current block, so that
    // the next chain asks the hook again, and ends a halt that waits for its
    // clock, as a pace halt, a pace point's wait and a counted wait's halt
    // all end at an event of kLeave. The task clock of a task whose mode
    // changed starts fresh. Any processor, or an interrupt, may call it; it
    // takes no lock.
    void pacing_changed();

    // Runs from cpu.pc until cpu.exit != None, or until max_blocks blocks
    // have run (Budget). Clears cpu.exit first. The outermost run sets the
    // budget; a run inside a native (through call_guest) draws on what is
    // left of it as well as on its own max_blocks, so that calls nested
    // in natives cannot multiply it. A Budget there is logged. With a
    // CoreHost it is called with the lock held, and holds it on return. open
    // is as call_guest's.
    ExitReason run(u64 max_blocks, bool open = false);

    // Pushes kReturnStub, runs from entry until the code returns there and
    // comes back with Returned, cpu.exit cleared and cpu.pc as it was. Any
    // other exit is left in cpu.exit and returned.
    //
    // An open run calls the preempt hook and, with a CoreHost, may go on
    // without the lock. The outermost run is open. One inside a native is
    // only if open asks for it and a block of an open run called the native,
    // so that no host code that may hold something lies between the two.
    //
    // A call that returns leaves the caller's flags in SR; those the code
    // returned with go to returned_sr, if given.
    ExitReason call_guest(u32 entry, u64 max_blocks, bool open = false,
                          u16* returned_sr = nullptr);

    // The most instructions in one block (at least 1). Drops every block.
    void set_block_limit(u32 instructions);

    // Guest memory from bytes on may not hold code: an instruction fetched
    // there ends the run with the bus error one outside memory gives, and
    // the code watch ignores the stores there. init sets it to the size of
    // guest memory. Call after init. Drops every block.
    void set_code_limit(u32 bytes);

    // ANDed into every guest address before it reaches guest memory, the
    // instruction fetches included; the address registers and the pc keep
    // all 32 bits. 0x00FFFFFF gives the 68000's 24-bit address bus. Call
    // after init, which resets it to 0xFFFFFFFF. Drops every block.
    void set_address_mask(u32 mask);

    // The mask set_address_mask set. Natives apply it to the guest
    // addresses they are given, so that they see what translated code sees.
    u32 address_mask() const { return address_mask_; }

    // The limit of the calling processor's translated code: bytes, or the
    // end of guest memory for 0. Fetches and the code watch keep to guest
    // memory either way.
    void set_reach_limit(u32 bytes) { own_core().limit = bytes; }
    u32 reach_limit() { return own_core().limit; }

    // Has translated code send the accesses of a range to hardware, instead
    // of to guest memory, which may lack the range altogether. Instruction
    // fetches and natives still reach memory. Call after init, which removes
    // it. Drops every block. With several processors the caller holds the
    // lock. False, changing nothing, if a function is missing, the range is empty or the code region has no room for the
    // routines.
    bool set_hardware(const HardwareHooks& hardware);

    // Bytes of the code region that hold translated code and the copies of
    // the source bytes kept after the blocks, and the region's size.
    usize code_used() const { return used_; }
    usize code_total() const { return region_.bytes; }

    // For a CPU exception taken at rip: the address of the routine that
    // ends the run with a bus error at the address in R8D, when rip lies in
    // translated code or in the routines it calls in the region, which all
    // keep the run's frame in RBP. 0 for any other rip, the routines that
    // enter and leave a run and that end it with a fault among them.
    u64 fault_exit_for(u64 rip) const;

    // Whether a processor at rip is on its way from one block to the next,
    // where R15 still tells of the last one.
    bool between_blocks(u64 rip) const {
        return rip - reinterpret_cast<u64>(region_.exec) - prelude_.next <
               prelude_.next_end - prelude_.next;
    }

    // Lets several processors use the Jit. Call it after init, which goes
    // back to one processor, after set_address_mask and set_block_limit, and
    // before a second processor calls the Jit. A change of window drops every
    // block. Attention raised and not yet taken is then every processor's.
    // False, leaving host and window as they were, if a function is missing,
    // there is no memory for the host's processors, the window does not lie in
    // guest memory above address 2, or the code region has no room for the
    // routines that reach it.
    bool set_core_host(const CoreHost& host);

    // Makes the processor end its chain of blocks and call the preempt hook:
    // when its time slice ends, or another processor has work for it. An
    // interrupt may call it. A loop of translated blocks that calls no native
    // calls the hooks only once its chain ends, as this and raise_attention
    // make it do. A task is stopped from another processor by marking its
    // saved run state and calling this. Where there is one processor it is
    // number 0.
    void request_resched(u32 core);

    // For the preempt hook of the one processor there is without a host: the
    // chain it goes on with also ends after the first block that leaves both
    // bytes at the guest address 0xFF, as ExecBase's nest counts are where a
    // switch is permitted. For that chain only, so a hook that still finds
    // the switch forbidden asks again. An address outside guest memory asks
    // for nothing. Several processors have the window tell of such a store.
    void end_chain_at_permit(u32 nest_counts);

    // Returns once no other processor runs translated code without the
    // lock, having made those that did leave after their block. They stay
    // out for as long as the caller keeps the lock from them. Nothing to do
    // for one processor. It does not wait for the caller's own processor, so
    // an interrupt handler that holds the lock must not call it, or flush().
    // With the host's now_us and no_answer, a processor still there after
    // kPauseLimitUs is reported.
    void pause_world();

    // Whether the processor runs translated code without the lock.
    bool in_translated_code(u32 core) const;

    // The registers a chain of blocks works on, as they are at the moment: for
    // a look from outside, which may find them between two instructions or half
    // written. A processor in translated code without the lock is shown to
    // anyone; in a chain that keeps the lock, or on its way in or out of one,
    // only to itself, as from an interrupt there, and so is the one processor
    // there is without a host. False, and nothing in out, for any other.
    bool chain_registers(u32 core, CpuState& out) const;

    // Called at the top of the run loop of an open run, which is once for each
    // chain of blocks.
    void set_preempt_hook(PreemptHook fn, void* ctx) {
        preempt_hook_ = fn;
        preempt_ctx_ = ctx;
    }

    // Called when the code of a run takes an exception the 68000 stacks a
    // short frame for: ILLEGAL and the opcodes a 68000 does not have, the line
    // F opcodes, a privileged instruction with S clear, TRAP, TRAPV, CHK, a
    // division by zero and the trace exception. cpu.pc and cpu.trap_number
    // are what the 68000 would stack and the vector it would take;
    // cpu.insn_pc is the instruction for the 68020's format 2 frames. A hook
    // that hands the exception to guest code points cpu.pc there and returns
    // true, and the run goes on; false ends the run with the exit as it is.
    // Bus and address errors always end it.
    using ExceptionHook = bool (*)(void* ctx);
    void set_exception_hook(ExceptionHook fn, void* ctx) {
        exception_hook_ = fn;
        exception_ctx_ = ctx;
    }

    // Called with the machine at the start of each block before it runs,
    // when kBlockWatch is set; the BOOPSI trace watches the dispatchers of
    // classes through it. Null removes it.
    using BlockWatch = void (*)(void* ctx, Machine& m);
    void set_block_watch(BlockWatch fn, void* ctx) {
        block_watch_ = fn;
        block_watch_ctx_ = ctx;
    }

    // The blocks the outermost run has left. A caller may give a nested run
    // a budget of its own and put this one back after it.
    u64 block_budget() const { return budget_left_; }
    void set_block_budget(u64 blocks) { budget_left_ = blocks; }

    // The blocks the calling processor has entered so far, the one it runs
    // included: the difference between two calls from a hardware hook tells
    // how much of the program's code ran between two of its accesses. Needs
    // no lock, as only that processor counts them.
    u64 blocks_entered() { return own_core().entered; }

    // The cycles of translated code the processor has run, for monitors;
    // native library time is not counted. They may be read from any
    // processor without a lock.
    u64 cycles_run(u32 core) const {
        const Core* const c = cores_.get(core);
        return c != nullptr ? __atomic_load_n(&c->ran_cycles, __ATOMIC_RELAXED) : 0;
    }
    u64 cycles_run_paced(u32 core) const {
        const Core* const c = cores_.get(core);
        return c != nullptr ? __atomic_load_n(&c->ran_paced_cycles, __ATOMIC_RELAXED) : 0;
    }

    // The cycles charged to the running task's clock, as its last chain left
    // them; for tests and monitors.
    u64 pace_cycles() const { return pace_cycles_; }

    // The running task is about to go on in an interrupt handler, entered
    // from interrupt mask mask. The work its clock is ahead by belongs to the
    // code the interrupt came to, which would do the rest of it after the
    // handler: the lead is kept aside, and the clock has it again once the
    // mask is back at mask.
    void set_lead_aside(u32 mask);

    // From a hardware hook: if the running chain is metered, paced or
    // charged its chip bus time, and may halt, halts the calling processor
    // until its clock catches up with the work charged so far. Needs no lock and touches only that processor's own
    // state. An access that is not exact reads what waits for the program, a
    // port or a latched flag, which a late look still sees: it halts when a
    // halt can be that short and goes on ahead otherwise, spinning only where
    // a halt long enough is refused.
    void pace_point(bool exact = true);

    // How often the calling processor has halted for its pace clock, ever:
    // only that processor's own counter, so it needs no lock.
    u64 pace_halts() { return own_core().pace_halts; }

    RunState save_run_state() const {
        return RunState{budget_left_, run_depth_, native_, stop_, native_frame_,
                        in_block_native_, open_, pace_epoch_us_, pace_cycles_, pace_hz_,
                        pace_paced_, aside_us_, aside_mask_};
    }

    void restore_run_state(const RunState& state) {
        budget_left_ = state.budget_left;
        run_depth_ = state.run_depth;
        native_ = state.native;
        stop_ = state.stop;
        native_frame_ = state.native_frame;
        in_block_native_ = state.in_block_native;
        open_ = state.open;
        pace_epoch_us_ = state.pace_epoch_us;
        pace_cycles_ = state.pace_cycles;
        pace_hz_ = state.pace_hz;
        pace_paced_ = state.pace_paced;
        aside_us_ = state.aside_us;
        aside_mask_ = state.aside_mask;
    }

    // The running task's native frame: it goes with the run state. A
    // native that sets it puts back the one it found before it returns.
    NativeFrame native_frame() const { return native_frame_; }
    void set_native_frame(NativeFrame frame) { native_frame_ = frame; }

    // How many bytes the host stack has left below the caller, as the host
    // knows it for each task. Without one the stack is not watched.
    using StackProbe = u64 (*)(void* ctx);
    void set_stack_probe(StackProbe probe, void* ctx) {
        stack_probe_ = probe;
        stack_probe_ctx_ = ctx;
    }

    // The host stack one more nested run into 68000 code needs left: a
    // level of it with room for the deepest native work.
    static constexpr u64 kNestedRunStackBytes = 16 * 1024;

    // Whether the host stack has less than kNestedRunStackBytes left.
    bool host_stack_short() const {
        return stack_probe_ != nullptr && stack_probe_(stack_probe_ctx_) < kNestedRunStackBytes;
    }

    // The frame if its tag is tag, else null.
    void* native_frame_for(const void* tag) const {
        return tag != nullptr && native_frame_.tag == tag ? native_frame_.frame : nullptr;
    }

    // Whether the native running now was called by an A-line opcode in a
    // block, which continue_at needs; not one call_native called.
    bool can_continue() const { return in_block_native_; }

    // Called last by a native that can_continue: the run goes on at pc
    // instead of after the opcode, with the stack as the native leaves it.
    // False, and nothing changes, for any other.
    bool continue_at(u32 pc);

    // The name of the native the running task is in, null outside one.
    const char* current_native() const { return native_; }

    // How many runs are inside one another; 0 outside 68000 code.
    u32 run_depth() const { return run_depth_; }

    // Ends the running task's 68000 code, at every depth, with Stopped: after
    // one more block where the preempt hook asks for it, before the next one
    // otherwise. For a native or a hook, not for an interrupt.
    void request_stop() { stop_ = true; }

    // True once request_stop was called and the running task's 68000 code
    // has not ended yet.
    bool stop_requested() const { return stop_; }

    // Called once, before the next block at any depth, after
    // raise_attention, which an interrupt may call and which ends a chain.
    // With a CoreHost each processor it was raised for calls it once.
    void set_attention_hook(PreemptHook fn, void* ctx) {
        attention_hook_ = fn;
        attention_ctx_ = ctx;
    }
    // For every processor.
    void raise_attention();
    // For one processor; where there is only one, as raise_attention().
    void raise_attention(u32 core);

    // Called before the next block of an open run once raise_interrupt was
    // called for the processor, which an interrupt may do: the hook may move
    // the running task into an exception handler, as a 68000 takes an
    // interrupt between two instructions. A nested run that is not open
    // leaves it for the open one.
    void set_interrupt_hook(PreemptHook fn, void* ctx) {
        interrupt_hook_ = fn;
        interrupt_ctx_ = ctx;
    }
    void raise_interrupt(u32 core);

private:
    static constexpr u32 kSlotBits = 13;
    static constexpr u32 kSlots = 1u << kSlotBits;
    static constexpr u32 kNatives = 4096;

    // Why a processor is to end its chain of blocks.
    static constexpr u32 kResched = 1;
    static constexpr u32 kAttention = 2;
    static constexpr u32 kLeave = 4;
    static constexpr u32 kInterrupt = 8;
    // Not a reason to end a chain: code was written or a block dropped while
    // the processor said it halts, which ends that halt.
    static constexpr u32 kWoken = 16;

    // What each processor has of its own. One processor alone uses the
    // first.
    struct alignas(64) Core {
        detail::ChainState chain;  // what the blocks of its chain work on
        // Its own bytes of the window while it runs them without the lock.
        u8 own[kWindowBytes];
        // The two bytes end_chain_at_permit named for the next chain, or null.
        const u8* permit;
        u64 published;     // the count of blocks it last serialized for
        u64 entered;       // the blocks it has entered, ever
        u64 ran_cycles;    // the cycles of its translated blocks, ever
        u64 ran_paced_cycles;  // those of them run while its clock was paced
        u32 continue_pc;
        // Set by continue_at until the opcode that called the native goes on
        // at continue_pc.
        bool continued;
        // The loop that only waits its chain last went round, 0 for none,
        // and when it first did.
        u32 idle_pc;
        u64 idle_since_us;
        // How far its translated code reaches into the guest, 0 for the end
        // of guest memory: past it to the end of the private window while
        // a task of a program with private memory runs. Set by exec when it
        // loads a task.
        u32 limit;
        // Pacing of the chain it runs: its clock while it meters (hz != 0),
        // paced or not; the lanes since its last fold and the lanes it
        // charges; the table cycles of the blocks since its last look, paced
        // chains only; whether the processor's own clock is charged (paced);
        // and how many times it halted for the clock. pace_live says it may
        // halt.
        PaceClock pace;
        u64 raw;
        u64 lane_mask;
        u32 weight;
        bool paced;
        u64 pace_halts;
        bool pace_live;
        // Shared with the other processors, on a cache line the blocks do not
        // write.
        alignas(64) u32 events;
        u32 in_code;       // 1 while it runs blocks without the lock
        u32 chaining;      // 1 while chain holds its registers
        // 1 from before its last look at what could end a halt until after
        // the halt: an event posted meanwhile wakes it.
        u32 idling;
    };

    bool shared() const { return host_.core != nullptr; }
    // How many processors take part.
    u32 core_count() const { return shared() ? cores_.size() : 1; }
    // Whether a processor but own is in translated code without the lock.
    bool others_in_translated_code(u32 own) const;
    void wait_for_cores_to_leave(u32 own);
    Core& own_core() { return cores_[shared() ? host_.core(host_.ctx) : 0]; }
    static bool take_event(Core& core, u32 event);
    void post_event(u32 core, u32 event);
    // Serializes if blocks were added since the processor last did.
    void serialize_for_new_code(Core& core);
    detail::NextBlock next_block(const CodeRegion& region) const;
    // Runs blocks from code on; single ends the chain after its one block.
    void run_chain(const u8* code, u32 slot, u64& count, u64 max_blocks, bool single);
    // Folds the chain's lanes since its last fold into its clock.
    void pace_fold(Core& core);
    // Looks at the chain's clock and halts the processor if its charged work
    // runs more than kPaceAheadUs ahead.
    void pace_chain_look(Core& core, u32 wanted);
    // Halts the processor until the clock reaches until, or an event in
    // wanted ends the wait. A refusal is not retried.
    void pace_halt(Core& core, u32 wanted, u64 until);
    // A loop that only waits, which its first block names: a test and a
    // branch back in that block (loop), a longer one (run), or one that
    // calls a subroutine on each turn (calls), whose turns run code outside
    // the loop's own.
    struct IdleEntry {
        u32 pc;
        u32 end;  // the address right after its branch back
        bool longer;
        bool calls;
        IdleLoop loop;
        IdleRun run;
    };
    // Halts the processor, if the loop whose first block is in slot, at
    // code, would go round again with the registers and memory as they are,
    // until something could change that.
    void idle_wait(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                   CpuState& cpu, u32 wanted, u32 hz);
    // The same for a longer loop: true when it is one, halted or not.
    bool idle_wait_longer(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                          CpuState& cpu, u32 wanted, u64 now, u32 epoch, u32 hz);
    // The same for a loop that calls a subroutine: true when it is one.
    bool idle_wait_calls(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                         const CpuState& cpu, u32 wanted, u64 now, u32 epoch);
    // Brings a halt's end forward to the running task's next interrupt;
    // false when one is due now, which is posted instead of halting.
    bool idle_interrupt_due(u32 wanted, u64& until);
    // Halts until an event in wanted, or until, unless the loop's first
    // block is gone or code was written, or the hardware changed since epoch
    // when the loop depends on it.
    void idle_halt(Core& core, u32 slot, const u8* code, u32 pc, u32 wanted, u64 until,
                   const void* watch, u32 epoch, bool depends_on_hardware);
    // Waits for the interrupt a STOP waits for.
    void wait_stopped(u64 max_blocks, u64& count);
    // Wakes every processor that may be about to halt in a loop.
    void wake_idlers();
    // The index in idle_loops_ for one more loop: one not used yet, or that
    // of a loop whose block is gone, once no processor can still look at it.
    // kIdleLoops when the block of every loop is still there.
    u32 idle_loop_entry();
    // The window's offset in guest memory under the mask, 0 without a window
    // the host could use there.
    u32 window_under(const CoreHost& host, u32 mask) const;
    // Writes the shared routines for the address mask and the window over the
    // ones there are and drops every block.
    void write_prelude(u32 mask, u32 window);
    void drop_blocks();
    // Drops the blocks that reach a byte of [from, to) and forgets that those
    // words are code. Their host code stays where it is until the next flush.
    void drop_written(u32 from, u32 to);
    // Finishes a drop of blocks marked dead: wakes waiting processors and,
    // when low < high, forgets that the words of [low, high) are code.
    void finish_drop(u32 low, u32 high);
    // Drops the blocks whose source bytes differ from the copy kept when they
    // were translated.
    void revalidate_blocks();
    // Forgets that the words of [low, high) are code, but for those a block
    // still there covers.
    void unmark_dropped(u32 low, u32 high);
    bool code_page_marked(u32 page) const;
    bool store_touches_code(u32 address, u32 bytes) const;
    static void note_code_store(detail::ChainState* chain, Jit* jit, u32 bytes, u32 address);
    void mark_code(u32 start, u32 bytes);
    void clear_code_marks();
    // The block at pc and its slot, or null.
    const u8* lookup(u32 pc, u32& slot) const;
    // Translates from pc; single makes a one-instruction block, for a trace,
    // cached under pc | 1.
    const u8* translate(u32 pc, u32& slot, bool single = false);
    // Whether the instruction at pc left the pc somewhere other than after
    // itself. A decode that fails counts as changed.
    bool changed_flow(u32 pc) const;
    void dispatch(u32 opcode);
    void swap_paused(u32 opcode);
    void run_native(const NativeSlot& slot);

    Machine* machine_ = nullptr;
    CodeRegion region_{};
    detail::Prelude prelude_{};
    usize used_ = 0;
    u32 block_limit_ = 64;
    CpuModel model_ = CpuModel::M68000;
    // The processor's clock, 0 when unknown; read and stored atomically.
    u32 clock_hz_ = 0;
    u32 bus_free_ = kBusFreeOne;
    // Whether chains meter the chip bus; off, everything is as before. Plain:
    // it is set before code runs, and a racy read is fine.
    bool bus_model_ = false;
    ControlRegs control_{};
    u32 address_mask_ = 0xFFFFFFFF;
    u32 code_limit_ = 0xFFFFFFFF;
    u32 window_ = 0;  // the window the translated code looks for, if not 0
    CodeMarks* marks_ = nullptr;
    // Code may have changed: 0 nothing, kStaleFlush drop every block,
    // kStaleRecheck check which blocks' source bytes changed and drop those.
    // kStaleRecheck stays set until the check is done, so a processor that
    // changed code does not go on with the old translation meanwhile.
    static constexpr u8 kStaleFlush = 1;
    static constexpr u8 kStaleRecheck = 2;
    u8 stale_ = 0;
    // The bytes translate makes a block from, as they were before it looked
    // at them.
    static constexpr u32 kSeenBytes = 1024;
    u8 seen_[kSeenBytes]{};
    // Counts changes of the pace hook's answer: read before a chain asks the
    // hook and again as it starts its blocks, written by any processor.
    u32 pace_gen_ = 0;
    // Counts the hardware changes no time given by its hooks foretold: read
    // before every halt, written by any processor. Own cache line.
    alignas(64) u32 hardware_epoch_ = 0;
    // The hardware translated code looks for, if present. Its address is
    // written into the shared routines.
    HardwareHooks hardware_{};
    u64 budget_left_ = 0;  // blocks the outermost run has left
    u32 run_depth_ = 0;
    // The running task's pace clock, carried by its RunState.
    u64 pace_epoch_us_ = 0;
    u64 pace_cycles_ = 0;
    u32 pace_hz_ = 0;
    bool pace_paced_ = false;  // whether the task's clock was charged paced
    // The lead set aside while interrupt handlers run, in microseconds, and
    // the mask it goes back at (set_lead_aside).
    u64 aside_us_ = 0;
    u32 aside_mask_ = 0;
    const char* native_ = nullptr;
    bool stop_ = false;
    NativeFrame native_frame_{};
    bool in_block_native_ = false;
    bool open_ = false;  // whether the innermost run is open
    StackProbe stack_probe_ = nullptr;
    void* stack_probe_ctx_ = nullptr;
    PreemptHook attention_hook_ = nullptr;
    void* attention_ctx_ = nullptr;
    PreemptHook interrupt_hook_ = nullptr;
    void* interrupt_ctx_ = nullptr;
    PreemptHook preempt_hook_ = nullptr;
    void* preempt_ctx_ = nullptr;
    PaceHook pace_hook_ = nullptr;
    void* pace_ctx_ = nullptr;
    PaceHook chip_data_hook_ = nullptr;
    void* chip_data_ctx_ = nullptr;
    ExceptionHook exception_hook_ = nullptr;
    void* exception_ctx_ = nullptr;
    BlockWatch block_watch_ = nullptr;
    void* block_watch_ctx_ = nullptr;
    u32 blocks_ = 0;
    // flush() ran, cache_cleared() was called and blocks were dropped. Only
    // grow. cache_clears_ is also read by revalidate_blocks to find a clear
    // that came during its scan, so it is not only for the figures.
    u64 flushes_ = 0;
    u64 cache_clears_ = 0;
    u64 dropped_ = 0;
    u32 next_native_ = 2;
    // A block's guest pc in the high half and its offset in the code region
    // in the low half; 0 marks an empty slot.
    u64 cache_[kSlots]{};
    // A slot whose block was dropped: a lookup goes past it, and the next
    // block translated may take it.
    static constexpr u64 kDeadEntry = ~u64{0};
    // The guest bytes each slot's block was translated from.
    u32 block_start_[kSlots]{};
    u32 block_end_[kSlots]{};
    // The offset in the code region of a copy of those bytes, 0 for none.
    u32 copy_at_[kSlots]{};
    NativeSlot natives_[kNatives]{};
    CoreHost host_{};
    // Counts the blocks added. Any of them may lie where other code was.
    u64 published_ = 0;
    PerCore<Core> cores_;
    // Those no_answer is told of; room for it is made with the processors'.
    CoreSet silent_;
    // The loops that only wait among the blocks: for each slot, 0 or one
    // more than the loop's index. A loop's entry is written before its slot
    // names it and stays as it is while that slot's block is there. A game
    // that waits for the blitter or a frame in many places keeps some 70 of
    // them at once, and a loop found while the table is full spins.
    static constexpr u32 kIdleLoops = 255;
    // How often a loop goes round between two looks at whether to halt.
    static constexpr u32 kIdleTurns = 64;
    // How long a loop that waits on memory spins before it halts, so that a
    // handshake between processors does not wait for a timer interrupt.
    static constexpr u64 kIdleSpinUs = 100;
    // The blocks a turn of a loop that calls a subroutine may run before
    // the chain no longer counts it as in the loop.
    static constexpr u32 kIdleCallBlocks = 32;
    // A budget at least this large counts as unlimited.
    static constexpr u64 kUnlimitedBlocks = 1ull << 62;
    IdleHooks idle_{};
    u8 idle_of_[kSlots]{};
    // The cycles charged for each slot's block, capped at 0x7FFF.
    u16 pace_cost_[kSlots]{};
    // The lanes of each slot's block, packed as in pace.hpp.
    u64 pace_lanes_[kSlots]{};
    IdleEntry idle_loops_[kIdleLoops]{};
    u32 idle_count_ = 0;
};

// The private memory of the task that runs, for the natives that may take
// it: the bytes [addr, addr + bytes) when they all show for the task's
// program, else null. Exec sets it on a machine that has private memory.
struct PrivateReach {
    u8* (*fn)(void* ctx, u32 addr, u32 bytes) = nullptr;
    void* ctx = nullptr;
};

struct Machine {
    CpuState cpu;
    GuestMemory mem;
    Jit* jit;
    PrivateReach reach{};
};

}
