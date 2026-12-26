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
#include "failing_memory.hpp"
#include "hardware/amiga_hardware.hpp"
#include "library_lock.hpp"
#include "log.hpp"
#include "m68k/frame.hpp"
#include "m68k/jit.hpp"
#include "test_guest.hpp"

#include <atomic>
#include <barrier>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

std::vector<std::string> g_lines;

void capture(const char* line) {
    g_lines.push_back(line);
}

constexpr u32 kCode = 0x1000;
constexpr u32 kData = 0x4000;
constexpr u32 kStack = 0x8000;
constexpr u16 kX = 0x10;
constexpr u16 kN = 0x08;
constexpr u16 kZ = 0x04;
constexpr u16 kV = 0x02;
constexpr u16 kC = 0x01;

// JMP kHaltStub.w, the end of every test program.
constexpr u16 kJmpHalt[] = {0x4EF8, 0x0400};

// Static storage, as the kernel keeps it.
Jit g_jit;

// One memfd mapped twice, writable and executable.
class CodePages {
public:
    explicit CodePages(usize bytes) : bytes_(bytes) {
        fd_ = memfd_create("m68k-jit", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(bytes_)) == 0);
        void* rw = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, bytes_, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        CHECK(rw != rx);
        rw_ = static_cast<u8*>(rw);
        rx_ = static_cast<const u8*>(rx);
    }

    ~CodePages() {
        munmap(rw_, bytes_);
        munmap(const_cast<u8*>(rx_), bytes_);
        close(fd_);
    }

    CodePages(const CodePages&) = delete;
    CodePages& operator=(const CodePages&) = delete;

    CodeRegion region() const { return CodeRegion{rw_, rx_, bytes_}; }

private:
    usize bytes_;
    int fd_ = -1;
    u8* rw_ = nullptr;
    const u8* rx_ = nullptr;
};

// One turn of a wait between host threads.
struct YieldPause {
    static void wait() { std::this_thread::yield(); }
};

// The window of an ExecBase the tests make up: 20 bytes from ThisTask on, of
// which every processor has ThisTask and the two nest counts of its own.
constexpr u32 kExecBase = 0x3000;
constexpr u32 kThisTask = 276;
constexpr u32 kIdNest = 294;
constexpr u32 kTdNest = 295;
constexpr u32 kWindow = kExecBase + kThisTask;
// The offsets in the window of the bytes a processor has of its own.
constexpr u32 kOwnBytes[] = {0, 1, 2, 3, 18, 19};

// Whether the byte at the offset from ExecBase is one of them.
bool own_offset(u32 offset) {
    return (offset >= kThisTask && offset < kThisTask + 4) || offset == kIdNest ||
           offset == kTdNest;
}

// The processors of the hosts here, more than a word of a set has bits.
constexpr u32 kCores = 200;

// A task of a translator several processors use: the processor it is on, and
// what its host keeps of it while it does not hold the lock.
struct SharedTask {
    explicit SharedTask(u32 on) : core(on) {}

    u32 core;
    CpuState cpu{};
    Jit::RunState run{};
    // Its own bytes of the window, each at its offset in the window.
    u8 window[20]{};
    bool releasable = true;
    // Set under the lock: acquire answers that the task is gone.
    bool removed = false;
    u32 releases = 0;
    u32 acquires = 0;
    u32 deepest_release = 0;
    // How often the host was told of a store to the window.
    u32 reports = 0;
    // Runs in release, after the task is put away and before the lock goes.
    std::function<void()> on_release;
    // Runs in serialize.
    std::function<void()> on_serialize;
    // Runs when the host is told of a store to the window.
    std::function<void()> on_report;
};

// The host of g_jit for processors that are host threads. Threads cannot use
// CHECK, so what the host finds wrong is counted. A window is the guest
// address of the bytes each task has its own of.
class SharedHost {
public:
    explicit SharedHost(Machine& m, u32 window = 0) : m_(m), window_(window) {
        CHECK(lock.reserve(kCores));
        CHECK(g_jit.set_core_host(host()));
    }

    Jit::CoreHost host() {
        Jit::CoreHost h{core_of, may_release, release, acquire, serialize, relax, this};
        h.window = window_;
        h.window_written = window_written;
        h.now_us = clock;
        h.no_answer = no_answer;
        h.cores = kCores;
        return h;
    }

    // The byte of guest memory at the offset in the window.
    u8& shared(u32 at) { return m_.mem.base[(window_ & g_jit.address_mask()) + at]; }

    LibraryLock<YieldPause> lock;
    std::atomic<u32> serialized[kCores]{};
    std::atomic<u32> wrong{0};
    // Runs in relax.
    std::function<void()> on_relax;
    // The host's clock, which stands still unless this gives it.
    std::function<u64()> on_clock;
    // Runs when the host is told of processors that stay in translated code;
    // without it that counts as wrong.
    std::function<void(const CoreSet&)> on_no_answer;

    // The task the calling thread runs.
    static inline thread_local SharedTask* running = nullptr;

    // Takes the lock for the task and puts its state in place.
    void enter(SharedTask& task) {
        running = &task;
        lock.lock(task.core);
        load(task);
    }

    // Puts the task's state away and drops the lock.
    void leave(SharedTask& task) {
        store(task);
        lock.unlock();
    }

    ExitReason run(SharedTask& task, u32 pc, u64 max_blocks = 1ull << 40) {
        enter(task);
        m_.cpu.pc = pc;
        const ExitReason why = g_jit.run(max_blocks);
        leave(task);
        return why;
    }

    // Moves the running task, which holds the lock, to another processor.
    void move(u32 core) {
        lock.unlock();
        running->core = core;
        lock.lock(core);
    }

private:
    void store(SharedTask& task) {
        task.cpu = m_.cpu;
        task.run = g_jit.save_run_state();
        if (window_ != 0) {
            for (u32 at : kOwnBytes) {
                task.window[at] = shared(at);
            }
        }
    }

    void load(const SharedTask& task) {
        m_.cpu = task.cpu;
        g_jit.restore_run_state(task.run);
        if (window_ != 0) {
            for (u32 at : kOwnBytes) {
                shared(at) = task.window[at];
            }
        }
    }

    static void window_written(void* ctx) {
        SharedHost& h = of(ctx);
        SharedTask& task = *running;
        h.wrong += !h.lock.held_by(task.core);
        ++task.reports;
        if (task.on_report) {
            task.on_report();
        }
    }

    static u64 clock(void* ctx) { return of(ctx).on_clock ? of(ctx).on_clock() : 0; }

    static void no_answer(void* ctx, const CoreSet& cores) {
        if (of(ctx).on_no_answer) {
            of(ctx).on_no_answer(cores);
        } else {
            ++of(ctx).wrong;
        }
    }

    static SharedHost& of(void* ctx) { return *static_cast<SharedHost*>(ctx); }

    static u32 core_of(void*) { return running->core; }

    static bool may_release(void* ctx) {
        of(ctx).wrong += !of(ctx).lock.held_by(running->core);
        return running->releasable;
    }

    static void release(void* ctx) {
        SharedHost& h = of(ctx);
        SharedTask& task = *running;
        h.wrong += !h.lock.held_by(task.core);
        h.store(task);
        if (task.run.run_depth > task.deepest_release) {
            task.deepest_release = task.run.run_depth;
        }
        ++task.releases;
        // What other processors may leave in the shared objects meanwhile.
        std::memset(static_cast<void*>(&h.m_.cpu), 0x5A, sizeof h.m_.cpu);
        g_jit.restore_run_state(Jit::RunState{0x5A5A, 0x5A, "another", true, {}, true});
        if (h.window_ != 0) {
            for (u32 at : kOwnBytes) {
                h.shared(at) = static_cast<u8>(0xE0 + at);
            }
        }
        if (task.on_release) {
            task.on_release();
        }
        h.lock.unlock();
    }

    static bool acquire(void* ctx) {
        SharedHost& h = of(ctx);
        SharedTask& task = *running;
        h.lock.lock(task.core);
        ++task.acquires;
        h.load(task);
        return !task.removed;
    }

    static void serialize(void* ctx) {
        ++of(ctx).serialized[running->core];
        if (running->on_serialize) {
            running->on_serialize();
        }
    }

    static void relax(void* ctx) {
        if (of(ctx).on_relax) {
            of(ctx).on_relax();
        }
        std::this_thread::yield();
    }

    Machine& m_;
    u32 window_;
};

// Whether every Rig shares its translator, as for several processors, with
// the one task that uses it, and the window it then has.
bool g_rigs_are_shared = false;
u32 g_rig_window = 0;

// Code pages and 16 MiB of guest memory, with the JIT initialised over both.
class Rig {
public:
    explicit Rig(usize region_bytes = 1 << 20) : code_(region_bytes), memory_(kTestGuestBytes) {
        m.cpu = CpuState{};
        m.mem = GuestMemory{memory_.data(), kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit.init(code_.region(), m));
        CHECK(m.jit == &g_jit);
        if (g_rigs_are_shared) {
            shared_ = std::make_unique<SharedHost>(m, g_rig_window);
            shared_->enter(task_);
        }
        m.cpu.a[7] = kStack;
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    Machine m;

    CpuState& cpu() { return m.cpu; }

    void put8(u32 at, u32 v) { memory_[at] = static_cast<u8>(v); }

    void put16(u32 at, u32 v) {
        memory_[at] = static_cast<u8>(v >> 8);
        memory_[at + 1] = static_cast<u8>(v);
    }

    void put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    u32 get8(u32 at) const { return memory_[at]; }
    u32 get16(u32 at) const { return (get8(at) << 8) | get8(at + 1); }
    u32 get32(u32 at) const { return (get16(at) << 16) | get16(at + 2); }

    // Writes the words at the address and returns the address after them.
    u32 code(u32 at, std::initializer_list<u16> words) {
        for (u16 w : words) {
            put16(at, w);
            at += 2;
        }
        return at;
    }

    // The words, then JMP kHaltStub, at the address.
    u32 program(u32 at, std::initializer_list<u16> words) {
        at = code(at, words);
        put16(at, kJmpHalt[0]);
        put16(at + 2, kJmpHalt[1]);
        return at + 4;
    }

    // Each call gets a program of its own further up, so many small
    // programs share one translation cache without a flush.
    u32 place(std::initializer_list<u16> words) {
        const u32 at = next_;
        next_ = (program(at, words) + 15) & ~15u;
        return at;
    }

    ExitReason go(u32 pc = kCode, u64 max_blocks = 100000) {
        m.cpu.pc = pc;
        m.cpu.exit = ExitReason::None;
        return g_jit.run(max_blocks);
    }

private:
    CodePages code_;
    std::vector<u8> memory_;
    u32 next_ = 0x20000;
    std::unique_ptr<SharedHost> shared_;
    SharedTask task_{0};
};

// A processor of its own, with its registers, translator and code, over guest
// memory it shares with others. Make every one before any of them runs: init
// writes the stubs into guest memory.
struct Processor {
    explicit Processor(GuestMemory mem) {
        m.cpu = CpuState{};
        m.mem = mem;
        m.jit = nullptr;
        CHECK(jit->init(code.region(), m));
    }

    CodePages code{1 << 16};
    std::unique_ptr<Jit> jit = std::make_unique<Jit>();
    Machine m;
};

u32 mask_of(int bits) {
    return bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
}

u32 msb_of(int bits) {
    return 1u << (bits - 1);
}

u16 nz(u32 r, int bits) {
    r &= mask_of(bits);
    return static_cast<u16>(((r & msb_of(bits)) != 0 ? kN : 0) | (r == 0 ? kZ : 0));
}

struct Result {
    u32 value;
    u16 ccr;
};

// The 68000's ADD, ADDX, SUB, SUBX and CMP, worked out with wide integers.
Result ref_add(u32 d, u32 s, bool extend, u16 ccr, int bits) {
    const u64 m = mask_of(bits);
    const u32 x = extend && (ccr & kX) != 0 ? 1 : 0;
    const u64 wide = (d & m) + (s & m) + static_cast<u64>(x);
    const u32 r = static_cast<u32>(wide & m);
    const bool c = wide > m;
    const bool v = ((s ^ r) & (d ^ r) & msb_of(bits)) != 0;
    u16 out = static_cast<u16>(nz(r, bits) | (v ? kV : 0) | (c ? kC | kX : 0));
    if (extend && r == 0 && (ccr & kZ) == 0) {
        out &= static_cast<u16>(~kZ);
    }
    return {r, out};
}

Result ref_sub(u32 d, u32 s, bool extend, u16 ccr, int bits) {
    const u64 m = mask_of(bits);
    const u32 x = extend && (ccr & kX) != 0 ? 1 : 0;
    const u32 r = static_cast<u32>(((d & m) - (s & m) - x) & m);
    const bool c = (s & m) + static_cast<u64>(x) > (d & m);
    const bool v = ((s ^ d) & (r ^ d) & msb_of(bits)) != 0;
    u16 out = static_cast<u16>(nz(r, bits) | (v ? kV : 0) | (c ? kC | kX : 0));
    if (extend && r == 0 && (ccr & kZ) == 0) {
        out &= static_cast<u16>(~kZ);
    }
    return {r, out};
}

enum class ShiftKind { Asl, Asr, Lsl, Lsr, Rol, Ror };

// One bit at a time, as the manual describes the shifts and rotates.
Result ref_shift(ShiftKind kind, u32 v, u32 count, u16 ccr, int bits) {
    const u32 m = mask_of(bits);
    const u32 msb = msb_of(bits);
    v &= m;
    bool c = false;
    bool overflow = false;
    bool x = (ccr & kX) != 0;
    for (u32 i = 0; i < count; ++i) {
        switch (kind) {
        case ShiftKind::Asl: {
            c = (v & msb) != 0;
            const u32 next = (v << 1) & m;
            overflow = overflow || ((next ^ v) & msb) != 0;
            v = next;
            x = c;
            break;
        }
        case ShiftKind::Asr:
            c = (v & 1) != 0;
            v = (v >> 1) | (v & msb);
            x = c;
            break;
        case ShiftKind::Lsl:
            c = (v & msb) != 0;
            v = (v << 1) & m;
            x = c;
            break;
        case ShiftKind::Lsr:
            c = (v & 1) != 0;
            v >>= 1;
            x = c;
            break;
        case ShiftKind::Rol:
            c = (v & msb) != 0;
            v = ((v << 1) | (c ? 1 : 0)) & m;
            break;
        case ShiftKind::Ror:
            c = (v & 1) != 0;
            v = (v >> 1) | (c ? msb : 0);
            break;
        }
    }
    return {v, static_cast<u16>((x ? kX : 0) | nz(v, bits) | (overflow ? kV : 0) | (c ? kC : 0))};
}

u16 logic_ccr(u32 r, u16 ccr, int bits) {
    return static_cast<u16>((ccr & kX) | nz(r, bits));
}

// Keeps the bits above the operand size from the old register value.
u32 merge(u32 old, u32 value, int bits) {
    const u32 m = mask_of(bits);
    return (old & ~m) | (value & m);
}

u16 size_bits(int bits) {
    return static_cast<u16>(bits == 8 ? 0 : (bits == 16 ? 1 : 2));
}

struct Lcg {
    u64 state = 0x2545F4914F6CDD1Dull;
    u32 next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<u32>(state >> 32);
    }
};

// Values that sit on the edges of every operand size.
const u32 kEdges[] = {0,          1,          2,          0x7F,       0x80,       0xFF,
                      0x100,      0x7FFF,     0x8000,     0xFFFF,     0x10000,    0x7FFFFFFF,
                      0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x12345678, 0x87654321, 0x00FF00FF};

// --- running, faults, natives and the cache ---------------------------

void moveq_addq_move_and_halt() {
    Rig r;
    r.program(kCode, {0x7005, 0x5680, 0x2200});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 8u);
    CHECK_EQ(r.cpu().d[1], 8u);
    CHECK_EQ(r.cpu().exit, ExitReason::Halt);
    CHECK_EQ(r.cpu().pc, kHaltStub);
}

void add_word_sets_zero_carry_and_extend() {
    Rig r;
    r.program(kCode, {0x303C, 0xFFFF, 0xD07C, 0x0001});
    r.cpu().d[0] = 0x12340000;
    r.cpu().sr = 0x2700 | kN | kV;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12340000u);
    CHECK_EQ(r.cpu().sr, 0x2700 | kX | kZ | kC);
}

void dbf_loop_counts_down() {
    Rig r;
    // MOVE.W #999,D0 ; loop: ADDQ.L #1,D1 ; DBF D0,loop
    r.program(kCode, {0x303C, 999, 0x5281, 0x51C8, 0xFFFC});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFu);
    CHECK_EQ(r.cpu().d[1], 1000u);
}

void jsr_and_rts() {
    Rig r;
    // JSR $2000.l ; MOVE.L D2,D3
    r.program(kCode, {0x4EB9, 0x0000, 0x2000, 0x2602});
    // MOVEQ #7,D2 ; MOVE.L (A7),D4 ; RTS
    r.code(0x2000, {0x7407, 0x2817, 0x4E75});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[3], 7u);
    CHECK_EQ(r.cpu().d[4], kCode + 6);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void movem_round_trip() {
    Rig r;
    // MOVEM.L D0-D7/A0-A6,-(SP) ; clear them all ; MOVEM.L (SP)+,D0-D7/A0-A6
    u32 at = r.code(kCode, {0x48E7, 0xFFFE});
    for (u16 n = 0; n < 8; ++n) {
        at = r.code(at, {static_cast<u16>(0x7000 | (n << 9))});        // MOVEQ #0,Dn
        if (n < 7) {
            at = r.code(at, {static_cast<u16>(0x91C8 | (n << 9) | n)});  // SUBA.L An,An
        }
    }
    r.code(at, {0x4CDF, 0x7FFF, kJmpHalt[0], kJmpHalt[1]});
    for (u32 n = 0; n < 8; ++n) {
        r.cpu().d[n] = 0x11111111u * (n + 1);
    }
    for (u32 n = 0; n < 7; ++n) {
        r.cpu().a[n] = 0x01010101u * (n + 0x20);
    }
    CHECK_EQ(r.go(), ExitReason::Halt);
    for (u32 n = 0; n < 8; ++n) {
        CHECK_EQ(r.cpu().d[n], 0x11111111u * (n + 1));
    }
    for (u32 n = 0; n < 7; ++n) {
        CHECK_EQ(r.cpu().a[n], 0x01010101u * (n + 0x20));
    }
    CHECK_EQ(r.cpu().a[7], kStack);
    // D0 went to the lowest address, A6 to the highest.
    CHECK_EQ(r.get32(kStack - 60), 0x11111111u);
    CHECK_EQ(r.get32(kStack - 4), 0x01010101u * 0x26);
}

// Hardware that notes every access. A read gives bytes that count up from
// the low byte of the address; the byte at $DFF006 is 1 from the fifth read
// of it on.
struct FakeHardware {
    struct Access {
        bool write;
        u32 address;
        u32 bytes;
        u32 value;
    };

    std::vector<Access> log;
    u32 beam_reads = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        FakeHardware& h = *static_cast<FakeHardware*>(ctx);
        u32 value = 0;
        for (u32 i = 0; i < bytes; ++i) {
            value = value << 8 | ((address + i) & 0xFF);
        }
        if (address == 0xDFF006 && bytes == 1) {
            value = ++h.beam_reads >= 5 ? 1 : 0;
        }
        h.log.push_back({false, address, bytes, value});
        return value;
    }

    static void write(void* ctx, u32 address, u32 bytes, u32 value) {
        static_cast<FakeHardware*>(ctx)->log.push_back({true, address, bytes, value});
    }

    HardwareHooks hooks(u32 start, u32 end) { return {&read, &write, this, start, end}; }
};

void check_access(const FakeHardware& h, usize n, bool write, u32 address, u32 bytes,
                  u32 value) {
    CHECK(n < h.log.size());
    if (n >= h.log.size()) {
        return;
    }
    CHECK_EQ(h.log[n].write, write);
    CHECK_EQ(h.log[n].address, address);
    CHECK_EQ(h.log[n].bytes, bytes);
    CHECK_EQ(h.log[n].value, value);
}

void hardware_takes_the_accesses_of_its_range() {
    FakeHardware h;
    Rig r;
    // Without hardware the range is memory.
    CHECK_EQ(r.go(r.place({0x33FC, 0x1234, 0x00DF, 0xF096})), ExitReason::Halt);
    CHECK_EQ(r.get16(0xDFF096), 0x1234u);

    CHECK(g_jit.set_hardware(h.hooks(0xA00000, 0x1000000)));
    r.put16(0xDFF096, 0);
    const u32 at = r.place({
        0x1039, 0x00BF, 0xE801,          // MOVE.B $BFE801,D0
        0x3239, 0x00DF, 0xF004,          // MOVE.W $DFF004,D1
        0x2439, 0x00DF, 0xF004,          // MOVE.L $DFF004,D2
        0x33FC, 0x1234, 0x00DF, 0xF096,  // MOVE.W #$1234,$DFF096
        0x08F9, 0x0001, 0x00BF, 0xE001,  // BSET #1,$BFE001
        0x48B9, 0x0003, 0x00DF, 0xF100,  // MOVEM.W D0-D1,$DFF100
        0x41F9, 0x00BF, 0xD101,          // LEA $BFD101,A0
        0x0188, 0x0000,                  // MOVEP.W D0,0(A0)
        0x23FC, 0xCAFE, 0xF00D, 0x009F, 0xFFFC,  // MOVE.L #$CAFEF00D,$9FFFFC
    });
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0] & 0xFF, 0x01u);
    CHECK_EQ(r.cpu().d[1] & 0xFFFF, 0x0405u);
    CHECK_EQ(r.cpu().d[2], 0x04050607u);
    CHECK_EQ(h.log.size(), 10u);
    check_access(h, 0, false, 0xBFE801, 1, 0x01);
    check_access(h, 1, false, 0xDFF004, 2, 0x0405);
    check_access(h, 2, false, 0xDFF004, 4, 0x04050607);
    check_access(h, 3, true, 0xDFF096, 2, 0x1234);
    check_access(h, 4, false, 0xBFE001, 1, 0x01);
    check_access(h, 5, true, 0xBFE001, 1, 0x03);
    check_access(h, 6, true, 0xDFF100, 2, 0x0001);
    check_access(h, 7, true, 0xDFF102, 2, 0x0405);
    check_access(h, 8, true, 0xBFD101, 1, 0x00);
    check_access(h, 9, true, 0xBFD103, 1, 0x01);
    CHECK_EQ(r.get16(0xDFF096), 0u);
    CHECK_EQ(r.get32(0x9FFFFC), 0xCAFEF00Du);

    // A write brings the hook only the bytes written, whatever else the
    // register holds: MOVEM.W D0,$DFF100 ; ST $BFE001.
    h.log.clear();
    r.cpu().d[0] = 0x12345678;
    CHECK_EQ(r.go(r.place({0x48B9, 0x0001, 0x00DF, 0xF100, 0x50F9, 0x00BF, 0xE001})),
             ExitReason::Halt);
    check_access(h, 0, true, 0xDFF100, 2, 0x5678);
    check_access(h, h.log.size() - 1, true, 0xBFE001, 1, 0xFF);

    // An odd word address faults before it reaches the hardware.
    h.log.clear();
    CHECK_EQ(r.go(r.place({0x3039, 0x00DF, 0xF005})), ExitReason::AddressError);
    CHECK_EQ(h.log.size(), 0u);

    // CMPI.B #1,$DFF006 ; BNE to it: a wait for the beam ends.
    CHECK_EQ(r.go(r.place({0x0C39, 0x0001, 0x00DF, 0xF006, 0x66F6})), ExitReason::Halt);
    CHECK_EQ(h.beam_reads, 5u);

    // The range need not lie in memory.
    h.log.clear();
    CHECK(g_jit.set_hardware(h.hooks(0x2000000, 0x2001000)));
    CHECK_EQ(r.go(r.place({0x1039, 0x0200, 0x0010})), ExitReason::Halt);
    check_access(h, 0, false, 0x2000010, 1, 0x10);
    CHECK_EQ(r.go(r.place({0x1039, 0x0200, 0x1000})), ExitReason::BusError);

    CHECK(!g_jit.set_hardware(HardwareHooks{}));
    CHECK(!g_jit.set_hardware(h.hooks(0x1000, 0x1000)));
}

// A write where there is no memory is lost and the program goes on if the
// hook says so; a read, and a change of a byte, still end the run.
void a_write_outside_memory_may_be_lost() {
    struct Losing : FakeHardware {
        bool loses = true;
        std::vector<Access> lost;
        static bool lose(void* ctx, u32 address, u32 bytes) {
            Losing& h = *static_cast<Losing*>(static_cast<FakeHardware*>(ctx));
            h.lost.push_back({true, address, bytes, 0});
            return h.loses;
        }
    };
    Losing h;
    Rig r;
    HardwareHooks hooks = h.hooks(0xA00000, 0x1000000);
    hooks.write_lost = &Losing::lose;
    CHECK(g_jit.set_hardware(hooks));

    // MOVE.B D0,(A0) ; MOVE.W D0,(A0) ; MOVE.L D0,(A0) ; MOVEM.L D1-D2,(A0) ;
    // MOVEQ #7,D3
    const u32 stores = r.place({0x1080, 0x3080, 0x2080, 0x48D0, 0x0006, 0x7607});
    const auto registers = [&r] {
        for (u32 n = 0; n < 8; ++n) {
            r.cpu().d[n] = 0x11111111 * (n + 1);
            r.cpu().a[n < 7 ? n : 0] = 0x01010100 * (n + 1);
        }
        r.cpu().a[0] = 0xF0000000;
    };
    registers();
    CHECK_EQ(r.go(stores), ExitReason::Halt);
    CHECK_EQ(h.lost.size(), 5u);
    const FakeHardware::Access want[] = {{true, 0xF0000000, 1, 0}, {true, 0xF0000000, 2, 0},
                           {true, 0xF0000000, 4, 0}, {true, 0xF0000000, 4, 0},
                           {true, 0xF0000004, 4, 0}};
    for (usize i = 0; i < 5 && i < h.lost.size(); ++i) {
        CHECK_EQ(h.lost[i].address, want[i].address);
        CHECK_EQ(h.lost[i].bytes, want[i].bytes);
    }
    CHECK_EQ(r.cpu().d[3], 7u);
    CHECK_EQ(r.cpu().a[0], 0xF0000000u);
    for (u32 n = 0; n < 8; ++n) {
        if (n != 3) {
            CHECK_EQ(r.cpu().d[n], 0x11111111 * (n + 1));
        }
    }

    // Over the end of memory nothing of it is stored.
    r.put16(kTestGuestBytes - 2, 0x1234);
    r.cpu().a[0] = kTestGuestBytes - 2;
    CHECK_EQ(r.go(r.place({0x2080})), ExitReason::Halt);
    CHECK_EQ(r.get16(kTestGuestBytes - 2), 0x1234u);

    // MOVE.L (A0),D0 ; BSET #1,(A0)
    h.lost.clear();
    r.cpu().a[0] = 0xF0000000;
    CHECK_EQ(r.go(r.place({0x2010})), ExitReason::BusError);
    CHECK_EQ(r.go(r.place({0x08D0, 0x0001})), ExitReason::BusError);
    CHECK_EQ(h.lost.size(), 0u);

    // An odd word address is an address error first.
    r.cpu().a[0] = 0xF0000001;
    CHECK_EQ(r.go(r.place({0x3080})), ExitReason::AddressError);
    CHECK_EQ(h.lost.size(), 0u);

    // Refused, it is the bus error it was, at the instruction.
    h.loses = false;
    registers();
    CHECK_EQ(r.go(stores), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0xF0000000u);
    CHECK_EQ(r.cpu().pc, stores);
    CHECK_EQ(h.lost.size(), 1u);
}

void bus_and_address_errors() {
    Rig r;
    r.program(kCode, {0x2010});  // MOVE.L (A0),D0
    r.cpu().a[0] = kTestGuestBytes - 2;
    r.cpu().d[0] = 0x5555;
    CHECK_EQ(r.go(), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes - 2);
    CHECK_EQ(r.cpu().pc, kCode);
    CHECK_EQ(r.cpu().d[0], 0x5555u);

    r.program(0x1100, {0x3010});  // MOVE.W (A0),D0
    r.cpu().a[0] = 0x4001;
    CHECK_EQ(r.go(0x1100), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x4001u);
    CHECK_EQ(r.cpu().pc, 0x1100u);

    // No guest address reaches past the end of guest memory.
    const u32 wild[] = {kTestGuestBytes, kTestGuestBytes - 1, 0x7FFFFFFE, 0xFFFFFFFC, 0xFFFFFFFE};
    for (u32 a : wild) {
        r.cpu().a[0] = a;
        const ExitReason want = (a & 1) != 0 ? ExitReason::AddressError : ExitReason::BusError;
        CHECK_EQ(r.go(), want);
        CHECK_EQ(r.cpu().fault_addr, a);
    }
    // MOVE.B D0,(A0) and MOVE.L D0,(A0): stores are checked as well.
    const u32 store_b = r.place({0x1080});
    const u32 store_l = r.place({0x2080});
    r.cpu().a[0] = 0xFFFFFFFF;
    CHECK_EQ(r.go(store_b), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0xFFFFFFFFu);
    r.cpu().a[0] = kTestGuestBytes - 1;
    CHECK_EQ(r.go(store_b), ExitReason::Halt);
    CHECK_EQ(r.get8(kTestGuestBytes - 1), r.cpu().d[0] & 0xFF);
    r.cpu().a[0] = 0x4003;
    CHECK_EQ(r.go(store_l), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x4003u);

    // A fetch from an odd address or past the end of memory.
    CHECK_EQ(r.go(0x1001), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x1001u);
    CHECK_EQ(r.go(kTestGuestBytes), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    // MOVE.L #imm,D0 whose immediate runs off the end.
    r.put16(kTestGuestBytes - 4, 0x203C);
    r.put16(kTestGuestBytes - 2, 0x1234);
    CHECK_EQ(r.go(kTestGuestBytes - 4), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
}

void endless_loop_runs_out_of_budget() {
    Rig r;
    r.code(kCode, {0x60FE});  // BRA.S *
    CHECK_EQ(r.go(kCode, 100), ExitReason::Budget);
    CHECK_EQ(r.cpu().pc, kCode);
    CHECK_EQ(r.go(kCode, 0), ExitReason::Budget);
}

// Each block the processor enters counts, so that a hardware hook can tell
// how much code ran between two of its calls.
void blocks_entered_counts_each_block() {
    Rig r;
    r.code(kCode, {0x60FE});  // BRA.S *
    const u64 before = g_jit.blocks_entered();
    CHECK_EQ(r.go(kCode, 100), ExitReason::Budget);
    CHECK_EQ(g_jit.blocks_entered() - before, 100u);
    CHECK_EQ(r.go(kCode, 7), ExitReason::Budget);
    CHECK_EQ(g_jit.blocks_entered() - before, 107u);
}

// Blocks that follow each other in a run leave what they leave when each is
// run alone: registers, memory, and the counts of blocks and cycles.
void a_run_of_blocks_matches_them_one_by_one() {
    CpuState cpu[2];
    u64 blocks[2]{};
    u64 cycles[2]{};
    u32 stored[2]{};
    for (u32 alone = 0; alone < 2; ++alone) {
        Rig r;
        r.cpu().a[7] = kStack;
        r.code(0x3000, {0xD480,    // ADD.L D0,D2
                        0x6402,    // BCC.S +2
                        0x5283,    // ADDQ.L #1,D3
                        0x4E75});  // RTS
        r.program(kCode, {0x303C, 0x012B,          // MOVE.W #299,D0
                          0x243C, 0xFFFF, 0xF000,  // MOVE.L #$FFFFF000,D2
                          0x4EB8, 0x3000,          // JSR $3000.w
                          0x21C2, 0x5000,          // MOVE.L D2,$5000.w
                          0x51C8, 0xFFF6});        // DBF D0,the JSR
        const u64 blocks_before = g_jit.blocks_entered();
        const u64 cycles_before = g_jit.cycles_run(0);
        if (alone == 0) {
            CHECK_EQ(r.go(), ExitReason::Halt);
        } else {
            ExitReason why = r.go(kCode, 1);
            for (u32 i = 0; i < 100000 && why == ExitReason::Budget; ++i) {
                why = r.go(r.cpu().pc, 1);
            }
            CHECK_EQ(why, ExitReason::Halt);
        }
        cpu[alone] = r.cpu();
        blocks[alone] = g_jit.blocks_entered() - blocks_before;
        cycles[alone] = g_jit.cycles_run(0) - cycles_before;
        stored[alone] = r.get32(0x5000);
    }
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(cpu[0].d[i], cpu[1].d[i]);
        CHECK_EQ(cpu[0].a[i], cpu[1].a[i]);
    }
    CHECK_EQ(cpu[0].d[3], 1u);
    CHECK_EQ(cpu[0].sr, cpu[1].sr);
    CHECK_EQ(stored[0], cpu[0].d[2]);
    CHECK_EQ(stored[0], stored[1]);
    CHECK(blocks[0] > 900u);
    CHECK_EQ(blocks[0], blocks[1]);
    CHECK_EQ(cycles[0], cycles[1]);
}

int g_native_calls = 0;

void native_seven(void* ctx, Machine& m) {
    CHECK(ctx == &g_native_calls);
    ++g_native_calls;
    CHECK(std::strcmp(m.jit->current_native(), "seven") == 0);
    m.cpu.d[0] = 7;
}

void native_nested(void* ctx, Machine& m) {
    const u32 entry = *static_cast<u32*>(ctx);
    const u32 sp = m.cpu.a[7];
    CHECK_EQ(m.jit->call_guest(entry, 1000), ExitReason::Returned);
    CHECK_EQ(m.cpu.exit, ExitReason::None);
    CHECK_EQ(m.cpu.a[7], sp);
    m.cpu.d[3] += 1;
    CHECK(std::strcmp(m.jit->current_native(), "nested") == 0);
}

void natives_are_called_by_their_aline_opcode() {
    Rig r;
    g_native_calls = 0;
    const u16 id = g_jit.add_native(native_seven, &g_native_calls, "seven");
    CHECK_EQ(id, 2u);
    // The library vector: the A-line opcode and RTS.
    r.code(0x3000, {static_cast<u16>(0xA000 | id), 0x4E75});
    // JSR $3000.w ; MOVE.L D0,D1
    r.program(kCode, {0x4EB8, 0x3000, 0x2200});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_native_calls, 1);
    CHECK(g_jit.current_native() == nullptr);
    CHECK_EQ(r.cpu().d[1], 7u);
    CHECK_EQ(r.cpu().a[7], kStack);

    // An id nobody registered stops the run at its opcode, logged.
    g_lines.clear();
    g_log = capture;
    r.program(0x1100, {0x7001, 0xA064});
    CHECK_EQ(r.go(0x1100), ExitReason::Unimplemented);
    CHECK_EQ(r.cpu().pc, 0x1102u);
    CHECK_EQ(r.cpu().d[0], 1u);
    g_log = nullptr;
    CHECK_EQ(g_lines.size(), 1u);
    CHECK(!g_lines.empty() && g_lines[0] == "native: unknown A-line id 100");
    // The reserved ids.
    r.code(0x1200, {0xA001});
    CHECK_EQ(r.go(0x1200), ExitReason::Returned);
    r.code(0x1300, {0xA000});
    CHECK_EQ(r.go(0x1300), ExitReason::Halt);

    // Ids run out at 0xFFF.
    for (u32 n = 3; n <= 0xFFF; ++n) {
        CHECK_EQ(g_jit.add_native(native_seven, &g_native_calls, "more"), n);
    }
    CHECK_EQ(g_jit.add_native(native_seven, &g_native_calls, "full"), 0u);
    CHECK_EQ(g_jit.add_native(nullptr, nullptr, "none"), 0u);
}

int g_frame_value = 0;
int g_frame_tag = 0;
int g_other_tag = 0;
bool g_could_continue = false;

void native_jumper(void* ctx, Machine& m) {
    // The frame is the running task's, and natives start with the one
    // the native around them left; only its own tag finds it.
    CHECK(m.jit->native_frame_for(&g_frame_tag) == nullptr);
    const Jit::NativeFrame outer = m.jit->native_frame();
    m.jit->set_native_frame(Jit::NativeFrame{&g_frame_tag, &g_frame_value});
    CHECK(m.jit->native_frame_for(&g_frame_tag) == &g_frame_value);
    CHECK(m.jit->native_frame_for(&g_other_tag) == nullptr);
    m.jit->set_native_frame(outer);
    g_could_continue = m.jit->can_continue();
    m.jit->continue_at(*static_cast<u32*>(ctx));
}

void a_native_can_go_on_elsewhere() {
    Rig r;
    g_native_calls = 0;
    static u32 target = 0x2100;
    const u16 jumper = g_jit.add_native(native_jumper, &target, "jumper");
    const u16 seven = g_jit.add_native(native_seven, &g_native_calls, "seven");
    r.code(0x3000, {static_cast<u16>(0xA000 | jumper), 0x4E75});
    r.code(0x3100, {static_cast<u16>(0xA000 | seven), 0x4E75});
    // MOVEQ #5,D2 ; RTS: the code the jumper goes on at, which returns to
    // the JSR's caller.
    r.code(0x2100, {0x7405, 0x4E75});
    // JSR $3000.w ; MOVE.L D2,D5 ; JSR $3100.w ; MOVE.L D0,D6
    r.program(kCode, {0x4EB8, 0x3000, 0x2A02, 0x4EB8, 0x3100, 0x2C00});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK(g_could_continue);
    CHECK_EQ(r.cpu().d[5], 5u);
    CHECK_EQ(r.cpu().d[6], 7u);
    CHECK_EQ(g_native_calls, 1);
    CHECK_EQ(r.cpu().a[7], kStack);

    // Called directly, the native cannot go on elsewhere: the pc stays.
    g_could_continue = true;
    r.cpu().pc = 0x1234;
    CHECK(g_jit.call_native(jumper));
    CHECK(!g_could_continue);
    CHECK_EQ(r.cpu().pc, 0x1234u);
    CHECK(!g_jit.can_continue());

    // The frame goes with the run state, as each task's does.
    g_jit.set_native_frame(Jit::NativeFrame{&g_frame_tag, &g_frame_value});
    const Jit::RunState state = g_jit.save_run_state();
    g_jit.set_native_frame(Jit::NativeFrame{});
    g_jit.restore_run_state(state);
    CHECK(g_jit.native_frame_for(&g_frame_tag) == &g_frame_value);
    g_jit.set_native_frame(Jit::NativeFrame{});
}

