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

#include "device_common.hpp"
#include "exec.hpp"

#include "../../address_map.hpp"
#include "../../m68k/frame.hpp"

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

namespace exec_detail {

inline constexpr u32 kGuestCallBlocks = 1u << 24;
// Calls into 68000 code nested in one another, at most. A level takes
// from under 1 KiB (a BOOPSI class) to about 5 KiB (a command or script
// inside another) of the host stack, so this count alone does not keep a
// task's stack from running out: each nested run also needs the host
// stack the Jit's probe reports to have Jit::kNestedRunStackBytes left.
inline constexpr u32 kMaxCallDepth = 12;
inline constexpr u32 kMaxLoadDepth = 3;
// How long a task waits at a time for another to load a provided library.
inline constexpr u64 kProviderWaitUs = 1000;
inline constexpr u32 kMaxListNodes = 1u << 20;
inline constexpr u32 kMaxName = 256;
inline constexpr u32 kMaxQueued = 4096;
inline constexpr u32 kIntVertb = 5;
inline constexpr u32 kMaxMemLists = 4096;
// The highest address, plus one, that a 24-bit program reaches.
inline constexpr u32 kHeaderReach = 0x1000000;

constexpr u32 round8(u32 v) {
    return (v + 7) & ~7u;
}

// Ends the run unless it has ended already.
inline void end_run(Machine& m, ExitReason why) {
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.exit = why;
    }
}

inline void put_string(Bus& b, u32 at, const char* s) {
    for (u32 i = 0;; ++i) {
        b.w8(at + i, static_cast<u8>(s[i]));
        if (s[i] == '\0') {
            return;
        }
    }
}

inline void new_list(Bus& b, u32 list, u8 type) {
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
    b.w8(list + LH_TYPE, type);
}

// --- lists ---------------------------------------------------------------

inline void add_tail(Bus& b, u32 list, u32 node) {
    const u32 last = b.r32(list + LH_TAILPRED);
    b.w32(node + LN_SUCC, list + LH_TAIL);
    b.w32(node + LN_PRED, last);
    b.w32(last + LN_SUCC, node);
    b.w32(list + LH_TAILPRED, node);
}

inline void remove(Bus& b, u32 node) {
    const u32 succ = b.r32(node + LN_SUCC);
    const u32 pred = b.r32(node + LN_PRED);
    b.w32(pred + LN_SUCC, succ);
    b.w32(succ + LN_PRED, pred);
}

inline void log_endless_list(u32 list) {
    LogLine().text("exec: list at ").hex(list).text(" has no end").send();
}

