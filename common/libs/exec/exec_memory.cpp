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
constexpr u32 kMemoryTypes = MEMF_PUBLIC | MEMF_CHIP | MEMF_FAST;
constexpr u8 kChipPriority = static_cast<u8>(-10);
// CacheControl's instruction-cache clear bit.
constexpr u32 CACRF_EnableI = 1u << 0;
constexpr u32 CACRF_ClearI = 1u << 3;
constexpr u32 CACRF_EnableD = 1u << 8;
// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
// The room a MemHandlerData takes below the caller's stack pointer.
constexpr u32 kHandlerDataBytes = 16;
// How often one handler is called for one failure while it asks to try
// again.
constexpr u32 kMaxHandlerTurns = 1024;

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

}

// --- memory --------------------------------------------------------------

// The natives run exec's own code, the gates' bodies, and claim for the
// calling program what it asked for.
void ExecOps::alloc_mem(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 bytes = m.cpu.d[0];
    const u32 flags = m.cpu.d[1];
    u32 block = e.alloc(bytes, flags);
    if (block == 0) {
        block = alloc_after_handlers(
            e, bytes, flags, [](Exec& x, u32 size, u32 how) { return x.alloc(size, how); });
    }
    e.claim_for_program(block, bytes);
    native::set_result(m, block);
}

void ExecOps::allocate(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).allocate_body(m.cpu.a[0], m.cpu.d[0]));
}

void ExecOps::deallocate(void* ctx, Machine& m) {
    of(ctx).deallocate_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]);
}

void ExecOps::alloc_abs(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 block = e.alloc_abs_body(m.cpu.d[0], m.cpu.a[1]);
    u32 start = 0;
    u32 size = 0;
    if (block != 0 && abs_extent(m, block, m.cpu.d[0], start, size)) {
        e.claim_for_program(start, size);
    }
    native::set_result(m, block);
}

void ExecOps::alloc_entry(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).alloc_entry_body(m.cpu.a[0], true));
}

void ExecOps::avail_mem(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).avail_mem_body(m.cpu.d[1]));
}

void ExecOps::type_of_mem(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).type_of_mem_body(m.cpu.a[1]));
}

void ExecOps::alloc_vec(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 bytes = m.cpu.d[0];
    const u32 flags = m.cpu.d[1];
    // Behind a patched AllocMem, exec's own AllocMem has run the handlers.
    const u32 walks = e.mem_handler_walks_;
    u32 memory = e.alloc_vec_body(bytes, flags);
    if (memory == 0 && e.mem_handler_walks_ == walks) {
        memory = alloc_after_handlers(e, bytes, flags, [](Exec& x, u32 size, u32 how) {
            return x.alloc_vec_body(size, how);
        });
    }
    if (memory != 0) {
        e.claim_for_program(memory - 8, bytes + 8);
    }
    native::set_result(m, memory);
}

u32 ExecOps::find_mem_handler(Exec& e, Bus& b, u32 node) {
    const u32 want = native::guest_address(*e.m_, node);
    const u32 list = e.base_ + ex_MemHandlers;
    u32 n = b.r32(list + MLH_HEAD);
    for (u32 count = 0; count < kMaxListNodes; ++count) {
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return 0;
        }
        if (native::guest_address(*e.m_, n) == want) {
            return n;
        }
        n = succ;
    }
    log_endless_list(list);
    return 0;
}

// Takes the handler at node off its list. A walk that was to call it next
// goes on to the one after it; one that is calling it calls it no more.
// Plain reads and writes: it also runs while a program is being ended.
void ExecOps::unlink_mem_handler(Exec& e, u32 node) {
    GuestMemory& mem = e.m_->mem;
    const u32 mask = e.m_->jit->address_mask();
    u32 succ = 0;
    u32 pred = 0;
    if (!mem.read32((node + LN_SUCC) & mask, succ) ||
        !mem.read32((node + LN_PRED) & mask, pred)) {
        return;
    }
    if (e.mem_handler_next_ == node) {
        e.mem_handler_next_ = succ;
    }
    if (e.mem_handler_at_ == node) {
        e.mem_handler_at_ = 0;
    }
    mem.write32((pred + LN_SUCC) & mask, succ);
    mem.write32((succ + LN_PRED) & mask, pred);
}