void flush_drops_translations() {
    Rig r;
    r.program(kCode, {0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    r.code(kCode, {0x7002});     // MOVEQ #2,D0
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);  // still the cached block
    g_jit.flush();
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

// A CACR clear sets the stale mark, which the next chain's flush drops.
void the_drop_counters_count_a_cache_clear() {
    Rig r;
    constexpr u32 kPlain = 0x2000;
    // MOVEQ #8,D0 ; MOVEC D0,CACR ; NOP ; NOP ; NOP ; JMP kHaltStub
    r.program(kCode, {0x7008, 0x4E7B, 0x0002, 0x4E71, 0x4E71, 0x4E71});
    r.program(kPlain, {0x7001});
    Processor p020(r.m.mem);
    Processor p000(r.m.mem);
    p020.jit->set_cpu_model(CpuModel::M68020);
    p020.m.cpu.sr = 0x2700;
    for (u32 i = 0; i < 2; ++i) {
        p020.m.cpu.pc = kCode;
        p020.m.cpu.exit = ExitReason::None;
        CHECK_EQ(p020.jit->run(100000), ExitReason::Halt);
    }
    CHECK(p020.jit->cache_clear_count() >= 1u);
    CHECK(p020.jit->flush_count() >= 1u);
    CHECK(p020.jit->dropped_block_count() >= 1u);
    p000.m.cpu.sr = 0x2700;
    p000.m.cpu.pc = kPlain;
    p000.m.cpu.exit = ExitReason::None;
    CHECK_EQ(p000.jit->run(100000), ExitReason::Halt);
    CHECK_EQ(p000.m.cpu.d[0], 1u);
    CHECK_EQ(p000.jit->cache_clear_count(), 0u);
}

void code_region_accessors_report_used_and_total() {
    Rig r(1 << 16);
    CHECK_EQ(g_jit.code_total(), usize{1} << 16);
    const usize after_init = g_jit.code_used();
    CHECK(after_init > 0);
    CHECK(after_init <= g_jit.code_total());

    r.program(kCode, {0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK(g_jit.code_used() > after_init);
    CHECK(g_jit.code_used() <= g_jit.code_total());

    g_jit.flush();
    CHECK_EQ(g_jit.code_used(), after_init);
}

void small_region_flushes_and_completes() {
    // The program below translates to far more than 4 KiB, so the region
    // fills and is flushed several times on the way.
    Rig r(4096);
    u32 at = kCode;
    for (u32 n = 0; n < 400; ++n) {
        at = r.code(at, {0x5280, 0x20C0});  // ADDQ.L #1,D0 ; MOVE.L D0,(A0)+
    }
    r.program(at, {});
    r.cpu().a[0] = 0x40000;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 400u);
    CHECK_EQ(r.cpu().a[0], 0x40000u + 1600);
    for (u32 n = 0; n < 400; ++n) {
        CHECK_EQ(r.get32(0x40000 + 4 * n), n + 1);
    }
    // And again, now from a region that holds the end of the program.
    r.cpu().d[0] = 0;
    r.cpu().a[0] = 0x40000;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 400u);
}

void call_guest_returns_through_the_stub() {
    Rig r;
    r.code(0x2000, {0x7609, 0x4E75});  // MOVEQ #9,D3 ; RTS
    r.cpu().pc = 0x1234;
    r.cpu().sr = 0x0015;  // X, Z and C set: MOVEQ clears Z and C
    CHECK_EQ(g_jit.call_guest(0x2000, 1000), ExitReason::Returned);
    CHECK_EQ(r.cpu().d[3], 9u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().pc, 0x1234u);
    CHECK_EQ(r.cpu().sr, 0x0015u);  // the caller's flags come back
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    CHECK_EQ(r.get16(kReturnStub), 0xA001u);
    CHECK_EQ(r.get16(kReturnStub + 2), 0x4E75u);
    CHECK_EQ(r.get16(kHaltStub), 0xA000u);
    CHECK_EQ(r.get16(kHaltStub + 2), 0x4E75u);

    // From inside a native, during a run.
    static u32 entry = 0x2000;
    const u16 id = g_jit.add_native(native_nested, &entry, "nested");
    r.code(0x3000, {static_cast<u16>(0xA000 | id), 0x4E75});
    r.program(kCode, {0x4EB8, 0x3000, 0x2803});  // JSR $3000.w ; MOVE.L D3,D4
    r.cpu().d[3] = 0;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[4], 10u);
    CHECK_EQ(r.cpu().a[7], kStack);

    // A fault inside the called code ends the outer run too.
    r.code(0x2000, {0x2010, 0x4E75});  // MOVE.L (A0),D0 ; RTS
    g_jit.flush();
    r.cpu().a[0] = 1;
    CHECK_EQ(g_jit.call_guest(0x2000, 1000), ExitReason::AddressError);

    // A stack the return address cannot be pushed on.
    r.cpu().a[7] = 3;
    CHECK_EQ(g_jit.call_guest(0x2000, 1000), ExitReason::AddressError);
    CHECK_EQ(r.cpu().a[7], 3u);
}

// --- the instruction families ------------------------------------------

void addressing_modes_read() {
    Rig r;
    r.put32(0x4000, 0x11111111);
    r.put32(0x4004, 0x22222222);
    r.put32(0x4010, 0x33333333);
    r.put32(0x4020, 0x44444444);
    r.put32(0x4030, 0x55555555);
    r.put32(0x4040, 0x66666666);
    r.put32(0x7FF0, 0x77777777);
    // MOVE.L (A0),D0 ; MOVE.L (A0)+,D1 ; MOVE.L -(A1),D2 ; MOVE.L 8(A2),D3
    // MOVE.L -4(A2,D4.W),D5 ; MOVE.L 2(A2,A3.L),D6 ; MOVE.L $4010.W,D7
    r.program(kCode, {0x2010, 0x2218, 0x2421, 0x262A, 0x0008, 0x2A32, 0x40FC, 0x2C32, 0xB802,
                      0x2E38, 0x4010});
    r.cpu().a[0] = 0x4000;
    r.cpu().a[1] = 0x4008;
    r.cpu().a[2] = 0x4008;
    r.cpu().d[4] = 0xABCD001C;  // the word index is 0x001C
    r.cpu().a[3] = 0x36;        // a long index
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x11111111u);
    CHECK_EQ(r.cpu().d[1], 0x11111111u);
    CHECK_EQ(r.cpu().a[0], 0x4004u);
    CHECK_EQ(r.cpu().d[2], 0x22222222u);
    CHECK_EQ(r.cpu().a[1], 0x4004u);
    CHECK_EQ(r.cpu().d[3], 0x33333333u);
    CHECK_EQ(r.cpu().d[5], 0x44444444u);
    CHECK_EQ(r.cpu().d[6], 0x66666666u);
    CHECK_EQ(r.cpu().d[7], 0x33333333u);

    // A negative word index: D4.W = -8.
    const u32 neg = r.place({0x2A32, 0x40FC});
    r.cpu().d[4] = 0x0000FFF8;
    r.cpu().a[2] = 0x4010;
    CHECK_EQ(r.go(neg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[5], 0x22222222u);

    // MOVE.L $00004020.L,D0 ; MOVE.L (16,PC),D1 ; MOVE.L (12,PC,D4.W),D2 ;
    // MOVE.L #$12345678,D3 ; JMP halt ; then two longs of data.
    const u32 at = 0x1200;
    r.code(at, {0x2039, 0x0000, 0x4020, 0x223A, 0x0010, 0x243B, 0x400C, 0x263C, 0x1234, 0x5678,
                kJmpHalt[0], kJmpHalt[1], 0xCAFE, 0xF00D, 0xBEEF, 0x0001});
    // (16,PC) at 0x1208 reads 0x1218; (12,PC,D4.W) at 0x120C with D4 = 4
    // reads 0x121C.
    r.cpu().d[4] = 4;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x44444444u);
    CHECK_EQ(r.cpu().d[1], 0xCAFEF00Du);
    CHECK_EQ(r.cpu().d[2], 0xBEEF0001u);
    CHECK_EQ(r.cpu().d[3], 0x12345678u);

    // Byte (A7)+ and -(A7) move the stack pointer by two.
    const u32 pop = r.place({0x101F});
    const u32 bytes = r.place({0x1227, 0x1418});
    r.put8(kStack, 0xAB);
    r.cpu().a[0] = 0x4000;
    CHECK_EQ(r.go(pop), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack + 2);
    CHECK_EQ(r.go(bytes), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().d[0] & 0xFF, 0xABu);
    CHECK_EQ(r.cpu().d[1] & 0xFF, 0xABu);
    CHECK_EQ(r.cpu().a[0], 0x4001u);
    CHECK_EQ(r.cpu().d[2] & 0xFF, 0x11u);

    // A word read of an address register.
    const u32 an = r.place({0x3608});  // MOVE.W A0,D3
    r.cpu().a[0] = 0x12348765;
    r.cpu().d[3] = 0xFFFFFFFF;
    r.cpu().sr = 0;
    CHECK_EQ(r.go(an), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[3], 0xFFFF8765u);
    CHECK_EQ(r.cpu().sr & 0x1F, kN);
}

void addressing_modes_write() {
    Rig r;
    // MOVE.L D0,(A0) ; MOVE.W D1,(A1)+ ; MOVE.B D2,-(A2) ; MOVE.L D3,16(A3)
    // MOVE.L D4,-2(A3,D5.L) ; MOVE.L D5,$5000.W ; MOVE.L D6,$5010.L
    // MOVE.L (A0)+,(A1)+
    r.program(kCode, {0x2080, 0x32C1, 0x1502, 0x2743, 0x0010, 0x2784, 0x58FE, 0x21C5, 0x5000,
                      0x23C6, 0x0000, 0x5010, 0x22D8});
    CpuState& c = r.cpu();
    c.d[0] = 0x01020304;
    c.d[1] = 0xAAAA0506;
    c.d[2] = 0xBBBBBB07;
    c.d[3] = 0x08090A0B;
    c.d[4] = 0x0C0D0E0F;
    c.d[5] = 0x00000022;
    c.d[6] = 0x10111213;
    c.a[0] = 0x4000;
    c.a[1] = 0x4100;
    c.a[2] = 0x4201;
    c.a[3] = 0x4300;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(0x4000), 0x01020304u);
    CHECK_EQ(r.get16(0x4100), 0x0506u);
    CHECK_EQ(c.a[2], 0x4200u);
    CHECK_EQ(r.get8(0x4200), 0x07u);
    CHECK_EQ(r.get32(0x4310), 0x08090A0Bu);
    CHECK_EQ(r.get32(0x4320), 0x0C0D0E0Fu);
    CHECK_EQ(r.get32(0x5000), 0x00000022u);
    CHECK_EQ(r.get32(0x5010), 0x10111213u);
    CHECK_EQ(r.get32(0x4102), 0x01020304u);
    CHECK_EQ(c.a[0], 0x4004u);
    CHECK_EQ(c.a[1], 0x4106u);
}

void moves_set_flags_and_keep_upper_bits() {
    Rig r;
    // MOVE.B #$80,D0 ; MOVE.W #0,D1
    r.program(kCode, {0x103C, 0x0080, 0x323C, 0x0000});
    r.cpu().d[0] = 0x12345678;
    r.cpu().d[1] = 0x9ABCDEF0;
    r.cpu().sr = kX | kV | kC;
    const u32 one = r.place({0x103C, 0x0080});
    CHECK_EQ(r.go(one), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345680u);
    CHECK_EQ(r.cpu().sr, kX | kN);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x9ABC0000u);
    CHECK_EQ(r.cpu().sr, kX | kZ);

    // MOVEA.W #$8000,A0 sign-extends and leaves the flags alone;
    // MOVEA.L D0,A1 ; MOVE.L A7,D0.
    const u32 movea = r.place({0x307C, 0x8000, 0x2240, 0x200F});
    r.cpu().sr = kC;
    CHECK_EQ(r.go(movea), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], 0xFFFF8000u);
    CHECK_EQ(r.cpu().a[1], 0x12345680u);
    CHECK_EQ(r.cpu().d[0], kStack);
    CHECK_EQ(r.cpu().sr, 0u);

    // MOVEQ #-1,D2 sign-extends to the whole register.
    const u32 moveq = r.place({0x74FF});
    CHECK_EQ(r.go(moveq), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 0xFFFFFFFFu);
    CHECK_EQ(r.cpu().sr, kN);
}

void lea_pea_and_friends() {
    Rig r;
    // LEA 8(A0),A1 ; LEA (4,PC),A2 ; LEA 3(A0,D0.W),A3 ; PEA $1234.W ; PEA (A0)
    r.program(kCode, {0x43E8, 0x0008, 0x45FA, 0x0004, 0x47F0, 0x0003, 0x4878, 0x1234, 0x4850});
    r.cpu().a[0] = 0x4000;
    r.cpu().d[0] = 0x10;
    r.cpu().sr = kZ;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[1], 0x4008u);
    CHECK_EQ(r.cpu().a[2], kCode + 4 + 2 + 4);
    CHECK_EQ(r.cpu().a[3], 0x4013u);
    CHECK_EQ(r.cpu().a[7], kStack - 8);
    CHECK_EQ(r.get32(kStack - 4), 0x1234u);
    CHECK_EQ(r.get32(kStack - 8), 0x4000u);
    CHECK_EQ(r.cpu().sr, kZ);

    // EXT.W ; EXT.L ; SWAP ; EXG D0,D1 ; EXG A0,A1 ; EXG D0,A0 ; NOP
    const u32 ext = r.place({0x4880});
    r.cpu().d[0] = 0x12345680;
    CHECK_EQ(r.go(ext), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x1234FF80u);
    CHECK_EQ(r.cpu().sr, kN);
    const u32 extl = r.place({0x48C0});
    r.cpu().d[0] = 0xFFFF7FFF;
    CHECK_EQ(r.go(extl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x00007FFFu);
    CHECK_EQ(r.cpu().sr, 0u);
    const u32 swap = r.place({0x4840});
    r.cpu().d[0] = 0x80001234;
    CHECK_EQ(r.go(swap), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12348000u);
    CHECK_EQ(r.cpu().sr, 0u);
    const u32 exg = r.place({0xC141, 0xC149, 0xC188, 0x4E71});
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 2;
    r.cpu().a[0] = 3;
    r.cpu().a[1] = 4;
    r.cpu().sr = kN | kC;
    CHECK_EQ(r.go(exg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 4u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().a[0], 2u);
    CHECK_EQ(r.cpu().a[1], 3u);
    CHECK_EQ(r.cpu().sr, kN | kC);

    // CLR.B D0 ; CLR.W (A0) ; CLR.L D1
    const u32 clr = r.place({0x4200, 0x4250, 0x4281});
    r.cpu().d[0] = 0x123456FF;
    r.cpu().d[1] = 0xFFFFFFFF;
    r.cpu().a[0] = 0x4000;
    r.put32(0x4000, 0xFFFFFFFF);
    r.cpu().sr = kX | kN | kV | kC;
    CHECK_EQ(r.go(clr), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345600u);
    CHECK_EQ(r.cpu().d[1], 0u);
    CHECK_EQ(r.get32(0x4000), 0x0000FFFFu);
    CHECK_EQ(r.cpu().sr, kX | kZ);
}

// One opcode on D0 and D1 against its reference over many operand pairs.
template <typename Ref>
void check_binary(Rig& r, u16 opcode, int bits, Ref ref, bool exhaustive) {
    const u32 at = r.place({opcode});
    Lcg lcg;
    auto one = [&](u32 d, u32 s, u16 ccr) {
        r.cpu().d[0] = d;
        r.cpu().d[1] = s;
        r.cpu().sr = static_cast<u16>(0x2700 | ccr);
        CHECK_EQ(r.go(at), ExitReason::Halt);
        const Result want = ref(d, s, ccr, bits);
        if (r.cpu().d[0] != merge(d, want.value, bits) ||
            r.cpu().sr != (0x2700 | want.ccr)) {
            std::fprintf(stderr, "opcode %04x d=%08x s=%08x ccr=%02x: got %08x/%02x, want %08x/%02x\n",
                         opcode, d, s, ccr, r.cpu().d[0], r.cpu().sr & 0xFF,
                         merge(d, want.value, bits), want.ccr);
        }
        CHECK_EQ(r.cpu().d[0], merge(d, want.value, bits));
        CHECK_EQ(r.cpu().sr, 0x2700 | want.ccr);
    };
    if (exhaustive) {
        for (u32 d = 0; d < 256; ++d) {
            for (u32 s = 0; s < 256; ++s) {
                const u16 ccr = static_cast<u16>(lcg.next() & 0x1F);
                one(0xA5A5A500 | d, 0x5A5A5A00 | s, ccr);
            }
        }
    }
    for (u32 d : kEdges) {
        for (u32 s : kEdges) {
            one(d, s, static_cast<u16>(lcg.next() & 0x1F));
            one(d, s, kX | kZ);
            one(d, s, 0);
        }
    }
    for (int n = 0; n < 2000; ++n) {
        one(lcg.next(), lcg.next(), static_cast<u16>(lcg.next() & 0x1F));
    }
}

void arithmetic_flags_match_the_reference() {
    Rig r;
    for (int bits : {8, 16, 32}) {
        const u16 sz = static_cast<u16>(size_bits(bits) << 6);
        const bool all = bits == 8;
        check_binary(r, 0xD001 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) { return ref_add(d, s, false, ccr, b); }, all);
        check_binary(r, 0x9001 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) { return ref_sub(d, s, false, ccr, b); }, all);
        check_binary(r, 0xD101 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) { return ref_add(d, s, true, ccr, b); }, all);
        check_binary(r, 0x9101 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) { return ref_sub(d, s, true, ccr, b); }, all);
        check_binary(r, 0xB001 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) {
                         Result x = ref_sub(d, s, false, ccr, b);
                         return Result{d, static_cast<u16>((x.ccr & 0x0F) | (ccr & kX))};
                     },
                     all);
        // NEG and NEGX take only D0; D1 plays no part.
        check_binary(r, 0x4400 | sz, bits,
                     [](u32 d, u32, u16 ccr, int b) { return ref_sub(0, d, false, ccr, b); }, all);
        check_binary(r, 0x4000 | sz, bits,
                     [](u32 d, u32, u16 ccr, int b) { return ref_sub(0, d, true, ccr, b); }, all);
        // AND, OR, EOR D1,D0 and NOT, TST.
        check_binary(r, 0xC001 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) {
                         return Result{d & s, logic_ccr(d & s, ccr, b)};
                     },
                     false);
        check_binary(r, 0x8001 | sz, bits,
                     [](u32 d, u32 s, u16 ccr, int b) {
                         return Result{d | s, logic_ccr(d | s, ccr, b)};
                     },
                     false);
        check_binary(r, 0xB300 | sz, bits,  // EOR D1,D0
                     [](u32 d, u32 s, u16 ccr, int b) {
                         return Result{d ^ s, logic_ccr(d ^ s, ccr, b)};
                     },
                     false);
        check_binary(r, 0x4600 | sz, bits,
                     [](u32 d, u32, u16 ccr, int b) { return Result{~d, logic_ccr(~d, ccr, b)}; },
                     false);
        check_binary(r, 0x4A00 | sz, bits,
                     [](u32 d, u32, u16 ccr, int b) { return Result{d, logic_ccr(d, ccr, b)}; },
                     false);
        // MOVE D1,D0.
        const u16 move = static_cast<u16>(bits == 8 ? 0x1001 : (bits == 16 ? 0x3001 : 0x2001));
        check_binary(r, move, bits,
                     [](u32, u32 s, u16 ccr, int b) { return Result{s, logic_ccr(s, ccr, b)}; },
                     false);
    }
    // MULU.W D1,D0 and MULS.W D1,D0.
    check_binary(r, 0xC0C1, 32,
                 [](u32 d, u32 s, u16 ccr, int) {
                     const u32 p = (d & 0xFFFF) * (s & 0xFFFF);
                     return Result{p, logic_ccr(p, ccr, 32)};
                 },
                 false);
    check_binary(r, 0xC1C1, 32,
                 [](u32 d, u32 s, u16 ccr, int) {
                     const u32 p = static_cast<u32>(static_cast<__INT32_TYPE__>(
                         static_cast<__INT16_TYPE__>(d) * static_cast<__INT16_TYPE__>(s)));
                     return Result{p, logic_ccr(p, ccr, 32)};
                 },
                 false);
}

void arithmetic_with_other_operands() {
    Rig r;
    // ADDA.W D1,A0 ; ADDA.L D1,A1 ; SUBA.W D1,A2 ; ADDQ.W #1,A3 ; SUBQ.L #8,A4
    const u32 adda = r.place({0xD0C1, 0xD3C1, 0x94C1, 0x524B, 0x518C});
    r.cpu().d[1] = 0x0001FFFF;
    r.cpu().a[0] = 0x10;
    r.cpu().a[1] = 0x10;
    r.cpu().a[2] = 0x10;
    r.cpu().a[3] = 0xFFFF;
    r.cpu().a[4] = 4;
    r.cpu().sr = kZ;
    CHECK_EQ(r.go(adda), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], 0x0Fu);
    CHECK_EQ(r.cpu().a[1], 0x2000Fu);
    CHECK_EQ(r.cpu().a[2], 0x11u);
    CHECK_EQ(r.cpu().a[3], 0x10000u);
    CHECK_EQ(r.cpu().a[4], 0xFFFFFFFCu);
    CHECK_EQ(r.cpu().sr, kZ);

    // CMPA.W D1,A0 compares the sign-extended word with the whole of A0.
    const u32 cmpa = r.place({0xB0C1});
    r.cpu().d[1] = 0xFFFF;
    r.cpu().a[0] = 0xFFFFFFFF;
    CHECK_EQ(r.go(cmpa), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, kZ);
    r.cpu().a[0] = 0x0000FFFF;
    CHECK_EQ(r.go(cmpa), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, kC);
    const u32 cmpal = r.place({0xB1C1});  // CMPA.L D1,A0
    r.cpu().d[1] = 1;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.go(cmpal), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, kN | kC);

    // ADDI.L #$10000,(A0) ; SUBI.B #1,D0 ; CMPI.W #5,D1
    const u32 imm = r.place({0x0690, 0x0001, 0x0000, 0x0400, 0x0001, 0x0C41, 0x0005});
    r.cpu().a[0] = 0x4000;
    r.put32(0x4000, 0xFFFF0000);
    r.cpu().d[0] = 0x100;
    r.cpu().d[1] = 5;
    CHECK_EQ(r.go(imm), ExitReason::Halt);
    CHECK_EQ(r.get32(0x4000), 0u);
    CHECK_EQ(r.cpu().d[0], 0x1FFu);
    CHECK_EQ(r.cpu().sr, kX | kZ);  // X and C from SUBI, then Z from CMPI

    // CMPM.B (A0)+,(A1)+
    const u32 cmpm = r.place({0xB308});
    r.cpu().a[0] = 0x4000;
    r.cpu().a[1] = 0x4100;
    r.put8(0x4000, 0x01);
    r.put8(0x4100, 0x80);
    r.cpu().sr = 0;
    CHECK_EQ(r.go(cmpm), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], 0x4001u);
    CHECK_EQ(r.cpu().a[1], 0x4101u);
    CHECK_EQ(r.cpu().sr, kV);

    // ADDX.B -(A0),-(A1) ; SUBX.L -(A0),-(A1)
    const u32 addx = r.place({0xD308});
    r.cpu().a[0] = 0x4001;
    r.cpu().a[1] = 0x4101;
    r.put8(0x4000, 0xFF);
    r.put8(0x4100, 0x00);
    r.cpu().sr = kX | kZ;
    CHECK_EQ(r.go(addx), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4100), 0u);
    CHECK_EQ(r.cpu().sr, kX | kZ | kC);
    CHECK_EQ(r.cpu().a[0], 0x4000u);
    CHECK_EQ(r.cpu().a[1], 0x4100u);
    const u32 subx = r.place({0x9388});
    r.cpu().a[0] = 0x4008;
    r.cpu().a[1] = 0x4108;
    r.put32(0x4004, 1);
    r.put32(0x4104, 3);
    r.cpu().sr = kX | kZ;
    CHECK_EQ(r.go(subx), ExitReason::Halt);
    CHECK_EQ(r.get32(0x4104), 1u);
    CHECK_EQ(r.cpu().sr, 0u);
    CHECK_EQ(r.cpu().a[1], 0x4104u);

    // NEG.W (A0) ; TST.L -(A0)
    const u32 neg = r.place({0x4450, 0x4AA0});
    r.cpu().a[0] = 0x4004;
    r.put32(0x4000, 0x80000000);
    r.put16(0x4004, 0x8000);
    CHECK_EQ(r.go(neg), ExitReason::Halt);
    CHECK_EQ(r.get16(0x4004), 0x8000u);
    CHECK_EQ(r.cpu().a[0], 0x4000u);
    CHECK_EQ(r.cpu().sr, kX | kN);  // NEG left X; TST sets N, clears V and C
}

void logic_with_other_operands() {
    Rig r;
    // ANDI.B #$0F,D0 ; ORI.W #$8000,(A0) ; EORI.L #-1,D1 ; AND.L D2,(A0)
    const u32 at = r.place({0x0200, 0x000F, 0x0050, 0x8000, 0x0A81, 0xFFFF, 0xFFFF, 0xC590});
    r.cpu().d[0] = 0x123456F3;
    r.cpu().d[1] = 0x0F0F0F0F;
    r.cpu().d[2] = 0xFFFF0000;
    r.cpu().a[0] = 0x4000;
    r.put32(0x4000, 0x00010001);
    r.cpu().sr = kX | kC | kV;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345603u);
    CHECK_EQ(r.cpu().d[1], 0xF0F0F0F0u);
    CHECK_EQ(r.get32(0x4000), 0x80010000u);
    CHECK_EQ(r.cpu().sr, kX | kN);
}

void shifts_match_the_reference() {
    Rig r;
    const ShiftKind kinds[] = {ShiftKind::Asl, ShiftKind::Asr, ShiftKind::Lsl,
                               ShiftKind::Lsr, ShiftKind::Rol, ShiftKind::Ror};
    // Type in bits 4-3 (register form) and the direction bit 8.
    const u16 type[] = {0x0100, 0x0000, 0x0108, 0x0008, 0x0118, 0x0018};
    Lcg lcg;
    for (int k = 0; k < 6; ++k) {
        for (int bits : {8, 16, 32}) {
            const u16 sz = static_cast<u16>(size_bits(bits) << 6);
            // xxx.s D1,D0
            const u32 reg = r.place({static_cast<u16>(0xE220 | type[k] | sz)});
            auto check_one = [&](u32 at, u32 v, u32 count_reg, u32 count, u16 ccr) {
                r.cpu().d[0] = v;
                r.cpu().d[1] = count_reg;
                r.cpu().sr = static_cast<u16>(0x2700 | ccr);
                CHECK_EQ(r.go(at), ExitReason::Halt);
                const Result want = ref_shift(kinds[k], v, count, ccr, bits);
                if (r.cpu().d[0] != merge(v, want.value, bits) ||
                    r.cpu().sr != (0x2700 | want.ccr)) {
                    std::fprintf(stderr, "shift %d.%d v=%08x n=%u ccr=%02x: got %08x/%02x, want %08x/%02x\n",
                                 k, bits, v, count, ccr, r.cpu().d[0], r.cpu().sr & 0xFF,
                                 merge(v, want.value, bits), want.ccr);
                }
                CHECK_EQ(r.cpu().d[0], merge(v, want.value, bits));
                CHECK_EQ(r.cpu().sr, 0x2700 | want.ccr);
            };
            for (u32 count = 0; count < 70; ++count) {
                for (u32 v : kEdges) {
                    // Only the low six bits of the count register count.
                    const u32 count_reg = (lcg.next() & ~63u) | (count & 63);
                    check_one(reg, v, count_reg, count & 63, kX | kV | kC);
                    check_one(reg, v, count_reg, count & 63, kZ | kN);
                }
                check_one(reg, lcg.next(), count, count & 63, static_cast<u16>(lcg.next() & 0x1F));
            }
            // xxx.s #n,D0 for n = 1..8
            for (u32 n = 1; n <= 8; ++n) {
                const u32 imm = r.place({static_cast<u16>(0xE000 | ((n & 7) << 9) | type[k] | sz)});
                for (u32 v : kEdges) {
                    check_one(imm, v, 0, n, static_cast<u16>(lcg.next() & 0x1F));
                }
            }
        }
        // xxx.W (A0)
        const u16 mem_type[] = {0xE1D0, 0xE0D0, 0xE3D0, 0xE2D0, 0xE7D0, 0xE6D0};
        const u32 mem = r.place({mem_type[k]});
        for (u32 v : kEdges) {
            const u16 ccr = static_cast<u16>(lcg.next() & 0x1F);
            r.cpu().a[0] = 0x4000;
            r.put16(0x4000, v);
            r.cpu().sr = ccr;
            CHECK_EQ(r.go(mem), ExitReason::Halt);
            const Result want = ref_shift(kinds[k], v, 1, ccr, 16);
            CHECK_EQ(r.get16(0x4000), want.value);
            CHECK_EQ(r.cpu().sr, want.ccr);
        }
    }
    // LSR.W (A0)+ moves A0 on by one word.
    const u32 post = r.place({0xE2D8});
    r.cpu().a[0] = 0x4000;
    CHECK_EQ(r.go(post), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], 0x4002u);
}

void bit_operations() {
    Rig r;
    // BTST #3,D0 ; BCHG D1,D0
    const u32 reg = r.place({0x0800, 0x0003, 0x0340});
    r.cpu().d[0] = 0x00000008;
    r.cpu().d[1] = 35;  // bit 3 again: modulo 32 on a register
    r.cpu().sr = kX | kN | kV | kC;
    CHECK_EQ(r.go(reg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().sr, kX | kN | kV | kC);  // bit was set, so Z clear both times
    r.cpu().d[1] = 31;
    const u32 bchg = r.place({0x0340});
    CHECK_EQ(r.go(bchg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x80000000u);
    CHECK_EQ(r.cpu().sr, kX | kN | kV | kC | kZ);

    // BCLR #1,(A0) ; BSET D1,(A0)+ (bit 9 modulo 8 is bit 1 on memory)
    const u32 mem = r.place({0x0890, 0x0001, 0x03D8});
    r.cpu().a[0] = 0x4000;
    r.put8(0x4000, 0x03);
    r.cpu().d[1] = 9;
    r.cpu().sr = 0;
    CHECK_EQ(r.go(mem), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4000), 0x03u);
    CHECK_EQ(r.cpu().a[0], 0x4001u);
    CHECK_EQ(r.cpu().sr, kZ);  // BSET found bit 1 clear after BCLR

    // BTST D1,#$10
    const u32 imm = r.place({0x033C, 0x0010});
    r.cpu().d[1] = 4;
    CHECK_EQ(r.go(imm), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0u);
    r.cpu().d[1] = 5;
    CHECK_EQ(r.go(imm), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, kZ);

    // BSET #0,(d16,PC) is not allowed, but BTST #n,(d16,PC) is: its
    // displacement counts from the second extension word.
    const u32 pcrel = 0x1400;
    r.code(pcrel, {0x083A, 0x0007, 0x0006, kJmpHalt[0], kJmpHalt[1], 0x8000});
    r.cpu().sr = kZ;
    CHECK_EQ(r.go(pcrel), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0u);
}

void movem_forms() {
    Rig r;
    // MOVEM.W (A0)+,D0/A1 sign-extends both registers.
    const u32 w = r.place({0x4C98, 0x0201});
    r.cpu().a[0] = 0x4000;
    r.put16(0x4000, 0x8001);
    r.put16(0x4002, 0x7FFF);
    CHECK_EQ(r.go(w), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFF8001u);
    CHECK_EQ(r.cpu().a[1], 0x00007FFFu);
    CHECK_EQ(r.cpu().a[0], 0x4004u);

    // MOVEM.L D0/A0,-(A0) stores the value A0 had before.
    const u32 pre = r.place({0x48E0, 0x8080});
    r.cpu().a[0] = 0x4100;
    r.cpu().d[0] = 0xD0D0D0D0;
    CHECK_EQ(r.go(pre), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], 0x40F8u);
    CHECK_EQ(r.get32(0x40F8), 0xD0D0D0D0u);
    CHECK_EQ(r.get32(0x40FC), 0x4100u);

    // MOVEM.L (A0)+,D0/A0 ends with A0 past the block.
    const u32 post = r.place({0x4CD8, 0x0101});
    r.cpu().a[0] = 0x4200;
    r.put32(0x4200, 0x11);
    r.put32(0x4204, 0x22);
    CHECK_EQ(r.go(post), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x11u);
    CHECK_EQ(r.cpu().a[0], 0x4208u);

    // MOVEM.L D1-D2,8(A1)
    const u32 disp = r.place({0x48E9, 0x0006, 0x0008});
    r.cpu().a[1] = 0x4300;
    r.cpu().d[1] = 0x1111;
    r.cpu().d[2] = 0x2222;
    CHECK_EQ(r.go(disp), ExitReason::Halt);
    CHECK_EQ(r.get32(0x4308), 0x1111u);
    CHECK_EQ(r.get32(0x430C), 0x2222u);
    CHECK_EQ(r.cpu().a[1], 0x4300u);

    // MOVEM.W (6,PC),D3-D4: the displacement counts from the word after
    // the mask.
    const u32 pcrel = 0x1500;
    r.code(pcrel, {0x4CBA, 0x0018, 0x0006, kJmpHalt[0], kJmpHalt[1], 0x0005, 0xFFFE});
    CHECK_EQ(r.go(pcrel), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[3], 5u);
    CHECK_EQ(r.cpu().d[4], 0xFFFFFFFEu);

    // An odd address faults before anything moves.
    r.cpu().a[0] = 0x4001;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(post), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x4001u);
    CHECK_EQ(r.cpu().d[0], 0u);
}

void link_and_unlink() {
    Rig r;
    // LINK A6,#-8 ; MOVE.L A7,D0 ; UNLK A6
    const u32 at = r.place({0x4E56, 0xFFF8, 0x200F, 0x4E5E});
    r.cpu().a[6] = 0xA6A6A6A6;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kStack - 12);
    CHECK_EQ(r.get32(kStack - 4), 0xA6A6A6A6u);
    CHECK_EQ(r.cpu().a[6], 0xA6A6A6A6u);
    CHECK_EQ(r.cpu().a[7], kStack);

    // LINK A7,#-4 pushes the decremented stack pointer; UNLK A7 then
    // loads A7 from the top of the stack.
    const u32 a7 = r.place({0x4E57, 0xFFFC, 0x200F, 0x4E5F});
    r.put32(kStack - 8, 0x1234);
    CHECK_EQ(r.go(a7), ExitReason::Halt);
    CHECK_EQ(r.get32(kStack - 4), kStack - 4);
    CHECK_EQ(r.cpu().d[0], kStack - 8);
    CHECK_EQ(r.cpu().a[7], 0x1234u);
}

bool cond_true(u32 cond, u16 ccr) {
    const bool c = (ccr & kC) != 0;
    const bool v = (ccr & kV) != 0;
    const bool z = (ccr & kZ) != 0;
    const bool n = (ccr & kN) != 0;
    switch (cond) {
    case 0: return true;
    case 1: return false;
    case 2: return !c && !z;
    case 3: return c || z;
    case 4: return !c;
    case 5: return c;
    case 6: return !z;
    case 7: return z;
    case 8: return !v;
    case 9: return v;
    case 10: return !n;
    case 11: return n;
    case 12: return n == v;
    case 13: return n != v;
    case 14: return !z && n == v;
    default: return z || n != v;
    }
}

void conditions() {
    Rig r;
    for (u16 cond = 0; cond < 16; ++cond) {
        // Bcc.S +2 ; ADDQ.W #1,A0 ; JMP halt (BSR when cond 1)
        const u32 bcc = r.place({static_cast<u16>(0x6002 | (cond << 8)), 0x5248});
        // Bcc.W +4 ; ADDQ.W #1,A0 ; NOP
        const u32 bccw = r.place({static_cast<u16>(0x6000 | (cond << 8)), 0x0004, 0x5248, 0x4E71});
        // Scc D1
        const u32 scc = r.place({static_cast<u16>(0x50C1 | (cond << 8))});
        // DBcc D2,* : counts D2 down to -1 unless the condition holds.
        const u32 dbcc = r.place({static_cast<u16>(0x50CA | (cond << 8)), 0xFFFE});
        for (u16 ccr = 0; ccr < 32; ++ccr) {
            const bool t = cond_true(cond, ccr);
            r.cpu().sr = ccr;
            r.cpu().a[7] = kStack;
            r.cpu().a[0] = 0;
            CHECK_EQ(r.go(bcc), ExitReason::Halt);
            CHECK_EQ(r.cpu().a[0], (t || cond == 1) ? 0u : 1u);
            CHECK_EQ(r.cpu().a[7], cond == 1 ? kStack - 4 : kStack);
            CHECK_EQ(r.cpu().sr, ccr);
            r.cpu().a[7] = kStack;
            r.cpu().a[0] = 0;
            CHECK_EQ(r.go(bccw), ExitReason::Halt);
            CHECK_EQ(r.cpu().a[0], (t || cond == 1) ? 0u : 1u);
            CHECK_EQ(r.cpu().sr, ccr);
            r.cpu().d[1] = 0x12345678;
            CHECK_EQ(r.go(scc), ExitReason::Halt);
            CHECK_EQ(r.cpu().d[1], t ? 0x123456FFu : 0x12345600u);
            CHECK_EQ(r.cpu().sr, ccr);
            r.cpu().d[2] = 0xABCD0003;
            CHECK_EQ(r.go(dbcc), ExitReason::Halt);
            CHECK_EQ(r.cpu().d[2], t ? 0xABCD0003u : 0xABCDFFFFu);
        }
    }
    // SEQ (A0)
    const u32 seq = r.place({0x57D0});
    r.cpu().a[0] = 0x4000;
    r.cpu().sr = kZ;
    CHECK_EQ(r.go(seq), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4000), 0xFFu);
}

void jumps_and_returns() {
    Rig r;
    // JMP (A0)
    const u32 jmp = r.place({0x4ED0, 0x7001});
    r.cpu().a[0] = jmp + 4;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(jmp), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // JSR (8,PC) ; MOVEQ #1,D0 ; JMP halt ; sub: MOVEQ #2,D1 ; RTS
    const u32 jsr = 0x1600;
    r.code(jsr, {0x4EBA, 0x0008, 0x7001, kJmpHalt[0], kJmpHalt[1], 0x7202, 0x4E75});
    CHECK_EQ(r.go(jsr), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(r.cpu().d[1], 2u);
    CHECK_EQ(r.cpu().a[7], kStack);

    // BSR.W to the same subroutine.
    const u32 bsr = 0x1700;
    r.code(bsr, {0x6100, 0x0008, 0x7003, kJmpHalt[0], kJmpHalt[1], 0x7204, 0x4E75});
    CHECK_EQ(r.go(bsr), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 3u);
    CHECK_EQ(r.cpu().d[1], 4u);

    // RTR pops the CCR (five bits) and then the PC.
    const u32 rtr = r.place({0x4E77});
    r.cpu().a[7] = kStack - 6;
    r.put16(kStack - 6, 0xFFFF);
    r.put32(kStack - 4, jmp + 4);
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(rtr), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x271Fu);
    CHECK_EQ(r.cpu().a[7], kStack);

    // RTS to an odd address.
    const u32 rts = r.place({0x4E75});
    r.cpu().a[7] = kStack - 4;
    r.put32(kStack - 4, 0x2001);
    CHECK_EQ(r.go(rts), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x2001u);
}

