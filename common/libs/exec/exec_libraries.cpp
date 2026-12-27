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

constexpr u32 kMaxVectors = 0xFFFC / LIB_VECTSIZE;  // lib_NegSize is a UWORD
constexpr u32 kMaxInitCommands = 1u << 16;
constexpr char kCommodities[] = "commodities.library";

// Whether a host library name fits in kMaxName bytes with its end.
bool fits_name(const char* name) {
    for (u32 i = 0; i < kMaxName; ++i) {
        if (name[i] == '\0') {
            return true;
        }
    }
    return false;
}

// The libraries Kickstart 1.2 and 1.3 list first behind exec.library, in
// this order: their ROM modules start up by resident priority and add their
// bases at the same node priority. Programs of that time take ExecBase's
// second successor for graphics.library. A library's rank is its place here
// counted from 1; 0 for any other.
constexpr const char* kKickstartLibraries[] = {
    "expansion.library",
    "graphics.library",
    "layers.library",
    "intuition.library",
};

u8 kickstart_rank(const char* name) {
    u8 rank = 0;
    for (const char* library : kKickstartLibraries) {
        ++rank;
        if (same_name_text(name, library)) {
            return rank;
        }
    }
    return 0;
}

u8 node_kickstart_rank(Bus& b, u32 node) {
    const u32 name = b.r32(node + LN_NAME);
    if (!b.ok() || name == 0) {
        return 0;
    }
    u8 rank = 0;
    for (const char* library : kKickstartLibraries) {
        ++rank;
        if (b.equals(name, library)) {
            return rank;
        }
    }
    return 0;
}