// AddMemHandler(interrupt A1): the handler joins ex_MemHandlers by its
// priority, highest first.
void ExecOps::add_mem_handler(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 node = m.cpu.a[1];
    if (native::guest_address(m, node) == 0) {
        fault_null(b);
        return;
    }
    if (find_mem_handler(e, b, node) != 0) {
        LogLine().text("exec: AddMemHandler of a handler already added at ").hex(node).send();
        return;
    }
    if (b.ok()) {
        enqueue(b, e.base_ + ex_MemHandlers, node);
    }
}

// RemMemHandler(interrupt A1): takes the handler off, also from inside a
// handler that runs.
void ExecOps::rem_mem_handler(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 found = find_mem_handler(e, b, m.cpu.a[1]);
    if (found != 0) {
        unlink_mem_handler(e, found);
    } else if (b.ok()) {
        LogLine().text("exec: RemMemHandler of a handler not added at ").hex(m.cpu.a[1]).send();
    }
}

// AmigaOS calls the handlers under Forbid, highest priority first, on the
// stack of the task whose allocation failed.
u32 ExecOps::alloc_after_handlers(Exec& e, u32 bytes, u32 flags,
                                  u32 (*retry)(Exec&, u32, u32)) {
    Machine& m = *e.m_;
    if (bytes == 0 || (flags & MEMF_NO_EXPUNGE) != 0 || e.mem_handler_runs_ != 0 ||
        native::run_ended(m) || e.sched_busy_ != 0 || e.no_wait_ != 0 ||
        e.call_depth_ + 2 >= kMaxCallDepth || host_stack_short(m) || !e.has_stack_room()) {
        return 0;
    }
    Bus b(m);
    const u32 list = e.base_ + ex_MemHandlers;
    u32 node = b.r32(list + MLH_HEAD);
    if (!b.ok() || node == 0 || b.r32(node + LN_SUCC) == 0 || !b.ok()) {
        return 0;
    }
    const ForbidScope alone(e);
    ++e.mem_handler_runs_;
    ++e.mem_handler_walks_;
    // A walk of another task's, which a handler that waited let run, finds
    // its place as it left it.
    const u32 outer_at = e.mem_handler_at_;
    const u32 outer_next = e.mem_handler_next_;
    u32 block = 0;
    for (u32 count = 0; node != 0 && block == 0; ++count) {
        if (count == kMaxListNodes) {
            log_endless_list(list);
            break;
        }
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            break;
        }
        e.mem_handler_at_ = node;
        e.mem_handler_next_ = succ;
        if (!run_mem_handler(e, b, node, bytes, flags, retry, block)) {
            block = 0;
            break;
        }
        node = e.mem_handler_next_;
    }
    e.mem_handler_at_ = outer_at;
    e.mem_handler_next_ = outer_next;
    --e.mem_handler_runs_;
    return block;
}