// The instructions that end the run where the 68000 takes an exception.
void exits_and_privilege() {
    Rig r;
    // TRAP #0 and TRAP #15 stop after the instruction, as the 68000 stacks
    // it, with the vector in trap_number.
    for (u16 n : {u16(0), u16(15)}) {
        const u32 at = r.place({0x7003, static_cast<u16>(0x4E40 | n), 0x7005});
        r.cpu().d[0] = 0;
        CHECK_EQ(r.go(at), ExitReason::Trap);
        CHECK_EQ(r.cpu().trap_number, 32u + n);
        CHECK_EQ(r.cpu().pc, at + 4);
        CHECK_EQ(r.cpu().d[0], 3u);
    }
    // TRAPV only traps with V set.
    const u32 trapv = r.place({0x4E76, 0x7006});
    r.cpu().sr = kX | kN | kZ | kC;
    CHECK_EQ(r.go(trapv), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 6u);
    r.cpu().sr = kV;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(trapv), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 7u);
    CHECK_EQ(r.cpu().pc, trapv + 2);
    CHECK_EQ(r.cpu().d[0], 0u);

    // ILLEGAL, an F-line opcode and a 68010 MOVEC stop at the opcode.
    const struct {
        u16 op;
        u32 vector;
    } illegal[] = {{0x4AFC, 4}, {0xF000, 11}, {0x4E7A, 4}};
    for (const auto& i : illegal) {
        const u32 at = r.place({0x7004});
        r.code(at + 2, {i.op, 0x0801});
        CHECK_EQ(r.go(at), ExitReason::Illegal);
        CHECK_EQ(r.cpu().pc, at + 2);
        CHECK_EQ(r.cpu().trap_number, i.vector);
        CHECK_EQ(r.cpu().d[0], 4u);
    }

    // Faults name their vector too.
    const u32 fault = r.place({0x2010});
    r.cpu().a[0] = 1;
    CHECK_EQ(r.go(fault), ExitReason::AddressError);
    CHECK_EQ(r.cpu().trap_number, 3u);
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.go(fault), ExitReason::BusError);
    CHECK_EQ(r.cpu().trap_number, 2u);
    CHECK_EQ(r.go(0x1001), ExitReason::AddressError);
    CHECK_EQ(r.cpu().trap_number, 3u);

    // The privileged instructions stop at the opcode when S is clear, and
    // leave SR, A7 and USP alone.
    const std::initializer_list<u16> privileged[] = {
        {0x46C0},         {0x46D0},         {0x027C, 0xDFFF}, {0x007C, 0x0700},
        {0x0A7C, 0x8000}, {0x4E61},         {0x4E6A},         {0x4E70},
        {0x4E72, 0x2700}, {0x4E73}};
    for (const auto& op : privileged) {
        const u32 at = r.place({0x7007});
        r.code(at + 2, op);
        r.cpu().sr = 0x0700 | kX | kC;
        r.cpu().d[0] = 0;
        r.cpu().a[0] = 1;  // MOVE (A0),SR must not get as far as the read
        r.cpu().usp = 0x1234;
        r.cpu().a[2] = 0x5678;
        CHECK_EQ(r.go(at), ExitReason::Privilege);
        CHECK_EQ(r.cpu().trap_number, 8u);
        CHECK_EQ(r.cpu().pc, at + 2);
        CHECK_EQ(r.cpu().d[0], 7u);
        CHECK_EQ(r.cpu().sr, 0x0700 | kX);  // MOVEQ cleared C
        CHECK_EQ(r.cpu().usp, 0x1234u);
        CHECK_EQ(r.cpu().a[2], 0x5678u);
    }
    // With S set, RTE takes the 68000 frame, SR and then the pc, off A7 and
    // goes on there, with the SR bits a 68000 has.
    const u32 rte = r.place({0x7009, 0x4E73});
    const u32 back = r.place({0x700A});
    r.put16(0x4000, 0x5FFF);  // T and S clear
    r.put32(0x4002, back);
    r.cpu().a[7] = 0x4000;
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(rte), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 10u);
    CHECK_EQ(r.cpu().a[7], 0x4006u);
    CHECK_EQ(r.cpu().sr, 0x0710u);  // MOVEQ cleared N, Z, V and C
    // A frame at an odd address faults at the read.
    r.cpu().a[7] = 0x4001;
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(rte), ExitReason::AddressError);
    CHECK_EQ(r.cpu().a[7], 0x4001u);
    // With S set, RESET ends the run with Reset and pc at the next
    // instruction; the machine's owner decides what a reset does.
    {
        const u32 at = r.place({0x7008, 0x4E70});
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(at), ExitReason::Reset);
        CHECK_EQ(r.cpu().pc, at + 4);
        CHECK_EQ(r.cpu().d[0], 8u);
        CHECK_EQ(r.cpu().sr, 0x2700u);
    }
}

// With banked stacks, what clears S keeps A7 as the supervisor stack
// pointer and takes the user's from USP: MOVE to SR, ANDI and EORI to SR
// and RTE. ORI to SR cannot clear S, nor does an SR write that keeps it
// set move anything. Without banked stacks A7 stays.
void banked_stacks_switch_where_s_is_cleared() {
    Rig r;
    const std::initializer_list<u16> clearing[] = {
        {0x46FC, 0x0000}, {0x027C, 0xDFFF}, {0x0A7C, 0x2000}};
    for (const auto& op : clearing) {
        const u32 at = r.place(op);
        for (u32 banked : {0u, 1u}) {
            r.cpu().banked = banked;
            r.cpu().sr = 0x2700;
            r.cpu().a[7] = 0x5000;
            r.cpu().usp = 0x6000;
            r.cpu().ssp = 0x7000;
            CHECK_EQ(r.go(at), ExitReason::Halt);
            CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
            CHECK_EQ(r.cpu().a[7], banked != 0 ? 0x6000u : 0x5000u);
            CHECK_EQ(r.cpu().ssp, banked != 0 ? 0x5000u : 0x7000u);
            CHECK_EQ(r.cpu().usp, 0x6000u);
        }
    }
    const std::initializer_list<u16> keeping[] = {
        {0x46FC, 0x2000}, {0x027C, 0xF8FF}, {0x0A7C, 0x0700}, {0x007C, 0x0700}};
    for (const auto& op : keeping) {
        const u32 at = r.place(op);
        r.cpu().banked = 1;
        r.cpu().sr = 0x2700;
        r.cpu().a[7] = 0x5000;
        r.cpu().usp = 0x6000;
        r.cpu().ssp = 0x7000;
        CHECK_EQ(r.go(at), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & 0x2000u, 0x2000u);
        CHECK_EQ(r.cpu().a[7], 0x5000u);
        CHECK_EQ(r.cpu().ssp, 0x7000u);
    }
    // RTE to user mode: the frame comes off the supervisor stack, which ssp
    // keeps, and the program goes on on the user stack; to supervisor mode
    // A7 is the supervisor stack still.
    const u32 rte = r.place({0x4E73});
    const u32 back = r.place({0x700A});
    for (u16 sr : {u16(0x0000), u16(0x2000)}) {
        r.put16(0x4000, sr);
        r.put32(0x4002, back);
        r.cpu().banked = 1;
        r.cpu().sr = 0x2700;
        r.cpu().a[7] = 0x4000;
        r.cpu().usp = 0x6000;
        r.cpu().ssp = 0x7000;
        CHECK_EQ(r.go(rte), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 10u);
        CHECK_EQ(r.cpu().a[7], sr == 0 ? 0x6000u : 0x4006u);
        CHECK_EQ(r.cpu().ssp, sr == 0 ? 0x4006u : 0x7000u);
    }
    r.cpu().banked = 0;
}

void status_register_moves() {
    Rig r;
    // MOVE SR,D0 ; MOVE SR,(A0): not privileged on the 68000.
    const u32 from = r.place({0x40C0, 0x40D0});
    for (u16 sr : {u16(0x0015), u16(0x271F)}) {
        r.cpu().sr = sr;
        r.cpu().d[0] = 0xFFFFFFFF;
        r.cpu().a[0] = 0x4000;
        CHECK_EQ(r.go(from), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0xFFFF0000u | sr);
        CHECK_EQ(r.get16(0x4000), sr);
        CHECK_EQ(r.cpu().sr, sr);
    }
    r.cpu().a[0] = 0x4001;
    CHECK_EQ(r.go(from), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x4001u);
    // With T set the instruction is traced, and reads SR with T set.
    r.cpu().sr = 0xA71F;
    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.go(from), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 9u);
    CHECK_EQ(r.cpu().d[0], 0xFFFFA71Fu);
    CHECK_EQ(r.cpu().pc, from + 2);

    // MOVE D0,SR keeps only the bits a 68000 has. Setting T traces the
    // instruction after it.
    const u32 to = r.place({0x46C0});
    r.cpu().sr = 0x2700;
    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.go(to), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 9u);
    CHECK_EQ(r.cpu().sr, 0xA71Fu);
    CHECK_EQ(r.cpu().pc, kHaltStub);
    // MOVE (A0),SR reads a word, and faults on an odd address.
    const u32 to_mem = r.place({0x46D0});
    r.put16(0x4000, 0x2015);
    r.cpu().a[0] = 0x4000;
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(to_mem), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x2015u);
    r.cpu().a[0] = 0x4001;
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(to_mem), ExitReason::AddressError);
    CHECK_EQ(r.cpu().sr, 0x2700u);

    // MOVE D0,CCR ; MOVE #$1F,CCR: the low five bits, the system byte kept.
    const u32 ccr = r.place({0x44C0});
    r.cpu().sr = 0x2700;
    r.cpu().d[0] = 0xFFFFFFEA;
    CHECK_EQ(r.go(ccr), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x270Au);
    const u32 ccr_imm = r.place({0x44FC, 0x001F});
    r.cpu().sr = 0;
    CHECK_EQ(r.go(ccr_imm), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x001Fu);

    // ANDI, ORI and EORI to CCR, with S clear: not privileged.
    const u32 andi = r.place({0x023C, 0x00F0});
    r.cpu().sr = 0x271F;
    CHECK_EQ(r.go(andi), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x2710u);
    const u32 ori = r.place({0x003C, 0x00FF});
    r.cpu().sr = 0x0001;
    CHECK_EQ(r.go(ori), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x001Fu);
    const u32 eori = r.place({0x0A3C, 0x00FF});
    r.cpu().sr = 0x0715;
    CHECK_EQ(r.go(eori), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x070Au);

    // ANDI, ORI and EORI to SR, with S set.
    const u32 andi_sr = r.place({0x027C, 0xF8FF});
    r.cpu().sr = 0x271F;
    CHECK_EQ(r.go(andi_sr), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x201Fu);
    const u32 ori_sr = r.place({0x007C, 0xFFFF});
    r.cpu().sr = 0x2000;
    CHECK_EQ(r.go(ori_sr), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 9u);
    CHECK_EQ(r.cpu().sr, 0xA71Fu);
    const u32 eori_sr = r.place({0x0A7C, 0xFFFF});
    r.cpu().sr = 0x2715;
    CHECK_EQ(r.go(eori_sr), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 9u);
    CHECK_EQ(r.cpu().sr, 0x800Au);

    // MOVE A1,USP ; MOVE USP,A2 with S set: A7 is not involved.
    const u32 usp = r.place({0x4E61, 0x4E6A});
    r.cpu().sr = 0x2000;
    r.cpu().a[1] = 0x12345678;
    r.cpu().usp = 0;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.go(usp), ExitReason::Halt);
    CHECK_EQ(r.cpu().usp, 0x12345678u);
    CHECK_EQ(r.cpu().a[2], 0x12345678u);
    CHECK_EQ(r.cpu().a[7], kStack);
    const u32 usp_a7 = r.place({0x4E6F});  // MOVE USP,A7
    r.cpu().usp = 0x6000;
    CHECK_EQ(r.go(usp_a7), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], 0x6000u);
}

// ABCD, SBCD and NBCD worked out digit by digit. The binary sum or
// difference is corrected by 6 in each digit that carried or borrowed, or
// (adding) came to more than 9. V is set when the correction flips bit 7
// from 0 to 1 (adding) or from 1 to 0 (subtracting); N is bit 7.
Result ref_bcd(bool subtract, u32 d, u32 s, u16 ccr) {
    const u32 x = (ccr & kX) != 0 ? 1 : 0;
    u32 binary;
    u32 result;
    bool carry;
    if (!subtract) {
        binary = d + s + x;
        const u32 low = (d & 0x0F) + (s & 0x0F) + x;
        u32 correction = low > 9 ? 0x06 : 0;
        const bool high = binary > 0xFF || (binary & 0xFF) > 0x99;
        correction |= high ? 0x60 : 0;
        result = binary + correction;
        carry = high || result > 0xFF;
    } else {
        binary = (d - s - x) & 0x1FF;
        const bool low = (d & 0x0F) < (s & 0x0F) + x;
        const bool high = d < s + x;
        const u32 correction = (low ? 0x06u : 0u) + (high ? 0x60u : 0u);
        result = (binary & 0xFF) - correction;
        carry = high || (binary & 0xFF) < correction;
    }
    const u32 r = result & 0xFF;
    const bool v = subtract ? ((binary & ~r & 0x80) != 0) : ((~binary & r & 0x80) != 0);
    u16 out = static_cast<u16>((carry ? kX | kC : 0) | ((r & 0x80) != 0 ? kN : 0) | (v ? kV : 0));
    if (r == 0) {
        out |= ccr & kZ;
    }
    return {r, out};
}

void bcd_matches_the_reference() {
    Rig r;
    const u32 abcd = r.place({0xC101});
    const u32 sbcd = r.place({0x8101});
    const u32 nbcd = r.place({0x4800});
    for (u32 d = 0; d < 256; ++d) {
        for (u32 s = 0; s < 256; ++s) {
            for (u16 ccr : {u16(0), u16(kX), u16(kZ), u16(kX | kZ | kN | kV | kC)}) {
                for (bool sub : {false, true}) {
                    r.cpu().d[0] = 0xABCDEF00 | d;
                    r.cpu().d[1] = 0x12345600 | s;
                    r.cpu().sr = static_cast<u16>(0x2700 | ccr);
                    CHECK_EQ(r.go(sub ? sbcd : abcd), ExitReason::Halt);
                    const Result want = ref_bcd(sub, d, s, ccr);
                    if (r.cpu().d[0] != (0xABCDEF00 | want.value) || r.cpu().sr != (0x2700 | want.ccr)) {
                        std::fprintf(stderr, "%s %02x,%02x ccr %02x: got %02x/%02x want %02x/%02x\n",
                                     sub ? "SBCD" : "ABCD", s, d, ccr, r.cpu().d[0] & 0xFF,
                                     r.cpu().sr & 0xFF, want.value, want.ccr);
                    }
                    CHECK_EQ(r.cpu().d[0], 0xABCDEF00 | want.value);
                    CHECK_EQ(r.cpu().sr, 0x2700 | want.ccr);
                }
            }
        }
        for (u16 ccr : {u16(0), u16(kX), u16(kZ), u16(kX | kZ)}) {
            r.cpu().d[0] = 0xABCDEF00 | d;
            r.cpu().sr = ccr;
            CHECK_EQ(r.go(nbcd), ExitReason::Halt);
            const Result want = ref_bcd(true, 0, d, ccr);
            CHECK_EQ(r.cpu().d[0], 0xABCDEF00 | want.value);
            CHECK_EQ(r.cpu().sr, want.ccr);
        }
    }
    // ABCD -(A0),-(A1) ; SBCD -(A7),-(A7) ; NBCD (A0)+
    const u32 mem = r.place({0xC308});
    r.cpu().a[0] = 0x4001;
    r.cpu().a[1] = 0x4101;
    r.put8(0x4000, 0x19);
    r.put8(0x4100, 0x23);
    r.cpu().sr = kX | kZ;
    CHECK_EQ(r.go(mem), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4100), 0x43u);
    CHECK_EQ(r.cpu().a[0], 0x4000u);
    CHECK_EQ(r.cpu().a[1], 0x4100u);
    CHECK_EQ(r.cpu().sr, 0u);
    const u32 stack = r.place({0x8F0F});
    r.put8(kStack - 2, 0x10);
    r.put8(kStack - 4, 0x01);
    r.cpu().sr = 0;
    CHECK_EQ(r.go(stack), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack - 4);
    CHECK_EQ(r.get8(kStack - 4), 0x91u);  // 0x01 - 0x10
    CHECK_EQ(r.cpu().sr, kX | kN | kC);
    const u32 post = r.place({0x4818});
    r.cpu().a[0] = 0x4000;
    r.put8(0x4000, 0x01);
    r.cpu().sr = 0;
    CHECK_EQ(r.go(post), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4000), 0x99u);
    CHECK_EQ(r.cpu().a[0], 0x4001u);
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.go(post), ExitReason::BusError);
}

// ROXL and ROXR one bit at a time through X.
Result ref_rox(bool left, u32 v, u32 count, u16 ccr, int bits) {
    const u32 m = mask_of(bits);
    const u32 msb = msb_of(bits);
    v &= m;
    bool x = (ccr & kX) != 0;
    for (u32 i = 0; i < count; ++i) {
        const bool out = left ? (v & msb) != 0 : (v & 1) != 0;
        v = left ? ((v << 1) | (x ? 1 : 0)) & m : (v >> 1) | (x ? msb : 0);
        x = out;
    }
    return {v, static_cast<u16>((x ? kX | kC : 0) | nz(v, bits))};
}

void rotates_through_x() {
    Rig r;
    Lcg lcg;
    for (bool left : {true, false}) {
        for (int bits : {8, 16, 32}) {
            const u16 sz = static_cast<u16>(size_bits(bits) << 6);
            const u16 dir = left ? 0x0100 : 0;
            const u32 reg = r.place({static_cast<u16>(0xE230 | dir | sz)});  // ROXd D1,D0
            auto one = [&](u32 at, u32 v, u32 count_reg, u32 count, u16 ccr) {
                r.cpu().d[0] = v;
                r.cpu().d[1] = count_reg;
                r.cpu().sr = static_cast<u16>(0x2700 | ccr);
                CHECK_EQ(r.go(at), ExitReason::Halt);
                const Result want = ref_rox(left, v, count, ccr, bits);
                CHECK_EQ(r.cpu().d[0], merge(v, want.value, bits));
                CHECK_EQ(r.cpu().sr, 0x2700 | want.ccr);
            };
            for (u32 count = 0; count < 70; ++count) {
                for (u32 v : kEdges) {
                    const u32 count_reg = (lcg.next() & ~63u) | (count & 63);
                    one(reg, v, count_reg, count & 63, kX | kV | kZ);
                    one(reg, v, count_reg, count & 63, kN | kC);
                }
            }
            for (u32 n = 1; n <= 8; ++n) {
                const u32 imm = r.place({static_cast<u16>(0xE010 | ((n & 7) << 9) | dir | sz)});
                for (u32 v : kEdges) {
                    one(imm, v, 0, n, static_cast<u16>(lcg.next() & 0x1F));
                }
            }
        }
        const u32 mem = r.place({static_cast<u16>(left ? 0xE5D0 : 0xE4D0)});
        for (u32 v : kEdges) {
            const u16 ccr = static_cast<u16>(lcg.next() & 0x1F);
            r.cpu().a[0] = 0x4000;
            r.put16(0x4000, v);
            r.cpu().sr = ccr;
            CHECK_EQ(r.go(mem), ExitReason::Halt);
            const Result want = ref_rox(left, v, 1, ccr, 16);
            CHECK_EQ(r.get16(0x4000), want.value);
            CHECK_EQ(r.cpu().sr, want.ccr);
        }
        r.cpu().a[0] = 0x4001;
        CHECK_EQ(r.go(mem), ExitReason::AddressError);
    }
}

// DIVU and DIVS. On overflow the register stays as it was, V is set, C
// cleared, and N and Z keep their values.
struct Division {
    bool overflow;
    Result r;
};

Division ref_div(bool is_signed, u32 dividend, u32 divisor, u16 ccr) {
    const u16 x = static_cast<u16>(ccr & kX);
    u32 q;
    u32 rem;
    bool overflow;
    if (is_signed) {
        const i64 n = static_cast<__INT32_TYPE__>(dividend);
        const i64 dv = static_cast<__INT16_TYPE__>(divisor);
        const i64 quotient = n / dv;
        overflow = quotient < -32768 || quotient > 32767;
        q = static_cast<u32>(quotient) & 0xFFFF;
        rem = static_cast<u32>(n % dv) & 0xFFFF;
    } else {
        const u32 quotient = dividend / (divisor & 0xFFFF);
        overflow = quotient > 0xFFFF;
        q = quotient & 0xFFFF;
        rem = dividend % (divisor & 0xFFFF);
    }
    if (overflow) {
        return {true, {dividend, static_cast<u16>((ccr & (kX | kN | kZ)) | kV)}};
    }
    return {false, {rem << 16 | q, static_cast<u16>(x | nz(q, 16))}};
}

void divides_match_the_reference() {
    Rig r;
    // DIVU #0,D0 stops after the instruction with D0 as it was.
    const u32 zero = r.place({0x80FC, 0x0000});
    r.cpu().d[0] = 0x12345678;
    CHECK_EQ(r.go(zero), ExitReason::DivideByZero);
    CHECK_EQ(r.cpu().trap_number, 5u);
    CHECK_EQ(r.cpu().pc, zero + 4);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
    const u32 zero_s = r.place({0x81C1});  // DIVS D1,D0
    r.cpu().d[1] = 0xFFFF0000;
    CHECK_EQ(r.go(zero_s), ExitReason::DivideByZero);
    CHECK_EQ(r.cpu().pc, zero_s + 2);

    Lcg lcg;
    for (bool is_signed : {false, true}) {
        const u32 at = r.place({static_cast<u16>(is_signed ? 0x81C1 : 0x80C1)});
        auto one = [&](u32 dividend, u32 divisor, u16 ccr) {
            if ((divisor & 0xFFFF) == 0) {
                return;
            }
            r.cpu().d[0] = dividend;
            r.cpu().d[1] = divisor;
            r.cpu().sr = static_cast<u16>(0x2700 | ccr);
            CHECK_EQ(r.go(at), ExitReason::Halt);
            const Division want = ref_div(is_signed, dividend, divisor, ccr);
            if (r.cpu().d[0] != want.r.value || r.cpu().sr != (0x2700 | want.r.ccr)) {
                std::fprintf(stderr, "%s %08x / %04x ccr %02x: got %08x/%02x want %08x/%02x\n",
                             is_signed ? "DIVS" : "DIVU", dividend, divisor & 0xFFFF, ccr,
                             r.cpu().d[0], r.cpu().sr & 0xFF, want.r.value, want.r.ccr);
            }
            CHECK_EQ(r.cpu().d[0], want.r.value);
            CHECK_EQ(r.cpu().sr, 0x2700 | want.r.ccr);
        };
        for (u32 d : kEdges) {
            for (u32 s : kEdges) {
                one(d, s, kX | kV | kC);
                one(d, s, kZ | kN);
            }
        }
        for (int n = 0; n < 20000; ++n) {
            const u32 d = lcg.next() >> (lcg.next() & 31);
            one(n & 1 ? d : static_cast<u32>(-static_cast<i64>(d)), lcg.next() >> (lcg.next() & 15),
                static_cast<u16>(lcg.next() & 0x1F));
        }
        one(0x80000000, 0xFFFF, 0);  // the quotient 2^31 does not fit
        one(0xFFFF8000, 0xFFFF, 0);  // -32768 / -1 = 32768 does not fit
        one(0xFFFF8001, 0xFFFF, 0);  // 32767 fits
    }
    // DIVU (A0),D0 at an odd address.
    const u32 mem = r.place({0x80D0});
    r.cpu().a[0] = 0x4001;
    CHECK_EQ(r.go(mem), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x4001u);
}

void check_bounds() {
    Rig r;
    const u32 at = r.place({0x4181, 0x7409});  // CHK D1,D0 ; MOVEQ #9,D2
    r.cpu().d[1] = 100;
    for (u32 v : {0u, 1u, 100u}) {
        r.cpu().d[0] = 0xABCD0000 | v;
        r.cpu().d[2] = 0;
        r.cpu().sr = kX;
        CHECK_EQ(r.go(at), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 9u);
        CHECK_EQ(r.cpu().sr & kX, kX);
    }
    r.cpu().d[0] = 0x0000FFFF;  // -1
    r.cpu().sr = 0;
    CHECK_EQ(r.go(at), ExitReason::Chk);
    CHECK_EQ(r.cpu().trap_number, 6u);
    CHECK_EQ(r.cpu().pc, at + 2);
    CHECK_EQ(r.cpu().sr & kN, kN);
    r.cpu().d[0] = 101;
    r.cpu().sr = kN;
    CHECK_EQ(r.go(at), ExitReason::Chk);
    CHECK_EQ(r.cpu().sr & kN, 0);
    // CHK (A0),D0 at an odd address.
    const u32 mem = r.place({0x4190});
    r.cpu().a[0] = 0x4001;
    CHECK_EQ(r.go(mem), ExitReason::AddressError);
}

void test_and_set() {
    Rig r;
    const u32 reg = r.place({0x4AC0});  // TAS D0
    r.cpu().d[0] = 0x12345600;
    r.cpu().sr = kX | kV | kC;
    CHECK_EQ(r.go(reg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345680u);
    CHECK_EQ(r.cpu().sr, kX | kZ);
    CHECK_EQ(r.go(reg), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, kX | kN);
    const u32 mem = r.place({0x4AD8});  // TAS (A0)+
    r.cpu().a[0] = 0x4000;
    r.put8(0x4000, 0x7F);
    CHECK_EQ(r.go(mem), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4000), 0xFFu);
    CHECK_EQ(r.cpu().a[0], 0x4001u);
    CHECK_EQ(r.cpu().sr, kX);
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.go(mem), ExitReason::BusError);
}

// TAS on memory in every addressing mode it takes: N and Z from the byte as
// it was, V and C cleared, X kept, bit 7 set and the bytes beside it left.
void test_and_set_memory_modes() {
    Rig r;
    constexpr u32 kByte = 0x4000;
    struct Form {
        u32 pc;
        u32 reg;  // the address register the form starts from
        u32 before;
        u32 after;
    };
    const Form forms[] = {
        {r.place({0x4AD0}), 0, kByte, kByte},                              // TAS (A0)
        {r.place({0x4AD8}), 0, kByte, kByte + 1},                          // TAS (A0)+
        {r.place({0x4AE0}), 0, kByte + 1, kByte},                          // TAS -(A0)
        {r.place({0x4AE8, 0x0006}), 0, kByte - 6, kByte - 6},              // TAS 6(A0)
        {r.place({0x4AF0, 0x1002}), 0, kByte - 0x12, kByte - 0x12},        // TAS 2(A0,D1.W)
        {r.place({0x4AF8, 0x4000}), 0, 0, 0},                              // TAS $4000.W
        {r.place({0x4AF9, 0x0000, 0x4000}), 0, 0, 0},                      // TAS $4000.L
        {r.place({0x4ADF}), 7, kByte, kByte + 2},                          // TAS (A7)+
        {r.place({0x4AE7}), 7, kByte + 2, kByte},                          // TAS -(A7)
    };
    for (const Form& form : forms) {
        for (u32 v : {0x00u, 0x01u, 0x7Fu, 0x80u, 0xFFu}) {
            for (u16 x : {u16(0), kX}) {
                r.put8(kByte - 1, 0x55);
                r.put8(kByte, v);
                r.put8(kByte + 1, 0x2A);
                r.cpu().a[form.reg] = form.before;
                r.cpu().d[1] = 0x00050010;  // the index takes its low word
                r.cpu().sr = static_cast<u16>(0x2700 | x | kN | kZ | kV | kC);
                CHECK_EQ(r.go(form.pc), ExitReason::Halt);
                CHECK_EQ(r.cpu().sr, static_cast<u16>(0x2700 | x | nz(v, 8)));
                CHECK_EQ(r.get8(kByte), v | 0x80);
                CHECK_EQ(r.get8(kByte - 1), 0x55u);
                CHECK_EQ(r.get8(kByte + 1), 0x2Au);
                CHECK_EQ(r.cpu().a[form.reg], form.after);
                CHECK_EQ(r.cpu().d[1], 0x00050010u);
            }
        }
    }

    // The last byte of guest memory, and the first past it.
    const u32 plain = forms[0].pc;
    r.cpu().a[0] = kTestGuestBytes - 1;
    CHECK_EQ(r.go(plain), ExitReason::Halt);
    CHECK_EQ(r.get8(kTestGuestBytes - 1), 0x80u);
    r.cpu().a[0] = kTestGuestBytes;
    r.cpu().sr = kX | kC;
    CHECK_EQ(r.go(plain), ExitReason::BusError);
    CHECK_EQ(r.cpu().trap_number, 2u);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    CHECK_EQ(r.cpu().pc, plain);
    CHECK_EQ(r.cpu().sr, kX | kC);

    // Through the address mask.
    g_jit.set_address_mask(0x00FFFFFF);
    r.put8(kByte, 0x01);
    r.cpu().a[0] = 0xFF000000 | kByte;
    CHECK_EQ(r.go(plain), ExitReason::Halt);
    CHECK_EQ(r.get8(kByte), 0x81u);
}

// BCHG, BCLR and BSET on memory in every addressing mode they take, with the
// bit number in the instruction and in D2: Z from the bit as it was, the other
// flags kept, that bit changed and the bytes beside it left.
void bit_changes_memory_modes() {
    Rig r;
    constexpr u32 kByte = 0x4000;
    struct Form {
        u16 ea;
        std::vector<u16> extension;
        u32 reg;  // the address register the form starts from
        u32 before;
        u32 after;
    };
    const Form forms[] = {
        {0x10, {}, 0, kByte, kByte},                       // (A0)
        {0x18, {}, 0, kByte, kByte + 1},                   // (A0)+
        {0x20, {}, 0, kByte + 1, kByte},                   // -(A0)
        {0x28, {0x0006}, 0, kByte - 6, kByte - 6},         // 6(A0)
        {0x30, {0x1002}, 0, kByte - 0x12, kByte - 0x12},   // 2(A0,D1.W)
        {0x38, {0x4000}, 0, 0, 0},                         // $4000.W
        {0x39, {0x0000, 0x4000}, 0, 0, 0},                 // $4000.L
        {0x1F, {}, 7, kByte, kByte + 2},                   // (A7)+
        {0x27, {}, 7, kByte + 2, kByte},                   // -(A7)
    };
    constexpr u32 kBchg = 1;
    constexpr u32 kBclr = 2;
    constexpr u32 kBset = 3;
    for (const Form& form : forms) {
        for (const u32 type : {kBchg, kBclr, kBset}) {
            for (const bool dynamic : {false, true}) {
                for (const u32 number : {0u, 3u, 7u, 12u, 0xFEu}) {
                    std::vector<u16> words = {
                        static_cast<u16>((dynamic ? 0x0500 : 0x0800) | type << 6 | form.ea)};
                    if (!dynamic) {
                        words.push_back(static_cast<u16>(number));
                    }
                    words.insert(words.end(), form.extension.begin(), form.extension.end());
                    const u32 pc = r.place({});
                    u32 end = pc;
                    for (const u16 word : words) {
                        r.put16(end, word);
                        end += 2;
                    }
                    r.put16(end, kJmpHalt[0]);
                    r.put16(end + 2, kJmpHalt[1]);
                    const u32 bit = 1u << (number & 7);
                    // The register's number is taken modulo 8 too.
                    const u32 d2 = dynamic ? 0xABCD0100 | number : 0x55555555;
                    for (const u32 v : {0x00u, 0xFFu, 0x5Au, 0xA5u}) {
                        for (const u16 flags : {u16(0), u16(kX | kN | kZ | kV | kC)}) {
                            r.put8(kByte - 1, 0x55);
                            r.put8(kByte, v);
                            r.put8(kByte + 1, 0x2A);
                            r.cpu().a[form.reg] = form.before;
                            r.cpu().d[1] = 0x00050010;  // the index takes its low word
                            r.cpu().d[2] = d2;
                            r.cpu().sr = static_cast<u16>(0x2700 | flags);
                            CHECK_EQ(r.go(pc), ExitReason::Halt);
                            CHECK_EQ(r.cpu().sr,
                                     static_cast<u16>(0x2700 | (flags & ~kZ) |
                                                      ((v & bit) != 0 ? 0 : kZ)));
                            CHECK_EQ(r.get8(kByte), type == kBchg   ? v ^ bit
                                                    : type == kBclr ? v & ~bit
                                                                    : v | bit);
                            CHECK_EQ(r.get8(kByte - 1), 0x55u);
                            CHECK_EQ(r.get8(kByte + 1), 0x2Au);
                            CHECK_EQ(r.cpu().a[form.reg], form.after);
                            CHECK_EQ(r.cpu().d[1], 0x00050010u);
                            CHECK_EQ(r.cpu().d[2], d2);
                        }
                    }
                }
            }
        }
    }

    // The last byte of guest memory, and the first past it.
    const u32 plain = r.place({0x08D0, 0x0001});  // BSET #1,(A0)
    r.cpu().a[0] = kTestGuestBytes - 1;
    CHECK_EQ(r.go(plain), ExitReason::Halt);
    CHECK_EQ(r.get8(kTestGuestBytes - 1), 0x02u);
    r.cpu().a[0] = kTestGuestBytes;
    r.cpu().sr = kX | kC;
    CHECK_EQ(r.go(plain), ExitReason::BusError);
    CHECK_EQ(r.cpu().trap_number, 2u);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    CHECK_EQ(r.cpu().pc, plain);
    CHECK_EQ(r.cpu().sr, kX | kC);

    // Through the address mask.
    g_jit.set_address_mask(0x00FFFFFF);
    r.put8(kByte, 0x81);
    r.cpu().a[0] = 0xFF000000 | kByte;
    CHECK_EQ(r.go(plain), ExitReason::Halt);
    CHECK_EQ(r.get8(kByte), 0x83u);
}

constexpr u32 kProcessors = 4;
// Far more than any run here needs, so that a spin lock nobody can take
// ends its run with Budget instead of hanging.
constexpr u64 kProcessorBlocks = 1ull << 25;