// Inserts node before the first node of lower priority.
inline void enqueue(Bus& b, u32 list, u32 node) {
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
inline bool same_name_text(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

inline u32 find_name(Bus& b, u32 start, const char* name) {
    return find_node(b, start, [&](u32 node_name) { return b.equals(node_name, name); });
}

// --- 68000 calls ---------------------------------------------------------

inline bool host_stack_short(const Machine& m) {
    return m.jit != nullptr && m.jit->host_stack_short();
}

inline void log_too_deep(bool by_count) {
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
    bool run(u32 entry, u64 blocks = kGuestCallBlocks) {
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
        const ExitReason why = bus_.machine().jit->call_guest(entry, blocks);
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

inline void read_task_name(Machine& m, u32 task_addr, char (&out)[kMaxName]) {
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

    static void unimplemented(void* ctx, Machine& m);
    static void lib_open(void*, Machine& m);
    static void lib_close(void*, Machine& m);

    static void lib_null(void*, Machine& m) { native::set_result(m, 0); }

    static void get_cc(void*, Machine& m);
    static void set_sr(void*, Machine& m);
    static void debug(void*, Machine& m);
    static void supervisor(void* ctx, Machine& m);
    static void super_state(void* ctx, Machine& m);
    static void user_state(void* ctx, Machine& m);
    static void stack_swap(void* ctx, Machine& m);

    // --- memory ----------------------------------------------------------

    static void alloc_mem(void* ctx, Machine& m);

    static void free_mem(void* ctx, Machine& m) { of(ctx).free(m.cpu.a[1], m.cpu.d[0]); }

    static void allocate(void* ctx, Machine& m);
    static void deallocate(void* ctx, Machine& m);
    static void alloc_abs(void* ctx, Machine& m);
    static void alloc_entry(void* ctx, Machine& m);

    static void free_entry(void* ctx, Machine& m) { of(ctx).free_entry_body(m.cpu.a[0]); }

    static void avail_mem(void* ctx, Machine& m);
    static void type_of_mem(void* ctx, Machine& m);
    static void alloc_vec(void* ctx, Machine& m);

    // The low memory handlers: the list's node at the address node, 0 when
    // it is not on ex_MemHandlers; taking one off; and the natives.
    static u32 find_mem_handler(Exec& e, Bus& b, u32 node);
    static void unlink_mem_handler(Exec& e, u32 node);
    static void add_mem_handler(void* ctx, Machine& m);
    static void rem_mem_handler(void* ctx, Machine& m);

    // After AllocMem or AllocVec failed for 68000 code: runs the low memory
    // handlers and tries retry again after each that may have freed memory.
    // The block a try gave, 0 when none did or the handlers could not run.
    static u32 alloc_after_handlers(Exec& e, u32 bytes, u32 flags,
                                    u32 (*retry)(Exec&, u32, u32));
    // Calls the handler at node until it stops asking to try again. False
    // when the run ended in it; block is what a try after it gave.
    static bool run_mem_handler(Exec& e, Bus& b, u32 node, u32 bytes, u32 flags,
                                u32 (*retry)(Exec&, u32, u32), u32& block);

    static void free_vec(void* ctx, Machine& m) { of(ctx).free_vec_body(m.cpu.a[1]); }

    static void create_pool(void* ctx, Machine& m);

    static void delete_pool(void* ctx, Machine& m) { of(ctx).delete_pool_body(m.cpu.a[0]); }

    static void alloc_pooled(void* ctx, Machine& m);
    static void free_pooled(void* ctx, Machine& m);
    static void copy_mem(void*, Machine& m);

    static void cache_clear(void*, Machine& m) { m.jit->cache_cleared(); }

    // The processor's caches are the host's, which keeps them coherent with
    // DMA: the address is the one to give the hardware, the whole length
    // can go at once, and after the DMA there is nothing to flush.
    static void cache_pre_dma(void*, Machine& m) { native::set_result(m, m.cpu.a[0]); }
    static void cache_post_dma(void*, Machine&) {}

    static void cache_control(void* ctx, Machine& m);
    static void cold_reboot(void* ctx, Machine& m);
    static void add_mem_list_lvo(void* ctx, Machine& m);
    static void sum_kick_data(void* ctx, Machine& m);

    // --- lists -----------------------------------------------------------

    static void insert_node(void*, Machine& m);
    static void add_head_node(void*, Machine& m);
    static void add_tail_node(void*, Machine& m);
    static void new_min_list(void*, Machine& m);
    static void remove_node(void*, Machine& m);

    // --- resources -------------------------------------------------------

    static void add_resource_lvo(void* ctx, Machine& m);
    static void rem_resource_lvo(void*, Machine& m);
    static void open_resource_lvo(void* ctx, Machine& m);
    static void rem_head_node(void*, Machine& m);
    static void rem_tail_node(void*, Machine& m);
    static void set_int_vector(void* ctx, Machine& m);
    static void add_int_server(void* ctx, Machine& m);
    static void rem_int_server(void* ctx, Machine& m);
    static void cause(void* ctx, Machine& m);
    static void enqueue_node(void*, Machine& m);
    static void find_name_node(void*, Machine& m);

    // Private memory, exec 60.1 (exec_private.cpp).
    static void alloc_private(void* ctx, Machine& m);
    static void free_private(void* ctx, Machine& m);
    static void create_private_store(void* ctx, Machine& m);
    static void delete_private_store(void* ctx, Machine& m);
    static void map_private(void* ctx, Machine& m);
    static void unmap_private(void* ctx, Machine& m);
    static void private_info(void* ctx, Machine& m);
    // Whether an I/O request names a private buffer, which no device may
    // be given.
    static bool private_buffer(Exec& e, Bus& b, u32 io);

    // --- tasks and signals -----------------------------------------------

    static void preempt_hook(void* ctx) { of(ctx).maybe_preempt(); }
    static void attention_hook(void* ctx) { of(ctx).run_rescue(); }

    static ExitReason exit_of_vector(u32 vector);

    // The model exec takes its exceptions as.
    static CpuModel exception_model(const Machine& m) {
        return m.jit != nullptr ? m.jit->cpu_model() : CpuModel::M68000;
    }

    // Where the vector table lies: at vbr from the 68020 on, at 0 on a 68000.
    static u32 vector_table(const Machine& m) {
        return m68k::from_68020(exception_model(m)) ? m.jit->control().vbr : 0;
    }

    // Writes the frame at the address.
    static void stack_frame(Bus& b, u32 at, const m68k::ExceptionFrame& frame) {
        for (u32 i = 0; i < frame.bytes; ++i) {
            b.w8(at + i, frame.data[i]);
        }
    }

    static bool machine_exception(Exec& e, Machine& m);
    static bool exception_hook(void* ctx);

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
    static void no_answer_hook(void* ctx, const CoreSet& cores) {
        const TaskHost& host = of(ctx).task_host_;
        host.no_answer(host.ctx, cores);
    }

    static bool poll_idle(Exec& e, bool may_switch = true);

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

    static void signal_task(Exec& e, Bus& b, u32 task_addr, u32 mask);
    static void wake_sleeper(Exec& e, Bus& b, u32 addr, i32 id);
    static void forbid(void* ctx, Machine& m);
    static void permit(void* ctx, Machine& m);

    static void disable(void* ctx, Machine& m) {
        __atomic_store_n(&of(ctx).master_set_, 0, __ATOMIC_RELAXED);
        nest(of(ctx), m, IDNestCnt, 1);
    }

    static void enable(void* ctx, Machine& m);

    static void nest(Exec& e, Machine& m, u32 field, u32 step) {
        Bus b(m);
        b.w8(e.base_ + field, b.r8(e.base_ + field) + step);
        e.update_owner();
    }

    static void add_task_lvo(void* ctx, Machine& m);
    static bool restore_task_from_wait(Exec& e, Bus& b, i32 cur, u32 cur_addr);

    // Whether another processor removed the task in slot.
    static bool removed_elsewhere(const Exec& e, i32 slot) {
        return e.multi_ && slot >= 0 &&
               e.sched_.slot(static_cast<u32>(slot)).state == TaskState::Removed;
    }

    static void wake_boot_task(Exec& e, Bus& b);

    // Says once that nothing is left to wake any task.
    static void note_every_task_waits(Exec& e) {
        if (!e.every_task_waits_logged_) {
            e.every_task_waits_logged_ = true;
            LogLine().text("exec: every task waits").send();
        }
    }

    static void switch_away_after_block(Exec& e, Bus& b, i32 cur, u32 cur_addr, bool is_remove);
    static void take_task_mem_entries(Exec& e, Bus& b, u32 slot, u32 task);
    static void rem_task_id(Exec& e, Bus& b, i32 target_id);
    static void rem_task_lvo(void* ctx, Machine& m);
    static void default_trap(void* ctx, Machine& m);
    static void task_exit_stub(void* ctx, Machine& m);
    static void set_task_pri_lvo(void* ctx, Machine& m);
    static u32 find_running(Exec& e, Bus& b, u32 name);
    static void find_task(void* ctx, Machine& m);
    static void set_signal(void* ctx, Machine& m);
    static void signal_lvo(void* ctx, Machine& m);
    static u32 alloc_signal(Exec& e, Bus& b, u32 signal_num);
    static void alloc_signal_lvo(void* ctx, Machine& m);

    static void free_signal(Exec& e, Bus& b, u32 signal_num) {
        if (signal_num < 32) {
            store_sig_alloc(e, b, sig_alloc(e, b) & ~(1u << signal_num));
        }
    }

    static void alloc_trap(void* ctx, Machine& m);

    static void free_trap(void* ctx, Machine& m) { of(ctx).free_trap_body(m.cpu.d[0]); }

    static void free_signal_lvo(void* ctx, Machine& m);
    static u32 wait_signals(Exec& e, Bus& b, u32 wanted);
    static void wait(void* ctx, Machine& m);

    // --- message ports ---------------------------------------------------

    static u32 peek_head(Bus& b, u32 port);
    static u32 get_msg(Bus& b, u32 port);
    static bool queue_message(Exec& e, Bus& b, u32 port, u32 message, u8 type);
    static void create_msg_port_lvo(void* ctx, Machine& m);
    static void delete_msg_port_lvo(void* ctx, Machine& m);
    static void add_port_lvo(void* ctx, Machine& m);
    static void rem_port_lvo(void*, Machine& m);
    static void find_port_lvo(void* ctx, Machine& m);
    static void put_msg_lvo(void* ctx, Machine& m);
    static void get_msg_lvo(void*, Machine& m);
    static bool reply_msg(Exec& e, Bus& b, u32 message);
    static void reply_msg_lvo(void* ctx, Machine& m);
    static void wait_port_lvo(void* ctx, Machine& m);

    // --- libraries -------------------------------------------------------

    static void sum_library(Bus& b, u32 lib);

    static void add_library(Exec& e, Bus& b, u32 lib) {
        b.w8(lib + LN_TYPE, NT_LIBRARY);
        b.w8(lib + LIB_FLAGS, b.r8(lib + LIB_FLAGS) | LIBF_CHANGED);
        sum_library(b, lib);
        exec_detail::enqueue(b, e.base_ + LibList, lib);
    }

    static u32 make_functions(Exec& e, Bus& b, u32 target, u32 array, u32 disp_base);
    static void init_struct(Bus& b, u32 table, u32 memory, u32 size);
    static u32 make_library(Exec& e, Bus& b, u32 vectors, u32 structure, u32 init, u32 data_size,
                            u32 seglist);
    static u32 init_resident(Exec& e, Bus& b, u32 res, u32 seglist);
    static u32 find_resident(const GuestMemory& mem, u32 seglist);
    static void unload(Exec& e, u32 seglist);
    static bool load_library(Exec& e, Bus& b, const char* path);
    static void named_path(const char* name, bool has_device, const char* prefix,
                           char (&path)[exec_detail::kMaxName + 8]);
    static bool same_name_nocase(const char* a, const char* b);
    static Exec::ProviderSlot* find_provider(Exec& e, const char* leaf);

    // The provider's library made and found in the list, or 0.
    static u32 make_built_in(Exec& e, Bus& b, const LibraryProvider& provider) {
        (void)provider.make(provider.ctx);
        return b.ok() ? exec_detail::find_name(b, e.base_ + LibList, provider.leaf) : 0;
    }

    static bool provider_path(const LibraryProvider& provider,
                              char (&path)[2 * exec_detail::kMaxName]);
    static u32 load_or_make(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk);
    static u32 provide(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk);
    static u32 call_open(Exec& e, Bus& b, u32 lib, u32 version, bool& ran);
    static u32 open_named(Exec& e, Bus& b, const char* name, u32 version);

    static u32 open_library(Exec& e, Bus& b, u32 name_addr, u32 version) {
        char name[exec_detail::kMaxName];
        if (!b.string(name_addr, name, sizeof name)) {
            return 0;
        }
        return open_named(e, b, name, version);
    }

    static void open_library_lvo(void* ctx, Machine& m);
    static void old_open_library(void* ctx, Machine& m);
    static bool close_library_base(Exec& e, Bus& b, u32 lib, u32& seglist);

    // The seglist a library or device gave back from Close or Expunge,
    // having expunged itself: unloaded when exec loaded it.
    static void unload_expunged(Exec& e, u32 seglist) {
        if (seglist != 0 && std::erase(e.loaded_, seglist) != 0) {
            unload(e, seglist);
        }
    }

    static void close_library(void* ctx, Machine& m);
    static void add_library_lvo(void* ctx, Machine& m);
    static void sum_library_lvo(void*, Machine& m);
    static void alert(void*, Machine& m);
    static void set_function(void* ctx, Machine& m);

    static void run_patch(void* ctx, Machine& m) { of(ctx).run_native_patch(m); }

    static u32 stand_in(Exec& e, Bus& b, u32 vec);
    static void make_library_lvo(void* ctx, Machine& m);
    static void make_functions_lvo(void* ctx, Machine& m);
    static void init_struct_lvo(void*, Machine& m);
    static void init_resident_lvo(void* ctx, Machine& m);
    static void find_resident_lvo(void* ctx, Machine& m);

    // --- devices ---------------------------------------------------------

    static constexpr u32 sign_extend_byte(u32 v) {
        return static_cast<u32>(static_cast<i32>(static_cast<i8>(v & 0xFF)));
    }

    static bool call_vector(Exec& e, Bus& b, u32 base, u32 lvo, const LibraryCall& args,
                            u32& d0_out, const char* what, bool soft,
                            u32* d1_out = nullptr,
                            u64 blocks = exec_detail::kGuestCallBlocks);
    static bool native_line(const Exec& e, u32 vec, u32& target, u16& line);
    static bool call_aline(Exec& e, u32 target, u16 id);
    static bool call_device_vector(Exec& e, Bus& b, u32 dev, u32 lvo, u32 d0, u32 d1, u32 a1,
                                   u32& d0_out);
    static bool is_queued_on_port(Bus& b, u32 port, u32 target);
    static u32 wait_io(Exec& e, Bus& b, u32 io_raw);
    static bool kept_from_disk(const char* leaf);
    static Exec::DeviceLoad* device_load(Exec& e, const char* leaf);
    static bool load_device(Exec& e, Bus& b, const char* name, const char* leaf, bool has_device,
                            u32& dev);

    static void open_device_fail(Bus& b, Machine& m, u32 io_raw) {
        b.w32(io_raw + io_Device, 0);
        b.w8(io_raw + io_Error, static_cast<u8>(IOERR_OPENFAIL));
        if (b.ok()) {
            native::set_result(m, static_cast<u32>(-1));
        }
    }

    static void open_device_lvo(void* ctx, Machine& m);
    static void close_device_lvo(void* ctx, Machine& m);
    static void add_device_lvo(void* ctx, Machine& m);
    static void rem_device_lvo(void* ctx, Machine& m);
    static void rem_library_lvo(void* ctx, Machine& m);
    static void do_io_lvo(void* ctx, Machine& m);
    static void send_io_lvo(void* ctx, Machine& m);
    static void check_io_lvo(void* ctx, Machine& m);
    static void wait_io_lvo(void* ctx, Machine& m);
    static void abort_io_lvo(void* ctx, Machine& m);
    static void create_io_request_lvo(void* ctx, Machine& m);
    static void delete_io_request_lvo(void* ctx, Machine& m);

    // --- semaphores ------------------------------------------------------

    static void new_min_list(Bus& b, u32 list) {
        b.w32(list + MLH_HEAD, list + MLH_TAIL);
        b.w32(list + MLH_TAIL, 0);
        b.w32(list + MLH_TAILPRED, list + MLH_HEAD);
    }

    static void init_semaphore(Exec& e, Bus& b, u32 sem_raw);

    // Counts a hold of the running task's.
    static bool taken(Exec& e, u32 sem) {
        const i32 cur = e.sched_.current();
        e.note_hold(sem, native::guest_address(*e.m_, e.task_),
                    cur >= 0 ? e.tasks_[cur].program : 0);
        return true;
    }

    static void give_back(Exec& e, i32 cur, u32 sem);

    // Whether the task in slot id waits or is suspended; true for no task.
    static bool stuck(const Exec& e, i32 id) {
        if (id < 0) {
            return true;
        }
        const Scheduler::Slot& s = e.sched_.slot(static_cast<u32>(id));
        return s.state == TaskState::Waiting || s.state == TaskState::Removed || s.suspended;
    }

    static bool holder_stuck(Exec& e, u32 sem);
    static void give_up_hold(Exec& e, Bus& b, u32 id, u32 sem_raw);
    static void give_up_kept_holds(Exec& e, Bus& b);
    static bool obtain_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared, bool breakable,
                                 std::vector<u32>* kept = nullptr);
    static void abandon_waiters(Exec& e, u32 sem);
    static u32 attempt_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared);
    static void procure(Exec& e, Bus& b, u32 sem_raw, u32 message_raw);
    static void vacate(Exec& e, Bus& b, u32 sem_raw, u32 message_raw);
    static void procure_lvo(void* ctx, Machine& m);
    static void vacate_lvo(void* ctx, Machine& m);
    static void wake_sem_waiter(Exec& e, Bus& b, u32 wid);
    static void release_semaphore(Exec& e, Bus& b, u32 sem_raw);

    // The waiter at wid has the semaphore: its hold counts from here on.
    static void grant(Exec& e, u32 wid, u32 sem) {
        e.tasks_[wid].granted = sem;
        e.note_hold(sem, native::guest_address(*e.m_, e.tasks_[wid].task_addr),
                    e.tasks_[wid].program);
    }

    static void hand_over(Exec& e, Bus& b, const Exec::SemWaitQueue::Waiter& w, u32 sem);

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

    static void pass_semaphore_on(Exec& e, Bus& b, u32 sem);
    static void init_semaphore_lvo(void* ctx, Machine& m);
    static void obtain_semaphore_lvo(void* ctx, Machine& m);
    static void release_semaphore_lvo(void* ctx, Machine& m);
    static void attempt_semaphore_lvo(void* ctx, Machine& m);
    static void obtain_semaphore_shared_lvo(void* ctx, Machine& m);
    static void attempt_semaphore_shared_lvo(void* ctx, Machine& m);
    static void obtain_semaphore_list_lvo(void* ctx, Machine& m);
    static void release_semaphore_list_lvo(void* ctx, Machine& m);
    static void find_semaphore_lvo(void* ctx, Machine& m);
    static void add_semaphore_lvo(void* ctx, Machine& m);
    static void rem_semaphore_lvo(void*, Machine& m);

    // --- RawDoFmt --------------------------------------------------------

    static void raw_do_fmt(void* ctx, Machine& m);
    static void collect_character(void* ctx, Machine& m);
};

// exec's gated functions.
namespace exec_detail {

inline constexpr FunctionDef kAllocMem{exec_lvo::AllocMem, "AllocMem", ExecOps::alloc_mem, 2,
                                       {Reg::D0, Reg::D1}, false, 0, false};
inline constexpr FunctionDef kFreeMem{exec_lvo::FreeMem, "FreeMem", ExecOps::free_mem, 2,
                                      {Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kAvailMem{exec_lvo::AvailMem, "AvailMem", ExecOps::avail_mem, 1,
                                       {Reg::D1}, false, 0, true};
inline constexpr FunctionDef kAllocAbs{exec_lvo::AllocAbs, "AllocAbs", ExecOps::alloc_abs, 2,
                                       {Reg::D0, Reg::A1}, false, 0, false};
inline constexpr FunctionDef kAllocate{exec_lvo::Allocate, "Allocate", ExecOps::allocate, 2,
                                       {Reg::A0, Reg::D0}, false, 0, false};
inline constexpr FunctionDef kDeallocate{exec_lvo::Deallocate, "Deallocate", ExecOps::deallocate, 3,
                                         {Reg::A0, Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kAllocTrap{exec_lvo::AllocTrap, "AllocTrap", ExecOps::alloc_trap, 1,
                                        {Reg::D0}, false, 0xFFFFFFFFu, false};
inline constexpr FunctionDef kFreeTrap{exec_lvo::FreeTrap, "FreeTrap", ExecOps::free_trap, 1,
                                       {Reg::D0}, false, 0, true};
inline constexpr FunctionDef kAllocVec{exec_lvo::AllocVec, "AllocVec", ExecOps::alloc_vec, 2,
                                       {Reg::D0, Reg::D1}, false, 0, false};
inline constexpr FunctionDef kFreeVec{exec_lvo::FreeVec, "FreeVec", ExecOps::free_vec, 1,
                                      {Reg::A1}, false, 0, true};
inline constexpr FunctionDef kAllocEntry{exec_lvo::AllocEntry, "AllocEntry", ExecOps::alloc_entry, 1,
                                         {Reg::A0}, false, 0x80000000u, false};
inline constexpr FunctionDef kFreeEntry{exec_lvo::FreeEntry, "FreeEntry", ExecOps::free_entry, 1,
                                        {Reg::A0}, false, 0, true};
inline constexpr FunctionDef kCreatePool{exec_lvo::CreatePool, "CreatePool", ExecOps::create_pool, 3,
                                         {Reg::D0, Reg::D1, Reg::D2}, false, 0, false};
inline constexpr FunctionDef kDeletePool{exec_lvo::DeletePool, "DeletePool", ExecOps::delete_pool, 1,
                                         {Reg::A0}, false, 0, true};
inline constexpr FunctionDef kAllocPooled{exec_lvo::AllocPooled, "AllocPooled", ExecOps::alloc_pooled, 2,
                                          {Reg::A0, Reg::D0}, false, 0, false};
inline constexpr FunctionDef kFreePooled{exec_lvo::FreePooled, "FreePooled", ExecOps::free_pooled, 3,
                                         {Reg::A0, Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kTypeOfMem{exec_lvo::TypeOfMem, "TypeOfMem", ExecOps::type_of_mem, 1,
    {Reg::A1}, false, 0, true};
inline constexpr FunctionDef kAddResource{exec_lvo::AddResource, "AddResource", ExecOps::add_resource_lvo, 1,
    {Reg::A1}, false, 0, true};
inline constexpr FunctionDef kOpenLibrary{exec_lvo::OpenLibrary, "OpenLibrary", ExecOps::open_library_lvo, 2,
    {Reg::A1, Reg::D0}, false, 0, false};
inline constexpr FunctionDef kCloseLibrary{exec_lvo::CloseLibrary, "CloseLibrary", ExecOps::close_library, 1,
    {Reg::A1}, false, 0, false};
inline constexpr FunctionDef kCreateMsgPort{exec_lvo::CreateMsgPort, "CreateMsgPort", ExecOps::create_msg_port_lvo, 0,
    {}, false, 0, false};
inline constexpr FunctionDef kDeleteMsgPort{exec_lvo::DeleteMsgPort, "DeleteMsgPort", ExecOps::delete_msg_port_lvo, 1,
    {Reg::A0}, false, 0, true};
inline constexpr FunctionDef kPutMsg{exec_lvo::PutMsg, "PutMsg", ExecOps::put_msg_lvo, 2,
    {Reg::A0, Reg::A1}, false, 0, true};
inline constexpr FunctionDef kGetMsg{exec_lvo::GetMsg, "GetMsg", ExecOps::get_msg_lvo, 1,
    {Reg::A0}, false, 0, true};
inline constexpr FunctionDef kReplyMsg{exec_lvo::ReplyMsg, "ReplyMsg", ExecOps::reply_msg_lvo, 1,
    {Reg::A1}, false, 0, true};
inline constexpr FunctionDef kSignal{exec_lvo::Signal, "Signal", ExecOps::signal_lvo, 2,
    {Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kAllocSignal{exec_lvo::AllocSignal, "AllocSignal", ExecOps::alloc_signal_lvo, 1,
    {Reg::D0}, false, 0xFFFFFFFFu, true};
inline constexpr FunctionDef kFreeSignal{exec_lvo::FreeSignal, "FreeSignal", ExecOps::free_signal_lvo, 1,
    {Reg::D0}, false, 0, true};
inline constexpr FunctionDef kSetSignal{exec_lvo::SetSignal, "SetSignal", ExecOps::set_signal, 2,
    {Reg::D0, Reg::D1}, false, 0, true};
inline constexpr FunctionDef kAddTask{exec_lvo::AddTask, "AddTask", ExecOps::add_task_lvo, 3,
    {Reg::A1, Reg::A2, Reg::A3}, false, 0, true};
inline constexpr FunctionDef kRawDoFmt{exec_lvo::RawDoFmt, "RawDoFmt", ExecOps::raw_do_fmt, 4,
    {Reg::A0, Reg::A1, Reg::A2, Reg::A3}, false, 0, false};

// In the order of Exec::Gate.
inline constexpr const FunctionDef* kExecGates[] = {&kAllocMem, &kFreeMem, &kAvailMem, &kAllocVec,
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
    &kAddTask,
    &kRawDoFmt};

}

}