bool ExecOps::run_mem_handler(Exec& e, Bus& b, u32 node, u32 bytes, u32 flags,
                              u32 (*retry)(Exec&, u32, u32), u32& block) {
    const u32 code = b.r32(node + kIsCode);
    const u32 data = b.r32(node + kIsData);
    if (!b.ok()) {
        return false;
    }
    if (code == 0) {
        return true;
    }
    u32 recycle = 0;
    for (u32 turn = 0;; ++turn) {
        if (turn == kMaxHandlerTurns) {
            LogLine().text("exec: low memory handler at ").hex(node)
                .text(" asks to try again without end").send();
            return true;
        }
        u32 answer = MEM_DID_NOTHING;
        {
            const GuestRun guest(e);
            CpuState& cpu = e.m_->cpu;
            // Made first: it puts every register back, A7 included.
            GuestCall call(e.call_depth_, b);
            const u32 at = (cpu.a[7] - kHandlerDataBytes) & ~3u;
            b.w32(at + memh_RequestSize, bytes);
            b.w32(at + memh_RequestFlags, flags);
            b.w32(at + memh_Flags, recycle);
            cpu.a[0] = at;
            cpu.a[1] = data;
            cpu.a[6] = e.base_;
            cpu.a[7] = at;
            if (!call.run(code)) {
                return false;
            }
            answer = call.d0();
        }
        if (answer == MEM_DID_NOTHING) {
            return true;
        }
        block = retry(e, bytes, flags);
        // A handler that took itself off is not called again.
        if (block != 0 || answer != MEM_TRY_AGAIN || e.mem_handler_at_ != node) {
            return true;
        }
        recycle = MEMHF_RECYCLE;
    }
}

// Run when the system monitor ends a program: the handlers whose node,
// code or data the program holds come off, before its memory goes. Plain
// reads: nothing here may end a run.
void Exec::drop_mem_handlers_of(u32 program) {
    if (m_ == nullptr || base_ == 0) {
        return;
    }
    const GuestMemory& mem = m_->mem;
    const u32 mask = m_->jit->address_mask();
    const u32 list = base_ + ex_MemHandlers;
    u32 node = 0;
    if (!mem.read32(list + MLH_HEAD, node)) {
        return;
    }
    for (u32 count = 0; node != 0 && count < kMaxListNodes; ++count) {
        u32 succ = 0;
        u32 code = 0;
        u32 data = 0;
        if (!mem.read32(node & mask, succ) || succ == 0 ||
            !mem.read32((node + kIsCode) & mask, code) ||
            !mem.read32((node + kIsData) & mask, data)) {
            return;
        }
        if (program_holds(program, node & mask) || program_holds(program, code & mask) ||
            (data != 0 && program_holds(program, data & mask))) {
            LogLine().text("exec: taking a low memory handler off ").hex(node).send();
            ExecOps::unlink_mem_handler(*this, node);
        }
        node = succ;
    }
}

void ExecOps::create_pool(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 pool = e.create_pool_body(m.cpu.d[0], m.cpu.d[1], m.cpu.d[2]);
    e.claim_for_program(pool, kPoolSize);
    native::set_result(m, pool);
}

void ExecOps::alloc_pooled(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 bytes = m.cpu.d[0];
    const u32 memory = e.alloc_pooled_body(m.cpu.a[0], bytes, true);
    if (memory != 0) {
        e.claim_for_program(memory - kPooledHeader, bytes + kPooledHeader);
    }
    native::set_result(m, memory);
}