// Runs every processor from kCode on a thread of its own, all at once.
void run_together(std::vector<std::unique_ptr<Processor>>& processors) {
    std::atomic<u32> waiting{static_cast<u32>(processors.size())};
    std::vector<std::thread> threads;
    for (auto& p : processors) {
        threads.emplace_back([&waiting, &p] {
            --waiting;
            while (waiting != 0) {
            }
            p->m.cpu.pc = kCode;
            p->jit->run(kProcessorBlocks);
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
}

// Each processor takes a TAS spin lock around a counter it adds to with a
// separate load and store. The count is exact only if no two processors can
// both find the lock free.
void test_and_set_locks_between_processors() {
    constexpr u32 kRounds = 20000;
    constexpr u32 kLock = 0x4000;
    constexpr u32 kCounter = 0x4100;
    Rig r;
    // loop: TAS (A0) ; BNE.S loop ; MOVE.L (A1),D0 ; ADDQ.L #1,D0 ;
    // MOVE.L D0,(A1) ; CLR.B (A0) ; DBF D1,loop
    r.program(kCode, {0x4AD0, 0x66FC, 0x2011, 0x5280, 0x2280, 0x4210, 0x51C9, 0xFFF2});
    std::vector<std::unique_ptr<Processor>> processors;
    for (u32 i = 0; i < kProcessors; ++i) {
        processors.push_back(std::make_unique<Processor>(r.m.mem));
        CpuState& cpu = processors.back()->m.cpu;
        cpu.a[0] = kLock;
        cpu.a[1] = kCounter;
        cpu.d[1] = kRounds - 1;
    }
    run_together(processors);
    for (auto& p : processors) {
        CHECK_EQ(p->m.cpu.exit, ExitReason::Halt);
    }
    CHECK_EQ(r.get32(kCounter), kProcessors * kRounds);
    CHECK_EQ(r.get8(kLock), 0u);
}

// The same with the lock the Amiga takes with BSET and gives back with BCLR,
// with the bit number in the instruction and in D2. A BCLR undone by another
// processor's BSET would leave the lock taken for good.
void bit_changes_lock_between_processors() {
    constexpr u32 kRounds = 20000;
    constexpr u32 kLock = 0x4000;
    constexpr u32 kCounter = 0x4100;
    for (const bool dynamic : {false, true}) {
        Rig r;
        if (dynamic) {
            // loop: BSET D2,(A0) ; BNE.S loop ; MOVE.L (A1),D0 ;
            // ADDQ.L #1,D0 ; MOVE.L D0,(A1) ; BCLR D2,(A0) ; DBF D1,loop
            r.program(kCode, {0x05D0, 0x66FC, 0x2011, 0x5280, 0x2280, 0x0590, 0x51C9, 0xFFF2});
        } else {
            // loop: BSET #7,(A0) ; BNE.S loop ; MOVE.L (A1),D0 ;
            // ADDQ.L #1,D0 ; MOVE.L D0,(A1) ; BCLR #7,(A0) ; DBF D1,loop
            r.program(kCode, {0x08D0, 0x0007, 0x66FA, 0x2011, 0x5280, 0x2280, 0x0890, 0x0007,
                              0x51C9, 0xFFEE});
        }
        std::vector<std::unique_ptr<Processor>> processors;
        for (u32 i = 0; i < kProcessors; ++i) {
            processors.push_back(std::make_unique<Processor>(r.m.mem));
            CpuState& cpu = processors.back()->m.cpu;
            cpu.a[0] = kLock;
            cpu.a[1] = kCounter;
            cpu.d[1] = kRounds - 1;
            cpu.d[2] = 7;
        }
        run_together(processors);
        for (auto& p : processors) {
            CHECK_EQ(p->m.cpu.exit, ExitReason::Halt);
        }
        CHECK_EQ(r.get32(kCounter), kProcessors * kRounds);
        CHECK_EQ(r.get8(kLock), 0u);
    }
}

// Each processor sets, flips and clears a bit of its own in one byte. It finds
// the bit as it left it only if no processor's change of the byte undoes
// another's.
void bit_changes_of_one_byte_between_processors() {
    constexpr u32 kRounds = 20000;
    constexpr u32 kByte = 0x4000;
    Rig r;
    // loop: BSET D2,(A0) ; BEQ.S 1f ; ADDQ.L #1,D3 ; 1: BCHG D2,(A0) ;
    // BNE.S 2f ; ADDQ.L #1,D3 ; 2: BCHG D2,(A0) ; BEQ.S 3f ; ADDQ.L #1,D3 ;
    // 3: BCLR D2,(A0) ; BNE.S 4f ; ADDQ.L #1,D3 ; 4: DBF D1,loop
    r.program(kCode, {0x05D0, 0x6702, 0x5283, 0x0550, 0x6602, 0x5283, 0x0550, 0x6702, 0x5283,
                      0x0590, 0x6602, 0x5283, 0x51C9, 0xFFE6});
    r.put8(kByte, 0xF0);  // bits nobody changes
    std::vector<std::unique_ptr<Processor>> processors;
    for (u32 i = 0; i < kProcessors; ++i) {
        processors.push_back(std::make_unique<Processor>(r.m.mem));
        CpuState& cpu = processors.back()->m.cpu;
        cpu.a[0] = kByte;
        cpu.d[1] = kRounds - 1;
        cpu.d[2] = i;
    }
    run_together(processors);
    for (auto& p : processors) {
        CHECK_EQ(p->m.cpu.exit, ExitReason::Halt);
        CHECK_EQ(p->m.cpu.d[3], 0u);
    }
    CHECK_EQ(r.get8(kByte), 0xF0u);
}

// While translated code stores words and longs of all zeros and all ones in
// turn, another processor never loads one that is part of each.
void translated_stores_are_never_seen_in_parts() {
    constexpr u32 kAt = 0x4000;
    Rig r;
    // loop: NOT.L D0 ; MOVE.L D0,(A0) ; MOVE.W D0,4(A0) ; MOVE.L D0,18(A0) ;
    // MOVEM.L D0,12(A0) ; DBF D1,loop
    r.program(kCode, {0x4680, 0x2080, 0x3140, 0x0004, 0x2140, 0x0012, 0x48E8, 0x0001, 0x000C,
                      0x51C9, 0xFFEC});
    Processor writer(r.m.mem);
    writer.m.cpu.a[0] = kAt;
    writer.m.cpu.d[1] = 0xFFFF;
    std::atomic<bool> done{false};
    std::thread thread([&] {
        writer.m.cpu.pc = kCode;
        writer.jit->run(~u64{0});
        done = true;
    });
    u32 torn = 0;
    while (!done) {
        for (u32 at : {kAt, kAt + 12, kAt + 18}) {
            u32 v = 0;
            r.m.mem.read32(at, v);
            torn += v != 0 && v != 0xFFFFFFFF;
        }
        u32 v = 0;
        r.m.mem.read16(kAt + 4, v);
        torn += v != 0 && v != 0xFFFF;
    }
    thread.join();
    CHECK_EQ(writer.m.cpu.exit, ExitReason::Halt);
    CHECK_EQ(torn, 0u);
}

void move_peripheral() {
    Rig r;
    // MOVEP.W D0,2(A0) ; MOVEP.L D0,0(A0) on an odd base, every other byte.
    const u32 to_w = r.place({0x0188, 0x0002});
    const u32 to_l = r.place({0x01C8, 0x0000});
    r.cpu().d[0] = 0x11223344;
    r.cpu().a[0] = 0x4001;
    r.cpu().sr = kZ | kC;
    CHECK_EQ(r.go(to_w), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4003), 0x33u);
    CHECK_EQ(r.get8(0x4004), 0u);
    CHECK_EQ(r.get8(0x4005), 0x44u);
    CHECK_EQ(r.go(to_l), ExitReason::Halt);
    CHECK_EQ(r.get8(0x4001), 0x11u);
    CHECK_EQ(r.get8(0x4003), 0x22u);
    CHECK_EQ(r.get8(0x4005), 0x33u);
    CHECK_EQ(r.get8(0x4007), 0x44u);
    CHECK_EQ(r.get8(0x4002), 0u);
    CHECK_EQ(r.cpu().sr, kZ | kC);
    // MOVEP.W 2(A0),D1 ; MOVEP.L -4(A0),D1
    const u32 from_w = r.place({0x0308, 0x0002});
    const u32 from_l = r.place({0x0348, 0xFFFC});
    r.cpu().a[0] = 0x4001;
    r.cpu().d[1] = 0xAAAAAAAA;
    CHECK_EQ(r.go(from_w), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0xAAAA2233u);
    r.cpu().a[0] = 0x4005;
    CHECK_EQ(r.go(from_l), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x11223344u);
    r.cpu().a[0] = kTestGuestBytes - 3;
    CHECK_EQ(r.go(to_l), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes + 1);
}

void block_limit_hook() {
    Rig r;
    g_jit.set_block_limit(1);
    // One instruction per block: two blocks run two instructions.
    r.program(kCode, {0x7001, 0x7202, 0x7403});
    CHECK_EQ(r.go(kCode, 2), ExitReason::Budget);
    CHECK_EQ(r.cpu().pc, kCode + 4);
    CHECK_EQ(r.cpu().d[1], 2u);
    CHECK_EQ(r.cpu().d[2], 0u);
    g_jit.set_block_limit(64);
    CHECK_EQ(r.go(kCode, 3), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 3u);
}

void address_mask_hook() {
    Rig r;
    // MOVE.L (A0),D0 ; MOVE.L D0,(A1)+
    const u32 seq = r.place({0x2010, 0x22C0});
    r.put32(0x4000, 0x12345678);
    r.cpu().a[0] = 0xFF004000;
    r.cpu().a[1] = 0x80004010;
    CHECK_EQ(r.go(seq), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0xFF004000u);

    g_jit.set_address_mask(0x00FFFFFF);
    CHECK_EQ(r.go(seq), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
    CHECK_EQ(r.get32(0x4010), 0x12345678u);
    CHECK_EQ(r.cpu().a[0], 0xFF004000u);
    CHECK_EQ(r.cpu().a[1], 0x80004014u);  // the register keeps its top byte

    // Instructions are fetched through the mask; the pc keeps all 32 bits.
    // MOVEQ #7,D2 ; BRA.S +0 runs on to the halt behind it.
    r.program(kCode, {0x7407, 0x6000, 0x0002});
    r.cpu().pc = 0x7F000000 | kCode;
    r.cpu().exit = ExitReason::None;
    g_jit.set_block_limit(1);
    CHECK_EQ(g_jit.run(2), ExitReason::Budget);
    CHECK_EQ(r.cpu().d[2], 7u);
    CHECK_EQ(r.cpu().pc, 0x7F000000u | (kCode + 6));

    // A masked access still faults past the end of guest memory, and an
    // odd one still raises an address error.
    g_jit.set_address_mask(0x01FFFFFF);
    r.cpu().a[0] = 0xFF000000 | kTestGuestBytes;
    CHECK_EQ(r.go(seq), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0xFF000000u | kTestGuestBytes);
    r.cpu().a[0] = 0xFF004001;
    CHECK_EQ(r.go(seq), ExitReason::AddressError);

    // init goes back to the whole 32-bit address.
    Rig fresh;
    const u32 again = fresh.place({0x2010});
    fresh.cpu().a[0] = 0xFF004000;
    CHECK_EQ(fresh.go(again), ExitReason::BusError);
}

void init_refuses_bad_setups() {
    Machine m{};
    std::vector<u8> small(0x400);
    m.mem = GuestMemory{small.data(), 0x400};
    u8 code[4096];
    CHECK(!g_jit.init(CodeRegion{code, code, 64}, m));
    CHECK(!g_jit.init(CodeRegion{code, code, sizeof code}, m));  // no room for the stubs
    CHECK(!g_jit.init(CodeRegion{nullptr, code, sizeof code}, m));
}

struct PreemptCapture {
    u32 calls = 0;
    u32 max_depth = 0;
    u32 nested_blocks = 0;
};

void record_preempt(void* ctx) {
    PreemptCapture& cap = *static_cast<PreemptCapture*>(ctx);
    ++cap.calls;
    const u32 depth = g_jit.save_run_state().run_depth;
    if (depth > cap.max_depth) {
        cap.max_depth = depth;
    }
}

void nested_call_native(void* ctx, Machine&) {
    PreemptCapture& cap = *static_cast<PreemptCapture*>(ctx);
    const u32 before = cap.calls;
    CHECK_EQ(g_jit.save_run_state().run_depth, 1u);
    CHECK_EQ(g_jit.call_guest(kCode + 0x100, 16), ExitReason::Returned);
    cap.nested_blocks = cap.calls - before;
}

void preempt_hook_runs_only_at_depth_one() {
    Rig r;
    PreemptCapture cap{};
    const u16 id = g_jit.add_native(nested_call_native, &cap, "nested");
    CHECK(id != 0);
    g_jit.set_preempt_hook(record_preempt, &cap);

    // Outer: A-line native, then JMP kHaltStub.
    r.program(kCode, {static_cast<u16>(0xA000 | id)});
    // Inner subroutine at kCode + 0x100: two blocks (MOVEQ #1,D0 ; BRA.S +2 ; NOP ; RTS).
    r.code(kCode + 0x100, {0x7001, 0x6000, 0x0002, 0x4E71, 0x4E75});

    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(cap.max_depth, 1u);
    CHECK_EQ(cap.nested_blocks, 0u);
    CHECK_EQ(cap.calls, 3u);  // A-line block, JMP kHaltStub block, kHaltStub block
}

// What a native of a test calls, and whether it asks for an open run.
struct Inner {
    u32 target;
    bool open;
};

void call_inner(void* ctx, Machine&) {
    const Inner& inner = *static_cast<const Inner*>(ctx);
    CHECK_EQ(g_jit.call_guest(inner.target, 16, inner.open), ExitReason::Returned);
}

// Runs the native a block calls: the one the id at ctx names, from C++.
void call_from_c_plus_plus(void* ctx, Machine&) {
    CHECK(g_jit.call_native(*static_cast<const u16*>(ctx)));
}

// The deepest run the preempt hook is called in while a block calls the native.
u32 deepest_preempt(Rig& r, u16 native) {
    PreemptCapture cap{};
    g_jit.set_preempt_hook(record_preempt, &cap);
    r.program(kCode, {static_cast<u16>(0xA000 | native)});
    g_jit.flush();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    return cap.max_depth;
}

void a_run_opened_by_a_block_of_an_open_run_is_preempted() {
    Rig r;
    constexpr u32 kPlain = 0x2000;
    constexpr u32 kAsking = 0x2100;
    Inner open{kPlain, true};
    Inner closed{kPlain, false};
    Inner open_asking{kAsking, true};
    Inner closed_asking{kAsking, false};
    u16 opens = g_jit.add_native(call_inner, &open, "opens");
    const u16 closes = g_jit.add_native(call_inner, &closed, "closes");
    const u16 opens_asking = g_jit.add_native(call_inner, &open_asking, "opens asking");
    const u16 closes_asking = g_jit.add_native(call_inner, &closed_asking, "closes asking");
    const u16 relays = g_jit.add_native(call_from_c_plus_plus, &opens, "relays");
    r.code(kPlain, {0x4E75});
    r.code(kAsking, {static_cast<u16>(0xA000 | opens), 0x4E75});

    CHECK_EQ(deepest_preempt(r, opens), 2u);
    CHECK_EQ(deepest_preempt(r, closes), 1u);
    CHECK_EQ(deepest_preempt(r, opens_asking), 3u);
    // Not inside a run that is not open, nor with host code in between.
    CHECK_EQ(deepest_preempt(r, closes_asking), 1u);
    CHECK_EQ(deepest_preempt(r, relays), 1u);
    CHECK_EQ(deepest_preempt(r, opens), 2u);
}

void run_state_save_and_restore() {
    Rig r;
    r.program(kCode, {0x7001, 0x7202, 0x7403});
    g_jit.set_block_limit(1);
    r.cpu().pc = kCode;
    CHECK_EQ(g_jit.run(10), ExitReason::Halt);

    // Manually check save_run_state / restore_run_state round-trip.
    const Jit::RunState saved = g_jit.save_run_state();
    g_jit.restore_run_state(Jit::RunState{42, 0});
    CHECK_EQ(g_jit.save_run_state().budget_left, 42u);
    CHECK_EQ(g_jit.save_run_state().run_depth, 0u);

    r.cpu().pc = kCode;
    CHECK_EQ(g_jit.run(2), ExitReason::Budget);
    CHECK_EQ(g_jit.save_run_state().budget_left, 0u);
    CHECK_EQ(g_jit.save_run_state().run_depth, 0u);

    g_jit.restore_run_state(saved);
    CHECK_EQ(g_jit.save_run_state().budget_left, saved.budget_left);
    CHECK_EQ(g_jit.save_run_state().run_depth, saved.run_depth);
}

// --- one translator, several processors ---------------------------------

// ADDQ.L #1,D0 ; BRA.S back: one block that never ends by itself.
constexpr u16 kCountForEver[] = {0x5280, 0x60FC};
// ADDQ.L #1,(A0) ; BRA.S back.
constexpr u16 kCountInMemoryForEver[] = {0x5290, 0x60FC};

struct HookCalls {
    std::atomic<u32> of_core[kCores]{};
};

void count_hook(void* ctx) {
    ++static_cast<HookCalls*>(ctx)->of_core[SharedHost::running->core];
}

// Waits until the condition holds, and fails the test if it never does. Any
// thread may call it, so it counts no check.
template <typename Condition>
void wait_until(Condition holds) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!holds()) {
        if (std::chrono::steady_clock::now() > deadline) {
            check::fail(__FILE__, __LINE__, "waited too long");
        }
        std::this_thread::yield();
    }
}

void a_host_lacking_a_function_is_refused() {
    Rig r;
    SharedHost h(r.m);
    for (int missing = 0; missing < 6; ++missing) {
        Rig fresh;
        Jit::CoreHost host = h.host();
        switch (missing) {
        case 0: host.core = nullptr; break;
        case 1: host.may_release = nullptr; break;
        case 2: host.release = nullptr; break;
        case 3: host.acquire = nullptr; break;
        case 4: host.serialize = nullptr; break;
        default: host.relax = nullptr; break;
        }
        CHECK(!g_jit.set_core_host(host));
        // Still the translator of one processor: no host is asked anything.
        fresh.program(kCode, {0x7001});
        CHECK_EQ(fresh.go(), ExitReason::Halt);
        g_jit.pause_world();
        CHECK(!g_jit.in_translated_code(0));
    }
}

void init_gives_the_translator_back_to_one_processor() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    r.program(kCode, {0x7001});
    task.cpu.a[7] = kStack;
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK(task.releases > 0);
    const u32 releases = task.releases;
    Rig fresh;
    fresh.program(kCode, {0x7001});
    CHECK_EQ(fresh.go(), ExitReason::Halt);
    CHECK_EQ(task.releases, releases);
}

void cached_blocks_take_no_lock() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    task.cpu.a[7] = kStack;
    // MOVE.W #999,D0 ; MOVEQ #0,D1 ; loop: BSR.S sub ; DBF D0,loop ;
    // JMP halt ; sub: ADDQ.L #1,D1 ; RTS
    r.code(kCode, {0x303C, 999, 0x7200, 0x6108, 0x51C8, 0xFFFC, kJmpHalt[0], kJmpHalt[1], 0x5281,
                   0x4E75});
    HookCalls preempted;
    g_jit.set_preempt_hook(count_hook, &preempted);

    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[1], 1000u);
    // The first block is translated before the lock is first let go. Each of
    // the five others costs one hold, and so does the halting A-line.
    CHECK_EQ(task.acquires, 6u);
    CHECK_EQ(task.releases, 6u);
    CHECK_EQ(preempted.of_core[0].load(), 6u);

    // Now all of it is cached: some three thousand blocks, one hold given up
    // and one taken, for the halting A-line.
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[1], 1000u);
    CHECK_EQ(task.cpu.a[7], kStack);
    CHECK_EQ(task.cpu.pc, kHaltStub);
    CHECK_EQ(task.acquires, 7u);
    CHECK_EQ(task.releases, 7u);
    CHECK_EQ(preempted.of_core[0].load(), 7u);
    CHECK_EQ(h.wrong.load(), 0u);
    CHECK(!h.lock.held_by(0));
    CHECK(!g_jit.in_translated_code(0));
}

void a_task_that_may_not_release_keeps_the_lock() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(2);
    task.releasable = false;
    task.cpu.a[7] = kStack;
    // MOVE.W #999,D0 ; loop: ADDQ.L #1,D1 ; DBF D0,loop
    r.program(kCode, {0x303C, 999, 0x5281, 0x51C8, 0xFFFC});
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[1], 1000u);
    CHECK_EQ(task.releases, 0u);
    CHECK_EQ(task.acquires, 0u);
    CHECK_EQ(h.wrong.load(), 0u);
}

void native_call_inwards(void* ctx, Machine& m) {
    SharedTask& task = *SharedHost::running;
    const u32 releases = task.releases;
    CHECK_EQ(m.jit->call_guest(*static_cast<u32*>(ctx), 10000), ExitReason::Returned);
    // The nested run translated and ran its blocks in the caller's hold.
    CHECK_EQ(task.releases, releases);
    m.cpu.d[3] += 1;
}

void only_an_outermost_run_lets_the_lock_go() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(1);
    task.cpu.a[7] = kStack;
    static u32 entry = 0x2000;
    const u16 id = g_jit.add_native(native_call_inwards, &entry, "inwards");
    // MOVE.W #99,D0 ; loop: ADDQ.L #1,D1 ; DBF D0,loop ; RTS
    r.code(0x2000, {0x303C, 99, 0x5281, 0x51C8, 0xFFFC, 0x4E75});
    r.program(kCode, {static_cast<u16>(0xA000 | id), 0x2801});  // MOVE.L D1,D4
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[3], 1u);
    CHECK_EQ(task.cpu.d[4], 100u);
    CHECK(task.releases > 0);
    CHECK_EQ(task.deepest_release, 1u);
    CHECK_EQ(h.wrong.load(), 0u);
}

void native_call_open_inwards(void* ctx, Machine& m) {
    SharedTask& task = *SharedHost::running;
    const u32 releases = task.releases;
    CHECK_EQ(m.jit->call_guest(*static_cast<u32*>(ctx), 10000, true), ExitReason::Returned);
    CHECK(task.releases > releases);
    m.cpu.d[3] += 1;
}

void an_open_inner_run_lets_the_lock_go_and_is_preempted() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(1);
    task.cpu.a[7] = kStack;
    static u32 entry = 0x2000;
    const u16 id = g_jit.add_native(native_call_open_inwards, &entry, "inwards");
    // MOVE.W #99,D0 ; loop: ADDQ.L #1,D1 ; DBF D0,loop ; RTS
    r.code(0x2000, {0x303C, 99, 0x5281, 0x51C8, 0xFFFC, 0x4E75});
    r.program(kCode, {static_cast<u16>(0xA000 | id), 0x2801});  // MOVE.L D1,D4
    PreemptCapture cap{};
    g_jit.set_preempt_hook(record_preempt, &cap);
    // A resched ends the chain in the inner run, as in the outer one.
    task.on_release = [] { g_jit.request_resched(1); };
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[3], 1u);
    CHECK_EQ(task.cpu.d[4], 100u);
    CHECK_EQ(task.deepest_release, 2u);
    CHECK_EQ(cap.max_depth, 2u);
    CHECK(cap.calls > 100u);  // once for each block of the loop
    CHECK_EQ(h.wrong.load(), 0u);
}

void the_budget_and_faults_end_a_chain() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    task.cpu.a[7] = kStack;
    r.code(kCode, {kCountForEver[0], kCountForEver[1]});
    CHECK_EQ(h.run(task, kCode, 100), ExitReason::Budget);
    CHECK_EQ(task.cpu.d[0], 100u);
    CHECK_EQ(task.cpu.pc, kCode);
    CHECK_EQ(task.run.budget_left, 0u);
    CHECK_EQ(task.releases, 1u);
    CHECK_EQ(h.run(task, kCode, 0), ExitReason::Budget);
    CHECK_EQ(task.releases, 1u);

    // BRA.S +0 ; MOVE.L (A0),D0
    r.program(0x1100, {0x6000, 0x0002, 0x2010});
    task.cpu.a[0] = 0x4001;
    CHECK_EQ(h.run(task, 0x1100), ExitReason::AddressError);
    CHECK_EQ(task.cpu.pc, 0x1104u);
    CHECK_EQ(task.cpu.fault_addr, 0x4001u);
}

// The registers of a processor in translated code can be looked at, and none
// of one that is not.
void a_chain_shows_its_registers() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(5);
    task.cpu.a[7] = kStack;
    task.cpu.d[2] = 0x12345678;
    r.program(kCode, {0x7001});  // MOVEQ #1,D0
    CpuState seen{};
    bool shown = false;
    bool other = true;
    task.on_release = [&] {
        shown = g_jit.chain_registers(5, seen);
        other = g_jit.chain_registers(6, seen);
    };
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK(shown);
    CHECK(!other);
    CHECK_EQ(seen.d[2], 0x12345678u);
    CHECK(!g_jit.chain_registers(5, seen));
    CHECK(!g_jit.chain_registers(kCores, seen));
}

// A chain that keeps the lock works on a copy of the registers too: its own
// processor, as from an interrupt there, is shown that copy.
void a_chain_that_keeps_the_lock_shows_its_processor_its_registers() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(5);
    task.releasable = false;
    task.cpu.a[7] = kStack;
    task.cpu.d[2] = 0x12345678;
    r.program(kCode, {0x7001});  // MOVEQ #1,D0
    CpuState seen{};
    bool shown = false;
    bool other = true;
    bool outside = true;
    task.on_serialize = [&] {
        // What the machine holds meanwhile is as old as the chain.
        r.m.cpu.d[2] = 0;
        shown = g_jit.chain_registers(5, seen);
        other = g_jit.chain_registers(6, seen);
        outside = !g_jit.in_translated_code(5);
    };
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.releases, 0u);
    CHECK(shown);
    CHECK(!other);
    CHECK(outside);  // it holds the lock, so no pause waits for it
    CHECK_EQ(seen.d[2], 0x12345678u);
    CHECK(!g_jit.chain_registers(5, seen));
}

void events_reach_the_processor_they_are_for() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(3);
    task.cpu.a[7] = kStack;
    r.code(kCode, {kCountForEver[0], kCountForEver[1]});
    HookCalls preempted;
    HookCalls attended;
    g_jit.set_preempt_hook(count_hook, &preempted);
    g_jit.set_attention_hook(count_hook, &attended);

    // A resched for this processor, posted while it is away, ends each chain
    // after a block.
    task.on_release = [] { g_jit.request_resched(3); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 10u);
    CHECK_EQ(preempted.of_core[3].load(), 10u);
    CHECK_EQ(attended.of_core[3].load(), 0u);

    // One for another processor leaves the chain alone.
    task.on_release = [] { g_jit.request_resched(4); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 11u);
    CHECK_EQ(preempted.of_core[3].load(), 11u);

    task.on_release = [] { g_jit.raise_attention(3); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 21u);
    CHECK_EQ(attended.of_core[3].load(), 10u);

    task.on_release = [] { g_jit.raise_attention(4); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 22u);
    CHECK_EQ(attended.of_core[3].load(), 10u);

    // Attention for all of them.
    task.on_release = [] { g_jit.raise_attention(); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 32u);

    // An interrupt for this processor ends the chain too; the one raised in
    // the last chain waits for the next run. One for another processor
    // does not end the chain.
    HookCalls interrupted;
    g_jit.set_interrupt_hook(count_hook, &interrupted);
    task.on_release = [] { g_jit.raise_interrupt(3); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 42u);
    CHECK_EQ(interrupted.of_core[3].load(), 9u);
    task.on_release = [] { g_jit.raise_interrupt(4); };
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(task.releases, 43u);
    CHECK_EQ(interrupted.of_core[3].load(), 10u);
    g_jit.set_interrupt_hook(nullptr, nullptr);
    CHECK_EQ(attended.of_core[3].load(), 20u);

    // What was raised for a processor waits for it, and is taken once.
    task.on_release = nullptr;
    task.core = 4;
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(attended.of_core[4].load(), 1u);
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(attended.of_core[4].load(), 1u);
    task.core = 31;
    CHECK_EQ(h.run(task, kCode, 10), ExitReason::Budget);
    CHECK_EQ(attended.of_core[31].load(), 1u);
    // A processor there cannot be is ignored.
    g_jit.request_resched(kCores);
    g_jit.raise_attention(kCores);
    CHECK(!g_jit.in_translated_code(kCores));
    CHECK_EQ(h.wrong.load(), 0u);
}

void request_stop_hook(void*) {
    g_jit.request_stop();
}

void a_stop_asked_for_before_a_chain_lets_one_block_run() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    task.cpu.a[7] = kStack;
    g_jit.set_preempt_hook(request_stop_hook, nullptr);
    r.code(kCode, {kCountForEver[0], kCountForEver[1]});
    CHECK_EQ(h.run(task, kCode, 1000), ExitReason::Stopped);
    CHECK_EQ(task.cpu.d[0], 1u);
    CHECK(!task.run.stop);

    // The block's native runs, as on one processor.
    g_native_calls = 0;
    const u16 id = g_jit.add_native(native_seven, &g_native_calls, "seven");
    r.program(0x1100, {static_cast<u16>(0xA000 | id)});
    CHECK_EQ(h.run(task, 0x1100, 1000), ExitReason::Stopped);
    CHECK_EQ(g_native_calls, 1);
}

// A task another processor stops or removes while it runs without the lock:
// the native its chain ended at is not called.
void a_stop_or_a_removal_from_outside_ends_the_run() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    task.cpu.a[7] = kStack;
    g_native_calls = 0;
    const u16 id = g_jit.add_native(native_seven, &g_native_calls, "seven");
    // MOVEQ #1,D1 ; the native ; MOVEQ #2,D2
    r.program(kCode, {0x7201, static_cast<u16>(0xA000 | id), 0x7402});

    task.on_release = [&task] { task.run.stop = true; };
    CHECK_EQ(h.run(task, kCode), ExitReason::Stopped);
    CHECK_EQ(g_native_calls, 0);
    CHECK_EQ(task.cpu.d[1], 1u);
    CHECK_EQ(task.cpu.exit, ExitReason::Stopped);
    CHECK(!task.run.stop);

    task.on_release = nullptr;
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(g_native_calls, 1);

    task.on_release = [&task] { task.removed = true; };
    CHECK_EQ(h.run(task, kCode), ExitReason::Stopped);
    CHECK_EQ(g_native_calls, 1);
    task.removed = false;

    // Without an A-line: the resched that goes with it ends the chain.
    r.code(0x1100, {kCountForEver[0], kCountForEver[1]});
    task.cpu.d[0] = 0;
    task.on_release = [&task] {
        task.run.stop = true;
        g_jit.request_resched(0);
    };
    CHECK_EQ(h.run(task, 0x1100, 1000), ExitReason::Stopped);
    CHECK_EQ(task.cpu.d[0], 1u);

    // A fault ends the run before a stop does, but not before a removal.
    r.program(0x1200, {0x2010});  // MOVE.L (A0),D0
    task.cpu.a[0] = 0x4001;
    task.on_release = [&task] { task.run.stop = true; };
    CHECK_EQ(h.run(task, 0x1200), ExitReason::AddressError);
    task.on_release = [&task] { task.removed = true; };
    CHECK_EQ(h.run(task, 0x1200), ExitReason::Stopped);
    CHECK_EQ(h.wrong.load(), 0u);
}

void each_processor_serializes_once_for_new_code() {
    Rig r;
    SharedHost h(r.m);
    SharedTask first(0);
    SharedTask second(1);
    first.cpu.a[7] = kStack;
    second.cpu.a[7] = kStack;
    r.program(kCode, {0x7001});
    r.program(0x1100, {0x7002});
    // The block and the halt stub, each translated before a chain of its own.
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);
    CHECK_EQ(h.serialized[0].load(), 2u);
    CHECK_EQ(h.serialized[1].load(), 0u);
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);  // all cached
    CHECK_EQ(h.serialized[0].load(), 2u);
    CHECK_EQ(h.run(first, 0x1100), ExitReason::Halt);
    CHECK_EQ(h.serialized[0].load(), 3u);
    CHECK_EQ(h.run(second, kCode), ExitReason::Halt);
    CHECK_EQ(h.serialized[1].load(), 1u);

    h.enter(first);
    g_jit.flush();
    h.leave(first);
    CHECK_EQ(h.serialized[0].load(), 3u);
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);
    CHECK_EQ(h.serialized[0].load(), 5u);
    CHECK_EQ(h.serialized[1].load(), 1u);
    // Also before code run under the lock.
    second.releasable = false;
    CHECK_EQ(h.run(second, kCode), ExitReason::Halt);
    CHECK_EQ(h.serialized[1].load(), 2u);
}

// A block another processor translates while a chain runs, found in the cache
// by that chain: the processor serializes before it enters the block.
void a_chain_serializes_before_it_enters_newer_code() {
    Rig r;
    SharedHost h(r.m);
    SharedTask first(0);
    SharedTask second(1);
    first.cpu.a[7] = kStack;
    second.cpu.a[7] = kStack + 0x100;
    first.cpu.a[1] = 0x4100;
    second.cpu.a[1] = 0x4000;
    r.code(kCode, {0x4EF8, 0x1100});  // JMP $1100.w
    r.program(0x1100, {0x7005, 0x2280});  // MOVEQ #5,D0 ; MOVE.L D0,(A1)
    u32 calls = 0;
    u32 stored = 0xFFFFFFFF;
    first.on_serialize = [&] {
        if (++calls == 1) {
            std::thread other([&] { h.wrong += h.run(second, 0x1100) != ExitReason::Halt; });
            other.join();
        } else if (calls == 2) {
            stored = r.get32(0x4100);
        }
    };
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);
    CHECK_EQ(calls, 2u);
    CHECK_EQ(stored, 0u);
    CHECK_EQ(r.get32(0x4100), 5u);
    // The one chain ran all of it.
    CHECK_EQ(first.releases, 1u);
    // Nothing new since: none for what is cached.
    CHECK_EQ(h.run(first, kCode), ExitReason::Halt);
    CHECK_EQ(calls, 2u);
    CHECK_EQ(h.wrong.load(), 0u);
}

// Attention raised while there is one processor, and not yet taken, is every
// processor's once they share the translator.
void attention_raised_before_the_host_reaches_the_processors() {
    for (const bool for_one : {false, true}) {
        Rig r;
        HookCalls attended;
        g_jit.set_attention_hook(count_hook, &attended);
        if (for_one) {
            g_jit.raise_attention(0u);
        } else {
            g_jit.raise_attention();
        }
        SharedHost h(r.m);
        SharedTask task(0);
        task.cpu.a[7] = kStack;
        r.program(kCode, {0x7001});
        for (const u32 core : {0u, 3u, 31u, 32u, 63u, 64u, kCores - 1}) {
            task.core = core;
            CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
            CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
            CHECK_EQ(attended.of_core[core].load(), 1u);
        }
    }
}

void a_task_in_a_chain_is_in_translated_code_until_it_leaves() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(5);
    task.cpu.a[7] = kStack;
    r.program(kCode, {0x7001});
    bool inside = false;
    task.on_release = [&inside] { inside = g_jit.in_translated_code(5); };
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK(inside);
    CHECK(!g_jit.in_translated_code(5));
    CHECK(!g_jit.in_translated_code(0));
}

// A processor held in translated code, before its first block, until the
// flush that waits for it has had to wait: the flush returns only after the
// processor is out.
void a_flush_waits_for_a_processor_in_translated_code() {
    Rig r;
    SharedHost h(r.m);
    SharedTask main_task(0);
    SharedTask away(1);
    away.cpu.a[7] = kStack;
    r.program(kCode, {0x7001});  // MOVEQ #1,D0
    std::atomic<bool> stalled{false};
    std::atomic<bool> waited{false};
    away.on_serialize = [&] {
        stalled = true;
        wait_until([&] { return waited.load(); });
    };
    ExitReason why = ExitReason::None;
    std::thread thread([&] { why = h.run(away, kCode); });
    wait_until([&] { return stalled.load(); });
    h.on_relax = [&] { waited = true; };
    h.enter(main_task);
    CHECK(g_jit.in_translated_code(1));
    g_jit.flush();
    CHECK(waited);
    CHECK(!g_jit.in_translated_code(1));
    h.leave(main_task);
    thread.join();
    CHECK_EQ(why, ExitReason::Halt);
    CHECK_EQ(away.cpu.d[0], 1u);
    CHECK_EQ(h.serialized[1].load(), 2u);
}

struct Migration {
    SharedHost* host;
    u32 target;
    u32 moves = 0;
};

// Takes the task to the next processor, as a switch of tasks can.
void migrate_hook(void* ctx) {
    Migration& m = *static_cast<Migration*>(ctx);
    ++m.moves;
    m.host->move((SharedHost::running->core + 1) % 4);
}

void native_moving_jumper(void* ctx, Machine& m) {
    Migration& migration = *static_cast<Migration*>(ctx);
    migration.host->move(7);
    CHECK(m.jit->continue_at(migration.target));
}

void a_task_goes_on_whichever_processor_it_is_moved_to() {
    Rig r;
    SharedHost h(r.m);
    SharedTask task(0);
    task.cpu.a[7] = kStack;
    Migration migration{&h, 0x2100};
    const u16 jumper = g_jit.add_native(native_moving_jumper, &migration, "jumper");
    r.code(0x3000, {static_cast<u16>(0xA000 | jumper), 0x4E75});
    r.code(0x2100, {0x7405, 0x4E75});  // MOVEQ #5,D2 ; RTS
    // JSR $3000.w ; MOVE.L D2,D5
    r.program(kCode, {0x4EB8, 0x3000, 0x2A02});
    CHECK_EQ(h.run(task, kCode), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[5], 5u);
    CHECK_EQ(task.cpu.a[7], kStack);
    CHECK_EQ(task.core, 7u);

    // MOVE.W #999,D0 ; MOVEQ #0,D1 ; loop: ADDQ.L #1,D1 ; DBF D0,loop
    r.program(0x1100, {0x303C, 999, 0x7200, 0x5281, 0x51C8, 0xFFFC});
    task.core = 0;
    CHECK_EQ(h.run(task, 0x1100), ExitReason::Halt);  // translates it all
    const u32 translating = h.serialized[0];
    g_jit.set_preempt_hook(migrate_hook, &migration);
    task.on_release = [] { g_jit.request_resched(SharedHost::running->core); };
    CHECK_EQ(h.run(task, 0x1100), ExitReason::Halt);
    CHECK_EQ(task.cpu.d[1], 1000u);
    CHECK(migration.moves > 900);
    // Once for each processor new to the code, however many chains it runs.
    CHECK_EQ(h.serialized[0].load(), translating);
    for (u32 core = 0; core < 4; ++core) {
        CHECK(core == 0 || h.serialized[core] == 1u);
        CHECK(!g_jit.in_translated_code(core));
    }
    CHECK_EQ(h.wrong.load(), 0u);
}

// A task on a thread of its own that runs from pc until it is ended.
struct Runner {
    Runner(SharedHost& host, u32 core, u32 pc, u32 counter,
           std::function<void()> on_serialize = nullptr)
        : task(core) {
        task.on_serialize = std::move(on_serialize);
        task.cpu.a[0] = counter;
        task.cpu.a[7] = kStack + 0x100 * core;
        thread = std::thread([this, &host, pc] {
            why = host.run(task, pc);
            done = true;
        });
    }

    SharedTask task;
    std::atomic<bool> done{false};
    ExitReason why = ExitReason::None;
    std::thread thread;
};

u32 counter_at(const Rig& r, u32 at) {
    u32 v = 0;
    CHECK(r.m.mem.read32(at, v));
    return v;
}

void wait_for_progress(const Rig& r, u32 at) {
    const u32 seen = counter_at(r, at);
    wait_until([&] { return counter_at(r, at) != seen; });
}

// Ends the runner's code as another processor does: under the lock it marks
// the task that is away, and makes its processor leave its blocks.
void stop_runner(SharedHost& h, SharedTask& by, Runner& runner) {
    h.enter(by);
    runner.task.run.stop = true;
    g_jit.request_resched(runner.task.core);
    h.leave(by);
    runner.thread.join();
    CHECK_EQ(runner.why, ExitReason::Stopped);
}

void events_cross_to_processors_in_translated_code() {
    Rig r;
    SharedHost h(r.m);
    SharedTask main_task(0);
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    HookCalls preempted;
    HookCalls attended;
    g_jit.set_preempt_hook(count_hook, &preempted);
    g_jit.set_attention_hook(count_hook, &attended);
    Runner one(h, 1, kCode, 0x4000);
    Runner two(h, 2, kCode, 0x4100);
    wait_for_progress(r, 0x4000);
    wait_for_progress(r, 0x4100);
    wait_until([] { return g_jit.in_translated_code(1) && g_jit.in_translated_code(2); });
    const u32 first_one = preempted.of_core[1];
    const u32 first_two = preempted.of_core[2];

    g_jit.request_resched(1);
    wait_until([&] { return preempted.of_core[1] > first_one; });
    CHECK_EQ(preempted.of_core[1].load(), first_one + 1);
    CHECK_EQ(preempted.of_core[2].load(), first_two);

    g_jit.raise_attention(2);
    wait_until([&] { return attended.of_core[2] > 0; });
    CHECK_EQ(attended.of_core[2].load(), 1u);
    CHECK_EQ(attended.of_core[1].load(), 0u);

    g_jit.raise_attention();
    wait_until([&] { return attended.of_core[1] > 0 && attended.of_core[2] > 1; });
    CHECK_EQ(attended.of_core[1].load(), 1u);
    CHECK_EQ(attended.of_core[2].load(), 2u);

    stop_runner(h, main_task, two);
    wait_for_progress(r, 0x4000);
    CHECK(!one.done);
    h.enter(main_task);
    one.task.removed = true;
    g_jit.request_resched(1);
    h.leave(main_task);
    one.thread.join();
    CHECK_EQ(one.why, ExitReason::Stopped);
    CHECK_EQ(h.wrong.load(), 0u);
}

void a_pause_holds_every_processor_out_of_translated_code() {
    Rig r;
    SharedHost h(r.m);
    SharedTask main_task(0);
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    Runner one(h, 1, kCode, 0x4000);
    Runner two(h, 2, kCode, 0x4100);
    for (int round = 0; round < 50; ++round) {
        wait_for_progress(r, 0x4000);
        wait_for_progress(r, 0x4100);
        h.enter(main_task);
        g_jit.pause_world();
        CHECK(!g_jit.in_translated_code(1));
        CHECK(!g_jit.in_translated_code(2));
        const u32 first = counter_at(r, 0x4000);
        const u32 second = counter_at(r, 0x4100);
        for (int turn = 0; turn < 20; ++turn) {
            std::this_thread::yield();
        }
        CHECK_EQ(counter_at(r, 0x4000), first);
        CHECK_EQ(counter_at(r, 0x4100), second);
        h.leave(main_task);
    }
    stop_runner(h, main_task, one);
    stop_runner(h, main_task, two);
    CHECK_EQ(h.wrong.load(), 0u);
}

// Two processors, 1 and 2 as a rule, held in translated code, on their way into their first
// block, until they are let go.
struct HeldRunners {
    explicit HeldRunners(SharedHost& host, u32 first = 1, u32 second = 2)
        : cores{first, second},
          one(host, first, kCode, 0x4000, [this] { hold(); }),
          two(host, second, kCode, 0x4100, [this] { hold(); }) {
        wait_until([this] {
            return g_jit.in_translated_code(cores[0]) && g_jit.in_translated_code(cores[1]);
        });
    }