// Inserts a library of a Kickstart rank behind exec.library and the
// libraries of lower rank, before the first node that is neither.
void insert_kickstart_library(Bus& b, u32 list, u32 exec, u32 node, u8 rank) {
    u32 n = b.r32(list + LH_HEAD);
    if (n == exec) {
        n = b.r32(n + LN_SUCC);
    }
    for (u32 count = 0;; ++count) {
        if (count == kMaxListNodes) {
            log_endless_list(list);
            return;
        }
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok()) {
            return;
        }
        if (succ == 0) {
            break;
        }
        const u8 other = node_kickstart_rank(b, n);
        if (!b.ok()) {
            return;
        }
        if (other == 0 || other >= rank) {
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

}

// --- libraries -----------------------------------------------------------

void ExecOps::sum_library(Bus& b, u32 lib) {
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

// Writes JMP vectors below target from a table of addresses ended by
// -1, or, with disp_base, of word offsets from it ended by -1 (an offset
// of 0 leaves the vector's address alone). Returns the table size.
u32 ExecOps::make_functions(Exec& e, Bus& b, u32 target, u32 array, u32 disp_base) {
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
void ExecOps::init_struct(Bus& b, u32 table, u32 memory, u32 size) {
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

u32 ExecOps::make_library(Exec& e, Bus& b, u32 vectors, u32 structure, u32 init, u32 data_size,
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
u32 ExecOps::init_resident(Exec& e, Bus& b, u32 res, u32 seglist) {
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
u32 ExecOps::find_resident(const GuestMemory& mem, u32 seglist) {
    ListLoop loop;
    for (u32 bptr = seglist; bptr != 0;) {
        if (loop.met(bptr)) {
            LogLine().text("exec: seglist ").hex(seglist).text(" goes round").send();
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
void ExecOps::unload(Exec& e, u32 seglist) {
    const GuestMemory& mem = e.m_->mem;
    const auto read_segment = [&mem](u32 bptr, u32& at, u32& size, u32& next) {
        const u64 link = static_cast<u64>(bptr) << 2;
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
            LogLine().text("exec: seglist ").hex(seglist)
                .text(" kept loaded, it goes round").send();
            return;
        }
    }
    for (u32 bptr = seglist; bptr != 0 && read_segment(bptr, at, size, next); bptr = next) {
        e.free_mem(at, size);
    }
    e.m_->jit->flush();
}

// Loads the file at path, initialises its resident and keeps its segments
// for unloading. False when it cannot be, logged with one line saying
// why.
bool ExecOps::load_library(Exec& e, Bus& b, const char* path) {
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
void ExecOps::named_path(const char* name, bool has_device, const char* prefix,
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

bool ExecOps::same_name_nocase(const char* a, const char* b) {
    const auto fold = [](char c) {
        return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    };
    while (*a != '\0' && fold(*a) == fold(*b)) {
        ++a;
        ++b;
    }
    return fold(*a) == fold(*b);
}

Exec::ProviderSlot* ExecOps::find_provider(Exec& e, const char* leaf) {
    return e.providers_.find_if([leaf](const Exec::ProviderSlot& slot) {
        return same_name_nocase(slot.provider.leaf, leaf);
    });
}

// Where a provider's disk copy is: LIBS:<dir><leaf>.
bool ExecOps::provider_path(const LibraryProvider& provider, char (&path)[2 * kMaxName]) {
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
u32 ExecOps::load_or_make(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk) {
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
u32 ExecOps::provide(Exec& e, Bus& b, Exec::ProviderSlot& slot, bool& fresh_disk) {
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

u32 ExecOps::call_open(Exec& e, Bus& b, u32 lib, u32 version, bool& ran) {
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

u32 ExecOps::open_named(Exec& e, Bus& b, const char* name, u32 version) {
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

void ExecOps::open_library_lvo(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, open_library(of(ctx), b, m.cpu.a[1], m.cpu.d[0] & 0xFFFF));
}

void ExecOps::old_open_library(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, open_library(of(ctx), b, m.cpu.a[1], 0));
}

// Calls the library's Close vector. What it returns is the seglist of a
// library that expunged itself; exec unloads it if it loaded it. False
// when the call could not be made.
bool ExecOps::close_library_base(Exec& e, Bus& b, u32 lib, u32& seglist) {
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

void ExecOps::close_library(void* ctx, Machine& m) {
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

void ExecOps::add_library_lvo(void* ctx, Machine& m) {
    Bus b(m);
    add_library(of(ctx), b, m.cpu.a[1]);
}

void ExecOps::sum_library_lvo(void*, Machine& m) {
    Bus b(m);
    sum_library(b, m.cpu.a[1]);
}

// Alert(alertNum): logged. A recoverable alert returns to its caller; a
// dead-end one (bit 31 set) ends the task that raised it.
void ExecOps::alert(void*, Machine& m) {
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
void ExecOps::set_function(void* ctx, Machine& m) {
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

// The stub of the native vector at vec, made on the first call. A vector
// with no native of its own is A-line words without the RTS; its stub
// gets one. 0 without memory or room for another.
u32 ExecOps::stand_in(Exec& e, Bus& b, u32 vec) {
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

void ExecOps::make_library_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const CpuState& c = m.cpu;
    native::set_result(m, make_library(of(ctx), b, c.a[0], c.a[1], c.a[2], c.d[0], c.d[1]));
}

void ExecOps::make_functions_lvo(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, make_functions(of(ctx), b, m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]));
}

void ExecOps::init_struct_lvo(void*, Machine& m) {
    Bus b(m);
    init_struct(b, m.cpu.a[1], m.cpu.a[2], m.cpu.d[0]);
}

void ExecOps::init_resident_lvo(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, init_resident(of(ctx), b, m.cpu.a[1], m.cpu.d[1]));
}

// FindResident(name A1): the tag of that name on the ResModules array, 0 if
// none has it. A 0 entry ends the array; one with bit 31 set goes on at the
// array its other bits give. Names compare byte for byte.
void ExecOps::find_resident_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const u32 name = m.cpu.a[1];
    const u32 start = b.r32(of(ctx).base_ + ResModules);
    u32 at = native::guest_address(m, name) == 0 ? 0 : start;
    u32 found = 0;
    for (u32 count = 0; at != 0 && found == 0 && b.ok(); ++count) {
        if (count == kMaxListNodes) {
            log_endless_list(start);
            break;
        }
        const u32 entry = b.r32(at);
        if (!b.ok() || entry == 0) {
            break;
        }
        if ((entry & 0x80000000u) != 0) {
            at = entry & 0x7FFFFFFFu;
            continue;
        }
        const u32 tag_name = b.r32(entry + RT_NAME);
        if (b.ok() && tag_name != 0 && b.equals(tag_name, name)) {
            found = entry;
        }
        at += 4;
    }
    native::set_result(m, found);
}

// body of: AddResource
void Exec::add_resource_body(u32 node) {
    if (m_ == nullptr || node == 0) {
        return;
    }
    Bus b(*m_);
    enqueue(b, base_ + ResourceList, node);
}

void Exec::add_resident(Bus& b, u32 slot, u32 name, u32 id_string, u8 version, u8 type) {
    static_assert(kResidentStride >= RT_SIZE);
    if (residents_ == 0 || slot >= kModuleLibraries || resident_count_ >= kResidentEntries) {
        return;
    }
    const u32 tag = residents_ + (kResidentEntries + 1) * 4 + slot * kResidentStride;
    b.w16(tag + RT_MATCHWORD, RTC_MATCHWORD);
    b.w32(tag + RT_MATCHTAG, tag);
    b.w32(tag + RT_ENDSKIP, tag + RT_SIZE);
    b.w8(tag + RT_FLAGS, 0);
    b.w8(tag + RT_VERSION, version);
    b.w8(tag + RT_TYPE, type);
    b.w8(tag + RT_PRI, 0);
    b.w32(tag + RT_NAME, name);
    b.w32(tag + RT_IDSTRING, id_string);
    b.w32(tag + RT_INIT, 0);
    b.w32(residents_ + resident_count_ * 4, tag);
    ++resident_count_;
    b.w32(residents_ + resident_count_ * 4, 0);
}

bool Exec::add_rom_resident(u32 tag) {
    if (m_ == nullptr || residents_ == 0) {
        LogLine().text("exec: no ResModules array for the ROM resident at ").hex(tag).send();
        return false;
    }
    if (tag == 0 || (tag & 1) != 0 || !m_->mem.range_ok(tag, RT_SIZE)) {
        LogLine().text("exec: ROM resident at ").hex(tag).text(" has no resident tag").send();
        return false;
    }
    Bus b(*m_);
    if (b.r16(tag + RT_MATCHWORD) != RTC_MATCHWORD || b.r32(tag + RT_MATCHTAG) != tag) {
        LogLine().text("exec: ROM resident at ").hex(tag).text(" has no matching tag").send();
        return false;
    }
    if (rom_resident_count_ >= kMaxRomResidents || resident_count_ >= kResidentEntries) {
        LogLine().text("exec: ROM resident table full, ").hex(tag).text(" not added").send();
        return false;
    }
    rom_residents_[rom_resident_count_++] = RomResident{tag, b.r32(tag + RT_ENDSKIP)};
    b.w32(residents_ + resident_count_ * 4, tag);
    ++resident_count_;
    b.w32(residents_ + resident_count_ * 4, 0);
    return true;
}

bool Exec::in_rom_resident(u32 addr) const {
    for (u32 i = 0; i < rom_resident_count_; ++i) {
        if (addr >= rom_residents_[i].tag && addr < rom_residents_[i].end) {
            return true;
        }
    }
    return false;
}

u32 Exec::make_native_node(const char* name, u16 version, u8 node_type, u32 list_offset,
                           const NativeVector* fns, u32 count, void* ctx, u32 pos_size, FunctionSlot* slots) {
    if (m_ == nullptr || name == nullptr || (count != 0 && fns == nullptr) || pos_size > 0xFFFF) {
        return 0;
    }
    const u32 pos = pos_size < LIB_SIZE ? LIB_SIZE : pos_size;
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
    LibraryInfo* const info = libraries_.add();
    if (info == nullptr) {
        LogLine().text("exec: no memory for ").text(name).send();
        free_mem(block, neg + pos + name_bytes);
        return 0;
    }
    *info = LibraryInfo{this, lib, name};
    m68k::Jit& jit = *m_->jit;
    Bus b(*m_);
    const u16 trap = jit.add_native(ExecOps::unimplemented, info, name);
    if (trap == 0) {
        LogLine().text("exec: no native ids left for ").text(name).send();
        libraries_.remove(info);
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
                libraries_.remove(info);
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
    const u8 rank = list_offset == LibList ? kickstart_rank(name) : 0;
    if (rank == 0) {
        enqueue(b, base_ + list_offset, lib);
    } else {
        insert_kickstart_library(b, base_ + LibList, base_, lib, rank);
    }
    jit.flush();
    if (!b.ok()) {
        return 0;
    }
    for (u32 i = 0; slots != nullptr && i < count; ++i) {
        const u32 vec = lib - LIB_VECTSIZE * (i + 1);
        slots[i] = FunctionSlot{vec, b.r32(vec), 0};
    }
    // Native libraries have no id string: the name stands for it.
    add_resident(b, static_cast<u32>(libraries_.size()), lib + pos, lib + pos,
                 static_cast<u8>(version), node_type);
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
    if (provider.leaf == nullptr || provider.make == nullptr) {
        return false;
    }
    ProviderSlot* const slot = providers_.add();
    if (slot == nullptr) {
        return false;
    }
    *slot = ProviderSlot{provider, false, 0, false};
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

// --- exec's library functions and their gates ----------------------------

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

// RemLibrary: its Expunge vector asks the library to remove itself, as a
// device's does; what it gives back when it did is unloaded when exec
// loaded it.
void ExecOps::rem_library_lvo(void* ctx, Machine& m) {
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

}