void ExecOps::free_pooled(void* ctx, Machine& m) {
    of(ctx).free_pooled_body(m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::copy_mem(void*, Machine& m) {
    Bus b(m);
    b.allow_private();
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

// CacheControl(bits D0, mask D1): the translations are the only cache,
// so the bits are kept and the old ones come back. A 68020's CACR keeps
// the enable and freeze bits, a 68040's has the two enables at bits of its
// own, and ClearI has the translator check which blocks' source bytes
// changed.
void ExecOps::cache_control(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 old = e.cache_bits_;
    const u32 bits = m.cpu.d[0] & m.cpu.d[1];
    e.cache_bits_ = (old & ~m.cpu.d[1]) | bits;
    if (m.jit != nullptr && m.jit->cpu_model() == CpuModel::M68040) {
        m.jit->control().cacr = ((e.cache_bits_ & CACRF_EnableI) != 0 ? 0x00008000u : 0) |
                                ((e.cache_bits_ & CACRF_EnableD) != 0 ? 0x80000000u : 0);
    } else if (m.jit != nullptr && m.jit->cpu_model() == CpuModel::M68020) {
        m.jit->control().cacr = e.cache_bits_ & 0x3;
    }
    if (m.jit != nullptr && (bits & CACRF_ClearI) != 0) {
        m.jit->cache_cleared();
    }
    native::set_result(m, old);
}

// ColdReboot never returns: the machine is asked to restart, and the program
// ends here meanwhile.
void ExecOps::cold_reboot(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    if (e.cold_reboot_ != nullptr) {
        e.cold_reboot_();
    }
    end_run(m, ExitReason::Reset);
}

// AddMemList: the area at base becomes a region of its own, its header
// and first free chunk at its start, and is put on MemList by its
// priority. A range that is unaligned, too small for the header and a
// chunk, outside guest memory, below the free memory, over the hardware
// window or memory exec already hands out, or one the region table has
// no room for is left alone. Chip memory out of the reach of 24 bits is
// allocatable but stays off the list, as init leaves it.
void ExecOps::add_mem_list_lvo(void* ctx, Machine& m) {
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
void ExecOps::sum_kick_data(void* ctx, Machine& m) {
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

// On AmigaOS AllocPooled and AllocEntry get their memory from AllocMem, so a
// 68000 program's call of them runs the low memory handlers too.
u32 Exec::alloc_mem_low(u32 bytes, u32 flags, bool handlers) {
    // Behind a patched AllocMem, exec's own AllocMem has run them.
    const u32 walks = mem_handler_walks_;
    u32 block = alloc_mem(bytes, flags);
    if (block == 0 && handlers && mem_handler_walks_ == walks) {
        block = ExecOps::alloc_after_handlers(
            *this, bytes, flags,
            [](Exec& x, u32 size, u32 how) { return x.alloc_mem(size, how); });
    }
    return block;
}

void Exec::flush_memory() {
    for (u32 i = 0; i < 10; ++i) {
        const u32 block = alloc_mem_low(0x7FFFFFF0u, MEMF_PUBLIC, true);
        if (block != 0) {
            free_mem(block, 0x7FFFFFF0u);
        }
    }
}

// body of: AllocPooled
u32 Exec::alloc_pooled_body(u32 pool, u32 bytes, bool handlers) {
    if (bytes == 0 || bytes > 0xFFFFFFFFu - 8 - kPooledHeader) {
        return 0;
    }
    pool = checked_pool(pool);
    GuestMemory& mem = m_->mem;
    u32 flags = 0;
    u32 head = 0;
    if (pool == 0 || !mem.read32(pool + kPoolFlags, flags)) {
        return 0;
    }
    const u32 block = alloc_mem_low(bytes + kPooledHeader, flags, handlers);
    // The chain's head is read after the allocation: a handler may have
    // freed blocks of this pool.
    if (block == 0 || !mem.read32(pool + kPoolHead, head) ||
        !mem.write32(block + kPooledNext, head) ||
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

// AllocEntry: the memory each MemEntry asks for, in a MemList of this call's
// own. A failed allocation frees what it got and answers the requirements it
// failed on, with bit 31 set.
// body of: AllocEntry
u32 Exec::alloc_entry_body(u32 list, bool handlers) {
    Bus b(*m_);
    if (list == 0) {
        return 0;
    }
    const u32 count = b.r16(list + ML_NUMENTRIES);
    if (!b.ok()) {
        return 0;
    }
    const u32 list_bytes = ML_ME + count * ME_SIZE;
    const u32 table = alloc_mem_low(list_bytes, MEMF_PUBLIC | MEMF_CLEAR, handlers);
    u32 failed = count != 0 ? b.r32(list + ML_ME) : 0;
    u32 made = 0;
    for (; table != 0 && made < count; ++made) {
        const u32 at = list + ML_ME + made * ME_SIZE;
        const u32 reqs = b.r32(at);
        const u32 length = b.r32(at + ME_LENGTH);
        if (!b.ok()) {
            break;
        }
        const u32 block = alloc_mem_low(length, reqs, handlers);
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

// --- exec's memory functions and their gates -----------------------------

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

}