    void hold() {
        wait_until([this] { return free.load(); });
    }

    // Returns once both have left translated code. Any thread may call it.
    void let_go() {
        free = true;
        wait_until([this] {
            return !g_jit.in_translated_code(cores[0]) && !g_jit.in_translated_code(cores[1]);
        });
    }

    u32 cores[2];
    std::atomic<bool> free{false};
    Runner one;
    Runner two;
};

// A pause waits five seconds of the host's clock and then names the
// processors still in translated code. No more than a millisecond counts
// between two readings, so a clock that jumps ends no wait early.
void a_pause_names_the_processors_that_do_not_leave() {
    struct Clock {
        u64 step;
        u32 readings;  // the one the wait starts at, and one for each turn
        u32 one = 1;
        u32 two = 2;
    };
    for (const Clock clock : {Clock{400, 12501}, Clock{1000, 5001}, Clock{3600000000, 5001},
                              Clock{1000, 5001, 31, 32}, Clock{1000, 5001, 63, 64},
                              Clock{1000, 5001, 100, kCores - 1}}) {
        Rig r;
        SharedHost h(r.m);
        SharedTask main_task(0);
        r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
        HeldRunners held(h, clock.one, clock.two);
        u64 now = 123;
        u32 readings = 0;
        h.on_clock = [&] {
            ++readings;
            return now += clock.step;
        };
        std::vector<u32> named;
        u32 reports = 0;
        h.on_no_answer = [&](const CoreSet& cores) {
            ++reports;
            cores.for_each([&](u32 core) { named.push_back(core); });
            held.let_go();
        };
        h.enter(main_task);
        g_jit.pause_world();
        CHECK_EQ(reports, 1u);
        CHECK((named == std::vector<u32>{clock.one, clock.two}));
        CHECK_EQ(readings, clock.readings);
        CHECK(!g_jit.in_translated_code(clock.one));
        CHECK(!g_jit.in_translated_code(clock.two));
        h.on_clock = nullptr;
        h.leave(main_task);
        stop_runner(h, main_task, held.one);
        stop_runner(h, main_task, held.two);
        CHECK_EQ(h.wrong.load(), 0u);
    }
}

// A machine that was stopped finds its clock far ahead once, which is no
// longer a wait than a millisecond; a clock that goes back counts nothing.
void a_pause_counts_no_time_it_did_not_see_pass() {
    Rig r;
    SharedHost h(r.m);
    SharedTask main_task(0);
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    HeldRunners held(h);
    u32 readings = 0;
    h.on_clock = [&]() -> u64 {
        if (++readings == 20000) {
            held.let_go();
        }
        return readings == 1 ? 0 : 3600000000ull - readings;
    };
    h.enter(main_task);
    g_jit.pause_world();
    CHECK_EQ(readings, 20000u);
    h.on_clock = nullptr;
    h.leave(main_task);
    stop_runner(h, main_task, held.one);
    stop_runner(h, main_task, held.two);
    CHECK_EQ(h.wrong.load(), 0u);
}

void a_pause_without_a_clock_or_a_report_waits_on() {
    for (const bool clock : {false, true}) {
        Rig r;
        SharedHost h(r.m);
        SharedTask main_task(0);
        Jit::CoreHost host = h.host();
        if (clock) {
            host.no_answer = nullptr;
        } else {
            host.now_us = nullptr;
        }
        CHECK(g_jit.set_core_host(host));
        r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
        HeldRunners held(h);
        u64 now = 0;
        h.on_clock = [&] { return now += 1000; };
        u32 turns = 0;
        h.on_relax = [&] {
            if (++turns == 20000) {
                held.let_go();
            }
        };
        h.enter(main_task);
        g_jit.pause_world();
        CHECK_EQ(turns, 20000u);
        h.on_relax = nullptr;
        h.on_clock = nullptr;
        h.leave(main_task);
        stop_runner(h, main_task, held.one);
        stop_runner(h, main_task, held.two);
        CHECK_EQ(h.wrong.load(), 0u);
    }
}

// The owner of the lock runs its own code, letting the lock go again and
// again, while the processors it paused stay where they are.
void an_owner_runs_alone_between_its_holds() {
    Rig r;
    SharedHost h(r.m);
    SharedTask main_task(0);
    main_task.cpu.a[7] = kStack;
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    // MOVE.W #1999,D0 ; loop: ADDQ.L #1,D1 ; DBF D0,loop
    r.program(0x1100, {0x303C, 1999, 0x5281, 0x51C8, 0xFFFC});
    Runner one(h, 1, kCode, 0x4000);
    Runner two(h, 2, kCode, 0x4100);
    for (int round = 0; round < 5; ++round) {
        wait_for_progress(r, 0x4000);
        wait_for_progress(r, 0x4100);
        h.enter(main_task);
        CHECK(h.lock.claim(0));
        g_jit.pause_world();
        const u32 first = counter_at(r, 0x4000);
        const u32 second = counter_at(r, 0x4100);
        const u32 releases = main_task.releases;
        main_task.on_release = [] { g_jit.request_resched(0); };
        g_jit.set_preempt_hook([](void*) { std::this_thread::yield(); }, nullptr);
        r.m.cpu.d[1] = 0;
        r.m.cpu.pc = 0x1100;
        CHECK_EQ(g_jit.run(1u << 20), ExitReason::Halt);
        CHECK_EQ(r.m.cpu.d[1], 2000u);
        CHECK(main_task.releases > releases + 2000);
        CHECK_EQ(counter_at(r, 0x4000), first);
        CHECK_EQ(counter_at(r, 0x4100), second);
        g_jit.set_preempt_hook(nullptr, nullptr);
        main_task.on_release = nullptr;
        CHECK(h.lock.disclaim(0));
        h.leave(main_task);
    }
    stop_runner(h, main_task, one);
    stop_runner(h, main_task, two);
    CHECK_EQ(h.wrong.load(), 0u);
}

void count_one(void* ctx) {
    ++*static_cast<u32*>(ctx);
}

// One processor chains cached blocks as one of several does: the hook is
// called when a chain has ended, not before every block of it.
void one_processor_calls_the_hook_once_for_each_chain() {
    Rig r;
    // MOVE.W #999,D0 ; MOVEQ #0,D1 ; loop: ADDQ.L #1,D1 ; DBF D0,loop
    r.program(kCode, {0x303C, 999, 0x7200, 0x5281, 0x51C8, 0xFFFC});
    CHECK_EQ(r.go(kCode), ExitReason::Halt);  // translates it all
    u32 calls = 0;
    g_jit.set_preempt_hook(count_one, &calls);
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 1000u);
    CHECK_EQ(calls, 1u);
    // A budget ends a chain at its block.
    CHECK_EQ(r.go(kCode, 10), ExitReason::Budget);
    CHECK_EQ(r.cpu().d[1], 10u);
    CHECK_EQ(calls, 2u);
}

// What a test's interrupt hook does, as exec does for a 68000 interrupt:
// the pc and SR go on A7 and the handler runs in supervisor mode.
struct InterruptEntry {
    Rig* r = nullptr;
    u32 handler = 0;
    u32 calls = 0;
};

void enter_handler(void* ctx) {
    InterruptEntry& entry = *static_cast<InterruptEntry*>(ctx);
    CpuState& cpu = entry.r->cpu();
    ++entry.calls;
    cpu.a[7] -= 6;
    entry.r->put16(cpu.a[7], cpu.sr);
    entry.r->put32(cpu.a[7] + 2, cpu.pc);
    cpu.sr = static_cast<u16>(0x2600 | (cpu.sr & 0xFF));
    cpu.pc = entry.handler;
}

// An interrupt raised for the processor is taken before the next block of
// an open run, once; RTE in the handler goes back to where it came in.
void an_interrupt_enters_its_handler_before_the_next_block() {
    Rig r;
    r.program(kCode, {0x7201});  // MOVEQ #1,D1
    InterruptEntry entry{&r, r.place({0x742A, 0x4E73}), 0};  // MOVEQ #42,D2 ; RTE
    g_jit.set_interrupt_hook(enter_handler, &entry);
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(entry.calls, 0u);
    CHECK_EQ(r.cpu().d[2], 0u);

    g_jit.raise_interrupt(0);
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(entry.calls, 1u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[2], 42u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().sr & 0x2700u, 0u);
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(entry.calls, 1u);
}

struct PermitWatch {
    Machine* m = nullptr;
    std::vector<u32> at;  // the pc at each call of the hook
};

// A hook may ask for its chain to end where two bytes both come to be 0xFF.
void a_chain_ends_at_the_permit_the_hook_asked_for() {
    Rig r;
    // MOVE.B #$FF,(A0) ; BRA.W next ; MOVE.B #$FF,1(A0) ; BRA.W next ;
    // MOVEQ #1,D1 ; BRA.W next
    r.program(kCode, {0x10BC, 0x00FF, 0x6000, 0x0002, 0x117C, 0x00FF, 0x0001, 0x6000, 0x0002,
                      0x7201, 0x6000, 0x0002});
    r.cpu().a[0] = kData;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);  // translates it all
    r.put16(kData, 0);
    PermitWatch watch;
    watch.m = &r.m;
    g_jit.set_preempt_hook(
        [](void* ctx) {
            PermitWatch& w = *static_cast<PermitWatch*>(ctx);
            w.at.push_back(w.m->cpu.pc);
            if (w.at.size() == 1) {
                g_jit.end_chain_at_permit(kData);
            }
        },
        &watch);
    // One byte alone ends nothing: the chain ends after the second block.
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(watch.at.size(), 2u);
    CHECK_EQ(watch.at.back(), kCode + 18);
    // It was asked for that chain only.
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(watch.at.size(), 3u);
    // Bytes outside guest memory are none to watch.
    g_jit.end_chain_at_permit(0xFFFFFFFF);
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(watch.at.size(), 4u);
}

// What a test of one processor's events sees of its hooks.
struct Interrupted {
    std::atomic<u32> preempted{0};
    std::atomic<u32> attended{0};
};

// An interrupt, here another thread, ends a chain of one processor with a
// resched or with attention.
void events_end_a_chain_of_one_processor() {
    Rig r;
    // ADDQ.L #1,(A0) ; BRA.S back
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    r.cpu().a[0] = kData;
    static Interrupted seen;
    seen.preempted = 0;
    seen.attended = 0;
    g_jit.set_preempt_hook([](void*) { ++seen.preempted; }, nullptr);
    g_jit.set_attention_hook(
        [](void*) {
            if (++seen.attended == 2) {
                g_jit.request_stop();
            }
        },
        nullptr);
    std::thread interrupt([&r] {
        wait_for_progress(r, kData);
        const u32 before = seen.preempted;
        g_jit.request_resched(0);
        wait_until([&] { return seen.preempted > before; });
        wait_for_progress(r, kData);
        g_jit.raise_attention();
        wait_until([] { return seen.attended > 0; });
        wait_for_progress(r, kData);
        // Where there is one processor, any number names it.
        g_jit.raise_attention(7);
    });
    CHECK_EQ(r.go(kCode, 1ull << 40), ExitReason::Stopped);
    interrupt.join();
    CHECK_EQ(seen.attended.load(), 2u);
    // Before the first block, and once after each of the three events at most.
    CHECK(seen.preempted >= 2u);
    CHECK(seen.preempted <= 4u);
}

CpuState g_interrupted_registers;
volatile sig_atomic_t g_interrupted_in_chain = 0;

// As a tick does: looks at the registers and ends the chain.
void look_at_the_chain(int) {
    if (g_jit.chain_registers(0, g_interrupted_registers) &&
        !g_jit.chain_registers(1, g_interrupted_registers)) {
        g_interrupted_in_chain = 1;
        g_jit.request_resched(0);
    }
}

// The registers of one processor's chain are its copy: an interrupt there is
// shown them, as the machine's are as old as the chain.
void a_chain_of_one_processor_shows_its_registers() {
    Rig r;
    // ADDQ.L #1,(A0) ; BRA.S back
    r.code(kCode, {kCountInMemoryForEver[0], kCountInMemoryForEver[1]});
    r.cpu().a[0] = kData;
    r.cpu().d[2] = 0x12345678;
    g_interrupted_in_chain = 0;
    g_jit.set_preempt_hook(
        [](void*) {
            if (g_interrupted_in_chain != 0) {
                g_jit.request_stop();
            }
        },
        nullptr);
    CpuState outside{};
    CHECK(!g_jit.chain_registers(0, outside));
    const auto old = std::signal(SIGUSR1, look_at_the_chain);
    const pthread_t runner = pthread_self();
    std::atomic<bool> done{false};
    std::thread interrupt([&] {
        wait_for_progress(r, kData);
        wait_until([&] {
            pthread_kill(runner, SIGUSR1);
            std::this_thread::yield();
            return done.load() || g_interrupted_in_chain != 0;
        });
    });
    CHECK_EQ(r.go(kCode, 1ull << 40), ExitReason::Stopped);
    done = true;
    interrupt.join();
    std::signal(SIGUSR1, old);
    CHECK_EQ(g_interrupted_in_chain, 1);
    CHECK_EQ(g_interrupted_registers.d[2], 0x12345678u);
    CHECK_EQ(g_interrupted_registers.a[0], kData);
    CHECK(!g_jit.chain_registers(0, outside));
}

constexpr u32 kWorkers = 4;
constexpr u32 kPasses = 1000;

// A program of its own for each worker: D1 counts the passes in steps of
// the worker's own, D2 adds them up, and both are stored at (A0).
u32 worker_code(u32 worker) {
    return 0x2000 + 0x400 * worker;
}

void place_worker(Rig& r, u32 worker, u16 native) {
    const u16 step = static_cast<u16>(worker + 1);
    // MOVEQ #0,D1 ; MOVEQ #0,D2 ; MOVE.W #n,D0 ; loop: ADDQ.L #step,D1 ;
    // BSR.S sub ; MOVE.L D2,(A0) ; DBF D0,loop ; the native ; JMP halt ;
    // sub: ADD.L D1,D2 ; MOVE.L D2,4(A0) ; RTS
    r.code(worker_code(worker),
           {0x7200, 0x7400, 0x303C, static_cast<u16>(kPasses - 1),
            static_cast<u16>(0x5081 | (step << 9)), 0x610C, 0x2082, 0x51C8, 0xFFF8,
            static_cast<u16>(0xA000 | native), kJmpHalt[0], kJmpHalt[1], 0xD481, 0x2142, 0x0004,
            0x4E75});
}

struct NativeCount {
    SharedHost* host;
    // Written under the lock only.
    u32 calls = 0;
};

void native_counting(void* ctx, Machine&) {
    NativeCount& count = *static_cast<NativeCount*>(ctx);
    count.host->wrong += !count.host->lock.held_by(SharedHost::running->core);
    ++count.calls;
}

// Four processors run loops of their own while a fifth translates other code
// and flushes, again and again. With a small region the translations of the
// workers flush it as well. However the host schedules them, each worker runs
// a round before the first flush and a whole one after the last.
void processors_run_while_the_code_is_flushed(usize region_bytes, u32 block_limit, u32 flushes) {
    Rig r(region_bytes);
    g_jit.set_block_limit(block_limit);
    SharedHost h(r.m);
    NativeCount counted{&h};
    const u16 native = g_jit.add_native(native_counting, &counted, "counting");
    for (u32 i = 0; i < kWorkers; ++i) {
        place_worker(r, i, native);
    }
    // Other code, which comes to lie where the workers' blocks were.
    constexpr u32 kOthers = 8;
    for (u32 j = 0; j < kOthers; ++j) {
        // MOVEQ #j,D1 ; ADDQ.L #7,D2 ; BRA.S +0 ; EOR.L D1,D2 ; SWAP D1 ;
        // BRA.S +0 ; SUBQ.L #3,D1
        r.program(0x6000 + 0x100 * j, {static_cast<u16>(0x7200 | j), 0x5E82, 0x6000, 0x0002,
                                       0xB382, 0x4841, 0x6000, 0x0002, 0x5781});
    }

    std::atomic<bool> flushed{false};
    std::atomic<u32> bad{0};
    std::atomic<u32> rounds{0};
    std::atomic<u32> started{0};  // workers that have run a round
    std::vector<std::unique_ptr<SharedTask>> tasks;
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kWorkers; ++i) {
        tasks.push_back(std::make_unique<SharedTask>(i));
        SharedTask& task = *tasks.back();
        task.cpu.a[0] = 0x4000 + 0x100 * i;
        task.cpu.a[7] = 0x9000 + 0x100 * i;
        threads.emplace_back([&, i] {
            bool last = false;
            for (u32 round = 0; round < 20 || !last; ++round) {
                last = flushed;  // read first: the round then follows the flushes
                r.m.mem.write32(0x4000 + 0x100 * i, 0);
                r.m.mem.write32(0x4004 + 0x100 * i, 0);
                const ExitReason why = h.run(task, worker_code(i));
                const u32 step = i + 1;
                const u32 sum = step * (kPasses * (kPasses + 1) / 2);
                u32 stored = 0;
                u32 inner = 0;
                r.m.mem.read32(0x4000 + 0x100 * i, stored);
                r.m.mem.read32(0x4004 + 0x100 * i, inner);
                bad += why != ExitReason::Halt || task.cpu.d[1] != step * kPasses ||
                       task.cpu.d[2] != sum || stored != sum || inner != sum ||
                       task.cpu.a[7] != 0x9000 + 0x100 * i;
                ++rounds;
                started += round == 0;
            }
        });
    }
    wait_until([&] { return started == kWorkers; });
    SharedTask flusher(kWorkers);
    flusher.cpu.a[7] = 0x9800;
    u32 flusher_bad = 0;
    for (u32 n = 0; n < flushes; ++n) {
        // By turns in one hold and letting the lock go around its blocks.
        flusher.releasable = (n & 1) != 0;
        h.enter(flusher);
        g_jit.flush();
        for (u32 j = 0; j < 4; ++j) {
            const u32 which = (n + j) % kOthers;
            r.m.cpu.pc = 0x6000 + 0x100 * which;
            r.m.cpu.d[2] = 0;
            flusher_bad += g_jit.run(1000) != ExitReason::Halt;
            // D2 = 7 ^ which, D1 = which swapped, less 3.
            flusher_bad += r.m.cpu.d[2] != (7u ^ which) || r.m.cpu.d[1] != (which << 16) - 3;
        }
        h.leave(flusher);
        if (n % 8 == 0) {
            const u32 seen = rounds;
            wait_until([&] { return rounds != seen; });
        }
        std::this_thread::yield();
    }
    flushed = true;
    for (std::thread& t : threads) {
        t.join();
    }
    CHECK_EQ(bad.load(), 0u);
    CHECK_EQ(flusher_bad, 0u);
    CHECK_EQ(h.wrong.load(), 0u);
    CHECK_EQ(counted.calls, rounds.load());
    for (u32 i = 0; i < kWorkers; ++i) {
        CHECK(tasks[i]->releases > 0);
        CHECK_EQ(tasks[i]->deepest_release, 1u);
        CHECK(h.serialized[i] > 1);
        CHECK(!g_jit.in_translated_code(i));
    }
}

// Processors that miss the same blocks at once translate each only once.
void a_block_is_translated_once_for_all_processors() {
    Rig r;
    SharedHost h(r.m);
    // MOVEQ #0,D1 ; MOVE.W #9,D0 ; loop: BSR.S one ; BSR.S two ;
    // DBF D0,loop ; JMP halt ; one: ADDQ.L #1,D1 ; RTS ; two: ADDQ.L #2,D1 ;
    // RTS
    r.code(kCode, {0x7200, 0x303C, 9, 0x610C, 0x610E, 0x51C8, 0xFFFA, kJmpHalt[0], kJmpHalt[1],
                   0x4E71, 0x5281, 0x4E75, 0x5481, 0x4E75});
    SharedTask alone(0);
    alone.cpu.a[7] = kStack;
    CHECK_EQ(h.run(alone, kCode), ExitReason::Halt);
    CHECK_EQ(alone.cpu.d[1], 30u);
    const usize once = g_jit.code_used();

    constexpr u32 kRounds = 200;
    SharedTask flusher(kWorkers);
    std::atomic<u32> bad{0};
    u32 grown = 0;
    auto between = [&]() noexcept {
        grown += g_jit.code_used() > once;
        h.enter(flusher);
        g_jit.flush();
        h.leave(flusher);
    };
    h.enter(flusher);
    g_jit.flush();
    h.leave(flusher);
    std::barrier gate(kWorkers, between);
    std::vector<std::thread> threads;
    for (u32 i = 0; i < kWorkers; ++i) {
        threads.emplace_back([&, i] {
            SharedTask task(i);
            task.cpu.a[7] = 0x9000 + 0x100 * i;
            for (u32 n = 0; n < kRounds; ++n) {
                bad += h.run(task, kCode) != ExitReason::Halt || task.cpu.d[1] != 30;
                gate.arrive_and_wait();
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    CHECK_EQ(bad.load(), 0u);
    CHECK_EQ(grown, 0u);
}

// --- the window -------------------------------------------------------

constexpr u32 kAddressMasks[] = {0xFFFFFFFF, 0x00FFFFFF};

// An address register that reaches guest memory at the address under the
// mask, with bits the mask drops where it drops any.
u32 reaching(u32 mask, u32 at) {
    return (0xAB000000 & ~mask) | at;
}

// What the window tests put at each offset from ExecBase: one pattern in
// guest memory and another in the task's own bytes.
u8 guest_pattern(u32 offset) {
    return static_cast<u8>(offset * 7 + 3);
}

u8 task_pattern(u32 offset) {
    return static_cast<u8>(offset * 11 + 0x61);
}

// One task on a translator with a window, around an ExecBase at kExecBase
// that A6 holds.
struct WindowRig {
    WindowRig(u32 address_mask, bool releasable) : mask(address_mask) {
        g_jit.set_address_mask(mask);
        h = std::make_unique<SharedHost>(r.m, reaching(mask, kWindow));
        task.releasable = releasable;
        task.cpu.a[6] = reaching(mask, kExecBase);
        task.cpu.a[7] = kStack;
        task.cpu.sr = 0x2700;
        fill();
    }

    void fill() {
        for (u32 offset = 260; offset < 320; ++offset) {
            r.put8(kExecBase + offset, guest_pattern(offset));
            if (own_offset(offset)) {
                task.window[offset - kThisTask] = task_pattern(offset);
            }
        }
    }

    // The byte at the offset from ExecBase as the task last saw it, once it
    // is away.
    u32 view(u32 offset) const {
        return own_offset(offset) ? task.window[offset - kThisTask] : r.get8(kExecBase + offset);
    }

    ExitReason run(u32 pc, u64 max_blocks = 1ull << 40) { return h->run(task, pc, max_blocks); }

    Rig r;
    std::unique_ptr<SharedHost> h;
    SharedTask task{0};
    u32 mask;
};

// MOVE of each size to D0 and from D1, through (d16,A6) and through (A0).
struct MoveForm {
    u32 size;
    u16 load_displaced;
    u16 load_indirect;
    u16 store_displaced;
    u16 store_indirect;
};

constexpr MoveForm kMoves[] = {{1, 0x102E, 0x1010, 0x1D41, 0x1081},
                               {2, 0x302E, 0x3010, 0x3D41, 0x3081},
                               {4, 0x202E, 0x2010, 0x2D41, 0x2081}};

void the_window_is_read_at_every_offset_and_size() {
    for (const u32 mask : kAddressMasks) {
        for (const bool releasable : {false, true}) {
            WindowRig w(mask, releasable);
            // What guest memory holds at the offset. A chain without the lock
            // finds what others stored between the task's own bytes after it
            // let the lock go.
            u8 changed = 0;
            bool change = false;
            auto in_memory = [&changed](u32 offset) {
                const bool between = offset >= kThisTask + 4 && offset < kIdNest;
                return static_cast<u8>(guest_pattern(offset) ^ (between ? changed : 0));
            };
            w.task.on_release = [&] {
                if (!change) {
                    return;
                }
                change = false;
                ++changed;
                for (u32 offset = kThisTask + 4; offset < kIdNest; ++offset) {
                    w.r.put8(kExecBase + offset, in_memory(offset));
                }
            };
            for (u32 offset = 272; offset <= 296; ++offset) {
                for (const MoveForm& move : kMoves) {
                    for (const bool displaced : {true, false}) {
                        const u32 at =
                            displaced
                                ? w.r.place({move.load_displaced, static_cast<u16>(offset)})
                                : w.r.place({move.load_indirect});
                        w.task.cpu.a[0] = w.task.cpu.a[6] + offset;
                        w.task.cpu.d[0] = 0xDEADBEEF;
                        change = true;
                        const ExitReason why = w.run(at);
                        if (move.size > 1 && (offset & 1) != 0) {
                            CHECK_EQ(why, ExitReason::AddressError);
                            CHECK_EQ(w.task.cpu.fault_addr, w.task.cpu.a[0]);
                            CHECK_EQ(w.task.cpu.d[0], 0xDEADBEEFu);
                            continue;
                        }
                        CHECK_EQ(why, ExitReason::Halt);
                        u32 value = 0;
                        for (u32 i = 0; i < move.size; ++i) {
                            const u32 byte = offset + i;
                            value = (value << 8) |
                                    (own_offset(byte) ? task_pattern(byte) : in_memory(byte));
                        }
                        CHECK_EQ(w.task.cpu.d[0],
                                 merge(0xDEADBEEF, value, static_cast<int>(8 * move.size)));
                    }
                }
            }
            for (u32 offset = 260; offset < 320; ++offset) {
                CHECK_EQ(w.view(offset), static_cast<u32>(own_offset(offset)
                                                              ? task_pattern(offset)
                                                              : in_memory(offset)));
            }
            // A read is not reported.
            CHECK_EQ(w.task.reports, 0u);
            CHECK_EQ(w.h->wrong.load(), 0u);
        }
    }
}

// What the host finds when it is told of a store.
struct Report {
    u32 pc;
    u32 d2;
    u32 d3;
};

void the_window_is_written_at_every_offset_and_size() {
    constexpr u32 kValue = 0x1A2B3C4D;
    for (const u32 mask : kAddressMasks) {
        for (const bool releasable : {false, true}) {
            WindowRig w(mask, releasable);
            for (u32 offset = 272; offset <= 296; ++offset) {
                for (const MoveForm& move : kMoves) {
                    for (const bool displaced : {true, false}) {
                        // The store ; MOVEQ #1,D2 ; BRA.W on ; MOVEQ #2,D3
                        const u16 d16 = static_cast<u16>(offset);
                        const u32 at =
                            displaced ? w.r.place({move.store_displaced, d16, 0x7401, 0x6000,
                                                   0x0002, 0x7602})
                                      : w.r.place({move.store_indirect, 0x7401, 0x6000, 0x0002,
                                                   0x7602});
                        const u32 after = at + (displaced ? 4 : 2);
                        const bool faults = move.size > 1 && (offset & 1) != 0;
                        bool own = false;
                        for (u32 i = 0; i < move.size; ++i) {
                            own = own || own_offset(offset + i);
                        }
                        // The inline macros' form ends its block.
                        const bool cut = displaced && offset >= 291 && offset <= 295;
                        // The first time translates the blocks, the second
                        // finds them.
                        for (int time = 0; time < 2; ++time) {
                            w.fill();
                            w.task.cpu.a[0] = w.task.cpu.a[6] + offset;
                            w.task.cpu.d[1] = kValue;
                            w.task.cpu.d[2] = 0;
                            w.task.cpu.d[3] = 0;
                            std::vector<Report> seen;
                            w.task.on_report = [&] {
                                seen.push_back({w.r.cpu().pc, w.r.cpu().d[2], w.r.cpu().d[3]});
                                // What is stored is where C++ reads it.
                                for (u32 i = 0; i < move.size; ++i) {
                                    CHECK_EQ(w.r.get8(kExecBase + offset + i),
                                             (kValue >> (8 * (move.size - 1 - i))) & 0xFF);
                                }
                            };
                            const u32 acquires = w.task.acquires;
                            const ExitReason why = w.run(at);
                            CHECK_EQ(why, faults ? ExitReason::AddressError : ExitReason::Halt);
                            CHECK_EQ(w.task.cpu.d[1], kValue);
                            CHECK_EQ(w.task.cpu.a[0], w.task.cpu.a[6] + offset);
                            CHECK_EQ(w.task.cpu.d[2], faults ? 0u : 1u);
                            CHECK_EQ(w.task.cpu.d[3], faults ? 0u : 2u);
                            for (u32 o = 260; o < 320; ++o) {
                                u32 want = own_offset(o) ? task_pattern(o) : guest_pattern(o);
                                if (!faults && o >= offset && o < offset + move.size) {
                                    want = (kValue >> (8 * (offset + move.size - 1 - o))) & 0xFF;
                                }
                                CHECK_EQ(w.view(o), want);
                            }
                            CHECK_EQ(seen.size(), usize{!faults && own ? 1u : 0u});
                            if (!seen.empty()) {
                                // Told before the next block, which is the next
                                // instruction after the macros' form.
                                CHECK_EQ(seen[0].d2, cut ? 0u : 1u);
                                CHECK_EQ(seen[0].d3, 0u);
                                CHECK_EQ(seen[0].pc, cut ? after : after + 6);
                            }
                            // A store to the window ends the chain; one to
                            // the bytes between does not.
                            if (time == 1 && releasable) {
                                CHECK_EQ(w.task.acquires - acquires, !faults && own ? 2u : 1u);
                            }
                        }
                        w.task.on_report = nullptr;
                    }
                }
            }
            CHECK_EQ(w.h->wrong.load(), 0u);
        }
    }
}

// Every way translated code reaches memory, with A0, A1 and A7 in or around
// the window.
const std::vector<std::vector<u16>> kAccessForms = {
    {0x1010}, {0x3010}, {0x2010},                  // MOVE (A0),D0
    {0x1081}, {0x3081}, {0x2081},                  // MOVE D1,(A0)
    {0x12D8}, {0x32D8}, {0x22D8},                  // MOVE (A0)+,(A1)+
    {0x2320}, {0x3290},                            // MOVE.L -(A0),-(A1) ; MOVE.W (A0),(A1)
    {0x2428, 0x0004},                              // MOVE.L 4(A0),D2
    {0x3630, 0x7002},                              // MOVE.W 2(A0,D7.W),D3
    {0x3450}, {0x2650},                            // MOVEA (A0),An
    {0x4C90, 0x000F}, {0x4CD8, 0x000F},            // MOVEM to D0-D3
    {0x4890, 0x003F}, {0x48E0, 0xF820},            // MOVEM from D0-D5 ; D0-D4/A2
    {0x0388, 0x0000}, {0x03C8, 0x0001},            // MOVEP D1,d(A0)
    {0x0508, 0x0000}, {0x0548, 0x0001},            // MOVEP d(A0),D2
    {0xD310}, {0xD350}, {0xD390},                  // ADD D1,(A0)
    {0x9390}, {0xC350}, {0x8390}, {0xB310},        // SUB, AND, OR, EOR to (A0)
    {0xD450},                                      // ADD.W (A0),D2
    {0x0690, 0x0102, 0x0304}, {0x0410, 0x0003},    // ADDI, SUBI
    {0x0050, 0x8001}, {0x0290, 0xF0F0, 0xF0F0},    // ORI, ANDI
    {0x0A10, 0x00FF}, {0x0C50, 0x0001},            // EORI, CMPI
    {0x5610}, {0x5390},                            // ADDQ, SUBQ
    {0xD308}, {0xD388}, {0x9348},                  // ADDX, SUBX -(A0),-(A1)
    {0xC308}, {0x8308}, {0x4810},                  // ABCD, SBCD, NBCD
    {0x4450}, {0x4090}, {0x4610}, {0x4290},        // NEG, NEGX, NOT, CLR
    {0x4A90},                                      // TST.L
    {0xE1D0}, {0xE2D0}, {0xE5D0}, {0xE6D0},        // ASL, LSR, ROXL, ROR (A0)
    {0x0810, 0x0002}, {0x0850, 0x0007},            // BTST, BCHG #
    {0x0390}, {0x03D0}, {0x0350},                  // BCLR, BSET, BCHG D1
    {0x0890, 0x0001}, {0x08D0, 0x0006},            // BCLR, BSET #
    {0x4AD0},                                      // TAS (A0)
    {0x50D0}, {0x51D0},                            // ST, SF
    {0xB388}, {0xB050}, {0xB5D0}, {0xD4D0},        // CMPM, CMP, CMPA, ADDA
    {0xC0D0}, {0xC3D0}, {0x84D0}, {0x87D0},        // MULU, MULS, DIVU, DIVS (A0)
    {0x4990},                                      // CHK (A0),D4
    {0x40D0}, {0x44D0},                            // MOVE SR,(A0) ; MOVE (A0),CCR
    {0x4852},                                      // PEA (A2)
    {0x6102, 0x6002, 0x4E75},                      // BSR.S ; BRA.S ; RTS
    {0x4E52, 0xFFF8, 0x4E5A},                      // LINK A2,#-8 ; UNLK A2
    {0x2448, 0x4E5A},                              // MOVEA.L A0,A2 ; UNLK A2
    {0x4854, 0x3F01, 0x4E77},                      // PEA (A4) ; MOVE.W D1,-(A7) ; RTR
    {0x1010, 0x1081, 0x3290},                      // reads and writes in one block
};

// A run of the same code over the same bytes does the same wherever they
// are: in the window, spliced from the task's own bytes and guest memory, or
// in plain memory. So every register the translated code keeps across an
// access outlives one to the window.
void the_window_behaves_as_memory_does() {
    constexpr u32 kPlain = 0x5000;  // an ExecBase that has no window
    constexpr u32 kLow = 216;
    constexpr u32 kHigh = 344;
    Lcg random;
    for (const u32 mask : kAddressMasks) {
        for (const bool releasable : {false, true}) {
            WindowRig w(mask, releasable);
            u32 reported = 0;
            for (const std::vector<u16>& words : kAccessForms) {
                const u32 at = w.r.place({});
                u32 end = at;
                for (u16 word : words) {
                    w.r.put16(end, word);
                    end += 2;
                }
                w.r.put16(end, kJmpHalt[0]);
                w.r.put16(end + 2, kJmpHalt[1]);
                // The next program goes beyond this one.
                for (int skip = 0; skip < 2; ++skip) {
                    (void)w.r.place({});
                }
                for (u32 offset = 268; offset <= 298; ++offset) {
                    u8 bytes[kHigh - kLow];
                    for (u8& byte : bytes) {
                        byte = static_cast<u8>(random.next());
                    }
                    CpuState start{};
                    for (u32& d : start.d) {
                        d = random.next();
                    }
                    start.d[7] = 2;  // an index that stays even
                    start.a[2] = 0x0000ABCD;
                    start.a[3] = 0x12345678;
                    start.a[4] = at + 6;
                    start.sr = static_cast<u16>(0x2700 | (random.next() & 0x1F));
                    CpuState after[2];
                    u8 left[2][kHigh - kLow];
                    ExitReason why[2];
                    u32 reports = 0;
                    for (u32 side = 0; side < 2; ++side) {
                        const u32 base = side == 0 ? kPlain : kExecBase;
                        for (u32 o = kLow; o < kHigh; ++o) {
                            w.r.put8(base + o, bytes[o - kLow]);
                            if (side == 1 && own_offset(o)) {
                                w.task.window[o - kThisTask] = bytes[o - kLow];
                                w.r.put8(base + o, static_cast<u8>(~bytes[o - kLow]));
                            }
                        }
                        w.task.cpu = start;
                        w.task.cpu.a[0] = reaching(mask, base + offset);
                        w.task.cpu.a[1] = reaching(mask, base + 568 - offset);
                        w.task.cpu.a[7] = reaching(mask, base + offset);
                        const u32 told = w.task.reports;
                        why[side] = w.run(at);
                        reports = w.task.reports - told;
                        if (side == 0) {
                            CHECK_EQ(reports, 0u);
                        }
                        after[side] = w.task.cpu;
                        for (u32 o = kLow; o < kHigh; ++o) {
                            left[side][o - kLow] = static_cast<u8>(
                                side == 1 ? w.view(o) : w.r.get8(base + o));
                        }
                    }
                    CHECK_EQ(why[1], why[0]);
                    for (u32 n = 0; n < 8; ++n) {
                        CHECK_EQ(after[1].d[n], after[0].d[n]);
                        // A0, A1 and A7 point into the bytes, and so does a
                        // copy of A0 a fault left behind.
                        const bool points = n < 2 || n == 7 ||
                                            after[0].a[n] == reaching(mask, kPlain + offset);
                        const u32 moved = points ? kExecBase - kPlain : 0;
                        CHECK_EQ(after[1].a[n], after[0].a[n] + moved);
                    }
                    CHECK_EQ(after[1].sr, after[0].sr);
                    CHECK_EQ(after[1].pc, after[0].pc);
                    if (why[0] == ExitReason::AddressError) {
                        CHECK_EQ(after[1].fault_addr, after[0].fault_addr + (kExecBase - kPlain));
                    }
                    bool own_changed = false;
                    for (u32 o = kLow; o < kHigh; ++o) {
                        CHECK_EQ(left[1][o - kLow], left[0][o - kLow]);
                        own_changed = own_changed ||
                                      (own_offset(o) && left[1][o - kLow] != bytes[o - kLow]);
                    }
                    CHECK(!own_changed || reports > 0);
                    reported += reports;
                }
            }
            CHECK(reported > 100);
            CHECK_EQ(w.h->wrong.load(), 0u);
        }
    }
}

void an_inline_forbid_or_disable_takes_effect_at_once() {
    for (const u32 mask : kAddressMasks) {
        for (const bool releasable : {false, true}) {
            WindowRig w(mask, releasable);
            w.task.window[kTdNest - kThisTask] = 0xFF;
            w.task.window[kIdNest - kThisTask] = 0xFF;
            // ADDQ.B #1,TDNestCnt(A6) ; MOVEQ #1,D0 ; ADDQ.B #1,IDNestCnt(A6)
            // ; MOVEQ #2,D0 ; SUBQ.B #1,IDNestCnt(A6) ; BGE.S past ;
            // MOVEQ #3,D0 ; past: SUBQ.B #1,TDNestCnt(A6) ; MOVEQ #4,D0
            w.r.program(kCode, {0x522E, kTdNest, 0x7001, 0x522E, kIdNest, 0x7002, 0x532E, kIdNest,
                                0x6C02, 0x7003, 0x532E, kTdNest, 0x7004});
            struct Seen {
                u32 d0, pc, td, id;
            };
            for (int time = 0; time < 2; ++time) {
                w.task.cpu.d[0] = 0;
                std::vector<Seen> seen;
                w.task.on_report = [&] {
                    seen.push_back({w.r.cpu().d[0], w.r.cpu().pc, w.r.get8(kExecBase + kTdNest),
                                    w.r.get8(kExecBase + kIdNest)});
                };
                CHECK_EQ(w.run(kCode), ExitReason::Halt);
                CHECK_EQ(w.task.cpu.d[0], 4u);
                CHECK_EQ(seen.size(), usize{4});
                const Seen want[4] = {{0, kCode + 4, 0, 0xFF},
                                      {1, kCode + 10, 0, 0},
                                      {2, kCode + 16, 0, 0xFF},
                                      {3, kCode + 24, 0xFF, 0xFF}};
                for (u32 i = 0; i < 4; ++i) {
                    CHECK_EQ(seen[i].d0, want[i].d0);
                    CHECK_EQ(seen[i].pc, want[i].pc);
                    CHECK_EQ(seen[i].td, want[i].td);
                    CHECK_EQ(seen[i].id, want[i].id);
                }
                CHECK_EQ(w.task.window[kTdNest - kThisTask], 0xFFu);
                CHECK_EQ(w.task.window[kIdNest - kThisTask], 0xFFu);
            }
            // The same through a register that does not hold ExecBase ends
            // the block and is no news.
            w.r.program(0x1100, {0x5228, kTdNest, 0x7001});
            w.task.cpu.a[0] = 0x6000;
            const u32 told = w.task.reports;
            w.task.on_report = nullptr;
            CHECK_EQ(w.run(0x1100, 1), ExitReason::Budget);
            CHECK_EQ(w.task.cpu.pc, 0x1104u);
            CHECK_EQ(w.task.reports, told);
            CHECK_EQ(w.h->wrong.load(), 0u);
        }
    }
}

// An instruction with a (d16,An) operand: its words before the displacement.
struct Displaced {
    std::vector<u16> words;
    bool stores;
    u32 size;
};

const std::vector<Displaced> kDisplacedForms = {
    {{0x1D41}, true, 1},          {{0x3D41}, true, 2},  // MOVE D1,d(A6)
    {{0x2D41}, true, 4},          {{0x522E}, true, 1},  // MOVE.L ; ADDQ.B
    {{0x532E}, true, 1},          {{0x526E}, true, 2},  // SUBQ.B ; ADDQ.W
    {{0x422E}, true, 1},          {{0x50EE}, true, 1},  // CLR.B ; ST
    {{0x4AEE}, true, 1},          {{0x442E}, true, 1},  // TAS ; NEG.B
    {{0x462E}, true, 1},          {{0x482E}, true, 1},  // NOT.B ; NBCD
    {{0x40EE}, true, 2},          {{0xE1EE}, true, 2},  // MOVE SR ; ASL
    {{0xD32E}, true, 1},          {{0x03AE}, true, 1},  // ADD.B ; BCLR D1
    {{0x002E, 0x0001}, true, 1},  {{0x08EE, 0x0000}, true, 1},  // ORI.B ; BSET #
    {{0x48AE, 0x0001}, true, 2},  {{0x018E}, true, 1},  // MOVEM.W D0 ; MOVEP.W D0
    {{0x4A2E}, false, 1},         {{0x0C2E, 0x0001}, false, 1},  // TST.B ; CMPI.B
    {{0x082E, 0x0000}, false, 1}, {{0x032E}, false, 1},          // BTST #, D1
    {{0x102E}, false, 1},         {{0xB02E}, false, 1},          // MOVE.B ; CMP.B to D0
    {{0x45EE}, false, 1},         {{0x486E}, false, 1},          // LEA ; PEA
    {{0x44EE}, false, 2},                                        // MOVE to CCR
};

enum class Translating { Alone, SharedWithoutWindow, SharedWithWindow };

void a_store_that_may_reach_a_nest_count_ends_its_block() {
    for (const Translating how :
         {Translating::Alone, Translating::SharedWithoutWindow, Translating::SharedWithWindow}) {
        Rig r;
        std::unique_ptr<SharedHost> h;
        if (how != Translating::Alone) {
            h = std::make_unique<SharedHost>(
                r.m, how == Translating::SharedWithWindow ? kWindow : 0);
        }
        SharedTask task(0);
        for (const Displaced& form : kDisplacedForms) {
            for (const i32 displacement : {-293, -3, 3, 286, 288, 289, 290, 291, 292, 293, 294,
                                           295, 296, 297, 300, 0x7FFF}) {
                u32 at = r.place({});
                const u32 begin = at;
                for (u16 word : form.words) {
                    r.put16(at, word);
                    at += 2;
                }
                r.put16(at, static_cast<u16>(displacement));
                at += 2;
                r.put16(at, kJmpHalt[0]);
                r.put16(at + 2, kJmpHalt[1]);
                (void)r.place({});
                CpuState cpu{};
                cpu.sr = 0x2700;
                // An address that is even for the larger sizes.
                cpu.a[6] = 0x10000 + (static_cast<u32>(displacement) & 1);
                cpu.a[7] = kStack;
                ExitReason why;
                if (h != nullptr) {
                    task.cpu = cpu;
                    why = h->run(task, begin, 1);
                    cpu = task.cpu;
                } else {
                    r.cpu() = cpu;
                    why = r.go(begin, 1);
                    cpu = r.cpu();
                }
                const bool ends = how == Translating::SharedWithWindow && form.stores &&
                                  displacement >= 291 && displacement <= 295;
                CHECK_EQ(why, ExitReason::Budget);
                CHECK_EQ(cpu.pc, ends ? at : kHaltStub);
            }
        }
        CHECK_EQ(task.reports, 0u);
    }
}

void a_store_to_the_window_is_reported_whatever_ends_the_chain() {
    WindowRig w(0xFFFFFFFF, true);
    w.task.cpu.a[0] = kWindow;
    w.task.cpu.d[1] = 0x55;
    u32 at_native = 0;
    struct Watch {
        WindowRig* rig;
        u32* seen;
    } watch{&w, &at_native};
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) {
            Watch& watching = *static_cast<Watch*>(ctx);
            *watching.seen = watching.rig->task.reports;
        },
        &watch, "watch");
    // MOVE.B D1,(A0) ; the native: told before it.
    w.r.program(kCode, {0x1081, static_cast<u16>(0xA000 | id)});
    CHECK_EQ(w.run(kCode), ExitReason::Halt);
    CHECK_EQ(w.task.reports, 1u);
    CHECK_EQ(at_native, 1u);
    CHECK_EQ(w.view(kThisTask), 0x55u);

    // A fault later in the block: the store stands.
    w.fill();
    w.task.cpu.a[2] = 0x4001;
    w.r.program(0x1100, {0x1081, 0x3012});  // MOVE.W (A2),D0
    CHECK_EQ(w.run(0x1100), ExitReason::AddressError);
    CHECK_EQ(w.task.reports, 2u);
    CHECK_EQ(w.view(kThisTask), 0x55u);

    // A task stopped from outside has stored all the same.
    w.fill();
    w.r.program(0x1200, {0x522E, kTdNest, 0x7001});
    w.task.cpu.d[0] = 0;
    w.task.on_release = [&] { w.task.run.stop = true; };
    CHECK_EQ(w.run(0x1200), ExitReason::Stopped);
    CHECK_EQ(w.task.reports, 3u);
    CHECK_EQ(w.view(kTdNest), static_cast<u32>(task_pattern(kTdNest) + 1));
    CHECK_EQ(w.task.cpu.d[0], 0u);

    // One removed meanwhile does nothing more: the host is not told, and what
    // it put back stands.
    w.fill();
    w.task.on_release = [&] { w.task.removed = true; };
    CHECK_EQ(w.run(0x1200), ExitReason::Stopped);
    CHECK_EQ(w.task.reports, 3u);
    CHECK_EQ(w.view(kTdNest), static_cast<u32>(task_pattern(kTdNest)));
    w.task.removed = false;

    // Only the bytes stored to are the translated code's: what the host
    // changes in the others while the task is away stands.
    w.fill();
    const u32 first = w.task.releases;
    w.task.on_release = [&] {
        if (w.task.releases == first + 1) {
            w.task.window[kIdNest - kThisTask] = 0x77;
            w.task.window[0] = 0x66;
        }
    };
    CHECK_EQ(w.run(0x1200), ExitReason::Halt);
    CHECK_EQ(w.view(kTdNest), static_cast<u32>(task_pattern(kTdNest) + 1));
    CHECK_EQ(w.view(kIdNest), 0x77u);
    CHECK_EQ(w.view(kThisTask), 0x66u);
    CHECK_EQ(w.h->wrong.load(), 0u);
}

// A run inside a native keeps the lock: its code stores where C++ reads, and
// the host is told within the native's call.
void a_run_inside_a_native_reaches_the_shared_bytes() {
    WindowRig w(0xFFFFFFFF, true);
    w.r.code(0x2000, {0x522E, kTdNest, 0x4E75});  // ADDQ.B #1,TDNestCnt(A6) ; RTS
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine& m) {
            WindowRig& rig = *static_cast<WindowRig*>(ctx);
            const u32 before = rig.task.reports;
            const u32 nest = rig.r.get8(kExecBase + kTdNest);
            CHECK_EQ(nest, static_cast<u32>(task_pattern(kTdNest)));
            CHECK_EQ(m.jit->call_guest(0x2000, 100), ExitReason::Returned);
            CHECK_EQ(rig.task.reports, before + 1);
            CHECK_EQ(rig.r.get8(kExecBase + kTdNest), nest + 1);
        },
        &w, "inwards");
    // The native ; MOVE.B TDNestCnt(A6),D4
    w.r.program(kCode, {static_cast<u16>(0xA000 | id), 0x182E, kTdNest});
    CHECK_EQ(w.run(kCode), ExitReason::Halt);
    CHECK_EQ(w.task.cpu.d[4] & 0xFF, static_cast<u32>(task_pattern(kTdNest) + 1));
    CHECK_EQ(w.view(kTdNest), static_cast<u32>(task_pattern(kTdNest) + 1));
    CHECK_EQ(w.h->wrong.load(), 0u);
}

// Two processors in translated code at once, each reading its own ThisTask and
// nest counts while a third holds the lock with its own in the shared bytes.
// With nesting each also counts its TDNestCnt up and down.
void each_processor_sees_its_own_window(bool nesting) {
    Rig r;
    SharedHost h(r.m, kWindow);
    constexpr u32 kPasses = 3000;
    // MOVE.W #1,(A0) ; wait: TST.W (A1) ; BEQ.S wait ; loop:
    // MOVE.L ThisTask(A6),D2 ; CMP.L D1,D2 ; BEQ.S +2 ; ADDQ.L #1,D3 ;
    // CMP.W IDNestCnt(A6),D4 ; BEQ.S +2 ; ADDQ.L #1,D3
    std::vector<u16> words = {0x30BC, 0x0001, 0x4A51, 0x67FC, 0x242E, kThisTask, 0xB481, 0x6702,
                              0x5283, 0xB86E, kIdNest, 0x6702, 0x5283};
    if (nesting) {
        // ADDQ.B #1,TDNestCnt(A6) ; CMP.B TDNestCnt(A6),D5 ; BEQ.S +2 ;
        // ADDQ.L #1,D3 ; SUBQ.B #1,TDNestCnt(A6)
        words.insert(words.end(), {0x522E, kTdNest, 0xBA2E, kTdNest, 0x6702, 0x5283, 0x532E,
                                   kTdNest});
    }
    // DBF D0,loop
    const u32 dbf = kCode + 2 * static_cast<u32>(words.size());
    words.push_back(0x51C8);
    words.push_back(static_cast<u16>(kCode + 8 - (dbf + 2)));
    u32 at = kCode;
    for (u16 word : words) {
        r.put16(at, word);
        at += 2;
    }
    r.program(at, {});

    SharedTask first(1);
    SharedTask second(2);
    SharedTask third(3);
    SharedTask* const tasks[] = {&first, &second, &third};
    for (u32 i = 0; i < 3; ++i) {
        for (u32 own : kOwnBytes) {
            tasks[i]->window[own] = static_cast<u8>(0x11 * (i + 1) + own);
        }
    }
    for (u32 i = 0; i < 2; ++i) {
        SharedTask& task = *tasks[i];
        const u8* own = task.window;
        task.cpu.a[0] = 0x4000 + 4 * i;
        task.cpu.a[1] = 0x4000 + 4 * (1 - i);
        task.cpu.a[6] = kExecBase;
        task.cpu.a[7] = 0x9000 + 0x100 * i;
        task.cpu.d[0] = kPasses - 1;
        task.cpu.d[1] = static_cast<u32>(own[0]) << 24 | static_cast<u32>(own[1]) << 16 |
                        static_cast<u32>(own[2]) << 8 | own[3];
        task.cpu.d[4] = static_cast<u32>(own[18]) << 8 | own[19];
        task.cpu.d[5] = static_cast<u32>(own[19] + 1);
    }
    std::atomic<u32> done{0};
    ExitReason why[2] = {ExitReason::None, ExitReason::None};
    std::thread one([&] {
        why[0] = h.run(first, kCode);
        ++done;
    });
    std::thread two([&] {
        why[1] = h.run(second, kCode);
        ++done;
    });
    wait_until([&] {
        h.enter(third);
        h.leave(third);
        std::this_thread::yield();
        return done == 2;
    });
    one.join();
    two.join();
    for (u32 i = 0; i < 2; ++i) {
        CHECK_EQ(why[i], ExitReason::Halt);
        CHECK_EQ(tasks[i]->cpu.d[3], 0u);
        CHECK_EQ(tasks[i]->reports, nesting ? 2 * kPasses : 0u);
        for (u32 own : kOwnBytes) {
            CHECK_EQ(tasks[i]->window[own], static_cast<u8>(0x11 * (i + 1) + own));
        }
    }
    for (u32 own : kOwnBytes) {
        CHECK_EQ(third.window[own], static_cast<u8>(0x33 + own));
    }
    CHECK_EQ(h.wrong.load(), 0u);
}

void a_window_must_be_reachable_and_reported() {
    Rig r;
    SharedHost h(r.m);
    const Jit::CoreHost plain = h.host();

    auto with = [&](u32 window) {
        Jit::CoreHost host = plain;
        host.window = window;
        return g_jit.set_core_host(host);
    };
    {
        Rig fresh;
        Jit::CoreHost silent = plain;
        silent.window = kWindow;
        silent.window_written = nullptr;
        CHECK(!g_jit.set_core_host(silent));
        {
            // More processors than there is memory for.
            Jit::CoreHost many = plain;
            many.cores = 100000;
            const FailingMemory none(0);
            CHECK(!g_jit.set_core_host(many));
        }
        CHECK(!with(2));
        CHECK(!with(kTestGuestBytes - 19));
        CHECK(!with(kTestGuestBytes));
        CHECK(!with(0xFFFFFFF0));
        // Still the translator of one processor, with no window: the block
        // goes on past a store near a nest count.
        fresh.program(kCode, {0x522E, kTdNest, 0x7001});  // ADDQ.B #1 ; MOVEQ
        fresh.cpu().a[6] = kExecBase;
        CHECK_EQ(fresh.go(kCode, 1), ExitReason::Budget);
        CHECK_EQ(fresh.cpu().pc, kHaltStub);
        g_jit.pause_world();
        CHECK(!g_jit.in_translated_code(0));
        CHECK(with(kTestGuestBytes - 20));
    }
    {
        // Under a mask the window is where the mask puts it.
        Rig fresh;
        g_jit.set_address_mask(0x00FFFFFF);
        CHECK(with(0xAB000000 | kWindow));
    }
    {
        // A region with no room for the window's routines.
        Rig measure;
        const usize needed = g_jit.code_used() + 1024;
        Rig small(needed);
        CHECK(!with(kWindow));
        small.program(kCode, {0x7001});
        CHECK_EQ(small.go(), ExitReason::Halt);
        CHECK_EQ(small.cpu().d[0], 1u);
        // A mask still goes into it.
        g_jit.set_address_mask(0x00FFFFFF);
        small.put32(0x4000, 0x12345678);
        small.cpu().a[0] = 0xAB004000;
        small.program(0x1100, {0x2010});  // MOVE.L (A0),D0
        CHECK_EQ(small.go(0x1100), ExitReason::Halt);
        CHECK_EQ(small.cpu().d[0], 0x12345678u);
    }
}

// A host without a window, and init, give back a translator that looks at no
// address.
void the_window_goes_with_its_host() {
    WindowRig w(0xFFFFFFFF, false);
    // ADDQ.B #1,TDNestCnt(A6) ; MOVEQ #1,D0
    w.r.program(kCode, {0x522E, kTdNest, 0x7001});
    CHECK_EQ(w.run(kCode, 1), ExitReason::Budget);
    CHECK_EQ(w.task.cpu.pc, kCode + 4);
    CHECK_EQ(w.task.reports, 1u);

    SharedHost without(w.r.m);
    SharedTask task(0);
    task.cpu.a[6] = kExecBase;
    task.cpu.a[7] = kStack;
    CHECK_EQ(without.run(task, kCode, 1), ExitReason::Budget);
    CHECK_EQ(task.cpu.pc, kHaltStub);
    CHECK_EQ(task.reports, 0u);

    Rig fresh;
    fresh.program(kCode, {0x522E, kTdNest, 0x7001});
    fresh.cpu().a[6] = kExecBase;
    CHECK_EQ(fresh.go(kCode, 1), ExitReason::Budget);
    CHECK_EQ(fresh.cpu().pc, kHaltStub);
    CHECK_EQ(fresh.get8(kExecBase + kTdNest), 1u);
}

Jit::CodeMarks g_code_marks;
Jit::CodeMarks g_movec_marks;

// A store to code the translator has run drops the blocks that came from it,
// so a jump to the address runs what was stored there.
void a_store_to_code_drops_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = r.place({0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    const u32 patch = r.place({
        0x33FC, 0x7002, static_cast<u16>(at >> 16), static_cast<u16>(at),  // MOVE.W #$7002,at
        0x4EF9, static_cast<u16>(at >> 16), static_cast<u16>(at),          // JMP at
    });
    CHECK_EQ(r.go(patch), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

// A cache clear over unchanged code keeps every block and translates nothing
// again, on either model.
void a_cache_clear_over_unchanged_code_keeps_every_block() {
    for (const CpuModel model : {CpuModel::M68000, CpuModel::M68020}) {
        Rig r;
        g_jit.set_cpu_model(model);
        CHECK(g_jit.set_code_watch(&g_code_marks));
        const u32 first = kCode;
        const u32 second = kCode + 0x100;
        // MOVEQ #1,D0 ; BRA.W second ; second: MOVEQ #2,D1 ; JMP kHaltStub
        r.code(first, {0x7001, 0x6000, static_cast<u16>(second - (first + 4))});
        r.program(second, {0x7202});
        CHECK_EQ(r.go(first), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 1u);
        CHECK_EQ(r.cpu().d[1], 2u);
        const usize used = g_jit.code_used();
        const u64 flushes = g_jit.flush_count();
        const u64 dropped = g_jit.dropped_block_count();
        const u64 clears = g_jit.cache_clear_count();
        g_jit.cache_cleared();
        CHECK_EQ(g_jit.cache_clear_count(), clears + 1);
        r.cpu().d[0] = 0;
        r.cpu().d[1] = 0;
        CHECK_EQ(r.go(first), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 1u);
        CHECK_EQ(r.cpu().d[1], 2u);
        CHECK_EQ(g_jit.code_used(), used);
        CHECK_EQ(g_jit.flush_count(), flushes);
        CHECK_EQ(g_jit.dropped_block_count(), dropped);
        g_jit.set_cpu_model(CpuModel::M68000);
    }
}

// A cache clear drops only the block whose source bytes changed; its next
// run translates that block alone.
void a_cache_clear_over_changed_code_drops_only_that_block() {
    for (const CpuModel model : {CpuModel::M68000, CpuModel::M68020}) {
        Rig r;
        g_jit.set_cpu_model(model);
        CHECK(g_jit.set_code_watch(&g_code_marks));
        const u32 a = 0x20000;
        const u32 b = 0x20100;
        const u32 same = 0x20200;
        const u16 jump = static_cast<u16>(b - (a + 4));
        // A: MOVEQ #1,D0 ; BRA.W b ; B: MOVEQ #5,D1 ; JMP kHaltStub
        r.code(a, {0x7001, 0x6000, jump});
        r.program(b, {0x7205});
        CHECK_EQ(r.go(a), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 1u);
        CHECK_EQ(r.cpu().d[1], 5u);
        // A block of the bytes A is patched to, to measure one block's room.
        r.code(same, {0x7002, 0x6000, jump});
        const usize before_same = g_jit.code_used();
        CHECK_EQ(r.go(same, 1), ExitReason::Budget);
        const usize one_block = g_jit.code_used() - before_same;
        r.put16(a, 0x7002);
        const usize used = g_jit.code_used();
        const u64 flushes = g_jit.flush_count();
        const u64 dropped = g_jit.dropped_block_count();
        g_jit.cache_cleared();
        CHECK_EQ(r.go(a), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 2u);
        CHECK_EQ(r.cpu().d[1], 5u);
        CHECK_EQ(g_jit.flush_count(), flushes);
        CHECK_EQ(g_jit.dropped_block_count(), dropped + 1);
        CHECK_EQ(g_jit.code_used() - used, one_block);
        g_jit.set_cpu_model(CpuModel::M68000);
    }
}

// On a 68020 a MOVEC that asks for a cache clear drops the changed block
// without flushing the translations.
void a_cache_clear_over_a_changed_block_flushes_nothing_by_movec_on_a_68020() {
    Rig r;
    constexpr u32 kClear = 0x2000;
    // A: MOVEQ #1,D0 ; JMP kHaltStub
    r.program(kCode, {0x7001});
    // B: MOVEQ #8,D0 ; MOVEC D0,CACR ; JMP kCode
    r.code(kClear, {0x7008, 0x4E7B, 0x0002, 0x4EF8, static_cast<u16>(kCode)});
    Processor p020(r.m.mem);
    p020.jit->set_cpu_model(CpuModel::M68020);
    CHECK(p020.jit->set_code_watch(&g_movec_marks));
    p020.m.cpu.sr = 0x2700;
    p020.m.cpu.pc = kCode;
    p020.m.cpu.exit = ExitReason::None;
    CHECK_EQ(p020.jit->run(100000), ExitReason::Halt);
    CHECK_EQ(p020.m.cpu.d[0], 1u);
    r.put16(kCode, 0x7002);
    const u64 flushes = p020.jit->flush_count();
    const u64 dropped = p020.jit->dropped_block_count();
    const u64 clears = p020.jit->cache_clear_count();
    p020.m.cpu.pc = kClear;
    p020.m.cpu.exit = ExitReason::None;
    CHECK_EQ(p020.jit->run(100000), ExitReason::Halt);
    CHECK_EQ(p020.m.cpu.d[0], 2u);
    CHECK_EQ(p020.jit->flush_count(), flushes);
    CHECK_EQ(p020.jit->dropped_block_count(), dropped + 1);
    CHECK_EQ(p020.jit->cache_clear_count(), clears + 1);
}

// With the code watch on, a cache clear over unchanged code leaves another
// processor in translated code alone and drops nothing. Over changed code it
// makes the other processor leave translated code before the changed block
// is marked dead; one block is dropped, nothing is flushed, and the other
// processor runs the new code when it continues after the mark.
void a_cache_clear_with_several_processors() {
    {
        Rig r;
        CHECK(g_jit.set_code_watch(&g_code_marks));
        SharedHost h(r.m);
        r.program(0x20000, {0x7201});  // MOVEQ #1,D1
        SharedTask main_task(0);
        main_task.releasable = false;
        main_task.cpu.a[7] = kStack;
        CHECK_EQ(h.run(main_task, 0x20000), ExitReason::Halt);
        r.program(kCode, {0x7606});  // MOVEQ #6,D3 ; JMP kHaltStub
        std::atomic<bool> release{false};
        std::atomic<bool> stalled{false};
        u32 relaxes = 0;
        h.on_relax = [&] {
            ++relaxes;
            release = true;
        };
        HookCalls preempted;
        g_jit.set_preempt_hook(count_hook, &preempted);
        Runner one(h, 1, kCode, 0x4000, [&] {
            stalled = true;
            wait_until([&] { return release.load(); });
        });
        wait_until([&] { return stalled.load(); });
        const u32 chain_calls = preempted.of_core[1].load();
        const u64 flushes = g_jit.flush_count();
        const u64 dropped = g_jit.dropped_block_count();
        h.enter(main_task);
        g_jit.cache_cleared();
        r.m.cpu.pc = 0x20000;
        r.m.cpu.exit = ExitReason::None;
        CHECK_EQ(g_jit.run(1000), ExitReason::Halt);
        CHECK_EQ(g_jit.flush_count(), flushes);
        CHECK_EQ(g_jit.dropped_block_count(), dropped);
        CHECK_EQ(relaxes, 0u);
        CHECK(g_jit.in_translated_code(1));
        release = true;
        h.leave(main_task);
        wait_until([&] { return one.done.load(); });
        one.thread.join();
        CHECK_EQ(one.why, ExitReason::Halt);
        CHECK_EQ(one.task.cpu.d[3], 6u);
        // The clear posted no leave event, so the other processor's chain
        // was not split.
        CHECK_EQ(preempted.of_core[1].load(), chain_calls);
        CHECK_EQ(h.wrong.load(), 0u);
        g_jit.set_preempt_hook(nullptr, nullptr);
    }
    {
        Rig r;
        CHECK(g_jit.set_code_watch(&g_code_marks));
        SharedHost h(r.m);
        r.program(0x20000, {0x7201});  // MOVEQ #1,D1
        SharedTask main_task(0);
        main_task.releasable = false;
        main_task.cpu.a[7] = kStack;
        CHECK_EQ(h.run(main_task, 0x20000), ExitReason::Halt);
        r.code(kCode, {kCountForEver[0], kCountForEver[1]});
        std::atomic<bool> release{false};
        std::atomic<bool> stalled{false};
        u32 relaxes = 0;
        h.on_relax = [&] {
            ++relaxes;
            release = true;
        };
        Runner one(h, 1, kCode, 0x4000, [&] {
            stalled = true;
            wait_until([&] { return release.load(); });
        });
        wait_until([&] { return stalled.load(); });
        const u64 flushes = g_jit.flush_count();
        const u64 dropped = g_jit.dropped_block_count();
        h.enter(main_task);
        r.put16(kCode, 0x7002);
        r.put16(kCode + 2, kJmpHalt[0]);
        r.put16(kCode + 4, kJmpHalt[1]);
        g_jit.cache_cleared();
        r.m.cpu.pc = 0x20000;
        r.m.cpu.exit = ExitReason::None;
        CHECK_EQ(g_jit.run(1000), ExitReason::Halt);
        // The pause waited for the other processor to leave translated code;
        // the changed block alone was dropped and nothing was flushed.
        CHECK(relaxes > 0u);
        CHECK(!g_jit.in_translated_code(1));
        CHECK_EQ(g_jit.flush_count(), flushes);
        CHECK_EQ(g_jit.dropped_block_count(), dropped + 1);
        h.leave(main_task);
        wait_until([&] { return one.done.load(); });
        one.thread.join();
        CHECK_EQ(one.why, ExitReason::Halt);
        // The other processor ran the new code after the mark.
        CHECK_EQ(one.task.cpu.d[0], 2u);
        CHECK_EQ(h.wrong.load(), 0u);
    }
}

// A word of the page that holds code, but not of the code, keeps the blocks.
void a_store_beside_code_keeps_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    for (u32 i = 0; i < 20; ++i) {
        r.put16(at + 2 * i, 0x5281);  // ADDQ.L #1,D1
    }
    r.program(at + 40, {});
    CHECK_EQ(r.go(at), ExitReason::Halt);
    const usize before = g_jit.code_used();
    const u32 data = at + 0x200;
    r.program(at + 0x300, {0x33FC, 0x1234, static_cast<u16>(data >> 16),
                           static_cast<u16>(data)});  // MOVE.W #$1234,data
    CHECK_EQ(r.go(at + 0x300), ExitReason::Halt);
    CHECK(g_jit.code_used() > before);
}

// A store into one block's code drops that block and keeps the others.
void a_store_to_code_keeps_the_other_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 patched = 0x20000;
    const u32 other = 0x20100;
    r.program(patched, {0x7001});  // MOVEQ #1,D0
    r.program(other, {0x7201});    // MOVEQ #1,D1
    CHECK_EQ(r.go(patched), ExitReason::Halt);
    CHECK_EQ(r.go(other), ExitReason::Halt);
    r.program(0x20200, {0x33FC, 0x7002, static_cast<u16>(patched >> 16),
                        static_cast<u16>(patched)});  // MOVE.W #$7002,patched
    CHECK_EQ(r.go(0x20200), ExitReason::Halt);
    const usize before = g_jit.code_used();
    CHECK_EQ(r.go(other), ExitReason::Halt);
    CHECK_EQ(g_jit.code_used(), before);
    CHECK_EQ(r.go(patched), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
    CHECK(g_jit.code_used() > before);
}

// A block patched over and over runs each new instruction.
void a_block_patched_repeatedly_runs_each_patch() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 target = 0x20000;
    r.program(target, {0x7000});
    for (u16 value = 1; value <= 20; ++value) {
        const u32 patch = 0x21000 + value * 32u;
        r.program(patch, {0x33FC, static_cast<u16>(0x7000 | value),
                          static_cast<u16>(target >> 16), static_cast<u16>(target),
                          0x4EF9, static_cast<u16>(target >> 16), static_cast<u16>(target)});
        CHECK_EQ(r.go(patch), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], static_cast<u32>(value));
    }
}

// An access whose last byte is in code drops the block, even when its first
// byte is in the page before.
void a_store_reaching_code_with_its_last_byte_drops_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    for (u32 i = 0; i < 20; ++i) {
        r.put16(at + 2 * i, 0x5281);  // ADDQ.L #1,D1
    }
    r.program(at + 40, {});
    CHECK_EQ(r.go(at), ExitReason::Halt);
    const u32 address = at - 2;
    r.program(at + 0x300, {0x23FC, 0x1122, 0x7002, static_cast<u16>(address >> 16),
                           static_cast<u16>(address)});  // MOVE.L #$11227002,address
    CHECK_EQ(r.go(at + 0x300), ExitReason::Halt);
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);  // MOVEQ #2,D0 stands where the first ADDQ did
}

// A store over a later instruction of its own block, past the next opcode,
// takes effect. The next opcode is prefetched on a 68000, so the store must
// not be to that word.
void a_store_ahead_in_its_block_takes_effect() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    const u32 target = at + 10;
    r.program(at, {0x33FC, 0x7002, static_cast<u16>(target >> 16),
                   static_cast<u16>(target),  // MOVE.W #$7002,target
                   0x4E71,                    // NOP at the next opcode
                   0x7001});                  // MOVEQ #1,D0, overwritten
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

// A store to the instruction after the next opcode changes that instruction.
void a_store_after_the_next_opcode_runs_the_new_word() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    // MOVE.W D0,(A0) ; MOVEQ #1,D1 ; MOVEQ #1,D2
    r.program(at, {0x3080, 0x7201, 0x7401});
    r.cpu().a[0] = at + 4;
    r.cpu().d[0] = 0x7402;  // MOVEQ #2,D2
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[2], 2u);
}

// A 68000 has prefetched the next opcode word, so a store to it runs the old
// opcode; a later run translates the word memory holds by then.
void a_store_to_the_next_opcode_runs_the_old_word() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    // MOVE.W D0,(A0) ; MOVEQ #1,D1
    r.program(at, {0x3080, 0x7201});
    r.cpu().a[0] = at + 2;
    r.cpu().d[0] = 0x7202;  // MOVEQ #2,D1
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.get16(at + 2), 0x7202u);
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 2u);
}

// A store to the next opcode of a longer instruction leaves the old
// instruction to run whole.
void a_store_to_the_next_opcode_keeps_a_longer_old_instruction() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    // MOVE.W D0,(A0) ; MOVE.W #$1234,D1
    r.program(at, {0x3080, 0x323C, 0x1234});
    r.cpu().a[0] = at + 2;
    r.cpu().d[0] = 0x7202;  // MOVEQ #2,D1
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x1234u);
}

// A byte store to the low byte of the next opcode word also runs the old
// opcode.
void a_byte_store_to_the_next_opcode_runs_the_old_word() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = 0x20000;
    // MOVE.B D0,(A0) ; MOVEQ #1,D1
    r.program(at, {0x1080, 0x7201});
    r.cpu().a[0] = at + 3;
    r.cpu().d[0] = 0x7202;  // MOVEQ #2,D1
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.get16(at + 2), 0x7202u);
}

// Code the host wrote over runs anew once the translator is told of it.
void a_reported_host_write_drops_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const u32 at = r.place({0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(at), ExitReason::Halt);
    r.put16(at, 0x7002);
    g_jit.memory_written(at + 0x400, 2);
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    g_jit.memory_written(at, 2);
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

// A store over one word of a block leaves none of its other words watched,
// except those another block still holds.
void a_dropped_block_leaves_its_other_words_unwatched() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    const auto watched = [](u32 at) {
        const u32 page = at / Jit::CodeMarks::kPageBytes;
        const u32 bit = (at % Jit::CodeMarks::kPageBytes) / 2;
        return (g_code_marks.words[g_code_marks.page_slot[page]][bit >> 3] &
                (1u << (bit & 7))) != 0;
    };
    // MOVEQ #1,D0; MOVEQ #2,D1; MOVEQ #3,D2
    const u32 whole = r.place({0x7001, 0x7202, 0x7403});
    CHECK_EQ(r.go(whole), ExitReason::Halt);
    CHECK(watched(whole + 4));
    const auto patch = [&r](u32 at) {
        const u32 store = r.place(
            {0x33FC, 0x7009, static_cast<u16>(at >> 16), static_cast<u16>(at)});  // MOVE.W
        CHECK_EQ(r.go(store), ExitReason::Halt);
    };
    patch(whole);
    CHECK(!watched(whole + 2));
    CHECK(!watched(whole + 4));

    const u32 both = r.place({0x7001, 0x7202, 0x7403});
    CHECK_EQ(r.go(both), ExitReason::Halt);
    CHECK_EQ(r.go(both + 4), ExitReason::Halt);
    patch(both);
    CHECK(!watched(both + 2));
    CHECK(watched(both + 4));
}

// Stores a word of guest memory from another thread and reports it, as the
// chips do from another processor's interrupt: once for each round, after a
// spin of a delay the round gives, so that over many rounds the stores land
// all over what the translator does meanwhile.
class RacingWriter {
public:
    explicit RacingWriter(Rig& rig) : rig_(rig), thread_([this] { loop(); }) {}

    RacingWriter(const RacingWriter&) = delete;
    RacingWriter& operator=(const RacingWriter&) = delete;

    ~RacingWriter() {
        quit_.store(true, std::memory_order_release);
        thread_.join();
    }

    void start(u32 at, u16 value, u32 delay) {
        at_ = at;
        value_ = value;
        delay_ = delay;
        round_.fetch_add(1, std::memory_order_release);
    }

    // Until the round's store is reported.
    void wait() const {
        while (done_.load(std::memory_order_acquire) != round_.load(std::memory_order_relaxed)) {
        }
    }

    // Turns of the delay's spin in about the time f takes.
    static u32 turns_for(const std::function<void()>& f) {
        const auto t0 = std::chrono::steady_clock::now();
        f();
        const auto t1 = std::chrono::steady_clock::now();
        constexpr u32 kTurns = 1000000;
        spin(kTurns);
        const auto t2 = std::chrono::steady_clock::now();
        const double per_turn = std::chrono::duration<double>(t2 - t1).count() / kTurns;
        const double took = std::chrono::duration<double>(t1 - t0).count();
        return static_cast<u32>(took / per_turn) + 1;
    }

private:
    static void spin(u32 turns) {
        for (u32 i = 0; i < turns; ++i) {
            __asm__ volatile("" ::: "memory");
        }
    }

    void loop() {
        u32 seen = 0;
        for (;;) {
            u32 round = 0;
            while ((round = round_.load(std::memory_order_acquire)) == seen) {
                if (quit_.load(std::memory_order_acquire)) {
                    return;
                }
            }
            seen = round;
            spin(delay_);
            rig_.put16(at_, value_);
            g_jit.memory_written(at_, 2);
            done_.store(round, std::memory_order_release);
        }
    }

    Rig& rig_;
    u32 at_ = 0;
    u16 value_ = 0;
    u32 delay_ = 0;
    std::atomic<u32> round_{0};
    std::atomic<u32> done_{0};
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

constexpr u32 kRacingRounds = 600;

// Code the chips store over, from another processor, while the translator
// makes a block of it: the block made of the old bytes does not stay, and
// the next run of it runs what was stored.
void code_written_while_it_is_translated_runs_as_stored() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    // MOVEQ #0,D0, then 63 NOPs: one long block, which takes a while to make.
    const auto put_block = [&r](u32 at) {
        r.put16(at, 0x7000);
        for (u32 k = 1; k < 64; ++k) {
            r.put16(at + 2 * k, 0x4E71);
        }
        r.program(at + 128, {});
    };
    const u32 first = 0x100000;
    put_block(first);
    const u32 turns = RacingWriter::turns_for([&] { CHECK_EQ(r.go(first), ExitReason::Halt); });
    RacingWriter writer(r);
    u32 stale = 0;
    for (u32 round = 0; round < kRacingRounds; ++round) {
        const u32 at = first + 0x100 * (round + 1);
        put_block(at);
        writer.start(at, 0x7001, turns * (round % 24) / 16);  // MOVEQ #1,D0
        CHECK_EQ(r.go(at), ExitReason::Halt);
        writer.wait();
        CHECK_EQ(r.go(at), ExitReason::Halt);
        stale += r.cpu().d[0] != 1 ? 1 : 0;
    }
    CHECK_EQ(stale, 0u);
}

// A block over the same words as one that is dropped stays, and its words
// stay watched all the while: a store the chips make to them from another
// processor meanwhile drops it too.
void a_block_kept_beside_a_dropped_one_sees_stores_meanwhile() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    // At a, 32 NOPs, then at b MOVEQ #0,D0 and 30 NOPs: the block from a
    // holds the one from b. A store to a drops the first and keeps the second.
    const auto put_blocks = [&r](u32 a) {
        for (u32 k = 0; k < 32; ++k) {
            r.put16(a + 2 * k, 0x4E71);
        }
        r.put16(a + 64, 0x7000);
        for (u32 k = 1; k < 31; ++k) {
            r.put16(a + 64 + 2 * k, 0x4E71);
        }
        r.program(a + 124, {});
        // MOVE.W #$4E71,a.L
        r.program(a + 0x100, {0x33FC, 0x4E71, static_cast<u16>(a >> 16), static_cast<u16>(a)});
    };
    const auto make_blocks = [&r](u32 a) {
        CHECK_EQ(r.go(a), ExitReason::Halt);
        CHECK_EQ(r.go(a + 64), ExitReason::Halt);
        CHECK_EQ(r.go(a + 0x100), ExitReason::Halt);
        CHECK_EQ(r.go(a), ExitReason::Halt);
    };
    const u32 first = 0x200000;
    put_blocks(first);
    make_blocks(first);
    const u32 turns =
        RacingWriter::turns_for([&] { CHECK_EQ(r.go(first + 0x100), ExitReason::Halt); });
    RacingWriter writer(r);
    u32 stale = 0;
    for (u32 round = 0; round < kRacingRounds; ++round) {
        const u32 a = first + 0x200 * (round + 1);
        put_blocks(a);
        make_blocks(a);
        writer.start(a + 64, 0x7001, turns * (round % 24) / 16);  // MOVEQ #1,D0
        CHECK_EQ(r.go(a + 0x100), ExitReason::Halt);
        writer.wait();
        CHECK_EQ(r.go(a + 64), ExitReason::Halt);
        stale += r.cpu().d[0] != 1 ? 1 : 0;
    }
    CHECK_EQ(stale, 0u);
}

// Code below the limit is watched as it is without one.
void a_store_below_the_code_limit_drops_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_code_limit(4u << 20);
    const u32 at = r.place({0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(at), ExitReason::Halt);
    const u32 patch = r.place({
        0x33FC, 0x7002, static_cast<u16>(at >> 16), static_cast<u16>(at),  // MOVE.W #$7002,at
        0x4EF9, static_cast<u16>(at >> 16), static_cast<u16>(at),          // JMP at
    });
    CHECK_EQ(r.go(patch), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

// A store above the limit reaches no code and leaves the blocks alone.
void a_store_above_the_code_limit_keeps_the_blocks() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_code_limit(4u << 20);
    const u32 at = r.place({0x7001});  // MOVEQ #1,D0
    CHECK_EQ(r.go(at), ExitReason::Halt);
    const u32 data = 8u << 20;
    const u32 store = r.place({0x33FC, 0x1234, static_cast<u16>(data >> 16),
                               static_cast<u16>(data)});  // MOVE.W #$1234,data
    CHECK_EQ(r.go(store), ExitReason::Halt);
    CHECK_EQ(r.get16(data), 0x1234u);
    const usize before = g_jit.code_used();
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(g_jit.code_used(), before);
}

// Data above the limit is still memory.
void data_above_the_code_limit_is_memory() {
    Rig r;
    g_jit.set_code_limit(4u << 20);
    const u32 data = 8u << 20;
    r.put32(data, 0x11223344);
    const u32 at = r.place({0x2010, 0x3140, 0x0008});  // MOVE.L (A0),D0 ; MOVE.W D0,8(A0)
    r.cpu().a[0] = data;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x11223344u);
    CHECK_EQ(r.get16(data + 8), 0x3344u);
}

// A fetch above the limit faults as one outside memory does.
void a_jump_above_the_code_limit_faults() {
    Rig r;
    g_jit.set_code_limit(4u << 20);
    const u32 target = 8u << 20;
    const u32 at = r.place({0x4EF9, static_cast<u16>(target >> 16),
                            static_cast<u16>(target)});  // JMP target
    CHECK_EQ(r.go(at), ExitReason::BusError);
    CHECK_EQ(r.cpu().trap_number, 2u);
    CHECK_EQ(r.cpu().fault_addr, target);
}

// A write the host reports above the limit reaches no code.
void memory_written_above_the_code_limit_does_nothing() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_code_limit(4u << 20);
    const u32 first = r.place({0x7001});   // MOVEQ #1,D0
    const u32 second = r.place({0x7201});  // MOVEQ #1,D1
    CHECK_EQ(r.go(first), ExitReason::Halt);
    CHECK_EQ(r.go(second), ExitReason::Halt);
    const usize before = g_jit.code_used();
    g_jit.memory_written(8u << 20, 2);
    // Past the pages the code watch has a table for as well.
    g_jit.memory_written(0x30000000, 2);
    CHECK_EQ(r.go(second), ExitReason::Halt);
    CHECK_EQ(g_jit.code_used(), before);
}

// The host of a processor that halts in loops that only wait, with a clock
// that moves 50 us each time it is read. What a halt does is up to the test.
struct IdleHost {
    std::atomic<u64> clock{0};
    std::atomic<u32> halts{0};
    std::atomic<u32> wakes[kCores]{};
    const u32* events = nullptr;
    u32 wanted = 0;
    u64 until = 0;
    const void* watch = nullptr;
    std::function<void()> on_halt;
    // Each time the translator asks the time, as it does when it looks at
    // whether to halt.
    std::function<void()> on_look;

    Jit::IdleHooks hooks() { return {&halt, &wake, &now_us, this}; }

    static IdleHost& of(void* ctx) { return *static_cast<IdleHost*>(ctx); }

    static bool halt(void* ctx, const u32* events, u32 wanted, u64 until_us, const void* watch) {
        IdleHost& h = of(ctx);
        h.events = events;
        h.wanted = wanted;
        h.until = until_us;
        h.watch = watch;
        ++h.halts;
        if (h.on_halt) {
            h.on_halt();
        }
        return true;
    }

    static void wake(void* ctx, u32 core) {
        if (core < kCores) {
            ++of(ctx).wakes[core];
        }
    }

    static u64 now_us(void* ctx) {
        IdleHost& h = of(ctx);
        if (h.on_look) {
            h.on_look();
        }
        return h.clock += 50;
    }
};

// CMPI.W #2,kData.L ; BMI to it: waits until another task stores 2 or more.
constexpr std::initializer_list<u16> kWaitForData = {0x0C79, 0x0002, 0x0000, 0x4000, 0x6BF6};

struct StopInterrupt {
    Rig* r = nullptr;
    u32 after = 0;
    u32 handler = 0;
    u32 entered = 0;
};

void stop_interrupt_handler(void* ctx) {
    StopInterrupt& s = *static_cast<StopInterrupt*>(ctx);
    if (s.entered != 0 || s.r->cpu().pc != s.after) {
        // The event was taken before the STOP ran: ask again.
        g_jit.raise_interrupt(0);
        return;
    }
    CpuState& cpu = s.r->cpu();
    s.entered = 1;
    cpu.a[7] -= 6;
    s.r->put16(cpu.a[7], cpu.sr);
    s.r->put32(cpu.a[7] + 2, cpu.pc);
    cpu.sr = 0x2100;
    cpu.pc = s.handler;
}

// STOP with S set loads SR, goes on at the next instruction and waits: a run
// with a budget spends it waiting, an interrupt hook enters its handler, and
// banked stacks and the CCR follow the SR it loads.
void stop_loads_sr_and_waits() {
    // MOVEQ #8,D0 ; STOP #$2000 ; MOVEQ #9,D1 ; JMP $400.w
    {
        Rig r;
        r.program(kCode, {0x7008, 0x4E72, 0x2000, 0x7209});
        r.cpu().sr = 0x2700;
        r.cpu().d[1] = 7;
        CHECK_EQ(r.go(kCode, 8), ExitReason::Budget);
        CHECK_EQ(r.cpu().stopped, 1u);
        CHECK_EQ(r.cpu().pc, kCode + 6);
        CHECK_EQ(r.cpu().sr, 0x2000u);
        CHECK_EQ(r.cpu().d[1], 7u);
    }
    // The interrupt hook stacks the PC after the STOP and SR, and RTE goes
    // back to the instruction after it.
    {
        Rig r;
        r.program(kCode, {0x7008, 0x4E72, 0x2000, 0x7209});
        const u32 handler = r.place({0x7405, 0x4E73});  // MOVEQ #5,D2 ; RTE
        r.cpu().sr = 0x2700;
        StopInterrupt entry{&r, kCode + 6, handler, 0};
        g_jit.set_interrupt_hook(stop_interrupt_handler, &entry);
        g_jit.raise_interrupt(0);
        CHECK_EQ(r.go(kCode, 1000), ExitReason::Halt);
        CHECK_EQ(entry.entered, 1u);
        CHECK_EQ(r.cpu().d[1], 9u);
        CHECK_EQ(r.cpu().d[2], 5u);
        CHECK_EQ(r.cpu().stopped, 0u);
        CHECK_EQ(r.cpu().a[7], kStack);
        g_jit.set_interrupt_hook(nullptr, nullptr);
    }
    // S cleared by STOP switches to the user stack pointer when banked.
    {
        Rig r;
        const u32 at = r.place({0x4E72, 0x0000});
        r.cpu().banked = 1;
        r.cpu().sr = 0x2700;
        r.cpu().a[7] = 0x5000;
        r.cpu().usp = 0x6000;
        r.cpu().ssp = 0x7000;
        CHECK_EQ(r.go(at, 2), ExitReason::Budget);
        CHECK_EQ(r.cpu().stopped, 1u);
        CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
        CHECK_EQ(r.cpu().a[7], 0x6000u);
        CHECK_EQ(r.cpu().ssp, 0x5000u);
    }
    // The CCR, S and the mask are the bits of SR the 68000 keeps.
    {
        Rig r;
        const u32 at = r.place({0x4E72, 0x201F});
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(at, 2), ExitReason::Budget);
        CHECK_EQ(r.cpu().stopped, 1u);
        CHECK_EQ(r.cpu().sr, 0x201Fu);
    }
    // The wait halts the host when the run may halt; an interrupt ends it.
    {
        Rig r;
        r.program(kCode, {0x7008, 0x4E72, 0x2000, 0x7209});
        const u32 handler = r.place({0x7405, 0x4E73});  // MOVEQ #5,D2 ; RTE
        r.cpu().sr = 0x2700;
        IdleHost idle;
        g_jit.set_idle_hooks(idle.hooks());
        StopInterrupt entry{&r, kCode + 6, handler, 0};
        idle.on_halt = [&] { g_jit.raise_interrupt(0); };
        g_jit.set_interrupt_hook(stop_interrupt_handler, &entry);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(idle.halts.load(), 1u);
        CHECK_EQ(entry.entered, 1u);
        CHECK_EQ(r.cpu().d[1], 9u);
        CHECK_EQ(r.cpu().d[2], 5u);
        g_jit.set_interrupt_hook(nullptr, nullptr);
        g_jit.set_idle_hooks({});
    }
}

// A loop that waits on memory halts once it has spun a while, until the
// memory holds what it waits for; the halt is told the processor's events.
void a_loop_that_waits_on_memory_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    idle.on_halt = [&] {
        if (idle.halts == 3) {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 3u);
    CHECK(idle.events != nullptr);
    // A resched and an interrupt end the halt, as they end a chain.
    CHECK_EQ(idle.wanted & 9u, 9u);
    CHECK_EQ(idle.until, ~0ull);
    CHECK(idle.watch == r.m.mem.base + kData);
    g_jit.set_idle_hooks({});
}

// CMP.B (d16,PC),D0 ; BEQ to it reads kData through the PC: it halts on the
// byte and goes on once the byte differs.
void a_loop_that_waits_on_a_pc_relative_byte_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, {0xB03A, 0x2FFE, 0x67FA});
    r.put8(kData, 0);
    r.cpu().d[0] = 0;
    idle.on_halt = [&] {
        if (idle.halts == 3) {
            r.put8(kData, 1);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 3u);
    CHECK(idle.watch == r.m.mem.base + kData);
    g_jit.set_idle_hooks({});
}

// A loop that changes a register is no wait, and a run with a budget never
// halts.
void only_waits_with_an_unlimited_budget_halt() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, {0x5380, 0x66FC});  // SUBQ.L #1,D0 ; BNE to it
    r.cpu().d[0] = 1000;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(idle.halts.load(), 0u);

    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    CHECK_EQ(r.go(kCode, 100000), ExitReason::Budget);
    CHECK_EQ(idle.halts.load(), 0u);
    g_jit.set_idle_hooks({});
}

// Runs the loop at pc, which waits for kData: Halt once a halt let it end,
// Stopped when it spun a second without halting, rather than for ever.
ExitReason wait_at(Rig& r, u32 pc) {
    g_jit.set_attention_hook([](void*) { g_jit.request_stop(); }, nullptr);
    std::atomic<bool> done{false};
    std::thread watchdog([&] {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!done && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!done) {
            g_jit.raise_attention();
        }
    });
    const ExitReason why = r.go(pc, ~0ull);
    done = true;
    watchdog.join();
    g_jit.set_attention_hook(nullptr, nullptr);
    return why;
}

// A game keeps far more than 64 loops that only wait in the cache at once,
// one at each place it waits for the blitter or a frame: every one halts,
// and those found first still halt after the rest.
void every_loop_of_a_game_that_waits_in_many_places_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    idle.on_halt = [&] { r.put16(kData, 2); };
    constexpr u32 kLoops = 200;
    const u32 first = r.place(kWaitForData);
    for (u32 i = 0; i < kLoops; ++i) {
        const u32 at = i == 0 ? first : r.place(kWaitForData);
        r.put16(kData, 0);
        CHECK_EQ(wait_at(r, at), ExitReason::Halt);
    }
    CHECK_EQ(idle.halts.load(), kLoops);
    r.put16(kData, 0);
    CHECK_EQ(wait_at(r, first), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), kLoops + 1);
    g_jit.set_idle_hooks({});
}

// The byte at $DFF006 steps once every 1000 reads, from 190 on.
struct SteppingBeam {
    u32 reads = 0;
    u32 asked = 0;
    u32 address = 0;
    u32 keeps[8]{};
    IdleHost* idle = nullptr;
    u64 last_until = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        SteppingBeam& b = *static_cast<SteppingBeam*>(ctx);
        return address == 0xDFF006 && bytes == 1 ? 190 + b.reads++ / 1000 : 0;
    }

    static void write(void*, u32, u32, u32) {}

    // Long after now the first two times, then not known.
    static u64 steady_while(void* ctx, u32 address, u32 bytes, const IdleKeep& keep) {
        SteppingBeam& b = *static_cast<SteppingBeam*>(ctx);
        CHECK_EQ(bytes, 1u);
        b.address = address;
        std::memset(b.keeps, 0, sizeof b.keeps);
        for (u32 v = 0; v < 256; ++v) {
            if (keep(v)) {
                b.keeps[v / 32] |= 1u << (v % 32);
            }
        }
        if (++b.asked > 2) {
            return 0;
        }
        b.last_until = b.idle->clock + 5000;
        return b.last_until;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

// A loop that waits on the beam halts only for as long as the hardware says
// the beam keeps it waiting.
void a_loop_that_waits_on_the_beam_halts_while_the_hardware_says() {
    Rig r;
    IdleHost idle;
    SteppingBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    std::vector<u64> untils;
    idle.on_halt = [&] { untils.push_back(idle.until); };
    // CMPI.B #200,$DFF006 ; BNE to it
    r.program(kCode, {0x0C39, 0x00C8, 0x00DF, 0xF006, 0x66F6});
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(beam.reads / 1000, 10u);
    CHECK_EQ(idle.halts.load(), 2u);
    CHECK_EQ(untils.size(), 2u);
    CHECK(untils.size() == 2 && untils[1] == beam.last_until);
    CHECK(idle.watch == nullptr);
    CHECK_EQ(beam.address, 0xDFF006u);
    bool keeps_all_but_200 = true;
    for (u32 v = 0; v < 256; ++v) {
        keeps_all_but_200 = keeps_all_but_200 && ((beam.keeps[v / 32] >> (v % 32) & 1) != 0) == (v != 200);
    }
    CHECK(keeps_all_but_200);
    g_jit.set_idle_hooks({});
}

// A wait loop that reads a hardware word: the hardware says how long every
// read keeps it waiting, and the halt lasts that long.
struct WordBeam {
    IdleHost* idle = nullptr;
    u32 asked = 0;
    u32 bytes = 0;
    u32 bits = 0;
    bool keeps_ok = true;
    bool done = false;
    u64 last_until = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        const WordBeam& b = *static_cast<WordBeam*>(ctx);
        return address == 0xDFF006 && bytes == 2 && !b.done ? 0x1234 : 0xC800;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32, u32 bytes, const IdleKeep& keep) {
        WordBeam& b = *static_cast<WordBeam*>(ctx);
        b.bytes = bytes;
        b.bits = keep.bits;
        b.keeps_ok = b.keeps_ok && !keep(0xC800) && keep(0xC7FF);
        if (++b.asked > 1) {
            return 0;
        }
        b.last_until = b.idle->clock + 5000;
        return b.last_until;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

void a_loop_that_waits_on_a_hardware_word_halts() {
    Rig r;
    IdleHost idle;
    WordBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    // CMPI.W #$C800,$DFF006.L ; BNE to it
    r.program(kCode, {0x0C79, 0xC800, 0x00DF, 0xF006, 0x66F6});
    idle.on_halt = [&] { beam.done = true; };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK_EQ(beam.bytes, 2u);
    // The compare looks at the whole word it reads.
    CHECK_EQ(beam.bits, 0xFFFFu);
    CHECK(beam.keeps_ok);
    CHECK_EQ(idle.until, beam.last_until);
    g_jit.set_idle_hooks({});
}

// A frame wait that calls a routine on each turn, which tests a button in
// a CIA byte and stores only while it is held.
struct ButtonPort {
    IdleHost* idle = nullptr;
    u32 asked = 0;
    u32 address = 0;
    u32 bytes = 0;
    bool keeps_ok = true;
    u64 last_until = 0;

    static u32 read(void*, u32 address, u32 bytes) {
        return address == 0xBFE001 && bytes == 1 ? 0xFF : 0;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32 address, u32 bytes, const IdleKeep& keep) {
        ButtonPort& b = *static_cast<ButtonPort*>(ctx);
        b.address = address;
        b.bytes = bytes;
        b.keeps_ok = b.keeps_ok && keep(0xFF) && !keep(0x7F);
        ++b.asked;
        b.last_until = b.idle->clock + 5000;
        return b.last_until;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

// The loop: BSR.W to the routine; TST.W kData.L; BEQ to the BSR. The
// routine: BTST #7,$BFE001; BEQ.S held; RTS; held: MOVE.W #1,kData.L; RTS.
void put_button_wait(Rig& r) {
    r.program(kCode, {0x6100, 0x00FE, 0x4A79, 0x0000, 0x4000, 0x67F4});
    r.code(kCode + 0x100, {0x0839, 0x0007, 0x00BF, 0xE001, 0x6702, 0x4E75, 0x33FC, 0x0001,
                           0x0000, 0x4000, 0x4E75});
}

// A loop that calls a routine halts once it has spun a while, for as long as
// the hardware the routine reads keeps it going, and the halt ends when
// memory changes.
void a_loop_that_calls_a_routine_halts() {
    Rig r;
    IdleHost idle;
    ButtonPort port;
    port.idle = &idle;
    CHECK(g_jit.set_hardware(port.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    put_button_wait(r);
    r.put16(kData, 0);
    idle.on_halt = [&] { r.put16(kData, 1); };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(port.address, 0xBFE001u);
    CHECK_EQ(port.bytes, 1u);
    CHECK(port.keeps_ok);
    CHECK_EQ(idle.until, port.last_until);
    CHECK(idle.watch == nullptr);
    // The stack below A7 is where the turns pushed, and nothing else moved.
    CHECK_EQ(r.cpu().a[7], kStack);
    g_jit.set_idle_hooks({});
}

// A routine that stores on every turn keeps its loop running.
void a_loop_whose_routine_stores_does_not_halt() {
    Rig r;
    IdleHost idle;
    ButtonPort port;
    port.idle = &idle;
    CHECK(g_jit.set_hardware(port.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    put_button_wait(r);
    // BTST #7,$BFE001; ADDQ.W #1,kData+2.L; RTS
    r.code(kCode + 0x100, {0x0839, 0x0007, 0x00BF, 0xE001, 0x5279, 0x0000, 0x4002, 0x4E75});
    r.put16(kData, 0);
    r.put16(kData + 2, 0);
    CHECK_EQ(r.go(kCode, 20000), ExitReason::Budget);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK(r.get16(kData + 2) != 0u);
    g_jit.set_idle_hooks({});
}

// The hardware reports a change while the translator is asking how long the
// loop keeps waiting: that look does not halt, the next one does.
struct ChangingBeam {
    IdleHost* idle = nullptr;
    u32 asked = 0;
    u32 halts_at_ask[2] = {};
    bool done = false;
    u64 last_until = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        const ChangingBeam& b = *static_cast<ChangingBeam*>(ctx);
        return address == 0xDFF006 && bytes == 2 && !b.done ? 0x1234 : 0xC800;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32, u32, const IdleKeep&) {
        ChangingBeam& b = *static_cast<ChangingBeam*>(ctx);
        const u32 n = b.asked++;
        if (n < 2) {
            b.halts_at_ask[n] = b.idle->halts.load();
        }
        if (n == 0) {
            g_jit.hardware_changed();
        }
        if (n < 2) {
            b.last_until = b.idle->clock + 5000;
            return b.last_until;
        }
        return 0;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

void a_change_while_the_hardware_is_asked_keeps_the_loop_from_halting() {
    Rig r;
    IdleHost idle;
    ChangingBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    // CMPI.W #$C800,$DFF006.L ; BNE to it
    r.program(kCode, {0x0C79, 0xC800, 0x00DF, 0xF006, 0x66F6});
    idle.on_halt = [&] { beam.done = true; };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(beam.asked, 2u);
    CHECK_EQ(beam.halts_at_ask[1], 0u);
    CHECK_EQ(idle.halts.load(), 1u);
    g_jit.set_idle_hooks({});
}

// A change of the hardware ends the halt of a processor that waits on it.
void a_change_wakes_a_processor_that_halts_on_hardware() {
    Rig r;
    IdleHost idle;
    SteppingBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    idle.on_halt = [&] {
        if (idle.halts == 1) {
            g_jit.hardware_changed();
        }
    };
    // CMPI.B #200,$DFF006 ; BNE to it
    r.program(kCode, {0x0C39, 0x00C8, 0x00DF, 0xF006, 0x66F6});
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.wakes[0].load(), 1u);
    g_jit.set_idle_hooks({});
}

// A longer loop that reads one hardware register: the hardware says how long
// every read of it keeps the loop going.
struct LongBeam {
    IdleHost* idle = nullptr;
    u32 asked = 0;
    u32 bytes = 0;
    bool keeps_ok = true;
    bool done = false;
    u64 last_until = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        const LongBeam& b = *static_cast<LongBeam*>(ctx);
        return address == 0xDFF004 && bytes == 4 && !b.done ? 0x00012B00u : 0x00012C00u;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32, u32 bytes, const IdleKeep& keep) {
        LongBeam& b = *static_cast<LongBeam*>(ctx);
        b.bytes = bytes;
        b.keeps_ok = b.keeps_ok && !keep(0x00012C00u) && keep(0x00012B00u);
        if (++b.asked > 1) {
            return 0;
        }
        b.last_until = b.idle->clock + 5000;
        return b.last_until;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

void a_longer_loop_that_reads_a_hardware_register_halts() {
    Rig r;
    IdleHost idle;
    LongBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    // MOVE.L $DFF004,D0 ; ANDI.L #$1FF00,D0 ; CMPI.L #$12C00,D0 ; BNE to it
    r.program(kCode, {0x2039, 0x00DF, 0xF004, 0x0280, 0x0001, 0xFF00,
                      0x0C80, 0x0001, 0x2C00, 0x66EC});
    idle.on_halt = [&] { beam.done = true; };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK_EQ(beam.bytes, 4u);
    CHECK(beam.keeps_ok);
    CHECK_EQ(idle.until, beam.last_until);
    g_jit.set_idle_hooks({});
}

// The disk interrupt request a counted wait polls: bit 1 of $DFF01E stays
// clear until done, and the hardware says every read keeps the wait going.
struct CountedBeam {
    IdleHost* idle = nullptr;
    u32 reads = 0;
    u32 asked = 0;
    u32 address = 0;
    u32 bytes = 0;
    bool keeps_ok = true;
    bool done = false;
    bool no_end = false;
    u64 now_us = 0;
    u64 last_until = 0;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        CountedBeam& b = *static_cast<CountedBeam*>(ctx);
        ++b.reads;
        return address == 0xDFF01E && bytes == 1 && !b.done ? 0 : 2;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32 address, u32 bytes, const IdleKeep& keep) {
        CountedBeam& b = *static_cast<CountedBeam*>(ctx);
        b.address = address;
        b.bytes = bytes;
        b.keeps_ok = b.keeps_ok && keep(0) && !keep(2);
        if (++b.asked > 1) {
            return 0;
        }
        b.now_us = b.idle->clock;
        b.last_until = b.no_end ? ~0ull : b.now_us + 500;
        return b.last_until;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

// Toki's trackloader counts D2 down while it polls the disk interrupt
// request: btst #1,$1f(a6); bne.s done; subq.l #1,d2; bne.s back.
constexpr std::initializer_list<u16> kCountedWait = {0x082E, 0x0001, 0x001F, 0x6606,
                                                     0x5382, 0x66F4, 0x4E71};
// A turn of kCountedWait on the 68020: btst 4 + 5; bne.s not taken 4;
// subq.l #1,d2 2; bne.s taken 6.
constexpr u32 kCountedWaitTurn020 = 21;

void a_counted_wait_halts_and_counts_down_by_time() {
    constexpr u32 kClock = 7093790;
    Rig r;
    IdleHost idle;
    CountedBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(kClock);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = 0xDFEFFF;
    r.cpu().d[2] = 100000;
    u32 reads_at_halt = 0;
    idle.on_halt = [&] {
        reads_at_halt = beam.reads;
        idle.clock = idle.until;
        beam.done = true;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK_EQ(beam.address, 0xDFF01Eu);
    CHECK_EQ(beam.bytes, 1u);
    CHECK(beam.keeps_ok);
    CHECK_EQ(idle.until, beam.now_us + 500);
    CHECK_EQ(idle.until, beam.last_until);
    // The halt lasted its 500 us, and the look after it moved the fake
    // clock on another 50 us.
    const u32 spent = static_cast<u32>((500 + 50) * u64{kClock} / (u64{42} * 1000000));
    CHECK_EQ(r.cpu().d[2], 100000u - reads_at_halt - spent);
    g_jit.set_idle_hooks({});
}

void a_counted_wait_times_out_in_the_processors_time() {
    constexpr u32 kClock = 7093790;
    Rig r;
    IdleHost idle;
    CountedBeam beam;
    beam.idle = &idle;
    beam.no_end = true;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(kClock);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = 0xDFEFFF;
    r.cpu().d[2] = 100000;
    u32 reads_at_halt = 0;
    idle.on_halt = [&] {
        reads_at_halt = beam.reads;
        idle.clock = idle.until;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK(beam.keeps_ok);
    CHECK_EQ(beam.last_until, ~0ull);
    const u64 counter_at_halt = 100000 - reads_at_halt;
    CHECK_EQ(idle.until, beam.now_us + (counter_at_halt - 1) * 42 * 1000000 / kClock);
    // The halt left one turn on the counter, which the next turn took off.
    CHECK_EQ(beam.reads - reads_at_halt, 1u);
    CHECK_EQ(r.cpu().d[2], 0u);
    g_jit.set_idle_hooks({});
}

void a_counted_wait_on_a_68020_halts_and_counts_down_by_time() {
    constexpr u32 kClock = 14187580;
    Rig r;
    g_jit.set_cpu_model(CpuModel::M68020);
    IdleHost idle;
    CountedBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(kClock);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = 0xDFEFFF;
    r.cpu().d[2] = 100000;
    u32 reads_at_halt = 0;
    idle.on_halt = [&] {
        reads_at_halt = beam.reads;
        idle.clock = idle.until;
        beam.done = true;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK_EQ(beam.address, 0xDFF01Eu);
    CHECK_EQ(beam.bytes, 1u);
    CHECK(beam.keeps_ok);
    CHECK_EQ(idle.until, beam.now_us + 500);
    CHECK_EQ(idle.until, beam.last_until);
    // The halt lasted its 500 us, and the look after it moved the fake
    // clock on another 50 us.
    const u32 spent =
        static_cast<u32>((500 + 50) * u64{kClock} / (u64{kCountedWaitTurn020} * 1000000));
    CHECK_EQ(r.cpu().d[2], 100000u - reads_at_halt - spent);
    g_jit.set_idle_hooks({});
    g_jit.set_cpu_model(CpuModel::M68000);
}

void a_counted_wait_on_a_68020_times_out_in_the_processors_time() {
    constexpr u32 kClock = 14187580;
    Rig r;
    g_jit.set_cpu_model(CpuModel::M68020);
    IdleHost idle;
    CountedBeam beam;
    beam.idle = &idle;
    beam.no_end = true;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(kClock);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = 0xDFEFFF;
    r.cpu().d[2] = 100000;
    u32 reads_at_halt = 0;
    idle.on_halt = [&] {
        reads_at_halt = beam.reads;
        idle.clock = idle.until;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(beam.asked, 1u);
    CHECK(beam.keeps_ok);
    CHECK_EQ(beam.last_until, ~0ull);
    const u64 counter_at_halt = 100000 - reads_at_halt;
    CHECK_EQ(idle.until,
             beam.now_us + (counter_at_halt - 1) * kCountedWaitTurn020 * 1000000 / kClock);
    // The halt left one turn on the counter, which the next turn took off.
    CHECK_EQ(beam.reads - reads_at_halt, 1u);
    CHECK_EQ(r.cpu().d[2], 0u);
    g_jit.set_idle_hooks({});
    g_jit.set_cpu_model(CpuModel::M68000);
}

void a_counted_wait_does_not_halt_without_a_clock() {
    Rig r;
    IdleHost idle;
    CountedBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(0);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = 0xDFEFFF;
    r.cpu().d[2] = 100000;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK_EQ(beam.asked, 0u);
    CHECK_EQ(r.cpu().d[2], 0u);
    g_jit.set_idle_hooks({});
}

void a_counted_loop_on_memory_alone_spins_then_halts_to_the_counters_end() {
    constexpr u32 kClock = 7093790;
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    g_jit.set_cpu_clock(kClock);
    r.program(kCode, kCountedWait);
    r.cpu().a[6] = kData - 0x1F;
    r.cpu().d[2] = 100000;
    r.put8(kData, 0);
    const u64 blocks_before = g_jit.blocks_entered();
    u32 looks = 0;
    u32 looks_at_halt = 0;
    u64 blocks_at_halt = 0;
    u64 now_at_halt = 0;
    idle.on_look = [&] { ++looks; };
    idle.on_halt = [&] {
        looks_at_halt = looks;
        blocks_at_halt = g_jit.blocks_entered() - blocks_before;
        now_at_halt = idle.clock;
        idle.clock = idle.until;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(looks_at_halt, 3u);
    // Each turn runs two blocks: btst with its branch, then subq with its.
    const u64 counter_at_halt = 100000 - blocks_at_halt / 2;
    CHECK_EQ(idle.until, now_at_halt + (counter_at_halt - 1) * 42 * 1000000 / kClock);
    CHECK_EQ(r.cpu().d[2], 0u);
    g_jit.set_idle_hooks({});
}

// A longer loop whose hardware reads are two different registers cannot halt.
struct TwoReads {
    u32 asked = 0;
    bool done = false;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        const TwoReads& b = *static_cast<TwoReads*>(ctx);
        return address == 0xDFF01E && bytes == 2 && b.done ? 1 : 0;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32, u32, const IdleKeep&) {
        ++static_cast<TwoReads*>(ctx)->asked;
        return ~0ull;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.steady_while = &steady_while;
        return h;
    }
};

void a_longer_loop_with_two_hardware_reads_does_not_halt() {
    Rig r;
    IdleHost idle;
    TwoReads fake;
    CHECK(g_jit.set_hardware(fake.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    u32 looks = 0;
    idle.on_look = [&] {
        if (++looks == 4) {
            fake.done = true;
        }
    };
    // MOVE.W $DFF006,D0 ; TST.W $DFF01E ; BNE to it
    r.program(kCode, {0x3039, 0x00DF, 0xF006, 0x4A79, 0x00DF, 0xF01E, 0x66F2});
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK_EQ(fake.asked, 0u);
    g_jit.set_idle_hooks({});
}

// The running task's next interrupt, on the idle host's clock.
struct InterruptDue {
    IdleHost* idle = nullptr;
    u32 asks = 0;
    bool due_now = false;
    u64 first_until = 0;

    static u32 read(void*, u32, u32) { return 0; }
    static void write(void*, u32, u32, u32) {}

    static u64 interrupt_due(void* ctx) {
        InterruptDue& b = *static_cast<InterruptDue*>(ctx);
        if (b.due_now) {
            return 0;
        }
        if (++b.asks == 1) {
            b.first_until = b.idle->clock + 7000;
            return b.first_until;
        }
        return 0;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.interrupt_due = &interrupt_due;
        return h;
    }
};

// A branch to itself halts until its next interrupt comes due; one due now
// is taken instead of halting.
void a_branch_to_itself_halts_until_its_next_interrupt() {
    Rig r;
    IdleHost idle;
    InterruptDue interrupts;
    interrupts.idle = &idle;
    CHECK(g_jit.set_hardware(interrupts.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    u32 takes = 0;
    g_jit.set_interrupt_hook([](void* ctx) {
        ++*static_cast<u32*>(ctx);
        g_jit.request_stop();
    }, &takes);
    r.program(kCode, {0x60FE});  // BRA.S *
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Stopped);
    CHECK_EQ(idle.halts.load(), 1u);
    CHECK_EQ(idle.until, interrupts.first_until);
    CHECK_EQ(interrupts.asks, 2u);
    CHECK_EQ(takes, 1u);
    g_jit.set_interrupt_hook(nullptr, nullptr);
    g_jit.set_idle_hooks({});
}

void an_interrupt_due_now_keeps_a_branch_to_itself_from_halting() {
    Rig r;
    IdleHost idle;
    InterruptDue interrupts;
    interrupts.idle = &idle;
    interrupts.due_now = true;
    CHECK(g_jit.set_hardware(interrupts.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    u32 takes = 0;
    g_jit.set_interrupt_hook([](void* ctx) {
        ++*static_cast<u32*>(ctx);
        g_jit.request_stop();
    }, &takes);
    r.program(kCode, {0x60FE});  // BRA.S *
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Stopped);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK_EQ(interrupts.asks, 0u);
    CHECK_EQ(takes, 1u);
    g_jit.set_interrupt_hook(nullptr, nullptr);
    g_jit.set_idle_hooks({});
}

// A store to the loop's code during the halt has the run go on with the new
// code.
void a_loop_whose_code_changes_while_it_halts_runs_the_new_code() {
    Rig r;
    IdleHost idle;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    idle.on_halt = [&] {
        if (idle.halts == 2) {
            r.put16(kCode + 8, 0x4E71);  // NOP over the BMI
            g_jit.memory_written(kCode + 8, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 2u);
    // The halting processor is told.
    CHECK_EQ(idle.wakes[0].load(), 1u);
    CHECK_EQ(r.cpu().pc, kHaltStub);
    g_jit.set_idle_hooks({});
}

// A cache clear over an unchanged wait loop leaves it halted and its block in
// place: the clear drops nothing and wakes nobody.
void a_cache_clear_keeps_a_wait_loop_that_halts() {
    Rig r;
    IdleHost idle;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    const u64 flushes = g_jit.flush_count();
    const u64 dropped = g_jit.dropped_block_count();
    usize used = 0;
    idle.on_halt = [&] {
        if (idle.halts == 2) {
            used = g_jit.code_used();
            g_jit.cache_cleared();
            CHECK_EQ(idle.wakes[0].load(), 0u);
        } else if (idle.halts == 3) {
            // Revalidation dropped nothing, so the loop was not translated
            // again.
            CHECK_EQ(g_jit.code_used(), used);
            CHECK_EQ(idle.wakes[0].load(), 0u);
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 3u);
    CHECK_EQ(idle.wakes[0].load(), 0u);
    CHECK_EQ(g_jit.flush_count(), flushes);
    CHECK_EQ(g_jit.dropped_block_count(), dropped);
    g_jit.set_idle_hooks({});
}

// A cache clear over a changed wait loop drops the loop's block and the run
// goes on with the new code. Revalidation marks the block dead after the
// halt has already returned, so no halted processor is woken through the
// idle host here.
void a_cache_clear_over_a_changed_wait_loop_runs_the_new_code() {
    Rig r;
    IdleHost idle;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    const u64 flushes = g_jit.flush_count();
    idle.on_halt = [&] {
        if (idle.halts == 2) {
            r.put16(kCode + 8, 0x4E71);  // NOP over the BMI
            g_jit.cache_cleared();
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 2u);
    CHECK_EQ(idle.wakes[0].load(), 0u);
    CHECK_EQ(r.cpu().pc, kHaltStub);
    CHECK_EQ(g_jit.flush_count(), flushes);
    g_jit.set_idle_hooks({});
}

// A processor halted in a wait loop, which halts until it is woken, leaves it
// when another processor's cache clear finds the loop's code changed: the
// pause before the block is dropped posts it the event that ends the halt,
// and the processor goes on with the new code.
struct BlockingIdle {
    std::mutex mutex;
    std::condition_variable woken_up;
    std::atomic<bool> halted{false};
    std::atomic<bool> gave_up{false};
    bool woken = false;
    // A halt that ended waits for this to be more than 0, where there is one.
    const std::atomic<u32>* goes_on = nullptr;
    std::atomic<u64> clock{0};

    Jit::IdleHooks hooks() { return {&halt, &wake, &now_us, this}; }

    static BlockingIdle& of(void* ctx) { return *static_cast<BlockingIdle*>(ctx); }

    static bool halt(void* ctx, const u32* events, u32 wanted, u64, const void*) {
        BlockingIdle& h = of(ctx);
        std::unique_lock<std::mutex> guard(h.mutex);
        h.halted = true;
        // An event posted before the halt keeps it from halting; one posted
        // during it ends it only with a wake.
        const bool ok =
            (__atomic_load_n(events, __ATOMIC_SEQ_CST) & wanted) != 0 ||
            h.woken_up.wait_for(guard, std::chrono::seconds(5), [&] { return h.woken; });
        h.woken = false;
        if (!ok) {
            // Nobody woke it: the test fails rather than hangs.
            h.gave_up = true;
        }
        if (h.goes_on != nullptr) {
            wait_until([&] { return h.goes_on->load() != 0; });
        }
        return true;
    }

    static void wake(void* ctx, u32 core) {
        if (core == 1) {
            BlockingIdle& h = of(ctx);
            {
                const std::lock_guard<std::mutex> guard(h.mutex);
                h.woken = true;
            }
            h.woken_up.notify_all();
        }
    }

    static u64 now_us(void* ctx) { return of(ctx).clock += 50; }
};

void a_cache_clear_wakes_another_processor_halted_in_a_changed_wait_loop() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    SharedHost h(r.m);
    BlockingIdle idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(0x20000, {0x7201});  // MOVEQ #1,D1
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    SharedTask main_task(0);
    main_task.releasable = false;
    main_task.cpu.a[7] = kStack;
    CHECK_EQ(h.run(main_task, 0x20000), ExitReason::Halt);
    SharedTask waiter(1);
    waiter.cpu.a[7] = kStack + 0x100;
    std::atomic<bool> done{false};
    ExitReason why = ExitReason::None;
    std::atomic<u32> relaxes{0};
    h.on_relax = [&] { ++relaxes; };
    idle.goes_on = &relaxes;
    std::thread thread([&] {
        why = h.run(waiter, kCode, ~0ull);
        done = true;
    });
    wait_until([&] { return idle.halted.load(); });
    const u64 flushes = g_jit.flush_count();
    const u64 dropped = g_jit.dropped_block_count();
    h.enter(main_task);
    r.put16(kCode + 8, 0x4E71);  // NOP over the BMI
    g_jit.cache_cleared();
    r.m.cpu.pc = 0x20000;
    r.m.cpu.exit = ExitReason::None;
    CHECK_EQ(g_jit.run(1000), ExitReason::Halt);
    CHECK_EQ(g_jit.flush_count(), flushes);
    CHECK_EQ(g_jit.dropped_block_count(), dropped + 1);
    // The pause waited for the halted processor to leave translated code.
    CHECK(relaxes.load() > 0u);
    CHECK(!g_jit.in_translated_code(1));
    h.leave(main_task);
    wait_until([&] { return done.load(); });
    thread.join();
    CHECK(!idle.gave_up.load());
    CHECK_EQ(why, ExitReason::Halt);
    CHECK_EQ(h.wrong.load(), 0u);
    g_jit.set_idle_hooks({});
}

// A change of the hardware, reported while the translator is looking,
// keeps that look from halting: the look after it halts.
void a_change_before_a_halt_keeps_the_processor_from_halting() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    u32 looks = 0;
    idle.on_look = [&] {
        if (++looks == 3) {
            g_jit.hardware_changed();
        }
    };
    idle.on_halt = [&] { r.put16(kData, 2); };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    // The third look would have halted; the fourth did, and the loop left.
    CHECK_EQ(looks, 4u);
    CHECK_EQ(idle.halts.load(), 1u);
    g_jit.set_idle_hooks({});
}

// A change of the hardware ends the halt of a processor that waits in a
// loop, which then halts again.
void a_change_of_the_hardware_wakes_a_processor_that_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    idle.on_halt = [&] {
        if (idle.halts == 1) {
            g_jit.hardware_changed();
        } else {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.wakes[0].load(), 1u);
    CHECK_EQ(idle.halts.load(), 2u);
    g_jit.set_idle_hooks({});
}

// Code written after the processor's last look at the loop, and before the
// halt looks at its events, is still seen by that look, and only by it.
void code_written_just_before_a_halt_is_seen_by_the_halt() {
    Rig r;
    IdleHost idle;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    std::vector<u32> due;
    const auto look = [&] {
        due.push_back(__atomic_load_n(idle.events, __ATOMIC_SEQ_CST) & idle.wanted);
    };
    idle.on_halt = [&] {
        look();
        if (idle.halts == 1) {
            g_jit.memory_written(kCode + 8, 2);
            look();
        } else {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(due.size(), 3u);
    CHECK(due.size() == 3 && due[0] == 0 && due[1] != 0 && due[2] == 0);
    g_jit.set_idle_hooks({});
}

// Wait loops whose code was written over make room for new ones.
void wait_loops_that_are_gone_make_room_for_new_ones() {
    Rig r;
    IdleHost idle;
    SteppingBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    CHECK(g_jit.set_hardware(beam.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    r.put16(kData, 0);
    for (u32 i = 0; i < 200; ++i) {
        const u32 at = 0x8000 + i * 32;
        // TST.W kData.L ; BNE to it, which goes on at once.
        r.program(at, {0x4A79, 0x0000, 0x4000, 0x66F8});
        CHECK_EQ(r.go(at, ~0ull), ExitReason::Halt);
        // MOVE.W #$4A79,at.L: a store over the loop drops its block.
        const u32 store = r.place({0x33FC, 0x4A79, 0x0000, static_cast<u16>(at)});
        CHECK_EQ(r.go(store, ~0ull), ExitReason::Halt);
    }
    // CMPI.B #200,$DFF006 ; BNE to it
    r.program(kCode, {0x0C39, 0x00C8, 0x00DF, 0xF006, 0x66F6});
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 2u);
    g_jit.set_idle_hooks({});
}

// A loop spins anew in each chain: another task may be at the same address.
void a_loop_spins_again_in_a_new_chain() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    std::vector<u64> clocks;
    idle.on_halt = [&] {
        clocks.push_back(idle.clock);
        if (idle.halts == 1) {
            g_jit.request_resched(0);
        } else {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clocks.size(), 2u);
    // The first look of the new chain and two more, 50 us apart.
    CHECK(clocks.size() == 2 && clocks[1] - clocks[0] >= 150);
    g_jit.set_idle_hooks({});
}

// TST.W kData+2.L ; BNE.W past the loop ; TST.W kData.L ; BEQ to the first:
// two blocks that wait until another task stores to either word.
constexpr std::initializer_list<u16> kWaitForEither = {0x4A79, 0x0000, 0x4002, 0x6600, 0x000A,
                                                       0x4A79, 0x0000, 0x4000, 0x67EE};

// A loop over two blocks that waits on memory halts as one block does, and
// leaves by either of its branches.
void a_loop_over_two_blocks_that_waits_on_memory_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kWaitForEither);
    r.put16(kData, 0);
    r.put16(kData + 2, 0);
    idle.on_halt = [&] {
        if (idle.halts == 3) {
            r.put16(kData + 2, 1);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 3u);
    CHECK_EQ(idle.wanted & 9u, 9u);
    CHECK_EQ(idle.until, ~0ull);
    CHECK(idle.watch == nullptr);

    r.put16(kData + 2, 0);
    idle.halts = 0;
    idle.on_halt = [&] {
        if (idle.halts == 2) {
            r.put16(kData, 1);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 2u);
    g_jit.set_idle_hooks({});
}

// A loop that counts a register down over two blocks does not halt.
void a_loop_over_two_blocks_that_counts_does_not_halt() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    // SUBQ.L #1,D0 ; BEQ.W past the loop ; TST.W kData.L ; BEQ to the first
    r.program(kCode, {0x5380, 0x6700, 0x000A, 0x4A79, 0x0000, 0x4000, 0x67F2});
    r.put16(kData, 0);
    r.cpu().d[0] = 100000;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(idle.halts.load(), 0u);
    g_jit.set_idle_hooks({});
}

// A loop that stores to memory does not halt: another processor, or DMA, may
// write there while the loop's own store is left out.
void a_loop_that_stores_to_memory_does_not_halt() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    // MOVE.W #1,kData+4.L ; TST.W kData.L ; BEQ to the first
    r.program(kCode, {0x33FC, 0x0001, 0x0000, 0x4004, 0x4A79, 0x0000, 0x4000, 0x67F0});
    r.put16(kData, 0);
    u32 looks = 0;
    idle.on_look = [&] {
        if (++looks == 100) {
            r.put16(kData, 1);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    g_jit.set_idle_hooks({});
}

// The chips behind the interrupt enables at $DFF09A, on the idle host's
// clock. After 200000 writes of the enables the word at kData moves on to
// moved_on, as an interrupt would have it.
struct EnableChips {
    IdleHost* idle = nullptr;
    Rig* rig = nullptr;
    VideoTiming timing{};
    AmigaHardware chips{};
    u32 stores = 0;
    u16 moved_on = 2;
    bool offers_enables = true;
    std::vector<u16> asked;
    u64 answered = 0;

    EnableChips(IdleHost& host, Rig& guest) : idle(&host), rig(&guest) {
        timing.init(&clock, this, VideoStandard::Pal);
        chips.init(timing, &clock, this);
    }

    static EnableChips& of(void* ctx) { return *static_cast<EnableChips*>(ctx); }

    static u64 clock(void* ctx) { return of(ctx).idle->clock; }

    static u32 read(void* ctx, u32 address, u32 bytes) {
        return of(ctx).chips.read(address, bytes);
    }

    static void write(void* ctx, u32 address, u32 bytes, u32 value) {
        EnableChips& c = of(ctx);
        c.chips.write(address, bytes, value);
        if (address == 0xDFF09A && ++c.stores == 200000) {
            c.rig->put16(kData, c.moved_on);
        }
    }

    static bool is_interrupt_enables(void* ctx, u32 address) {
        return of(ctx).offers_enables && address == 0xDFF09A;
    }

    static u64 quiet_until(void* ctx, const u16* values, u32 count) {
        EnableChips& c = of(ctx);
        c.asked.assign(values, values + count);
        c.answered = c.chips.next_timed_request_us(c.timing.at(c.idle->clock), values, count);
        return c.answered;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0x1000000};
        h.is_interrupt_enables = &is_interrupt_enables;
        h.quiet_until = &quiet_until;
        return h;
    }

    void set_enables(u16 value) { chips.write(0xDFF09A, 2, value); }
    u16 enables() { return chips.custom().intena(); }
};

// A game's frame wait in a race: it holds DSKBLK off around a look at how far
// the counter at 0(A3) is ahead of the one at 2(A3).
constexpr std::initializer_list<u16> kRaceWait = {
    0x4E71, 0x4E71, 0x4E71, 0x4E71, 0x4E71,
    0x4E71, 0x4E71, 0x4E71, 0x4E71, 0x4E71,  // ten NOPs
    0x3D7C, 0x0002, 0x009A,                  // MOVE.W #2,$9A(A6)
    0x302B, 0x0000,                          // MOVE.W 0(A3),D0
    0x906B, 0x0002,                          // SUB.W 2(A3),D0
    0xB07C, 0x0002,                          // CMP.W #2,D0
    0x6408,                                  // BCC past the loop
    0x3D7C, 0x8002, 0x009A,                  // MOVE.W #$8002,$9A(A6)
    0x60D0,                                  // BRA to the first
};

// It halts until the next interrupt that comes due by time, as long as the
// enables are such that its turns leave them be.
void a_loop_that_holds_an_interrupt_off_a_while_halts() {
    Rig r;
    IdleHost idle;
    EnableChips chips(idle, r);
    CHECK(g_jit.set_hardware(chips.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    r.program(kCode, kRaceWait);
    r.cpu().a[3] = kData;
    r.cpu().a[6] = 0xDFF000;
    r.put16(kData, 1);
    r.put16(kData + 2, 0);
    chips.set_enables(0xC022);  // INTEN, VERTB and DSKBLK
    chips.chips.custom().take_vertical_blank(chips.timing.at(idle.clock).frames);
    std::vector<u64> untils;
    idle.on_halt = [&] {
        untils.push_back(idle.until);
        CHECK_EQ(chips.enables(), 0x4022u);
        if (idle.halts == 2) {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 2u);
    CHECK(chips.asked == (std::vector<u16>{0x0002, 0x8002}));
    CHECK(untils.size() == 2 && untils[1] == chips.answered);
    CHECK_EQ(chips.answered, chips.timing.next_frame_us(0));
    CHECK_EQ(r.cpu().d[0] & 0xFFFF, 2u);

    // Another task turns the vertical blank off: the next halt knows.
    r.put16(kData, 1);
    idle.halts = 0;
    untils.clear();
    idle.on_halt = [&] {
        untils.push_back(idle.until);
        if (idle.halts == 1) {
            chips.set_enables(0x0020);
        } else {
            r.put16(kData, 2);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK(untils.size() == 2 && untils[1] == ~0ull);

    // Without the hardware's word on the enables it does not halt.
    chips.offers_enables = false;
    chips.stores = 0;
    idle.halts = 0;
    idle.on_halt = nullptr;
    r.put16(kData, 1);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK(chips.stores >= 200000);
    g_jit.set_idle_hooks({});
}

// A loop that opens interrupts for one look and closes them again does not
// halt: halted with them closed it would never take the one it waits for.
void a_loop_that_opens_interrupts_for_a_while_does_not_halt() {
    Rig r;
    IdleHost idle;
    EnableChips chips(idle, r);
    chips.moved_on = 1;
    CHECK(g_jit.set_hardware(chips.hooks()));
    g_jit.set_idle_hooks(idle.hooks());
    // MOVE.W #$C000,$DFF09A.L ; TST.W kData.L ; BNE past the loop ;
    // MOVE.W #$4000,$DFF09A.L ; BRA to the first
    r.program(kCode, {0x33FC, 0xC000, 0x00DF, 0xF09A, 0x4A79, 0x0000, 0x4000, 0x660A, 0x33FC,
                      0x4000, 0x00DF, 0xF09A, 0x60E6});
    r.put16(kData, 0);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK(chips.stores >= 200000);
    g_jit.set_idle_hooks({});
}

// A game's wait in its menu: two looks at two words, over two blocks.
void a_menu_wait_over_two_words_halts() {
    Rig r;
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    // TST.W 2(A3) ; BNE.W past the loop ; TST.W 0(A3) ; BEQ to the first
    r.program(kCode, {0x4A6B, 0x0002, 0x6600, 0x0008, 0x4A6B, 0x0000, 0x67F2});
    r.cpu().a[3] = kData;
    r.put16(kData, 0);
    r.put16(kData + 2, 0);
    idle.on_halt = [&] {
        if (idle.halts == 3) {
            r.put16(kData, 1);
        }
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 3u);
    CHECK_EQ(idle.until, ~0ull);
    g_jit.set_idle_hooks({});
}

// A processor that never halts does not look at whether to.
void a_processor_that_never_halts_does_not_try() {
    Rig r;
    IdleHost idle;
    SteppingBeam beam;
    beam.idle = &idle;
    CHECK(g_jit.set_hardware(beam.hooks()));
    Jit::IdleHooks hooks = idle.hooks();
    hooks.may_halt = [](void*) { return false; };
    g_jit.set_idle_hooks(hooks);
    // CMPI.B #200,$DFF006 ; BNE to it
    r.program(kCode, {0x0C39, 0x00C8, 0x00DF, 0xF006, 0x66F6});
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(idle.halts.load(), 0u);
    CHECK_EQ(idle.clock.load(), 0u);
    CHECK_EQ(beam.asked, 0u);
    g_jit.set_idle_hooks({});
}

// An event posted to a processor that halts in a loop wakes it, and only it.
void an_event_wakes_a_processor_that_halts() {
    Rig r;
    SharedHost h(r.m);
    IdleHost idle;
    g_jit.set_idle_hooks(idle.hooks());
    SharedTask task(1);
    task.cpu.a[7] = kStack;
    r.program(kCode, kWaitForData);
    r.put16(kData, 0);
    std::atomic<bool> halting{false};
    std::atomic<bool> done{false};
    std::atomic<u32> late{0};
    // Each halt lasts until an event the run wants, a wake, or the end of
    // the test; a real one also ends at the next timer interrupt.
    idle.on_halt = [&] {
        const u32 woken = idle.wakes[1];
        halting = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while ((__atomic_load_n(idle.events, __ATOMIC_ACQUIRE) & idle.wanted) == 0 &&
               idle.wakes[1] == woken && !done) {
            if (std::chrono::steady_clock::now() > deadline) {
                ++late;
                break;
            }
            std::this_thread::yield();
        }
        halting = false;
    };
    ExitReason why = ExitReason::None;
    std::thread thread([&] { why = h.run(task, kCode, ~0ull); });
    wait_until([&] { return halting.load(); });
    g_jit.request_resched(1);
    wait_until([&] { return !halting.load(); });
    CHECK_EQ(idle.wakes[1].load(), 1u);
    CHECK_EQ(idle.wakes[0].load(), 0u);
    // It goes back to waiting, and on once the memory holds 2.
    wait_until([&] { return idle.halts >= 2; });
    r.put16(kData, 2);
    done = true;
    thread.join();
    CHECK_EQ(why, ExitReason::Halt);
    CHECK_EQ(late.load(), 0u);
    CHECK_EQ(h.wrong.load(), 0u);
    g_jit.set_idle_hooks({});
}

constexpr u32 kTraceCounter = 0x5000;
constexpr u32 kTraceLastPc = 0x5004;
constexpr u32 kTraceSeen = 0x5008;
constexpr u32 kTraceTrapCount = 0x5010;

// Delivers guest exceptions through the vector table and records what was
// stacked, as exec's hook does for the program that owns the machine.
struct TraceLog {
    Rig* r = nullptr;
    std::vector<u32> vectors;
    std::vector<u32> pcs;
    std::vector<u16> srs;
    std::vector<u32> insns;

    static bool deliver(void* ctx) {
        TraceLog& log = *static_cast<TraceLog*>(ctx);
        CpuState& cpu = log.r->cpu();
        const u32 handler = log.r->get32(cpu.trap_number * 4);
        if (handler == 0) {
            return false;
        }
        log.vectors.push_back(cpu.trap_number);
        log.pcs.push_back(cpu.pc);
        log.srs.push_back(cpu.sr);
        log.insns.push_back(cpu.insn_pc);
        const ExceptionFrame frame = exception_frame(CpuModel::M68000, cpu.sr, cpu.pc,
                                                     cpu.trap_number, cpu.insn_pc);
        const u32 sp = cpu.a[7] - frame.bytes;
        for (u32 i = 0; i < frame.bytes; ++i) {
            log.r->put8(sp + i, frame.data[i]);
        }
        cpu.a[7] = sp;
        cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0x8000u);
        cpu.pc = handler;
        return true;
    }
};

void trace_follows_each_instruction_while_t_is_set() {
    Rig r;
    TraceLog log;
    log.r = &r;
    // ADDQ.L #1,(kTraceCounter).L ; MOVE.L 2(A7),(kTraceLastPc).L ; RTE
    const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x23EF, 0x0002, 0x0000,
                                 kTraceLastPc, 0x4E73});
    r.put32(9 * 4, handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    const u32 at = kCode;
    // ORI.W #$8000,SR ; NOP ; NOP ; MOVEQ #3,D0 ; JMP $400.W
    r.program(at, {0x007C, 0x8000, 0x4E71, 0x4E71, 0x7003});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 3u);
    CHECK_EQ(r.get32(kTraceCounter), 4u);
    CHECK_EQ(r.get32(kTraceLastPc), kHaltStub);
    const u32 want[] = {at + 6, at + 8, at + 10, kHaltStub};
    CHECK_EQ(log.vectors.size(), 4u);
    for (usize i = 0; i < 4; ++i) {
        CHECK_EQ(log.vectors[i], 9u);
        CHECK_EQ(log.pcs[i], want[i]);
        CHECK((log.srs[i] & 0x8000u) != 0u);
    }
    g_jit.set_exception_hook(nullptr, nullptr);
}

void a_trace_handler_that_clears_t_in_its_frame_ends_tracing() {
    Rig r;
    TraceLog log;
    log.r = &r;
    // ADDQ.L #1,(kTraceCounter).L ; ANDI.W #$7FFF,(A7) ; RTE
    const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x0257, 0x7FFF, 0x4E73});
    r.put32(9 * 4, handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    const u32 at = kCode;
    r.program(at, {0x007C, 0x8000, 0x4E71, 0x4E71, 0x7003});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(log.vectors.size(), 1u);
    CHECK_EQ(log.pcs[0], at + 6);
    CHECK_EQ(r.get32(kTraceCounter), 1u);
    CHECK_EQ(r.cpu().d[0], 3u);
    g_jit.set_exception_hook(nullptr, nullptr);
}

void a_trap_with_t_set_is_traced_after_the_trap_handler_is_entered() {
    Rig r;
    TraceLog log;
    log.r = &r;
    // ADDQ.L #1,(kTraceCounter).L ; MOVE.L D2,(kTraceSeen).L ;
    // MOVE.L 2(A7),(kTraceLastPc).L ; RTE
    const u32 trace_handler = r.place({
        0x52B9, 0x0000, kTraceCounter, 0x23C2, 0x0000, kTraceSeen,
        0x23EF, 0x0002, 0x0000, kTraceLastPc, 0x4E73});
    // MOVEQ #7,D2 ; ADDQ.L #1,(kTraceTrapCount).L ; ANDI.W #$7FFF,(A7) ; RTE
    const u32 trap_handler = r.place({
        0x7407, 0x52B9, 0x0000, kTraceTrapCount, 0x0257, 0x7FFF, 0x4E73});
    r.put32(9 * 4, trace_handler);
    r.put32(32 * 4, trap_handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    const u32 at = kCode;
    // ORI.W #$8000,SR ; TRAP #0 ; MOVEQ #5,D0 ; JMP $400.W
    r.program(at, {0x007C, 0x8000, 0x4E40, 0x7005});
    r.cpu().sr = 0x2700;
    r.cpu().d[2] = 0;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(log.vectors.size(), 2u);
    CHECK_EQ(log.vectors[0], 32u);
    CHECK_EQ(log.vectors[1], 9u);
    CHECK_EQ(log.pcs[0], at + 6);
    CHECK_EQ(log.pcs[1], trap_handler);
    CHECK_EQ(log.insns[1], at + 4);
    CHECK_EQ(log.srs[1] & 0x8000u, 0u);
    CHECK_EQ(log.srs[1] & 0x2000u, 0x2000u);
    CHECK_EQ(r.get32(kTraceCounter), 1u);
    CHECK_EQ(r.get32(kTraceLastPc), trap_handler);
    CHECK_EQ(r.get32(kTraceSeen), 0u);
    CHECK_EQ(r.get32(kTraceTrapCount), 1u);
    CHECK_EQ(r.cpu().d[2], 7u);
    CHECK_EQ(r.cpu().d[0], 5u);
    g_jit.set_exception_hook(nullptr, nullptr);
}

struct InterruptLog {
    Rig* r = nullptr;
    u32 handler = 0;
    u32 calls = 0;
    u32 pc = 0;
    u16 sr = 0;

    static void enter(void* ctx) {
        InterruptLog& e = *static_cast<InterruptLog*>(ctx);
        CpuState& cpu = e.r->cpu();
        ++e.calls;
        e.pc = cpu.pc;
        e.sr = cpu.sr;
        cpu.a[7] -= 6;
        e.r->put16(cpu.a[7], cpu.sr);
        e.r->put32(cpu.a[7] + 2, cpu.pc);
        cpu.sr = static_cast<u16>(0x2600 | (cpu.sr & 0xFF));
        cpu.pc = e.handler;
    }
};

void native_raises_interrupt(void*, Machine& m) {
    m.jit->raise_interrupt(0);
}

void a_pending_interrupt_is_taken_after_the_trace_exception() {
    Rig r;
    TraceLog log;
    log.r = &r;
    const u32 trace_handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x4E73});
    r.put32(9 * 4, trace_handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    InterruptLog inter{&r, r.place({0x7409, 0x4E73})};  // MOVEQ #9,D2 ; RTE
    g_jit.set_interrupt_hook(InterruptLog::enter, &inter);
    const u16 id = g_jit.add_native(native_raises_interrupt, nullptr, "interrupt");
    r.program(kCode, {static_cast<u16>(0xA000 | id)});
    r.cpu().sr = 0xA700;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(inter.calls, 1u);
    CHECK_EQ(inter.pc, trace_handler);
    CHECK_EQ(inter.sr, 0x2700u);
    CHECK_EQ(log.vectors.size(), 2u);
    CHECK_EQ(log.pcs[0], kCode + 2);
    CHECK_EQ(log.insns[0], kCode);
    CHECK_EQ(r.get32(kTraceCounter), 2u);
    CHECK_EQ(r.cpu().d[2], 9u);
    g_jit.set_interrupt_hook(nullptr, nullptr);
    g_jit.set_exception_hook(nullptr, nullptr);
}

void clearing_t_is_traced_and_setting_it_is_not() {
    {
        Rig r;
        TraceLog log;
        log.r = &r;
        const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x4E73});
        r.put32(9 * 4, handler);
        g_jit.set_exception_hook(TraceLog::deliver, &log);
        const u32 at = kCode;
        r.program(at, {0x027C, 0x7FFF});  // ANDI.W #$7FFF,SR
        r.cpu().sr = 0xA700;
        CHECK_EQ(r.go(at), ExitReason::Halt);
        CHECK_EQ(log.vectors.size(), 1u);
        CHECK_EQ(log.pcs[0], at + 4);
        CHECK_EQ(log.srs[0] & 0x8000u, 0u);
        CHECK_EQ(r.cpu().sr, 0x2700u);
        g_jit.set_exception_hook(nullptr, nullptr);
    }
    {
        Rig r;
        TraceLog log;
        log.r = &r;
        const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x4E73});
        r.put32(9 * 4, handler);
        g_jit.set_exception_hook(TraceLog::deliver, &log);
        const u32 at = kCode;
        r.program(at, {0x007C, 0x8000, 0x4E71});  // ORI.W #$8000,SR ; NOP
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(at), ExitReason::Halt);
        CHECK_EQ(log.vectors.size(), 2u);
        CHECK_EQ(log.pcs[0], at + 6);
        CHECK_EQ(log.pcs[1], kHaltStub);
        g_jit.set_exception_hook(nullptr, nullptr);
    }
}

void a_traced_store_that_changes_the_next_instruction_is_seen() {
    Rig r;
    CHECK(g_jit.set_code_watch(&g_code_marks));
    TraceLog log;
    log.r = &r;
    const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x4E73});
    r.put32(9 * 4, handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    const u32 at = kCode;
    const u32 loop = at + 4;
    const u32 target = at + 12;
    // ORI.W #$8000,SR ; ADDQ.W #2,(target).L ; NOP ; MOVEQ #1,D0 ;
    // DBF D1,loop ; JMP $400.W
    r.program(at, {
        0x007C, 0x8000,
        0x5479, static_cast<u16>(target >> 16), static_cast<u16>(target),
        0x4E71,
        0x7001,
        0x51C9, static_cast<u16>(loop - (at + 16))});
    r.cpu().sr = 0x2700;
    r.cpu().d[1] = 1;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 5u);
    CHECK_EQ(r.get32(kTraceCounter), 9u);
    CHECK_EQ(log.vectors.size(), 9u);
    g_jit.set_exception_hook(nullptr, nullptr);
}

void a_block_cached_while_t_was_clear_is_single_stepped_when_t_is_set() {
    Rig r;
    TraceLog log;
    log.r = &r;
    const u32 handler = r.place({0x52B9, 0x0000, kTraceCounter, 0x23EF, 0x0002, 0x0000,
                                 kTraceLastPc, 0x4E73});
    r.put32(9 * 4, handler);
    g_jit.set_exception_hook(TraceLog::deliver, &log);
    const u32 at = kCode;
    r.program(at, {0x7001, 0x4E71});  // MOVEQ #1,D0 ; NOP
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(log.vectors.size(), 0u);
    r.cpu().sr = 0xA700;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(log.vectors.size(), 3u);
    const u32 want[] = {at + 2, at + 4, kHaltStub};
    for (usize i = 0; i < 3; ++i) {
        CHECK_EQ(log.pcs[i], want[i]);
        CHECK_EQ(log.srs[i] & 0x8000u, 0x8000u);
    }
    CHECK_EQ(r.get32(kTraceCounter), 3u);
    CHECK_EQ(r.get32(kTraceLastPc), kHaltStub);
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(at), ExitReason::Halt);
    CHECK_EQ(log.vectors.size(), 3u);
    g_jit.set_exception_hook(nullptr, nullptr);
}

// What a translator does for one processor, and for the one task of a
// translator that several processors share.
void translator_tests() {
    moveq_addq_move_and_halt();
    add_word_sets_zero_carry_and_extend();
    dbf_loop_counts_down();
    jsr_and_rts();
    movem_round_trip();
    hardware_takes_the_accesses_of_its_range();
    a_write_outside_memory_may_be_lost();
    bus_and_address_errors();
    endless_loop_runs_out_of_budget();
    blocks_entered_counts_each_block();
    a_run_of_blocks_matches_them_one_by_one();
    natives_are_called_by_their_aline_opcode();
    a_native_can_go_on_elsewhere();
    flush_drops_translations();
    code_region_accessors_report_used_and_total();
    small_region_flushes_and_completes();
    call_guest_returns_through_the_stub();
    addressing_modes_read();
    addressing_modes_write();
    moves_set_flags_and_keep_upper_bits();
    lea_pea_and_friends();
    arithmetic_flags_match_the_reference();
    arithmetic_with_other_operands();
    logic_with_other_operands();
    shifts_match_the_reference();
    bit_operations();
    movem_forms();
    link_and_unlink();
    conditions();
    jumps_and_returns();
    exits_and_privilege();
    stop_loads_sr_and_waits();
    status_register_moves();
    banked_stacks_switch_where_s_is_cleared();
    trace_follows_each_instruction_while_t_is_set();
    a_trace_handler_that_clears_t_in_its_frame_ends_tracing();
    a_trap_with_t_set_is_traced_after_the_trap_handler_is_entered();
    a_pending_interrupt_is_taken_after_the_trace_exception();
    clearing_t_is_traced_and_setting_it_is_not();
    a_traced_store_that_changes_the_next_instruction_is_seen();
    a_block_cached_while_t_was_clear_is_single_stepped_when_t_is_set();
    bcd_matches_the_reference();
    rotates_through_x();
    divides_match_the_reference();
    check_bounds();
    test_and_set();
    test_and_set_memory_modes();
    bit_changes_memory_modes();
    move_peripheral();
    block_limit_hook();
    address_mask_hook();
    a_store_to_code_drops_the_blocks();
    a_cache_clear_over_unchanged_code_keeps_every_block();
    a_cache_clear_over_changed_code_drops_only_that_block();
    a_store_beside_code_keeps_the_blocks();
    a_store_to_code_keeps_the_other_blocks();
    a_block_patched_repeatedly_runs_each_patch();
    a_store_reaching_code_with_its_last_byte_drops_the_blocks();
    a_store_ahead_in_its_block_takes_effect();
    a_store_after_the_next_opcode_runs_the_new_word();
    a_store_to_the_next_opcode_runs_the_old_word();
    a_store_to_the_next_opcode_keeps_a_longer_old_instruction();
    a_byte_store_to_the_next_opcode_runs_the_old_word();
    a_reported_host_write_drops_the_blocks();
    a_dropped_block_leaves_its_other_words_unwatched();
    code_written_while_it_is_translated_runs_as_stored();
    a_block_kept_beside_a_dropped_one_sees_stores_meanwhile();
    a_store_below_the_code_limit_drops_the_blocks();
    a_store_above_the_code_limit_keeps_the_blocks();
    data_above_the_code_limit_is_memory();
    a_jump_above_the_code_limit_faults();
    memory_written_above_the_code_limit_does_nothing();
    run_state_save_and_restore();
}

// Each processor adds one to a counter over and over with CAS.L, going round
// again when another got there first. No count is lost.
void cas_counts_between_processors() {
    constexpr u32 kRounds = 20000;
    constexpr u32 kCounter = 0x4100;
    Rig r;
    // MOVE.L (A0),D1 ; loop: MOVE.L D1,D2 ; ADDQ.L #1,D2 ; CAS.L D1,D2,(A0) ;
    // BNE.S loop ; DBF D0,loop
    r.program(kCode, {0x2210, 0x2401, 0x5282, 0x0ED0, 0x0081, 0x66F6, 0x51C8, 0xFFF4});
    std::vector<std::unique_ptr<Processor>> processors;
    for (u32 i = 0; i < kProcessors; ++i) {
        processors.push_back(std::make_unique<Processor>(r.m.mem));
        processors.back()->jit->set_cpu_model(CpuModel::M68020);
        processors.back()->m.cpu.a[0] = kCounter;
        processors.back()->m.cpu.d[0] = kRounds - 1;
    }
    run_together(processors);
    for (auto& p : processors) {
        CHECK_EQ(p->m.cpu.exit, ExitReason::Halt);
    }
    CHECK_EQ(r.get32(kCounter), kProcessors * kRounds);
}

// The forms that pause the others, on processors that share one translator: a
// CAS.L at an odd address, and CAS2.L adding to two counters at once.
void paused_cas_counts_between_processors() {
    constexpr u32 kRounds = 2000;
    constexpr u32 kFirst = 0x4100;
    constexpr u32 kSecond = 0x4200;
    for (const bool pair : {false, true}) {
        Rig r;
        g_jit.set_cpu_model(CpuModel::M68020);
        SharedHost h(r.m);
        const u32 first = pair ? kFirst : kFirst + 1;
        if (pair) {
            // MOVE.L (A0),D1 ; MOVE.L (A1),D2 ; loop: MOVE.L D1,D3 ;
            // ADDQ.L #1,D3 ; MOVE.L D2,D4 ; ADDQ.L #1,D4 ;
            // CAS2.L D1:D2,D3:D4,(A0):(A1) ; BNE.S loop ; DBF D0,loop
            r.program(kCode, {0x2210, 0x2411, 0x2601, 0x5283, 0x2802, 0x5284, 0x0EFC, 0x80C1,
                              0x9102, 0x66F0, 0x51C8, 0xFFEE});
        } else {
            r.program(kCode, {0x2210, 0x2401, 0x5282, 0x0ED0, 0x0081, 0x66F6, 0x51C8, 0xFFF4});
        }
        std::vector<std::unique_ptr<SharedTask>> tasks;
        for (u32 i = 0; i < 3; ++i) {
            tasks.push_back(std::make_unique<SharedTask>(i));
            tasks.back()->cpu = r.m.cpu;
            tasks.back()->cpu.a[0] = first;
            tasks.back()->cpu.a[1] = kSecond;
            tasks.back()->cpu.d[0] = kRounds - 1;
        }
        std::vector<std::thread> threads;
        for (auto& task : tasks) {
            threads.emplace_back([&h, &task] { h.run(*task, kCode); });
        }
        for (std::thread& t : threads) {
            t.join();
        }
        for (auto& task : tasks) {
            CHECK_EQ(task->cpu.exit, ExitReason::Halt);
        }
        CHECK_EQ(r.get32(first), 3 * kRounds);
        if (pair) {
            CHECK_EQ(r.get32(kSecond), 3 * kRounds);
        }
        CHECK_EQ(h.wrong.load(), 0u);
    }
}

}

int main() {
    translator_tests();
    the_drop_counters_count_a_cache_clear();
    a_cache_clear_over_a_changed_block_flushes_nothing_by_movec_on_a_68020();
    cas_counts_between_processors();
    paused_cas_counts_between_processors();
    test_and_set_locks_between_processors();
    bit_changes_lock_between_processors();
    bit_changes_of_one_byte_between_processors();
    translated_stores_are_never_seen_in_parts();
    init_refuses_bad_setups();
    preempt_hook_runs_only_at_depth_one();
    a_run_opened_by_a_block_of_an_open_run_is_preempted();
    one_processor_calls_the_hook_once_for_each_chain();
    an_interrupt_enters_its_handler_before_the_next_block();
    a_chain_ends_at_the_permit_the_hook_asked_for();
    events_end_a_chain_of_one_processor();
    a_chain_of_one_processor_shows_its_registers();
    a_loop_that_waits_on_memory_halts();
    a_loop_that_waits_on_a_pc_relative_byte_halts();
    only_waits_with_an_unlimited_budget_halt();
    every_loop_of_a_game_that_waits_in_many_places_halts();
    a_loop_that_waits_on_the_beam_halts_while_the_hardware_says();
    a_loop_that_waits_on_a_hardware_word_halts();
    a_loop_that_calls_a_routine_halts();
    a_loop_whose_routine_stores_does_not_halt();
    a_change_while_the_hardware_is_asked_keeps_the_loop_from_halting();
    a_change_wakes_a_processor_that_halts_on_hardware();
    a_longer_loop_that_reads_a_hardware_register_halts();
    a_counted_wait_halts_and_counts_down_by_time();
    a_counted_wait_times_out_in_the_processors_time();
    a_counted_wait_on_a_68020_halts_and_counts_down_by_time();
    a_counted_wait_on_a_68020_times_out_in_the_processors_time();
    a_counted_wait_does_not_halt_without_a_clock();
    a_counted_loop_on_memory_alone_spins_then_halts_to_the_counters_end();
    a_longer_loop_with_two_hardware_reads_does_not_halt();
    a_branch_to_itself_halts_until_its_next_interrupt();
    an_interrupt_due_now_keeps_a_branch_to_itself_from_halting();
    a_loop_whose_code_changes_while_it_halts_runs_the_new_code();
    a_cache_clear_keeps_a_wait_loop_that_halts();
    a_cache_clear_over_a_changed_wait_loop_runs_the_new_code();
    a_cache_clear_wakes_another_processor_halted_in_a_changed_wait_loop();
    a_change_before_a_halt_keeps_the_processor_from_halting();
    a_change_of_the_hardware_wakes_a_processor_that_halts();
    code_written_just_before_a_halt_is_seen_by_the_halt();
    wait_loops_that_are_gone_make_room_for_new_ones();
    a_loop_spins_again_in_a_new_chain();
    a_loop_over_two_blocks_that_waits_on_memory_halts();
    a_loop_over_two_blocks_that_counts_does_not_halt();
    a_loop_that_stores_to_memory_does_not_halt();
    a_loop_that_holds_an_interrupt_off_a_while_halts();
    a_loop_that_opens_interrupts_for_a_while_does_not_halt();
    a_menu_wait_over_two_words_halts();
    a_processor_that_never_halts_does_not_try();

    g_rigs_are_shared = true;
    translator_tests();
    // Again with a window over the data the tests work on.
    g_rig_window = kData;
    translator_tests();
    g_rig_window = 0;
    g_rigs_are_shared = false;

    the_window_is_read_at_every_offset_and_size();
    the_window_is_written_at_every_offset_and_size();
    the_window_behaves_as_memory_does();
    an_inline_forbid_or_disable_takes_effect_at_once();
    a_store_that_may_reach_a_nest_count_ends_its_block();
    a_store_to_the_window_is_reported_whatever_ends_the_chain();
    a_run_inside_a_native_reaches_the_shared_bytes();
    each_processor_sees_its_own_window(false);
    each_processor_sees_its_own_window(true);
    a_window_must_be_reachable_and_reported();
    the_window_goes_with_its_host();

    a_host_lacking_a_function_is_refused();
    init_gives_the_translator_back_to_one_processor();
    cached_blocks_take_no_lock();
    a_task_that_may_not_release_keeps_the_lock();
    only_an_outermost_run_lets_the_lock_go();
    an_open_inner_run_lets_the_lock_go_and_is_preempted();
    the_budget_and_faults_end_a_chain();
    events_reach_the_processor_they_are_for();
    a_chain_shows_its_registers();
    a_chain_that_keeps_the_lock_shows_its_processor_its_registers();
    a_stop_asked_for_before_a_chain_lets_one_block_run();
    a_stop_or_a_removal_from_outside_ends_the_run();
    each_processor_serializes_once_for_new_code();
    a_chain_serializes_before_it_enters_newer_code();
    attention_raised_before_the_host_reaches_the_processors();
    a_flush_waits_for_a_processor_in_translated_code();
    a_task_in_a_chain_is_in_translated_code_until_it_leaves();
    a_cache_clear_with_several_processors();
    a_task_goes_on_whichever_processor_it_is_moved_to();
    events_cross_to_processors_in_translated_code();
    a_pause_holds_every_processor_out_of_translated_code();
    a_pause_names_the_processors_that_do_not_leave();
    a_pause_counts_no_time_it_did_not_see_pass();
    a_pause_without_a_clock_or_a_report_waits_on();
    an_owner_runs_alone_between_its_holds();
    processors_run_while_the_code_is_flushed(1 << 20, 64, 400);
    processors_run_while_the_code_is_flushed(1 << 20, 2, 400);
    processors_run_while_the_code_is_flushed(4096, 64, 100);
    a_block_is_translated_once_for_all_processors();
    an_event_wakes_a_processor_that_halts();
    return check::finish("test_m68k_jit");
}
