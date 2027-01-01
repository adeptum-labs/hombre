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

#include "libs/boopsi/native_class_lib.hpp"
#include "libs/exec/exec.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "exec_rig.hpp"
#include "address_map.hpp"
#include "hardware/rom_image.hpp"
#include "failing_memory.hpp"
#include "fake_private.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

// --- layout -------------------------------------------------------------

void version_is_hombres_own() {
    CHECK_EQ(kHombreLibVersion, 60u);
    CHECK_EQ(kHombreLibRevision, 0u);
    CHECK_EQ(kExecRevision, 1u);
}

void layout_matches_the_ndk() {
    CHECK_EQ(exec_lvo::InitStruct, 78u);
    CHECK_EQ(exec_lvo::MakeLibrary, 84u);
    CHECK_EQ(exec_lvo::MakeFunctions, 90u);
    CHECK_EQ(exec_lvo::FindResident, 96u);
    CHECK_EQ(exec_lvo::InitResident, 102u);
    CHECK_EQ(exec_lvo::Debug, 114u);
    CHECK_EQ(exec_lvo::Disable, 120u);
    CHECK_EQ(exec_lvo::Enable, 126u);
    CHECK_EQ(exec_lvo::Forbid, 132u);
    CHECK_EQ(exec_lvo::Permit, 138u);
    CHECK_EQ(exec_lvo::SetSR, 144u);
    CHECK_EQ(exec_lvo::SuperState, 150u);
    CHECK_EQ(exec_lvo::UserState, 156u);
    CHECK_EQ(exec_lvo::Cause, 180u);
    CHECK_EQ(exec_lvo::AllocMem, 198u);
    CHECK_EQ(exec_lvo::Allocate, 186u);
    CHECK_EQ(exec_lvo::Deallocate, 192u);
    CHECK_EQ(exec_lvo::AllocAbs, 204u);
    CHECK_EQ(exec_lvo::FreeMem, 210u);
    CHECK_EQ(exec_lvo::AvailMem, 216u);
    CHECK_EQ(exec_lvo::AllocEntry, 222u);
    CHECK_EQ(exec_lvo::FreeEntry, 228u);
    CHECK_EQ(exec_lvo::Insert, 234u);
    CHECK_EQ(exec_lvo::AddHead, 240u);
    CHECK_EQ(exec_lvo::AddTail, 246u);
    CHECK_EQ(exec_lvo::Remove, 252u);
    CHECK_EQ(exec_lvo::RemHead, 258u);
    CHECK_EQ(exec_lvo::RemTail, 264u);
    CHECK_EQ(exec_lvo::Enqueue, 270u);
    CHECK_EQ(exec_lvo::FindName, 276u);
    CHECK_EQ(exec_lvo::FindTask, 294u);
    CHECK_EQ(exec_lvo::SetSignal, 306u);
    CHECK_EQ(exec_lvo::Wait, 318u);
    CHECK_EQ(exec_lvo::Signal, 324u);
    CHECK_EQ(exec_lvo::AllocSignal, 330u);
    CHECK_EQ(exec_lvo::FreeSignal, 336u);
    CHECK_EQ(exec_lvo::AllocTrap, 342u);
    CHECK_EQ(exec_lvo::FreeTrap, 348u);
    CHECK_EQ(exec_lvo::AddPort, 354u);
    CHECK_EQ(exec_lvo::RemPort, 360u);
    CHECK_EQ(exec_lvo::PutMsg, 366u);
    CHECK_EQ(exec_lvo::GetMsg, 372u);
    CHECK_EQ(exec_lvo::ReplyMsg, 378u);
    CHECK_EQ(exec_lvo::WaitPort, 384u);
    CHECK_EQ(exec_lvo::FindPort, 390u);
    CHECK_EQ(exec_lvo::AddLibrary, 396u);
    CHECK_EQ(exec_lvo::RemLibrary, 402u);
    CHECK_EQ(exec_lvo::OldOpenLibrary, 408u);
    CHECK_EQ(exec_lvo::CloseLibrary, 414u);
    CHECK_EQ(exec_lvo::SumLibrary, 426u);
    CHECK_EQ(exec_lvo::RawDoFmt, 522u);
    CHECK_EQ(exec_lvo::GetCC, 528u);
    CHECK_EQ(exec_lvo::OpenLibrary, 552u);
    CHECK_EQ(exec_lvo::SumKickData, 612u);
    CHECK_EQ(exec_lvo::AddMemList, 618u);
    CHECK_EQ(exec_lvo::CopyMem, 624u);
    CHECK_EQ(exec_lvo::CopyMemQuick, 630u);
    CHECK_EQ(exec_lvo::CacheClearU, 636u);
    CHECK_EQ(exec_lvo::CacheClearE, 642u);
    CHECK_EQ(exec_lvo::CacheControl, 648u);
    CHECK_EQ(exec_lvo::CreateMsgPort, 666u);
    CHECK_EQ(exec_lvo::DeleteMsgPort, 672u);
    CHECK_EQ(exec_lvo::AllocVec, 684u);
    CHECK_EQ(exec_lvo::FreeVec, 690u);
    CHECK_EQ(exec_lvo::CreatePool, 696u);
    CHECK_EQ(exec_lvo::DeletePool, 702u);
    CHECK_EQ(exec_lvo::AllocPooled, 708u);
    CHECK_EQ(exec_lvo::FreePooled, 714u);
    CHECK_EQ(exec_lvo::StackSwap, 732u);
    CHECK_EQ(exec_lvo::CachePreDMA, 762u);
    CHECK_EQ(exec_lvo::CachePostDMA, 768u);
    CHECK_EQ(exec_lvo::AddMemHandler, 774u);
    CHECK_EQ(exec_lvo::RemMemHandler, 780u);
    CHECK_EQ(exec_lvo::NewMinList, 828u);
    CHECK_EQ(lib_lvo::Open, 6u);
    CHECK_EQ(lib_lvo::Close, 12u);
    CHECK_EQ(lib_lvo::Expunge, 18u);
    CHECK_EQ(lib_lvo::Reserved, 24u);

    // Node and List.
    CHECK_EQ(LN_SUCC, 0u);
    CHECK_EQ(LN_PRED, 4u);
    CHECK_EQ(LN_TYPE, 8u);
    CHECK_EQ(LN_PRI, 9u);
    CHECK_EQ(LN_NAME, 10u);
    CHECK_EQ(LN_SIZE, 14u);
    CHECK_EQ(LH_HEAD, 0u);
    CHECK_EQ(LH_TAIL, 4u);
    CHECK_EQ(LH_TAILPRED, 8u);
    CHECK_EQ(LH_TYPE, 12u);
    CHECK_EQ(LH_SIZE, 14u);

    // Library: a Node, then UBYTE flags, UBYTE pad, four UWORDs, APTR, ULONG, UWORD.
    u32 at = LN_SIZE;
    CHECK_EQ(LIB_FLAGS, at);
    at += 2;
    CHECK_EQ(LIB_NEGSIZE, at);
    CHECK_EQ(LIB_POSSIZE, at + 2);
    CHECK_EQ(LIB_VERSION, at + 4);
    CHECK_EQ(LIB_REVISION, at + 6);
    at += 8;
    CHECK_EQ(LIB_IDSTRING, at);
    CHECK_EQ(LIB_SUM, at + 4);
    CHECK_EQ(LIB_OPENCNT, at + 8);
    CHECK_EQ(LIB_SIZE, at + 10);
    CHECK_EQ(LIB_SIZE, 34u);

    // ExecBase, field by field from the Library node on.
    constexpr u32 kIntVector = 12;
    constexpr u32 kSoftIntList = 16;
    at = LIB_SIZE;
    CHECK_EQ(SoftVer, at);
    at += 2 + 2 + 4 + 5 * 4;  // SoftVer, LowMemChkSum, ChkBase, captures and stack bounds
    CHECK_EQ(MaxLocMem, at);
    at += 5 * 4 + 2 + 16 * kIntVector;  // MaxLocMem..MaxExtMem, ChkSum, IntVects
    CHECK_EQ(ThisTask, at);
    at += 4 + 4 + 4 + 2 + 2 + 2;  // ThisTask, IdleCount, DispCount, Quantum, Elapsed, SysFlags
    CHECK_EQ(IDNestCnt, at);
    CHECK_EQ(TDNestCnt, at + 1);
    at += 2;
    CHECK_EQ(AttnFlags, at);
    at += 2 + 2 + 4 + 4 + 4 + 4 + 4 + 2;  // AttnFlags..TaskTrapAlloc
    CHECK_EQ(MemList, at);
    CHECK_EQ(ResourceList, at + 1 * LH_SIZE);
    CHECK_EQ(DeviceList, at + 2 * LH_SIZE);
    CHECK_EQ(IntrList, at + 3 * LH_SIZE);
    CHECK_EQ(LibList, at + 4 * LH_SIZE);
    CHECK_EQ(PortList, at + 5 * LH_SIZE);
    CHECK_EQ(TaskReady, at + 6 * LH_SIZE);
    CHECK_EQ(TaskWait, at + 7 * LH_SIZE);
    at += 8 * LH_SIZE;
    CHECK_EQ(SoftInts, at);
    at += 5 * kSoftIntList + 4 * 4;  // SoftInts, LastAlert
    CHECK_EQ(VBlankFrequency, at);
    CHECK_EQ(PowerSupplyFrequency, at + 1);
    at += 2;
    CHECK_EQ(SemaphoreList, at);
    CHECK_EQ(KickMemPtr, at + LH_SIZE);
    CHECK_EQ(KickTagPtr, KickMemPtr + 4);
    CHECK_EQ(KickCheckSum, KickTagPtr + 4);
    at += LH_SIZE + 4 + 4 + 4 + 2 + 4 + 4;  // ..KickCheckSum, ex_Pad0, LaunchPoint, RamLibPrivate
    CHECK_EQ(ex_EClockFrequency, at);
    at += 4 + 4 + 4 + 5 * 4 + 4 + 3 * 4 + 12 + 4;  // ..ex_MemHandler
    CHECK_EQ(SYSBASESIZE, at);
    // The well-known absolute offsets.
    CHECK_EQ(ThisTask, 0x114u);
    CHECK_EQ(AttnFlags, 0x128u);
    CHECK_EQ(LibList, 0x17Au);
    CHECK_EQ(VBlankFrequency, 0x212u);
    CHECK_EQ(ex_EClockFrequency, 0x238u);
    CHECK_EQ(SYSBASESIZE, 0x278u);
    CHECK_EQ(ResModules, AttnFlags + 4);  // past AttnResched
    CHECK_EQ(ResModules, 0x12Cu);
    CHECK_EQ(ex_MemHandlers, SYSBASESIZE - 4 - MLH_SIZE);
    CHECK_EQ(ex_MemHandler, SYSBASESIZE - 4);

    // MemHandlerData and the handlers' answers.
    CHECK_EQ(MEMF_NO_EXPUNGE, 0x80000000u);
    CHECK_EQ(memh_RequestSize, 0u);
    CHECK_EQ(memh_RequestFlags, 4u);
    CHECK_EQ(memh_Flags, 8u);
    CHECK_EQ(memh_SIZEOF, 12u);
    CHECK_EQ(MEMHF_RECYCLE, 1u);
    CHECK_EQ(MEM_DID_NOTHING, 0u);
    CHECK_EQ(MEM_ALL_DONE, 0xFFFFFFFFu);
    CHECK_EQ(MEM_TRY_AGAIN, 1u);

    // MemHeader, MemChunk, Resident, Task.
    CHECK_EQ(MH_ATTRIBUTES, LN_SIZE);
    CHECK_EQ(MH_FIRST, 16u);
    CHECK_EQ(MH_LOWER, 20u);
    CHECK_EQ(MH_UPPER, 24u);
    CHECK_EQ(MH_FREE, 28u);
    CHECK_EQ(MH_SIZE, 32u);
    CHECK_EQ(MC_NEXT, 0u);
    CHECK_EQ(MC_BYTES, 4u);
    CHECK_EQ(MC_SIZE, 8u);
    CHECK_EQ(ML_NUMENTRIES, 14u);
    CHECK_EQ(ML_ME, 16u);
    CHECK_EQ(ME_ADDR, 0u);
    CHECK_EQ(ME_LENGTH, 4u);
    CHECK_EQ(ME_SIZE, 8u);
    CHECK_EQ(RT_MATCHWORD, 0u);
    CHECK_EQ(RT_MATCHTAG, 2u);
    CHECK_EQ(RT_ENDSKIP, 6u);
    CHECK_EQ(RT_FLAGS, 10u);
    CHECK_EQ(RT_VERSION, 11u);
    CHECK_EQ(RT_TYPE, 12u);
    CHECK_EQ(RT_PRI, 13u);
    CHECK_EQ(RT_NAME, 14u);
    CHECK_EQ(RT_IDSTRING, 18u);
    CHECK_EQ(RT_INIT, 22u);
    CHECK_EQ(RT_SIZE, 26u);
    CHECK_EQ(TC_SIGALLOC, LN_SIZE + 4);
    CHECK_EQ(TC_SIGWAIT, 22u);
    CHECK_EQ(TC_SIGRECVD, 26u);
    CHECK_EQ(TC_SIZE, 92u);
    CHECK_EQ(mp_Flags, 14u);
    CHECK_EQ(mp_SigBit, 15u);
    CHECK_EQ(mp_SigTask, 16u);
    CHECK_EQ(mp_MsgList, 20u);
    CHECK_EQ(MP_SIZE, 34u);
    CHECK_EQ(mn_ReplyPort, 14u);
    CHECK_EQ(mn_Length, 18u);
    CHECK_EQ(MN_SIZE, 20u);
    CHECK_EQ(PA_SIGNAL, 0u);
    CHECK_EQ(PA_SOFTINT, 1u);
    CHECK_EQ(PA_IGNORE, 2u);

    CHECK_EQ(RTC_MATCHWORD, 0x4AFCu);
    CHECK_EQ(RTF_AUTOINIT, 0x80u);
    CHECK_EQ(MEMF_PUBLIC, 1u);
    CHECK_EQ(MEMF_CHIP, 2u);
    CHECK_EQ(MEMF_FAST, 4u);
    CHECK_EQ(MEMF_CLEAR, 0x10000u);
    CHECK_EQ(MEMF_LARGEST, 0x20000u);
    CHECK_EQ(MEMF_TOTAL, 0x80000u);
    CHECK_EQ(NT_TASK, 1u);
    CHECK_EQ(NT_DEVICE, 3u);
    CHECK_EQ(NT_MSGPORT, 4u);
    CHECK_EQ(NT_MESSAGE, 5u);
    CHECK_EQ(NT_FREEMSG, 6u);
    CHECK_EQ(NT_REPLYMSG, 7u);
    CHECK_EQ(NT_RESOURCE, 8u);
    CHECK_EQ(NT_LIBRARY, 9u);
    CHECK_EQ(NT_MEMORY, 10u);
    CHECK_EQ(NT_SOFTINT, 11u);
    CHECK_EQ(SH_SIZE, 16u);
    CHECK_EQ(SIH_QUEUES, 5u);
    CHECK_EQ(LIBF_SUMUSED, 4u);
    CHECK_EQ(LIBF_DELEXP, 8u);
}

// --- ExecBase -----------------------------------------------------------

void exec_base_is_built() {
    Rig r;
    const u32 base = r.base();
    CHECK(base >= kTestChipEnd && base < kTestGuestBytes);  // fast memory comes first
    CHECK_EQ(base & 3, 0u);
    CHECK_EQ(r.get32(4), base);
    CHECK_EQ(r.get8(base + LN_TYPE), NT_LIBRARY);
    CHECK(r.read_str(r.get32(base + LN_NAME)) == "exec.library");
    CHECK_EQ(r.get16(base + LIB_VERSION), 60u);
    CHECK_EQ(r.get16(base + LIB_REVISION), 1u);
    CHECK_EQ(r.get16(base + SoftVer), 1u);
    CHECK_EQ(r.get16(base + AttnFlags), 0u);
    CHECK_EQ(r.get16(base + LIB_POSSIZE), SYSBASESIZE);
    CHECK_EQ(r.get8(base + IDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(base + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get32(base + ThisTask), 0u);
    CHECK(r.read_str(r.get32(base + LIB_IDSTRING)) == "exec 60.1 (Hombre)\r\n");

    // exec is on its own library list, the memory headers on the memory list
    // by priority: fast memory, then chip memory.
    CHECK(r.walk(base + LibList) == std::vector<u32>{base});
    const std::vector<u32> headers = r.walk(base + MemList);
    CHECK_EQ(headers.size(), 2u);
    const u32 fast = headers[0];
    CHECK_EQ(r.get8(fast + LN_TYPE), NT_MEMORY);
    CHECK_EQ(r.get8(fast + LN_PRI), 0u);
    CHECK_EQ(r.get16(fast + MH_ATTRIBUTES), MEMF_FAST | MEMF_PUBLIC);
    CHECK(r.read_str(r.get32(fast + LN_NAME)) == "expansion memory");
    CHECK_EQ(r.get32(fast + MH_UPPER), kTestGuestBytes);
    CHECK(r.get32(fast + MH_LOWER) >= kTestChipEnd);
    CHECK(base > r.get32(fast + MH_LOWER));
    const u32 chip = headers[1];
    CHECK_EQ(r.get8(chip + LN_TYPE), NT_MEMORY);
    CHECK_EQ(r.get8(chip + LN_PRI), 0xF6u);
    CHECK_EQ(r.get16(chip + MH_ATTRIBUTES), MEMF_CHIP | MEMF_PUBLIC);
    CHECK(r.read_str(r.get32(chip + LN_NAME)) == "chip memory");
    CHECK_EQ(r.get32(chip + MH_UPPER), kTestChipEnd);
    CHECK(r.get32(chip + MH_LOWER) >= kFreeStart);
    // The other lists are empty.
    for (u32 list : {ResourceList, DeviceList, IntrList, PortList,
                     TaskReady, TaskWait, SemaphoreList}) {
        CHECK(r.walk(base + list).empty());
    }
    for (u32 q = 0; q < SIH_QUEUES; ++q) {
        CHECK(r.walk(base + SoftInts + q * SH_SIZE).empty());
    }
    // Every vector of the whole d16(A6) range is a word of a native.
    const u32 neg = r.get16(base + LIB_NEGSIZE);
    CHECK(neg >= 32766);
    for (u32 off = 2; off <= neg; off += 2) {
        const u32 word = r.get16(base - off);
        CHECK(word == 0x4E75 || (word & 0xF000) == 0xA000);
    }
    for (u32 lvo : {lib_lvo::Open, lib_lvo::Close, exec_lvo::AllocMem, exec_lvo::OpenLibrary,
                    exec_lvo::FreeVec}) {
        CHECK_EQ(r.get16(base - lvo) & 0xF000, 0xA000u);
        CHECK_EQ(r.get16(base - lvo + 2), 0x4E75u);
    }
    // The resident modules: exec's own tag, then the end of the array.
    const u32 modules = r.get32(base + ResModules);
    CHECK(modules > base);
    CHECK_EQ(modules & 3, 0u);
    const u32 tag = r.get32(modules);
    CHECK(tag > modules);
    CHECK_EQ(r.get32(modules + 4), 0u);
    CHECK_EQ(r.get16(tag + RT_MATCHWORD), RTC_MATCHWORD);
    CHECK_EQ(r.get32(tag + RT_MATCHTAG), tag);
    CHECK_EQ(r.get32(tag + RT_ENDSKIP), tag + RT_SIZE);
    CHECK_EQ(r.get8(tag + RT_FLAGS), 0u);
    CHECK_EQ(r.get8(tag + RT_VERSION), 60u);
    CHECK_EQ(r.get8(tag + RT_TYPE), NT_LIBRARY);
    CHECK_EQ(r.get8(tag + RT_PRI), 0u);
    CHECK_EQ(r.get32(tag + RT_NAME), r.get32(base + LN_NAME));
    CHECK(r.read_str(r.get32(tag + RT_IDSTRING)) == "exec 60.1 (Hombre)\r\n");
    CHECK_EQ(r.get32(tag + RT_INIT), 0u);
    // No low memory handler yet, and the private handler pointer is clear.
    CHECK(r.walk(base + ex_MemHandlers).empty());
    CHECK_EQ(r.get32(base + ex_MemHandler), 0u);
    CHECK(g_lines.empty());
}

void init_rejects_bad_ranges() {
    Rig r;
    CHECK(!g_exec.init(r.m, 0x100, 0x100000, 0x200000));  // over page 0 and the stubs
    CHECK(!g_exec.init(r.m, 0x20000, 0x10000, 0x200000));  // chip memory reversed
    CHECK(!g_exec.init(r.m, 0x20000, 0x100000, 0x80000));  // fast memory reversed
    CHECK(!g_exec.init(r.m, 0x20000, 0x100000, kTestGuestBytes + 8));  // past guest memory
    CHECK(!g_exec.init(r.m, 0x20000, kTestGuestBytes + 8, kTestGuestBytes + 8));
    CHECK(!g_exec.init(r.m, 0x20000, 0x21000, 0x21000));  // too small for ExecBase
    CHECK(!g_exec.init(r.m, 0x20000, 0x100000, 0x100010));  // fast too small for a header
    Machine bare{};
    CHECK(!g_exec.init(bare, 0x20000, 0x100000, 0x200000));  // no Jit
    CHECK(g_exec.init(r.m, 0x20003, 0x100003, 0x200000));
    CHECK(r.base() > 0x100003);
    CHECK_EQ(r.get32(4), r.base());
    CHECK_EQ(g_exec.type_of_mem(0x100100), MEMF_FAST | MEMF_PUBLIC);
    CHECK(g_exec.init(r.m, 0x20000, 0x100000, 0x100000));  // chip memory only
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), 0u);
    CHECK(g_exec.free_bytes(MEMF_CHIP) > 0);
    CHECK(r.base() < 0x100000);
    CHECK_EQ(r.walk(r.base() + MemList).size(), 1u);
}

// --- memory -------------------------------------------------------------

void alloc_is_aligned_and_disjoint() {
    Rig r;
    const u32 a = g_exec.raw_alloc(100, MEMF_ANY);
    const u32 b = g_exec.raw_alloc(100, MEMF_PUBLIC);
    CHECK(a != 0);
    CHECK(b != 0);
    CHECK_EQ(a & 7, 0u);
    CHECK_EQ(b & 7, 0u);
    CHECK(a + 100 <= b || b + 100 <= a);
    CHECK(a >= kTestChipEnd && a + 100 <= kTestGuestBytes);
    // No region is both chip and fast memory, as on an Amiga.
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_PUBLIC | MEMF_CHIP | MEMF_FAST), 0u);
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_CHIP | MEMF_FAST), 0u);
    CHECK_EQ(g_exec.raw_alloc(0, MEMF_ANY), 0u);
    CHECK_EQ(g_exec.raw_alloc(0xFFFFFFFF, MEMF_ANY), 0u);
    CHECK_EQ(g_exec.raw_alloc(0xFFFFFFF9, MEMF_ANY), 0u);
    CHECK_EQ(g_exec.raw_alloc(kTestGuestBytes, MEMF_ANY), 0u);  // more than any region holds
    const u32 header = r.get32(r.base() + MemList);
    u32 total = 0;
    for (auto [at, bytes] : r.chunks()) {
        total += bytes;
    }
    CHECK_EQ(r.get32(header + MH_FREE), total);
}

// MEMF_REVERSE takes the block from the top of the highest free chunk that
// holds it, in the region the other flags pick, as exec has since V36.
void reverse_allocates_from_the_top() {
    Rig r;
    const u32 low = g_exec.raw_alloc(100, MEMF_CHIP);
    const u32 top = g_exec.raw_alloc(100, MEMF_CHIP | MEMF_REVERSE);
    const u32 below = g_exec.raw_alloc(100, MEMF_CHIP | MEMF_REVERSE | MEMF_CLEAR);
    CHECK(low != 0 && top != 0 && below != 0);
    CHECK_EQ(top & 7, 0u);
    CHECK(top + 104 <= kTestChipEnd);
    CHECK(top >= kTestChipEnd - 0x10000);
    CHECK_EQ(below + 104, top);
    CHECK(low < below);
    // Freed, the top comes back first.
    g_exec.raw_free(top, 100);
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_CHIP | MEMF_REVERSE), top);
    // A plain allocation still takes the lowest block that fits.
    CHECK(g_exec.raw_alloc(100, MEMF_CHIP) < below);
    // Without a type it finds fast memory first, and its top.
    const u32 fast = g_exec.raw_alloc(100, MEMF_REVERSE);
    CHECK(fast >= kTestGuestBytes - 0x10000 && fast + 104 <= kTestGuestBytes);
    CHECK(g_lines.empty());
}

void clear_zeroes_a_dirty_block() {
    Rig r;
    const u32 a = g_exec.raw_alloc(64, MEMF_ANY);
    for (u32 i = 0; i < 64; ++i) {
        r.put8(a + i, 0xEE);
    }
    g_exec.raw_free(a, 64);
    const u32 b = g_exec.raw_alloc(64, MEMF_CLEAR);
    CHECK_EQ(b, a);  // first fit gives the same block back
    for (u32 i = 0; i < 64; ++i) {
        CHECK_EQ(r.get8(b + i), 0u);
    }
}

void free_coalesces_and_survives_double_free() {
    Rig r;
    const auto before = r.chunks();
    CHECK_EQ(before.size(), 1u);
    const u32 a = g_exec.raw_alloc(40, MEMF_ANY);
    const u32 b = g_exec.raw_alloc(24, MEMF_ANY);
    const u32 c = g_exec.raw_alloc(1000, MEMF_ANY);
    g_exec.raw_free(b, 24);
    CHECK_EQ(r.chunks().size(), 2u);
    g_exec.raw_free(a, 40);  // merges with b
    CHECK_EQ(r.chunks().size(), 2u);
    CHECK(r.chunks()[0] == std::make_pair(a, 64u));
    CHECK(g_lines.empty());
    g_exec.raw_free(a, 40);  // already free
    CHECK(logged_containing("exec: FreeMem"));
    CHECK_EQ(r.chunks().size(), 2u);
    g_exec.raw_free(b + 8, 8);  // inside a free chunk
    CHECK_EQ(r.chunks().size(), 2u);
    g_exec.raw_free(c, 1000);  // merges both sides
    CHECK(r.chunks() == before);
    g_exec.raw_free(c, 1000);  // a double free once merged
    CHECK(r.chunks() == before);

    // Addresses and sizes exec never handed out.
    g_lines.clear();
    g_exec.raw_free(c + 3, 8);
    g_exec.raw_free(0x100, 8);
    g_exec.raw_free(kTestGuestBytes - 8, 16);
    g_exec.raw_free(kTestGuestBytes + 0x1000, 8);
    g_exec.raw_free(c, 0xFFFFFFFF);
    CHECK_EQ(g_lines.size(), 5u);
    CHECK(r.chunks() == before);
    g_exec.raw_free(0, 100);  // null is ignored quietly
    g_exec.raw_free(c, 0);
    CHECK_EQ(g_lines.size(), 5u);
}

void corrupt_free_list_fails_safely() {
    Rig r;
    const u32 a = g_exec.raw_alloc(64, MEMF_ANY);
    g_exec.raw_alloc(64, MEMF_ANY);
    g_exec.raw_free(a, 64);
    // The guest points the first chunk of the fast list at itself.
    r.put32(a + MC_NEXT, a);
    CHECK_EQ(g_exec.raw_alloc(4096, MEMF_FAST), 0u);
    CHECK(logged_containing("exec: memory list"));
    g_exec.raw_free(a + 128, 8);  // walks the same list
    // Odd and out of range links.
    r.put32(a + MC_NEXT, 0x00FFFFF1);
    CHECK_EQ(g_exec.raw_alloc(4096, MEMF_FAST), 0u);
    r.put32(a + MC_NEXT, 0);
    r.put32(a + MC_BYTES, 0xFFFFFFF8);  // runs past the region
    CHECK_EQ(g_exec.raw_alloc(128, MEMF_FAST), 0u);
    r.put32(a + MC_BYTES, 64);
    CHECK_EQ(g_exec.raw_alloc(64, MEMF_ANY), a);  // repaired
}

void memory_functions_through_vectors() {
    Rig r;
    r.cpu().d[0] = 100;
    r.cpu().d[1] = MEMF_CLEAR;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 a = r.cpu().d[0];
    CHECK(a != 0);
    CHECK_EQ(a & 7, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);

    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    const u32 avail = r.cpu().d[0];
    r.cpu().d[1] = MEMF_TOTAL;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.region_bytes(MEMF_ANY));
    r.cpu().d[1] = MEMF_LARGEST;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK(r.cpu().d[0] <= avail && r.cpu().d[0] > 0);

    r.cpu().a[1] = a;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], avail + 104);

    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // AllocVec keeps the size, FreeVec gives it all back.
    r.cpu().d[0] = 30;
    r.cpu().d[1] = MEMF_CLEAR;
    CHECK_EQ(r.exec(exec_lvo::AllocVec), ExitReason::Halt);
    const u32 v = r.cpu().d[0];
    CHECK(v != 0);
    CHECK_EQ(v & 7, 0u);
    CHECK(r.get32(v - 4) >= 30);
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK(r.cpu().d[0] < avail + 104);
    r.cpu().a[1] = v;
    CHECK_EQ(r.exec(exec_lvo::FreeVec), ExitReason::Halt);
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], avail + 104);
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FreeVec), ExitReason::Halt);  // FreeVec(NULL)
    r.cpu().d[0] = 0xFFFFFFFC;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocVec), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    // FreeVec of a pointer whose hidden size is out of the guest's reach.
    r.cpu().a[1] = 0x00FFFFFE;
    CHECK_EQ(r.exec(exec_lvo::FreeVec), ExitReason::Halt);
    r.cpu().a[1] = 2;
    CHECK_EQ(r.exec(exec_lvo::FreeVec), ExitReason::Halt);
    CHECK(logged_containing("exec: FreeMem"));
}

void alloc_entry_fills_a_mem_list_and_free_entry_empties_it() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    const u32 list = kData;
    r.put16(list + ML_NUMENTRIES, 3);
    r.put32(list + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_LENGTH, 16);
    r.put32(list + ML_ME + ME_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_SIZE + ME_LENGTH, 32);
    r.put32(list + ML_ME + 2 * ME_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + 2 * ME_SIZE + ME_LENGTH, 24);
    r.cpu().a[0] = list;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    const u32 made = r.cpu().d[0];
    CHECK(made != 0);
    CHECK(made < 0x80000000u);
    CHECK_EQ(r.get8(made + LN_TYPE), NT_MEMORY);
    CHECK_EQ(r.get16(made + ML_NUMENTRIES), 3u);
    const u32 blocks[3] = {r.get32(made + ML_ME), r.get32(made + ML_ME + ME_SIZE),
                           r.get32(made + ML_ME + 2 * ME_SIZE)};
    const u32 lengths[3] = {r.get32(made + ML_ME + ME_LENGTH),
                            r.get32(made + ML_ME + ME_SIZE + ME_LENGTH),
                            r.get32(made + ML_ME + 2 * ME_SIZE + ME_LENGTH)};
    CHECK(blocks[0] != 0 && blocks[1] != 0 && blocks[2] != 0);
    CHECK_EQ(lengths[0], 16u);
    CHECK_EQ(lengths[1], 32u);
    CHECK_EQ(lengths[2], 24u);
    for (const u32 block : blocks) {
        CHECK_EQ(r.get32(block), 0u);  // MEMF_CLEAR
    }

    r.cpu().a[0] = made;
    CHECK_EQ(r.exec(exec_lvo::FreeEntry), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(), before);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::FreeEntry), ExitReason::Halt);  // FreeEntry(NULL)

    // An entry that cannot be allocated frees what came before it and
    // answers its requirements with bit 31 set.
    const u32 failure = kData + 0x100;
    r.put16(failure + ML_NUMENTRIES, 2);
    r.put32(failure + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(failure + ML_ME + ME_LENGTH, 8);
    r.put32(failure + ML_ME + ME_SIZE, MEMF_CHIP | MEMF_CLEAR);
    r.put32(failure + ML_ME + ME_SIZE + ME_LENGTH, 0x7FFFFFF0);
    r.cpu().a[0] = failure;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], (MEMF_CHIP | MEMF_CLEAR) | 0x80000000u);
    CHECK_EQ(g_exec.free_bytes(), before);

    // No entries make an empty MemList that FreeEntry takes again.
    r.put16(failure + ML_NUMENTRIES, 0);
    r.cpu().a[0] = failure;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    r.cpu().a[0] = r.cpu().d[0];
    CHECK_EQ(r.exec(exec_lvo::FreeEntry), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(), before);
}

// --- chip and fast memory -----------------------------------------------

bool in_chip(u32 at, u32 bytes) {
    return at >= kFreeStart && at + bytes <= kTestChipEnd;
}

bool in_fast(u32 at, u32 bytes) {
    return at >= kTestChipEnd && at + bytes <= kTestGuestBytes;
}

u32 avail_through_vector(Rig& r, u32 flags) {
    r.cpu().d[1] = flags;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    return r.cpu().d[0];
}

u32 type_through_vector(Rig& r, u32 address) {
    r.cpu().a[1] = address;
    CHECK_EQ(r.exec(exec_lvo::TypeOfMem), ExitReason::Halt);
    return r.cpu().d[0];
}

// --- memory pools -----------------------------------------------------

u32 create_pool(Rig& r, u32 flags, u32 puddle, u32 thresh) {
    r.cpu().d[0] = flags;
    r.cpu().d[1] = puddle;
    r.cpu().d[2] = thresh;
    CHECK_EQ(r.exec(exec_lvo::CreatePool), ExitReason::Halt);
    return r.cpu().d[0];
}

u32 alloc_pooled(Rig& r, u32 pool, u32 bytes) {
    r.cpu().a[0] = pool;
    r.cpu().d[0] = bytes;
    CHECK_EQ(r.exec(exec_lvo::AllocPooled), ExitReason::Halt);
    return r.cpu().d[0];
}

void free_pooled(Rig& r, u32 pool, u32 memory, u32 bytes) {
    r.cpu().a[0] = pool;
    r.cpu().a[1] = memory;
    r.cpu().d[0] = bytes;
    CHECK_EQ(r.exec(exec_lvo::FreePooled), ExitReason::Halt);
}

void delete_pool(Rig& r, u32 pool) {
    r.cpu().a[0] = pool;
    CHECK_EQ(r.exec(exec_lvo::DeletePool), ExitReason::Halt);
}

void pools_create_allocate_free_and_delete() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    CHECK(pool != 0);
    CHECK_EQ(pool & 7, 0u);
    const u32 a = alloc_pooled(r, pool, 100);
    const u32 b = alloc_pooled(r, pool, 3);
    CHECK(a != 0 && b != 0);
    CHECK(a != b);
    CHECK_EQ(a & 7, 0u);
    CHECK_EQ(b & 7, 0u);
    CHECK(b + 3 <= a || a + 100 <= b);
    CHECK(g_exec.free_bytes() < before);
    // Both blocks are usable memory.
    for (u32 i = 0; i < 100; ++i) {
        r.put8(a + i, 0xAA);
    }
    free_pooled(r, pool, a, 100);
    free_pooled(r, pool, b, 3);
    delete_pool(r, pool);
    CHECK_EQ(g_exec.free_bytes(), before);
    CHECK(g_lines.empty());
}

void a_pool_gives_its_blocks_the_requirements_it_was_made_with() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    // Dirty memory first, so that a zero is the pool's doing.
    const u32 dirty = g_exec.raw_alloc(256, MEMF_PUBLIC);
    for (u32 i = 0; i < 256; ++i) {
        r.put8(dirty + i, 0xFF);
    }
    g_exec.raw_free(dirty, 256);
    const u32 clear = create_pool(r, MEMF_PUBLIC | MEMF_CLEAR, 1024, 512);
    CHECK(clear != 0);
    for (u32 round = 0; round < 3; ++round) {
        const u32 block = alloc_pooled(r, clear, 200);
        CHECK(block != 0);
        for (u32 i = 0; i < 200; ++i) {
            CHECK_EQ(r.get8(block + i), 0u);
            r.put8(block + i, 0xFF);
        }
        free_pooled(r, clear, block, 200);
    }
    delete_pool(r, clear);

    const u32 chip = create_pool(r, MEMF_CHIP, 1024, 512);
    const u32 fast = create_pool(r, MEMF_FAST, 1024, 512);
    CHECK(chip != 0 && fast != 0);
    const u32 in_chip_block = alloc_pooled(r, chip, 64);
    const u32 in_fast_block = alloc_pooled(r, fast, 64);
    CHECK(in_chip(in_chip_block, 64));
    CHECK(in_fast(in_fast_block, 64));
    // The pool's header takes no requirement from the pool.
    CHECK(in_fast(chip, 16));
    CHECK(in_fast(fast, 16));
    CHECK_EQ(type_through_vector(r, in_chip_block) & MEMF_CHIP, MEMF_CHIP);
    CHECK_EQ(type_through_vector(r, in_fast_block) & MEMF_FAST, MEMF_FAST);
    delete_pool(r, chip);
    delete_pool(r, fast);
    CHECK_EQ(g_exec.free_bytes(), before);
}

void a_pool_of_fast_memory_is_made_with_no_fast_memory_left() {
    Rig r;
    const u32 fast_bytes = g_exec.free_bytes(MEMF_FAST);
    const u32 all_fast = g_exec.raw_alloc(fast_bytes, MEMF_FAST);
    CHECK(in_fast(all_fast, fast_bytes));
    // The header is made with no requirement; the blocks need the fast.
    const u32 pool = create_pool(r, MEMF_FAST, 1024, 512);
    CHECK(pool != 0);
    CHECK(in_chip(pool, 16));
    CHECK_EQ(alloc_pooled(r, pool, 64), 0u);
    delete_pool(r, pool);
    g_exec.raw_free(all_fast, fast_bytes);
}

void pool_creation_and_allocation_refuse_what_cannot_be_made() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    // The threshold may not exceed the puddle size.
    CHECK_EQ(create_pool(r, MEMF_PUBLIC, 100, 101), 0u);
    CHECK(create_pool(r, MEMF_PUBLIC, 100, 100) != 0);
    CHECK(g_exec.free_bytes() < before);
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    CHECK(pool != 0);
    CHECK_EQ(alloc_pooled(r, pool, 0), 0u);
    CHECK_EQ(alloc_pooled(r, pool, 0xFFFFFFFC), 0u);
    CHECK_EQ(alloc_pooled(r, pool, 0x7FFFFFF0), 0u);
    const u32 held = g_exec.free_bytes();
    CHECK(alloc_pooled(r, pool, 64) != 0);
    CHECK(g_exec.free_bytes() < held);
}

void pool_functions_ignore_null_arguments() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    delete_pool(r, 0);
    CHECK_EQ(alloc_pooled(r, 0, 64), 0u);
    free_pooled(r, 0, 0x2000, 64);
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    CHECK(pool != 0);
    const u32 held = g_exec.free_bytes();
    free_pooled(r, pool, 0, 64);
    CHECK_EQ(g_exec.free_bytes(), held);
    delete_pool(r, pool);
    CHECK_EQ(g_exec.free_bytes(), before);
    CHECK(g_lines.empty());
}

void deleting_a_pool_frees_every_block_still_in_it() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    const u32 pool = create_pool(r, MEMF_PUBLIC | MEMF_CLEAR, 1024, 512);
    CHECK(pool != 0);
    u32 blocks[20] = {};
    for (u32 i = 0; i < 20; ++i) {
        blocks[i] = alloc_pooled(r, pool, 10 + i * 40);
        CHECK(blocks[i] != 0);
    }
    free_pooled(r, pool, blocks[7], 10 + 7 * 40);
    free_pooled(r, pool, blocks[0], 10);
    free_pooled(r, pool, blocks[19], 10 + 19 * 40);
    CHECK(g_exec.free_bytes() < before);
    delete_pool(r, pool);
    CHECK_EQ(g_exec.free_bytes(), before);
    CHECK(g_lines.empty());
}

// DeletePool follows the chain only while it holds the pool's blocks: one
// that leads back into itself is logged once and left.
void deleting_a_pool_stops_at_the_first_bad_block() {
    Rig r;
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    const u32 first = alloc_pooled(r, pool, 64);
    const u32 second = alloc_pooled(r, pool, 64);
    CHECK(first != 0 && second != 0);
    // The chain runs second, first, second, first, and so on.
    r.put32(first - 16, second - 16);
    g_lines.clear();
    delete_pool(r, pool);
    CHECK_EQ(g_lines.size(), 1u);
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
}

void a_foreign_block_is_ignored_by_free_pooled() {
    Rig r;
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    const u32 other = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    const u32 mine = alloc_pooled(r, pool, 64);
    const u32 theirs = alloc_pooled(r, other, 64);
    const u32 plain = g_exec.raw_alloc(64, MEMF_PUBLIC);
    CHECK(mine != 0 && theirs != 0 && plain != 0);
    const u32 held = g_exec.free_bytes();
    g_lines.clear();
    free_pooled(r, pool, theirs, 64);          // another pool's block
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    g_lines.clear();
    free_pooled(r, pool, plain, 64);           // not a pooled block at all
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    g_lines.clear();
    free_pooled(r, pool, mine + 4, 64);        // inside a block, not its start
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    g_lines.clear();
    free_pooled(r, pool, 0x00FFFFFE, 64);      // out of the guest's reach
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    CHECK_EQ(g_exec.free_bytes(), held);
    // The blocks are all still where they were: a second pool frees them.
    free_pooled(r, other, theirs, 64);
    CHECK(g_exec.free_bytes() > held);
    // A block freed twice is a foreign block the second time.
    g_lines.clear();
    free_pooled(r, other, theirs, 64);
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    g_exec.raw_free(plain, 64);
    delete_pool(r, pool);
    delete_pool(r, other);
}

void free_pooled_trusts_the_size_it_kept() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    const u32 block = alloc_pooled(r, pool, 100);
    const u32 held = g_exec.free_bytes();
    free_pooled(r, pool, block, 4);             // far too small
    CHECK(g_exec.free_bytes() > held);
    const u32 big = alloc_pooled(r, pool, 100);
    free_pooled(r, pool, big, 0x100000);        // far too big
    delete_pool(r, pool);
    CHECK_EQ(g_exec.free_bytes(), before);
    CHECK(g_lines.empty());
}

// FreePooled finds a block by the header in front of it, not by walking
// the pool's chain: freeing the oldest of many blocks first stays quick.
void free_pooled_does_not_walk_the_chain() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    const u32 pool = create_pool(r, MEMF_PUBLIC, 4096, 2048);
    CHECK(pool != 0);
    constexpr u32 kBlocks = 20000;
    std::vector<u32> blocks;
    for (u32 i = 0; i < kBlocks; ++i) {
        blocks.push_back(g_exec.alloc_pooled(pool, 8));
        CHECK(blocks.back() != 0);
    }
    const auto start = std::chrono::steady_clock::now();
    for (const u32 block : blocks) {
        g_exec.free_pooled(pool, block, 8);
    }
    const auto taken = std::chrono::steady_clock::now() - start;
    CHECK(taken < std::chrono::milliseconds(500));
    CHECK(g_lines.empty());
    delete_pool(r, pool);
    CHECK_EQ(g_exec.free_bytes(), before);
}

void a_patched_create_pool_is_called() {
    Rig r;
    // MOVEQ #42,D0 ; RTS
    r.code(kSub, {0x702A, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::CreatePool;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    CHECK_EQ(create_pool(r, MEMF_PUBLIC, 4096, 2048), 42u);
}

void pool_functions_are_patchable_gates() {
    Rig r;
    const u32 pairs[4] = {exec_lvo::CreatePool, exec_lvo::DeletePool, exec_lvo::AllocPooled,
                          exec_lvo::FreePooled};
    for (const u32 lvo : pairs) {
        const u32 vec = r.base() - lvo;
        const u32 word = r.get32(vec);
        // RTS
        r.code(kSub, {0x4E75});
        r.cpu().a[1] = r.base();
        r.cpu().a[0] = 0 - lvo;
        r.cpu().d[0] = kSub;
        CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        CHECK(r.cpu().d[0] != 0);
        CHECK(r.get32(vec) != word);
    }
}

void requirements_choose_the_region() {
    Rig r;
    const u32 chip = g_exec.raw_alloc(100, MEMF_CHIP);
    const u32 fast = g_exec.raw_alloc(100, MEMF_FAST);
    const u32 any = g_exec.raw_alloc(100, MEMF_ANY);
    const u32 pub = g_exec.raw_alloc(100, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 chip_pub = g_exec.raw_alloc(100, MEMF_PUBLIC | MEMF_CHIP);
    CHECK(in_chip(chip, 100));
    CHECK(in_fast(fast, 100));
    CHECK(in_fast(any, 100));  // fast memory has the higher priority
    CHECK(in_fast(pub, 100));
    CHECK(in_chip(chip_pub, 100));
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_CHIP | MEMF_FAST), 0u);
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_PUBLIC | MEMF_CHIP | MEMF_FAST), 0u);
}

// A program owns the first megabyte, as both modes give it: exec's chip
// memory starts above it.
void chip_memory_starts_above_one_megabyte() {
    constexpr u32 kProgramFreeStart = 0x100000;
    Rig r(kProgramFreeStart);
    for (u32 i = 0; i < 32; ++i) {
        const u32 block = g_exec.alloc_mem(1024, MEMF_CHIP | MEMF_CLEAR);
        CHECK(block >= kProgramFreeStart);
        CHECK(g_exec.free_mem(block, 1024));
    }
}

void full_fast_memory_falls_back_to_chip() {
    Rig r;
    const u32 fast_bytes = g_exec.free_bytes(MEMF_FAST);
    const u32 chip_bytes = g_exec.free_bytes(MEMF_CHIP);
    const u32 all_fast = g_exec.raw_alloc(fast_bytes, MEMF_FAST);
    CHECK(in_fast(all_fast, fast_bytes));
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), 0u);
    CHECK_EQ(g_exec.raw_alloc(100, MEMF_FAST), 0u);
    const u32 any = g_exec.raw_alloc(100, MEMF_ANY);
    const u32 pub = g_exec.raw_alloc(100, MEMF_PUBLIC);
    CHECK(in_chip(any, 100));
    CHECK(in_chip(pub, 100));
    CHECK(in_chip(g_exec.raw_alloc(100, MEMF_CHIP), 100));
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip_bytes - 3 * 104);

    // Freed fast memory is preferred again.
    g_exec.raw_free(all_fast, fast_bytes);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_bytes);
    CHECK(in_fast(g_exec.raw_alloc(100, MEMF_ANY), 100));
}

void avail_mem_counts_the_matching_regions() {
    Rig r;
    const u32 chip_free = avail_through_vector(r, MEMF_CHIP);
    const u32 fast_free = avail_through_vector(r, MEMF_FAST);
    CHECK(chip_free > 0);
    CHECK(fast_free > 0);
    CHECK_EQ(avail_through_vector(r, MEMF_ANY), chip_free + fast_free);
    CHECK_EQ(avail_through_vector(r, MEMF_PUBLIC), chip_free + fast_free);
    CHECK_EQ(avail_through_vector(r, MEMF_CHIP | MEMF_FAST), 0u);
    CHECK_EQ(g_exec.free_bytes(), chip_free + fast_free);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip_free);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_free);

    CHECK_EQ(avail_through_vector(r, MEMF_CHIP | MEMF_TOTAL), r.region_bytes(MEMF_CHIP));
    CHECK_EQ(avail_through_vector(r, MEMF_FAST | MEMF_TOTAL), r.region_bytes(MEMF_FAST));
    CHECK_EQ(avail_through_vector(r, MEMF_TOTAL), r.region_bytes(MEMF_ANY));
    CHECK_EQ(avail_through_vector(r, MEMF_CHIP | MEMF_LARGEST), chip_free);
    CHECK_EQ(avail_through_vector(r, MEMF_FAST | MEMF_LARGEST), fast_free);
    const u32 largest = chip_free > fast_free ? chip_free : fast_free;
    CHECK_EQ(avail_through_vector(r, MEMF_LARGEST), largest);

    // The largest block shrinks when a block splits the free list in two.
    const u32 first = g_exec.raw_alloc(64, MEMF_CHIP);
    const u32 second = g_exec.raw_alloc(64, MEMF_CHIP);
    CHECK(g_exec.raw_alloc(64, MEMF_CHIP) != 0);
    g_exec.raw_free(first, 64);
    CHECK_EQ(avail_through_vector(r, MEMF_CHIP), chip_free - 128);
    CHECK_EQ(avail_through_vector(r, MEMF_CHIP | MEMF_LARGEST), chip_free - 192);
    CHECK_EQ(avail_through_vector(r, MEMF_FAST), fast_free);
    g_exec.raw_free(second, 64);
    CHECK_EQ(avail_through_vector(r, MEMF_CHIP), chip_free - 64);
}

void total_bytes_counts_the_region_sizes() {
    Rig r;
    CHECK_EQ(g_exec.total_bytes(MEMF_CHIP), r.region_bytes(MEMF_CHIP));
    CHECK_EQ(g_exec.total_bytes(MEMF_FAST), r.region_bytes(MEMF_FAST));
    CHECK_EQ(g_exec.total_bytes(), r.region_bytes(MEMF_ANY));
    CHECK_EQ(g_exec.total_bytes(MEMF_CHIP), g_exec.total_bytes(MEMF_CHIP | MEMF_PUBLIC));
    CHECK(g_exec.total_bytes(MEMF_CHIP) >= g_exec.free_bytes(MEMF_CHIP));

    // Allocating does not change a region's size.
    const u32 chip_total = g_exec.total_bytes(MEMF_CHIP);
    CHECK(g_exec.raw_alloc(64, MEMF_CHIP) != 0);
    CHECK_EQ(g_exec.total_bytes(MEMF_CHIP), chip_total);
}

void type_of_mem_names_the_region() {
    Rig r;
    const u32 chip = g_exec.raw_alloc(64, MEMF_CHIP);
    const u32 fast = g_exec.raw_alloc(64, MEMF_FAST);
    const u32 chip_type = MEMF_CHIP | MEMF_PUBLIC;
    const u32 fast_type = MEMF_FAST | MEMF_PUBLIC;
    CHECK_EQ(type_through_vector(r, chip), chip_type);
    CHECK_EQ(type_through_vector(r, fast), fast_type);
    CHECK_EQ(g_exec.type_of_mem(chip + 63), chip_type);
    CHECK_EQ(g_exec.type_of_mem(fast + 63), fast_type);
    CHECK_EQ(g_exec.type_of_mem(r.base()), fast_type);
    CHECK_EQ(g_exec.type_of_mem(kTestChipEnd - 8), chip_type);
    CHECK_EQ(g_exec.type_of_mem(kTestChipEnd + MH_SIZE), fast_type);
    CHECK_EQ(g_exec.type_of_mem(kTestGuestBytes - 8), fast_type);

    // Page 0, the memory headers, and what lies past the guest are in no region.
    CHECK_EQ(type_through_vector(r, 0), 0u);
    CHECK_EQ(g_exec.type_of_mem(kCode), 0u);
    CHECK_EQ(g_exec.type_of_mem(kFreeStart), 0u);
    CHECK_EQ(g_exec.type_of_mem(kTestChipEnd), 0u);
    CHECK_EQ(type_through_vector(r, kTestGuestBytes), 0u);
    CHECK_EQ(g_exec.type_of_mem(0xFFFFFFFF), 0u);
}

// Chip memory that reaches past the hardware's addresses is a region below
// them and one above, and none of it is ever given out.
void chip_memory_leaves_the_hardware_out() {
    constexpr u32 kBytes = 24u << 20;
    constexpr u32 kChipEnd = 18u << 20;
    std::vector<u8> memory(kBytes);
    Rig r;
    r.m.mem = GuestMemory{memory.data(), kBytes};
    CHECK(g_exec.init(r.m, kFreeStart, kChipEnd, kBytes));
    const u32 chip = MEMF_CHIP | MEMF_PUBLIC;
    CHECK_EQ(g_exec.type_of_mem(kHardwareStart - 8), chip);
    for (u32 at : {kHardwareStart, 0xBFE001u, 0xDFF000u, kHardwareEnd - 1}) {
        CHECK_EQ(g_exec.type_of_mem(at), 0u);
    }
    CHECK_EQ(g_exec.type_of_mem(kHardwareEnd + MH_SIZE), chip);
    // Programs that walk the memory list find only the chip below the
    // hardware, and the fast memory.
    const auto at32 = [&](u32 a) {
        return u32{memory[a]} << 24 | u32{memory[a + 1]} << 16 | u32{memory[a + 2]} << 8 | memory[a + 3];
    };
    u32 listed = 0;
    for (u32 n = at32(g_exec.exec_base() + MemList + LH_HEAD); at32(n + LN_SUCC) != 0 && listed < 16;
         n = at32(n + LN_SUCC), ++listed) {
        const u32 attributes = u32{memory[n + MH_ATTRIBUTES]} << 8 | memory[n + MH_ATTRIBUTES + 1];
        CHECK(n < kHardwareStart || (attributes & MEMF_FAST) != 0);
    }
    CHECK_EQ(listed, 2u);
    const u32 total = (kHardwareStart - kFreeStart - MH_SIZE) +
                      (kChipEnd - kHardwareEnd - MH_SIZE);
    CHECK_EQ(g_exec.total_bytes(MEMF_CHIP), total);

    constexpr u32 kBlock = 256u << 10;
    u32 blocks = 0;
    for (u32 at = g_exec.raw_alloc(kBlock, MEMF_CHIP); at != 0;
         at = g_exec.raw_alloc(kBlock, MEMF_CHIP)) {
        CHECK(at + kBlock <= kHardwareStart || at >= kHardwareEnd);
        ++blocks;
    }
    CHECK(blocks >= total / kBlock - 1);
}

void free_mem_returns_blocks_to_their_region() {
    Rig r;
    const std::vector<u32> headers = r.walk(r.base() + MemList);
    const u32 chip_free = g_exec.free_bytes(MEMF_CHIP);
    const u32 fast_free = g_exec.free_bytes(MEMF_FAST);
    const u32 chip = g_exec.raw_alloc(100, MEMF_CHIP);
    const u32 fast = g_exec.raw_alloc(100, MEMF_FAST);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip_free - 104);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_free - 104);
    CHECK_EQ(r.get32(headers[0] + MH_FREE), fast_free - 104);
    CHECK_EQ(r.get32(headers[1] + MH_FREE), chip_free - 104);

    r.cpu().a[1] = chip;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip_free);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_free - 104);
    CHECK_EQ(r.get32(headers[1] + MH_FREE), chip_free);

    r.cpu().a[1] = fast;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_free);
    CHECK_EQ(r.get32(headers[0] + MH_FREE), fast_free);
    CHECK(g_lines.empty());

    // A block that spans two regions, or lies between them, is refused.
    g_exec.raw_free(kTestChipEnd - 8, 16);
    g_exec.raw_free(kTestChipEnd + 8, 8);
    CHECK_EQ(g_lines.size(), 2u);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip_free);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast_free);
}

// --- AllocAbs ---------------------------------------------------------

u32 alloc_abs(Rig& r, u32 bytes, u32 location) {
    r.cpu().d[0] = bytes;
    r.cpu().a[1] = location;
    CHECK_EQ(r.exec(exec_lvo::AllocAbs), ExitReason::Halt);
    return r.cpu().d[0];
}

void alloc_abs_takes_a_fixed_block_from_the_free_chunks() {
    Rig r;
    const u32 before = g_exec.free_bytes(MEMF_FAST);
    const u32 header = r.get32(r.base() + MemList + LH_HEAD);
    const auto original = r.chunks();
    CHECK_EQ(original.size(), 1u);
    const u32 at = original[0].first + 0x1000;

    CHECK_EQ(alloc_abs(r, 100, at), at);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 104);
    CHECK_EQ(r.get32(header + MH_FREE), before - 104);
    // The chunk is cut in two around the block.
    auto chunks = r.chunks();
    CHECK_EQ(chunks.size(), 2u);
    CHECK_EQ(chunks[0].first, original[0].first);
    CHECK_EQ(chunks[0].second, 0x1000u);
    CHECK_EQ(chunks[1].first, at + 104);
    CHECK_EQ(chunks[1].second, original[0].second - 0x1000 - 104);

    // Taken memory is taken: the same range, or a part of it, fails.
    CHECK_EQ(alloc_abs(r, 100, at), 0u);
    CHECK_EQ(alloc_abs(r, 16, at + 96), 0u);
    CHECK_EQ(alloc_abs(r, 16, at - 8), 0u);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 104);

    // A block right after it, and one right before it.
    CHECK_EQ(alloc_abs(r, 8, at + 104), at + 104);
    CHECK_EQ(alloc_abs(r, 8, at - 8), at - 8);
    chunks = r.chunks();
    CHECK_EQ(chunks.size(), 2u);
    CHECK_EQ(chunks[0].second, 0x1000u - 8);
    CHECK_EQ(chunks[1].first, at + 112);

    // What FreeMem gives back joins the chunks again.
    for (const auto& block : {std::pair<u32, u32>{at - 8, 8}, {at, 100}, {at + 104, 8}}) {
        r.cpu().a[1] = block.first;
        r.cpu().d[0] = block.second;
        CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    }
    CHECK(r.chunks() == original);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before);
    CHECK(g_lines.empty());
}

void free_mem_rounds_an_unaligned_block_out_to_the_blocks() {
    Rig r;
    const u32 before = g_exec.free_bytes(MEMF_FAST);
    const auto original = r.chunks();
    const u32 at = original[0].first + 0x1000;
    // The location comes back as given; FreeMem takes the same two numbers.
    CHECK_EQ(alloc_abs(r, 100, at + 4), at + 4);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 104);
    r.cpu().a[1] = at + 4;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before);
    CHECK(r.chunks() == original);
    CHECK(g_lines.empty());
}

void alloc_abs_takes_the_start_the_end_and_all_of_a_chunk() {
    Rig r;
    const auto original = r.chunks();
    const u32 first = original[0].first;
    const u32 end = first + original[0].second;

    // At the start of the chunk, and at its very end.
    CHECK_EQ(alloc_abs(r, 16, first), first);
    CHECK_EQ(alloc_abs(r, 8, end - 8), end - 8);
    auto chunks = r.chunks();
    CHECK_EQ(chunks.size(), 1u);
    CHECK_EQ(chunks[0].first, first + 16);
    CHECK_EQ(chunks[0].second, original[0].second - 24);

    // A chunk that is exactly the size asked for goes from the list.
    const u32 at = first + 0x2000;
    CHECK_EQ(alloc_abs(r, 104, at), at);
    CHECK_EQ(alloc_abs(r, 104, at + 208), at + 208);
    CHECK_EQ(r.chunks().size(), 3u);
    CHECK_EQ(alloc_abs(r, 104, at + 104), at + 104);
    chunks = r.chunks();
    CHECK_EQ(chunks.size(), 2u);
    CHECK_EQ(chunks[0].first, first + 16);
    CHECK_EQ(chunks[0].second, 0x2000u - 16);
    CHECK_EQ(chunks[1].first, at + 312);
    CHECK(g_lines.empty());
}

void alloc_abs_rounds_to_the_blocks_and_contains_the_request() {
    Rig r;
    const u32 before = g_exec.free_bytes(MEMF_FAST);
    const auto original = r.chunks();
    const u32 at = original[0].first + 0x1000;
    // 10 bytes from 4 bytes past a boundary run to 14 past it: two blocks.
    CHECK_EQ(alloc_abs(r, 10, at + 4), at + 4);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 16);
    auto chunks = r.chunks();
    CHECK_EQ(chunks.size(), 2u);
    CHECK_EQ(chunks[0].second, 0x1000u);
    CHECK_EQ(chunks[1].first, at + 16);
    // The odd bytes below it are taken with it.
    CHECK_EQ(alloc_abs(r, 4, at + 2), 0u);
    // A size that is no multiple of 8 is rounded up.
    CHECK_EQ(alloc_abs(r, 1, at + 16), at + 16);
    CHECK_EQ(r.chunks()[1].first, at + 24);
    CHECK(g_lines.empty());
}

void alloc_abs_takes_chip_memory_too() {
    Rig r;
    const u32 header = r.get32(r.get32(r.base() + MemList + LH_HEAD));
    CHECK((r.get16(header + MH_ATTRIBUTES) & MEMF_CHIP) != 0);
    const u32 chunk = r.get32(header + MH_FIRST);
    const u32 before = g_exec.free_bytes(MEMF_CHIP);
    const u32 fast = g_exec.free_bytes(MEMF_FAST);
    CHECK_EQ(alloc_abs(r, 64, chunk + 0x400), chunk + 0x400);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), before - 64);
    CHECK_EQ(r.get32(header + MH_FREE), before - 64);
    CHECK_EQ(type_through_vector(r, chunk + 0x400) & MEMF_CHIP, MEMF_CHIP);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast);
}

void alloc_abs_refuses_what_is_not_free_memory() {
    Rig r;
    const u32 fast = g_exec.free_bytes(MEMF_FAST);
    const u32 chip = g_exec.free_bytes(MEMF_CHIP);
    const auto original = r.chunks();
    const u32 end = original[0].first + original[0].second;
    CHECK_EQ(alloc_abs(r, 0, original[0].first + 0x100), 0u);
    CHECK_EQ(alloc_abs(r, 8, 0), 0u);
    // Low memory below any region, and exec's own block.
    CHECK_EQ(alloc_abs(r, 8, 0x400), 0u);
    CHECK_EQ(alloc_abs(r, 8, r.base()), 0u);
    // The memory header itself, which is no free chunk.
    CHECK_EQ(alloc_abs(r, 8, r.get32(r.base() + MemList + LH_HEAD)), 0u);
    // Past the end of memory, or running off it.
    CHECK_EQ(alloc_abs(r, 16, end - 8), 0u);
    CHECK_EQ(alloc_abs(r, 8, end), 0u);
    CHECK_EQ(alloc_abs(r, 0xFFFFFFF8, original[0].first), 0u);
    CHECK_EQ(alloc_abs(r, 0xFFFFFFFF, original[0].first), 0u);
    // A range that spans the two regions.
    CHECK_EQ(alloc_abs(r, 16, kTestChipEnd - 8), 0u);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), fast);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip);
    CHECK(r.chunks() == original);
    CHECK(g_lines.empty());
}

void alloc_abs_stays_out_of_the_hardware() {
    constexpr u32 kBytes = 24u << 20;
    constexpr u32 kChipEnd = 18u << 20;
    std::vector<u8> memory(kBytes);
    Rig r;
    r.m.mem = GuestMemory{memory.data(), kBytes};
    CHECK(g_exec.init(r.m, kFreeStart, kChipEnd, kBytes));
    const u32 chip = g_exec.free_bytes(MEMF_CHIP);
    // Across the hardware, at its start and inside it.
    CHECK_EQ(g_exec.alloc_abs(16, kHardwareStart - 8), 0u);
    CHECK_EQ(g_exec.alloc_abs(8, kHardwareStart), 0u);
    CHECK_EQ(g_exec.alloc_abs(8, 0xBFE000), 0u);
    CHECK_EQ(g_exec.alloc_abs(8, 0xDFF000), 0u);
    CHECK_EQ(g_exec.alloc_abs(16, kHardwareEnd - 8), 0u);
    // The memory header at the end of it is no memory either.
    CHECK_EQ(g_exec.alloc_abs(8, kHardwareEnd), 0u);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip);
    // Right below and above it, there is memory.
    CHECK_EQ(g_exec.alloc_abs(8, kHardwareStart - 8), kHardwareStart - 8);
    CHECK_EQ(g_exec.alloc_abs(8, kHardwareEnd + 0x1000), kHardwareEnd + 0x1000);
    CHECK_EQ(g_exec.free_bytes(MEMF_CHIP), chip - 16);
}

void a_patched_alloc_abs_is_called() {
    Rig r;
    // MOVEQ #42,D0 ; RTS
    r.code(kSub, {0x702A, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::AllocAbs;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    CHECK_EQ(alloc_abs(r, 8, r.chunks()[0].first), 42u);
    // The gate of Hombre's own code runs the patch too.
    CHECK_EQ(g_exec.alloc_abs(8, r.chunks()[0].first), 42u);
}

// --- Allocate -----------------------------------------------------------

constexpr u32 kHeader = kData;
constexpr u32 kPool = 0xA000;

// A MemHeader of a pool of our own at kHeader, one free chunk of bytes at
// kPool.
void make_pool_header(Rig& r, u32 bytes) {
    for (u32 i = 0; i < MH_SIZE; ++i) {
        r.put8(kHeader + i, 0);
    }
    r.put8(kHeader + LN_TYPE, NT_MEMORY);
    r.put32(kHeader + MH_FIRST, kPool);
    r.put32(kHeader + MH_LOWER, kPool);
    r.put32(kHeader + MH_UPPER, kPool + bytes);
    r.put32(kHeader + MH_FREE, bytes);
    r.put32(kPool + MC_NEXT, 0);
    r.put32(kPool + MC_BYTES, bytes);
}

u32 allocate(Rig& r, u32 header, u32 bytes) {
    r.cpu().a[0] = header;
    r.cpu().d[0] = bytes;
    CHECK_EQ(r.exec(exec_lvo::Allocate), ExitReason::Halt);
    return r.cpu().d[0];
}

void allocate_gives_the_first_block_that_fits() {
    Rig r;
    make_pool_header(r, 0x1000);
    // Sizes are rounded up to whole blocks of 8 bytes.
    CHECK_EQ(allocate(r, kHeader, 20), kPool);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 24);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool + 24);
    CHECK_EQ(r.get32(kPool + 24 + MC_BYTES), 0x1000u - 24);
    CHECK_EQ(allocate(r, kHeader, 314), kPool + 24);
    CHECK_EQ(allocate(r, kHeader, 1), kPool + 24 + 320);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 24 - 320 - 8);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool + 24 + 320 + 8);
    // The header's own limits stay as they were.
    CHECK_EQ(r.get32(kHeader + MH_LOWER), kPool);
    CHECK_EQ(r.get32(kHeader + MH_UPPER), kPool + 0x1000);
    CHECK(g_lines.empty());
}

void allocate_skips_a_chunk_that_is_too_small_and_ends_when_none_fits() {
    Rig r;
    make_pool_header(r, 16);
    // A second chunk of 64 bytes after a gap of 16.
    r.put32(kPool + MC_NEXT, kPool + 32);
    r.put32(kPool + 32 + MC_NEXT, 0);
    r.put32(kPool + 32 + MC_BYTES, 64);
    r.put32(kHeader + MH_FREE, 80);
    CHECK_EQ(allocate(r, kHeader, 32), kPool + 32);
    CHECK_EQ(r.get32(kPool + MC_NEXT), kPool + 64);
    CHECK_EQ(r.get32(kPool + 64 + MC_BYTES), 32u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 48u);
    // A chunk of exactly the size goes from the list.
    CHECK_EQ(allocate(r, kHeader, 32), kPool + 64);
    CHECK_EQ(r.get32(kPool + MC_NEXT), 0u);
    CHECK_EQ(allocate(r, kHeader, 16), kPool);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), 0u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0u);
    // Nothing is left, and nothing was asked for.
    CHECK_EQ(allocate(r, kHeader, 8), 0u);
    make_pool_header(r, 64);
    CHECK_EQ(allocate(r, kHeader, 0), 0u);
    CHECK_EQ(allocate(r, kHeader, 65), 0u);
    CHECK_EQ(allocate(r, kHeader, 0xFFFFFFFF), 0u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 64u);
    CHECK(g_lines.empty());
}

void allocate_stops_at_a_corrupt_chunk_list() {
    Rig r;
    make_pool_header(r, 64);
    // A chunk past the end of memory, one not on a block, and an empty one.
    for (const u32 bad : {kTestGuestBytes - 8, kPool + 4, 0u}) {
        make_pool_header(r, 64);
        r.put32(kHeader + MH_FIRST, kPool);
        r.put32(kPool + MC_NEXT, bad != 0 ? bad : kPool + 16);
        r.put32(kPool + MC_BYTES, 8);
        r.put32(kPool + 16 + MC_BYTES, 0);
        g_lines.clear();
        CHECK_EQ(allocate(r, kHeader, 16), 0u);
        CHECK(logged("exec: memory list is corrupt"));
    }
}

void allocate_works_on_a_region_of_exec_too() {
    Rig r;
    const u32 header = r.get32(r.base() + MemList + LH_HEAD);
    const u32 before = g_exec.free_bytes(MEMF_FAST);
    const u32 block = allocate(r, header, 100);
    CHECK(in_fast(block, 104));
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 104);
    CHECK_EQ(r.get32(header + MH_FREE), before - 104);
    r.cpu().a[1] = block;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before);
    CHECK(g_lines.empty());
}

void allocate_refuses_a_header_it_cannot_read() {
    Rig r;
    CHECK_EQ(allocate(r, 0, 8), 0u);
    CHECK_EQ(allocate(r, kHeader + 1, 8), 0u);
    CHECK_EQ(allocate(r, kTestGuestBytes - 8, 8), 0u);
}

void a_patched_allocate_is_called() {
    Rig r;
    make_pool_header(r, 64);
    // MOVEQ #40,D0 ; RTS
    r.code(kSub, {0x7028, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::Allocate;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    CHECK_EQ(allocate(r, kHeader, 8), 40u);
    CHECK_EQ(g_exec.allocate_in(kHeader, 8), 40u);
}

// --- Deallocate ---------------------------------------------------------

void deallocate(Rig& r, u32 header, u32 memory, u32 bytes) {
    r.cpu().a[0] = header;
    r.cpu().a[1] = memory;
    r.cpu().d[0] = bytes;
    CHECK_EQ(r.exec(exec_lvo::Deallocate), ExitReason::Halt);
}

void deallocate_returns_blocks_and_joins_the_chunks() {
    Rig r;
    make_pool_header(r, 0x1000);
    const u32 a = allocate(r, kHeader, 100);
    const u32 b = allocate(r, kHeader, 100);
    const u32 c = allocate(r, kHeader, 100);
    CHECK_EQ(b, a + 104);
    CHECK_EQ(c, b + 104);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 312);

    // The middle block is a chunk of its own, in front of the rest.
    deallocate(r, kHeader, b, 100);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 208);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), b);
    CHECK_EQ(r.get32(b + MC_BYTES), 104u);
    CHECK_EQ(r.get32(b + MC_NEXT), c + 104);
    // The first one joins it.
    deallocate(r, kHeader, a, 100);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), a);
    CHECK_EQ(r.get32(a + MC_BYTES), 208u);
    CHECK_EQ(r.get32(a + MC_NEXT), c + 104);
    // And the last one joins both chunks into the one there was.
    deallocate(r, kHeader, c, 100);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool);
    CHECK_EQ(r.get32(kPool + MC_BYTES), 0x1000u);
    CHECK_EQ(r.get32(kPool + MC_NEXT), 0u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u);
    CHECK(g_lines.empty());
}

void deallocate_frees_a_part_of_a_block_and_rounds_to_blocks() {
    Rig r;
    make_pool_header(r, 0x1000);
    const u32 a = allocate(r, kHeader, 200);
    CHECK_EQ(a, kPool);
    // A sub-block of whole blocks from inside.
    deallocate(r, kHeader, a + 32, 32);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), a + 32);
    CHECK_EQ(r.get32(a + 32 + MC_BYTES), 32u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 200 + 32);
    // An address off a block goes down to it, and the size covers the
    // bytes between: 10 bytes from 4 past a block are 16 from the block.
    deallocate(r, kHeader, a + 84, 10);
    CHECK_EQ(r.get32(a + 80 + MC_BYTES), 16u);
    CHECK_EQ(r.get32(a + 32 + MC_NEXT), a + 80);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 200 + 48);
    // The odd tail of a size is rounded up to a block, and the chunk
    // above it joins the new one.
    deallocate(r, kHeader, a + 72, 1);
    CHECK_EQ(r.get32(a + 32 + MC_BYTES), 32u);
    CHECK_EQ(r.get32(a + 32 + MC_NEXT), a + 72);
    CHECK_EQ(r.get32(a + 72 + MC_BYTES), 24u);
    CHECK_EQ(r.get32(a + 72 + MC_NEXT), a + 200);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 200 + 56);
    CHECK(g_lines.empty());
}

void deallocate_ignores_nothing_and_refuses_what_is_free_already() {
    Rig r;
    make_pool_header(r, 0x1000);
    const u32 a = allocate(r, kHeader, 64);
    deallocate(r, kHeader, a, 0);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 64);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool + 64);
    CHECK(g_lines.empty());
    // A block that is free, or runs into a free chunk, stays as it was.
    deallocate(r, kHeader, a + 64, 8);
    deallocate(r, kHeader, a + 56, 16);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 64);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool + 64);
    CHECK_EQ(r.get32(kPool + 64 + MC_BYTES), 0x1000u - 64);
    CHECK_EQ(g_lines.size(), 2u);
    // Memory that is not there, and a size that wraps around.
    g_lines.clear();
    deallocate(r, kHeader, kTestGuestBytes - 8, 16);
    deallocate(r, kHeader, a, 0xFFFFFFF9);
    deallocate(r, 0, a, 8);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 64);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool + 64);
}

void deallocate_adds_a_region_in_address_order() {
    Rig r;
    make_pool_header(r, 0x1000);
    // Far above the chunk, and below it, are new chunks of the list; the
    // limits of the header are no longer true.
    deallocate(r, kHeader, kPool + 0x2000, 64);
    deallocate(r, kHeader, kPool - 0x100, 32);
    CHECK_EQ(r.get32(kHeader + MH_FIRST), kPool - 0x100);
    CHECK_EQ(r.get32(kPool - 0x100 + MC_BYTES), 32u);
    CHECK_EQ(r.get32(kPool - 0x100 + MC_NEXT), kPool);
    CHECK_EQ(r.get32(kPool + MC_NEXT), kPool + 0x2000);
    CHECK_EQ(r.get32(kPool + 0x2000 + MC_NEXT), 0u);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u + 96);
    // Allocate finds them in that order.
    CHECK_EQ(allocate(r, kHeader, 32), kPool - 0x100);
    CHECK_EQ(allocate(r, kHeader, 0x1000), kPool);
    CHECK_EQ(allocate(r, kHeader, 8), kPool + 0x2000);
    CHECK(g_lines.empty());
}

void deallocate_works_on_a_region_of_exec_too() {
    Rig r;
    const u32 header = r.get32(r.base() + MemList + LH_HEAD);
    const u32 before = g_exec.free_bytes(MEMF_FAST);
    const u32 block = allocate(r, header, 100);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before - 104);
    deallocate(r, header, block, 100);
    CHECK_EQ(g_exec.free_bytes(MEMF_FAST), before);
    CHECK_EQ(r.get32(header + MH_FREE), before);
    CHECK(g_lines.empty());
}

void a_patched_deallocate_is_called() {
    Rig r;
    make_pool_header(r, 0x1000);
    const u32 a = allocate(r, kHeader, 64);
    // RTS
    r.code(kSub, {0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::Deallocate;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    // The patch frees nothing, by the vector or by the gate.
    deallocate(r, kHeader, a, 64);
    g_exec.deallocate_in(kHeader, a, 64);
    CHECK_EQ(r.get32(kHeader + MH_FREE), 0x1000u - 64);
}

// --- lists --------------------------------------------------------------

constexpr u32 kList = kData;
constexpr u32 kNodeA = kData + 0x100;
constexpr u32 kNodeB = kData + 0x120;
constexpr u32 kNodeC = kData + 0x140;
constexpr u32 kNodeD = kData + 0x160;
constexpr u32 kNames = kData + 0x400;

// --- GetCC ----------------------------------------------------------------

void get_cc_gives_the_condition_codes_and_keeps_the_rest() {
    Rig r;
    for (const u16 codes : {0x0000, 0x0015, 0x001F, 0x000A, 0x0004}) {
        // MOVE #codes,CCR ; JSR -528(A6) ; JMP $400.w
        r.code(kCall, {0x44FC, codes, 0x4EAE, disp(exec_lvo::GetCC), 0x4EF8, 0x0400});
        g_jit.flush();
        for (u32 i = 1; i < 8; ++i) {
            r.cpu().d[i] = 0x11111111 * i;
        }
        r.cpu().d[0] = 0xABCD1234;
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kCall), ExitReason::Halt);
        // The word a 68000 gives for MOVE SR,D0: the condition codes alone in
        // its low byte, the upper word of D0 as it was.
        CHECK_EQ(r.cpu().d[0], 0xABCD0000u | codes);
        CHECK_EQ(r.cpu().sr & 0x1Fu, static_cast<u32>(codes));
        for (u32 i = 1; i < 8; ++i) {
            CHECK_EQ(r.cpu().d[i], 0x11111111 * i);
        }
    }
}

void a_patched_get_cc_is_called() {
    Rig r;
    // MOVEQ #42,D0 ; RTS
    r.code(kSub, {0x702A, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::GetCC;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    CHECK_EQ(r.exec(exec_lvo::GetCC), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 42u);
}

void new_min_list_makes_an_empty_list() {
    Rig r;
    for (u32 i = 0; i < 16; ++i) {
        r.put8(kList + i, 0xAA);
    }
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::NewMinList), ExitReason::Halt);
    CHECK_EQ(r.get32(kList + LH_HEAD), kList + LH_TAIL);
    CHECK_EQ(r.get32(kList + LH_TAIL), 0u);
    CHECK_EQ(r.get32(kList + LH_TAILPRED), kList + LH_HEAD);
    // A MinList has no type, and the bytes after it stay as they were.
    CHECK_EQ(r.get8(kList + LH_TYPE), 0xAAu);
    CHECK_EQ(r.get8(kList + LH_TYPE + 1), 0xAAu);
    // The list works as one made by hand.
    r.node(kNodeA, 0, kNames, "alpha");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    CHECK(r.walk(kList) == std::vector<u32>{kNodeA});
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeA);
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    // On a bad pointer the run ends, as with the other list functions.
    r.cpu().a[0] = kList + 1;
    CHECK_EQ(r.exec(exec_lvo::NewMinList), ExitReason::AddressError);
    r.cpu().a[0] = 0xFFFFFFF0;
    CHECK_EQ(r.exec(exec_lvo::NewMinList), ExitReason::BusError);
    // A null list ends the run as the semaphore functions do, and leaves
    // the words at the bottom of memory, ExecBase's pointer among them.
    CHECK_EQ(r.get32(4), r.base());
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::NewMinList), ExitReason::BusError);
    CHECK_EQ(r.get32(4), r.base());
    CHECK_EQ(r.get32(0), 0u);
}

void resources_are_added_found_and_removed() {
    Rig r;
    r.node(kNodeA, 0, kNames, "misc.resource");
    r.node(kNodeB, 10, kNames + 0x20, "potgo.resource");
    for (u32 n : {kNodeA, kNodeB}) {
        r.cpu().a[1] = n;
        CHECK_EQ(r.exec(exec_lvo::AddResource), ExitReason::Halt);
    }
    CHECK(r.walk(r.base() + ResourceList) == (std::vector<u32>{kNodeB, kNodeA}));

    r.str(kNames + 0x200, "misc.resource");
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::OpenResource), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeA);
    r.str(kNames + 0x200, "battclock.resource");
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::OpenResource), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::RemResource), ExitReason::Halt);
    r.str(kNames + 0x200, "misc.resource");
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::OpenResource), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(r.walk(r.base() + ResourceList) == (std::vector<u32>{kNodeB}));
}

void lists_through_vectors() {
    Rig r;
    r.new_list(kList);
    r.node(kNodeA, 0, kNames, "alpha");
    r.node(kNodeB, 5, kNames + 0x20, "beta");
    r.node(kNodeC, -3, kNames + 0x40, "gamma");
    r.node(kNodeD, 5, kNames + 0x60, "delta");

    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::AddHead), ExitReason::Halt);
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeB;
    CHECK_EQ(r.exec(exec_lvo::AddHead), ExitReason::Halt);
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeC;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeB, kNodeA, kNodeC}));

    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::Remove), ExitReason::Halt);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeB, kNodeC}));

    // Insert after a node, after nothing (the head) and after the tail.
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeA;
    r.cpu().a[2] = kNodeB;
    CHECK_EQ(r.exec(exec_lvo::Insert), ExitReason::Halt);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeB, kNodeA, kNodeC}));

    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeB);
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemTail), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeC);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeA}));
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeC;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.exec(exec_lvo::Insert), ExitReason::Halt);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeC, kNodeA}));
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeB;
    r.cpu().a[2] = kList + LH_TAIL;
    CHECK_EQ(r.exec(exec_lvo::Insert), ExitReason::Halt);
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeC, kNodeA, kNodeB}));

    // Empty the list; RemHead and RemTail of an empty list give 0.
    for (int i = 0; i < 3; ++i) {
        r.cpu().a[0] = kList;
        CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
        CHECK(r.cpu().d[0] != 0);
    }
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    r.cpu().a[0] = kList;
    CHECK_EQ(r.exec(exec_lvo::RemTail), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(r.walk(kList).empty());

    // Enqueue keeps the priorities falling, equal ones in arrival order.
    for (u32 n : {kNodeA, kNodeB, kNodeC, kNodeD}) {
        r.cpu().a[0] = kList;
        r.cpu().a[1] = n;
        CHECK_EQ(r.exec(exec_lvo::Enqueue), ExitReason::Halt);
    }
    CHECK(r.walk(kList) == (std::vector<u32>{kNodeB, kNodeD, kNodeA, kNodeC}));

    // FindName from the list, then on from a node.
    r.str(kNames + 0x200, "delta");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeD);
    r.str(kNames + 0x200, "beta");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNodeB);
    r.cpu().a[0] = kNodeB;  // searching on after beta does not find it again
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    r.str(kNames + 0x200, "Beta");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);  // case matters
    r.str(kNames + 0x200, "bet");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(g_lines.empty());
}

void list_functions_on_bad_pointers() {
    Rig r;
    r.node(kNodeA, 0, kNames, "alpha");
    r.cpu().a[0] = kList + 1;
    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::AddHead), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, kList + 1);
    CHECK_EQ(r.cpu().trap_number, 3u);

    r.cpu().a[0] = 0xFFFFFFF0;
    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::BusError);
    CHECK_EQ(r.cpu().trap_number, 2u);

    r.cpu().a[1] = kTestGuestBytes - 2;
    CHECK_EQ(r.exec(exec_lvo::Remove), ExitReason::BusError);
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::BusError);

    // A name that runs off the end of guest memory.
    r.new_list(kList);
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeA;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    for (u32 i = 0; i < 16; ++i) {
        r.put8(kTestGuestBytes - 16 + i, 'a');
    }
    r.put32(kNodeA + LN_NAME, kTestGuestBytes - 16);
    r.str(kNames + 0x200, "aaaaaaaaaaaaaaaaaaaa");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);

    // A list whose node points back at itself ends the walk.
    r.put32(kNodeA + LN_NAME, kNames);
    r.put32(kNodeA + LN_SUCC, kNodeA);
    r.str(kNames + 0x200, "zeta");
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNames + 0x200;
    CHECK_EQ(r.exec(exec_lvo::FindName), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(logged_containing("exec: list"));
    r.node(kNodeB, 9, kNames + 0x20, "beta");
    r.put8(kNodeA + LN_PRI, 10);
    r.cpu().a[0] = kList;
    r.cpu().a[1] = kNodeB;
    CHECK_EQ(r.exec(exec_lvo::Enqueue), ExitReason::Halt);
    CHECK_EQ(r.get32(kNodeA + LN_SUCC), kNodeA);  // left alone
}

// --- libraries ----------------------------------------------------------

void open_exec_library() {
    Rig r;
    const u32 name = r.str(kNames, "exec.library");
    // MOVEA.L 4.W,A6 ; LEA name,A1 ; MOVEQ #0,D0 ; JSR -552(A6) ; JMP $400.w
    r.code(kCode, {0x2C78, 0x0004, 0x43F9, static_cast<u16>(name >> 16), static_cast<u16>(name),
                   0x7000, 0x4EAE, disp(exec_lvo::OpenLibrary), 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());
    CHECK_EQ(r.cpu().a[1], name);  // the arguments are not clobbered
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get16(r.base() + LIB_OPENCNT), 1u);

    r.cpu().a[1] = name;
    r.cpu().d[0] = 60;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());
    r.cpu().a[1] = name;
    r.cpu().d[0] = 61;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    r.cpu().a[1] = name;
    r.cpu().d[0] = 0xFFFF003C;  // only the low word is the version
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());
    r.cpu().a[1] = name;
    CHECK_EQ(r.exec(exec_lvo::OldOpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());
    CHECK_EQ(r.get16(r.base() + LIB_OPENCNT), 4u);

    r.cpu().a[1] = r.base();
    CHECK_EQ(r.exec(exec_lvo::CloseLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get16(r.base() + LIB_OPENCNT), 3u);
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::CloseLibrary), ExitReason::Halt);  // CloseLibrary(NULL)
    CHECK_EQ(r.get16(r.base() + LIB_OPENCNT), 3u);

    // A name out of reach.
    r.cpu().a[1] = kTestGuestBytes + 100;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::BusError);
}

void unknown_library_without_loader() {
    Rig r;
    r.cpu().a[1] = r.str(kNames, "nothere.library");
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(g_lines.empty());
}

u32 g_native_d1 = 0;
void native_triple(void* ctx, Machine& m) {
    CHECK(ctx == &g_native_d1);
    g_native_d1 = m.cpu.d[1];
    m.cpu.d[0] = m.cpu.d[1] * 3;
}

void native_library() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                {nullptr, nullptr}, {native_triple, "Triple"},
                                {nullptr, nullptr}};
    const u32 lib =
        g_exec.make_native_library("test.library", kHombreLibVersion, fns, 6, &g_native_d1);
    CHECK(lib != 0);
    CHECK_EQ(lib & 3, 0u);
    CHECK(r.read_str(r.get32(lib + LN_NAME)) == "test.library");
    CHECK_EQ(r.get16(lib + LIB_VERSION), 60u);
    CHECK_EQ(r.get8(lib + LN_TYPE), NT_LIBRARY);
    CHECK(r.get16(lib + LIB_NEGSIZE) >= 36);
    CHECK_EQ(r.get16(lib - 30) & 0xF000, 0xA000u);
    CHECK_EQ(r.get16(lib - 28), 0x4E75u);

    // Opened by name from 68000 code, then called through its vector.
    const u32 name = r.str(kNames, "test.library");
    // MOVEA.L 4.W,A6 ; LEA name,A1 ; MOVEQ #60,D0 ; JSR -552(A6) ; MOVEA.L D0,A6 ;
    // MOVEQ #14,D1 ; JSR -30(A6) ; JMP $400.w
    r.code(kCode, {0x2C78, 0x0004, 0x43F9, static_cast<u16>(name >> 16), static_cast<u16>(name),
                   0x703C, 0x4EAE, disp(exec_lvo::OpenLibrary), 0x2C40, 0x720E, 0x4EAE,
                   disp(30), 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[6], lib);
    CHECK_EQ(g_native_d1, 14u);
    CHECK_EQ(r.cpu().d[0], 42u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 1u);

    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion + 1;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::CloseLibrary), ExitReason::Halt);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 0u);
    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::CloseLibrary), ExitReason::Halt);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 0u);  // never below zero

    // The vector without a native.
    CHECK_EQ(r.call(lib, 36), ExitReason::Unimplemented);
    CHECK(logged("test: unimplemented LVO -36"));
    CHECK_EQ(r.cpu().pc, lib - 36);
    // Past the last vector of the table: whatever memory is there.
    CHECK(g_exec.make_native_library(nullptr, 1, fns, 1) == 0);
    CHECK(g_exec.make_native_library("x.library", 1, nullptr, 3) == 0);
}

// Kickstart 1.2 and 1.3 list expansion, graphics, layers and intuition
// behind exec.library, and programs of that time reach graphics.library
// through ExecBase's second successor.
void native_libraries_take_kickstart_places() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                {nullptr, nullptr}};
    const u32 utility = g_exec.make_native_library("utility.library", 1, fns, 4);
    const u32 layers = g_exec.make_native_library("layers.library", 1, fns, 4);
    const u32 version = g_exec.make_native_library("version.library", 1, fns, 4);
    const u32 expansion = g_exec.make_native_library("expansion.library", 1, fns, 4);
    const u32 graphics = g_exec.make_native_library("graphics.library", 1, fns, 4);
    const u32 intuition = g_exec.make_native_library("intuition.library", 1, fns, 4);
    const u32 base = r.base();
    CHECK(r.walk(base + LibList) ==
          (std::vector<u32>{base, expansion, graphics, layers, intuition, utility, version}));

    // MOVEA.L 4.W,A6 ; MOVEA.L (A6),A6 ; MOVEA.L (A6),A6 ; JMP $400.w
    r.code(kCode, {0x2C78, 0x0004, 0x2C56, 0x2C56, 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[6], graphics);

    // A library of another name goes at the tail.
    const u32 other = g_exec.make_native_library("other.library", 1, fns, 4);
    CHECK(r.walk(base + LibList) ==
          (std::vector<u32>{base, expansion, graphics, layers, intuition, utility, version,
                            other}));
}

// C++ calls a library function through its vector: a native one straight
// away, one SetFunction put 68000 code on as a nested run; every register
// stays as it was.
void call_library_calls_native_and_68000_vectors() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                {nullptr, nullptr}, {native_triple, "Triple"}};
    const u32 lib =
        g_exec.make_native_library("call.library", kHombreLibVersion, fns, 5, &g_native_d1);
    CHECK(lib != 0);
    r.cpu().d[1] = 0x1111;
    r.cpu().a[3] = 0x3333;
    LibraryCall args;
    args.d[1] = 5;
    u32 d0 = 0;
    CHECK(g_exec.call_library(lib, 30, args, d0));
    CHECK_EQ(d0, 15u);
    CHECK_EQ(g_native_d1, 5u);
    CHECK_EQ(r.cpu().d[1], 0x1111u);
    CHECK_EQ(r.cpu().a[3], 0x3333u);

    // ADD.L D1,D1 ; MOVE.L D1,D0 ; ADD.L A6,D0 ; RTS, put on the vector.
    r.code(kSub, {0xD281, 0x2001, 0xD08E, 0x4E75});
    r.cpu().a[1] = lib;
    r.cpu().a[0] = static_cast<u32>(-30);
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    g_jit.flush();
    r.cpu().d[1] = 0x1111;
    args.d[1] = 7;
    CHECK(g_exec.call_library(lib, 30, args, d0));
    CHECK_EQ(d0, lib + 14);
    CHECK_EQ(r.cpu().d[1], 0x1111u);
    CHECK_EQ(r.cpu().a[3], 0x3333u);
    CHECK(!g_exec.call_library(0, 30, args, d0));
}

// What record_registers saw: D0 to D7, then A0 to A6.
u32 g_seen_registers[15] = {};
void record_registers(void*, Machine& m) {
    for (u32 i = 0; i < 8; ++i) {
        g_seen_registers[i] = m.cpu.d[i];
    }
    for (u32 i = 0; i < 7; ++i) {
        g_seen_registers[8 + i] = m.cpu.a[i];
    }
    m.cpu.d[0] = 77;
}

// The library ending_caller calls, and what the call gave.
u32 g_target_library = 0;
bool g_call_after_end = true;
void ending_caller(void*, Machine& m) {
    m.cpu.exit = ExitReason::BusError;
    u32 d0 = 0;
    g_call_after_end = g_exec.call_library(g_target_library, 30, LibraryCall{}, d0);
}

u64 g_stack_left = 0;
u64 probe_stack(void*) { return g_stack_left; }

// Every register of the call reaches the function, A6 is the base, and a
// run left over from before does not count against the call.
void call_library_passes_every_register() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                {nullptr, nullptr}, {record_registers, "Record"}};
    const u32 lib = g_exec.make_native_library("regs.library", kHombreLibVersion, fns, 5);
    LibraryCall args;
    for (u32 i = 0; i < 8; ++i) {
        args.d[i] = 0x100 + i;
    }
    for (u32 i = 0; i < 6; ++i) {
        args.a[i] = 0x200 + i;
    }
    r.cpu().exit = ExitReason::Halt;
    u32 d0 = 0;
    CHECK(g_exec.call_library(lib, 30, args, d0));
    CHECK_EQ(d0, 77u);
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(g_seen_registers[i], 0x100 + i);
    }
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(g_seen_registers[8 + i], 0x200 + i);
    }
    CHECK_EQ(g_seen_registers[14], lib);
    CHECK_EQ(r.cpu().exit, ExitReason::Halt);
}

// Short of host stack a native function is not called; the call fails and
// the run goes on.
void call_library_refuses_softly_when_too_deep() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                {nullptr, nullptr}, {record_registers, "Record"}};
    const u32 lib = g_exec.make_native_library("deep.library", kHombreLibVersion, fns, 5);
    g_seen_registers[0] = 0;
    g_stack_left = 1024;
    g_jit.set_stack_probe(probe_stack, nullptr);
    g_lines.clear();
    r.cpu().exit = ExitReason::None;
    LibraryCall args;
    args.d[0] = 5;
    u32 d0 = 0;
    CHECK(!g_exec.call_library(lib, 30, args, d0));
    g_jit.set_stack_probe(nullptr, nullptr);
    CHECK(logged("exec: library calls nested too deep"));
    CHECK_EQ(g_seen_registers[0], 0u);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
}

// A native whose run has ended calls nothing more, neither native nor
// 68000 code: the run ends as it ended.
void call_library_does_not_revive_an_ended_run() {
    Rig r;
    const NativeVector target[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                   {nullptr, nullptr}, {record_registers, "Record"}};
    g_target_library = g_exec.make_native_library("target.library", kHombreLibVersion, target, 5);
    const NativeVector caller[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                   {nullptr, nullptr}, {ending_caller, "End"}};
    const u32 lib = g_exec.make_native_library("caller.library", kHombreLibVersion, caller, 5);
    g_seen_registers[0] = 0;
    g_call_after_end = true;
    CHECK_EQ(r.call(lib, 30), ExitReason::BusError);
    CHECK(!g_call_after_end);
    CHECK_EQ(g_seen_registers[0], 0u);
    // The same with 68000 code on the vector: MOVEQ #1,D0 ; MOVE.L D0,kData ;
    // RTS, which must not run.
    r.code(kSub, {0x7001, 0x23C0, 0x0000, static_cast<u16>(kData), 0x4E75});
    r.put32(kData, 0);
    r.cpu().a[1] = g_target_library;
    r.cpu().a[0] = static_cast<u32>(-30);
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    g_jit.flush();
    g_call_after_end = true;
    CHECK_EQ(r.call(lib, 30), ExitReason::BusError);
    CHECK(!g_call_after_end);
    CHECK_EQ(r.get32(kData), 0u);
}

// A class library's class: made on the first open, which an open from the
// making itself gets no library from, and made again by a later open when
// it could not be made the first time.
struct ClassMaking {
    u32 calls = 0;
    u32 inner_open = 0xFFFFFFFF;
    bool fail_first = false;
    u32 cl = 0;
};

u32 make_test_class(void* ctx, u32) {
    ClassMaking& c = *static_cast<ClassMaking*>(ctx);
    ++c.calls;
    if (c.calls == 1 && c.fail_first) {
        return 0;
    }
    c.inner_open = g_exec.open_library("making.class", 0);
    return c.cl;
}

void class_library_makes_its_class_once() {
    Rig r;
    ClassMaking c;
    c.cl = g_exec.raw_alloc(52, MEMF_PUBLIC | MEMF_CLEAR);
    c.fail_first = true;
    NativeClassLibrary lib;
    const u32 base = lib.make(r.m, g_exec, "making.class", "making 60.0\r\n", make_test_class, &c);
    CHECK(base != 0);
    CHECK_EQ(g_exec.open_library("making.class", 0), 0u);
    CHECK_EQ(lib.class_ptr(), 0u);
    g_lines.clear();
    CHECK_EQ(g_exec.open_library("making.class", 0), base);
    CHECK_EQ(c.calls, 2u);
    CHECK_EQ(c.inner_open, 0u);
    CHECK(logged("exec: a class library opened while its class is made"));
    CHECK_EQ(lib.class_ptr(), c.cl);
    CHECK_EQ(r.get32(c.cl + 36), base);  // cl_UserData
    CHECK_EQ(r.get16(base + LIB_OPENCNT), 1u);
    CHECK_EQ(g_exec.open_library("making.class", 0), base);
    CHECK_EQ(c.calls, 2u);
    CHECK_EQ(r.call(base, 30), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], c.cl);
}

void native_library_with_fields_past_the_node() {
    Rig r;
    // Dirty the memory the library will get, to see that it is cleared.
    const u32 probe = g_exec.raw_alloc(4096, 0);
    for (u32 i = 0; i < 4096; ++i) {
        r.put8(probe + i, 0xEE);
    }
    g_exec.raw_free(probe, 4096);
    const u32 lib = g_exec.make_native_library("wide.library", 1, nullptr, 0, nullptr, 70);
    CHECK(lib != 0);
    CHECK_EQ(r.get16(lib + LIB_POSSIZE), 70u);
    CHECK_EQ(r.get32(lib + LN_NAME), lib + 70);
    CHECK(r.read_str(lib + 70) == "wide.library");
    for (u32 at = LIB_SIZE; at < 70; ++at) {
        CHECK_EQ(r.get8(lib + at), 0u);
    }
    // Less than a Library node gives a Library node; more than a UWORD fails.
    const u32 small = g_exec.make_native_library("small.library", 1, nullptr, 0, nullptr, 4);
    CHECK_EQ(r.get16(small + LIB_POSSIZE), LIB_SIZE);
    CHECK_EQ(r.get32(small + LN_NAME), small + LIB_SIZE);
    CHECK_EQ(g_exec.make_native_library("huge.library", 1, nullptr, 0, nullptr, 0x10000), 0u);
}

void unknown_exec_vector() {
    Rig r;
    // MOVEA.L 4.W,A6 ; JSR -2000(A6) ; JMP $400.w
    r.code(kCode, {0x2C78, 0x0004, 0x4EAE, disp(2000), 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Unimplemented);
    CHECK(logged("exec: unimplemented LVO -2000"));
    CHECK_EQ(r.cpu().pc, r.base() - 2000);
    // The far end of the d16(A6) range and a real but unimplemented vector.
    g_lines.clear();
    CHECK_EQ(r.exec(32766), ExitReason::Unimplemented);
    CHECK(logged("exec: unimplemented LVO -32766"));
    CHECK_EQ(r.exec(42), ExitReason::Unimplemented);  // Schedule, private
    CHECK(logged("exec: unimplemented LVO -42"));
}

// A hand-assembled 68000 library in one segment.
//
//   +0   Resident        RTF_AUTOINIT, version `version`, NT_LIBRARY
//   +28  init table      {40, vectors, init struct, init routine}
//   +44  vectors         word offsets from +44: Open Close Expunge Null Double, -1
//   +58  init struct     INITWORD(lib_Revision, 5), INITBYTE(34, 0x5A), end
//   +70  init routine    MOVEA.L D0,A1 ; MOVE.W #version,20(A1) ;
//                        MOVE.L A0,36(A1) ; RTS
//   +84  Open            ADDQ.W #1,32(A6) ; MOVEQ #-1,D2 ; MOVEA.L D2,A2 ;
//                        MOVE.L A6,D0 ; RTS
//   +96  Close           SUBQ.W #1,32(A6) ; MOVEQ #0,D0 ; RTS
//   +104 Expunge, Null   MOVEQ #0,D0 ; RTS
//   +108 Double          MOVE.L D1,D0 ; ADD.L D0,D0 ; RTS
//   +116 name, +140 id string
//
// When `self_open` is set the init routine opens the library's own name
// first, which makes OpenLibrary load the file again from inside the init.
// When `fail_init` is set the init is the null routine, which returns 0.
//
// When `opens` is given the init opens that library first, as `self_open`
// does its own name. When `open_fails` is set Open is the null routine.
std::vector<u8> hand_library(u32 at, const char* name, bool self_open, u32 version = 3,
                             bool fail_init = false, const char* opens = nullptr,
                             bool open_fails = false, u8 type = NT_LIBRARY,
                             bool opens_device = false, bool adds_device = false,
                             bool close_expunges = false) {
    std::vector<u8> out(160, 0);
    auto w16 = [&](u32 off, u32 v) {
        out[off] = static_cast<u8>(v >> 8);
        out[off + 1] = static_cast<u8>(v);
    };
    auto w32 = [&](u32 off, u32 v) {
        w16(off, v >> 16);
        w16(off + 2, v);
    };
    const u32 name_off = 116;
    const u32 id_off = 140;
    w16(0, RTC_MATCHWORD);
    w32(RT_MATCHTAG, at);
    w32(RT_ENDSKIP, at + 160);
    out[RT_FLAGS] = adds_device ? 0 : RTF_AUTOINIT;
    out[RT_VERSION] = static_cast<u8>(version);
    out[RT_TYPE] = type;
    w32(RT_NAME, at + name_off);
    w32(RT_IDSTRING, at + id_off);
    w32(RT_INIT, adds_device ? at + 190 : at + 28);
    w32(28, 40);
    w32(32, at + 44);
    w32(36, at + 58);
    w32(40, fail_init ? at + 104
                      : (self_open || opens != nullptr || opens_device) ? at + 150 : at + 70);
    const u16 open_vector = open_fails ? 104 - 44 : 84 - 44;
    const u16 close_vector = close_expunges ? 250 - 44 : 96 - 44;
    const u16 vectors[] = {0xFFFF, open_vector, close_vector, 104 - 44, 104 - 44, 108 - 44, 0xFFFF};
    for (u32 i = 0; i < 7; ++i) {
        w16(44 + 2 * i, vectors[i]);
    }
    const u16 init_struct[] = {0xD000, 0x0016, 0x0005, 0xA022, 0x5A00, 0x0000};
    for (u32 i = 0; i < 6; ++i) {
        w16(58 + 2 * i, init_struct[i]);
    }
    const u16 code[] = {0x2240, 0x337C, static_cast<u16>(version), 0x0014,
                        0x2348, 0x0024, 0x4E75,                            // init
                        0x526E, 0x0020, 0x74FF, 0x2442, 0x200E, 0x4E75,    // Open
                        0x536E, 0x0020, 0x7000, 0x4E75,                    // Close
                        0x7000, 0x4E75,                                    // Null
                        0x2001, 0xD080, 0x4E75};                           // Double
    for (u32 i = 0; i < sizeof code / 2; ++i) {
        w16(70 + 2 * i, code[i]);
    }
    std::strcpy(reinterpret_cast<char*>(&out[name_off]), name);
    std::strcpy(reinterpret_cast<char*>(&out[id_off]), "hand 3.5");
    if (self_open || opens != nullptr || opens_device) {
        // +150: MOVE.L D0,-(SP) ; then either LEA name(PC),A1 ; MOVEQ #0,D0 ;
        //       JSR -552(A6) for a library, or a 32-byte IORequest on the
        //       stack with LEA name(PC),A0 and JSR -444(A6) for a device;
        //       MOVE.L (SP)+,D0 ; BRA init routine.
        const u32 kOpensOff = opens_device ? 180 : 170;
        const u32 target_off = opens != nullptr ? kOpensOff : name_off;
        out.resize(opens != nullptr || opens_device ? (opens_device ? 240 : 200) : 170);
        if (opens_device) {
            const u16 disp_name = static_cast<u16>(target_off - (150 + 10));
            const u16 opener[] = {0x2F00, 0x4FEF, 0xFFE0, 0x224F, 0x41FA, disp_name,
                                  0x7000, 0x7200, 0x4EAE, disp(exec_lvo::OpenDevice),
                                  0x4FEF, 0x0020, 0x201F, 0x6000,
                                  static_cast<u16>(70 - (150 + 28))};
            for (u32 i = 0; i < sizeof opener / 2; ++i) {
                w16(150 + 2 * i, opener[i]);
            }
        } else {
            const u16 disp_name = static_cast<u16>(target_off - (150 + 4));
            const u16 opener[] = {0x2F00, 0x43FA, disp_name, 0x7000, 0x4EAE,
                                  disp(exec_lvo::OpenLibrary), 0x201F, 0x6000,
                                  static_cast<u16>(70 - (150 + 16))};
            for (u32 i = 0; i < sizeof opener / 2; ++i) {
                w16(150 + 2 * i, opener[i]);
            }
        }
        if (opens != nullptr) {
            std::strcpy(reinterpret_cast<char*>(&out[kOpensOff]), opens);
        }
    }
    if (adds_device || close_expunges) {
        out.resize(280);
    }
    if (adds_device) {
        // +190, the rt_Init of a resident without RTF_AUTOINIT: MOVE.L A0,D1 ;
        //       LEA vectors(PC),A0 ; LEA init struct(PC),A1 ;
        //       LEA init routine(PC),A2 ; MOVEQ #40,D0 ; JSR MakeLibrary(A6) ;
        //       TST.L D0 ; BEQ.S end ; MOVE.L D0,-(SP) ; MOVEA.L D0,A1 ;
        //       LEA name(PC),A0 ; MOVE.L A0,LN_NAME(A1) ;
        //       MOVE.B #NT_DEVICE,LN_TYPE(A1) ; JSR AddDevice(A6) ;
        //       MOVE.L (SP)+,D0 ; end: RTS
        const u16 init[] = {0x2208, 0x41FA, static_cast<u16>(44 - 194), 0x43FA,
                            static_cast<u16>(58 - 198), 0x45FA, static_cast<u16>(70 - 202),
                            0x7028, 0x4EAE, disp(exec_lvo::MakeLibrary), 0x4A80, 0x6718,
                            0x2F00, 0x2240, 0x41FA, static_cast<u16>(name_off - 220), 0x2348,
                            0x000A, 0x137C, NT_DEVICE, 0x0008, 0x4EAE,
                            disp(exec_lvo::AddDevice), 0x201F, 0x4E75};
        for (u32 i = 0; i < sizeof init / 2; ++i) {
            w16(190 + 2 * i, init[i]);
        }
    }
    if (close_expunges) {
        // +250, a Close that expunges on the last close: MOVEQ #0,D0 ;
        //       SUBQ.W #1,32(A6) ; BNE.S end ; MOVEA.L A6,A1 ;
        //       MOVE.L A6,-(SP) ; MOVEA.L 4.W,A6 ; JSR Remove(A6) ;
        //       MOVEA.L (SP)+,A6 ; MOVE.L 36(A6),D0 ; end: RTS
        const u16 close[] = {0x7000, 0x536E, 0x0020, 0x6612, 0x224E, 0x2F0E, 0x2C78,
                             0x0004, 0x4EAE, disp(exec_lvo::Remove), 0x2C5F, 0x202E,
                             0x0024, 0x4E75};
        for (u32 i = 0; i < sizeof close / 2; ++i) {
            w16(250 + 2 * i, close[i]);
        }
    }
    return out;
}

// A loader of hand libraries by path: each with the name of its resident,
// its version, the library its init opens and whether its Open fails.
struct LibrarySpec {
    std::string path;
    std::string name;
    u32 version = 3;
    const char* opens = nullptr;
    bool open_fails = false;
    u8 type = NT_LIBRARY;
    bool opens_device = false;
    bool adds_device = false;
    bool close_expunges = false;
    bool fail_init = false;
};

// The bytes of the one segment a hand library is loaded into.
constexpr u32 kSpecSegment = 8 + 320;

struct SpecLoader {
    Rig* rig = nullptr;
    std::vector<LibrarySpec> specs;
    std::vector<std::string> paths;
};

bool spec_load(void* ctx, const char* path, u32& seglist) {
    SpecLoader& f = *static_cast<SpecLoader*>(ctx);
    f.paths.emplace_back(path);
    for (const LibrarySpec& spec : f.specs) {
        if (spec.path != path) {
            continue;
        }
        const u32 total = kSpecSegment;
        const u32 segment = g_exec.raw_alloc(total, MEMF_CLEAR);
        CHECK(segment != 0);
        f.rig->put32(segment, total);
        f.rig->put32(segment + 4, 0);
        const u32 data = segment + 8;
        const std::vector<u8> image =
            hand_library(data + 8, spec.name.c_str(), false, spec.version, spec.fail_init,
                         spec.opens, spec.open_fails, spec.type, spec.opens_device,
                         spec.adds_device, spec.close_expunges);
        CHECK(image.size() + 16 <= total);
        for (u32 i = 0; i < image.size(); ++i) {
            f.rig->put8(data + 8 + i, image[i]);
        }
        seglist = (segment + 4) >> 2;
        return true;
    }
    return false;
}

struct FakeLoader {
    Rig* rig;
    u32 calls;
    std::string path;
    bool self_open;
    u32 last_seglist;
    u32 version = 3;
    bool fail_init = false;
};

bool fake_load(void* ctx, const char* path, u32& seglist) {
    FakeLoader& f = *static_cast<FakeLoader*>(ctx);
    ++f.calls;
    f.path = path;
    std::string name = path;
    if (name != "LIBS:hand.library" && name != "LIBS:self.library" &&
        name != "LIBS:empty.library" && name != "LIBS:loop.library" &&
        name != "LIBS:newer.library" && name != "LIBS:older.library" &&
        name != "LIBS:old.library" && name != "LIBS:fail.library") {
        return false;
    }
    const u32 total = 8 + 192;
    const u32 segment = g_exec.raw_alloc(total, MEMF_CLEAR);
    CHECK(segment != 0);
    f.rig->put32(segment, total);
    f.rig->put32(segment + 4, 0);
    const u32 data = segment + 8;
    if (name != "LIBS:empty.library" && name != "LIBS:loop.library") {
        const std::vector<u8> image =
            hand_library(data + 8, name.c_str() + 5, f.self_open, f.version, f.fail_init);
        for (u32 i = 0; i < image.size(); ++i) {
            f.rig->put8(data + 8 + i, image[i]);
        }
    }
    seglist = (segment + 4) >> 2;
    if (name == "LIBS:loop.library") {
        f.rig->put32(segment + 4, seglist);  // the segment is its own successor
    }
    f.last_seglist = seglist;
    return true;
}

void library_loaded_through_the_segment_loader() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    const u32 name = r.str(kNames, "hand.library");
    r.cpu().a[1] = name;
    r.cpu().d[0] = 2;
    r.cpu().d[2] = 0x1234;
    r.cpu().a[2] = 0x5678;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(loader.calls, 1u);
    CHECK(loader.path == "LIBS:hand.library");
    const u32 lib = r.cpu().d[0];
    CHECK(lib != 0);
    // The registers the library's Open clobbered are back.
    CHECK_EQ(r.cpu().d[2], 0x1234u);
    CHECK_EQ(r.cpu().a[2], 0x5678u);
    CHECK_EQ(r.cpu().a[1], name);
    CHECK_EQ(r.cpu().a[6], r.base());
    CHECK_EQ(r.cpu().a[7], kStack);
    // Built by InitResident: the tag's fields, then InitStruct, then the init routine.
    CHECK(r.read_str(r.get32(lib + LN_NAME)) == "hand.library");
    CHECK(r.read_str(r.get32(lib + LIB_IDSTRING)) == "hand 3.5");
    CHECK_EQ(r.get8(lib + LN_TYPE), NT_LIBRARY);
    CHECK_EQ(r.get16(lib + LIB_VERSION), 3u);
    CHECK_EQ(r.get16(lib + LIB_REVISION), 5u);
    CHECK_EQ(r.get8(lib + 34), 0x5Au);
    CHECK_EQ(r.get32(lib + 36), loader.last_seglist);
    CHECK_EQ(r.get16(lib + LIB_NEGSIZE), 32u);
    CHECK_EQ(r.get16(lib + LIB_POSSIZE), 40u);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 1u);  // counted by its Open, not twice
    CHECK_EQ(r.get16(lib - 30), 0x4EF9u);
    CHECK_EQ(r.get16(lib - 6), 0x4EF9u);
    CHECK(r.walk(r.base() + LibList).size() == 2);

    // A second open finds it without the loader; a newer version is refused
    // without trying to load it again.
    r.cpu().a[1] = name;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], lib);
    r.cpu().a[1] = name;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 2u);

    // Its function, through its JMP vector.
    r.cpu().d[1] = 21;
    CHECK_EQ(r.call(lib, 30), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 42u);

    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::CloseLibrary), ExitReason::Halt);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 1u);
    CHECK_EQ(r.cpu().a[6], r.base());

    // A file without a resident, and a file the loader cannot find.
    r.cpu().a[1] = r.str(kNames + 0x40, "empty.library");
    r.cpu().d[0] = 0;
    const u32 free_before = r.get32(r.get32(r.base() + MemList) + MH_FREE);
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(logged("exec: no resident in LIBS:empty.library"));
    CHECK_EQ(r.get32(r.get32(r.base() + MemList) + MH_FREE), free_before);  // unloaded
    // A seglist that never ends.
    r.cpu().a[1] = r.str(kNames + 0x80, "loop.library");
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(logged_containing("exec: seglist $"));
    CHECK(logged_containing(" goes round"));
    r.cpu().a[1] = r.str(kNames + 0x60, "missing.library");
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(loader.path == "LIBS:missing.library");
}

void library_that_opens_itself_from_its_init() {
    Rig r;
    FakeLoader loader{&r, 0, "", true, 0};
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    r.cpu().a[1] = r.str(kNames, "self.library");
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    // Three loads deep the inner OpenLibrary gives 0 instead of loading again.
    CHECK_EQ(loader.calls, 3u);
    CHECK(loader.path == "LIBS:self.library");
    CHECK(!logged_containing("cannot load"));
    CHECK(logged("exec: libraries nested too deep to load self.library"));
    CHECK_EQ(r.walk(r.base() + LibList).size(), 4u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

struct ProviderState {
    u32 calls = 0;
    u32 base = 0;
    const char* name = nullptr;
    bool fail = false;
};

u32 make_provider_library(void* ctx) {
    ProviderState& s = *static_cast<ProviderState*>(ctx);
    ++s.calls;
    if (s.fail) {
        return 0;
    }
    s.base = g_exec.make_native_library(s.name, kHombreLibVersion, nullptr, 0);
    return s.base;
}

void library_provider_offers_a_library_without_a_disk_file() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "prov.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    const u32 name = r.str(kNames, "prov.library");
    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 lib = r.cpu().d[0];
    CHECK(lib != 0);
    CHECK_EQ(lib, state.base);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(r.get16(lib + LIB_VERSION), kHombreLibVersion);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 1u);
    CHECK_EQ(r.walk(r.base() + LibList).size(), 2u);

    // A second open finds it in the list without loading or making it again.
    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], lib);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 2u);

    // Above both versions fails.
    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion + 1;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
}

void a_newer_disk_library_replaces_a_provider() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    loader.version = 61;
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "newer.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    const u32 name = r.str(kNames, "newer.library");
    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 lib = r.cpu().d[0];
    CHECK(lib != 0);
    CHECK_EQ(state.calls, 0u);
    CHECK_EQ(loader.calls, 1u);
    CHECK(loader.path == "LIBS:newer.library");
    CHECK_EQ(r.get16(lib + LIB_VERSION), 61u);
    CHECK_EQ(r.get16(lib + LIB_REVISION), 5u);  // the disk init ran
    CHECK(r.read_str(r.get32(lib + LN_NAME)) == "newer.library");

    // A second open finds it without loading; above the disk version fails.
    r.cpu().a[1] = name;
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], lib);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(state.calls, 0u);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 2u);
    r.cpu().a[1] = name;
    r.cpu().d[0] = 62;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
}

void an_older_disk_library_gives_way_to_the_provider() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    loader.version = 60;
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "older.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    r.cpu().a[1] = r.str(kNames, "older.library");
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 lib = r.cpu().d[0];
    CHECK_EQ(lib, state.base);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(r.get16(lib + LIB_REVISION), 0u);  // the disk init did not run
    CHECK_EQ(r.walk(r.base() + LibList).size(), 2u);
}

void an_older_disk_library_is_unloaded_when_the_provider_fails() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    loader.version = 59;
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "old.library";
    state.fail = true;
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    const u32 free_before = r.get32(r.get32(r.base() + MemList) + MH_FREE);
    r.cpu().a[1] = r.str(kNames, "old.library");
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(r.get32(r.get32(r.base() + MemList) + MH_FREE), free_before);
    CHECK_EQ(r.walk(r.base() + LibList).size(), 1u);
}

void a_newer_disk_library_whose_init_fails_falls_back() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    loader.version = 61;
    loader.fail_init = true;
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "fail.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    r.cpu().a[1] = r.str(kNames, "fail.library");
    r.cpu().d[0] = kHombreLibVersion;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 lib = r.cpu().d[0];
    CHECK_EQ(lib, state.base);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.calls, 1u);
    CHECK(logged("exec: the resident in LIBS:fail.library failed"));
    CHECK_EQ(r.get16(lib + LIB_REVISION), 0u);
}

u32 open_named(Rig& r, const char* name, u32 version = kHombreLibVersion) {
    r.cpu().a[1] = r.str(kNames, name);
    r.cpu().d[0] = version;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    return r.cpu().d[0];
}

u32 count_named(Rig& r, const char* name) {
    u32 count = 0;
    for (const u32 node : r.walk(r.base() + LibList)) {
        count += r.read_str(r.get32(node + LN_NAME)) == name ? 1 : 0;
    }
    return count;
}

void a_provider_answers_its_name_in_any_case() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    ProviderState state;
    state.name = "case.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
    const u32 lib = open_named(r, "Case.Library");
    CHECK(lib != 0);
    CHECK_EQ(lib, state.base);
    CHECK(loader.paths == (std::vector<std::string>{"LIBS:case.library"}));
    CHECK_EQ(open_named(r, "CASE.LIBRARY"), lib);
    CHECK_EQ(open_named(r, "case.library"), lib);
    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(loader.paths.size(), 1u);
}

void a_provider_looks_for_its_disk_copy_in_its_directory() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(LibrarySpec{"LIBS:datatypes/dir.datatype", "dir.datatype", 61});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    ProviderState state;
    state.name = "dir.datatype";
    CHECK(g_exec.add_library_provider(LibraryProvider{state.name, kHombreLibVersion,
                                                      make_provider_library, &state,
                                                      "datatypes/"}));
    // By its bare name first: the disk copy is still the one found.
    const u32 lib = open_named(r, "dir.datatype");
    CHECK(lib != 0);
    CHECK_EQ(r.get16(lib + LIB_VERSION), 61u);
    CHECK_EQ(state.calls, 0u);
    CHECK_EQ(open_named(r, "datatypes/dir.datatype"), lib);
    CHECK(loader.paths == (std::vector<std::string>{"LIBS:datatypes/dir.datatype"}));
}

void a_newer_disk_copy_of_another_name_gives_way_for_good() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(LibrarySpec{"LIBS:named.library", "other.library", 61});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    ProviderState state;
    state.name = "named.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
    g_lines.clear();
    const u32 lib = open_named(r, "named.library");
    CHECK(lib != 0);
    CHECK_EQ(lib, state.base);
    CHECK(logged("exec: the resident in LIBS:named.library is not named.library"));
    CHECK_EQ(open_named(r, "named.library"), lib);
    CHECK_EQ(loader.paths.size(), 1u);
    CHECK_EQ(state.calls, 1u);
}

void a_newer_disk_copy_that_will_not_open_gives_way_for_good() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    LibrarySpec spec{"LIBS:shut.library", "shut.library", 61};
    spec.open_fails = true;
    loader.specs.push_back(spec);
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    ProviderState state;
    state.name = "shut.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
    const u32 lib = open_named(r, "shut.library");
    CHECK(lib != 0);
    CHECK_EQ(lib, state.base);
    CHECK_EQ(count_named(r, "shut.library"), 1u);
    CHECK_EQ(open_named(r, "shut.library"), lib);
    CHECK_EQ(loader.paths.size(), 1u);
    CHECK_EQ(state.calls, 1u);
}

// Three plain libraries whose inits open each other, the last the
// provided one, which is then opened at the deepest load.
void deep_load(Rig& r, SpecLoader& loader, u32 version) {
    loader.rig = &r;
    loader.specs.push_back(LibrarySpec{"LIBS:d1.library", "d1.library", 3, "d2.library"});
    loader.specs.push_back(LibrarySpec{"LIBS:d2.library", "d2.library", 3, "d3.library"});
    loader.specs.push_back(LibrarySpec{"LIBS:d3.library", "d3.library", 3, "deep.library"});
    loader.specs.push_back(LibrarySpec{"LIBS:deep.library", "deep.library", version});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
}

void at_the_deepest_load_the_disk_version_still_decides() {
    {
        Rig r;
        SpecLoader loader;
        deep_load(r, loader, 59);
        ProviderState state;
        state.name = "deep.library";
        CHECK(g_exec.add_library_provider(
            LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
        CHECK(open_named(r, "d1.library", 0) != 0);
        // The older disk copy was read, and the built-in one taken.
        CHECK(loader.paths.back() == "LIBS:deep.library");
        CHECK_EQ(state.calls, 1u);
        CHECK_EQ(count_named(r, "deep.library"), 1u);
    }
    Rig r;
    SpecLoader loader;
    deep_load(r, loader, 61);
    ProviderState state;
    state.name = "deep.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
    g_lines.clear();
    CHECK(open_named(r, "d1.library", 0) != 0);
    // The newer one cannot be started that deep, and the built-in one does
    // not stand in for it.
    CHECK(logged("exec: libraries nested too deep to load deep.library"));
    CHECK_EQ(state.calls, 0u);
    CHECK_EQ(count_named(r, "deep.library"), 0u);
}

void a_provided_library_opened_while_it_loads_is_not_loaded_twice() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"LIBS:twice.library", "twice.library", 61, "twice.library"});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    ProviderState state;
    state.name = "twice.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));
    const u32 lib = open_named(r, "twice.library");
    CHECK(lib != 0);
    CHECK_EQ(r.get16(lib + LIB_VERSION), 61u);
    CHECK_EQ(loader.paths.size(), 1u);
    CHECK_EQ(count_named(r, "twice.library"), 1u);
    CHECK_EQ(state.calls, 0u);
}

void a_plain_library_is_unaffected_by_a_provider() {
    Rig r;
    FakeLoader loader{&r, 0, "", false, 0};
    g_exec.set_segment_loader(SegmentLoader{fake_load, &loader});
    ProviderState state;
    state.name = "prov.library";
    CHECK(g_exec.add_library_provider(
        LibraryProvider{state.name, kHombreLibVersion, make_provider_library, &state}));

    r.cpu().a[1] = r.str(kNames, "hand.library");
    r.cpu().d[0] = 2;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    CHECK_EQ(loader.calls, 1u);
    CHECK_EQ(state.calls, 0u);
    CHECK_EQ(r.get16(r.cpu().d[0] + LIB_VERSION), 3u);
}

void init_resident_and_make_library_through_vectors() {
    Rig r;
    // A Resident whose match tag does not point at itself.
    const u32 res = kData;
    r.put16(res, RTC_MATCHWORD);
    r.put32(res + RT_MATCHTAG, res + 2);
    r.cpu().a[1] = res;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::InitResident), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // A plain (not RTF_AUTOINIT) resident: its init is called with D0 = 0,
    // A0 = seglist, A6 = ExecBase and its D0 is the result.
    const u32 init = kSub;
    r.code(init, {0x200E, 0x4E75});  // MOVE.L A6,D0 ; RTS
    r.put32(res + RT_MATCHTAG, res);
    r.put8(res + RT_FLAGS, 0);
    r.put32(res + RT_INIT, init);
    r.cpu().a[1] = res;
    r.cpu().d[1] = 0x1234;
    CHECK_EQ(r.exec(exec_lvo::InitResident), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());

    // MakeLibrary with an absolute vector table and no init struct, then
    // AddLibrary and SumLibrary.
    const u32 table = kData + 0x100;
    r.put32(table, 0x00123456);
    r.put32(table + 4, 0x00ABCDEF);
    r.put32(table + 8, 0xFFFFFFFF);
    r.cpu().a[0] = table;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 50;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::MakeLibrary), ExitReason::Halt);
    const u32 lib = r.cpu().d[0];
    CHECK(lib != 0);
    CHECK_EQ(r.get16(lib + LIB_NEGSIZE), 12u);
    CHECK_EQ(r.get16(lib + LIB_POSSIZE), 50u);
    CHECK_EQ(r.get16(lib - 6), 0x4EF9u);
    CHECK_EQ(r.get32(lib - 4), 0x00123456u);
    CHECK_EQ(r.get16(lib - 12), 0x4EF9u);
    CHECK_EQ(r.get32(lib - 10), 0x00ABCDEFu);
    r.put32(lib + LN_NAME, r.str(kNames, "made.library"));
    r.put8(lib + LIB_FLAGS, LIBF_SUMUSED);
    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::AddLibrary), ExitReason::Halt);
    CHECK_EQ(r.get8(lib + LN_TYPE), NT_LIBRARY);
    CHECK_EQ(r.get32(lib + LIB_SUM),
             r.get32(lib - 12) + r.get32(lib - 8) + r.get32(lib - 4));
    CHECK(r.walk(r.base() + LibList).size() == 2);
    r.put32(lib - 4, 0x00222222);
    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::SumLibrary), ExitReason::Halt);
    CHECK(logged_containing("exec: checksum"));

    // SetFunction: a JMP vector gives back its old target, and a native
    // vector its A-line call and RTS moved to a stub of their own.
    r.cpu().a[1] = lib;
    r.cpu().a[0] = static_cast<u32>(-6);
    r.cpu().d[0] = 0x00333333;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x00222222u);
    CHECK_EQ(r.get16(lib - 6), 0x4EF9u);
    CHECK_EQ(r.get32(lib - 4), 0x00333333u);
    CHECK_EQ(r.get32(lib + LIB_SUM),
             r.get32(lib - 12) + r.get32(lib - 8) + r.get32(lib - 4));
    const u32 native_vec = r.base() - exec_lvo::SumLibrary;
    const u32 call = r.get16(native_vec);
    CHECK_EQ(call & 0xF000u, 0xA000u);
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = static_cast<u32>(-static_cast<i32>(exec_lvo::SumLibrary));
    r.cpu().d[0] = 0x00444444;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    const u32 stub = r.cpu().d[0];
    CHECK(stub != 0);
    CHECK_EQ(r.get16(stub), call);
    CHECK_EQ(r.get16(stub + 2), 0x4E75u);
    CHECK_EQ(r.get16(native_vec), 0x4EF9u);
    CHECK_EQ(r.get32(native_vec + 2), 0x00444444u);

    // A data size below the Library structure gets a whole Library, and
    // lib_PosSize says so.
    r.put32(table, 0x00123456);
    r.put32(table + 4, 0xFFFFFFFF);
    r.cpu().a[0] = table;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::MakeLibrary), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    CHECK_EQ(r.get16(r.cpu().d[0] + LIB_POSSIZE), LIB_SIZE);

    // MakeFunctions with word offsets from a base; returns the table size.
    const u32 target = kData + 0x300;
    r.put16(table, 0x0010);
    r.put16(table + 2, 0x0020);
    r.put16(table + 4, 0xFFFF);
    r.cpu().a[0] = target;
    r.cpu().a[1] = table;
    r.cpu().a[2] = 0x5000;
    CHECK_EQ(r.exec(exec_lvo::MakeFunctions), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 12u);
    CHECK_EQ(r.get32(target - 4), 0x5010u);
    CHECK_EQ(r.get32(target - 10), 0x5020u);

    // InitStruct: clears, then copies, repeats and places bytes, words, longs.
    const u32 mem = kData + 0x400;
    for (u32 i = 0; i < 32; ++i) {
        r.put8(mem + i, 0xEE);
    }
    const u32 it = kData + 0x500;
    r.code(it, {0x1101, 0x2222, 0x3333,          // 2 words to the start
                0x5100, 0x7777,                  // the word 0x7777 twice more
                0x8008, 0x1122, 0x3344,          // a long at offset 8
                0xA00E, 0x5500,                  // the byte 0x55 at offset 14
                0xD000, 0x0010, 0xABCD,          // the word 0xABCD at offset 16
                0x2201, 0x0203, 0x0000});        // bytes 1, 2, 3 after it (offset 18)
    r.cpu().a[1] = it;
    r.cpu().a[2] = mem;
    r.cpu().d[0] = 24;
    CHECK_EQ(r.exec(exec_lvo::InitStruct), ExitReason::Halt);
    CHECK_EQ(r.get16(mem), 0x2222u);
    CHECK_EQ(r.get16(mem + 2), 0x3333u);
    CHECK_EQ(r.get16(mem + 4), 0x7777u);
    CHECK_EQ(r.get16(mem + 6), 0x7777u);
    CHECK_EQ(r.get32(mem + 8), 0x11223344u);
    CHECK_EQ(r.get8(mem + 12), 0u);
    CHECK_EQ(r.get8(mem + 14), 0x55u);
    CHECK_EQ(r.get16(mem + 16), 0xABCDu);
    CHECK_EQ(r.get8(mem + 18), 1u);
    CHECK_EQ(r.get8(mem + 19), 2u);
    CHECK_EQ(r.get8(mem + 20), 3u);
    CHECK_EQ(r.get8(mem + 23), 0u);
    CHECK_EQ(r.get8(mem + 24), 0xEEu);  // past the cleared size
    // The size field 3 has no meaning on the 68000.
    r.code(it, {0x3000, 0x0000});
    r.cpu().a[1] = it;
    r.cpu().a[2] = mem;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::InitStruct), ExitReason::Unimplemented);
    CHECK(logged_containing("exec: InitStruct"));

    // A vector table that runs off the end of guest memory.
    r.put32(kTestGuestBytes - 4, 0x1000);
    r.cpu().a[0] = kTestGuestBytes - 4;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 40;
    CHECK_EQ(r.exec(exec_lvo::MakeLibrary), ExitReason::BusError);
}

char g_library_names[40][16];

void any_number_of_native_libraries() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}};
    u32 made = 0;
    for (u32 i = 0; i < 40; ++i) {
        std::snprintf(g_library_names[i], sizeof g_library_names[i], "n%u.library", i);
        if (g_exec.make_native_library(g_library_names[i], kHombreLibVersion, fns, 1) != 0) {
            ++made;
        }
    }
    CHECK_EQ(made, 40u);
    CHECK_EQ(r.walk(r.base() + LibList).size(), 41u);
    // The first ones have their resident tag on ResModules after exec's; the
    // 33rd long ends the array.
    const u32 modules = r.get32(r.base() + ResModules);
    for (u32 i = 0; i < 32; ++i) {
        CHECK(r.get32(modules + i * 4) != 0);
    }
    CHECK_EQ(r.get32(modules + 32 * 4), 0u);
    const u32 last = r.get32(modules + 31 * 4);
    CHECK(r.read_str(r.get32(last + RT_NAME)) == "n30.library");
    CHECK_EQ(r.get32(last + RT_IDSTRING), r.get32(last + RT_NAME));
    CHECK_EQ(r.get8(last + RT_VERSION), 60u);
    CHECK_EQ(r.get8(last + RT_TYPE), NT_LIBRARY);
}

void native_library_limits_are_logged() {
    // Over-long names and vector tables are refused with a line of their own.
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}};
    std::string long_name(300, 'x');
    CHECK_EQ(g_exec.make_native_library(long_name.c_str(), 1, fns, 1), 0u);
    CHECK(logged("exec: library name longer than 255 bytes"));
    CHECK_EQ(g_exec.make_native_library("big.library", 1, fns, 20000), 0u);
    CHECK(logged("exec: big.library has more than 10922 vectors"));
}

void task_set_before_init_is_kept() {
    Rig r;
    const u32 task = kData;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(task + i, 0);
    }
    g_exec.set_this_task(task);
    CHECK(g_exec.init(r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    CHECK_EQ(r.get32(r.base() + ThisTask), task);
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], task);
    r.cpu().d[0] = 0x10;
    r.cpu().d[1] = 0x10;
    CHECK_EQ(r.exec(exec_lvo::SetSignal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x10u);
}

void raw_do_fmt_hex_case_and_null_strings() {
    Rig r;
    const u32 data = kData + 0x200;
    r.put32(data, 0);
    r.put32(data + 4, 0);
    r.put32(data + 8, 0x00ABCDEF);
    r.put16(data + 12, 0xFF);
    r.put32(data + 14, 0xBEEF);
    r.cpu().a[0] = r.str(kData, "[%s][%b][%lx][%x][%lX][%5s]");
    r.cpu().a[1] = data;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = kData + 0x400;
    r.put32(data + 18, 0);
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(r.read_str(kData + 0x400) == "[][][ABCDEF][FF][BEEF][     ]");
    CHECK_EQ(r.cpu().d[0], data + 22);

    // %lU and %D, which locale.library groups, come out as %lu and %d.
    r.put32(data, 123456);
    r.put16(data + 4, 0xFFFE);
    r.cpu().a[0] = r.str(kData, "[%lU][%D]");
    r.cpu().a[1] = data;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = kData + 0x400;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(r.read_str(kData + 0x400) == "[123456][-2]");
}

// --- tasks and signals --------------------------------------------------

void tasks_and_signals() {
    Rig r;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // Without a task the signals are still kept.
    r.cpu().d[0] = 0x100;
    r.cpu().d[1] = 0x100;
    CHECK_EQ(r.exec(exec_lvo::SetSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    r.cpu().d[0] = 0x300;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x100u);

    const u32 task = kData;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(task + i, 0);
    }
    r.put8(task + LN_TYPE, NT_TASK);
    r.put32(task + LN_NAME, r.str(kNames, "shell"));
    g_exec.set_this_task(task);
    CHECK_EQ(r.get32(r.base() + ThisTask), task);
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], task);
    r.cpu().a[1] = r.str(kNames + 0x20, "shell");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], task);
    r.cpu().a[1] = r.str(kNames + 0x20, "other");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // SetSignal sets the masked bits and returns the old ones.
    r.cpu().d[0] = 0xF0F0;
    r.cpu().d[1] = 0x00FF;
    CHECK_EQ(r.exec(exec_lvo::SetSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x00F0u);
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::SetSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x00F0u);

    // Wait takes the pending signals of its set and clears them.
    r.cpu().d[0] = 0x0030;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x0030u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x00C0u);
    CHECK(g_lines.empty());
    // Nothing else can signal: waiting for anything not pending ends the run.
    r.cpu().d[0] = 0x0001;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK(logged("exec: Wait with no signals pending"));

    // A task whose name is out of reach.
    r.put32(task + LN_NAME, kTestGuestBytes);
    r.cpu().a[1] = r.str(kNames + 0x20, "shell");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::BusError);
}

void forbid_and_disable_count() {
    Rig r;
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 1u);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0u);
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
}

// --- memory copies and caches -------------------------------------------

void copy_mem() {
    Rig r;
    for (u32 i = 0; i < 16; ++i) {
        r.put8(kData + i, i + 1);
    }
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x101;  // odd is fine for CopyMem
    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(r.get8(kData + 0x101 + i), i + 1);
    }
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x200;
    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::CopyMemQuick), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0x20C), 0x0D0E0F10u);
    // Overlapping copies move the bytes as they were.
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 4;
    r.cpu().d[0] = 12;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 4), 0x01020304u);
    CHECK_EQ(r.get32(kData + 12), 0x090A0B0Cu);
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x300;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);

    // Out of reach on either side, and lengths that wrap.
    r.cpu().a[0] = kTestGuestBytes - 8;
    r.cpu().a[1] = kData;
    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    r.cpu().a[0] = kData;
    r.cpu().a[1] = 0xFFFFFFF0;
    r.cpu().d[0] = 0x20;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x100;
    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::CopyMemQuick), ExitReason::BusError);
}

// --- the address mask ---------------------------------------------------

// With the 68000's 24-bit mask a pointer with flags in its top byte reaches
// what its low 24 bits reach, in exec's natives as in translated code.
void high_byte_pointers_reach_their_24_bit_alias() {
    Rig r;
    g_jit.set_address_mask(0x00FFFFFF);
    const u32 name = r.str(kData, "exec.library");
    r.cpu().a[1] = 0x80000000 | name;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], r.base());

    for (u32 i = 0; i < 16; ++i) {
        r.put8(kData + 0x100 + i, 0xA0 + i);
    }
    r.cpu().a[0] = 0x80000000 | (kData + 0x100);
    r.cpu().a[1] = 0xFF000000 | (kData + 0x200);
    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0x20C), 0xACADAEAFu);
    // An overlapping copy through two aliases picks its direction from
    // the addresses guest memory sees.
    r.cpu().a[0] = 0x01000000 | (kData + 0x200);
    r.cpu().a[1] = kData + 0x204;
    r.cpu().d[0] = 12;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0x204), 0xA0A1A2A3u);
    CHECK_EQ(r.get32(kData + 0x20C), 0xA8A9AAABu);

    // RawDoFmt: format, data stream, %s argument and buffer all tagged.
    const u32 fmt = r.str(kData + 0x300, "%s=%ld");
    const u32 data = kData + 0x400;
    r.put32(data, 0x40000000 | r.str(kData + 0x500, "n"));
    r.put32(data + 4, 42);
    r.cpu().a[0] = 0xC0000000 | fmt;
    r.cpu().a[1] = 0x80000000 | data;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = 0x7F000000 | (kData + 0x600);
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(r.read_str(kData + 0x600) == "n=42");
    CHECK_EQ(r.cpu().d[0], (0x80000000 | data) + 8);

    // FreeMem of a tagged pointer frees the block.
    const auto before = r.chunks();
    r.cpu().d[0] = 64;
    r.cpu().d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 block = r.cpu().d[0];
    CHECK(block != 0);
    r.cpu().a[1] = 0x80000000 | block;
    r.cpu().d[0] = 64;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK(r.chunks() == before);

    // A range whose masked start is in memory but which runs past the end
    // still faults, at the first byte outside, as the pointer was given.
    r.cpu().a[0] = 0x80000000 | (kTestGuestBytes - 8);
    r.cpu().a[1] = kData;
    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x80000000 | kTestGuestBytes);

    // Under a wider mask the high bits it keeps still fault cleanly.
    g_jit.set_address_mask(0x0FFFFFFF);
    r.cpu().a[1] = 0x81000000 | name;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x81000000 | name);
    r.cpu().a[0] = kData;
    r.cpu().a[1] = 0x02000000;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x02000000u);

    // Without a mask, the default, a tagged pointer is out of reach.
    g_jit.set_address_mask(0xFFFFFFFF);
    r.cpu().a[1] = 0x80000000 | name;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x80000000 | name);
    r.cpu().a[0] = 0x80000000 | kData;
    r.cpu().a[1] = kData + 0x100;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x80000000 | kData);
}

// JSR $3000.w ; MOVE.W #$7002,$3000.w ; <two words> ; JSR $3000.w ; JMP $400.w
// with $3000: MOVEQ #1,D0 ; RTS. The middle words either clear the caches
// or do nothing.
u32 self_modifying_run(u16 first, u16 second) {
    Rig r;
    r.code(kSub, {0x7001, 0x4E75});
    r.code(kCode, {0x2C78, 0x0004, 0x4EB8, kSub, 0x31FC, 0x7002, kSub, first, second, 0x4EB8,
                   kSub, 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
    return r.cpu().d[0];
}

void cache_clear_flushes_the_translations() {
    CHECK_EQ(self_modifying_run(0x4E71, 0x4E71), 1u);  // NOPs: the stale block runs
    CHECK_EQ(self_modifying_run(0x4EAE, disp(exec_lvo::CacheClearU)), 2u);
    CHECK_EQ(self_modifying_run(0x4EAE, disp(exec_lvo::CacheClearE)), 2u);
}

// CacheControl keeps the cache bits a program sets and answers the old ones.
void cache_control_keeps_the_bits() {
    Rig r;
    r.cpu().d[0] = 0x3;
    r.cpu().d[1] = 0x3;
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0x1;
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 3u);
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

u32 reboots = 0;

void cold_reboot_asks_for_a_restart_and_ends_the_program() {
    Rig r;
    g_exec.set_cold_reboot([] { ++reboots; });
    CHECK_EQ(r.exec(exec_lvo::ColdReboot), ExitReason::Reset);
    CHECK_EQ(reboots, 1u);
    g_exec.set_cold_reboot(nullptr);
}

// There is no cache for DMA to miss: CachePreDMA answers the address as
// the one to give the hardware, the length as asked, and CachePostDMA
// changes nothing.
void cache_dma_calls_leave_the_memory_as_it_is() {
    Rig r;
    r.put32(kData, 0x1000);
    for (const u32 flags : {0u, 2u, 8u}) {
        r.cpu().a[0] = 0x12346;
        r.cpu().a[1] = kData;
        r.cpu().d[0] = flags;
        CHECK_EQ(r.exec(exec_lvo::CachePreDMA), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0x12346u);
        CHECK_EQ(r.get32(kData), 0x1000u);
        r.cpu().d[0] = flags;
        CHECK_EQ(r.exec(exec_lvo::CachePostDMA), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[0], 0x12346u);
        CHECK_EQ(r.get32(kData), 0x1000u);
        CHECK_EQ(r.cpu().a[7], kStack);
    }
}

// --- RawDoFmt -----------------------------------------------------------

void raw_do_fmt_into_a_buffer() {
    Rig r;
    const u32 fmt = kData;
    const u32 data = kData + 0x200;
    const u32 buf = kData + 0x400;
    const u32 abc = r.str(kData + 0x600, "abc");
    const u32 abcdef = r.str(kData + 0x610, "abcdef");
    const u32 bstr = kData + 0x620;
    r.put8(bstr, 3);
    r.put8(bstr + 1, 'x');
    r.put8(bstr + 2, 'y');
    r.put8(bstr + 3, 'z');
    r.str(fmt, "%s|%ld|%lu|%lx|%lc|%%|%d|%u|%x|%c|%5ld|%-5ld|%05lx|%.3s|%b|%06ld|%s|%lX!");
    u32 at = data;
    auto l = [&](u32 v) { r.put32(at, v); at += 4; };
    auto w = [&](u32 v) { r.put16(at, v); at += 2; };
    l(abc);
    l(static_cast<u32>(-42));
    l(4000000000u);
    l(0xBEEF);
    l('Z');
    w(static_cast<u16>(-7));
    w(65535);
    w(0xAB);
    w('q');
    l(42);
    l(42);
    l(0x1F);
    l(abcdef);
    l(bstr >> 2);
    l(static_cast<u32>(-42));
    l(0);
    l(0xC0DE);
    r.cpu().a[0] = fmt;
    r.cpu().a[1] = data;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = buf;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(r.read_str(buf) ==
          "abc|-42|4000000000|BEEF|Z|%|-7|65535|AB|q|   42|42   |0001F|abc|xyz|-00042||C0DE!");
    CHECK_EQ(r.cpu().d[0], at);
    CHECK_EQ(r.cpu().a[3], buf);  // A3 is the caller's again
    CHECK_EQ(r.cpu().a[0], fmt);
}

void raw_do_fmt_through_a_character_routine() {
    Rig r;
    const u32 fmt = r.str(kData, "n=%ld, s=%s");
    const u32 data = kData + 0x200;
    r.put32(data, 1234);
    r.put32(data + 4, r.str(kData + 0x300, "ok"));
    const u32 buf = kData + 0x400;
    for (u32 i = 0; i < 32; ++i) {
        r.put8(buf + i, 0xEE);
    }
    r.code(kSub, {0x16C0, 0x4E75});  // MOVE.B D0,(A3)+ ; RTS
    r.cpu().a[0] = fmt;
    r.cpu().a[1] = data;
    r.cpu().a[2] = kSub;
    r.cpu().a[3] = buf;
    r.cpu().d[5] = 0x5555;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(r.read_str(buf) == "n=1234, s=ok");
    CHECK_EQ(r.get8(buf + 12), 0u);      // the NUL went through the routine too
    CHECK_EQ(r.get8(buf + 13), 0xEEu);
    CHECK_EQ(r.cpu().d[0], data + 8);
    CHECK_EQ(r.cpu().a[3], buf);
    CHECK_EQ(r.cpu().d[5], 0x5555u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void raw_do_fmt_on_bad_input() {
    Rig r;
    // A word argument at an odd address.
    r.cpu().a[0] = r.str(kData, "%d");
    r.cpu().a[1] = kData + 0x201;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = kData + 0x400;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, kData + 0x201);
    // A format string out of reach.
    r.cpu().a[0] = kTestGuestBytes;
    r.cpu().a[1] = kData + 0x200;
    r.cpu().a[3] = kData + 0x400;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::BusError);
    // A buffer that runs off the end of memory.
    r.cpu().a[0] = r.str(kData, "hello");
    r.cpu().a[3] = kTestGuestBytes - 2;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    // A character routine that faults.
    r.code(kSub, {0x16C0, 0x4E75});  // MOVE.B D0,(A3)+ ; RTS
    r.cpu().a[0] = r.str(kData, "hello");
    r.cpu().a[2] = kSub;
    r.cpu().a[3] = kTestGuestBytes - 1;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::BusError);
    // A character routine that calls RawDoFmt again, without end.
    r.code(kSub, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::RawDoFmt), 0x4E75});
    g_lines.clear();
    r.cpu().a[0] = r.str(kData, "x");
    r.cpu().a[2] = kSub;
    r.cpu().a[3] = kData + 0x400;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Unimplemented);
    CHECK(logged("exec: calls into 68000 code nested too deep"));
}

// RawDoFmt of 50 characters through a routine that runs 100 blocks for
// each, from a run allowed max_blocks.
ExitReason raw_do_fmt_with_a_slow_routine(Rig& r, u64 max_blocks) {
    r.code(kSub, {0x7263, 0x51C9, 0xFFFE, 0x4E75});  // MOVEQ #99,D1 ; DBRA D1,* ; RTS
    r.cpu().a[0] = r.str(kData, std::string(50, 'x').c_str());
    r.cpu().a[1] = kData + 0x200;
    r.cpu().a[2] = kSub;
    r.cpu().a[3] = kData + 0x400;
    r.code(kCall, {0x4EAE, disp(exec_lvo::RawDoFmt), 0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    r.cpu().a[7] = kStack;
    return r.go(kCall, max_blocks);
}

// What a format gives C++, and how far it read the data stream.
std::string formatted(Rig& r, u32 format, u32& data) {
    struct Text {
        std::string text;
        bool put(u32 c) {
            text += static_cast<char>(c);
            return true;
        }
    } sink;
    native::Bus b(r.m);
    CHECK(g_exec.format_text(b, format, data, FormatSink(sink)));
    return sink.text;
}

// Text C++ formats goes through a patch on RawDoFmt, however long it is,
// and the memory it took meanwhile comes back.
void text_formatted_for_cpp_runs_the_patch() {
    Rig r;
    r.str(kData, "%ld %s");
    r.put32(kData + 0x200, 9600);
    r.put32(kData + 0x204, r.str(kData + 0x300, std::string(1000, 'x')));
    u32 data = kData + 0x200;
    CHECK(formatted(r, kData, data) == "9600 " + std::string(1000, 'x'));
    CHECK_EQ(data, kData + 0x208);

    r.mark_formatted_text();
    const u32 before = g_exec.free_bytes();
    r.cpu().d[3] = 0x3333;
    r.cpu().a[2] = 0x2222;
    data = kData + 0x200;
    CHECK(formatted(r, kData, data) == "=9600 " + std::string(1000, 'x'));
    CHECK_EQ(data, kData + 0x208);
    CHECK_EQ(r.cpu().d[3], 0x3333u);
    CHECK_EQ(r.cpu().a[2], 0x2222u);
    CHECK_EQ(g_exec.free_bytes(), before);

    // An empty format is a text of the patch's own character alone.
    r.str(kData, "");
    CHECK(formatted(r, kData, data) == "=");

    // Out of the patch's reach a sink that stops ends the text.
    struct Three {
        u32 count = 0;
        bool put(u32) { return ++count < 3; }
    } three;
    r.str(kData, "12345");
    native::Bus b(r.m);
    CHECK(!g_exec.format_text(b, kData, data, FormatSink(three)));
    CHECK_EQ(three.count, 3u);
    CHECK_EQ(g_exec.free_bytes(), before);
}

// The blocks a character routine runs count against the budget of the run
// that called RawDoFmt: nested calls cannot multiply it.
void calls_from_natives_share_the_block_budget() {
    Rig r;
    CHECK_EQ(raw_do_fmt_with_a_slow_routine(r, 100000), ExitReason::Halt);
    CHECK(g_lines.empty());
    CHECK_EQ(raw_do_fmt_with_a_slow_routine(r, 2000), ExitReason::Budget);
    CHECK(logged("m68k: block budget used up in a call from a native"));
    // The next run starts with a budget of its own.
    g_lines.clear();
    CHECK_EQ(raw_do_fmt_with_a_slow_routine(r, 100000), ExitReason::Halt);
    CHECK(g_lines.empty());
}

// A function that runs very long ends the run, except where the caller lets
// it take its time, as for one that waits for the user.
void a_long_function_runs_to_its_end_when_let() {
    Rig r;
    // MOVE.L #$1100000,D1 ; SUBQ.L #1,D1 ; BNE.S *-2 ; MOVEQ #7,D0 ; RTS
    r.code(kSub, {0x223C, 0x0110, 0x0000, 0x5381, 0x66FC, 0x7007, 0x4E75});
    g_jit.flush();
    r.cpu().a[7] = kStack;
    u32 d0 = 0;
    const u32 base = kSub + LIB_VECTSIZE;
    CHECK(g_exec.call_library(base, LIB_VECTSIZE, {}, d0, true));
    CHECK_EQ(d0, 7u);
    CHECK(!g_exec.call_library(base, LIB_VECTSIZE, {}, d0));
    CHECK_EQ(r.cpu().exit, ExitReason::Budget);
}

// A format's output is capped: twelve %99999d would give 1199988
// characters, and the buffer gets the first MiB of them and no NUL.
void raw_do_fmt_output_is_capped() {
    Rig r;
    constexpr u32 kCap = 1u << 20;
    const u32 kBuffer = g_exec.raw_alloc(kCap + 8, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(kBuffer != 0);
    std::string fmt;
    for (u32 i = 0; i < 12; ++i) {
        fmt += "%99999d";
    }
    const u32 data = kData + 0x200;
    for (u32 i = 0; i < 12; ++i) {
        r.put16(data + 2 * i, i);
    }
    r.put8(kBuffer + kCap, 0xEE);
    r.cpu().a[0] = r.str(kData, fmt.c_str());
    r.cpu().a[1] = data;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = kBuffer;
    r.cpu().d[0] = 0x5A5A5A5A;
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Halt);
    CHECK(logged("RawDoFmt: format output limit of 1048576 characters reached"));
    CHECK_EQ(r.get8(kBuffer), static_cast<u32>(' '));
    CHECK_EQ(r.get8(kBuffer + 99998), static_cast<u32>('0'));
    CHECK_EQ(r.get8(kBuffer + kCap - 1), static_cast<u32>(' '));
    CHECK_EQ(r.get8(kBuffer + kCap), 0xEEu);
    CHECK_EQ(r.cpu().d[0], 0x5A5A5A5Au);  // stopped: no result
}

// --- message ports and signals ------------------------------------------

u32 make_test_task(Rig& r, u32 at = kData) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(at + i, 0);
    }
    r.put8(at + LN_TYPE, NT_TASK);
    r.put32(at + TC_SIGALLOC, 0x0000FFFF);
    g_exec.set_this_task(at);
    return at;
}

void create_and_delete_port_balance_memory_and_signals() {
    Rig r;
    const u32 task = make_test_task(r);
    const auto before = r.chunks();
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    CHECK_EQ(r.get8(port + LN_TYPE), NT_MSGPORT);
    CHECK_EQ(r.get8(port + mp_Flags), PA_SIGNAL);
    CHECK_EQ(r.get8(port + mp_SigBit), 16u);
    CHECK_EQ(r.get32(port + mp_SigTask), task);
    CHECK_EQ(r.get8(port + mp_MsgList + LH_TYPE), NT_MESSAGE);
    CHECK(r.walk(port + mp_MsgList).empty());
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0001FFFFu);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::DeleteMsgPort), ExitReason::Halt);
    CHECK(r.chunks() == before);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0000FFFFu);

    // DeleteMsgPort(0) is a no-op.
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::DeleteMsgPort), ExitReason::Halt);
    CHECK(r.chunks() == before);

    // C++ helpers balance memory and signals too.
    const u32 cpp_port = g_exec.create_port();
    CHECK(cpp_port != 0);
    CHECK_EQ(r.get8(cpp_port + mp_SigBit), 16u);
    g_exec.delete_port(cpp_port);
    g_exec.delete_port(0);
    CHECK(r.chunks() == before);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0000FFFFu);

    // When no signal is free, CreateMsgPort frees the port block and returns 0.
    r.put32(task + TC_SIGALLOC, 0xFFFFFFFF);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(r.chunks() == before);
}

void alloc_signal_picks_bit_16_first_and_free_signal_releases_it() {
    Rig r;
    const u32 task = make_test_task(r);
    r.put32(task + TC_SIGRECVD, 1u << 16);

    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 16u);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0001FFFFu);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);  // cleared on allocation

    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 17u);

    r.cpu().d[0] = 16;
    CHECK_EQ(r.exec(exec_lvo::FreeSignal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0002FFFFu);

    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 16u);
}

void signal_numbers_are_bytes() {
    Rig r;
    const u32 task = make_test_task(r);
    r.cpu().d[0] = 0x04636AFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 16u);
    r.cpu().d[0] = 0x04636A10;
    CHECK_EQ(r.exec(exec_lvo::FreeSignal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0000FFFFu);
}

void alloc_signal_specific_bit_and_taken_bit_fails() {
    Rig r;
    const u32 task = make_test_task(r);

    r.cpu().d[0] = 20;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 20u);

    // Allocating the same bit again fails with -1.
    r.cpu().d[0] = 20;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);

    // Bits 0..15 are reserved in tc_SigAlloc.
    r.cpu().d[0] = 5;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);

    // Out-of-range bit numbers fail cleanly.
    r.cpu().d[0] = 32;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);

    // Exhausting all 16 user signals leaves none for AllocSignal(-1).
    r.put32(task + TC_SIGALLOC, 0xFFFFFFFF);
    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);
}

// --- traps ----------------------------------------------------------------

u32 alloc_trap(Rig& r, u32 number) {
    r.cpu().d[0] = number;
    CHECK_EQ(r.exec(exec_lvo::AllocTrap), ExitReason::Halt);
    return r.cpu().d[0];
}

void alloc_trap_gives_a_trap_of_the_tasks_own() {
    Rig r;
    const u32 task = make_test_task(r);
    // The task starts with trap 15 the system's.
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0u);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8001u);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 1u);
    CHECK_EQ(alloc_trap(r, 5), 5u);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8023u);
    // A taken trap, the system's and a number that is none fail with -1.
    CHECK_EQ(alloc_trap(r, 5), 0xFFFFFFFFu);
    CHECK_EQ(alloc_trap(r, 15), 0xFFFFFFFFu);
    CHECK_EQ(alloc_trap(r, 16), 0xFFFFFFFFu);
    CHECK_EQ(alloc_trap(r, 0x80000000), 0xFFFFFFFFu);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFE), 0xFFFFFFFFu);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8023u);
    // No trap is enabled by allocating it.
    CHECK_EQ(r.get16(task + TC_TRAPABLE), 0u);
    // The next free number is the lowest, until none is left.
    for (const u32 expected : {2u, 3u, 4u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u}) {
        CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), expected);
    }
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0xFFFFFFFFu);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0xFFFFu);
    CHECK(g_lines.empty());
}

void alloc_trap_keeps_the_pool_of_each_task_and_what_it_holds() {
    Rig r;
    const u32 first = make_test_task(r);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0u);
    const u32 second = make_test_task(r, kData + 0x100);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0u);
    CHECK_EQ(r.get16(first + TC_TRAPALLOC), 0x8001u);
    CHECK_EQ(r.get16(second + TC_TRAPALLOC), 0x8001u);
    // A pool the task was given is the one that counts.
    r.put16(second + TC_TRAPALLOC, 0x8007);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 3u);
    CHECK_EQ(alloc_trap(r, 1), 0xFFFFFFFFu);
    CHECK_EQ(r.get16(second + TC_TRAPALLOC), 0x800Fu);
    // Without a task there is no pool.
    g_exec.set_this_task(0);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0xFFFFFFFFu);
}

void a_patched_alloc_trap_is_called() {
    Rig r;
    make_test_task(r);
    // MOVEQ #7,D0 ; RTS
    r.code(kSub, {0x7007, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::AllocTrap;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 7u);
    CHECK_EQ(g_exec.alloc_trap(0xFFFFFFFF), 7u);
    CHECK_EQ(r.get16(g_exec.this_task() + TC_TRAPALLOC), 0u);
}

void free_trap(Rig& r, u32 number) {
    r.cpu().d[0] = number;
    CHECK_EQ(r.exec(exec_lvo::FreeTrap), ExitReason::Halt);
}

void free_trap_gives_a_trap_back() {
    Rig r;
    const u32 task = make_test_task(r);
    CHECK_EQ(alloc_trap(r, 3), 3u);
    CHECK_EQ(alloc_trap(r, 9), 9u);
    free_trap(r, 3);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8200u);
    // It is the lowest free trap again, and may be asked for by number.
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0u);
    free_trap(r, 0);
    CHECK_EQ(alloc_trap(r, 0xFFFFFFFF), 0u);
    free_trap(r, 0);
    CHECK_EQ(alloc_trap(r, 3), 3u);
    // A trap that was not allocated, and a number that is none, change
    // nothing, and neither does the system's trap.
    free_trap(r, 4);
    free_trap(r, 16);
    free_trap(r, 0xFFFFFFFF);
    free_trap(r, 15);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8208u);
    // Without a pool the task still has trap 15.
    r.put16(task + TC_TRAPALLOC, 0);
    free_trap(r, 2);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0u);
    CHECK_EQ(alloc_trap(r, 15), 0xFFFFFFFFu);
    // Without a task there is nothing to free.
    g_exec.set_this_task(0);
    free_trap(r, 3);
    CHECK(g_lines.empty());
}

void a_patched_free_trap_is_called() {
    Rig r;
    const u32 task = make_test_task(r);
    CHECK_EQ(alloc_trap(r, 2), 2u);
    // RTS
    r.code(kSub, {0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::FreeTrap;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    // The patch frees nothing, by the vector or by the gate.
    free_trap(r, 2);
    g_exec.free_trap(2);
    CHECK_EQ(r.get16(task + TC_TRAPALLOC), 0x8004u);
}

void put_and_get_msg_preserve_order_and_signal_the_task() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    const u32 msg1 = kData + 0x200;
    const u32 msg2 = kData + 0x240;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg1 + i, 0);
        r.put8(msg2 + i, 0);
    }

    r.cpu().a[0] = port;
    r.cpu().a[1] = msg1;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::Halt);
    CHECK_EQ(r.get8(msg1 + LN_TYPE), NT_MESSAGE);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);

    r.put32(task + TC_SIGRECVD, 0);
    r.cpu().a[0] = port;
    r.cpu().a[1] = msg2;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::Halt);
    CHECK_EQ(r.get8(msg2 + LN_TYPE), NT_MESSAGE);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg1);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg2);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // PA_IGNORE queues the message without signaling the task.
    r.put32(task + TC_SIGRECVD, 0);
    r.put8(port + mp_Flags, PA_IGNORE);
    CHECK(g_exec.post_message(port, msg1));
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);
    CHECK_EQ(g_exec.get_message(port), msg1);
    g_exec.delete_port(port);
}

void get_msg_on_empty_port_returns_zero() {
    Rig r;
    make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(g_exec.get_message(port), 0u);
    g_exec.delete_port(port);
}

void waitport_returns_a_queued_message_without_removing_it() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    const u32 msg1 = kData + 0x200;
    const u32 msg2 = kData + 0x240;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg1 + i, 0);
        r.put8(msg2 + i, 0);
    }
    CHECK(g_exec.post_message(port, msg1));
    CHECK(g_exec.post_message(port, msg2));
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg1);
    // The signal bit is not consumed when a message was already queued.
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);
    // The head message is still in the port.
    CHECK_EQ(g_exec.get_message(port), msg1);
    CHECK_EQ(g_exec.get_message(port), msg2);
    g_exec.delete_port(port);
}

struct HookPostState {
    u32 calls = 0;
    u32 port = 0;
    u32 msg = 0;
};

bool hook_posts_on_third_call(void* ctx) {
    HookPostState& s = *static_cast<HookPostState*>(ctx);
    ++s.calls;
    if (s.calls == 3) {
        CHECK(g_exec.post_message(s.port, s.msg));
    }
    return true;
}

void wait_with_idle_hook_returns_when_the_hook_posts_a_message() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }
    HookPostState state{0, port, msg};
    g_exec.set_idle_hook(IdleHook{hook_posts_on_third_call, &state});

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::Halt);
    CHECK_EQ(state.calls, 3u);
    CHECK_EQ(r.cpu().d[0], msg);
    CHECK_EQ(r.get32(task + TC_SIGRECVD) & (1u << sig_bit), 0u);
    CHECK_EQ(g_exec.get_message(port), msg);
    g_exec.delete_port(port);
}

bool hook_returns_false(void* ctx) {
    u32& calls = *static_cast<u32*>(ctx);
    ++calls;
    return false;
}

void wait_with_a_hook_that_returns_false_ends_the_run() {
    Rig r;
    make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_returns_false, &calls});
    r.cpu().d[0] = 1u << r.get8(port + mp_SigBit);
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 1u);
    CHECK(logged("exec: Wait with no signals pending"));
    r.cpu().exit = ExitReason::None;
    g_exec.delete_port(port);
}

void wait_without_a_hook_is_unchanged() {
    Rig r;
    const u32 task = make_test_task(r);
    r.put32(task + TC_SIGRECVD, 0x0030);
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x0010u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x0020u);
    CHECK(g_lines.empty());

    r.cpu().d[0] = 0x0001;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK(logged("exec: Wait with no signals pending"));
}

void wait_on_an_unraisable_signal_ends_the_run_even_with_a_hook() {
    Rig r;
    const u32 task = make_test_task(r);
    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_returns_false, &calls});

    // No port exists: bit 16 cannot be raised.
    r.cpu().d[0] = 1u << 16;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 0u);
    CHECK(logged("exec: Wait with no signals pending"));

    // A port someone else AddPort-ed does not count as exec-created.
    g_lines.clear();
    r.cpu().exit = ExitReason::None;
    const u32 foreign = kData + 0x300;
    for (u32 i = 0; i < MP_SIZE; ++i) {
        r.put8(foreign + i, 0);
    }
    r.put8(foreign + LN_TYPE, NT_MSGPORT);
    r.put8(foreign + mp_Flags, PA_SIGNAL);
    r.put8(foreign + mp_SigBit, 20);
    r.put32(foreign + mp_SigTask, task);
    r.put32(foreign + LN_NAME, r.str(kNames, "foreign.port"));
    r.new_list(foreign + mp_MsgList);
    r.cpu().a[1] = foreign;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::Halt);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 0u);
    CHECK(logged("exec: Wait with no signals pending"));

    // Deleting an exec-created port removes its bit from the raisable mask.
    g_lines.clear();
    r.cpu().exit = ExitReason::None;
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    g_exec.delete_port(port);
    r.cpu().d[0] = 1u << sig_bit;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 0u);
    CHECK(logged("exec: Wait with no signals pending"));
}

void wait_zero_mask_ends_the_run() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.put32(task + TC_SIGRECVD, SIGBREAKF_CTRL_C);
    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_returns_false, &calls});

    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 0u);
    CHECK(logged("exec: Wait with no signals pending"));
    r.cpu().exit = ExitReason::None;
    g_exec.delete_port(port);
}

void wait_on_a_raisable_port_bit_with_a_hook_wakes_when_a_message_arrives() {
    Rig r;
    const u32 task = make_test_task(r);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }
    HookPostState state{0, port, msg};
    g_exec.set_idle_hook(IdleHook{hook_posts_on_third_call, &state});

    r.cpu().d[0] = 1u << sig_bit;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(state.calls, 3u);
    CHECK_EQ(r.cpu().d[0], 1u << sig_bit);
    CHECK_EQ(r.get32(task + TC_SIGRECVD) & (1u << sig_bit), 0u);
    CHECK_EQ(g_exec.get_message(port), msg);
    g_exec.delete_port(port);
}

bool hook_raises_ctrl_c(void* ctx) {
    u32& calls = *static_cast<u32*>(ctx);
    ++calls;
    g_exec.signal_current_task(SIGBREAKF_CTRL_C);
    return true;
}

void wait_for_unwanted_ctrl_c_ends_the_run_with_break() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_raises_ctrl_c, &calls});

    r.cpu().d[0] = 1u << sig_bit;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Break);
    CHECK_EQ(calls, 1u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD) & SIGBREAKF_CTRL_C, 0u);
    CHECK(logged("exec: Wait interrupted by Ctrl+C"));
    r.cpu().exit = ExitReason::None;
    g_exec.delete_port(port);
}

void wait_for_wanted_ctrl_c_returns_it() {
    Rig r;
    const u32 task = make_test_task(r);
    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_raises_ctrl_c, &calls});

    r.cpu().d[0] = SIGBREAKF_CTRL_C;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(calls, 1u);
    CHECK_EQ(r.cpu().d[0], SIGBREAKF_CTRL_C);
    CHECK_EQ(r.get32(task + TC_SIGRECVD) & SIGBREAKF_CTRL_C, 0u);
    CHECK(g_lines.empty());
}

void waitport_never_returns_null_on_a_stale_signal() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 sig_bit = r.get8(port + mp_SigBit);
    const u32 msg1 = kData + 0x200;
    const u32 msg2 = kData + 0x240;
    const u32 msg3 = kData + 0x280;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg1 + i, 0);
        r.put8(msg2 + i, 0);
        r.put8(msg3 + i, 0);
    }
    CHECK(g_exec.post_message(port, msg1));
    CHECK(g_exec.post_message(port, msg2));

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg1);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg1);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg2);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);

    HookPostState state{0, port, msg3};
    g_exec.set_idle_hook(IdleHook{hook_posts_on_third_call, &state});
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], msg3);
    CHECK_EQ(state.calls, 3u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD) & (1u << sig_bit), 0u);
    CHECK_EQ(g_exec.get_message(port), msg3);
    g_exec.delete_port(port);
}

void reset_task_signals_restores_the_initial_state() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.cpu().d[0] = 25;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 25u);
    g_exec.signal_current_task(0x00F0 | SIGBREAKF_CTRL_C);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0000FFFFu | (1u << 16) | (1u << 25));
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x00F0u | SIGBREAKF_CTRL_C);

    g_exec.reset_task_signals();
    CHECK_EQ(r.get32(task + TC_SIGALLOC), 0x0000FFFFu);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);

    u32 calls = 0;
    g_exec.set_idle_hook(IdleHook{hook_returns_false, &calls});
    r.cpu().d[0] = 1u << 16;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Unimplemented);
    CHECK_EQ(calls, 0u);
    CHECK(logged("exec: Wait with no signals pending"));

    r.cpu().exit = ExitReason::None;
    r.cpu().d[0] = 0xFFFFFFFF;
    CHECK_EQ(r.exec(exec_lvo::AllocSignal), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 16u);
    g_exec.raw_free(port, MP_SIZE);
}

void exit_reason_break_has_a_name() {
    static_assert(exit_reason_name(ExitReason::Break)[0] == 'B');
    CHECK(std::string(exit_reason_name(ExitReason::Break)) == "Break");
}

void reply_msg_to_a_reply_port_queues_it_as_replymsg() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 reply_port = g_exec.create_port();
    CHECK(reply_port != 0);
    const u32 sig_bit = r.get8(reply_port + mp_SigBit);
    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }
    r.put8(msg + LN_TYPE, NT_MESSAGE);
    r.put32(msg + mn_ReplyPort, reply_port);

    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
    CHECK_EQ(r.get8(msg + LN_TYPE), NT_REPLYMSG);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 1u << sig_bit);
    CHECK_EQ(g_exec.get_message(reply_port), msg);
    g_exec.delete_port(reply_port);
}

void reply_msg_without_a_reply_port_marks_the_message_free() {
    Rig r;
    make_test_task(r);
    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }
    r.put8(msg + LN_TYPE, NT_MESSAGE);
    r.put32(msg + mn_ReplyPort, 0);

    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
    CHECK_EQ(r.get8(msg + LN_TYPE), NT_FREEMSG);
}

struct ReplyCapture {
    u32 calls = 0;
    u32 last_msg = 0;
};

void capture_reply(void* ctx, u32 message) {
    ReplyCapture& c = *static_cast<ReplyCapture*>(ctx);
    ++c.calls;
    c.last_msg = message;
}

void reply_msg_runs_the_registered_handler_instead_of_queueing() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 reply_port = g_exec.create_port();
    CHECK(reply_port != 0);
    ReplyCapture cap{};
    g_exec.set_reply_handler(reply_port, capture_reply, &cap);

    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }
    r.put8(msg + LN_TYPE, NT_MESSAGE);
    r.put32(msg + mn_ReplyPort, reply_port);

    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
    CHECK_EQ(cap.calls, 1u);
    CHECK_EQ(cap.last_msg, msg);
    CHECK_EQ(g_exec.get_message(reply_port), 0u);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);
    g_exec.delete_port(reply_port);
}

void add_find_remove_port_by_name() {
    Rig r;
    make_test_task(r);
    const u32 port1 = g_exec.create_port();
    const u32 port2 = g_exec.create_port();
    CHECK(port1 != 0 && port2 != 0);
    r.put32(port1 + LN_NAME, r.str(kNames, "port.one"));
    r.put32(port2 + LN_NAME, r.str(kNames + 0x20, "port.two"));

    r.cpu().a[1] = port1;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::Halt);
    r.cpu().a[1] = port2;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::Halt);

    r.cpu().a[1] = r.str(kNames + 0x40, "port.one");
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], port1);

    r.cpu().a[1] = r.str(kNames + 0x40, "port.two");
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], port2);

    r.cpu().a[1] = r.str(kNames + 0x40, "port.three");
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = port1;
    CHECK_EQ(r.exec(exec_lvo::RemPort), ExitReason::Halt);
    r.cpu().a[1] = r.str(kNames + 0x40, "port.one");
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = port2;
    CHECK_EQ(r.exec(exec_lvo::RemPort), ExitReason::Halt);
    g_exec.delete_port(port1);
    g_exec.delete_port(port2);
}

// The caller of AddPort sets the name and priority only: AddPort makes the
// message list, whatever the memory held before.
void add_port_prepares_the_message_list() {
    Rig r;
    make_test_task(r);
    const u32 port = kData + 0x300;
    const u32 msg = kData + 0x340;
    for (const u8 fill : {u8{0}, u8{0xA5}}) {
        for (u32 i = 0; i < LH_SIZE; ++i) {
            r.put8(port + mp_MsgList + i, fill);
        }
        r.put32(port + LN_NAME, r.str(kNames, "bare.port"));
        r.put8(port + LN_PRI, 0);
        r.put8(port + mp_Flags, PA_IGNORE);
        for (u32 i = 0; i < 20; ++i) {
            r.put8(msg + i, 0);
        }
        r.put32(msg + mn_ReplyPort, port);
        r.cpu().exit = ExitReason::None;

        r.cpu().a[1] = port;
        CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::Halt);
        r.cpu().a[0] = port;
        CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0u);
        CHECK_EQ(r.get8(port + mp_MsgList + LH_TYPE), u32{NT_MESSAGE});

        r.cpu().a[1] = msg;
        CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
        r.cpu().a[0] = port;
        CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], msg);

        r.cpu().exit = ExitReason::None;
        r.cpu().a[1] = port;
        CHECK_EQ(r.exec(exec_lvo::RemPort), ExitReason::Halt);
    }
}

void signal_sets_the_bit_for_the_current_task_only() {
    Rig r;
    const u32 task = make_test_task(r);

    // Null and foreign task pointers are ignored.
    r.cpu().a[1] = 0;
    r.cpu().d[0] = 0x0100;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);

    r.cpu().a[1] = task + 0x100;
    r.cpu().d[0] = 0x0100;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0u);

    r.cpu().a[1] = task;
    r.cpu().d[0] = 0x0100;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x0100u);

    r.cpu().a[1] = task;
    r.cpu().d[0] = 0x0040;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x0140u);

    g_exec.signal_current_task(0x0008);
    CHECK_EQ(r.get32(task + TC_SIGRECVD), 0x0148u);
}

void null_and_unreadable_port_pointers_fault_cleanly() {
    Rig r;
    make_test_task(r);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    const u32 msg = kData + 0x200;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg + i, 0);
    }

    CHECK(!g_exec.post_message(0, msg));
    CHECK(!g_exec.post_message(port, 0));
    CHECK_EQ(g_exec.get_message(0), 0u);

    r.cpu().a[0] = 0;
    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = port;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = kTestGuestBytes;
    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::WaitPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::RemPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::RemPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[1] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::DeleteMsgPort), ExitReason::BusError);

    r.cpu().exit = ExitReason::None;
    g_exec.delete_port(port);
}

// --- multi-tasking and semaphores ---------------------------------------

struct FakeHostState {
    struct Switch {
        u32 from;
        u32 to;
    };
    bool create_ok = true;
    bool reserve_ok = true;
    bool slice_over = false;
    bool idle_ok = false;
    u32 poll_calls = 0;
    u64 now_us = 0;
    void (*on_poll)(void* ctx) = nullptr;
    void* on_poll_ctx = nullptr;
    bool (*on_idle)(void* ctx) = nullptr;
    void* on_idle_ctx = nullptr;
    void (*on_switch)(void* ctx) = nullptr;
    void* on_switch_ctx = nullptr;
    std::vector<u32> created;
    std::vector<u32> destroyed;
    std::vector<Switch> switches;
};

bool fake_create(void* ctx, u32 id) {
    FakeHostState& s = *static_cast<FakeHostState*>(ctx);
    if (!s.create_ok) {
        return false;
    }
    s.created.push_back(id);
    return true;
}

void fake_switch(void* ctx, u32 from, u32 to) {
    FakeHostState& s = *static_cast<FakeHostState*>(ctx);
    s.switches.push_back({from, to});
    if (s.on_switch != nullptr) {
        s.on_switch(s.on_switch_ctx);
    }
}

void fake_destroy(void* ctx, u32 id) {
    static_cast<FakeHostState*>(ctx)->destroyed.push_back(id);
}

bool fake_slice_over(void* ctx) {
    return static_cast<FakeHostState*>(ctx)->slice_over;
}

void fake_poll(void* ctx) {
    FakeHostState& s = *static_cast<FakeHostState*>(ctx);
    ++s.poll_calls;
    if (s.on_poll != nullptr) {
        s.on_poll(s.on_poll_ctx);
    }
}

bool fake_idle(void* ctx) {
    FakeHostState& s = *static_cast<FakeHostState*>(ctx);
    if (s.on_idle != nullptr) {
        return s.on_idle(s.on_idle_ctx);
    }
    return s.idle_ok;
}

u64 fake_now_us(void* ctx) {
    return static_cast<FakeHostState*>(ctx)->now_us;
}

bool fake_reserve(void* ctx, u32) {
    return static_cast<FakeHostState*>(ctx)->reserve_ok;
}

TaskHost make_fake_host(FakeHostState& state) {
    TaskHost host{fake_create, fake_switch, fake_destroy, fake_slice_over,
                  fake_poll,   fake_idle,   fake_now_us,  &state};
    host.reserve = fake_reserve;
    return host;
}

u32 setup_child_task(Rig& r, u32 task_addr, u32 stack_top, i8 pri, const char* name,
                     u32 name_addr) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(task_addr + i, 0);
    }
    r.put8(task_addr + LN_TYPE, NT_TASK);
    r.put8(task_addr + LN_PRI, static_cast<u8>(pri));
    r.put32(task_addr + LN_NAME, name != nullptr ? r.str(name_addr, name) : 0);
    r.put32(task_addr + TC_SPLOWER, stack_top - 4096);
    r.put32(task_addr + TC_SPUPPER, stack_top);
    r.put32(task_addr + TC_SPREG, stack_top);
    return task_addr;
}

struct HostLibraryState {
    u32 base = 0;
    u32 too_new = 0;
    u32 missing = 0;
};

void host_library_body(void* arg) {
    HostLibraryState& s = *static_cast<HostLibraryState*>(arg);
    s.base = g_exec.open_library("host.library", kHombreLibVersion);
    s.too_new = g_exec.open_library("host.library", kHombreLibVersion + 1);
    s.missing = g_exec.open_library("nothere.library", 0);
    g_exec.close_library(s.base);
}

void host_open_and_close_library() {
    Rig r;
    const u32 lib = g_exec.make_native_library("host.library", kHombreLibVersion, nullptr, 0);
    CHECK(lib != 0);
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    HostLibraryState state;
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "native", kNames);
    CHECK_EQ(g_exec.spawn_native(child, host_library_body, &state, 0, false), child);
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    g_exec.task_main(1);
    CHECK_EQ(state.base, lib);
    CHECK_EQ(state.too_new, 0u);
    CHECK_EQ(state.missing, 0u);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 0u);
}

// A port deleted by another task gives the signal back to the task it
// signals, as when IPrefs closes the windows the Workbench opened.
void delete_port_frees_the_signal_of_the_task_it_signals() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 main_task = make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.put32(child + TC_SIGALLOC, 0x0000FFFF);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    g_exec.set_this_task(child);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    CHECK_EQ(r.get32(child + TC_SIGALLOC), 0x0001FFFFu);

    g_exec.set_this_task(main_task);
    r.put32(main_task + TC_SIGALLOC, 0x0001FFFF);
    g_exec.delete_port(port);
    CHECK_EQ(r.get32(child + TC_SIGALLOC), 0x0000FFFFu);
    CHECK_EQ(r.get32(main_task + TC_SIGALLOC), 0x0001FFFFu);
}

void add_task_populates_lists_stack_and_d0() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    // Equal priority child: queued on TaskReady, no immediate switch.
    const u32 child1 = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child1", kNames);
    r.cpu().a[1] = child1;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;  // default finalPC stub
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], child1);
    CHECK_EQ(r.get8(child1 + TC_STATE), TS_READY);
    CHECK_EQ(r.get32(child1 + TC_SPREG), kData + 0x2000 - 4);
    CHECK(r.get32(kData + 0x2000 - 4) != 0u);  // default finalPC stub pushed
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{child1});
    CHECK_EQ(host.created.size(), 1u);
    CHECK(host.switches.empty());

    // Custom finalPC is pushed directly.
    const u32 child2 =
        setup_child_task(r, kData + 0x200, kData + 0x3000, -1, "child2", kNames + 0x20);
    r.cpu().a[1] = child2;
    r.cpu().a[2] = 0x2100;
    r.cpu().a[3] = 0x2200;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], child2);
    CHECK_EQ(r.get32(kData + 0x3000 - 4), 0x2200u);
    CHECK((r.walk(r.base() + TaskReady) == std::vector<u32>{child1, child2}));

    // Create failure returns d0 = 0 and leaves TaskReady unchanged.
    host.create_ok = false;
    const u32 child3 = setup_child_task(r, kData + 0x300, kData + 0x4000, 0, nullptr, 0);
    r.cpu().a[1] = child3;
    r.cpu().a[2] = 0x2300;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK((r.walk(r.base() + TaskReady) == std::vector<u32>{child1, child2}));

    // A host with no room for another returns d0 = 0.
    host.create_ok = true;
    host.reserve_ok = false;
    r.cpu().a[1] = child3;
    r.cpu().a[2] = 0x2400;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK((r.walk(r.base() + TaskReady) == std::vector<u32>{child1, child2}));
}

void signal_wakes_waiting_task_and_switches_only_for_higher_priority() {
    {
        Rig r;
        FakeHostState host{};
        g_exec.set_task_host(make_fake_host(host));
        const u32 boot = make_test_task(r, kData);

        const u32 child1 = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "c1", kNames);
        r.cpu().a[1] = child1;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

        // Unknown task: nothing is written and the signal is logged.
        const u32 unknown = kData + 0x400;
        r.put32(unknown + TC_SIGRECVD, 0);
        g_lines.clear();
        r.cpu().a[1] = unknown;
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK_EQ(r.get32(unknown + TC_SIGRECVD), 0u);
        CHECK(logged_containing("exec: Signal to unknown task "));
        CHECK(host.switches.empty());

        // Boot calls Wait(0x0020): marks boot Waiting on TaskWait and switches to child1 (id 1).
        r.cpu().d[0] = 0x0020;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);
        CHECK_EQ(r.get32(boot + TC_SIGWAIT), 0x0020u);
        CHECK(r.walk(r.base() + TaskWait) == std::vector<u32>{boot});
        CHECK_EQ(host.switches.size(), 1u);
        CHECK_EQ(host.switches[0].from, 0u);
        CHECK_EQ(host.switches[0].to, 1u);

        // Signal(boot, 0x0020) wakes boot (pri 0 == 0): moves to TaskReady, no immediate switch!
        r.cpu().a[1] = boot;
        r.cpu().d[0] = 0x0020;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_READY);
        CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x0020u);
        CHECK(r.walk(r.base() + TaskWait).empty());
        CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{boot});
        CHECK_EQ(host.switches.size(), 1u);
    }

    // Signal waking a higher-priority Waiting task requests an immediate switch.
    {
        Rig r2;
        FakeHostState host2{};
        g_exec.set_task_host(make_fake_host(host2));
        make_test_task(r2, kData);
        const u32 hi = setup_child_task(r2, kData + 0x100, kData + 0x2000, 5, "hi", kNames);
        r2.cpu().a[1] = hi;
        r2.cpu().a[2] = 0x2000;
        r2.cpu().a[3] = 0;
        CHECK_EQ(r2.exec(exec_lvo::AddTask), ExitReason::Halt);
        CHECK_EQ(host2.switches.size(), 1u);
        CHECK_EQ(host2.switches[0].from, 0u);
        CHECK_EQ(host2.switches[0].to, 1u);

        // Now hi (pri 5) is Running, boot (pri 0) is Ready. hi waits -> switches (1 -> 0).
        r2.cpu().d[0] = 0x0040;
        CHECK_EQ(r2.exec(exec_lvo::Wait), ExitReason::Halt);
        CHECK_EQ(host2.switches.size(), 2u);
        CHECK_EQ(host2.switches[1].from, 1u);
        CHECK_EQ(host2.switches[1].to, 0u);
        CHECK_EQ(r2.get8(hi + TC_STATE), TS_WAIT);

        // boot signals hi (pri 5 > 0): wakes hi AND switches (0 -> 1) at safe point!
        r2.cpu().a[1] = hi;
        r2.cpu().d[0] = 0x0040;
        CHECK_EQ(r2.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK_EQ(host2.switches.size(), 3u);
        CHECK_EQ(host2.switches[2].from, 0u);
        CHECK_EQ(host2.switches[2].to, 1u);
        CHECK_EQ(r2.get8(hi + TC_STATE), TS_RUN);
    }
}

struct EndedTasks {
    std::vector<u32> tasks;
    static void hook(void* ctx, u32 task, bool) {
        static_cast<EndedTasks*>(ctx)->tasks.push_back(task);
    }
    static void other_hook(void* ctx, u32 task, bool) {
        static_cast<EndedTasks*>(ctx)->tasks.push_back(task + 1);
    }
};

// Every context's task end hook hears of a removed task; a context's later
// hook replaces its earlier one and a null hook removes it.
void task_end_hooks_of_several_contexts() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    EndedTasks first;
    EndedTasks second;
    g_exec.set_task_end_hook(EndedTasks::hook, &first);
    g_exec.set_task_end_hook(EndedTasks::hook, &second);
    g_exec.set_task_end_hook(EndedTasks::other_hook, &second);
    const auto add_and_remove = [&](u32 task, u32 stack, const char* name, u32 names) {
        setup_child_task(r, task, stack, 0, name, names);
        r.cpu().a[1] = task;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
        r.cpu().a[1] = task;
        CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    };
    add_and_remove(kData + 0x100, kData + 0x2000, "one", kNames);
    CHECK(first.tasks == std::vector<u32>{kData + 0x100});
    CHECK(second.tasks == std::vector<u32>{kData + 0x101});
    g_exec.set_task_end_hook(nullptr, &first);
    add_and_remove(kData + 0x200, kData + 0x3000, "two", kNames + 0x20);
    CHECK_EQ(first.tasks.size(), 1u);
    CHECK_EQ(second.tasks.size(), 2u);
}

void rem_task_ready_waiting_and_boot_refused() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 rdy = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "rdy", kNames);
    r.cpu().a[1] = rdy;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{rdy});

    // Remove Ready task.
    r.cpu().a[1] = rdy;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(r.get8(rdy + TC_STATE), TS_REMOVED);
    CHECK(r.walk(r.base() + TaskReady).empty());
    CHECK_EQ(host.destroyed.size(), 1u);
    CHECK_EQ(host.destroyed[0], 1u);

    // Add high-pri task, let it Wait so it's in TaskWait, then RemTask it.
    const u32 wtg = setup_child_task(r, kData + 0x200, kData + 0x3000, 3, "wtg", kNames + 0x20);
    r.cpu().a[1] = wtg;
    r.cpu().a[2] = 0x3000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    r.cpu().d[0] = 0x0080;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK(r.walk(r.base() + TaskWait) == std::vector<u32>{wtg});

    r.cpu().a[1] = wtg;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(r.get8(wtg + TC_STATE), TS_REMOVED);
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK_EQ(host.destroyed.size(), 2u);

    // Removing the boot task is refused with a log line.
    g_lines.clear();
    r.cpu().a[1] = boot;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged("exec: refusing to RemTask the boot task"));
    CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
}

void rem_task_frees_the_mem_lists_it_was_given() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 before = g_exec.free_bytes();

    const u32 list = kData + 0x500;
    r.put16(list + ML_NUMENTRIES, 1);
    r.put32(list + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_LENGTH, 64);
    r.cpu().a[0] = list;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    const u32 memlist = r.cpu().d[0];
    CHECK(memlist != 0);

    const u32 task = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.put32(task + kTaskMemEntry + LH_HEAD, memlist);
    r.put32(task + kTaskMemEntry + LH_TAIL, 0);
    r.put32(task + kTaskMemEntry + LH_TAILPRED, memlist);
    r.put32(memlist + LN_SUCC, task + kTaskMemEntry + LH_TAIL);
    r.put32(memlist + LN_PRED, task + kTaskMemEntry);
    r.cpu().a[1] = task;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    r.cpu().a[1] = task;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(), before);
}

// A tc_MemEntry that loops back on itself is taken once, with a log line,
// and one claiming more entries than a task could have is not taken.
void rem_task_stops_at_a_looping_or_overlong_mem_entry() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 before = g_exec.free_bytes();

    const u32 list = kData + 0x500;
    r.put16(list + ML_NUMENTRIES, 1);
    r.put32(list + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_LENGTH, 64);
    r.cpu().a[0] = list;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    const u32 memlist = r.cpu().d[0];
    CHECK(memlist != 0);
    const u32 task = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "loop", kNames);
    r.put32(task + kTaskMemEntry + LH_HEAD, memlist);
    r.put32(task + kTaskMemEntry + LH_TAIL, 0);
    r.put32(task + kTaskMemEntry + LH_TAILPRED, memlist);
    r.put32(memlist + LN_SUCC, memlist);
    r.put32(memlist + LN_PRED, task + kTaskMemEntry);
    r.cpu().a[1] = task;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    g_lines.clear();
    r.cpu().a[1] = task;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged_containing(" loops"));
    CHECK_EQ(g_exec.free_bytes(), before);

    // 65535 entries in one list: more than a task is allowed.
    const u32 big = kData + 0x600;
    r.put32(big + LN_SUCC, task + kTaskMemEntry + LH_TAIL);
    r.put32(big + LN_PRED, task + kTaskMemEntry);
    r.put16(big + ML_NUMENTRIES, 0xFFFF);
    const u32 second = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "long", kNames);
    r.put32(second + kTaskMemEntry + LH_HEAD, big);
    r.put32(second + kTaskMemEntry + LH_TAIL, 0);
    r.put32(second + kTaskMemEntry + LH_TAILPRED, big);
    r.cpu().a[1] = second;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    g_lines.clear();
    r.cpu().a[1] = second;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged_containing(" too long"));
    CHECK_EQ(g_exec.free_bytes(), before);
}

void set_task_pri_and_find_task_across_lists() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    r.put32(kData + LN_NAME, r.str(kNames, "boot"));

    const u32 c1 = setup_child_task(r, kData + 0x100, kData + 0x2000, -1, "ready.task", kNames + 0x20);
    const u32 c2 = setup_child_task(r, kData + 0x200, kData + 0x3000, 2, "wait.task", kNames + 0x40);

    r.cpu().a[1] = c1;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Add c2 (pri 2 -> switches to c2), then c2 waits -> back to boot (pri 0 > -1).
    r.cpu().a[1] = c2;
    r.cpu().a[2] = 0x3000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    r.cpu().d[0] = 0x0100;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{c1});
    CHECK(r.walk(r.base() + TaskWait) == std::vector<u32>{c2});

    // FindTask finds running, TaskReady, and TaskWait by name.
    r.cpu().a[1] = r.str(kNames + 0x60, "boot");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kData);

    r.cpu().a[1] = r.str(kNames + 0x60, "ready.task");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], c1);

    r.cpu().a[1] = r.str(kNames + 0x60, "wait.task");
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], c2);

    // SetTaskPri on c1 to 4 returns old -1, updates LN_PRI, and switches (0 -> 1).
    host.switches.clear();
    r.cpu().a[1] = c1;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::SetTaskPri), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);
    CHECK_EQ(r.get8(c1 + LN_PRI), 4u);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 0u);
    CHECK_EQ(host.switches[0].to, 1u);
}

void forbid_holds_off_switch_until_permit() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    const u32 hi = setup_child_task(r, kData + 0x100, kData + 0x2000, 5, "hi", kNames);
    r.cpu().a[1] = hi;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK(host.switches.empty());  // held off by Forbid

    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 0u);
    CHECK_EQ(host.switches[0].to, 1u);
}

void semaphores_exclusive_shared_nesting_and_attempt() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 other = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "other", kNames);
    r.cpu().a[1] = other;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    const u32 sem = kData + 0x300;
    for (u32 i = 0; i < SS_SIZE; ++i) {
        r.put8(sem + i, 0);
    }
    r.put32(sem + LN_NAME, r.str(kNames + 0x20, "test.sem"));

    // AddSemaphore initializes and enqueues on SemaphoreList.
    r.cpu().a[1] = sem;
    CHECK_EQ(r.exec(exec_lvo::AddSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get8(sem + LN_TYPE), NT_SIGNALSEM);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    r.cpu().a[1] = r.str(kNames + 0x40, "test.sem");
    CHECK_EQ(r.exec(exec_lvo::FindSemaphore), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], sem);

    // Exclusive obtain + nested obtain + AttemptSemaphore by owner.
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), boot);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 2u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 1u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphore), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 3u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 2u);

    // Switch to `other` (via Wait on boot) -> AttemptSemaphore fails when owned by boot.
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    // Scheduler current is now `other`; Wait switched ThisTask to `other`
    // while keeping boot's CPU registers in tasks_[0].
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphore), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // Wake boot first so `other` blocking on ObtainSemaphore switches back
    // to boot rather than triggering the all-tasks-waiting abort.
    r.cpu().a[1] = boot;
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);

    host.switches.clear();
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get8(other + TC_STATE), TS_WAIT);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 3u);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 1u);
    CHECK_EQ(host.switches[0].to, 0u);

    // Boot releases all 3 nests -> hands off ownership to `other` and wakes it!
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), boot);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), other);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
    CHECK_EQ(r.get8(other + TC_STATE), TS_READY);

    // Release on behalf of `other` (Wait on boot switches to `other`, then Release).
    r.cpu().d[0] = 0x0020;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    // Shared ownership: multiple AttemptSemaphoreShared succeed, AttemptSemaphore fails.
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 2u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphore), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    r.cpu().a[1] = sem;
    CHECK_EQ(r.exec(exec_lvo::RemSemaphore), ExitReason::Halt);
    r.cpu().a[1] = r.str(kNames + 0x40, "test.sem");
    CHECK_EQ(r.exec(exec_lvo::FindSemaphore), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
}

// A reply port that signals nobody and a semaphore message for it.
void make_bid(Rig& r, u32 message, u32 port, bool shared) {
    r.put8(port + mp_Flags, PA_IGNORE);
    r.put32(port + mp_MsgList, port + mp_MsgList + 4);
    r.put32(port + mp_MsgList + 4, 0);
    r.put32(port + mp_MsgList + 8, port + mp_MsgList);
    r.put32(message + LN_NAME, shared ? SM_SHARED : 0);
    r.put32(message + mn_ReplyPort, port);
    r.put32(message + ssm_Semaphore, 0xDEADBEEF);
}

bool answered(Rig& r, u32 message, u32 port) {
    return r.get32(port + mp_MsgList) == message && r.get8(message + LN_TYPE) == NT_REPLYMSG;
}

void semaphore_call(Rig& r, u32 lvo, u32 sem, u32 message) {
    r.cpu().a[0] = sem;
    r.cpu().a[1] = message;
    CHECK_EQ(r.exec(lvo), ExitReason::Halt);
}

void procure_answers_by_message_and_vacate_takes_it_back() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 sem = kData + 0x300;
    const u32 message = kData + 0x400;
    const u32 port = kData + 0x480;
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);

    // A free semaphore is the bidder's at once.
    make_bid(r, message, port, false);
    semaphore_call(r, exec_lvo::Procure, sem, message);
    CHECK(answered(r, message, port));
    CHECK_EQ(r.get32(message + ssm_Semaphore), sem);
    CHECK_EQ(r.get32(sem + SS_OWNER), boot);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);
    semaphore_call(r, exec_lvo::ReleaseSemaphore, sem, 0);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    // Held for shared use, an exclusive bid waits and the caller goes on.
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphoreShared), ExitReason::Halt);
    make_bid(r, message, port, false);
    semaphore_call(r, exec_lvo::Procure, sem, message);
    CHECK(!answered(r, message, port));
    CHECK_EQ(r.get32(message + ssm_Semaphore), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 1u);
    semaphore_call(r, exec_lvo::ReleaseSemaphore, sem, 0);
    CHECK(answered(r, message, port));
    CHECK_EQ(r.get32(message + ssm_Semaphore), sem);
    CHECK_EQ(r.get32(sem + SS_OWNER), boot);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

    // Vacate gives up a bid that got the semaphore.
    semaphore_call(r, exec_lvo::Vacate, sem, message);
    CHECK_EQ(r.get32(message + ssm_Semaphore), 0u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
    // A second time there is nothing to give up.
    semaphore_call(r, exec_lvo::Vacate, sem, message);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    // A bid taken back while it waits is answered without the semaphore,
    // and a later release passes it by.
    semaphore_call(r, exec_lvo::ObtainSemaphoreShared, sem, 0);
    make_bid(r, message, port, false);
    semaphore_call(r, exec_lvo::Procure, sem, message);
    semaphore_call(r, exec_lvo::Vacate, sem, message);
    CHECK(answered(r, message, port));
    CHECK_EQ(r.get32(message + ssm_Semaphore), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
    semaphore_call(r, exec_lvo::ReleaseSemaphore, sem, 0);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);

    // A shared bid joins shared holders at once.
    semaphore_call(r, exec_lvo::ObtainSemaphoreShared, sem, 0);
    make_bid(r, message, port, true);
    semaphore_call(r, exec_lvo::Procure, sem, message);
    CHECK(answered(r, message, port));
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 2u);
    semaphore_call(r, exec_lvo::Vacate, sem, message);
    semaphore_call(r, exec_lvo::ReleaseSemaphore, sem, 0);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
}

// A task that goes takes its bids with it: its reply port goes too, so a
// later release must neither answer there nor count it as a holder.
void a_removed_task_leaves_no_bid_behind() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 other = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "other", kNames);
    r.cpu().a[1] = other;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    const u32 sem = kData + 0x300;
    const u32 message = kData + 0x400;
    const u32 port = kData + 0x480;
    semaphore_call(r, exec_lvo::InitSemaphore, sem, 0);
    semaphore_call(r, exec_lvo::ObtainSemaphore, sem, 0);

    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    make_bid(r, message, port, false);
    semaphore_call(r, exec_lvo::Procure, sem, message);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 1u);
    r.cpu().a[1] = boot;
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    r.cpu().d[0] = 0x0020;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);

    r.cpu().a[1] = other;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
    semaphore_call(r, exec_lvo::ReleaseSemaphore, sem, 0);
    CHECK(!answered(r, message, port));
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
}

struct WakeBootOnSecondIdle {
    u32 calls = 0;
    u32 boot = 0;
};

bool wake_boot_on_second_idle(void* ctx) {
    WakeBootOnSecondIdle& st = *static_cast<WakeBootOnSecondIdle*>(ctx);
    ++st.calls;
    if (st.calls == 2) {
        g_exec.signal_current_task(0x0010);
    }
    return true;
}

bool send_ctrl_c_on_idle(void* ctx) {
    u32& calls = *static_cast<u32*>(ctx);
    ++calls;
    g_exec.signal_current_task(SIGBREAKF_CTRL_C);
    return true;
}

void task_main_clears_exit_logs_name_and_switches_away() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    // Child at kCode executes ILLEGAL (0x4AFC) while boot waits on 0x0010.
    r.code(kCode, {0x4AFC});
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child.bad", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = kCode;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 1);

    WakeBootOnSecondIdle idle_state{0, kData};
    host.on_idle = wake_boot_on_second_idle;
    host.on_idle_ctx = &idle_state;
    host.switches.clear();
    g_lines.clear();

    g_exec.task_main(1);

    CHECK(logged("exec: task child.bad ended with Illegal"));
    // The crashed child sent Ctrl+C to the boot task that started it, so
    // the boot task runs again without waiting for the idle hook.
    CHECK_EQ(idle_state.calls, 0u);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Removed);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 1u);
    CHECK_EQ(host.switches[0].to, 0u);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
}

struct NativeBodyState {
    u32 calls = 0;
    u32 task = 0;
};

void run_native_body(void* arg) {
    NativeBodyState& s = *static_cast<NativeBodyState*>(arg);
    ++s.calls;
    s.task = g_exec.this_task();
}

void spawn_native_runs_the_body_and_ends_the_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    NativeBodyState state;
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "native", kNames);
    CHECK_EQ(g_exec.spawn_native(child, run_native_body, &state, 0, false), child);
    CHECK_EQ(host.created.size(), 1u);
    CHECK_EQ(r.get8(child + TC_STATE), TS_READY);
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{child});

    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 1);

    g_lines.clear();
    g_exec.task_main(1);

    CHECK_EQ(state.calls, 1u);
    CHECK_EQ(state.task, child);
    CHECK(logged("exec: task native ended"));
    CHECK_EQ(r.get8(child + TC_STATE), TS_REMOVED);
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Removed);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
}

// What the idle hook of the wait_for tests does on each call: the clock
// moves on by step_us, and on call signal_on the task gets signal.
struct TimedWait {
    FakeHostState* host;
    u64 step_us;
    u32 calls;
    u32 signal_on;
    u32 task;
    u32 signal;
};

bool timed_wait_idle(void* ctx) {
    TimedWait& w = *static_cast<TimedWait*>(ctx);
    ++w.calls;
    w.host->now_us += w.step_us;
    if (w.calls == w.signal_on) {
        g_exec.signal_task(w.task, w.signal);
    }
    return false;
}

void wait_for_takes_signals_already_set_without_blocking() {
    Rig r;
    FakeHostState host{};
    TimedWait wait{&host, 1000, 0, 0, 0, 0};
    host.on_idle = timed_wait_idle;
    host.on_idle_ctx = &wait;
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    r.put32(boot + TC_SIGRECVD, 0x00030000);
    CHECK_EQ(g_exec.wait_for(0x00010000, 5000), 0x00010000u);
    CHECK_EQ(wait.calls, 0u);
    // Only the signals waited for are taken.
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x00020000u);

    // No time to wait only looks at what is set.
    CHECK_EQ(g_exec.wait_for(0x00040000, 0), 0u);
    CHECK_EQ(wait.calls, 0u);
    CHECK_EQ(g_exec.wait_for(0x00020000, 0), 0x00020000u);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0u);
}

void wait_for_gives_up_when_the_time_has_passed() {
    Rig r;
    FakeHostState host{};
    host.now_us = 100000;
    TimedWait wait{&host, 1000, 0, 0, 0, 0};
    host.on_idle = timed_wait_idle;
    host.on_idle_ctx = &wait;
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    CHECK_EQ(g_exec.wait_for(0x00010000, 5000), 0u);
    CHECK_EQ(wait.calls, 5u);
    CHECK_EQ(host.now_us, 105000u);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
    CHECK(g_exec.scheduler().slot(0).state == TaskState::Running);
    CHECK(!g_exec.has_pending_timers());
    CHECK_EQ(r.cpu().exit, ExitReason::None);
}

void wait_for_wakes_on_a_signal_before_the_time() {
    Rig r;
    FakeHostState host{};
    host.now_us = 100000;
    TimedWait wait{&host, 1000, 0, 2, kData, 0x00050000};
    host.on_idle = timed_wait_idle;
    host.on_idle_ctx = &wait;
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    // The signal arrives on the second idle call, long before the second
    // the wait would take.
    CHECK_EQ(g_exec.wait_for(0x00010000, 1000000), 0x00010000u);
    CHECK_EQ(wait.calls, 2u);
    CHECK_EQ(host.now_us, 102000u);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x00040000u);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
    CHECK(g_exec.scheduler().slot(0).state == TaskState::Running);
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK(r.walk(r.base() + TaskReady).empty());
    CHECK(!g_exec.has_pending_timers());

    // A signal the wait does not ask for leaves it sleeping to the end.
    TimedWait other{&host, 1000, 0, 1, kData, 0x00080000};
    host.on_idle_ctx = &other;
    CHECK_EQ(g_exec.wait_for(0x00010000, 3000), 0u);
    CHECK_EQ(other.calls, 3u);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x000C0000u);

    // A plain sleep afterwards is not cut short by those signals.
    TimedWait plain{&host, 1000, 0, 1, kData, 0x00010000};
    host.on_idle_ctx = &plain;
    g_exec.sleep_us(4000);
    CHECK_EQ(plain.calls, 4u);
}

void signal_task_wakes_a_waiting_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    r.cpu().d[0] = 0x0020;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 1);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);

    g_exec.signal_task(boot, 0x0020);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_READY);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x0020u);
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{boot});
    CHECK_EQ(g_exec.scheduler().current(), 1);
}

void ctrl_c_wakes_boot_task_regardless_of_sigwait() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Boot waits for bit 0x0001 only; Ctrl+C must still wake it.
    r.cpu().d[0] = 0x0001;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);

    r.cpu().a[1] = boot;
    r.cpu().d[0] = SIGBREAKF_CTRL_C;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_READY);
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{boot});
}

void add_task_rejects_duplicate_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "dup", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], child);
    CHECK_EQ(g_exec.scheduler().active_count(), 2u);

    g_lines.clear();
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2100;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(g_exec.scheduler().active_count(), 2u);
    CHECK(!g_lines.empty());
}

void semaphores_abort_break_release_guard_and_sigwait() {
    // 5a + 5d: aborted semaphore wait (every task waits) and Break both dequeue
    // the waiter, restore ss_QueueCount, zero tc_SigWait and end the run.
    {
        Rig r;
        FakeHostState host{};
        g_exec.set_task_host(make_fake_host(host));
        const u32 boot = make_test_task(r, kData);
        const u32 holder = setup_child_task(r, kData + 0x100, kData + 0x2000, 1, "holder", kNames);
        const u32 sem = kData + 0x300;
        for (u32 i = 0; i < SS_SIZE; ++i) {
            r.put8(sem + i, 0);
        }
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);

        // Add holder (pri 1 -> runs), holder obtains sem, then waits on 0x0010 -> back to boot.
        r.cpu().a[1] = holder;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

        // Boot has stale tc_SigWait; ObtainSemaphore must clear it and abort cleanly
        // when idle_ok is false.
        r.put32(boot + TC_SIGWAIT, 0x000F);
        host.idle_ok = false;
        g_lines.clear();
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Unimplemented);
        CHECK(logged("exec: every task waits"));
        CHECK_EQ(r.get32(boot + TC_SIGWAIT), 0u);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

        // Reset exit and test Ctrl+C interrupting ObtainSemaphore on boot.
        r.cpu().exit = ExitReason::None;
        g_exec.reset_task_signals();
        u32 idle_calls = 0;
        host.on_idle = send_ctrl_c_on_idle;
        host.on_idle_ctx = &idle_calls;
        g_lines.clear();
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Break);
        CHECK_EQ(idle_calls, 1u);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
        CHECK_EQ(r.get32(boot + TC_SIGRECVD) & SIGBREAKF_CTRL_C, 0u);
        CHECK(r.walk(r.base() + TaskReady).empty());
        CHECK(r.walk(r.base() + TaskWait) == std::vector<u32>{holder});

        // Wake holder so holder releases sem cleanly back to -1 (0xFFFF).
        r.cpu().exit = ExitReason::None;
        r.cpu().a[1] = holder;
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        // Boot waits on 0x0020 so holder (pri 1) runs and releases sem.
        r.cpu().d[0] = 0x0020;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
        CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
        CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
    }

    // 5c + 5d: Signal cannot wake a semaphore waiter, and ReleaseSemaphore never
    // hands a semaphore to a task that is no longer Waiting.
    {
        Rig r;
        FakeHostState host{};
        g_exec.set_task_host(make_fake_host(host));
        const u32 boot = make_test_task(r, kData);
        const u32 holder = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "holder", kNames);
        const u32 sem = kData + 0x300;
        for (u32 i = 0; i < SS_SIZE; ++i) {
            r.put8(sem + i, 0);
        }
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);

        // Add holder (pri 0), boot waits on 0x0010 to switch to holder.
        r.cpu().a[1] = holder;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);

        // Holder obtains sem, wakes boot, waits on 0x0020 -> switches to boot.
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
        r.cpu().a[1] = boot;
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        r.cpu().d[0] = 0x0020;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);

        // Now boot is Running, holder is Waiting on 0x0020. Boot sets stale
        // tc_SigWait = 0x0001 and blocks on sem -> switches to holder (via Signal).
        r.put32(boot + TC_SIGWAIT, 0x0001);
        r.cpu().a[1] = holder;
        r.cpu().d[0] = 0x0020;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
        CHECK_EQ(r.get32(boot + TC_SIGWAIT), 0u);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);

        // Signal(boot, 0x0001) must NOT wake boot while blocked on sem.
        r.cpu().a[1] = boot;
        r.cpu().d[0] = 0x0001;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);

        // Ctrl+C wakes boot to Ready (before boot resumes), then holder releases sem:
        // holder must NOT hand ownership to boot or corrupt TaskReady.
        r.cpu().a[1] = boot;
        r.cpu().d[0] = SIGBREAKF_CTRL_C;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_READY);

        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
        CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
        CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 0u);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
        CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{boot});
    }
}

void shared_semaphore_nests_while_exclusive_waiter_queues() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 writer = setup_child_task(r, kData + 0x100, kData + 0x2000, 1, "writer", kNames);
    const u32 sem = kData + 0x300;
    for (u32 i = 0; i < SS_SIZE; ++i) {
        r.put8(sem + i, 0);
    }
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);

    // Boot acquires shared access.
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);

    // Higher-priority writer runs and blocks on ObtainSemaphore -> switches back to boot.
    r.cpu().a[1] = writer;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get8(writer + TC_STATE), TS_WAIT);
    CHECK_EQ(g_exec.scheduler().current(), 0);

    // Boot must still succeed on AttemptSemaphoreShared and nested ObtainSemaphoreShared.
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::AttemptSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 2u);

    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphoreShared), ExitReason::Halt);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 3u);
    CHECK_EQ(g_exec.scheduler().current(), 0);

    // Releasing all 3 shared nests hands exclusive ownership to writer.
    for (u32 i = 0; i < 3; ++i) {
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    }
    CHECK_EQ(r.get32(sem + SS_OWNER), writer);
    CHECK_EQ(r.get16(sem + SS_NESTCOUNT), 1u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
    CHECK_EQ(r.get8(writer + TC_STATE), TS_RUN);
    CHECK_EQ(g_exec.scheduler().current(), 1);
}

}  // namespace

namespace hombre {
struct ExecTest {
    static void preempt(Exec& e) { e.maybe_preempt(); }
    static void expire_timers(Exec& e) { e.expire_timers(); }
    static u32& load_depth(Exec& e) { return e.load_depth_; }
    // Above 0 as in a patch called from C++ outside any run.
    static u32& switch_hold(Exec& e) { return e.switch_hold_; }
    static u32 task_load_depth(const Exec& e, u32 id) { return e.tasks_[id].load_depth; }
    static u32 task_parent(const Exec& e, u32 id) { return e.tasks_[id].parent; }
    static void set_task_parent(Exec& e, u32 id, u32 parent) { e.tasks_[id].parent = parent; }
    static void set_task_detached(Exec& e, u32 id, bool detached) {
        e.tasks_[id].detached = detached;
    }
    static u32 task_td_nest(const Exec& e, u32 id) { return e.tasks_[id].td_nest; }
    static u32 task_id_nest(const Exec& e, u32 id) { return e.tasks_[id].id_nest; }
    static void set_task_nests(Exec& e, u32 id, u8 td, u8 id_nest) {
        e.tasks_[id].td_nest = td;
        e.tasks_[id].id_nest = id_nest;
    }
    static u32 program_blocks(const Exec& e) { return e.program_blocks_.size(); }
    static u32 task_program(const Exec& e, u32 id) { return e.tasks_[id].program; }
    static void set_task_program(Exec& e, u32 id, u32 program) { e.tasks_[id].program = program; }
    static void set_task_run_depth(Exec& e, u32 id, u32 depth) {
        e.tasks_[id].run_state.run_depth = depth;
    }
    static bool task_stop(const Exec& e, u32 id) { return e.tasks_[id].run_state.stop; }
    static ExitReason task_exit(const Exec& e, u32 id) { return e.tasks_[id].cpu.exit; }
    static void reap(Exec& e) { e.reap_removed(); }
    static bool bank(Exec& e) { return e.bank_stacks(e.m_->cpu); }
    static u32 vertb_stack_top(const Exec& e) { return e.vertb_stack_top_; }
    static void serve_interrupts(Exec& e) { e.serve_interrupts(false); }
    static u64 interrupts_due(Exec& e) { return e.interrupts_due_us(); }
    static u32 max_rom_residents() { return Exec::kMaxRomResidents; }
};
}  // namespace hombre

namespace {

// Task structures and stacks for count tasks, 0x200 bytes for each.
std::vector<u32> make_room_for_tasks(Rig& r, u32 count) {
    constexpr u32 kEach = 0x200;
    r.cpu().d[0] = count * kEach;
    r.cpu().d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 block = r.cpu().d[0];
    CHECK(block != 0);
    std::vector<u32> tasks;
    for (u32 i = 0; i < count; ++i) {
        tasks.push_back(setup_child_task(r, block + i * kEach, block + (i + 1) * kEach, 0,
                                         nullptr, 0));
    }
    return tasks;
}

u32 add_task(Rig& r, u32 task) {
    r.cpu().a[1] = task;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    return r.cpu().d[0];
}

void signal(Rig& r, u32 task, u32 mask) {
    r.cpu().a[1] = task;
    r.cpu().d[0] = mask;
    CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
}

void wait(Rig& r, u32 mask) {
    r.cpu().d[0] = mask;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
}

void on_semaphore(Rig& r, u32 lvo, u32 sem) {
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(lvo), ExitReason::Halt);
}

// Memory is all that bounds the tasks: two hundred of them are made, queue on
// one semaphore and are granted it one after another.
void two_hundred_tasks_queue_on_one_semaphore() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    constexpr u32 kTasks = 200;
    const std::vector<u32> tasks = make_room_for_tasks(r, kTasks);
    const u32 sem = kData + 0x300;
    for (u32 i = 0; i < SS_SIZE; ++i) {
        r.put8(sem + i, 0);
    }
    on_semaphore(r, exec_lvo::InitSemaphore, sem);
    on_semaphore(r, exec_lvo::ObtainSemaphore, sem);
    for (u32 task : tasks) {
        CHECK_EQ(add_task(r, task), task);
    }
    CHECK_EQ(g_exec.scheduler().active_count(), kTasks + 1);
    CHECK(r.walk(r.base() + TaskReady) == tasks);
    CHECK_EQ(g_exec.scheduler().find(tasks[150]), 151);
    TaskInfo info;
    CHECK(g_exec.task_info(kTasks, info));
    CHECK_EQ(info.task_addr, tasks[kTasks - 1]);

    wait(r, 0x10);
    for (u32 i = 0; i < kTasks; ++i) {
        CHECK_EQ(g_exec.scheduler().current(), static_cast<i32>(i + 1));
        // The last one leaves the boot task something to wake for.
        if (i == kTasks - 1) {
            signal(r, boot, 0x10);
        }
        on_semaphore(r, exec_lvo::ObtainSemaphore, sem);
    }
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), kTasks);

    on_semaphore(r, exec_lvo::ReleaseSemaphore, sem);
    wait(r, 0x20);
    for (u32 i = 0; i < kTasks; ++i) {
        CHECK_EQ(g_exec.scheduler().current(), static_cast<i32>(i + 1));
        CHECK_EQ(r.get32(sem + SS_OWNER), tasks[i]);
        if (i == kTasks - 1) {
            signal(r, boot, 0x20);
        }
        on_semaphore(r, exec_lvo::ReleaseSemaphore, sem);
        wait(r, 0x40);
    }
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
}

// Sleeps that end together or apart wake their tasks in the order they are
// due, however many sleep.
void many_sleepers_wake_in_the_order_they_are_due() {
    Rig r;
    FakeHostState host{};
    host.now_us = 1000;
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    constexpr u32 kTasks = 100;
    const std::vector<u32> tasks = make_room_for_tasks(r, kTasks);
    for (u32 task : tasks) {
        CHECK_EQ(add_task(r, task), task);
    }
    wait(r, 0x10);
    std::vector<std::pair<u32, u32>> due;
    for (u32 i = 0; i < kTasks; ++i) {
        CHECK_EQ(g_exec.scheduler().current(), static_cast<i32>(i + 1));
        if (i == kTasks - 1) {
            signal(r, boot, 0x10);
        }
        // Each delay is taken twice, in no order.
        const u32 delay = 10 + i * 37 % 50 * 10;
        due.emplace_back(delay, tasks[i]);
        r.m.cpu.exit = ExitReason::None;
        g_exec.sleep_us(delay);
    }
    CHECK_EQ(g_exec.scheduler().current(), 0);
    std::stable_sort(due.begin(), due.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<u32> woken;
    for (const auto& [delay, task] : due) {
        host.now_us = 1000 + delay;
        ExecTest::expire_timers(g_exec);
        woken.push_back(task);
        const std::vector<u32> ready = r.walk(r.base() + TaskReady);
        CHECK(ready.size() >= woken.size());
        CHECK(std::equal(woken.begin(), woken.end(), ready.begin()));
    }
    CHECK(r.walk(r.base() + TaskReady) == woken);
}

// A task there is no memory for is not made, as on AmigaOS, and the next one
// is, once there is.
void no_memory_for_another_task_fails_add_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    // The tables keep what they have grown to, so the memory runs out where
    // they first have to grow again.
    constexpr u32 kTasks = 600;
    const std::vector<u32> tasks = make_room_for_tasks(r, kTasks);
    u32 made = 0;
    {
        const FailingMemory none(0);
        g_lines.clear();
        while (add_task(r, tasks[made]) != 0) {
            CHECK(++made < kTasks - 8);
        }
        CHECK(made > 20);
        const u32 live = made + 1;
        CHECK(logged("exec: no memory for another task (" + std::to_string(live) + " live)"));
        CHECK(FailingMemory::refused() > 0);
        CHECK_EQ(g_exec.scheduler().active_count(), live);
        CHECK_EQ(g_exec.scheduler().find(tasks[made]), -1);
        CHECK_EQ(r.walk(r.base() + TaskReady).size(), static_cast<usize>(made));
        CHECK_EQ(host.created.size(), static_cast<usize>(made));
        // A slot that is free again takes no memory.
        r.cpu().a[1] = tasks[10];
        CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
        CHECK_EQ(add_task(r, tasks[kTasks - 1]), tasks[kTasks - 1]);
        CHECK_EQ(g_exec.scheduler().find(tasks[kTasks - 1]), 11);
    }
    const u32 live = g_exec.scheduler().active_count();
    const u32 next = tasks[made];
    // Wherever the memory runs out, nothing is left half made.
    for (u32 allowed = 0; allowed < 8 && g_exec.scheduler().find(next) < 0; ++allowed) {
        const FailingMemory some(allowed);
        if (add_task(r, next) == 0) {
            CHECK_EQ(g_exec.scheduler().active_count(), live);
            CHECK_EQ(g_exec.scheduler().find(next), -1);
        }
    }
    if (g_exec.scheduler().find(next) < 0) {
        CHECK_EQ(add_task(r, next), next);
    }
    CHECK_EQ(g_exec.scheduler().active_count(), live + 1);
}

// Exec goes over the scheduler's slots and reads the record of each, so a
// task there is no memory for adds no slot without one.
void a_task_there_is_no_memory_for_adds_no_slot() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    // Every slot is taken up to where the tables next need a block.
    constexpr u32 kChunk = SlotTable<u8>::kChunk;
    const u32 full = (g_exec.task_slots() + kChunk - 1) / kChunk * kChunk;
    const std::vector<u32> tasks = make_room_for_tasks(r, full);
    for (u32 i = 0; i + 1 < full; ++i) {
        CHECK_EQ(add_task(r, tasks[i]), tasks[i]);
    }
    const u32 next = tasks.back();
    bool made = false;
    for (u32 allowed = 0; allowed < 8 && !made; ++allowed) {
        const FailingMemory some(allowed);
        made = add_task(r, next) != 0;
        if (!made) {
            CHECK_EQ(g_exec.task_slots(), full);
            // Both go over every slot there is.
            g_exec.detach_tasks_of(next);
            g_exec.end_tasks_of(next);
        }
    }
    CHECK(made);
    CHECK_EQ(g_exec.task_slots(), full + 1);
}


// A task made the amiga.lib CreateTask way ends itself: its Task and its
// stack are on its own tc_MemEntry, and RemTask(0) gives them back once
// the task is off its stack.
void rem_task_of_itself_frees_its_task_and_stack() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 before = g_exec.free_bytes();

    constexpr u32 kStackBytes = 1024;
    const u32 list = kData + 0x500;
    r.put16(list + ML_NUMENTRIES, 2);
    r.put32(list + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_LENGTH, TC_SIZE);
    r.put32(list + ML_ME + ME_SIZE, MEMF_CLEAR);
    r.put32(list + ML_ME + ME_SIZE + ME_LENGTH, kStackBytes);
    r.cpu().a[0] = list;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    const u32 memlist = r.cpu().d[0];
    CHECK(memlist != 0);
    const u32 task = r.get32(memlist + ML_ME);
    const u32 stack = r.get32(memlist + ML_ME + ME_SIZE);
    CHECK(task != 0 && stack != 0);
    setup_child_task(r, task, stack + kStackBytes, 5, nullptr, 0);
    r.put32(task + kTaskMemEntry + LH_HEAD, memlist);
    r.put32(task + kTaskMemEntry + LH_TAIL, 0);
    r.put32(task + kTaskMemEntry + LH_TAILPRED, memlist);
    r.put32(memlist + LN_SUCC, task + kTaskMemEntry + LH_TAIL);
    r.put32(memlist + LN_PRED, task + kTaskMemEntry);
    r.cpu().a[1] = task;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(g_exec.this_task(), task);

    // The task, now running, removes itself.
    r.cpu().a[1] = 0;
    r.exec(exec_lvo::RemTask);
    CHECK_EQ(g_exec.this_task(), kData);
    // The task that runs next frees what the ended one owned.
    ExecTest::reap(g_exec);
    CHECK_EQ(g_exec.free_bytes(), before);
}


// A task whose Task a program wrote over, waiting while holding Forbid and
// Disable, is removed without faulting the task that runs, and the task
// lists come out whole.
void ending_a_damaged_task_leaves_the_running_task_alone() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 damaged =
        setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "damaged", kNames);
    const u32 healthy =
        setup_child_task(r, kData + 0x200, kData + 0x3000, 0, "healthy", kNames + 0x20);
    CHECK_EQ(g_exec.spawn(damaged, 0x2000, 0, false), damaged);
    CHECK_EQ(g_exec.spawn(healthy, 0x2000, 0, false), healthy);
    // Both run and wait for a signal that never comes.
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().current(), 1);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 2);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    ExecTest::set_task_nests(g_exec, 1, 0, 0);
    r.put32(damaged + LN_SUCC, 0xFFFFFFF1);
    r.put32(damaged + LN_PRED, 0x00000003);

    // The rescue runs between two blocks of the boot task's code.
    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, 1, damaged);
    CHECK_EQ(r.go(0x1000, 50), ExitReason::Budget);
    CHECK(logged("exec: removing damaged"));
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Free);
    CHECK(r.walk(r.base() + TaskWait) == std::vector<u32>{healthy});
    CHECK(r.walk(r.base() + TaskReady).empty());
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);

    // A Task that leads out of memory faults the rescue only.
    g_lines.clear();
    r.put32(healthy + LN_SUCC, kData + 0x400);
    g_exec.request_rescue(Rescue::End, 2, healthy);
    r.put32(healthy + TC_SPLOWER, 0);
    CHECK_EQ(r.go(0x1000, 50), ExitReason::Budget);
    CHECK(g_exec.scheduler().slot(2).state == TaskState::Free);
    CHECK(r.walk(r.base() + TaskWait).empty());
    (void)boot;
}

// Whether node is on the list, walking at most 64 nodes inside guest
// memory; broken tells a walk that left it or did not end.
bool on_task_list(Rig& r, u32 list, u32 node, bool& broken) {
    broken = false;
    u32 n = r.get32(list + LH_HEAD);
    for (u32 i = 0; i < 64; ++i) {
        if (n == 0 || n >= kTestGuestBytes - 16 || (n & 1) != 0) {
            broken = true;
            return false;
        }
        if (n == node) {
            return true;
        }
        const u32 succ = r.get32(n + LN_SUCC);
        if (succ == 0) {
            return false;
        }
        n = succ;
    }
    broken = true;
    return false;
}

struct IdleEnd {
    Rig* r = nullptr;
    u32 step = 0;
    u32 slot = 0;
    u32 task = 0;
    bool damage = false;
    u32 wake = 0;
};

// As the kernel's poll does: the monitor's request runs from the idle poll
// of the task that waits.
bool end_from_idle(void* ctx) {
    IdleEnd& s = *static_cast<IdleEnd*>(ctx);
    if (s.step == 0) {
        s.step = 1;
        if (s.damage) {
            s.r->put32(s.task + LN_SUCC, 0xFFFFFFF1);
            s.r->put32(s.task + LN_PRED, 3);
        }
        g_exec.request_rescue(Rescue::End, s.slot, s.task);
        g_exec.run_rescue();
        return true;
    }
    if (s.step == 1 && s.wake != 0) {
        s.step = 2;
        g_exec.signal_task(s.wake, 1u << 20);
        return true;
    }
    return false;
}

// The running task waits, damaged, and is ended from its own idle poll:
// its wait ends without writing through its links.
void ending_the_damaged_running_task_from_its_wait() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 other = setup_child_task(r, kData + 0x200, kData + 0x3000, 0, "other", kNames);
    CHECK_EQ(g_exec.spawn(other, 0x2000, 0, false), other);
    CHECK(g_exec.yield_in_native());
    r.cpu().d[0] = 1u << 21;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    IdleEnd s{&r, 0, 0, boot, true, 0};
    host.on_idle = end_from_idle;
    host.on_idle_ctx = &s;
    const u32 sysbase = r.get32(4);
    const u32 low = r.get32(0);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Stopped);
    bool broken = false;
    CHECK(!on_task_list(r, r.base() + TaskWait, boot, broken));
    CHECK(!broken);
    CHECK(on_task_list(r, r.base() + TaskWait, other, broken));
    CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
    CHECK_EQ(r.get32(4), sysbase);
    CHECK_EQ(r.get32(0), low);
}

// The boot task waits, damaged, and is ended while another task runs: the
// Ctrl+C that wakes it does not write through its links.
void ending_the_damaged_waiting_boot_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 other = setup_child_task(r, kData + 0x200, kData + 0x3000, 0, "other", kNames);
    CHECK_EQ(g_exec.spawn(other, 0x2000, 0, false), other);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 1);
    ExecTest::set_task_run_depth(g_exec, 0, 1);
    r.put32(boot + LN_SUCC, 0xFFFFFFF1);
    r.put32(boot + LN_PRED, 3);
    const u32 sysbase = r.get32(4);
    g_exec.request_rescue(Rescue::End, 0, boot);
    g_exec.run_rescue();
    CHECK(g_exec.scheduler().slot(0).state == TaskState::Ready);
    bool broken = false;
    CHECK(on_task_list(r, r.base() + TaskReady, boot, broken));
    CHECK(!on_task_list(r, r.base() + TaskWait, boot, broken));
    CHECK(!broken);
    CHECK_EQ(r.get32(4), sysbase);
}

// Another task, damaged, is ended from the idle poll of the running task,
// which waits: the lists built again keep the running task on TaskWait.
void ending_a_damaged_task_from_a_waiting_tasks_poll() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 damaged = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "damaged", kNames);
    CHECK_EQ(g_exec.spawn(damaged, 0x2000, 0, false), damaged);
    CHECK(g_exec.yield_in_native());
    r.cpu().d[0] = 1u << 21;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    IdleEnd s{&r, 0, 1, damaged, true, boot};
    host.on_idle = end_from_idle;
    host.on_idle_ctx = &s;
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u << 20);
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Free);
    const u32 list = r.base() + TaskWait;
    CHECK_EQ(r.get32(list + LH_HEAD), list + LH_TAIL);
    CHECK_EQ(r.get32(list + LH_TAILPRED), list + LH_HEAD);
    CHECK(r.walk(r.base() + TaskReady).empty());
}

// --- the memory of a program ---------------------------------------------

// A one-segment seglist whose code is [0x1800, 0x2000), where Rig::call
// puts its JSR: the BPTR of the segment's link at 0x17FC.
u32 program_segment(Rig& r) {
    r.put32(0x17F8, 0x808);
    r.put32(0x17FC, 0);
    return 0x17FC >> 2;
}

// JSR -offset(A6) from 0x3000, code no program holds.
ExitReason call_from_outside(Rig& r, u32 offset) {
    r.code(kSub, {0x4EAE, disp(offset), 0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    return r.go(kSub);
}

u32 program_alloc_mem(Rig& r, u32 bytes) {
    r.cpu().d[0] = bytes;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    return r.cpu().d[0];
}

// Ends the boot task's code from the monitor, as when it spins.
void end_boot_code_from_the_monitor(Rig& r, u32 boot) {
    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, 0, boot);
    CHECK_EQ(r.go(0x1000, 100), ExitReason::Stopped);
}

void an_ended_program_gives_back_what_it_asked_for() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);

    program_alloc_mem(r, 100);
    r.cpu().d[0] = 50;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocVec), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    r.cpu().a[0] = port;
    r.cpu().d[0] = IOSTD_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 4u);

    // What exec takes for itself while the program runs is not the program's.
    const u32 own = g_exec.raw_alloc(64, 0);
    const u32 own_port = g_exec.create_port();

    end_boot_code_from_the_monitor(r, boot);
    // Nothing goes before the command is over.
    CHECK_EQ(ExecTest::program_blocks(g_exec), 4u);
    g_exec.end_program(boot);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    CHECK(logged("exec: freed 4 blocks, 256 bytes, of an ended program; kept 0"));
    CHECK(!logged_containing("FreeMem of"));
    g_exec.delete_port(own_port);
    g_exec.raw_free(own, 64);
    CHECK(r.chunks() == before);
    CHECK_EQ(ExecTest::task_program(g_exec, 0), 0u);
}

void a_program_exists_until_its_last_task_ends() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(!g_exec.program_exists(0));
    CHECK(g_exec.task_exists(boot));
    CHECK(!g_exec.task_exists(0));
    const u32 program = g_exec.begin_program(boot, program_segment(r), true);
    CHECK(g_exec.program_exists(program));

    // A task the program added keeps it.
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    CHECK(!g_exec.task_exists(child));
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK(g_exec.task_exists(child));
    CHECK_EQ(g_exec.program_of(child), program);
    g_exec.end_program(boot);
    CHECK(g_exec.program_exists(program));
    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(!g_exec.task_exists(child));
    CHECK(!g_exec.program_exists(program));
    CHECK(g_exec.task_exists(boot));
}

void a_message_is_unlinked_from_the_middle_of_a_port() {
    Rig r;
    make_test_task(r);
    const u32 port = g_exec.create_port();
    const u32 first = kData + 0x400;
    const u32 second = first + 0x20;
    const u32 third = first + 0x40;
    for (const u32 message : {first, second, third}) {
        CHECK(g_exec.post_message(port, message));
    }
    g_exec.unlink_message(second);
    CHECK((r.walk(port + mp_MsgList) == std::vector<u32>{first, third}));

    // One already taken, or with a node written over, changes nothing.
    CHECK_EQ(g_exec.get_message(port), first);
    g_exec.unlink_message(first);
    g_exec.unlink_message(second);
    r.put32(second + LN_SUCC, 0xFFFFFFF1);
    r.put32(second + LN_PRED, 0xFFFFFFF1);
    g_exec.unlink_message(second);
    g_exec.unlink_message(0);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    CHECK((r.walk(port + mp_MsgList) == std::vector<u32>{third}));
    CHECK_EQ(g_exec.get_message(port), third);
    CHECK_EQ(g_exec.get_message(port), 0u);

    // A port given with flags in its top byte leaves them in the links.
    g_jit.set_address_mask(0x00FFFFFF);
    CHECK(g_exec.post_message(0x80000000 | port, first));
    CHECK_EQ(r.get32(first + LN_SUCC), 0x80000000 | (port + mp_MsgList + LH_TAIL));
    g_exec.unlink_message(first);
    CHECK_EQ(g_exec.get_message(port), 0u);
    g_jit.set_address_mask(0xFFFFFFFF);
    g_exec.delete_port(port);
}

// A call from the last of a program's many hunks is the program's too.
void every_hunk_of_a_program_counts() {
    Rig r;
    const u32 boot = make_test_task(r);
    // A hundred empty segments before the one the calls come from.
    constexpr u32 kSegments = kData + 0x1000;
    for (u32 n = 0; n < 100; ++n) {
        r.put32(kSegments + n * 8, 8);
        r.put32(kSegments + n * 8 + 4,
                n < 99 ? (kSegments + n * 8 + 12) >> 2 : program_segment(r));
    }
    CHECK(g_exec.begin_program(boot, (kSegments + 4) >> 2, true) != 0);
    const u32 block = program_alloc_mem(r, 40);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 1u);
    g_exec.end_program(boot);
    g_exec.raw_free(block, 40);
}

void a_program_frees_an_unaligned_absolute_block_once() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 at = before[0].first + 0x1000;
    CHECK_EQ(alloc_abs(r, 100, at + 4), at + 4);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 1u);
    // Held to the program's end, the block is freed once.
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    CHECK(!logged_containing("FreeMem of"));
    CHECK(r.chunks() == before);

    // Freed by the program first, nothing is left for its end to free.
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    CHECK_EQ(alloc_abs(r, 100, at + 4), at + 4);
    r.cpu().a[1] = at + 4;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(!logged_containing("FreeMem of"));
    CHECK(r.chunks() == before);
}

void a_program_end_gives_its_private_memory_back() {
    fake_private::FakeMmu mmu(8, nullptr);
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    g_exec.set_private_host(mmu.host(), 8);
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    r.cpu().d[0] = 4u << 20;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocPrivate), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kPrivateWindowStart);
    CHECK_EQ(mmu.taken(), 2u);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(mmu.taken(), 0u);
    CHECK(logged_containing("a program ended holding 4 MiB of private memory"));
}

void a_refused_free_keeps_the_program_its_record() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 block = program_alloc_mem(r, 40);
    r.cpu().a[1] = block;
    r.cpu().d[0] = 0xFFFFFFF0;            // reaches past every region
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK(logged_containing("exec: FreeMem of a bad block at"));
    CHECK_EQ(ExecTest::program_blocks(g_exec), 1u);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(r.chunks() == before);
}

// A commodity's broker list keeps naming its port: the port of a program that
// opened commodities.library stays, and signals no one.
void an_ended_commodity_keeps_its_port_deaf() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);

    r.str(kNames, "LIBS:commodities.library");
    r.cpu().a[1] = kNames;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    program_alloc_mem(r, 100);

    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(logged("exec: freed 1 blocks, 104 bytes, of an ended program; kept 1"));
    CHECK_EQ(r.get8(port + mp_Flags), static_cast<u32>(PA_IGNORE));
    CHECK_EQ(r.get32(port + mp_SigTask), 0u);

    // A message sent to it now is queued and wakes no task.
    const u32 message = g_exec.raw_alloc(20, MEMF_CLEAR);
    g_lines.clear();
    r.cpu().a[0] = port;
    r.cpu().a[1] = message;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::Halt);
    CHECK(!logged_containing("unknown task"));
}

// A program ends with the task that started it, unless that task handed its
// code to tasks through cli_Module that outlive it.
void a_program_ends_with_its_root_unless_it_detached() {
    Rig r;
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    CHECK(g_exec.task_ends_program(boot));
    g_exec.detach_tasks_of(boot);
    CHECK(!g_exec.task_ends_program(boot));
    g_exec.end_program(boot);
    CHECK(!g_exec.task_ends_program(boot));
}

void a_program_that_ends_by_itself_keeps_what_it_left() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    const u32 left = program_alloc_mem(r, 40);
    g_exec.end_program(boot);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    const auto after = r.chunks();
    CHECK(after != before);

    // The next program ended from the monitor does not free it.
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    program_alloc_mem(r, 40);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(r.chunks() == after);
    g_exec.raw_free(left, 40);
    CHECK(r.chunks() == before);

    // A fresh program ends the one before it the same way.
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    const u32 again = program_alloc_mem(r, 40);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    g_exec.raw_free(again, 40);
}

std::vector<u32> g_ended_programs;

void note_ended_program(void*, u32 program) {
    g_ended_programs.push_back(program);
}

// A device that holds what a program gave it hears of the End from the
// monitor and again before the blocks go, and can tell what was the
// program's.
void program_end_hooks_hear_of_a_program_the_monitor_ends() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    g_ended_programs.clear();
    CHECK(g_exec.add_program_end_hook(note_ended_program, nullptr));
    CHECK(g_exec.add_program_end_hook(note_ended_program, nullptr));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);

    // One that ends by itself is not told of.
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    g_exec.end_program(boot);
    CHECK(g_ended_programs.empty());

    const u32 program = g_exec.begin_program(boot, seglist, true);
    CHECK(program != 0);
    const u32 block = program_alloc_mem(r, 64);
    CHECK(g_exec.program_holds(program, 0x1800));
    CHECK(g_exec.program_holds(program, 0x1FFF));
    CHECK(!g_exec.program_holds(program, 0x2000));
    CHECK(!g_exec.program_holds(program, 0x17FF));
    CHECK(g_exec.program_holds(program, block));
    CHECK(g_exec.program_holds(program, block + 63));
    CHECK(!g_exec.program_holds(program, block + 64));
    CHECK(!g_exec.program_holds(program + 1, block));
    CHECK(!g_exec.program_holds(0, block));

    end_boot_code_from_the_monitor(r, boot);
    CHECK_EQ(g_ended_programs.size(), 1u);
    CHECK_EQ(g_ended_programs[0], program);
    g_exec.end_program(boot);
    CHECK_EQ(g_ended_programs.size(), 2u);
    CHECK_EQ(g_ended_programs[1], program);
    CHECK(!g_exec.program_holds(program, block));
}

// --- patches and the end of a program ---------------------------------

constexpr u32 kPatchLow = 0x3100;
constexpr u32 kPatchHigh = 0x3110;

// SetFunction on exec's AvailMem, from the program's code or from outside
// it; the vector's address.
u32 patch_avail_mem(Rig& r, u32 function, bool from_program) {
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::AvailMem;
    r.cpu().d[0] = function;
    CHECK_EQ(from_program ? r.exec(exec_lvo::SetFunction)
                          : call_from_outside(r, exec_lvo::SetFunction),
             ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    return r.base() - exec_lvo::AvailMem;
}

void a_monitor_end_takes_patches_off_before_anything_is_freed() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 vec = r.base() - exec_lvo::AvailMem;
    const u32 word = r.get32(vec);
    patch_avail_mem(r, kPatchLow, true);
    patch_avail_mem(r, kPatchHigh, true);
    CHECK_EQ(g_exec.patch_records(), 2u);
    end_boot_code_from_the_monitor(r, boot);
    // Already off, with the program's blocks still to be freed.
    CHECK_EQ(r.get32(vec), word);
    CHECK_EQ(g_exec.patch_records(), 0u);
    g_exec.end_program(boot);
}

// A task may be inside the patch when its program is ended: the code stays.
void a_monitor_end_keeps_the_code_of_a_patch_it_takes_off() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 block = program_alloc_mem(r, 64);
    patch_avail_mem(r, block, true);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(g_exec.function_set_within(block, block + 64));
    for (const auto& [chunk, bytes] : r.chunks()) {
        CHECK(block + 64 <= chunk || block >= chunk + bytes);
    }
}

void a_monitor_end_leaves_a_patch_under_another() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    patch_avail_mem(r, kPatchLow, true);
    const u32 vec = patch_avail_mem(r, kPatchHigh, false);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(r.get32(vec + 2), kPatchHigh);
    CHECK_EQ(g_exec.patch_records(), 2u);
    CHECK(g_exec.function_set_within(kPatchLow, kPatchLow + 4));
}

void a_program_ending_by_itself_leaves_its_patch() {
    Rig r;
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 vec = patch_avail_mem(r, kPatchLow, true);
    g_exec.end_program(boot);
    CHECK_EQ(r.get32(vec + 2), kPatchLow);
    CHECK_EQ(g_exec.patch_records(), 1u);
}

void an_unimplemented_stub_names_its_vector() {
    Rig r;
    const NativeVector fns[5] = {};
    const u32 lib = g_exec.make_native_library("test.library", kHombreLibVersion, fns, 5);
    r.cpu().a[1] = lib;
    r.cpu().a[0] = 0 - 30u;
    r.cpu().d[0] = kPatchLow;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    const u32 stub = r.cpu().d[0];
    CHECK(stub != 0);
    r.code(kSub, {0x4EB9, static_cast<u16>(stub >> 16), static_cast<u16>(stub)});  // JSR stub.l
    g_jit.flush();
    g_lines.clear();
    r.cpu().a[6] = lib;
    CHECK_EQ(r.go(kSub), ExitReason::Unimplemented);
    CHECK(logged("test: unimplemented LVO -30"));
}

// A processor exception goes to the running task's tc_TrapCode with the
// vector number on top of a 68000 frame, in supervisor mode: here an MMU
// probe, PMOVE CRP,(SP), which a 68000 takes as a line F opcode. The
// handler steps over it and returns with RTE. Without a tc_TrapCode the
// run ends as before.
void an_exception_goes_to_the_tasks_trap_code() {
    Rig r;
    const u32 task = make_test_task(r);
    // SUBQ.L #4,SP ; PMOVE CRP,(SP) ; ADDQ.L #4,SP ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x598F, 0xF017, 0x4E00, 0x588F, 0x7201, 0x4EF8, 0x0400});
    // MOVE.L (SP)+,D0 ; ADDQ.L #4,2(SP) ; MOVE SR,D2 ; RTE
    r.code(kSub, {0x201F, 0x58AF, 0x0002, 0x40C2, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 11u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[2] & 0xFF00u, 0x2000u);  // the handler ran with S set
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);

    r.put32(task + TC_TRAPCODE, 0);
    r.cpu().d[1] = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Illegal);
    CHECK_EQ(r.cpu().pc, kCode + 2);
    CHECK_EQ(r.cpu().trap_number, 11u);
    CHECK_EQ(r.cpu().d[1], 0u);
}

// A hardware interrupt enters the handler at its autovector with the pc and
// SR on the task's stack and the mask at its level; RTE goes back.
void an_interrupt_enters_the_handler_at_its_autovector() {
    Rig r;
    const u32 task = make_test_task(r);
    r.code(kCode, {0x7201, 0x4EF8, 0x0400});  // MOVEQ #1,D1 ; JMP $400.w
    r.code(kSub, {0x40C2, 0x7606, 0x4E73});   // MOVE SR,D2 ; MOVEQ #6,D3 ; RTE
    r.put32(0x78, kSub);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    r.cpu().sr = 0x0004;
    r.cpu().pc = kCode;
    CHECK(g_exec.enter_interrupt(6));
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(r.cpu().pc, kSub);
    CHECK_EQ(r.cpu().a[7], upper - 6);
    CHECK_EQ(r.cpu().usp, kStack);
    CHECK_EQ(r.get16(upper - 6), 0x0004u);
    CHECK_EQ(r.get32(upper - 4), kCode);
    CHECK_EQ(r.go(r.cpu().pc), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2] & 0xFF00u, 0x2600u);
    CHECK_EQ(r.cpu().d[3], 6u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().sr & 0xFF00u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().ssp, upper);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }

    // The mask holds it off, no handler or an odd one takes nothing, nor
    // does a stack without room for the frame.
    r.cpu().pc = kCode;
    r.cpu().sr = 0x2600;
    CHECK(!g_exec.enter_interrupt(6));
    r.cpu().sr = 0;
    // Disable holds it off as well, until Enable.
    r.put8(r.base() + IDNestCnt, 0);
    CHECK(!g_exec.enter_interrupt(6));
    r.put8(r.base() + IDNestCnt, 0xFF);
    r.put32(0x78, 0);
    CHECK(!g_exec.enter_interrupt(6));
    r.put32(0x78, kSub + 1);
    CHECK(!g_exec.enter_interrupt(6));
    r.put32(0x78, kSub);
    r.put32(task + TC_SPLOWER, kStack - 4);
    r.put32(task + TC_SPUPPER, kStack + 0x100);
    r.cpu().sr = 0x2000;
    CHECK(!g_exec.enter_interrupt(6));
    CHECK_EQ(r.cpu().pc, kCode);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().sr, 0x2000u);
}

// A program that sets INTENA's master bit under its own Disable has its
// handlers entered again, as Disable only clears that bit, until its next
// Disable. exec's own handlers stay held off.
void a_master_bit_set_under_disable_lets_interrupts_in() {
    Rig r;
    make_test_task(r);
    r.put32(0x78, kSub);
    // JSR of the function, -120(A6) or -126(A6) ; JMP $400.w
    constexpr u32 kDisable = kCode + 0x40;
    constexpr u32 kEnable = kCode + 0x80;
    r.code(kDisable, {0x4EAE, 0xFF88, 0x4EF8, 0x0400});
    r.code(kEnable, {0x4EAE, 0xFF82, 0x4EF8, 0x0400});
    const auto call = [&r](u32 code) {
        r.cpu().sr = 0;
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(code), ExitReason::Halt);
    };
    // Whether an interrupt enters now; the program then stands as before.
    const auto enters = [&r] {
        r.cpu().sr = 0;
        r.cpu().pc = kCode;
        const auto before = r.cpu();
        const bool entered = g_exec.enter_interrupt(6);
        r.cpu() = before;
        return entered;
    };
    call(kDisable);
    CHECK(!enters());
    CHECK(!g_exec.own_interrupts_held_off(1000));
    CHECK(g_exec.own_interrupts_held_off(1000 + Exec::kHeldOffUs + 1));
    g_exec.note_master_set();
    CHECK(enters());
    CHECK(!g_exec.own_interrupts_held_off(1000 + Exec::kHeldOffUs + 1));
    CHECK(g_exec.interrupts_held_off(1000 + Exec::kHeldOffUs + 1));
    // The mask still counts.
    r.cpu().sr = 0x2600;
    CHECK(!g_exec.enter_interrupt(6));
    r.cpu().sr = 0;
    // The next Disable clears the bit again; the Enable that ends it sets
    // nothing while the first Disable is in force.
    call(kDisable);
    CHECK(!enters());
    call(kEnable);
    CHECK(!enters());
    call(kEnable);
    CHECK(enters());
    // Set with no Disable in force it says nothing about the next one.
    g_exec.note_master_set();
    call(kDisable);
    CHECK(!enters());
}

// With banked stacks, as a program that owns the machine runs, interrupts
// and exceptions taken in user mode stack their frames on the supervisor
// stack and write nothing below the user stack pointer, which the program
// may point at its data. RTE goes back to user mode on the user stack.
void a_banked_program_takes_exceptions_on_its_supervisor_stack() {
    Rig r;
    make_test_task(r);
    constexpr u32 kSsp = kStack - 0x400;
    r.code(kCode, {0x7201, 0x4EF8, 0x0400});  // MOVEQ #1,D1 ; JMP $400.w
    r.code(kSub, {0x40C2, 0x280F, 0x4E73});   // MOVE SR,D2 ; MOVE.L SP,D4 ; RTE
    r.put32(0x78, kSub);
    r.put32(0x80, kSub);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    r.cpu().banked = 1;
    r.cpu().ssp = kSsp;
    r.cpu().sr = 0x0004;
    r.cpu().pc = kCode;
    CHECK(g_exec.enter_interrupt(6));
    CHECK_EQ(r.cpu().pc, kSub);
    CHECK_EQ(r.cpu().a[7], kSsp - 6);
    CHECK_EQ(r.cpu().usp, kStack);
    CHECK_EQ(r.get16(kSsp - 6), 0x0004u);
    CHECK_EQ(r.get32(kSsp - 4), kCode);
    CHECK_EQ(r.go(r.cpu().pc), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2] & 0xFF00u, 0x2600u);
    CHECK_EQ(r.cpu().d[4], kSsp - 6);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().sr & 0xFF00u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().ssp, kSsp);

    // TRAP #0 through the vector table alike.
    // TRAP #0 ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode + 0x40, {0x4E40, 0x7201, 0x4EF8, 0x0400});
    r.cpu().d[1] = 0;
    r.cpu().d[4] = 0;
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode + 0x40), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[4], kSsp - 6);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().ssp, kSsp);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }
    r.cpu().banked = 0;
}

// The supervisor stack a task gets is the size of the stack the task
// declares, between 8192 and 65536 bytes, rounded up to 8, and 8192 for
// bounds that name no stack the system gave.
void the_supervisor_stack_is_the_tasks_stack_up_to_sixty_four_kilobytes() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 before = g_exec.free_bytes();
    struct Case {
        u32 lower;
        u32 upper;
        u32 bytes;
    };
    const Case cases[] = {
        {0, 0, 8192},
        {kStack, kStack + 0x10000, 0x10000},
        {kStack, kStack + 0x400000, 0x10000},
        {kStack - 1000, kStack, 8192},
        {kStack, kStack - 0x100, 8192},
        {0x100000, 0x100000 + (32u << 20), 8192},
        {kStack - 10001, kStack, 10008},
    };
    for (const Case& c : cases) {
        r.put32(task + TC_SPLOWER, c.lower);
        r.put32(task + TC_SPUPPER, c.upper);
        r.cpu().sr = 0;
        CHECK(ExecTest::bank(g_exec));
        CHECK_EQ(r.cpu().banked, 1u);
        u32 lower = 0;
        u32 upper = 0;
        CHECK(g_exec.supervisor_stack_of(0, lower, upper));
        CHECK_EQ(upper - lower, c.bytes);
        CHECK_EQ(r.cpu().ssp, upper);
        CHECK_EQ(upper % 8, 0u);
        g_exec.end_banked_stacks();
        CHECK_EQ(r.cpu().banked, 0u);
        CHECK_EQ(r.cpu().ssp, 0u);
        CHECK(!g_exec.supervisor_stack_of(0, lower, upper));
        CHECK_EQ(g_exec.free_bytes(), before);
    }
}

// A command's end puts a banked CPU back on one A7 in user mode: a task in
// supervisor mode returns to its user stack, one in user mode keeps its
// stack, and a CPU that is not banked is left as it was.
void end_banked_stacks_puts_a_supervisor_mode_task_back_on_its_user_stack() {
    Rig r;
    make_test_task(r);
    r.cpu().sr = 0;
    CHECK(ExecTest::bank(g_exec));
    r.cpu().sr = 0x2704;
    r.cpu().usp = 0x5550;
    r.cpu().a[7] = 0x6000;
    g_exec.end_banked_stacks();
    CHECK_EQ(r.cpu().a[7], 0x5550u);
    CHECK_EQ(r.cpu().sr, 0x0004u);
    CHECK_EQ(r.cpu().banked, 0u);
    CHECK_EQ(r.cpu().ssp, 0u);

    CHECK(ExecTest::bank(g_exec));
    r.cpu().sr = 0x0704;
    r.cpu().usp = 0x5550;
    r.cpu().a[7] = 0x6000;
    g_exec.end_banked_stacks();
    CHECK_EQ(r.cpu().a[7], 0x6000u);
    CHECK_EQ(r.cpu().sr, 0x0004u);
    CHECK_EQ(r.cpu().banked, 0u);
    CHECK_EQ(r.cpu().ssp, 0u);

    r.cpu().sr = 0x2704;
    r.cpu().usp = 0x5550;
    r.cpu().a[7] = 0x6000;
    g_exec.end_banked_stacks();
    CHECK_EQ(r.cpu().a[7], 0x6000u);
    CHECK_EQ(r.cpu().usp, 0x5550u);
    CHECK_EQ(r.cpu().ssp, 0u);
    CHECK_EQ(r.cpu().sr, 0x2704u);
    CHECK_EQ(r.cpu().banked, 0u);
}

// A task is left as it was when no memory is left for its supervisor
// stack, and exec logs that once. Memory given back lets the task bank.
void a_task_without_memory_for_a_supervisor_stack_stays_unbanked() {
    Rig r;
    const u32 task = make_test_task(r);
    std::vector<std::pair<u32, u32>> held;
    for (u32 size = 1u << 24; size >= 8; size /= 2) {
        u32 block = g_exec.raw_alloc(size, MEMF_PUBLIC);
        while (block != 0) {
            held.emplace_back(block, size);
            block = g_exec.raw_alloc(size, MEMF_PUBLIC);
        }
    }
    const auto refusals = [] {
        u32 count = 0;
        for (const std::string& line : g_lines) {
            if (line.find("exec: no supervisor stack for ") != std::string::npos) {
                ++count;
            }
        }
        return count;
    };
    r.cpu().sr = 0;
    CHECK(!ExecTest::bank(g_exec));
    CHECK_EQ(r.cpu().banked, 0u);
    CHECK(logged_containing("exec: no supervisor stack for "));
    CHECK_EQ(refusals(), 1u);
    CHECK(!ExecTest::bank(g_exec));
    CHECK_EQ(refusals(), 1u);

    usize freed = held.size();
    for (usize i = 0; i < held.size(); ++i) {
        if (held[i].second == 8192) {
            g_exec.raw_free(held[i].first, held[i].second);
            freed = i;
            break;
        }
    }
    CHECK(freed < held.size());
    r.put32(task + TC_SPLOWER, 0x100000);
    r.put32(task + TC_SPUPPER, 0x200000);
    CHECK(ExecTest::bank(g_exec));
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(upper - lower, 8192u);
    g_exec.end_banked_stacks();
    for (usize i = 0; i < held.size(); ++i) {
        if (i != freed) {
            g_exec.raw_free(held[i].first, held[i].second);
        }
    }
}

// A task made the amiga.lib CreateTask way ends itself with a banked
// supervisor stack: RemTask(0) gives its Task, its stack and the
// supervisor stack back once the task is off its stack.
void a_removed_task_gives_its_supervisor_stack_back() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 before = g_exec.free_bytes();

    constexpr u32 kStackBytes = 1024;
    const u32 list = kData + 0x500;
    r.put16(list + ML_NUMENTRIES, 2);
    r.put32(list + ML_ME, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(list + ML_ME + ME_LENGTH, TC_SIZE);
    r.put32(list + ML_ME + ME_SIZE, MEMF_CLEAR);
    r.put32(list + ML_ME + ME_SIZE + ME_LENGTH, kStackBytes);
    r.cpu().a[0] = list;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    const u32 memlist = r.cpu().d[0];
    CHECK(memlist != 0);
    const u32 task = r.get32(memlist + ML_ME);
    const u32 stack = r.get32(memlist + ML_ME + ME_SIZE);
    CHECK(task != 0 && stack != 0);
    setup_child_task(r, task, stack + kStackBytes, 5, nullptr, 0);
    r.put32(task + kTaskMemEntry + LH_HEAD, memlist);
    r.put32(task + kTaskMemEntry + LH_TAIL, 0);
    r.put32(task + kTaskMemEntry + LH_TAILPRED, memlist);
    r.put32(memlist + LN_SUCC, task + kTaskMemEntry + LH_TAIL);
    r.put32(memlist + LN_PRED, task + kTaskMemEntry);
    r.cpu().a[1] = task;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(g_exec.this_task(), task);

    r.cpu().sr = 0;
    CHECK(ExecTest::bank(g_exec));
    const i32 slot = g_exec.scheduler().find(task);
    CHECK(slot >= 0);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(static_cast<u32>(slot), lower, upper));

    // The task, now running, removes itself.
    r.cpu().a[1] = 0;
    r.exec(exec_lvo::RemTask);
    CHECK_EQ(g_exec.this_task(), kData);
    // The task that runs next frees what the ended one owned.
    ExecTest::reap(g_exec);
    CHECK_EQ(g_exec.free_bytes(), before);
}

// A task's first exception from user mode gives it a supervisor stack as
// large as its stack: the TRAP's frame goes there and nothing below the
// user stack pointer is written. A handler that points SP at a stack of
// the program's and clears S goes on in user mode on the user stack, and
// the program's stack takes the next frame.
void a_trap_gives_the_task_a_supervisor_stack_of_its_own() {
    Rig r;
    const u32 task = make_test_task(r);
    r.put32(task + TC_SPLOWER, kStack - 0x4000);
    r.put32(task + TC_SPUPPER, kStack);
    constexpr u32 kOwnSsp = kData + 0x800;
    for (u32 at = kStack - 32; at < kStack; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    // TRAP #0 ; MOVEQ #1,D1 ; TRAP #1 ; MOVEQ #2,D2 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x7201, 0x4E41, 0x7402, 0x4EF8, 0x0400});
    // MOVE.L SP,D4 ; LEA kOwnSsp.l,SP ; MOVE.W #0,SR ; JMP kCode+2.w
    r.code(kSub, {0x280F, 0x4FF9, 0x0000, static_cast<u16>(kOwnSsp), 0x46FC, 0x0000, 0x4EF8,
                  kCode + 2});
    // MOVE.L SP,D5 ; RTE
    r.code(kSub + 0x40, {0x2A0F, 0x4E73});
    r.put32(0x80, kSub);
    r.put32(0x84, kSub + 0x40);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(upper - lower, 0x4000u);
    CHECK_EQ(r.cpu().d[4], upper - 6);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[5], kOwnSsp - 6);
    CHECK_EQ(r.cpu().d[2], 2u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().banked, 1u);
    CHECK_EQ(r.cpu().ssp, kOwnSsp);
    for (u32 at = kStack - 32; at < kStack; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }
}

// A program that points SP at a table of its own and reads it with (SP)+
// keeps the table when an interrupt arrives: the frame and the handler's
// registers go on the supervisor stack, and the table takes only the
// program's own pops.
void a_takeover_reads_a_table_through_sp_while_interrupts_come() {
    Rig r;
    make_test_task(r);
    constexpr u32 kOwnSsp = kData + 0x800;
    constexpr u32 kTable = 0xB000;
    // TRAP #0 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x4EF8, 0x0400});
    // LEA kOwnSsp.l,SP ; MOVE.W #0,SR ; JMP kCode+2.w
    r.code(kSub, {0x4FF9, 0x0000, static_cast<u16>(kOwnSsp), 0x46FC, 0x0000, 0x4EF8, kCode + 2});
    r.put32(0x80, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().banked, 1u);
    CHECK_EQ(r.cpu().ssp, kOwnSsp);

    for (u32 i = 0; i < 16u; ++i) {
        r.put32(kTable + 4u * i, i * 0x01010101u + 1u);
    }
    for (u32 at = kTable - 64; at < kTable; ++at) {
        r.put8(at, 0xA5);
    }
    const u32 level3 = kSub + 0x80;
    // MOVEM.L D0-D7/A0-A6,-(SP) ; MOVEM.L (SP)+,D0-D7/A0-A6 ; RTE
    r.code(level3, {0x48E7, 0xFFFE, 0x4CDF, 0x7FFF, 0x4E73});
    r.put32(0x6C, level3);

    // MOVEA.L #kTable,SP ; MOVE.L (SP)+,D0 ; JMP $400.w
    r.code(kCode, {0x2E7C, 0x0000, static_cast<u16>(kTable), 0x201F, 0x4EF8, 0x0400});
    g_jit.flush();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kTable + 4);

    // MOVE.L (SP)+,D2 ; JMP $400.w
    r.code(kCode + 0x40, {0x241F, 0x4EF8, 0x0400});
    r.cpu().pc = kCode + 0x40;
    CHECK(g_exec.enter_interrupt(3));
    CHECK_EQ(r.cpu().a[7], kOwnSsp - 6);
    CHECK_EQ(r.cpu().usp, kTable + 4);
    CHECK_EQ(r.go(r.cpu().pc), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], r.get32(kTable + 4));
    CHECK_EQ(r.cpu().a[7], kTable + 8);
    CHECK_EQ(r.cpu().ssp, kOwnSsp);
    for (u32 i = 0; i < 16u; ++i) {
        CHECK_EQ(r.get32(kTable + 4u * i), i * 0x01010101u + 1u);
    }
    for (u32 at = kTable - 64; at < kTable; ++at) {
        CHECK_EQ(r.get8(at), 0xA5u);
    }
}

// A program that stays in user mode is given no supervisor stack and its
// free memory is as it was.
void a_task_that_stays_in_user_mode_gets_no_supervisor_stack() {
    Rig r;
    make_test_task(r);
    const u32 before = g_exec.free_bytes();
    // MOVEQ #1,D1 ; JSR Forbid(A6) ; JSR Permit(A6) ; ILLEGAL
    r.code(kCode, {0x7201, 0x4EAE, disp(exec_lvo::Forbid), 0x4EAE, disp(exec_lvo::Permit),
                   0x4AFC});
    r.cpu().a[6] = r.base();
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Illegal);
    CHECK_EQ(r.cpu().banked, 0u);
    CHECK_EQ(r.cpu().ssp, 0u);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(!g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(g_exec.free_bytes(), before);
}

// A handler that faults again and again stops at the bottom of the
// supervisor stack instead of running down through exec's heap.
void a_handler_that_faults_again_stops_at_the_bottom_of_the_supervisor_stack() {
    {
        Rig r;
        const u32 task = make_test_task(r);
        // ILLEGAL for the program and its tc_TrapCode handler alike.
        r.code(kCode, {0x4AFC});
        r.code(kSub, {0x4AFC});
        r.put32(task + TC_TRAPCODE, kSub);
        r.cpu().sr = 0;
        CHECK_EQ(r.exec(exec_lvo::SuperState), ExitReason::Halt);
        CHECK_EQ(r.exec(exec_lvo::UserState), ExitReason::Halt);
        u32 lower = 0;
        u32 upper = 0;
        CHECK(g_exec.supervisor_stack_of(0, lower, upper));
        r.put32(lower - 4, 0x12345678);
        r.put32(lower - 8, 0x9ABCDEF0);
        r.cpu().a[7] = kStack;
        r.cpu().sr = 0;
        CHECK_EQ(r.go(kCode), ExitReason::Illegal);
        CHECK(r.cpu().a[7] - lower < 10);
        CHECK_EQ(r.get32(lower - 4), 0x12345678u);
        CHECK_EQ(r.get32(lower - 8), 0x9ABCDEF0u);
    }
    {
        Rig r;
        const u32 task = make_test_task(r);
        r.code(kCode, {0x4AFC});
        r.code(kSub, {0x4AFC});
        r.put32(0x10, kSub);
        r.put32(task + TC_TRAPCODE, 0);
        r.cpu().sr = 0;
        CHECK_EQ(r.exec(exec_lvo::SuperState), ExitReason::Halt);
        CHECK_EQ(r.exec(exec_lvo::UserState), ExitReason::Halt);
        u32 lower = 0;
        u32 upper = 0;
        CHECK(g_exec.supervisor_stack_of(0, lower, upper));
        r.put32(lower - 4, 0x12345678);
        r.put32(lower - 8, 0x9ABCDEF0);
        r.cpu().a[7] = kStack;
        r.cpu().sr = 0;
        g_lines.clear();
        CHECK_EQ(r.go(kCode), ExitReason::Illegal);
        CHECK(r.cpu().a[7] - lower < 6);
        CHECK_EQ(r.get32(lower - 4), 0x12345678u);
        CHECK_EQ(r.get32(lower - 8), 0x9ABCDEF0u);
        CHECK(logged_containing("overflows the supervisor stack"));
    }
}

// The vertical blank, level 3, enters the handler at $6C; a level 6
// handler's mask holds it off, and level 6 comes in over a level 3 one.
void level_three_enters_at_its_vector_below_level_six() {
    Rig r;
    make_test_task(r);
    r.code(kCode, {0x7201, 0x4EF8, 0x0400});  // MOVEQ #1,D1 ; JMP $400.w
    r.code(kSub, {0x40C2, 0x4E73});           // MOVE SR,D2 ; RTE
    r.put32(0x6C, kSub);
    r.put32(0x78, kSub);
    r.cpu().sr = 0x2000;
    r.cpu().pc = kCode;
    CHECK(g_exec.enter_interrupt(3));
    CHECK_EQ(r.cpu().pc, kSub);
    CHECK_EQ(r.cpu().sr & 0x0700u, 0x0300u);
    CHECK(!g_exec.enter_interrupt(3));
    CHECK(g_exec.enter_interrupt(6));
    CHECK_EQ(r.cpu().sr & 0x0700u, 0x0600u);
    CHECK(!g_exec.enter_interrupt(3));
    CHECK_EQ(r.get16(r.cpu().a[7]) & 0x0700u, 0x0300u);
}

// The ports level enters at $68, below level 3, and a zero handler takes it
// nowhere.
void level_two_enters_at_its_vector() {
    Rig r;
    make_test_task(r);
    r.code(kCode, {0x7201, 0x4EF8, 0x0400});  // MOVEQ #1,D1 ; JMP $400.w
    r.code(kSub, {0x40C2, 0x4E73});           // MOVE SR,D2 ; RTE
    r.cpu().sr = 0x2000;
    r.cpu().pc = kCode;
    r.put32(0x68, 0);
    CHECK(!g_exec.enter_interrupt(2));
    CHECK_EQ(r.cpu().pc, kCode);
    r.put32(0x68, kSub);
    CHECK(g_exec.enter_interrupt(2));
    CHECK_EQ(r.cpu().pc, kSub);
    CHECK_EQ(r.cpu().sr & 0x0700u, 0x0200u);
}

// A vector that still holds the system's handler is never entered: only a
// program's own handler takes an interrupt.
void an_interrupt_does_not_enter_the_system_handler() {
    Rig r;
    make_test_task(r);
    r.code(kCode, {0x4EF8, 0x0400});  // JMP $400.w
    r.put32(0x78, kSystemHandler);
    r.cpu().sr = 0x2000;
    r.cpu().pc = kCode;
    CHECK(!g_exec.enter_interrupt(6));
    CHECK_EQ(r.cpu().pc, kCode);
    CHECK_EQ(r.cpu().a[7], kStack);
    // Nor an autovector's own stub, which a program has not replaced.
    CHECK(install_system_vectors(r.m.mem));
    CHECK(!g_exec.enter_interrupt(6));
    CHECK_EQ(r.cpu().pc, kCode);
}

// A task takes TRAP #0 through the vector table: a 68000 6-byte frame,
// supervisor mode, and RTE back to the instruction after the TRAP.
void a_trap_goes_through_its_vector() {
    Rig r;
    make_test_task(r);
    // TRAP #0 ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x7201, 0x4EF8, 0x0400});
    // MOVE SR,D2 ; RTE
    r.code(kSub, {0x40C2, 0x4E73});
    r.put32(0x80, kSub);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[2] & 0xFF00u, 0x2000u);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get16(upper - 6), 0x0004u);
    CHECK_EQ(r.get32(upper - 4), kCode + 2);
    for (u32 at = kStack - 16; at < kStack; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }
}

// ILLEGAL enters its vector with the illegal instruction's address in the
// frame, so the handler can step over it.
void an_illegal_goes_through_its_vector() {
    Rig r;
    make_test_task(r);
    // ILLEGAL ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x4AFC, 0x7201, 0x4EF8, 0x0400});
    // MOVE.L 2(SP),D0 ; ADDQ.L #2,2(SP) ; RTE
    r.code(kSub, {0x202F, 0x0002, 0x54AF, 0x0002, 0x4E73});
    r.put32(0x10, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kCode);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// A task takes the exceptions whose vectors a program changed through the
// vector table, while a vector the table still holds as the system's goes to
// tc_TrapCode.
void a_task_takes_an_exception_through_its_vector() {
    Rig r;
    const u32 task = make_test_task(r);
    // MOVEQ #1,D3 ; RTE
    r.code(kSub, {0x7601, 0x4E73});
    r.put32(0x80, kSub);
    // ADDQ.L #2,2(SP) ; MOVEQ #1,D3 ; RTE, which steps over an ILLEGAL
    r.code(kSub + 0x80, {0x54AF, 0x0002, 0x7601, 0x4E73});
    // MOVE.L (SP)+,D0 ; MOVEQ #1,D6 ; RTE
    r.code(kSub + 0x100, {0x201F, 0x7C01, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub + 0x100);

    // TRAP #0 ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x7201, 0x4EF8, 0x0400});
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[3], 1u);
    CHECK_EQ(r.cpu().d[6], 0u);
    CHECK_EQ(r.cpu().d[1], 1u);

    // ILLEGAL ; MOVEQ #1,D1 ; JMP $400.w
    g_jit.flush();
    r.code(kCode, {0x4AFC, 0x7201, 0x4EF8, 0x0400});
    r.put32(0x10, kSub + 0x80);
    for (u32& reg : r.cpu().d) {
        reg = 0;
    }
    r.cpu().a[7] = kStack;
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[3], 1u);
    CHECK_EQ(r.cpu().d[6], 0u);
    CHECK_EQ(r.cpu().d[1], 1u);
}

// On a boot-block machine the program that owns the machine takes the
// vector table; a task it starts keeps tc_TrapCode.
void a_boot_blocks_other_tasks_keep_their_trap_code() {
    Rig r;
    const u32 task = make_test_task(r);
    // ADDQ.L #2,2(SP) ; MOVEQ #1,D3 ; RTE
    r.code(kSub, {0x54AF, 0x0002, 0x7601, 0x4E73});
    r.put32(0x80, kSub);
    // MOVE.L (SP)+,D0 ; MOVEQ #1,D6 ; RTE
    r.code(kSub + 0x100, {0x201F, 0x7C01, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub + 0x100);
    g_exec.set_machine_owner(kData + 0x100);
    // TRAP #0 ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x7201, 0x4EF8, 0x0400});
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 32u);
    CHECK_EQ(r.cpu().d[6], 1u);
    CHECK_EQ(r.cpu().d[3], 0u);
    CHECK_EQ(r.cpu().d[1], 1u);
}

// What a handler finds and may do: USP holds the stack as user mode left it,
// the exception passed on to exec's own handler ends the run as it would
// have, and a handler that faults again stops at the bottom of the stack.
void a_trap_handler_may_read_usp_pass_on_or_fail() {
    Rig r;
    const u32 task = make_test_task(r);
    const u32 standard = r.get32(r.base() + TaskTrapCode);
    CHECK(standard != 0);
    // SUBQ.L #4,SP ; PMOVE CRP,(SP) ; ADDQ.L #4,SP ; JMP $400.w
    r.code(kCode, {0x598F, 0xF017, 0x4E00, 0x588F, 0x4EF8, 0x0400});

    // MOVE USP,A0 ; ADDQ.L #4,SP ; ADDQ.L #4,2(SP) ; RTE
    r.code(kSub, {0x4E68, 0x588F, 0x58AF, 0x0002, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub);
    r.cpu().sr = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], kStack - 4);

    // JMP to the standard handler.
    r.code(kSub + 0x20, {0x4EF9, static_cast<u16>(standard >> 16),
                         static_cast<u16>(standard)});
    r.put32(task + TC_TRAPCODE, kSub + 0x20);
    r.cpu().sr = 0x0004;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.go(kCode), ExitReason::Illegal);
    CHECK_EQ(r.cpu().pc, kCode + 2);
    CHECK_EQ(r.cpu().trap_number, 11u);
    CHECK_EQ(r.cpu().sr, 0x0004u);
    CHECK_EQ(r.cpu().a[7], kStack - 4);

    // ILLEGAL, again and again.
    r.code(kSub + 0x40, {0x4AFC});
    r.put32(task + TC_TRAPCODE, kSub + 0x40);
    r.put32(task + TC_SPLOWER, kStack - 64);
    r.put32(task + TC_SPUPPER, kStack);
    r.put32(kStack - 68, 0x12345678);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    const u32 g1 = r.get32(lower - 4);
    const u32 g2 = r.get32(lower - 8);
    r.cpu().sr = 0;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.go(kCode), ExitReason::Illegal);
    CHECK(r.cpu().a[7] >= lower && r.cpu().a[7] <= upper);
    CHECK(r.cpu().a[7] - lower < 10);
    CHECK_EQ(r.get32(lower - 4), g1);
    CHECK_EQ(r.get32(lower - 8), g2);
    CHECK_EQ(r.get32(kStack - 68), 0x12345678u);
}

// Supervisor runs the function at A5 in supervisor mode, on a 68000 frame
// of the caller's SR and return address, and the function's RTE goes back
// to the caller with its SR as it was. The registers are the function's
// result; Forbid and Disable stay as they were.
void supervisor_runs_a_function_in_supervisor_mode() {
    Rig r;
    // MOVE USP,A0 ; MOVE SR,D1 ; MOVE.L #$12345678,D0 ; RTE
    r.code(kSub, {0x4E68, 0x40C1, 0x203C, 0x1234, 0x5678, 0x4E73});
    const u32 forbid = r.get8(r.base() + TDNestCnt);
    const u32 disable = r.get8(r.base() + IDNestCnt);
    r.cpu().a[5] = kSub;
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
    CHECK_EQ(r.cpu().d[1] & 0xA000u, 0x2000u);  // S set, T clear
    CHECK_EQ(r.cpu().a[0], kStack);  // USP: A7 as the caller has it after
    CHECK_EQ(r.cpu().sr, 0x0004u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), forbid);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), disable);

    // From supervisor mode: S stays set and USP is left alone.
    r.cpu().sr = 0x2004;
    r.cpu().usp = 0x5550;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
    CHECK_EQ(r.cpu().a[0], 0x5550u);
    CHECK_EQ(r.cpu().usp, 0x5550u);
    CHECK_EQ(r.cpu().sr, 0x2004u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// A function may call Supervisor again; each RTE returns one level.
void supervisor_nests() {
    Rig r;
    // LEA $3040.l,A5 ; JSR -30(A6) ; MOVE SR,D1 ; ADDQ.L #1,D0 ; RTE
    r.code(kSub, {0x4BF9, 0x0000, 0x3040, 0x4EAE, disp(exec_lvo::Supervisor), 0x40C1, 0x5280,
                  0x4E73});
    // MOVE SR,D2 ; MOVEQ #7,D0 ; RTE
    r.code(kSub + 0x40, {0x40C2, 0x7007, 0x4E73});
    r.cpu().a[5] = kSub;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 8u);
    CHECK_EQ(r.cpu().d[1] & 0x2000u, 0x2000u);
    CHECK_EQ(r.cpu().d[2] & 0x2000u, 0x2000u);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// A processor probe: MOVEC VBR,D0 is no 68000 opcode, so the function's
// exception goes to the task's trap handler, which steps over it. USP stays
// as Supervisor left it.
void a_supervisor_function_may_take_an_exception() {
    Rig r;
    const u32 task = make_test_task(r);
    // MOVEC VBR,D0 ; RTE
    r.code(kSub, {0x4E7A, 0x0801, 0x4E73});
    // ADDQ.L #4,SP ; ADDQ.L #4,2(SP) ; MOVE USP,A0 ; MOVEQ #0,D0 ; RTE
    r.code(kSub + 0x40, {0x588F, 0x58AF, 0x0002, 0x4E68, 0x7000, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub + 0x40);
    r.cpu().a[5] = kSub;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().a[0], kStack);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// A function at an odd address, or outside memory, ends the run as the
// 68000 would, at the fetch; exec goes on. So does a call in supervisor
// mode whose frame would go below the task's stack.
void supervisor_ends_at_a_bad_function_or_a_full_stack() {
    Rig r;
    r.cpu().a[5] = kSub + 1;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, kSub + 1);
    r.cpu().a[7] = kStack;
    r.cpu().a[5] = 0x40000000;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::BusError);

    // MOVEQ #5,D0 ; RTE
    r.code(kSub, {0x7005, 0x4E73});
    r.cpu().a[7] = kStack;
    r.cpu().a[5] = kSub;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 5u);

    const u32 task = make_test_task(r);
    r.put32(task + TC_SPLOWER, kStack - 4);
    r.put32(task + TC_SPUPPER, kStack);
    r.put32(kStack - 8, 0x12345678);
    r.cpu().d[0] = 0;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 5u);
    CHECK_EQ(r.get32(kStack - 8), 0x12345678u);

    r.cpu().d[0] = 0;
    r.cpu().sr = 0x2000;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Privilege);
    CHECK_EQ(r.cpu().trap_number, 8u);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0x2000u);
    CHECK_EQ(r.get32(kStack - 8), 0x12345678u);
}

// Called in supervisor mode with A7 on the supervisor stack exec gave the
// task, a frame that would go below it ends the run as a privilege
// violation; with room there, the function runs and RTE returns.
void supervisor_stops_at_the_bottom_of_the_supervisor_stack() {
    Rig r;
    make_test_task(r);
    // MOVEQ #5,D0 ; RTE
    r.code(kSub, {0x7005, 0x4E73});
    r.cpu().a[5] = kSub;
    r.cpu().sr = 0;
    CHECK(ExecTest::bank(g_exec));
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    r.put32(lower - 4, 0x12345678);
    r.put32(lower - 8, 0x9ABCDEF0);
    r.cpu().sr = 0x2000;
    r.cpu().a[7] = upper;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 5u);
    CHECK_EQ(r.cpu().a[7], upper);
    CHECK_EQ(r.cpu().sr, 0x2000u);

    r.cpu().a[7] = lower + 4;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Privilege);
    CHECK_EQ(r.cpu().trap_number, 8u);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(lower - 4), 0x12345678u);
    CHECK_EQ(r.get32(lower - 8), 0x9ABCDEF0u);
}

void a_patched_supervisor_is_called() {
    Rig r;
    // MOVEQ #99,D0 ; RTS
    r.code(kSub + 0x80, {0x7063, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::Supervisor;
    r.cpu().d[0] = kSub + 0x80;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    r.cpu().a[5] = kSub;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 99u);
    CHECK_EQ(r.cpu().sr & 0x2000u, 0u);
}

// --- SuperState and UserState -----------------------------------------

// The usual sequence: old = SuperState() from user mode, privileged code on
// the caller's own stack (ORI to SR among it), UserState(old). The stack
// the caller is on stays A7 throughout, MOVE USP gives it as the caller had
// it, and once back in user mode a privileged instruction is a privilege
// violation again.
void super_state_runs_privileged_code_on_the_callers_stack() {
    Rig r;
    // JSR SuperState(A6) ; MOVE.L D0,D7 ; MOVE.L SP,A2 ; MOVE USP,A3 ;
    // MOVE SR,D1 ; ORI #$0001,SR ; MOVE.L D7,D0 ; JSR UserState(A6) ;
    // MOVE SR,D2 ; MOVE.L SP,A4 ; MOVE USP,A0
    r.code(kCode, {0x4EAE, disp(exec_lvo::SuperState), 0x2E00, 0x244F, 0x4E6B, 0x40C1, 0x007C,
                   0x0001, 0x2007, 0x4EAE, disp(exec_lvo::UserState), 0x40C2, 0x284F, 0x4E68});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    r.cpu().a[7] = kStack;
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Privilege);
    CHECK_EQ(r.cpu().trap_number, 8u);
    CHECK_EQ(r.cpu().pc, kCode + 26);  // at the MOVE USP after UserState
    CHECK(r.cpu().d[7] != 0);          // from user mode: not 0
    CHECK_EQ(r.cpu().a[2], kStack);
    CHECK_EQ(r.cpu().a[3], kStack);
    CHECK_EQ(r.cpu().d[1] & 0xA700u, 0x2000u);  // S set, T clear, the level kept
    CHECK_EQ(r.cpu().d[2] & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[4], kStack);
}

// Called in supervisor mode SuperState changes nothing and gives 0, so that
// the caller knows to leave UserState out. UserState called in user mode,
// which the autodoc forbids, leaves the state alone.
void super_state_from_supervisor_mode_gives_0() {
    Rig r;
    r.cpu().sr = 0x2004;
    r.cpu().usp = 0x5550;
    r.cpu().d[0] = 0xDEADBEEF;
    CHECK_EQ(r.exec(exec_lvo::SuperState), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().sr, 0x2004u);
    CHECK_EQ(r.cpu().usp, 0x5550u);
    CHECK_EQ(r.cpu().a[7], kStack);

    r.cpu().sr = 0x0004;
    r.cpu().d[0] = 0x1234;
    CHECK_EQ(r.exec(exec_lvo::UserState), ExitReason::Halt);
    CHECK_EQ(r.cpu().sr, 0x0004u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK(logged("exec: UserState in user mode"));
}

// An exception taken between SuperState and UserState stacks its frame on
// the caller's stack and its handler's RTE comes back in supervisor mode.
void an_exception_between_super_state_and_user_state_returns_to_it() {
    Rig r;
    const u32 task = make_test_task(r);
    // JSR SuperState(A6) ; MOVE.L D0,D7 ; ILLEGAL ; MOVE SR,D3 ;
    // MOVE.L D7,D0 ; JSR UserState(A6) ; MOVE SR,D2 ; JMP $400.w
    r.code(kCode, {0x4EAE, disp(exec_lvo::SuperState), 0x2E00, 0x4AFC, 0x40C3, 0x2007, 0x4EAE,
                   disp(exec_lvo::UserState), 0x40C2, 0x4EF8, 0x0400});
    // ADDQ.L #4,SP ; ADDQ.L #2,2(SP) ; MOVE SR,D4 ; RTE: past the ILLEGAL
    r.code(kSub, {0x588F, 0x54AF, 0x0002, 0x40C4, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub);
    g_jit.flush();
    r.cpu().a[6] = r.base();
    r.cpu().a[7] = kStack;
    r.cpu().sr = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[4] & 0x2000u, 0x2000u);
    CHECK_EQ(r.cpu().d[3] & 0x2000u, 0x2000u);
    CHECK_EQ(r.cpu().d[2] & 0x2000u, 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// --- Cause ------------------------------------------------------------

// An Interrupt node at at, with its data and code, not yet on a list.
u32 make_softint(Rig& r, u32 at, i8 pri, u32 data, u32 code) {
    for (u32 i = 0; i < 22; ++i) {
        r.put8(at + i, 0);
    }
    r.put8(at + LN_TYPE, NT_INTERRUPT);
    r.put8(at + LN_PRI, static_cast<u8>(pri));
    r.put32(at + 14, data);
    r.put32(at + 18, code);
    return at;
}

// A handler that appends A1, its is_Data, to the log at log and counts the
// entries at index; the long after index points at the next entry.
void put_softint_log_handler(Rig& r, u32 log, u32 index) {
    const u16 next_hi = static_cast<u16>((index + 4) >> 16);
    const u16 next_lo = static_cast<u16>(index + 4);
    const u16 index_hi = static_cast<u16>(index >> 16);
    const u16 index_lo = static_cast<u16>(index);
    r.put32(index + 4, log);
    // MOVEA.L next.l,A0 ; MOVE.L A1,(A0)+ ; MOVE.L A0,next.l ;
    // ADDQ.L #1,index.l ; RTS
    r.code(kSub, {0x2079, next_hi, next_lo, 0x20C9, 0x23C8, next_hi, next_lo, 0x52B9, index_hi,
                  index_lo, 0x4E75});
}

void cause_runs_softints_highest_priority_first() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kLow = kData + 0x400;
    constexpr u32 kMid = kData + 0x440;
    constexpr u32 kHigh = kData + 0x480;
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    make_softint(r, kLow, -32, kLow, kSub);
    make_softint(r, kMid, 0, kMid, kSub);
    make_softint(r, kHigh, 32, kHigh, kSub);

    // Held off by Disable, they wait on the list of their priority.
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    r.cpu().a[1] = kLow;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    r.cpu().a[1] = kHigh;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    r.cpu().a[1] = kMid;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 0u);
    CHECK_EQ(r.get8(kLow + LN_TYPE), NT_SOFTINT);
    CHECK(r.walk(r.base() + SoftInts) == std::vector<u32>{kLow});
    CHECK(r.walk(r.base() + SoftInts + 2 * SH_SIZE) == std::vector<u32>{kMid});
    CHECK(r.walk(r.base() + SoftInts + 4 * SH_SIZE) == std::vector<u32>{kHigh});
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);

    // Enable lets them run, the highest first, before it returns to the task.
    CHECK_EQ(r.get32(kIndex), 3u);
    CHECK_EQ(r.get32(kLog), kHigh);
    CHECK_EQ(r.get32(kLog + 4), kMid);
    CHECK_EQ(r.get32(kLog + 8), kLow);
    for (u32 q = 0; q < SIH_QUEUES; ++q) {
        CHECK(r.walk(r.base() + SoftInts + q * SH_SIZE).empty());
    }
    for (u32 node : {kLow, kMid, kHigh}) {
        CHECK_EQ(r.get8(node + LN_TYPE), NT_INTERRUPT);
    }
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
}

void cause_runs_softints_of_one_priority_in_the_order_they_came() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kFirst = kData + 0x400;
    constexpr u32 kSecond = kData + 0x440;
    constexpr u32 kThird = kData + 0x480;
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    for (u32 node : {kFirst, kSecond, kThird}) {
        make_softint(r, node, 16, node, kSub);
    }
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    for (u32 node : {kFirst, kSecond, kThird}) {
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    }
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 3u);
    CHECK_EQ(r.get32(kLog), kFirst);
    CHECK_EQ(r.get32(kLog + 4), kSecond);
    CHECK_EQ(r.get32(kLog + 8), kThird);
}

void cause_truncates_a_priority_to_the_five_queues() {
    Rig r;
    constexpr u32 kFirst = kData + 0x400;
    struct Case {
        i8 pri;
        u32 queue;
    };
    // Priorities in between go to the queue below them, as on the Amiga.
    const Case cases[] = {{-31, 0}, {-16, 1}, {-1, 1}, {0, 2}, {15, 2}, {16, 3}, {31, 3},
                          {32, 4}};
    std::vector<u32> expected[SIH_QUEUES];
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    for (u32 i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const u32 node = make_softint(r, kFirst + i * 0x40, cases[i].pri, 0, 0);
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
        expected[cases[i].queue].push_back(node);
        for (u32 q = 0; q < SIH_QUEUES; ++q) {
            CHECK(r.walk(r.base() + SoftInts + q * SH_SIZE) == expected[q]);
        }
    }
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    for (u32 q = 0; q < SIH_QUEUES; ++q) {
        CHECK(r.walk(r.base() + SoftInts + q * SH_SIZE).empty());
    }
}

void cause_leaves_an_interrupt_that_is_pending_already() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kNode = kData + 0x400;
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    make_softint(r, kNode, 0, kNode, kSub);
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK(r.walk(r.base() + SoftInts + 2 * SH_SIZE) == std::vector<u32>{kNode});
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 1u);
    CHECK_EQ(r.get32(kLog), kNode);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
}

// A handler that causes itself waits for the dispatch that is running it, so
// the calls do not nest; it runs until its count runs out.
void a_software_interrupt_that_causes_itself_does_not_nest() {
    Rig r;
    constexpr u32 kCount = kData + 0x300;
    constexpr u32 kNode = kData + 0x340;
    r.put32(kCount, 20);
    // SUBQ.L #1,(A1) ; BEQ.S done ; LEA node.l,A1 ; JSR Cause(A6) ; done: RTS
    r.code(kSub, {0x5391, 0x670A, 0x43F9, 0x0000, static_cast<u16>(kNode), 0x4EAE,
                  disp(exec_lvo::Cause), 0x4E75});
    make_softint(r, kNode, 0, kCount, kSub);
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.get32(kCount), 0u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
    CHECK(r.walk(r.base() + SoftInts + 2 * SH_SIZE).empty());
    CHECK(!logged_containing("nested too deep"));
}

// One that causes itself every time does not keep the caller from going on:
// each dispatch runs a bounded number, and it waits for the next.
void a_software_interrupt_that_always_causes_itself_lets_the_caller_go_on() {
    Rig r;
    constexpr u32 kCount = kData + 0x300;
    constexpr u32 kNode = kData + 0x340;
    r.put32(kCount, 0);
    // ADDQ.L #1,(A1) ; LEA node.l,A1 ; JSR Cause(A6) ; RTS
    r.code(kSub, {0x5291, 0x43F9, 0x0000, static_cast<u16>(kNode), 0x4EAE,
                  disp(exec_lvo::Cause), 0x4E75});
    make_softint(r, kNode, 0, kCount, kSub);
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK(r.get32(kCount) > 1u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_SOFTINT);
    CHECK(r.walk(r.base() + SoftInts + 2 * SH_SIZE) == std::vector<u32>{kNode});
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
}

// Code at interrupt level 1 or above holds a software interrupt off; it runs
// once the level is back at 0.
void cause_waits_for_the_interrupt_level_to_drop() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kNode = kData + 0x400;
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    make_softint(r, kNode, 0, kNode, kSub);
    r.cpu().sr = 0x2300;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 0u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_SOFTINT);
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::GetCC), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 1u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
}

// A vertical blank server that causes a software interrupt goes on to its
// end first; the software interrupt runs after the chain, with or without
// the chain's own Disable.
void a_software_interrupt_a_server_causes_runs_after_the_chain() {
    for (bool others_out : {false, true}) {
        Rig r;
        constexpr u32 kServer = kData + 0x400;
        constexpr u32 kNode = kData + 0x440;
        constexpr u32 kDone = kData + 0x480;
        constexpr u32 kSeen = kData + 0x484;
        constexpr u32 kServerCode = kSub + 0x100;
        r.put32(kDone, 0);
        r.put32(kSeen, 0xFFFFFFFF);
        // LEA node.l,A1 ; JSR Cause(A6) ; ADDQ.L #1,done.l ; MOVEQ #0,D0 ; RTS
        r.code(kServerCode, {0x43F9, 0x0000, static_cast<u16>(kNode), 0x4EAE,
                             disp(exec_lvo::Cause), 0x52B9, 0x0000, static_cast<u16>(kDone),
                             0x7000, 0x4E75});
        // MOVE.L done.l,seen.l ; RTS
        r.code(kSub, {0x23F9, 0x0000, static_cast<u16>(kDone), 0x0000, static_cast<u16>(kSeen),
                      0x4E75});
        make_softint(r, kServer, 0, 0, kServerCode);
        make_softint(r, kNode, 0, 0, kSub);
        r.cpu().d[0] = 5;
        r.cpu().a[1] = kServer;
        CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
        g_exec.call_vertb_servers(others_out);
        CHECK_EQ(r.get32(kDone), 1u);
        CHECK_EQ(r.get32(kSeen), 1u);
        CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
        CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
    }
}

// Once there is a stack for the vertical blank servers, the handlers run on
// it, as on the Amiga's system stack, not on the stack of the task whose
// code they come between.
void a_software_interrupt_runs_on_the_servers_stack() {
    Rig r;
    constexpr u32 kServer = kData + 0x400;
    constexpr u32 kNode = kData + 0x440;
    constexpr u32 kSeen = kData + 0x480;
    // MOVEQ #0,D0 ; RTS
    r.code(kSub + 0x100, {0x7000, 0x4E75});
    // MOVE.L A7,(A1) ; RTS
    r.code(kSub, {0x228F, 0x4E75});
    make_softint(r, kServer, 0, 0, kSub + 0x100);
    make_softint(r, kNode, 0, kSeen, kSub);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    r.put32(kSeen, 0);
    r.cpu().sr = 0;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    const u32 sp = r.get32(kSeen);
    CHECK(sp != 0);
    CHECK(sp > kStack || sp < kStack - 0x100);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// A software interrupt on a banked task in user mode takes its frame and
// its registers off the task's stack: on the vertical blank servers' stack
// when there is one, otherwise on the task's supervisor stack.
void a_software_interrupt_runs_on_a_banked_tasks_supervisor_stack() {
    Rig r;
    make_test_task(r);
    constexpr u32 kSsp = kStack - 0x400;
    constexpr u32 kSeen = kData + 0x3C0;
    constexpr u32 kNode = kData + 0x400;
    for (u32 at = kStack - 20; at < kStack - 4; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    // MOVE.L SP,kSeen.l ; MOVEM.L D0-D7,-(SP) ;
    // MOVEM.L (SP)+,D0-D7 ; RTS
    r.code(kSub, {0x23CF, 0x0000, static_cast<u16>(kSeen), 0x48E7, 0xFF00, 0x4CDF, 0x00FF,
                  0x4E75});
    make_softint(r, kNode, 0, 0, kSub);
    r.cpu().banked = 1;
    r.cpu().ssp = kSsp;
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    const u32 seen = r.get32(kSeen);
    const u32 top = ExecTest::vertb_stack_top(g_exec);
    if (top == 0) {
        CHECK_EQ(seen, kSsp - 4);
    } else {
        CHECK(seen <= top && top - seen <= 8192);
    }
    for (u32 at = kStack - 20; at < kStack - 4; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }
    CHECK_EQ(r.cpu().banked, 1u);
    CHECK_EQ(r.cpu().ssp, kSsp);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().sr, 0x0004u);
}

// A software interrupt that cannot run as the run is being stopped is not
// lost: it waits for the next place, and runs there.
void a_software_interrupt_waits_while_the_run_stops() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kServer = kData + 0x400;
    constexpr u32 kNode = kData + 0x440;
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    // MOVEQ #0,D0 ; RTS
    r.code(kSub + 0x100, {0x7000, 0x4E75});
    make_softint(r, kServer, 0, 0, kSub + 0x100);
    make_softint(r, kNode, 0, kNode, kSub);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    // Held off at level 3, it waits.
    r.cpu().sr = 0x2300;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    r.cpu().sr = 0x2300;
    // An empty chain, so that no server's run ends the stop.
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    r.cpu().sr = 0;
    const Jit::RunState state = g_jit.save_run_state();
    g_jit.request_stop();
    g_exec.call_vertb_servers();  // ends with a dispatch
    g_jit.restore_run_state(state);
    CHECK_EQ(r.get32(kIndex), 0u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_SOFTINT);
    CHECK(r.walk(r.base() + SoftInts + 2 * SH_SIZE) == std::vector<u32>{kNode});
    CHECK_EQ(r.exec(exec_lvo::GetCC), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 1u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
}

// The handler is called as an interrupt server is: A1 is its is_Data, A6 the
// exec base, and it runs in supervisor mode.
void cause_calls_the_handler_with_the_interrupt_registers() {
    Rig r;
    constexpr u32 kDataAt = kData + 0x300;
    constexpr u32 kNode = kData + 0x340;
    // MOVE.L A6,(A1) ; MOVE.L A1,4(A1) ; MOVE SR,D0 ; MOVE.W D0,8(A1) ; RTS
    r.code(kSub, {0x228E, 0x2349, 0x0004, 0x40C0, 0x3340, 0x0008, 0x4E75});
    make_softint(r, kNode, 0, kDataAt, kSub);
    r.cpu().a[1] = kNode;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::Halt);
    CHECK_EQ(r.get32(kDataAt), r.base());
    CHECK_EQ(r.get32(kDataAt + 4), kDataAt);
    CHECK_EQ(r.get16(kDataAt + 8) & 0x2700u, 0x2100u);  // S set, at level 1
    CHECK_EQ(r.cpu().sr, 0u);  // the caller's SR comes back
}

void cause_on_a_bad_interrupt_pointer_faults() {
    Rig r;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::BusError);
    r.cpu().a[1] = kTestGuestBytes;
    CHECK_EQ(r.exec(exec_lvo::Cause), ExitReason::BusError);
}

// A message to a PA_SOFTINT port causes the port's Interrupt, mp_SoftInt in
// the place of mp_SigTask. From C++ it is not run there and then: the next
// place that may run 68000 code does. From PutMsg in a task's code it runs
// before that code goes on. A message while it waits already causes it no
// second time.
void a_message_to_a_pa_softint_port_causes_its_interrupt() {
    Rig r;
    constexpr u32 kLog = kData + 0x300;
    constexpr u32 kIndex = kData + 0x3C0;
    constexpr u32 kNode = kData + 0x400;
    make_test_task(r, kData);
    r.put32(kIndex, 0);
    put_softint_log_handler(r, kLog, kIndex);
    make_softint(r, kNode, 0, kNode, kSub);

    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.put8(port + mp_Flags, PA_SOFTINT);
    r.put32(port + mp_SigTask, kNode);
    const u32 msg1 = kData + 0x200;
    const u32 msg2 = kData + 0x240;
    const u32 msg3 = kData + 0x280;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg1 + i, 0);
        r.put8(msg2 + i, 0);
        r.put8(msg3 + i, 0);
    }

    g_lines.clear();
    CHECK(g_exec.post_message(port, msg1));
    CHECK(g_exec.post_message(port, msg2));
    CHECK_EQ(r.get32(kIndex), 0u);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_SOFTINT);
    CHECK_EQ(r.get32(kData + TC_SIGRECVD), 0u);
    CHECK_EQ(r.get8(kData + LN_TYPE), NT_TASK);

    // The next 68000 code runs the one that waits first, then PutMsg's.
    r.cpu().a[0] = port;
    r.cpu().a[1] = msg3;
    CHECK_EQ(r.exec(exec_lvo::PutMsg), ExitReason::Halt);
    CHECK_EQ(r.get32(kIndex), 2u);
    CHECK_EQ(r.get32(kLog), kNode);
    CHECK_EQ(r.get32(kLog + 4), kNode);
    CHECK_EQ(r.get8(kNode + LN_TYPE), NT_INTERRUPT);
    CHECK(r.walk(port + mp_MsgList) == (std::vector<u32>{msg1, msg2, msg3}));
    CHECK(!logged_containing("PA_SOFTINT"));
}

// With no Interrupt in mp_SoftInt the message is queued and the port is
// noted once.
void a_pa_softint_port_without_an_interrupt_takes_the_message() {
    Rig r;
    make_test_task(r, kData);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.put8(port + mp_Flags, PA_SOFTINT);
    r.put32(port + mp_SigTask, 0);
    const u32 msg1 = kData + 0x200;
    const u32 msg2 = kData + 0x240;
    for (u32 i = 0; i < MN_SIZE; ++i) {
        r.put8(msg1 + i, 0);
        r.put8(msg2 + i, 0);
    }
    g_lines.clear();
    CHECK(g_exec.post_message(port, msg1));
    CHECK(g_exec.post_message(port, msg2));
    CHECK_EQ(g_lines.size(), 1u);
    CHECK(logged("exec: PA_SOFTINT port without an Interrupt"));
    CHECK(r.walk(port + mp_MsgList) == (std::vector<u32>{msg1, msg2}));
}

// --- StackSwap --------------------------------------------------------

constexpr u32 kSwapStruct = kData + 0x200;
constexpr u32 kNewLower = 0xA000;
constexpr u32 kNewUpper = 0xA400;

// A task on [kStack - 0x400, kStack] and a StackSwapStruct for a new stack
// with its pointer at the top.
u32 make_swap_task(Rig& r) {
    const u32 task = make_test_task(r);
    r.put32(task + TC_SPLOWER, kStack - 0x400);
    r.put32(task + TC_SPUPPER, kStack);
    r.put32(kSwapStruct, kNewLower);
    r.put32(kSwapStruct + 4, kNewUpper);
    r.put32(kSwapStruct + 8, kNewUpper);
    return task;
}

void check_swap_struct(Rig& r, u32 lower, u32 upper, u32 pointer) {
    CHECK_EQ(r.get32(kSwapStruct), lower);
    CHECK_EQ(r.get32(kSwapStruct + 4), upper);
    CHECK_EQ(r.get32(kSwapStruct + 8), pointer);
}

// StackSwap gives the task the new stack and returns on it; the struct then
// holds the old stack, with the pointer as the caller had it before the
// call. Called in supervisor mode it swaps A7 alike and leaves SR and USP.
void stack_swap_returns_on_the_new_stack() {
    Rig r;
    const u32 task = make_swap_task(r);
    r.cpu().a[0] = kSwapStruct;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::StackSwap), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kNewUpper);
    CHECK_EQ(r.get32(task + TC_SPLOWER), kNewLower);
    CHECK_EQ(r.get32(task + TC_SPUPPER), kNewUpper);
    check_swap_struct(r, kStack - 0x400, kStack, kStack);

    r.cpu().sr = 0x2004;
    r.cpu().usp = 0x5550;
    CHECK_EQ(r.exec(exec_lvo::StackSwap), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().sr, 0x2004u);
    CHECK_EQ(r.cpu().usp, 0x5550u);
    CHECK_EQ(r.get32(task + TC_SPLOWER), kStack - 0x400);
    CHECK_EQ(r.get32(task + TC_SPUPPER), kStack);
    check_swap_struct(r, kNewLower, kNewUpper, kNewUpper);
    CHECK(g_lines.empty());
}

// The same struct swaps there and back: what is pushed on the first stack
// is there to pop once the program is back on it.
void stack_swap_twice_puts_the_old_stack_back() {
    Rig r;
    const u32 task = make_swap_task(r);
    const u16 call = disp(exec_lvo::StackSwap);
    r.code(kCode, {
        0x2F3C, 0x1111, 0x1111,   // MOVE.L #$11111111,-(SP)
        0x41F9, 0x0000, 0x9200,   // LEA kSwapStruct,A0
        0x4EAE, call,             // JSR StackSwap(A6)
        0x2F3C, 0x2222, 0x2222,   // MOVE.L #$22222222,-(SP)
        0x240F,                   // MOVE.L SP,D2
        0x261F,                   // MOVE.L (SP)+,D3
        0x41F9, 0x0000, 0x9200,   // LEA kSwapStruct,A0
        0x4EAE, call,             // JSR StackSwap(A6)
        0x281F,                   // MOVE.L (SP)+,D4
        0x4EF8, 0x0400});         // JMP $400.w
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], kNewUpper - 4);
    CHECK_EQ(r.cpu().d[3], 0x22222222u);
    CHECK_EQ(r.cpu().d[4], 0x11111111u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get32(task + TC_SPLOWER), kStack - 0x400);
    CHECK_EQ(r.get32(task + TC_SPUPPER), kStack);
    check_swap_struct(r, kNewLower, kNewUpper, kNewUpper);
}

// exec checks no bounds, as the autodoc has it: a pointer outside them is
// swapped in all the same.
void stack_swap_takes_bounds_as_given() {
    Rig r;
    const u32 task = make_swap_task(r);
    r.put32(kSwapStruct + 8, kNewUpper + 0x100);
    r.cpu().a[0] = kSwapStruct;
    r.cpu().sr = 0;
    CHECK_EQ(r.exec(exec_lvo::StackSwap), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kNewUpper + 0x100);
    CHECK_EQ(r.get32(task + TC_SPUPPER), kNewUpper);
    check_swap_struct(r, kStack - 0x400, kStack, kStack);
}

// A struct that is none, or a stack pointer the caller could not push on,
// ends the run at the call as the 68000 would end it, with the task, the
// struct and the stack as they were.
void stack_swap_ends_at_a_bad_struct_or_pointer() {
    struct Case {
        u32 swap_struct;
        u32 pointer;
        ExitReason why;
    };
    for (const Case& c : {Case{0, kNewUpper, ExitReason::BusError},
                          Case{kSwapStruct + 1, kNewUpper, ExitReason::AddressError},
                          Case{0x40000000, kNewUpper, ExitReason::BusError},
                          Case{kSwapStruct, kNewUpper + 1, ExitReason::AddressError},
                          Case{kSwapStruct, 0x40000000, ExitReason::BusError}}) {
        Rig r;
        const u32 task = make_swap_task(r);
        r.put32(kSwapStruct + 8, c.pointer);
        r.cpu().a[0] = c.swap_struct;
        r.cpu().sr = 0;
        CHECK_EQ(r.exec(exec_lvo::StackSwap), c.why);
        CHECK_EQ(r.cpu().a[7], kStack - 4);
        CHECK_EQ(r.get32(task + TC_SPLOWER), kStack - 0x400);
        CHECK_EQ(r.get32(task + TC_SPUPPER), kStack);
        check_swap_struct(r, kNewLower, kNewUpper, c.pointer);
    }
}

void a_patched_stack_swap_is_called() {
    Rig r;
    const u32 task = make_swap_task(r);
    // MOVEQ #99,D0 ; RTS
    r.code(kSub, {0x7063, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::StackSwap;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    r.cpu().a[0] = kSwapStruct;
    CHECK_EQ(r.exec(exec_lvo::StackSwap), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 99u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get32(task + TC_SPUPPER), kStack);
    check_swap_struct(r, kNewLower, kNewUpper, kNewUpper);
}

// A task that names no trap handler is given the standard one.
void a_new_task_has_the_standard_trap_handler() {
    Rig r;
    const u32 child = kData;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(child + i, 0);
    }
    r.put32(child + TC_SPREG, kData + 0x1000);
    CHECK_EQ(g_exec.spawn(child, kCode, 0, false), child);
    CHECK_EQ(r.get32(child + TC_TRAPCODE), r.get32(r.base() + TaskTrapCode));
}

// let_run switches to a Ready task from a native that waits, Forbid or
// not; never to the caller or a task that is not Ready.
void let_run_switches_to_a_ready_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 main_task = make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK(!g_exec.let_run(main_task));
    CHECK(!g_exec.let_run(kData + 0x200));
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(g_exec.forbidden());
    CHECK(g_exec.let_run(child));
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].to, 1u);
    CHECK_EQ(g_exec.scheduler().current(), 1);
    // The child runs without the caller's Forbid.
    CHECK(!g_exec.forbidden());
    // A task in no 68000 code is not stopped.
    g_exec.stop_code_of(main_task);
    CHECK(!g_jit.stop_requested());
}

void only_calls_from_the_programs_code_are_recorded() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);

    // Code outside the program's seglist, a library's, keeps its blocks.
    r.cpu().d[0] = 24;
    r.cpu().d[1] = 0;
    CHECK_EQ(call_from_outside(r, exec_lvo::AllocMem), ExitReason::Halt);
    const u32 library_block = r.cpu().d[0];
    // So does anything taken while a library is being loaded.
    ExecTest::load_depth(g_exec) = 1;
    const u32 loading_block = program_alloc_mem(r, 24);
    ExecTest::load_depth(g_exec) = 0;
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);

    // A task outside any program records nothing either.
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    const u32 no_program = program_alloc_mem(r, 24);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);

    g_exec.raw_free(library_block, 24);
    g_exec.raw_free(loading_block, 24);
    g_exec.raw_free(no_program, 24);
    CHECK(r.chunks() == before);
}

void blocks_freed_another_way_are_not_freed_again() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    const u32 whole = program_alloc_mem(r, 64);
    const u32 part = program_alloc_mem(r, 64);
    r.cpu().d[0] = 32;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocVec), ExitReason::Halt);
    const u32 vec = r.cpu().d[0];
    CHECK_EQ(ExecTest::program_blocks(g_exec), 3u);

    r.cpu().a[1] = whole;
    r.cpu().d[0] = 64;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    // Freeing the tail of a block ends its record too: the rest is left.
    r.cpu().a[1] = part + 32;
    r.cpu().d[0] = 32;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    r.cpu().a[1] = vec;
    CHECK_EQ(r.exec(exec_lvo::FreeVec), ExitReason::Halt);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);

    // The part's block is allocated again by someone else's code.
    r.cpu().d[0] = 32;
    r.cpu().d[1] = 0;
    CHECK_EQ(call_from_outside(r, exec_lvo::AllocMem), ExitReason::Halt);
    const auto held = r.chunks();
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(r.chunks() == held);
    CHECK(!logged_containing("FreeMem of"));
}

void blocks_the_system_still_holds_are_kept() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);

    // A public port, a public semaphore, a node on a list a library keeps
    // and a task outside the program.
    const u32 port = program_alloc_mem(r, MP_SIZE + 16);
    r.put32(port + LN_NAME, r.str(kNames, "kept.port"));
    r.put8(port + LN_PRI, 0);
    r.put8(port + mp_Flags, PA_IGNORE);
    r.new_list(port + mp_MsgList);
    r.cpu().a[1] = port;
    CHECK_EQ(r.exec(exec_lvo::AddPort), ExitReason::Halt);
    const u32 sem = program_alloc_mem(r, SS_SIZE + 16);
    r.put32(sem + LN_NAME, r.str(kNames + 0x20, "kept.sem"));
    r.cpu().a[1] = sem;
    CHECK_EQ(r.exec(exec_lvo::AddSemaphore), ExitReason::Halt);
    const u32 list = kData + 0x600;
    r.new_list(list);
    CHECK(g_exec.add_kept_list(list, false));
    const u32 node = program_alloc_mem(r, 32);
    r.cpu().a[0] = list;
    r.cpu().a[1] = node + 8;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    const u32 chain = kData + 0x620;
    const u32 bnode = program_alloc_mem(r, 16);
    r.put32(bnode, 0);
    r.put32(chain, bnode >> 2);
    CHECK(g_exec.add_kept_list(chain, true));
    const u32 task_block = program_alloc_mem(r, TC_SIZE + 8);
    setup_child_task(r, task_block, kData + 0x3000, 0, "other", kNames + 0x40);
    CHECK_EQ(g_exec.spawn(task_block, 0x2000, 0, true), task_block);
    // The task belongs to no program, as one the Workbench starts.
    ExecTest::set_task_program(g_exec, 1, 0);
    // A message queued on the public port.
    const u32 message = program_alloc_mem(r, MN_SIZE);
    CHECK(g_exec.post_message(port, message));
    // A plain block goes.
    program_alloc_mem(r, 48);

    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(logged("exec: freed 1 blocks, 48 bytes, of an ended program; kept 6"));
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    r.cpu().a[1] = r.str(kNames + 0x60, "kept.port");
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], port);
}

void a_programs_tasks_share_its_blocks_until_the_last_ends() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    const u32 program = g_exec.begin_program(boot, seglist, true);
    CHECK(program != 0);
    const u32 child =
        setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "helper", kNames);
    CHECK_EQ(g_exec.spawn(child, 0x2000, 0, true), child);
    CHECK_EQ(ExecTest::task_program(g_exec, 1), program);
    program_alloc_mem(r, 64);

    // The helper still runs: the program's blocks stay.
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 1u);
    CHECK(r.chunks() != before);

    // Ending the helper, which is not the program, frees them with it.
    g_exec.request_rescue(Rescue::End, 1, child);
    g_exec.run_rescue();
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Free);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    CHECK(r.chunks() == before);
}

void ending_a_programs_task_from_the_monitor_frees_its_blocks() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    const u32 tool =
        setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "tool", kNames);
    CHECK_EQ(g_exec.spawn(tool, 0x2000, 0, true), tool);
    CHECK(g_exec.begin_program(tool, seglist, true) != 0);

    // The tool runs and asks for memory, then waits.
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().current(), 1);
    program_alloc_mem(r, 200);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 2u);

    g_exec.request_rescue(Rescue::End, 1, tool);
    g_exec.run_rescue();
    CHECK(logged("exec: removing tool"));
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Free);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    CHECK(r.chunks() == before);
}

// A command ended from the monitor leaves a timer request on its task,
// which goes on: the request is dropped before its memory is freed, so the
// timer never writes into a free block.
void an_ended_commands_device_requests_go_before_its_memory() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    TimerDevice timer;
    CHECK(timer.init(r.m, g_exec));
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    r.cpu().a[0] = port;
    r.cpu().d[0] = TR_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    r.cpu().a[0] = r.str(kNames + 0x100, "timer.device");
    r.cpu().d[0] = UNIT_MICROHZ;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    r.put16(req + io_Command, TR_ADDREQUEST);
    r.put32(req + TR_TIME, 0);
    r.put32(req + TR_TIME + 4, 1000);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK(timer.has_pending());

    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(!timer.has_pending());
    host.now_us = 5000;
    g_exec.expire_timers();
    CHECK(!logged("exec: memory list is corrupt"));
    CHECK(r.chunks() == before);
}

// A command that ends by itself leaves its device requests as they were.
void a_command_that_ends_by_itself_keeps_its_requests() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    TimerDevice timer;
    CHECK(timer.init(r.m, g_exec));
    const u32 seglist = program_segment(r);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    r.cpu().a[0] = port;
    r.cpu().d[0] = TR_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    r.cpu().a[0] = r.str(kNames + 0x100, "timer.device");
    r.cpu().d[0] = UNIT_MICROHZ;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    r.put16(req + io_Command, TR_ADDREQUEST);
    r.put32(req + TR_TIME, 0);
    r.put32(req + TR_TIME + 4, 1000);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    g_exec.end_program(boot);
    CHECK(timer.has_pending());
    host.now_us = 5000;
    g_exec.expire_timers();
    CHECK_EQ(g_exec.get_message(port), req);
}

struct Keep {
    u32 addr = 0;
    u32 calls = 0;
};

void keep_one(void* ctx) {
    Keep& k = *static_cast<Keep*>(ctx);
    ++k.calls;
    g_exec.keep_block_at(k.addr);
}

// A library that still uses a block a program gave it keeps it through a
// keeper, as dos keeps a NotifyRequest it watches for.
void a_keeper_keeps_what_a_library_still_uses() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    Keep keep;
    CHECK(g_exec.add_program_keeper(&keep_one, &keep));
    CHECK(g_exec.add_program_keeper(&keep_one, &keep));
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    const u32 watched = program_alloc_mem(r, 64);
    keep.addr = watched + 16;
    program_alloc_mem(r, 32);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(keep.calls, 1u);
    CHECK(logged("exec: freed 1 blocks, 32 bytes, of an ended program; kept 1"));
}

struct Released {
    std::vector<u32> addrs;
};

void note_release(void* ctx, u32 addr) {
    static_cast<Released*>(ctx)->addrs.push_back(addr);
    g_exec.raw_free(addr, 40);
}

void a_librarys_object_goes_back_through_its_own_release() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    Released released;
    const u8 id = g_exec.add_program_releaser(&note_release, &released);
    CHECK(id != 0);
    CHECK_EQ(g_exec.add_program_releaser(&note_release, &released), id);
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);

    // As a library's native, called from the program's code, makes one.
    const u32 object = g_exec.raw_alloc(40, 0);
    r.put32(kStack - 4, 0x1804);
    r.cpu().a[7] = kStack - 4;
    g_exec.claim_for_program(object, 40, id);
    // Called from elsewhere it is not the program's.
    r.put32(kStack - 4, 0x3004);
    const u32 other = g_exec.raw_alloc(40, 0);
    g_exec.claim_for_program(other, 40, id);
    r.cpu().a[7] = kStack;
    CHECK_EQ(ExecTest::program_blocks(g_exec), 1u);

    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK(released.addrs == std::vector<u32>{object});
    g_exec.raw_free(other, 40);
    CHECK(r.chunks() == before);
}

void blocks_there_is_no_memory_to_record_stay() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 seglist = program_segment(r);
    const auto before = r.chunks();
    CHECK(g_exec.begin_program(boot, seglist, true) != 0);
    r.put32(kStack - 4, 0x1804);
    r.cpu().a[7] = kStack - 4;
    std::vector<u32> blocks;
    auto claim = [&] {
        blocks.push_back(g_exec.raw_alloc(8, 0));
        CHECK(blocks.back() != 0);
        g_exec.claim_for_program(blocks.back(), 8);
    };
    // The record grows with the blocks there are.
    while (blocks.size() < 3000) {
        claim();
    }
    CHECK_EQ(ExecTest::program_blocks(g_exec), 3000u);
    {
        const FailingMemory none(0);
        g_lines.clear();
        while (g_lines.empty()) {
            claim();
            CHECK(blocks.size() < 100000);
        }
        claim();
        CHECK_EQ(g_lines.size(), 1u);
        CHECK(logged("exec: no memory to record a program's blocks"));
    }
    r.cpu().a[7] = kStack;
    CHECK_EQ(ExecTest::program_blocks(g_exec), static_cast<u32>(blocks.size()) - 2);
    end_boot_code_from_the_monitor(r, boot);
    g_exec.end_program(boot);
    CHECK_EQ(ExecTest::program_blocks(g_exec), 0u);
    // The two past the record stay allocated, the rest are free.
    g_exec.raw_free(blocks.back(), 8);
    blocks.pop_back();
    g_exec.raw_free(blocks.back(), 8);
    CHECK(r.chunks() == before);
}

void body_never_runs(void*) {}

struct EndAsked {
    std::vector<u32> tasks;
};

bool take_end(void* ctx, u32 task) {
    static_cast<EndAsked*>(ctx)->tasks.push_back(task);
    return true;
}

void ending_a_shell_stops_its_command_and_keeps_the_shell() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    const u32 shell =
        setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "shell", kNames);
    CHECK_EQ(g_exec.spawn_native(shell, &body_never_runs, nullptr, 0, true), shell);

    // At its prompt it runs no 68000 code: nothing to end.
    g_exec.request_rescue(Rescue::End, 1, shell);
    g_exec.run_rescue();
    CHECK(logged("exec: cannot end shell"));
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Ready);

    // Its owner may take the End as EndCLI; the task ends by itself then.
    EndAsked asked;
    g_exec.set_end_hook(&take_end, &asked);
    g_exec.request_rescue(Rescue::End, 1, shell);
    g_exec.run_rescue();
    g_exec.set_end_hook(nullptr, nullptr);
    CHECK(asked.tasks == std::vector<u32>{shell});
    CHECK(logged("exec: closing shell"));
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Ready);
    CHECK(host.destroyed.empty());

    // Its command waits for a signal.
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().current(), 1);
    r.cpu().d[0] = 1u << 20;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Waiting);
    ExecTest::set_task_run_depth(g_exec, 1, 1);

    g_exec.request_rescue(Rescue::End, 1, shell);
    g_exec.run_rescue();
    CHECK(logged("exec: ending shell"));
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Ready);
    CHECK(ExecTest::task_stop(g_exec, 1));
    CHECK(ExecTest::task_exit(g_exec, 1) == ExitReason::Stopped);
    CHECK_EQ(r.get8(shell + TC_STATE), TS_READY);
    CHECK(r.walk(r.base() + TaskReady) == std::vector<u32>{shell});
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK(host.destroyed.empty());
    (void)boot;
}

void a_semaphore_wait_without_memory_ends_the_run() {
    // Waiter array full on a single semaphore.
    {
        Rig r;
        FakeHostState host{};
        g_exec.set_task_host(make_fake_host(host));
        make_test_task(r, kData);
        const u32 other = setup_child_task(r, kData + 0x100, kData + 0x2000, 1, "other", kNames);
        const u32 sem = kData + 0x300;
        for (u32 i = 0; i < SS_SIZE; ++i) {
            r.put8(sem + i, 0);
        }
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);

        r.cpu().a[1] = other;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);

        // Wait on other to switch back to boot.
        r.cpu().d[0] = 0x0010;
        CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);

        // With no memory for the wait, the task that would queue is told.
        const FailingMemory none(0);
        g_lines.clear();
        r.cpu().a[0] = sem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Unimplemented);
        CHECK(logged("exec: no memory to wait for a semaphore"));
        CHECK(FailingMemory::refused() > 0);
        CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);
        CHECK((r.walk(r.base() + TaskWait) == std::vector<u32>{other}));
    }
}

void clear_slice_on_poll(void* ctx) {
    static_cast<FakeHostState*>(ctx)->slice_over = false;
}

void slice_end_calls_task_host_poll() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Run with slice_over true: poll runs at slice end and switches to child.
    host.slice_over = true;
    host.on_poll = clear_slice_on_poll;
    host.on_poll_ctx = &host;
    r.code(kCode, {0x4E71, 0x4EF8, 0x0400});  // NOP ; JMP $400.w
    g_jit.flush();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(host.poll_calls, 1u);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 0u);
    CHECK_EQ(host.switches[0].to, 1u);
}

void end_child_tasks_removes_reaps_and_clears_sem_waiters() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 sem = kData + 0x300;
    for (u32 i = 0; i < SS_SIZE; ++i) {
        r.put8(sem + i, 0);
    }
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

    const u32 c1 = setup_child_task(r, kData + 0x100, kData + 0x2000, -1, "child.ready", kNames);
    r.cpu().a[1] = c1;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Higher-priority c2 runs immediately and blocks on sem held by boot.
    const u32 c2 =
        setup_child_task(r, kData + 0x200, kData + 0x3000, 2, "child.wait", kNames + 0x20);
    r.cpu().a[1] = c2;
    r.cpu().a[2] = 0x2100;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().current(), 0);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 1u);

    g_lines.clear();
    g_exec.end_child_tasks();

    CHECK(logged("exec: ended task child.ready"));
    CHECK(logged("exec: ended task child.wait"));
    CHECK_EQ(g_exec.scheduler().active_count(), 1u);
    CHECK_EQ(host.destroyed.size(), 2u);
    CHECK(r.walk(r.base() + TaskReady).empty());
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0u);

    // Releasing sem returns it to free (-1 / 0xFFFF).
    r.cpu().a[0] = sem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(sem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(sem + SS_QUEUECOUNT), 0xFFFFu);
    CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
}

void reset_nest_counts_clears_forbid_and_disable() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 1u);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0u);

    // Tamper with guest Task nest counts: host copy must still govern switches.
    r.put8(boot + TC_TDNESTCNT, 0xFF);
    r.put8(boot + TC_IDNESTCNT, 0xFF);

    g_exec.reset_nest_counts();
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(boot + TC_TDNESTCNT), 0xFFu);
    CHECK_EQ(r.get8(boot + TC_IDNESTCNT), 0xFFu);

    const u32 hi = setup_child_task(r, kData + 0x100, kData + 0x2000, 3, "hi", kNames);
    r.cpu().a[1] = hi;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].to, 1u);
}

void end_tasks_of_ends_only_the_parents_tree_and_keeps_detached_tasks() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 a = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "a", kNames);
    const u32 b = setup_child_task(r, kData + 0x200, kData + 0x3000, 0, "b", kNames + 0x20);
    const u32 g = setup_child_task(r, kData + 0x300, kData + 0x4000, 0, "g", kNames + 0x40);
    const u32 d = setup_child_task(r, kData + 0x800, kData + 0x5000, 0, "d", kNames + 0x60);
    const u32 o = setup_child_task(r, kData + 0x900, kData + 0x6000, 0, "o", kNames + 0x80);
    const u32 children[] = {a, b, g, d, o};
    const u32 stacks[] = {kData + 0x2000, kData + 0x3000, kData + 0x4000, kData + 0x5000,
                          kData + 0x6000};
    for (u32 i = 0; i < 5; ++i) {
        r.cpu().a[1] = children[i];
        r.cpu().a[2] = stacks[i];
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
        CHECK_EQ(ExecTest::task_parent(g_exec, static_cast<u32>(g_exec.scheduler().find(
                                                   children[i]))),
                 boot);
    }

    // b and g are a's and b's children; o belongs to the detached d.
    ExecTest::set_task_parent(g_exec, 2, a);
    ExecTest::set_task_parent(g_exec, 3, b);
    ExecTest::set_task_detached(g_exec, 4, true);
    ExecTest::set_task_parent(g_exec, 5, d);

    g_lines.clear();
    g_exec.end_tasks_of(boot);

    CHECK(logged("exec: ended task a"));
    CHECK(logged("exec: ended task b"));
    CHECK(logged("exec: ended task g"));
    CHECK(!logged("exec: ended task d"));
    CHECK(!logged("exec: ended task o"));
    CHECK(g_exec.scheduler().find(a) < 0);
    CHECK(g_exec.scheduler().find(b) < 0);
    CHECK(g_exec.scheduler().find(g) < 0);
    CHECK(g_exec.scheduler().find(d) >= 0);
    CHECK(g_exec.scheduler().find(o) >= 0);
    CHECK_EQ(r.get8(a + TC_STATE), TS_REMOVED);
    CHECK_EQ(r.get8(b + TC_STATE), TS_REMOVED);
    CHECK_EQ(r.get8(g + TC_STATE), TS_REMOVED);
    CHECK_EQ(r.get8(d + TC_STATE), TS_READY);
    CHECK_EQ(r.get8(o + TC_STATE), TS_READY);
    CHECK_EQ(host.destroyed.size(), 3u);
}

void reset_task_state_restores_a_non_running_task_only() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    const i32 id = g_exec.scheduler().find(child);
    CHECK(id > 0);

    r.put8(child + TC_TDNESTCNT, 0x10);
    r.put8(child + TC_IDNESTCNT, 0x11);
    r.put32(child + TC_SIGRECVD, 0xFFFF);
    r.put32(child + TC_SIGALLOC, 0);
    ExecTest::set_task_nests(g_exec, static_cast<u32>(id), 0x10, 0x11);
    r.put32(boot + TC_SIGRECVD, 0x1234);
    r.put32(boot + TC_SIGALLOC, 0x00010000);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    const u32 td = r.get8(r.base() + TDNestCnt);
    const u32 id_nest = r.get8(r.base() + IDNestCnt);

    g_exec.reset_task_state(child);
    CHECK_EQ(r.get8(child + TC_TDNESTCNT), 0xFFu);
    CHECK_EQ(r.get8(child + TC_IDNESTCNT), 0xFFu);
    CHECK_EQ(r.get32(child + TC_SIGRECVD), 0u);
    CHECK_EQ(r.get32(child + TC_SIGALLOC), 0x0000FFFFu);
    CHECK_EQ(ExecTest::task_td_nest(g_exec, static_cast<u32>(id)), 0xFFu);
    CHECK_EQ(ExecTest::task_id_nest(g_exec, static_cast<u32>(id)), 0xFFu);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), td);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), id_nest);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0x1234u);
    CHECK_EQ(r.get32(boot + TC_SIGALLOC), 0x00010000u);

    g_exec.reset_task_state(boot);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(r.base() + IDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(boot + TC_TDNESTCNT), 0xFFu);
    CHECK_EQ(r.get8(boot + TC_IDNESTCNT), 0xFFu);
    CHECK_EQ(r.get32(boot + TC_SIGRECVD), 0u);
    CHECK_EQ(r.get32(boot + TC_SIGALLOC), 0x0000FFFFu);
}

// Nested runs stop two levels short of the call depth limit, leaving room
// for the innermost program's own calls into 68000 code.
void enter_nested_run_stops_at_the_call_depth_limit() {
    Rig r;
    for (u32 i = 0; i < 10; ++i) {
        CHECK(g_exec.enter_nested_run());
    }
    g_lines.clear();
    CHECK(!g_exec.enter_nested_run());
    CHECK(logged("exec: calls into 68000 code nested too deep"));
    g_exec.leave_nested_run();
    CHECK(g_exec.enter_nested_run());
    for (u32 i = 0; i < 10; ++i) {
        g_exec.leave_nested_run();
    }
    CHECK(g_exec.enter_nested_run());
    g_exec.leave_nested_run();
}

// Short of host stack, nested runs are refused however few there are.
void nested_runs_stop_when_the_host_stack_runs_short() {
    Rig r;
    g_jit.set_stack_probe(probe_stack, nullptr);
    g_stack_left = m68k::Jit::kNestedRunStackBytes;
    CHECK(g_exec.enter_nested_run());
    g_exec.leave_nested_run();
    g_stack_left = m68k::Jit::kNestedRunStackBytes - 1;
    g_lines.clear();
    CHECK(!g_exec.enter_nested_run());
    CHECK(logged("exec: calls into 68000 code nested too deep for the host stack"));

    // exec's own calls into 68000 code end the run the same way.
    r.code(kSub, {0x16C0, 0x4E75});  // MOVE.B D0,(A3)+ ; RTS
    r.cpu().a[0] = r.str(kData, "x");
    r.cpu().a[2] = kSub;
    r.cpu().a[3] = kData + 0x400;
    g_lines.clear();
    CHECK_EQ(r.exec(exec_lvo::RawDoFmt), ExitReason::Unimplemented);
    CHECK(logged("exec: calls into 68000 code nested too deep for the host stack"));
    g_jit.set_stack_probe(nullptr, nullptr);
    CHECK(g_exec.enter_nested_run());
    g_exec.leave_nested_run();
}

void timer_requests_of_a_removed_task_are_dropped() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    TimerDevice timer;
    CHECK(timer.init(r.m, g_exec));

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    r.cpu().a[0] = port;
    r.cpu().d[0] = TR_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    r.cpu().a[0] = r.str(kNames + 0x100, "timer.device");
    r.cpu().d[0] = UNIT_MICROHZ;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);

    // The child issues the request: BeginIO stores the task exec reports.
    g_exec.set_this_task(child);
    r.put16(req + io_Command, TR_ADDREQUEST);
    r.put32(req + TR_TIME, 0);
    r.put32(req + TR_TIME + 4, 1000);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK(timer.has_pending());
    CHECK_EQ(timer.queue().entry(0).task, child);
    g_exec.set_this_task(boot);

    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);

    CHECK(!timer.has_pending());
    CHECK_EQ(r.get8(req + LN_TYPE), NT_MESSAGE);
    host.now_us = 5000;
    g_exec.expire_timers();
    CHECK_EQ(r.get8(req + LN_TYPE), NT_MESSAGE);
    CHECK_EQ(g_exec.get_message(port), 0u);
}

struct HookProbe {
    u32 expired = 0;
    u64 last_now = 0;
    bool pending = false;
    u32 dropped_task = 0;
};

void probe_expire(void* ctx, u64 now_us) {
    HookProbe& p = *static_cast<HookProbe*>(ctx);
    ++p.expired;
    p.last_now = now_us;
}

bool probe_pending(void* ctx) {
    return static_cast<HookProbe*>(ctx)->pending;
}

void probe_drop(void* ctx, u32 task) {
    static_cast<HookProbe*>(ctx)->dropped_task = task;
}

void every_registered_timer_hook_runs() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    HookProbe probes[Exec::kMaxTimerHooks + 1]{};
    for (u32 i = 0; i < Exec::kMaxTimerHooks; ++i) {
        CHECK(g_exec.add_timer_hook(TimerHook{probe_expire, probe_pending, &probes[i]}));
    }
    HookProbe& overflow = probes[Exec::kMaxTimerHooks];
    CHECK(!g_exec.add_timer_hook(TimerHook{probe_expire, probe_pending, &overflow}));
    // Registering a context again replaces its hook instead of taking a slot.
    CHECK(g_exec.set_timer_hook(TimerHook{probe_expire, probe_pending, &probes[1]}));

    host.now_us = 7000;
    g_exec.expire_timers();
    for (u32 i = 0; i < Exec::kMaxTimerHooks; ++i) {
        CHECK_EQ(probes[i].expired, 1u);
        CHECK_EQ(probes[i].last_now, 7000u);
    }
    CHECK_EQ(overflow.expired, 0u);

    CHECK(!g_exec.has_pending_timers());
    probes[Exec::kMaxTimerHooks - 1].pending = true;
    CHECK(g_exec.has_pending_timers());
}

struct DeadlineProbe {
    FakeHostState* host = nullptr;
    u64 first = 0;
    u32 calls = 0;
};

bool probe_deadline_idle(void* ctx) {
    DeadlineProbe& p = *static_cast<DeadlineProbe*>(ctx);
    if (p.calls++ == 0) {
        p.first = g_exec.next_deadline_us();
    }
    p.host->now_us += 1000;
    return false;
}

// The earliest deadline a device and a sleeping task wait for is the
// smaller of the two, and none is left once both have passed.
void next_deadline_takes_sleepers_and_timer_requests() {
    Rig r;
    FakeHostState host{};
    DeadlineProbe probe{&host, 0, 0};
    host.on_idle = probe_deadline_idle;
    host.on_idle_ctx = &probe;
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    TimerDevice timer;
    CHECK(timer.init(r.m, g_exec));

    CHECK_EQ(g_exec.next_deadline_us(), ~u64{0});
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    r.cpu().a[0] = port;
    r.cpu().d[0] = TR_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    r.cpu().a[0] = r.str(kNames + 0x100, "timer.device");
    r.cpu().d[0] = UNIT_MICROHZ;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    r.put16(req + io_Command, TR_ADDREQUEST);
    r.put32(req + TR_TIME, 0);
    r.put32(req + TR_TIME + 4, 4000);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK_EQ(g_exec.next_deadline_us(), 4000u);

    r.cpu().exit = ExitReason::None;
    g_exec.sleep_us(5000);
    CHECK_EQ(probe.first, 4000u);
    CHECK_EQ(g_exec.next_deadline_us(), ~u64{0});
}

void every_registered_drop_hook_sees_a_removed_task() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    HookProbe first{};
    HookProbe second{};
    CHECK(g_exec.add_timer_drop_hook(probe_drop, &first));
    CHECK(g_exec.set_timer_drop_hook(probe_drop, &second));
    CHECK(g_exec.set_timer_drop_hook(probe_drop, &second));

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(first.dropped_task, child);
    CHECK_EQ(second.dropped_task, child);
}

void yield_in_native_and_per_task_state() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);

    // No other task Ready -> yield_in_native returns false.
    CHECK(!g_exec.yield_in_native());

    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Corrupt guest nest counts on child and boot; host copies must be used.
    r.put8(boot + TC_TDNESTCNT, 0x12);
    r.put8(child + TC_TDNESTCNT, 0x34);
    ExecTest::load_depth(g_exec) = 2;

    // Forbid blocks yield_in_native.
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);

    CHECK(g_exec.yield_in_native());
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].from, 0u);
    CHECK_EQ(host.switches[0].to, 1u);
    CHECK_EQ(ExecTest::task_load_depth(g_exec, 0), 2u);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
}

// A program may permit with an instruction of its own, which calls no native:
// the switch a task is owed still happens there, not when the chain of blocks
// ends by itself.
void an_inline_permit_lets_the_waiting_task_run_at_once() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    // SUBQ.B #1,TDNestCnt(A6) ; MOVEQ #99,D0 ; loop: DBF D0,loop ; JMP $400.w
    r.code(kCode, {0x532E, static_cast<u16>(TDNestCnt), 0x7063, 0x51C8, 0xFFFE, 0x4EF8, 0x0400});
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 1, "child", kNames);
    r.code(0x2000, {0x4EF8, 0x0400});  // JMP $400.w
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // Forbidden once more than the program permits, to translate it all.
    g_jit.flush();
    r.put8(r.base() + TDNestCnt, 1);
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(host.switches.size(), 0u);

    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].to, 1u);
    // The first task left after the block that permitted, which counts once.
    CpuState left;
    const char* native = nullptr;
    CHECK(g_exec.task_context(0, left, native));
    CHECK_EQ(left.d[0], 98u);
    g_exec.set_task_host(TaskHost{});
}

// A time slice may end while the program disables with an instruction of its
// own: the poll and the preemption it is owed come where it enables again, not
// with a later tick.
void an_inline_enable_serves_the_slice_end_owed_at_once() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    r.code(0x2000, {0x4EF8, 0x0400});  // JMP $400.w
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

    // SUBQ.B #1,IDNestCnt(A6) ; MOVEQ #99,D0 ; loop: DBF D0,loop ; JMP $400.w
    r.code(kCode, {0x532E, static_cast<u16>(IDNestCnt), 0x7063, 0x51C8, 0xFFFE, 0x4EF8, 0x0400});
    g_jit.flush();
    // Disabled once more than the program enables, to translate it all.
    r.put8(r.base() + IDNestCnt, 1);
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);

    host.slice_over = true;
    host.on_poll = clear_slice_on_poll;
    host.on_poll_ctx = &host;
    r.put8(r.base() + IDNestCnt, 0);
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(host.poll_calls, 1u);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].to, 1u);
    // The first task left after the block that enabled, which counts once.
    CpuState left;
    const char* native = nullptr;
    CHECK(g_exec.task_context(0, left, native));
    CHECK_EQ(left.d[0], 98u);
    g_exec.set_task_host(TaskHost{});
}

// --- the watch on a Forbid that keeps a pressed gadget from its input --------

struct ForbidWatchFake {
    bool gadget = true;
    bool input = true;
    u32 asked = 0;
};
ForbidWatchFake g_watch;

bool fake_gadget_pressed(void*, u32 task) {
    g_watch.asked = task;
    return g_watch.gadget;
}

bool fake_input_waiting(void*) {
    return g_watch.input;
}

// A timer that is always due keeps the scheduler polling at the end of a
// slice, as the system's many tasks do.
bool always_pending(void*) {
    return true;
}

constexpr u64 kWatchUs = 2000000;
const char* const kBrokenLine = "exec: Forbid of spinner broken: gadget press waiting for input";

// The task "spinner" under Forbid at the end of every slice, the clock at
// 1000 us and all three conditions met.
u32 forbid_watch_rig(Rig& r, FakeHostState& host) {
    g_watch = ForbidWatchFake{};
    host.slice_over = true;
    host.now_us = 1000;
    g_exec.set_task_host(make_fake_host(host));
    g_exec.set_forbid_watch(ForbidWatch{fake_gadget_pressed, fake_input_waiting, nullptr});
    CHECK(g_exec.add_timer_hook(TimerHook{[](void*, u64) {}, always_pending, nullptr}));
    const u32 task = make_test_task(r, kData);
    r.put32(task + LN_NAME, r.str(kNames + 0x80, "spinner"));
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    host.poll_calls = 0;
    return task;
}

void slice_end_after(Rig&, FakeHostState& host, u64 us) {
    host.now_us += us;
    ExecTest::preempt(g_exec);
}

void forbid_watch_ends_a_forbid_only_with_all_three() {
    Rig r;
    FakeHostState host{};
    const u32 task = forbid_watch_rig(r, host);

    slice_end_after(r, host, 0);  // the clock starts
    slice_end_after(r, host, kWatchUs);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);
    CHECK_EQ(host.poll_calls, 0u);
    CHECK(!logged(kBrokenLine));

    slice_end_after(r, host, 1);
    CHECK_EQ(g_watch.asked, task);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(task + TC_TDNESTCNT), 0xFFu);
    CHECK_EQ(ExecTest::task_td_nest(g_exec, 0), 0xFFu);
    CHECK_EQ(host.poll_calls, 1u);
    CHECK(logged(kBrokenLine));
    g_exec.set_task_host(TaskHost{});
}

// A task holding Forbid keeps the poll out, but its slice ends still call
// the host's forbidden poll, which plays the sound on; without a slice end
// nothing is called, and after Permit the poll comes back in its place.
u32 forbidden_polls = 0;
void count_forbidden_poll(void*) { ++forbidden_polls; }

void a_forbid_leaves_the_forbidden_poll_its_slice_ends() {
    Rig r;
    FakeHostState host{};
    forbidden_polls = 0;
    TaskHost fake = make_fake_host(host);
    fake.forbidden_poll = count_forbidden_poll;
    g_exec.set_task_host(fake);
    CHECK(g_exec.add_timer_hook(TimerHook{[](void*, u64) {}, always_pending, nullptr}));
    make_test_task(r, kData);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    host.poll_calls = 0;

    ExecTest::preempt(g_exec);
    CHECK_EQ(forbidden_polls, 0u);
    host.slice_over = true;
    ExecTest::preempt(g_exec);
    ExecTest::preempt(g_exec);
    CHECK_EQ(forbidden_polls, 2u);
    CHECK_EQ(host.poll_calls, 0u);

    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    const u32 after_permit = forbidden_polls;
    const u32 polls = host.poll_calls;
    ExecTest::preempt(g_exec);
    CHECK_EQ(forbidden_polls, after_permit);
    CHECK_EQ(host.poll_calls, polls + 1);
    g_exec.set_task_host(TaskHost{});
}

// A demo that holds Forbid with no gadget pressed, or with no input
// waiting, or one that has not held it long enough, keeps it.
void forbid_watch_leaves_a_forbid_missing_any_condition() {
    for (u32 missing = 0; missing < 3; ++missing) {
        Rig r;
        FakeHostState host{};
        forbid_watch_rig(r, host);
        g_watch.gadget = missing != 0;
        g_watch.input = missing != 1;
        const u64 step = missing == 2 ? kWatchUs / 4 : kWatchUs;
        slice_end_after(r, host, 0);
        for (u32 i = 0; i < 4; ++i) {
            slice_end_after(r, host, step);
            if (missing == 2) {
                // Permit and Forbid again, as code between two slice ends.
                CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
                CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
            }
        }
        CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);
        CHECK(!logged(kBrokenLine));
        g_exec.set_task_host(TaskHost{});
    }
}

bool signal_on_idle(void* ctx) {
    g_exec.signal_task(*static_cast<u32*>(ctx), 0x0010);
    return true;
}

// A Permit that ends the Forbid, and a Wait, which leaves it while the task
// waits, start the clock again.
void forbid_watch_clock_restarts_after_permit_and_wait() {
    Rig r;
    FakeHostState host{};
    u32 task = forbid_watch_rig(r, host);

    slice_end_after(r, host, 0);
    slice_end_after(r, host, kWatchUs - 1000);
    // The clock starts again at the end of the Forbid's run.
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    slice_end_after(r, host, kWatchUs);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);

    host.on_idle = signal_on_idle;
    host.on_idle_ctx = &task;
    r.cpu().d[0] = 0x0010;
    CHECK_EQ(r.exec(exec_lvo::Wait), ExitReason::Halt);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);
    slice_end_after(r, host, kWatchUs);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0u);
    CHECK(!logged(kBrokenLine));

    slice_end_after(r, host, 1);
    CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    CHECK(logged(kBrokenLine));
    g_exec.set_task_host(TaskHost{});
}

// The same task stuck again is let go again, but logged once.
void forbid_watch_logs_once_per_task() {
    Rig r;
    FakeHostState host{};
    forbid_watch_rig(r, host);
    for (u32 round = 0; round < 2; ++round) {
        if (round != 0) {
            CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
        }
        slice_end_after(r, host, 0);
        slice_end_after(r, host, kWatchUs + 1);
        CHECK_EQ(r.get8(r.base() + TDNestCnt), 0xFFu);
    }
    u32 lines = 0;
    for (const std::string& line : g_lines) {
        lines += line == kBrokenLine ? 1 : 0;
    }
    CHECK_EQ(lines, 1u);
    g_exec.set_task_host(TaskHost{});
}

// No 68000 block ends in a native's work that only yields, and every other task
// may be waiting: the yield is where the devices are polled once the time slice
// has ended, and what the poll wakes runs from the same yield.
void a_yield_at_the_end_of_a_slice_polls_the_devices() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(host.poll_calls, 0u);

    host.slice_over = true;
    // Not where this task keeps the others from running.
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    ExecTest::switch_hold(g_exec) = 1;
    CHECK(!g_exec.yield_in_native());
    ExecTest::switch_hold(g_exec) = 0;
    CHECK_EQ(host.poll_calls, 0u);

    // A yield the poll itself makes does not poll again.
    host.on_poll = [](void*) { CHECK(!g_exec.yield_in_native()); };
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(host.poll_calls, 1u);

    // As a poll that signals a waiting task.
    static u32 woken;
    woken = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "woken", kNames);
    host.on_poll = [](void*) {
        CHECK_EQ(g_exec.spawn_native(woken, [](void*) {}, nullptr, 0, false), woken);
    };
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(host.poll_calls, 2u);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK_EQ(host.switches[0].to, 1u);
    g_exec.set_task_host(TaskHost{});
}

// An End of the running task that a yield's poll takes ends its run there, for
// the native's own work to see.
void an_end_taken_by_a_yields_poll_ends_the_run_at_once() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    static u32 boot;
    boot = make_test_task(r, kData);
    host.on_poll = [](void*) {
        g_exec.request_rescue(Rescue::End, 0, boot);
        g_exec.run_rescue();
    };
    static bool ended;
    ended = false;
    host.slice_over = true;
    const u16 work = g_jit.add_native(
        [](void*, Machine& m) {
            (void)g_exec.yield_in_native();
            ended = m.cpu.exit == ExitReason::Stopped;
        },
        nullptr, "work");
    r.code(kCode, {static_cast<u16>(0xA000 | work), 0x4EF8, 0x0400});  // work ; JMP $400.w
    g_jit.flush();
    CHECK_EQ(r.go(kCode), ExitReason::Stopped);
    CHECK_EQ(host.poll_calls, 1u);
    CHECK(ended);
    r.cpu().exit = ExitReason::None;
    g_exec.set_task_host(TaskHost{});
}

void task_info_reports_the_occupying_slots_only() {
    Rig r;
    const u32 boot = make_test_task(r, kData);
    r.put32(boot + LN_NAME, r.str(kNames, "boot"));
    const u32 child =
        setup_child_task(r, kData + 0x100, kData + 0x2000, 3, "child", kNames + 0x20);
    CHECK_EQ(g_exec.spawn(child, 0x2000, 0, false), child);

    TaskInfo info;
    CHECK(g_exec.task_info(0, info));
    CHECK_EQ(info.task_addr, boot);
    CHECK(std::strcmp(info.name, "boot") == 0);
    CHECK(info.state == TaskState::Running);
    CHECK_EQ(info.priority, 0);
    CHECK(!info.forbid);
    CHECK(!info.disable);
    CHECK_EQ(info.core, 0);
    CHECK_EQ(info.last_core, 0);

    CHECK(g_exec.task_info(1, info));
    CHECK_EQ(info.task_addr, child);
    CHECK(std::strcmp(info.name, "child") == 0);
    CHECK(info.state == TaskState::Ready);
    CHECK_EQ(info.priority, 3);
    // It never ran.
    CHECK_EQ(info.core, -1);
    CHECK_EQ(info.last_core, -1);

    // With one processor there is none to take out of use.
    CHECK_EQ(g_exec.cores(), 1u);
    g_exec.request_rescue(Rescue::OneCore, 0, 0);
    g_exec.run_rescue();
    CHECK(!g_exec.one_core());
    CHECK(!logged_containing("tasks run on"));

    // Free slots and slots past the table have nothing to report.
    CHECK(!g_exec.task_info(2, info));
    CHECK(!g_exec.task_info(100000, info));

    // The running task's Forbid and Disable come from ExecBase.
    ExecTest::set_task_nests(g_exec, 0, 0xFF, 0xFF);
    ExecTest::set_task_nests(g_exec, 1, 0xFF, 0xFF);
    r.put8(r.base() + TDNestCnt, 0);
    r.put8(r.base() + IDNestCnt, 2);
    CHECK(g_exec.task_info(0, info));
    CHECK(info.forbid);
    CHECK(info.disable);

    // The others come from the counters saved with the task.
    r.put8(r.base() + TDNestCnt, 0xFF);
    r.put8(r.base() + IDNestCnt, 0xFF);
    ExecTest::set_task_nests(g_exec, 1, 1, 0xFF);
    CHECK(g_exec.task_info(1, info));
    CHECK(info.forbid);
    CHECK(!info.disable);
    CHECK(g_exec.task_info(0, info));
    CHECK(!info.forbid);
    CHECK(!info.disable);

    // The registers are the live ones of the running task and the saved
    // ones of another.
    r.cpu().d[3] = 0x1234;
    CpuState registers;
    const char* native = "unset";
    CHECK(g_exec.task_context(0, registers, native));
    CHECK_EQ(registers.d[3], 0x1234u);
    CHECK(native == nullptr);
    CHECK(g_exec.task_context(1, registers, native));
    CHECK_EQ(registers.pc, 0x2000u);
    CHECK(!g_exec.task_context(2, registers, native));

    // A name out of reach is empty and leaves the interrupted CPU alone.
    const ExitReason exit = r.cpu().exit;
    r.put32(child + LN_NAME, kTestGuestBytes);
    CHECK(g_exec.task_info(1, info));
    CHECK_EQ(info.name[0], '\0');
    CHECK(r.cpu().exit == exit);
}

// --- the monitor's requests ----------------------------------------------

struct Resumer {
    u32 task = 0;
};

bool resume_when_idle(void* ctx) {
    g_exec.request_rescue(Rescue::Resume, 0, static_cast<Resumer*>(ctx)->task);
    g_exec.run_rescue();
    return true;
}

void a_task_holding_forbid_is_suspended_and_resumed() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    CHECK_EQ(g_exec.spawn(child, 0x2000, 0, false), child);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);

    // A request naming another task in the slot does nothing.
    g_exec.request_rescue(Rescue::Suspend, 0, child);
    g_exec.run_rescue();
    CHECK(!g_exec.scheduler().slot(0).suspended);

    g_exec.request_rescue(Rescue::Suspend, 0, boot);
    // As in the translator's loop, no run has ended.
    r.cpu().exit = ExitReason::None;
    ExecTest::preempt(g_exec);
    CHECK(g_exec.scheduler().slot(0).suspended);
    CHECK_EQ(g_exec.scheduler().current(), 1);
    CHECK_EQ(host.switches.size(), 1u);
    TaskInfo info;
    CHECK(g_exec.task_info(0, info));
    CHECK(info.suspended);

    g_exec.request_rescue(Rescue::Resume, 0, boot);
    g_exec.run_rescue();
    CHECK(!g_exec.scheduler().slot(0).suspended);
}

// A native may open the run of a program it starts only where nothing keeps the
// other processors out or the task on.
void a_run_is_opened_only_where_nothing_holds_it() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    CHECK(g_exec.may_open_run());
    constexpr u32 kHolds[][2] = {{exec_lvo::Forbid, exec_lvo::Permit},
                                 {exec_lvo::Disable, exec_lvo::Enable}};
    for (const auto& hold : kHolds) {
        CHECK_EQ(r.exec(hold[0]), ExitReason::Halt);
        CHECK(!g_exec.may_open_run());
        CHECK_EQ(r.exec(hold[1]), ExitReason::Halt);
        CHECK(g_exec.may_open_run());
    }
    {
        const ForbidScope alone(g_exec);
        CHECK(!g_exec.may_open_run());
    }
    {
        const NoWait at_once(g_exec);
        CHECK(!g_exec.may_open_run());
    }
    {
        const SchedBusy busy(g_exec);
        CHECK(!g_exec.may_open_run());
    }
    {
        const PollScope poll(g_exec);
        CHECK(!g_exec.may_open_run());
    }
    ExecTest::switch_hold(g_exec) = 1;
    CHECK(!g_exec.may_open_run());
    ExecTest::switch_hold(g_exec) = 0;
    CHECK(g_exec.may_open_run());
}

void the_only_task_waits_while_suspended_until_resumed() {
    Rig r;
    FakeHostState host{};
    Resumer resumer{make_test_task(r, kData)};
    host.on_idle = &resume_when_idle;
    host.on_idle_ctx = &resumer;
    g_exec.set_task_host(make_fake_host(host));
    g_exec.request_rescue(Rescue::Suspend, 0, resumer.task);
    r.cpu().exit = ExitReason::None;
    ExecTest::preempt(g_exec);
    CHECK(!g_exec.scheduler().slot(0).suspended);
    CHECK_EQ(g_exec.scheduler().current(), 0);
}

struct WokenWhileSuspended {
    Rig* rig;
    FakeHostState* host;
    u32 child;
    std::vector<u32> ready;
};

bool end_delay_and_resume_child(void* ctx) {
    WokenWhileSuspended& s = *static_cast<WokenWhileSuspended*>(ctx);
    s.host->now_us = 200;
    g_exec.request_rescue(Rescue::Resume, 1, s.child);
    g_exec.run_rescue();
    return true;
}

void note_task_ready(void* ctx) {
    WokenWhileSuspended& s = *static_cast<WokenWhileSuspended*>(ctx);
    s.ready = s.rig->walk(g_exec.exec_base() + TaskReady);
}

// A task whose delay ends while it is suspended is on TaskReady already when
// another takes over, and must not be put there a second time.
void a_task_woken_while_suspended_is_queued_once() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    CHECK_EQ(g_exec.spawn(child, 0x2000, 0, false), child);
    WokenWhileSuspended s{&r, &host, child, {}};
    host.on_idle = &end_delay_and_resume_child;
    host.on_idle_ctx = &s;
    host.on_switch = &note_task_ready;
    host.on_switch_ctx = &s;
    g_exec.request_rescue(Rescue::Suspend, 1, child);
    g_exec.run_rescue();
    g_exec.request_rescue(Rescue::Suspend, 0, boot);
    g_exec.run_rescue();

    r.cpu().exit = ExitReason::None;
    g_exec.sleep_us(100);
    CHECK_EQ(host.switches.size(), 1u);
    CHECK(s.ready == std::vector<u32>{boot});
}

void ending_a_task_stops_its_code_or_removes_it() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "child", kNames);
    CHECK_EQ(g_exec.spawn(child, 0x2000, 0, false), child);

    g_exec.request_rescue(Rescue::End, 1, child);
    g_exec.run_rescue();
    CHECK(g_exec.scheduler().slot(1).state == TaskState::Free);
    CHECK_EQ(host.destroyed.size(), 1u);

    // BRA.S to itself: only the request ends it.
    r.put16(0x1000, 0x60FE);
    g_exec.request_rescue(Rescue::End, 0, boot);
    CHECK_EQ(r.go(0x1000, 100), ExitReason::Stopped);
    CHECK(g_exec.scheduler().slot(0).state == TaskState::Running);
    CHECK_EQ(r.go(0x1000, 5), ExitReason::Budget);
}

// --- devices and IORequests ---------------------------------------------

struct FakeDevState {
    u32 open_calls = 0;
    u32 close_calls = 0;
    u32 begin_calls = 0;
    u32 abort_calls = 0;
    u32 last_unit = 0;
    u32 last_flags = 0;
    u32 held_req = 0;
    bool complete_quick = true;
    i8 reply_err = 0;
};

void fake_dev_open(void* ctx, Machine& m) {
    FakeDevState& s = *static_cast<FakeDevState*>(ctx);
    ++s.open_calls;
    s.last_unit = m.cpu.d[0];
    s.last_flags = m.cpu.d[1];
    const u32 dev = m.cpu.a[6];
    const u32 req = m.cpu.a[1];
    native::Bus b(m);
    if (s.last_unit == 99) {
        b.w8(req + io_Error, static_cast<u8>(IOERR_OPENFAIL));
        return;
    }
    b.w16(dev + LIB_OPENCNT, b.r16(dev + LIB_OPENCNT) + 1);
    b.w32(req + io_Unit, 0x1234);
    b.w8(req + io_Error, 0);
}

void fake_dev_close(void* ctx, Machine& m) {
    FakeDevState& s = *static_cast<FakeDevState*>(ctx);
    ++s.close_calls;
    const u32 dev = m.cpu.a[6];
    native::Bus b(m);
    const u32 cnt = b.r16(dev + LIB_OPENCNT);
    if (cnt != 0) {
        b.w16(dev + LIB_OPENCNT, cnt - 1);
    }
    native::set_result(m, 0);
}

void fake_dev_begin_io(void* ctx, Machine& m) {
    FakeDevState& s = *static_cast<FakeDevState*>(ctx);
    ++s.begin_calls;
    const u32 req = m.cpu.a[1];
    native::Bus b(m);
    const u16 cmd = static_cast<u16>(b.r16(req + io_Command));
    const u8 flags = static_cast<u8>(b.r8(req + io_Flags));
    if (s.complete_quick && (flags & IOF_QUICK) != 0) {
        b.w8(req + io_Error, cmd == CMD_READ ? 0 : static_cast<u8>(IOERR_NOCMD));
        b.w32(req + io_Actual, 42);
        return;
    }
    b.w8(req + io_Error, 0);
    b.w8(req + io_Flags, flags & ~IOF_QUICK);
    b.w8(req + LN_TYPE, NT_MESSAGE);
    s.held_req = req;
}

void fake_dev_abort_io(void* ctx, Machine& m) {
    FakeDevState& s = *static_cast<FakeDevState*>(ctx);
    ++s.abort_calls;
    const u32 req = m.cpu.a[1];
    if (s.held_req == req) {
        s.held_req = 0;
        native::Bus b(m);
        b.w8(req + io_Error, static_cast<u8>(IOERR_ABORTED));
        g_exec.reply_message(req);
        native::set_result(m, 0);
        return;
    }
    native::set_result(m, static_cast<u32>(-1));
}

// OpenDevice of a name not in the list loads it from DEVS: as OpenLibrary
// loads a library from LIBS:, and finds the device by its leaf.
void device_loaded_through_the_segment_loader() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"DEVS:test.device", "test.device", 40, nullptr, false, NT_DEVICE});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);

    r.cpu().a[0] = r.str(kNames, "test.device");
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:test.device"}));
    const u32 dev = r.get32(req + io_Device);
    CHECK(dev != 0);
    CHECK_EQ(r.get8(dev + LN_TYPE), NT_DEVICE);
    CHECK(r.read_str(r.get32(dev + LN_NAME)) == "test.device");
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 1u);
    CHECK(r.walk(r.base() + DeviceList) == std::vector<u32>{dev});

    // A path is taken as it is, and the device found by its leaf: no
    // second load.
    loader.paths.clear();
    r.cpu().a[0] = r.str(kNames + 0x40, "DEVS:test.device");
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(loader.paths.empty());
    CHECK_EQ(r.get32(req + io_Device), dev);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 2u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 1u);
    g_exec.raw_free(req, IOSTD_SIZE);
}

// OpenDevice of name into a request: what it returned in D0.
u32 open_device(Rig& r, u32 name_at, const char* name, u32 req) {
    r.cpu().a[0] = r.str(name_at, name);
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    return r.cpu().d[0];
}

void a_device_that_cannot_be_loaded_is_no_device() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "absent.device", req), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(req + io_Device), 0u);
    CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:absent.device"}));
    CHECK(logged("exec: cannot load DEVS:absent.device"));
    CHECK(logged("exec: no device absent.device"));
    g_exec.raw_free(req, IOSTD_SIZE);
}

// The disk's serial.device drives hardware that is not there and is not
// loaded: it is no device, whatever its case, as before devices came from
// DEVS:.
void the_serial_device_is_not_loaded() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"DEVS:serial.device", "serial.device", 40, nullptr, false, NT_DEVICE});
    loader.specs.push_back(
        LibrarySpec{"DEVS:Serial.Device", "Serial.Device", 40, nullptr, false, NT_DEVICE});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    for (const char* name : {"serial.device", "Serial.Device", "DEVS:serial.device"}) {
        g_lines.clear();
        CHECK_EQ(open_device(r, kNames, name, req), 0xFFFFFFFFu);
        CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);
        CHECK(logged(std::string("exec: no device ") + name));
    }
    CHECK(loader.paths.empty());
    CHECK(r.walk(r.base() + DeviceList).empty());
    g_exec.raw_free(req, IOSTD_SIZE);
}

// A device named by a path is loaded from that path, not from DEVS:.
void a_device_named_by_path_is_loaded_from_it() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"Work:Devs/path.device", "path.device", 40, nullptr, false, NT_DEVICE});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "Work:Devs/path.device", req), 0u);
    CHECK(loader.paths == (std::vector<std::string>{"Work:Devs/path.device"}));
    const u32 dev = r.get32(req + io_Device);
    CHECK(dev != 0);
    CHECK(r.read_str(r.get32(dev + LN_NAME)) == "path.device");
    g_exec.raw_free(req, IOSTD_SIZE);
}

// A device whose init fails is unloaded again, and one whose resident is
// a library is no device: both fail the open as an absent one does.
void a_device_that_does_not_start_is_no_device() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    LibrarySpec failing{"DEVS:fail.device", "fail.device", 40, nullptr, false, NT_DEVICE};
    failing.fail_init = true;
    loader.specs.push_back(failing);
    loader.specs.push_back(LibrarySpec{"DEVS:lib.device", "lib.device", 40});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);

    const u32 before = g_exec.free_bytes();
    CHECK_EQ(open_device(r, kNames, "fail.device", req), 0xFFFFFFFFu);
    CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);
    CHECK(logged("exec: the resident in DEVS:fail.device failed"));
    CHECK(logged("exec: no device fail.device"));
    // Only the device its init made and dropped stays taken: the segment
    // went back.
    CHECK(before - g_exec.free_bytes() < kSpecSegment);
    CHECK(r.walk(r.base() + DeviceList).empty());

    CHECK_EQ(open_device(r, kNames, "lib.device", req), 0xFFFFFFFFu);
    CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);
    CHECK(logged("exec: no device lib.device"));
    CHECK(r.walk(r.base() + DeviceList).empty());
    g_exec.raw_free(req, IOSTD_SIZE);
}

// A device without RTF_AUTOINIT makes itself and adds itself with
// AddDevice from its init; RemDevice asks it to expunge.
void a_device_that_adds_itself() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    LibrarySpec spec{"DEVS:own.device", "own.device", 40, nullptr, false, NT_DEVICE};
    spec.adds_device = true;
    loader.specs.push_back(spec);
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "own.device", req), 0u);
    const u32 dev = r.get32(req + io_Device);
    CHECK(dev != 0);
    CHECK_EQ(r.get8(dev + LN_TYPE), NT_DEVICE);
    CHECK(r.read_str(r.get32(dev + LN_NAME)) == "own.device");
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 1u);
    CHECK(r.walk(r.base() + DeviceList) == std::vector<u32>{dev});
    // Its Expunge refuses: it stays.
    r.cpu().a[1] = dev;
    CHECK_EQ(r.exec(exec_lvo::RemDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(r.walk(r.base() + DeviceList) == std::vector<u32>{dev});
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    g_exec.raw_free(req, IOSTD_SIZE);
}

// A device that expunges on its last close gives its seglist back, and
// exec unloads it.
void a_device_that_expunges_on_its_last_close_is_unloaded() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    LibrarySpec spec{"DEVS:gone.device", "gone.device", 40, nullptr, false, NT_DEVICE};
    spec.close_expunges = true;
    loader.specs.push_back(spec);
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "gone.device", req), 0u);
    CHECK(r.get32(req + io_Device) != 0);
    const u32 opened = g_exec.free_bytes();
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(r.get32(req + io_Device), 0u);
    CHECK(r.walk(r.base() + DeviceList).empty());
    // The segment went back; the device's own memory is its own to free.
    CHECK(g_exec.free_bytes() - opened >= kSpecSegment);
    // Loaded again on the next open.
    loader.paths.clear();
    CHECK_EQ(open_device(r, kNames, "gone.device", req), 0u);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:gone.device"}));
    g_exec.raw_free(req, IOSTD_SIZE);
}

// A device whose init opens its own name gets nothing from that open: it
// is being loaded by the same task. The device is loaded once.
void device_that_opens_itself_is_loaded_once() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"DEVS:self.device", "self.device", 40, nullptr, false, NT_DEVICE, true});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "self.device", req), 0u);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:self.device"}));
    CHECK(logged("exec: self.device opened while it is being loaded"));
    CHECK(logged("exec: no device self.device"));
    CHECK_EQ(r.walk(r.base() + DeviceList).size(), 1u);
    g_exec.raw_free(req, IOSTD_SIZE);
}

// Devices whose inits open the next one count against the same load
// nesting as libraries; the nesting is back at none afterwards.
void devices_that_open_devices_stop_at_the_nesting_limit() {
    Rig r;
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"DEVS:a.device", "a.device", 40, "b.device", false, NT_DEVICE, true});
    loader.specs.push_back(
        LibrarySpec{"DEVS:b.device", "b.device", 40, "c.device", false, NT_DEVICE, true});
    loader.specs.push_back(
        LibrarySpec{"DEVS:c.device", "c.device", 40, "d.device", false, NT_DEVICE, true});
    loader.specs.push_back(LibrarySpec{"DEVS:d.device", "d.device", 40, nullptr, false, NT_DEVICE});
    loader.specs.push_back(LibrarySpec{"DEVS:e.device", "e.device", 40, nullptr, false, NT_DEVICE});
    g_exec.set_segment_loader(SegmentLoader{spec_load, &loader});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    CHECK_EQ(open_device(r, kNames, "a.device", req), 0u);
    CHECK(loader.paths ==
          (std::vector<std::string>{"DEVS:a.device", "DEVS:b.device", "DEVS:c.device"}));
    CHECK(logged("exec: devices nested too deep to load d.device"));
    CHECK(logged("exec: no device d.device"));
    CHECK_EQ(r.walk(r.base() + DeviceList).size(), 3u);
    // Devices opened afterwards load at the first depth again.
    loader.paths.clear();
    const u32 other = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(other != 0);
    CHECK_EQ(open_device(r, kNames + 0x40, "e.device", other), 0u);
    CHECK_EQ(open_device(r, kNames + 0x80, "d.device", other), 0u);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:e.device", "DEVS:d.device"}));
    CHECK_EQ(r.walk(r.base() + DeviceList).size(), 5u);
    g_exec.raw_free(other, IOSTD_SIZE);
    g_exec.raw_free(req, IOSTD_SIZE);
}

// Another task that opens a device while one task loads it does not load
// a second copy: it waits for the load, and here, where it cannot wait
// (under Forbid, with no clock), it gets nothing. The task host's switch
// does what the other task would and switches straight back.
struct DeviceLoadRace {
    Rig* rig = nullptr;
    SpecLoader* loader = nullptr;
    u32 other_req = 0;
    u32 other_result = 0;
    bool racing = false;
    bool back = false;
};

void race_switch(void* ctx) {
    DeviceLoadRace& race = *static_cast<DeviceLoadRace*>(ctx);
    if (race.back || !race.racing) {
        return;
    }
    race.racing = false;
    u32 d0 = 0;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::Forbid, LibraryCall{}, d0));
    LibraryCall args;
    args.a[0] = race.rig->str(kNames + 0xC0, "race.device");
    args.a[1] = race.other_req;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::OpenDevice, args, d0));
    race.other_result = d0;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::Permit, LibraryCall{}, d0));
    race.back = true;
    CHECK(g_exec.yield_in_native());
    race.back = false;
}

DeviceLoadRace* g_race = nullptr;

bool race_load(void* ctx, const char* path, u32& seglist) {
    const bool found = spec_load(g_race->loader, path, seglist);
    if (std::string(path) == "DEVS:race.device") {
        g_race->racing = true;
        CHECK(g_exec.yield_in_native());
    }
    (void)ctx;
    return found;
}

void another_task_does_not_load_a_device_being_loaded() {
    Rig r;
    FakeHostState host{};
    SpecLoader loader;
    loader.rig = &r;
    loader.specs.push_back(
        LibrarySpec{"DEVS:race.device", "race.device", 40, nullptr, false, NT_DEVICE});
    DeviceLoadRace race;
    race.rig = &r;
    race.loader = &loader;
    g_race = &race;
    host.on_switch = race_switch;
    host.on_switch_ctx = &race;
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);
    const u32 child = setup_child_task(r, kData + 0x100, kData + 0x2000, 0, "racer", kNames);
    CHECK_EQ(g_exec.spawn_native(child, [](void*) {}, nullptr, 0, false), child);
    g_exec.set_segment_loader(SegmentLoader{race_load, nullptr});
    const u32 req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    race.other_req = g_exec.raw_alloc(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0 && race.other_req != 0);

    CHECK_EQ(open_device(r, kNames + 0x40, "race.device", req), 0u);
    CHECK(!race.racing);
    CHECK(loader.paths == (std::vector<std::string>{"DEVS:race.device"}));
    CHECK_EQ(race.other_result, 0xFFFFFFFFu);
    CHECK_EQ(static_cast<i8>(r.get8(race.other_req + io_Error)), IOERR_OPENFAIL);
    const u32 dev = r.get32(req + io_Device);
    CHECK(dev != 0);
    CHECK(r.walk(r.base() + DeviceList) == std::vector<u32>{dev});
    // Once loaded it is found, not loaded again.
    CHECK_EQ(open_device(r, kNames + 0x80, "race.device", race.other_req), 0u);
    CHECK_EQ(r.get32(race.other_req + io_Device), dev);
    CHECK_EQ(loader.paths.size(), 1u);
    g_exec.set_task_host(TaskHost{});
    g_race = nullptr;
    g_exec.raw_free(race.other_req, IOSTD_SIZE);
    g_exec.raw_free(req, IOSTD_SIZE);
}

void device_create_open_do_send_check_wait_abort() {
    CHECK_EQ(exec_lvo::OpenDevice, 444u);
    CHECK_EQ(exec_lvo::CloseDevice, 450u);
    CHECK_EQ(exec_lvo::DoIO, 456u);
    CHECK_EQ(exec_lvo::SendIO, 462u);
    CHECK_EQ(exec_lvo::CheckIO, 468u);
    CHECK_EQ(exec_lvo::WaitIO, 474u);
    CHECK_EQ(exec_lvo::AbortIO, 480u);
    CHECK_EQ(exec_lvo::CreateIORequest, 654u);
    CHECK_EQ(exec_lvo::DeleteIORequest, 660u);
    CHECK_EQ(IO_SIZE, 32u);
    CHECK_EQ(IOSTD_SIZE, 48u);

    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    make_test_task(r, kData);

    FakeDevState dev_state{};
    const NativeVector fns[] = {
        {fake_dev_open, "Open"},
        {fake_dev_close, "Close"},
        {nullptr, "Expunge"},
        {nullptr, "Reserved"},
        {fake_dev_begin_io, "BeginIO"},
        {fake_dev_abort_io, "AbortIO"},
    };
    const u32 dev = g_exec.make_native_device("fake.device", 40, fns, 6, &dev_state);
    CHECK(dev != 0);
    CHECK_EQ(r.get8(dev + LN_TYPE), NT_DEVICE);
    CHECK(r.walk(r.base() + DeviceList) == std::vector<u32>{dev});
    CHECK(r.walk(r.base() + LibList) == std::vector<u32>{r.base()});

    // CreateMsgPort & CreateIORequest.
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);

    // Bad CreateIORequest arguments return 0.
    r.cpu().a[0] = 0;
    r.cpu().d[0] = IOSTD_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[0] = port;
    r.cpu().d[0] = MN_SIZE - 1;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[0] = port;
    r.cpu().d[0] = IOSTD_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    CHECK(req != 0);
    CHECK_EQ(r.get8(req + LN_TYPE), NT_REPLYMSG);
    CHECK_EQ(r.get32(req + mn_ReplyPort), port);
    CHECK_EQ(r.get16(req + mn_Length), IOSTD_SIZE);

    // OpenDevice of an unknown device logs and returns -1 with IOERR_OPENFAIL.
    g_lines.clear();
    r.cpu().a[0] = r.str(kNames, "missing.device");
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);
    CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);
    CHECK(logged("exec: no device missing.device"));

    // OpenDevice of unit rejected by device's Open returns sign-extended error.
    r.cpu().a[0] = r.str(kNames, "fake.device");
    r.cpu().d[0] = 99;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 7;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFFFu);
    CHECK_EQ(static_cast<i8>(r.get8(req + io_Error)), IOERR_OPENFAIL);

    // Successful OpenDevice sets io_Device and calls Open with d0/a1/d1.
    r.cpu().a[0] = r.str(kNames, "fake.device");
    r.cpu().d[0] = 2;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 5;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Device), dev);
    CHECK_EQ(r.get32(req + io_Unit), 0x1234u);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 1u);
    CHECK_EQ(dev_state.last_unit, 2u);
    CHECK_EQ(dev_state.last_flags, 5u);

    // DoIO quick completion.
    dev_state.complete_quick = true;
    r.put16(req + io_Command, CMD_READ);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get8(req + io_Flags) & IOF_QUICK, IOF_QUICK);
    CHECK_EQ(r.get32(req + io_Actual), 42u);

    // DoIO quick with error sign-extends io_Error.
    r.put16(req + io_Command, CMD_WRITE);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], static_cast<u32>(static_cast<i32>(IOERR_NOCMD)));

    // DoIO non-quick blocks in WaitIO until device ReplyMsgs, then removes from port.
    dev_state.complete_quick = false;
    struct IdleCtx {
        FakeDevState* dev;
        u32 calls;
    } idle_ctx{&dev_state, 0};
    host.on_idle = [](void* p) {
        IdleCtx& c = *static_cast<IdleCtx*>(p);
        ++c.calls;
        if (c.calls == 2 && c.dev->held_req != 0) {
            const u32 h = c.dev->held_req;
            c.dev->held_req = 0;
            g_exec.reply_message(h);
        }
        return true;
    };
    host.on_idle_ctx = &idle_ctx;
    r.put16(req + io_Command, CMD_READ);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(idle_ctx.calls, 2u);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get8(req + LN_TYPE), NT_REPLYMSG);
    CHECK_EQ(g_exec.get_message(port), 0u);  // WaitIO removed it from the reply port

    // SendIO + CheckIO before and after completion + WaitIO removes from port.
    host.on_idle = nullptr;
    r.put16(req + io_Command, CMD_READ);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK_EQ(dev_state.held_req, req);
    CHECK_EQ(r.get8(req + io_Flags), 0u);
    CHECK_EQ(r.get8(req + LN_TYPE), NT_MESSAGE);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CheckIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // Device replies with an error; CheckIO now returns req, WaitIO removes it & returns error.
    r.put8(req + io_Error, static_cast<u8>(IOERR_BADLENGTH));
    dev_state.held_req = 0;
    CHECK(g_exec.reply_message(req));
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CheckIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], req);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::WaitIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], static_cast<u32>(static_cast<i32>(IOERR_BADLENGTH)));
    CHECK_EQ(g_exec.get_message(port), 0u);

    // SendIO + AbortIO + WaitIO returns IOERR_ABORTED.
    r.put16(req + io_Command, CMD_READ);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK_EQ(dev_state.held_req, req);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::AbortIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(dev_state.abort_calls, 1u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::WaitIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], static_cast<u32>(static_cast<i32>(IOERR_ABORTED)));
    CHECK_EQ(g_exec.get_message(port), 0u);

    // CloseDevice calls Close and clears io_Device.
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(dev_state.close_calls, 1u);
    CHECK_EQ(r.get32(req + io_Device), 0u);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 0u);

    // DeleteIORequest frees the block cleanly (null is ignored).
    r.cpu().d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    const u32 avail_before = r.cpu().d[0];
    r.cpu().a[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::DeleteIORequest), ExitReason::Halt);
    r.cpu().a[0] = req;
    CHECK_EQ(r.exec(exec_lvo::DeleteIORequest), ExitReason::Halt);
    r.cpu().d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], avail_before + IOSTD_SIZE);
    g_exec.delete_port(port);
}

struct PrivateIoRig {
    fake_private::FakeMmu mmu{8, nullptr};
    Rig r;
    FakeHostState host{};
    FakeDevState dev_state{};
    u32 port = 0;
    u32 req = 0;
    u32 dev = 0;

    PrivateIoRig() {
        g_exec.set_task_host(make_fake_host(host));
        make_test_task(r, kData);
        const NativeVector fns[] = {
            {fake_dev_open, "Open"},
            {fake_dev_close, "Close"},
            {nullptr, "Expunge"},
            {nullptr, "Reserved"},
            {fake_dev_begin_io, "BeginIO"},
            {fake_dev_abort_io, "AbortIO"},
        };
        dev = g_exec.make_native_device("fake.device", 40, fns, 6, &dev_state);
        CHECK(dev != 0);
        CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
        port = r.cpu().d[0];
        CHECK(port != 0);
        r.cpu().a[0] = port;
        r.cpu().d[0] = IOSTD_SIZE;
        CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
        req = r.cpu().d[0];
        CHECK(req != 0);
        r.cpu().a[0] = r.str(kNames, "fake.device");
        r.cpu().d[0] = 0;
        r.cpu().a[1] = req;
        r.cpu().d[1] = 0;
        CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
        CHECK_EQ(r.get32(req + io_Device), dev);
        g_exec.set_private_host(mmu.host(), 8);
        r.cpu().d[0] = 1;
        r.cpu().d[1] = 0;
        CHECK_EQ(r.exec(exec_lvo::AllocPrivate), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], kPrivateWindowStart);
        r.put16(req + mn_Length, IOSTD_SIZE);
        r.put32(req + io_Data, kPrivateWindowStart);
    }
};

void do_io_refuses_a_private_buffer() {
    PrivateIoRig t;
    const u32 begin_calls = t.dev_state.begin_calls;
    t.r.cpu().a[1] = t.req;
    CHECK_EQ(t.r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(t.r.cpu().d[0], 0xFFFFFFFBu);
    CHECK_EQ(t.r.get8(t.req + io_Error), 0xFBu);
    CHECK_EQ(t.dev_state.begin_calls, begin_calls);
}

void send_io_refuses_a_private_buffer() {
    PrivateIoRig t;
    const u32 begin_calls = t.dev_state.begin_calls;
    t.r.cpu().a[1] = t.req;
    CHECK_EQ(t.r.exec(exec_lvo::SendIO), ExitReason::Halt);
    CHECK_EQ(t.dev_state.begin_calls, begin_calls);
    CHECK_EQ(t.r.get8(t.req + io_Error), 0xFBu);
    CHECK_EQ(g_exec.get_message(t.port), t.req);
}

// A device whose Open vector is exec's own OpenDevice stub: each Open call
// opens the device again, so the nesting limit must end the run instead of
// recursing until the host stack runs out.
void device_vector_calling_open_device_stops_at_the_nesting_limit() {
    Rig r;
    make_test_task(r, kData);
    const u32 vecs = kData + 0x200;
    for (u32 i = 0; i < 6; ++i) {
        r.put32(vecs + i * 4, kCode);
    }
    r.put32(vecs + 24, 0xFFFFFFFF);
    r.code(kCode, {0x7000, 0x4E75});
    r.cpu().a[0] = vecs;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = LIB_SIZE;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::MakeLibrary), ExitReason::Halt);
    const u32 dev = r.cpu().d[0];
    CHECK(dev != 0);
    r.put8(dev + LN_TYPE, NT_DEVICE);
    r.put32(dev + LN_NAME, r.str(kNames, "loop.device"));
    const u32 open_device = r.base() - exec_lvo::OpenDevice;
    r.put16(dev - lib_lvo::Open, r.get16(open_device));
    r.put16(dev - lib_lvo::Open + 2, r.get16(open_device + 2));
    r.cpu().a[0] = r.base() + DeviceList;
    r.cpu().a[1] = dev;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    g_jit.flush();

    const u32 port = g_exec.create_port();
    r.cpu().a[0] = port;
    r.cpu().d[0] = IOSTD_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];

    g_lines.clear();
    r.cpu().a[0] = r.str(kNames + 0x20, "loop.device");
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Unimplemented);
    CHECK(logged("exec: device calls nested too deep"));
}

void guest_68k_device_vectors_use_call_guest() {
    Rig r;
    make_test_task(r, kData);

    // 68000 device routines at kCode:
    // Open:   MOVE.B #0,31(A1) ; MOVEQ #0,D0 ; RTS
    // Close:  MOVEQ #0,D0 ; RTS
    // BeginIO: MOVE.L #77,32(A1) ; MOVE.B #0,31(A1) ; RTS
    const u32 open_fn = kCode;
    const u32 close_fn = r.code(open_fn, {0x137C, 0x0000, 0x001F, 0x7000, 0x4E75});
    const u32 begin_fn = r.code(close_fn, {0x7000, 0x4E75});
    r.code(begin_fn, {0x237C, 0x0000, 0x004D, 0x0020, 0x137C, 0x0000, 0x001F, 0x4E75});

    // Build a 68k device node via MakeLibrary with 6 vectors and enqueue on DeviceList.
    const u32 vecs = kData + 0x200;
    r.put32(vecs + 0, open_fn);
    r.put32(vecs + 4, close_fn);
    r.put32(vecs + 8, close_fn);   // Expunge
    r.put32(vecs + 12, close_fn);  // Reserved
    r.put32(vecs + 16, begin_fn);
    r.put32(vecs + 20, close_fn);  // AbortIO
    r.put32(vecs + 24, 0xFFFFFFFF);
    r.cpu().a[0] = vecs;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = LIB_SIZE;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::MakeLibrary), ExitReason::Halt);
    const u32 dev = r.cpu().d[0];
    CHECK(dev != 0);
    r.put8(dev + LN_TYPE, NT_DEVICE);
    r.put32(dev + LN_NAME, r.str(kNames, "guest.device"));
    r.cpu().a[0] = r.base() + DeviceList;
    r.cpu().a[1] = dev;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    g_jit.flush();

    const u32 port = g_exec.create_port();
    r.cpu().a[0] = port;
    r.cpu().d[0] = IOSTD_SIZE;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];

    r.cpu().a[0] = r.str(kNames + 0x20, "guest.device");
    r.cpu().d[0] = 0;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Device), dev);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Actual), 77u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(r.get32(req + io_Device), 0u);

    r.cpu().a[0] = req;
    CHECK_EQ(r.exec(exec_lvo::DeleteIORequest), ExitReason::Halt);
    g_exec.delete_port(port);
}

}

// AddIntServer puts a server on its chain by priority, the vertical blank
// chain is called in that order, every server of it, and RemIntServer
// takes one off. A server that does not return is taken off too. The chains are ExecBase's IntVects lists.
// The chips' lines as a test sees them: INTREQ in guest memory, where the
// handlers clear it, and the count of writes to INTENA and INTREQ there too.
struct FakeLines {
    Rig* r = nullptr;
    u32 intreq = 0;
    u32 writes = 0;
    u16 intena = 0;
    u32 enables = 0;
    u32 clears = 0;
};

u16 fake_requests(void* ctx) {
    const FakeLines& f = *static_cast<FakeLines*>(ctx);
    return (f.intena & 0x4000) != 0 ? static_cast<u16>(f.r->get16(f.intreq) & f.intena) : 0;
}

u64 fake_due_us(void* ctx, u16 lines) {
    return (fake_requests(ctx) & lines) != 0 ? 0 : ~0ull;
}

u16 fake_enter(void* ctx, u16) {
    return fake_requests(ctx);
}

u32 fake_writes(void* ctx) {
    const FakeLines& f = *static_cast<FakeLines*>(ctx);
    return f.r->get32(f.writes);
}

void fake_enable(void* ctx, u16 lines, bool on) {
    FakeLines& f = *static_cast<FakeLines*>(ctx);
    f.intena = on ? static_cast<u16>(f.intena | lines)
                  : static_cast<u16>(f.intena & ~lines);
    ++f.enables;
}

void fake_clear(void* ctx, u16 lines) {
    FakeLines& f = *static_cast<FakeLines*>(ctx);
    f.r->put16(f.intreq, f.r->get16(f.intreq) & ~static_cast<u32>(lines));
    ++f.clears;
}

// SetIntVector makes an Interrupt the handler of a chip's line and gives the
// one it replaced; exec's interrupt task calls the handler as the level's
// handler would, in supervisor mode at the level with D1 the lines that
// ask, until the task gives the entry back or ends.
void set_int_vector_calls_the_handler_of_a_line() {
    Rig r;
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kNode = kData + 0x100;
    constexpr u32 kSystemNode = kData + 0x140;
    constexpr u32 kCount = kData + 0x180;
    constexpr u32 kD1 = kData + 0x184;
    constexpr u32 kSr = kData + 0x188;
    constexpr u32 kIntreq = kData + 0x18C;
    constexpr u32 kWrites = kData + 0x190;
    constexpr u32 kClears = kSub;
    constexpr u32 kKeeps = kSub + 0x40;
    constexpr u32 kFaults = kSub + 0x80;
    constexpr u32 kSystemCode = kSub + 0xC0;
    // ADDQ.L #1,(A1) ; MOVE.L D1,kD1 ; MOVE SR,kSr ; CLR.W kIntreq ; RTS
    r.code(kClears, {0x5291, 0x23C1, 0x0000, kD1 & 0xFFFF, 0x40F9, 0x0000, kSr & 0xFFFF, 0x4279,
                     0x0000, kIntreq & 0xFFFF, 0x4E75});
    // ADDQ.L #1,(A1) ; RTS: leaves the request.
    r.code(kKeeps, {0x5291, 0x4E75});
    r.code(kFaults, {0x4AFC});
    r.code(kSystemCode, {0x4E75});
    for (u32 i = 0; i < 22; ++i) {
        r.put8(kNode + i, 0);
        r.put8(kSystemNode + i, 0);
    }
    r.put8(kNode + LN_TYPE, NT_INTERRUPT);
    r.put32(kNode + 14, kCount);
    r.put32(kNode + 18, kClears);
    r.put8(kSystemNode + LN_TYPE, NT_INTERRUPT);
    const u32 entry = g_exec.exec_base() + 84 + 6 * 12;
    r.put32(entry, 0x5A5A);
    r.put32(entry + 4, kSystemCode);
    r.put32(entry + 8, kSystemNode);
    r.put32(kCount, 0);
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    FakeLines lines{&r, kIntreq, kWrites, 0xC040};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    g_exec.set_this_task(kTask);

    r.cpu().d[0] = 6;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kSystemNode);
    CHECK_EQ(r.get32(entry), kCount);
    CHECK_EQ(r.get32(entry + 4), kClears);
    CHECK_EQ(r.get32(entry + 8), kNode);
    CHECK_EQ(g_exec.vector_lines(), 0x0040u);

    // Nothing asks: nothing is due and nothing runs.
    CHECK_EQ(ExecTest::interrupts_due(g_exec), ~0ull);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 0u);

    // The blitter asks: its handler runs at level 3 and clears it.
    r.put16(kIntreq, 0x0040);
    CHECK_EQ(ExecTest::interrupts_due(g_exec), 0ull);
    r.cpu().a[6] = 0x1234;
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(r.get32(kD1), 0x0040u);
    CHECK_EQ(r.get16(kSr) & 0x2700u, 0x2300u);
    CHECK_EQ(r.cpu().a[6], 0x1234u);
    CHECK_EQ(r.get8(g_exec.exec_base() + IDNestCnt), 0xFFu);

    // INTENA keeps it out.
    r.put16(kIntreq, 0x0040);
    lines.intena = 0x4000;
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 1u);
    lines.intena = 0xC040;

    // A program that took the level's autovector takes its requests.
    const u32 system_level3 = r.get32(0x6C);
    r.put32(0x6C, kSystemCode);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 1u);
    r.put32(0x6C, system_level3);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 2u);

    // A handler that leaves its request is called once, then again only
    // after a write to INTENA or INTREQ.
    r.put32(entry + 4, kKeeps);
    r.put16(kIntreq, 0x0040);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 3u);
    CHECK_EQ(ExecTest::interrupts_due(g_exec), ~0ull);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 3u);
    r.put32(kWrites, 1);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 4u);

    // Setting the entry back to the Interrupt it had ends the hold.
    r.cpu().d[0] = 6;
    r.cpu().a[1] = kSystemNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kNode);
    CHECK_EQ(r.get32(entry), 0x5A5Au);
    CHECK_EQ(r.get32(entry + 4), kSystemCode);
    CHECK_EQ(r.get32(entry + 8), kSystemNode);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // A null Interrupt leaves the line without a handler to call.
    r.cpu().d[0] = 6;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kSystemNode);
    CHECK_EQ(r.get32(entry + 4), 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // A handler that faults is taken off: the entry gets the Interrupt it
    // had before, here none.
    r.put32(kNode + 18, kFaults);
    r.cpu().d[0] = 6;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    g_lines.clear();
    ExecTest::serve_interrupts(g_exec);
    CHECK(logged_containing("exec: took the handler of interrupt 6 off"));
    CHECK_EQ(r.get32(entry + 4), 0u);
    CHECK_EQ(r.get32(entry + 8), 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // The entries a task that ends still holds go back as they were.
    r.put32(kNode + 18, kClears);
    r.cpu().d[0] = 6;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(g_exec.vector_lines(), 0x0050u);
    g_lines.clear();
    g_exec.give_back_vectors_of(kTask + 0x100);
    CHECK_EQ(g_exec.vector_lines(), 0x0050u);
    g_exec.give_back_vectors_of(kTask);
    CHECK(logged("exec: interrupt vector 4 given back for an ended program"));
    CHECK(logged("exec: interrupt vector 6 given back for an ended program"));
    CHECK_EQ(r.get32(entry + 8), kSystemNode);
    CHECK_EQ(r.get32(entry + 4), kSystemCode);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // There are 16 entries.
    r.cpu().d[0] = 16;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    g_exec.set_this_task(0);
}

// An Interrupt for SetIntVector at node, with its data and code.
void put_interrupt(Rig& r, u32 node, u32 data, u32 code) {
    for (u32 i = 0; i < 22; ++i) {
        r.put8(node + i, 0);
    }
    r.put8(node + LN_TYPE, NT_INTERRUPT);
    r.put32(node + 14, data);
    r.put32(node + 18, code);
}

// The blitter's IntVects entry as the system has it, chip lines that ask
// for the blitter's interrupt while kData + 0x18C holds its bit, and a
// handler at kSub that counts at its data and clears the request.
struct VectorRig {
    static constexpr u32 kSystemNode = kData + 0x140;
    static constexpr u32 kSystemCode = kSub + 0xC0;
    static constexpr u32 kIntreq = kData + 0x18C;
    static constexpr u32 kWrites = kData + 0x190;
    static constexpr u32 kSr = kData + 0x188;
    static constexpr u32 kClears = kSub;
    Rig& r;
    FakeLines lines;
    u32 entry;

    explicit VectorRig(Rig& rig)
        : r(rig), lines{&rig, kIntreq, kWrites, 0xC040},
          entry(g_exec.exec_base() + 84 + 6 * 12) {
        // ADDQ.L #1,(A1) ; MOVE SR,kSr ; CLR.W kIntreq ; RTS
        r.code(kClears, {0x5291, 0x40F9, 0x0000, kSr & 0xFFFF, 0x4279, 0x0000,
                         kIntreq & 0xFFFF, 0x4E75});
        r.code(kSystemCode, {0x4E75});
        put_interrupt(r, kSystemNode, 0, kSystemCode);
        r.put32(entry, 0x5A5A);
        r.put32(entry + 4, kSystemCode);
        r.put32(entry + 8, kSystemNode);
        r.put16(kIntreq, 0);
        r.put32(kWrites, 0);
        g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                              &fake_writes, &lines, nullptr, &fake_enable,
                                              &fake_clear});
    }

    u32 set(u32 task, u32 node) {
        g_exec.set_this_task(task);
        r.cpu().d[0] = 6;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
        return r.cpu().d[0];
    }

    bool is_system() const {
        return r.get32(entry) == 0x5A5Au && r.get32(entry + 4) == kSystemCode &&
               r.get32(entry + 8) == kSystemNode;
    }
};

// What the chip lines' serving hook was told, and the count a handler
// keeps at counter as it was then.
struct Served {
    Rig* r = nullptr;
    u32 counter = 0;
    u32 count = 0;
    u16 lines[8]{};
    u32 counts[8]{};
};
Served g_served{};

void record_serving(void*, u16 lines) {
    Served& s = g_served;
    if (s.count < 8) {
        s.lines[s.count] = lines;
        s.counts[s.count] = s.r->get32(s.counter);
        ++s.count;
    }
}

// The serving hook hears of each handler's line before the handler runs
// and of 0 once it has returned, and of the vertical blank around its
// server chain. The lines served are those whose level's autovector is
// the system's.
void serving_brackets_the_handlers_exec_calls() {
    Rig r;
    VectorRig v(r);
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kNode = kData + 0x100;
    constexpr u32 kCount = kData + 0x180;
    constexpr u32 kServer = kData + 0x700;
    constexpr u32 kCountCode = kSub + 0x100;
    put_interrupt(r, kNode, kCount, VectorRig::kClears);
    r.put32(kCount, 0);
    g_served = Served{&r, kCount};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &v.lines, &record_serving,
                                          &fake_enable, &fake_clear});
    CHECK_EQ(v.set(kTask, kNode), VectorRig::kSystemNode);
    CHECK_EQ(g_exec.served_vector_lines(0), 0x0040u);
    r.put16(VectorRig::kIntreq, 0x0040);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK_EQ(g_served.count, 2u);
    CHECK_EQ(g_served.lines[0], 0x0040u);
    CHECK_EQ(g_served.counts[0], 0u);
    CHECK_EQ(g_served.lines[1], 0u);
    CHECK_EQ(g_served.counts[1], 1u);

    // A level whose autovector a program took is not served.
    const u32 system_level3 = r.get32(0x6C);
    r.put32(0x6C, VectorRig::kSystemCode);
    CHECK_EQ(g_exec.served_vector_lines(0), 0u);
    r.put32(0x6C, system_level3);
    CHECK_EQ(g_exec.served_vector_lines(0), 0x0040u);

    // Nor are any once a task has held the interrupts off with Disable for
    // longer than a moment; a Disable for a moment, as exec and the
    // system's tasks take on any processor, only delays them.
    constexpr u64 kDisabled = 1001;
    r.put8(r.base() + IDNestCnt, 0);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled), 0x0040u);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled + Exec::kHeldOffUs - 1), 0x0040u);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled + Exec::kHeldOffUs), 0u);
    r.put8(r.base() + IDNestCnt, 0xFF);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled + Exec::kHeldOffUs), 0x0040u);
    // An Enable between two looks starts the count again.
    r.put8(r.base() + IDNestCnt, 0);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled + 3 * Exec::kHeldOffUs), 0x0040u);
    CHECK_EQ(g_exec.served_vector_lines(kDisabled + 4 * Exec::kHeldOffUs - 1), 0x0040u);
    r.put8(r.base() + IDNestCnt, 0xFF);

    // ADDQ.L #1,(A1) ; MOVEQ #0,D0 ; RTS
    r.code(kCountCode, {0x5291, 0x7000, 0x4E75});
    // A line whose handler left its request is not served until INTENA or
    // INTREQ is written.
    r.put32(v.entry + 4, kCountCode);
    r.put16(VectorRig::kIntreq, 0x0040);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 2u);
    CHECK_EQ(g_exec.served_vector_lines(0), 0u);
    r.put32(VectorRig::kWrites, 1);
    CHECK_EQ(g_exec.served_vector_lines(0), 0x0040u);
    r.put32(v.entry + 4, VectorRig::kClears);
    r.put16(VectorRig::kIntreq, 0);
    r.put32(kCount, 1);
    put_interrupt(r, kServer, kCount, kCountCode);
    g_served.count = 0;
    CHECK(!g_exec.calls_vertb_servers(0));
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    CHECK(g_exec.calls_vertb_servers(0));
    r.put8(r.base() + IDNestCnt, 0);
    CHECK(g_exec.calls_vertb_servers(kDisabled));
    CHECK(!g_exec.calls_vertb_servers(kDisabled + Exec::kHeldOffUs));
    r.put8(r.base() + IDNestCnt, 0xFF);
    g_exec.call_vertb_servers();
    CHECK_EQ(r.get32(kCount), 2u);
    CHECK_EQ(g_served.count, 2u);
    CHECK_EQ(g_served.lines[0], 0x0020u);
    CHECK_EQ(g_served.counts[0], 1u);
    CHECK_EQ(g_served.lines[1], 0u);
    CHECK_EQ(g_served.counts[1], 2u);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    CHECK(!g_exec.calls_vertb_servers(0));
    g_exec.give_back_vectors_of(kTask);
    CHECK_EQ(g_exec.served_vector_lines(0), 0u);
    g_exec.set_this_task(0);
}

// Each Interrupt keeps the task that put it there: one that comes back
// after another task's is still the first task's, and that other task's
// end leaves it in place.
void set_int_vector_keeps_the_task_of_each_interrupt() {
    Rig r;
    VectorRig v(r);
    constexpr u32 kA = kData + 0x400;
    constexpr u32 kB = kData + 0x500;
    constexpr u32 kNodeA = kData + 0x100;
    constexpr u32 kNodeB = kData + 0x600;
    put_interrupt(r, kNodeA, kData + 0x180, VectorRig::kClears);
    put_interrupt(r, kNodeB, kData + 0x184, VectorRig::kClears);

    CHECK_EQ(v.set(kA, kNodeA), VectorRig::kSystemNode);
    CHECK_EQ(v.set(kB, kNodeB), kNodeA);
    CHECK_EQ(v.set(kB, kNodeA), kNodeB);
    g_lines.clear();
    g_exec.give_back_vectors_of(kB);
    CHECK_EQ(r.get32(v.entry + 8), kNodeA);
    CHECK(!logged_containing("given back"));
    g_exec.give_back_vectors_of(kA);
    CHECK(v.is_system());
    CHECK(logged("exec: interrupt vector 6 given back for an ended program"));

    // The first task ends while the second's is in place: the second's stays,
    // and its own end gives the system's back.
    CHECK_EQ(v.set(kA, kNodeA), VectorRig::kSystemNode);
    CHECK_EQ(v.set(kB, kNodeB), kNodeA);
    g_exec.give_back_vectors_of(kA);
    CHECK_EQ(r.get32(v.entry + 8), kNodeB);
    g_exec.give_back_vectors_of(kB);
    CHECK(v.is_system());

    // The second task ends while the first's is under its own: the first's
    // comes back.
    CHECK_EQ(v.set(kA, kNodeA), VectorRig::kSystemNode);
    CHECK_EQ(v.set(kB, kNodeB), kNodeA);
    g_exec.give_back_vectors_of(kB);
    CHECK_EQ(r.get32(v.entry + 8), kNodeA);
    CHECK_EQ(r.get32(v.entry), kData + 0x180u);
    CHECK_EQ(g_exec.vector_lines(), 0x0040u);
    g_exec.give_back_vectors_of(kA);
    CHECK(v.is_system());
    g_exec.set_this_task(0);
}

// The interrupt mask of the code the handlers interrupt holds: a line at or
// below it waits, and one above runs at its own level.
void vector_handlers_keep_to_the_interrupt_mask() {
    Rig r;
    VectorRig v(r);
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kNode = kData + 0x100;
    constexpr u32 kCount = kData + 0x180;
    put_interrupt(r, kNode, kCount, VectorRig::kClears);
    r.put32(kCount, 0);
    v.set(kTask, kNode);
    r.put16(VectorRig::kIntreq, 0x0040);
    for (const u16 sr : {0x2700, 0x2300, 0x0300}) {
        r.cpu().sr = sr;
        ExecTest::serve_interrupts(g_exec);
        CHECK_EQ(r.get32(kCount), 0u);
        CHECK_EQ(ExecTest::interrupts_due(g_exec), ~0ull);
        CHECK_EQ(r.cpu().sr, sr);
    }
    r.cpu().sr = 0x2200;
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK_EQ(r.get16(VectorRig::kSr) & 0x2700u, 0x2300u);
    CHECK_EQ(r.cpu().sr, 0x2200u);
    r.cpu().sr = 0x0000;
    g_exec.give_back_vectors_of(kTask);
    g_exec.set_this_task(0);
}

// A handler that faults after its Interrupt was taken off leaves the entry
// as it then is: here the system's, which the handler put back itself.
void a_faulting_handler_already_given_back_leaves_the_entry() {
    Rig r;
    VectorRig v(r);
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kNode = kData + 0x100;
    constexpr u32 kGivesBack = kSub + 0x100;
    // MOVEQ #6,D0 ; LEA kSystemNode,A1 ; JSR SetIntVector(A6) ; ILLEGAL
    r.code(kGivesBack, {0x7006, 0x43F9, 0x0000, VectorRig::kSystemNode & 0xFFFF, 0x4EAE,
                        disp(exec_lvo::SetIntVector), 0x4AFC});
    put_interrupt(r, kNode, 0, kGivesBack);
    v.set(kTask, kNode);
    r.put16(VectorRig::kIntreq, 0x0040);
    g_lines.clear();
    ExecTest::serve_interrupts(g_exec);
    CHECK(logged_containing("exec: took the handler of interrupt 6 off"));
    CHECK(v.is_system());
    CHECK_EQ(g_exec.vector_lines(), 0u);
    g_exec.set_this_task(0);
}

// An Interrupt that interrupt code puts in place, here a vertical blank
// server, belongs to the program whose code it calls, not to whichever task
// the server ran in: none when no program's code holds it.
void an_interrupt_set_by_interrupt_code_belongs_to_its_code() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    VectorRig v(r);
    constexpr u32 kOutside = kData + 0x100;
    constexpr u32 kInside = kData + 0x600;
    constexpr u32 kServer = kData + 0x700;
    constexpr u32 kServerCode = kSub + 0x200;
    constexpr u32 kProgramHandler = 0x1C00;  // in program_segment's code
    r.code(kProgramHandler, {0x4E75});
    put_interrupt(r, kOutside, 0, VectorRig::kClears);
    put_interrupt(r, kInside, 0, kProgramHandler);
    const auto server_sets = [&](u32 node) {
        // MOVEQ #6,D0 ; LEA node,A1 ; JSR SetIntVector(A6) ; MOVEQ #0,D0 ; RTS
        r.code(kServerCode, {0x7006, 0x43F9, static_cast<u16>(node >> 16),
                             static_cast<u16>(node), 0x4EAE, disp(exec_lvo::SetIntVector),
                             0x7000, 0x4E75});
        g_jit.flush();
        // The servers run inline in the boot task, as under its Forbid.
        g_exec.set_this_task(boot);
        g_exec.call_vertb_servers();
    };
    put_interrupt(r, kServer, 0, kServerCode);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);

    server_sets(kOutside);
    CHECK_EQ(r.get32(v.entry + 8), kOutside);
    g_exec.give_back_vectors_of(boot);
    CHECK_EQ(r.get32(v.entry + 8), kOutside);
    CHECK_EQ(v.set(boot, VectorRig::kSystemNode), kOutside);
    CHECK(v.is_system());

    server_sets(kInside);
    CHECK_EQ(r.get32(v.entry + 8), kInside);
    g_exec.give_back_vectors_of(boot);
    CHECK(v.is_system());
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
}

void vertical_blank_servers_run_in_priority_order() {
    Rig r;
    constexpr u32 kLow = kData + 0x100;
    constexpr u32 kHigh = kData + 0x140;
    constexpr u32 kStop = kData + 0x180;
    constexpr u32 kCounts = kData + 0x200;
    constexpr u32 kCountCode = kSub;
    constexpr u32 kStopCode = kSub + 0x40;
    // ADDQ.L #1,(A1) ; MOVEQ #0,D0 ; RTS, and MOVEQ #1,D0 ; RTS.
    r.code(kCountCode, {0x5291, 0x7000, 0x4E75});
    r.code(kStopCode, {0x7001, 0x4E75});
    const auto server = [&](u32 node, i8 pri, u32 data, u32 code) {
        for (u32 i = 0; i < 22; ++i) {
            r.put8(node + i, 0);
        }
        r.put8(node + LN_TYPE, NT_INTERRUPT);
        r.put8(node + LN_PRI, static_cast<u8>(pri));
        r.put32(node + 14, data);
        r.put32(node + 18, code);
    };
    server(kLow, -5, kCounts, kCountCode);
    server(kHigh, 10, kCounts + 4, kCountCode);
    r.put32(kCounts, 0);
    r.put32(kCounts + 4, 0);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kLow;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kHigh;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    const u32 list = r.get32(g_exec.exec_base() + 84 + 5 * 12);
    CHECK(list != 0);
    CHECK_EQ(r.get32(list + LH_HEAD), kHigh);
    CHECK_EQ(r.get32(kHigh + LN_SUCC), kLow);

    r.cpu().a[6] = 0x1234;
    g_exec.call_vertb_servers();
    CHECK_EQ(r.get32(kCounts), 1u);
    CHECK_EQ(r.get32(kCounts + 4), 1u);
    CHECK_EQ(r.cpu().a[6], 0x1234u);

    // ILLEGAL: a server that faults leaves the chain, the others run on.
    r.code(kStopCode, {0x4AFC});
    server(kStop, 0, 0, kStopCode);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kStop;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    g_exec.call_vertb_servers();
    CHECK_EQ(r.get32(kCounts), 2u);
    CHECK_EQ(r.get32(kCounts + 4), 2u);
    CHECK_EQ(r.get32(kHigh + LN_SUCC), kLow);

    r.cpu().d[0] = 5;
    r.cpu().a[1] = kHigh;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    g_exec.call_vertb_servers();
    CHECK_EQ(r.get32(kCounts), 3u);
    CHECK_EQ(r.get32(kCounts + 4), 2u);
    // The chain leaves Disable as it found it.
    CHECK_EQ(r.get8(g_exec.exec_base() + IDNestCnt), 0xFFu);
}

// An Interrupt for AddIntServer at node, with its priority, data and code.
void put_server(Rig& r, u32 node, i8 pri, u32 data, u32 code) {
    for (u32 i = 0; i < 22; ++i) {
        r.put8(node + i, 0);
    }
    r.put8(node + LN_TYPE, NT_INTERRUPT);
    r.put8(node + LN_PRI, static_cast<u8>(pri));
    r.put32(node + 14, data);
    r.put32(node + 18, code);
}

// The first copper server turns its line on and the last one removed turns
// it off; the other chains leave the line alone.
void copper_servers_turn_their_line_on_and_off() {
    Rig r;
    constexpr u32 kFirst = kData + 0x100;
    constexpr u32 kSecond = kData + 0x140;
    constexpr u32 kIntreq = kData + 0x18C;
    constexpr u32 kWrites = kData + 0x190;
    r.code(kSub, {0x4E75});
    put_server(r, kFirst, 0, 0, kSub);
    put_server(r, kSecond, 0, 0, kSub);
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    FakeLines lines{&r, kIntreq, kWrites, 0xC040};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kFirst;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    CHECK_EQ(lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);
    CHECK_EQ(g_exec.served_vector_lines(0) & 0x0010u, 0x0010u);

    r.cpu().d[0] = 4;
    r.cpu().a[1] = kSecond;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kFirst;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    CHECK_EQ(lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);

    r.cpu().d[0] = 4;
    r.cpu().a[1] = kSecond;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    CHECK_EQ(lines.intena & 0x0010u, 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // A vertical blank server leaves INTENA's copper bit as it is.
    const u32 enables = lines.enables;
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kFirst;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    CHECK_EQ(lines.enables, enables);
    CHECK_EQ(lines.intena & 0x0010u, 0u);
    r.cpu().d[0] = 5;
    r.cpu().a[1] = kFirst;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    CHECK_EQ(lines.enables, enables);
}

// A copper request calls its servers by priority with their data in A1,
// and the request is cleared after the last of them has run.
void copper_servers_run_by_priority_and_are_acknowledged_after() {
    Rig r;
    constexpr u32 kHighNode = kData + 0x100;
    constexpr u32 kLowNode = kData + 0x140;
    constexpr u32 kIntreq = kData + 0x18C;
    constexpr u32 kWrites = kData + 0x190;
    constexpr u32 kHighCount = kData + 0x200;
    constexpr u32 kLowCount = kData + 0x204;
    constexpr u32 kHighA1 = kData + 0x208;
    constexpr u32 kLowA1 = kData + 0x20C;
    constexpr u32 kHighSeen = kData + 0x210;
    constexpr u32 kLowSeen = kData + 0x214;
    constexpr u32 kOrder = kData + 0x218;
    constexpr u32 kHighCode = kSub;
    constexpr u32 kLowCode = kSub + 0x40;
    // ADDQ.L #1,(A1) ; MOVE.L A1,seen ; MOVE.W kIntreq,D0 ;
    // MOVE.W D0,seenIntreq ; MOVEQ #marker,D0 ; MOVE.L D0,kOrder ;
    // MOVEQ #0,D0 ; RTS
    r.code(kHighCode, {0x5291, 0x23C9, 0x0000, static_cast<u16>(kHighA1), 0x3039, 0x0000,
                       static_cast<u16>(kIntreq), 0x33C0, 0x0000,
                       static_cast<u16>(kHighSeen), 0x7001, 0x23C0, 0x0000,
                       static_cast<u16>(kOrder), 0x7000, 0x4E75});
    r.code(kLowCode, {0x5291, 0x23C9, 0x0000, static_cast<u16>(kLowA1), 0x3039, 0x0000,
                      static_cast<u16>(kIntreq), 0x33C0, 0x0000,
                      static_cast<u16>(kLowSeen), 0x7002, 0x23C0, 0x0000,
                      static_cast<u16>(kOrder), 0x7000, 0x4E75});
    put_server(r, kLowNode, -5, kLowCount, kLowCode);
    put_server(r, kHighNode, 10, kHighCount, kHighCode);
    r.put32(kHighCount, 0);
    r.put32(kLowCount, 0);
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    FakeLines lines{&r, kIntreq, kWrites, 0xC050};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kLowNode;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kHighNode;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    const u32 list = r.get32(r.base() + IntVects + 4 * IV_SIZE);
    CHECK(r.walk(list) == (std::vector<u32>{kHighNode, kLowNode}));

    r.put16(kIntreq, 0x0010);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kHighCount), 1u);
    CHECK_EQ(r.get32(kLowCount), 1u);
    CHECK_EQ(r.get32(kHighA1), kHighCount);
    CHECK_EQ(r.get32(kLowA1), kLowCount);
    CHECK_EQ(r.get32(kOrder), 2u);
    CHECK_EQ(r.get16(kHighSeen), 0x0010u);
    CHECK_EQ(r.get16(kLowSeen), 0x0010u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(lines.clears, 1u);
}

// A copper server that returns with Z clear ends the walk; the vertical
// blank calls all of its servers whatever Z says.
void a_copper_server_with_z_clear_ends_the_walk() {
    Rig r;
    constexpr u32 kFirst = kData + 0x100;
    constexpr u32 kStop = kData + 0x140;
    constexpr u32 kLast = kData + 0x180;
    constexpr u32 kIntreq = kData + 0x1C0;
    constexpr u32 kWrites = kData + 0x1C4;
    constexpr u32 kCounts = kData + 0x200;
    constexpr u32 kCountCode = kSub;
    constexpr u32 kStopCode = kSub + 0x40;
    // ADDQ.L #1,(A1) ; MOVEQ #0,D0 ; RTS, and ADDQ.L #1,(A1) ; MOVEQ #1,D0 ; RTS.
    r.code(kCountCode, {0x5291, 0x7000, 0x4E75});
    r.code(kStopCode, {0x5291, 0x7001, 0x4E75});
    put_server(r, kFirst, 10, kCounts, kCountCode);
    put_server(r, kStop, 5, kCounts + 4, kStopCode);
    put_server(r, kLast, 0, kCounts + 8, kCountCode);
    for (u32 i = 0; i < 3; ++i) {
        r.put32(kCounts + i * 4, 0);
    }
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    FakeLines lines{&r, kIntreq, kWrites, 0xC050};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    for (const u32 node : {kLast, kStop, kFirst}) {
        r.cpu().d[0] = 4;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    }
    r.put16(kIntreq, 0x0010);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kCounts), 1u);
    CHECK_EQ(r.get32(kCounts + 4), 1u);
    CHECK_EQ(r.get32(kCounts + 8), 0u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(lines.clears, 1u);

    for (const u32 node : {kLast, kStop, kFirst}) {
        r.cpu().d[0] = 4;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    }
    r.put32(kCounts + 4, 0);
    r.put32(kCounts + 8, 0);
    for (const u32 node : {kStop, kLast}) {
        r.cpu().d[0] = 5;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    }
    g_exec.call_vertb_servers();
    CHECK_EQ(r.get32(kCounts + 4), 1u);
    CHECK_EQ(r.get32(kCounts + 8), 1u);
    for (const u32 node : {kStop, kLast}) {
        r.cpu().d[0] = 5;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    }
}

// A copper server that does not return leaves its chain; if it was the
// last the line goes off.
void a_copper_server_that_does_not_return_leaves_its_chain() {
    Rig r;
    constexpr u32 kFault = kData + 0x100;
    constexpr u32 kGood = kData + 0x140;
    constexpr u32 kIntreq = kData + 0x18C;
    constexpr u32 kWrites = kData + 0x190;
    constexpr u32 kCount = kData + 0x200;
    constexpr u32 kGoodCode = kSub;
    constexpr u32 kFaultCode = kSub + 0x40;
    r.code(kGoodCode, {0x5291, 0x7000, 0x4E75});
    r.code(kFaultCode, {0x4AFC});
    put_server(r, kFault, 10, kCount, kFaultCode);
    put_server(r, kGood, 0, kCount, kGoodCode);
    r.put32(kCount, 0);
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    FakeLines lines{&r, kIntreq, kWrites, 0xC040};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kFault;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kGood;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    const u32 list = r.get32(r.base() + IntVects + 4 * IV_SIZE);
    r.put16(kIntreq, 0x0010);
    g_lines.clear();
    ExecTest::serve_interrupts(g_exec);
    CHECK(logged_containing("exec: took the copper server at"));
    CHECK(r.walk(list) == std::vector<u32>{kGood});
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);

    // The only server faults and its chain is left empty: the line goes off.
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kGood;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kFault;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    CHECK_EQ(lines.intena & 0x0010u, 0x0010u);
    r.put16(kIntreq, 0x0010);
    ExecTest::serve_interrupts(g_exec);
    CHECK(r.walk(list).empty());
    CHECK_EQ(lines.intena & 0x0010u, 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);
}

// A SetIntVector on the copper's line takes the line from its server chain
// and gives it back when the vector goes.
void a_set_int_vector_on_the_copper_wins_over_its_server_chain() {
    Rig r;
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kServer = kData + 0x100;
    constexpr u32 kNode = kData + 0x140;
    constexpr u32 kSystemNode = kData + 0x180;
    constexpr u32 kIntreq = kData + 0x18C;
    constexpr u32 kWrites = kData + 0x190;
    constexpr u32 kServerCount = kData + 0x200;
    constexpr u32 kHandlerCount = kData + 0x204;
    constexpr u32 kServerCode = kSub;
    constexpr u32 kHandlerCode = kSub + 0x40;
    constexpr u32 kSystemCode = kSub + 0x80;
    r.code(kServerCode, {0x5291, 0x7000, 0x4E75});  // ADDQ.L #1,(A1) ; MOVEQ #0,D0 ; RTS
    // ADDQ.L #1,(A1) ; CLR.W kIntreq ; RTS
    r.code(kHandlerCode, {0x5291, 0x4279, 0x0000, static_cast<u16>(kIntreq), 0x4E75});
    r.code(kSystemCode, {0x4E75});
    put_server(r, kServer, 0, kServerCount, kServerCode);
    put_interrupt(r, kNode, kHandlerCount, kHandlerCode);
    r.put32(kServerCount, 0);
    r.put32(kHandlerCount, 0);
    r.put16(kIntreq, 0);
    r.put32(kWrites, 0);
    const u32 entry = g_exec.exec_base() + IntVects + 4 * IV_SIZE;
    r.put32(entry, 0x5A5A);
    r.put32(entry + 4, kSystemCode);
    r.put32(entry + 8, kSystemNode);
    FakeLines lines{&r, kIntreq, kWrites, 0xC050};
    g_exec.set_chip_lines(Exec::ChipLines{&fake_requests, &fake_due_us, &fake_enter,
                                          &fake_writes, &lines, nullptr, &fake_enable,
                                          &fake_clear});
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    const u32 list = r.get32(entry);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);

    g_exec.set_this_task(kTask);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kSystemNode);
    CHECK_EQ(r.get32(entry + 8), kNode);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);
    r.put16(kIntreq, 0x0010);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kHandlerCount), 1u);
    CHECK_EQ(r.get32(kServerCount), 0u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(lines.clears, 0u);

    // Giving the vector back lets the chain serve the line again.
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kSystemNode;
    CHECK_EQ(r.exec(exec_lvo::SetIntVector), ExitReason::Halt);
    CHECK_EQ(r.get32(entry), list);
    CHECK_EQ(r.get32(entry + 4), kSystemCode);
    CHECK_EQ(r.get32(entry + 8), kSystemNode);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);
    r.put16(kIntreq, 0x0010);
    ExecTest::serve_interrupts(g_exec);
    CHECK_EQ(r.get32(kServerCount), 1u);
    CHECK_EQ(r.get32(kHandlerCount), 1u);
    CHECK_EQ(r.get16(kIntreq), 0u);
    CHECK_EQ(lines.clears, 1u);

    r.cpu().d[0] = 4;
    r.cpu().a[1] = kServer;
    CHECK_EQ(r.exec(exec_lvo::RemIntServer), ExitReason::Halt);
    CHECK_EQ(lines.intena & 0x0010u, 0u);
    g_exec.set_this_task(0);
}

// RemIntServer of the last server leaves the line to the handler
// SetIntVector put in place, and it goes off when that handler does.
void a_handler_keeps_the_copper_line_its_chain_gives_up() {
    Rig r;
    VectorRig v(r);
    constexpr u32 kTask = kData + 0x400;
    constexpr u32 kServer = kData + 0x100;
    constexpr u32 kNode = kData + 0x140;
    r.code(kSub, {0x7000, 0x4E75});
    put_server(r, kServer, 0, 0, kSub);
    put_interrupt(r, kNode, 0, kSub);
    const u32 system = r.get32(g_exec.exec_base() + IntVects + 4 * IV_SIZE + 8);
    const auto call = [&r](u32 lvo, u32 node) {
        r.cpu().d[0] = 4;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(lvo), ExitReason::Halt);
    };
    v.lines.intena = 0xC000;
    call(exec_lvo::AddIntServer, kServer);
    g_exec.set_this_task(kTask);
    call(exec_lvo::SetIntVector, kNode);
    call(exec_lvo::RemIntServer, kServer);
    CHECK_EQ(v.lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);
    call(exec_lvo::SetIntVector, system);
    CHECK_EQ(v.lines.intena & 0x0010u, 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);

    // A server added meanwhile keeps the line on past the handler.
    call(exec_lvo::AddIntServer, kServer);
    call(exec_lvo::SetIntVector, kNode);
    call(exec_lvo::RemIntServer, kServer);
    call(exec_lvo::AddIntServer, kServer);
    g_exec.give_back_vectors_of(kTask);
    CHECK_EQ(v.lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);
    call(exec_lvo::RemIntServer, kServer);
    CHECK_EQ(v.lines.intena & 0x0010u, 0u);
    g_exec.set_this_task(0);
}

// The copper's servers whose Interrupt, code or data lies in a program's
// code go with the task that started it, before the code is unloaded: not
// with a task it added, and not those in memory it left allocated.
void an_ended_program_gives_back_its_copper_servers() {
    Rig r;
    VectorRig v(r);
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData + 0x800);
    constexpr u32 kSegmentNode = 0x1F00;  // in program_segment's code
    constexpr u32 kSegmentCode = 0x1F40;
    constexpr u32 kSegmentData = 0x1F80;
    constexpr u32 kOutsideNode = kData + 0x100;
    r.code(kSub, {0x7000, 0x4E75});
    r.code(kSegmentCode, {0x7000, 0x4E75});
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 child = setup_child_task(r, kData + 0xA00, kData + 0x2000, 0, "child", kNames);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x2000;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(g_exec.program_of(child), g_exec.program_of(boot));
    const u32 resident = program_alloc_mem(r, 32);
    const u32 calls_segment = program_alloc_mem(r, 32);
    const u32 uses_segment = program_alloc_mem(r, 32);
    put_server(r, kSegmentNode, 9, 0, kSub);
    put_server(r, calls_segment, 8, 0, kSegmentCode);
    put_server(r, uses_segment, 7, kSegmentData, kSub);
    put_server(r, resident, 6, 0, kSub);
    put_server(r, kOutsideNode, 5, 0, kSub);
    const std::vector<u32> all{kSegmentNode, calls_segment, uses_segment, resident,
                               kOutsideNode};
    for (const u32 node : all) {
        r.cpu().d[0] = 4;
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    }
    const u32 list = r.get32(r.base() + IntVects + 4 * IV_SIZE);

    g_exec.give_back_vectors_of(child);
    CHECK(r.walk(list) == all);
    g_exec.give_back_vectors_of(boot);
    CHECK(r.walk(list) == (std::vector<u32>{resident, kOutsideNode}));
    CHECK_EQ(v.lines.intena & 0x0010u, 0x0010u);
    CHECK_EQ(g_exec.vector_lines(), 0x0010u);

    // The code is unloaded by now, and its memory another's.
    put_server(r, kSegmentNode, 9, 0, kSub);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = kSegmentNode;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    g_exec.give_back_vectors_of(boot);
    g_exec.end_program(boot);
    CHECK(r.walk(list) == (std::vector<u32>{kSegmentNode, resident, kOutsideNode}));
    g_exec.set_this_task(0);
}

// The system monitor's End frees a program's blocks: the servers in them go
// too, and the line with the last one.
void a_program_the_monitor_ends_gives_back_all_its_copper_servers() {
    Rig r;
    VectorRig v(r);
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r, kData + 0x800);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    r.code(kSub, {0x7000, 0x4E75});
    const u32 node = program_alloc_mem(r, 32);
    put_server(r, node, 0, 0, kSub);
    r.cpu().d[0] = 4;
    r.cpu().a[1] = node;
    CHECK_EQ(r.exec(exec_lvo::AddIntServer), ExitReason::Halt);
    const u32 list = r.get32(r.base() + IntVects + 4 * IV_SIZE);
    CHECK_EQ(v.lines.intena & 0x0010u, 0x0010u);
    end_boot_code_from_the_monitor(r, boot);
    CHECK(r.walk(list).empty());
    CHECK_EQ(v.lines.intena & 0x0010u, 0u);
    CHECK_EQ(g_exec.vector_lines(), 0u);
    g_exec.end_program(boot);
    g_exec.set_this_task(0);
}

// --- RemLibrary, SumKickData, SetSR, AddMemList and Debug ----------------

u32 g_expunge_calls = 0;
u32 g_expunge_a6 = 0;

void test_expunge(void*, Machine& m) {
    ++g_expunge_calls;
    g_expunge_a6 = m.cpu.a[6];
    native::set_result(m, 0x5A5A5A5Au);
}

void rem_library_calls_the_expunge_vector() {
    Rig r;
    const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr},
                                {test_expunge, "Expunge"}};
    const u32 lib = g_exec.make_native_library("gone.library", 1, fns, 3);
    CHECK(lib != 0);
    g_expunge_calls = 0;
    r.cpu().a[1] = lib;
    CHECK_EQ(r.exec(exec_lvo::RemLibrary), ExitReason::Halt);
    CHECK_EQ(g_expunge_calls, 1u);
    CHECK_EQ(g_expunge_a6, lib);
    CHECK_EQ(r.cpu().d[0], 0x5A5A5A5Au);
    // The seglist Expunge gave back is one exec did not load: the library
    // stays where its Expunge left it.
    CHECK(r.walk(r.base() + LibList) == (std::vector<u32>{r.base(), lib}));
    // A null library faults as a null device does.
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::RemLibrary), ExitReason::BusError);
}

u32 sum_kick_data(Rig& r) {
    CHECK_EQ(r.exec(exec_lvo::SumKickData), ExitReason::Halt);
    return r.cpu().d[0];
}

void sum_kick_data_adds_the_mem_lists_and_tag_arrays() {
    Rig r;
    const u32 list = kData + 0x200;
    const u32 list2 = kData + 0x240;
    const u32 tags = kData + 0x300;
    const u32 more_tags = kData + 0x380;
    CHECK_EQ(sum_kick_data(r), 0u);
    r.put32(list + LN_SUCC, list2);
    r.put16(list + ML_NUMENTRIES, 2);
    r.put32(list + ML_ME + 0 * ME_SIZE + ME_ADDR, 0x11111111);
    r.put32(list + ML_ME + 0 * ME_SIZE + ME_LENGTH, 0x100);
    r.put32(list + ML_ME + 1 * ME_SIZE + ME_ADDR, 0x22222222);
    r.put32(list + ML_ME + 1 * ME_SIZE + ME_LENGTH, 0x200);
    r.put32(list2 + LN_SUCC, 0);
    r.put16(list2 + ML_NUMENTRIES, 1);
    r.put32(list2 + ML_ME + ME_ADDR, 0x33333333);
    r.put32(list2 + ML_ME + ME_LENGTH, 0x300);
    r.put32(tags + 0, 0x44444444);
    r.put32(tags + 4, 0x80000000u | more_tags);
    r.put32(more_tags + 0, 0x55555555);
    r.put32(more_tags + 4, 0);
    r.put32(r.base() + KickMemPtr, list);
    r.put32(r.base() + KickTagPtr, tags);
    const u32 expected = list + 2u + 0x11111111u + 0x100u + 0x22222222u + 0x200u +
                         list2 + 1u + 0x33333333u + 0x300u + 0x44444444u + 0x55555555u;
    CHECK_EQ(sum_kick_data(r), expected);
    // The checksum is returned, not stored in ExecBase.
    r.put32(r.base() + KickCheckSum, 0xDEADBEEF);
    CHECK_EQ(sum_kick_data(r), expected);
    CHECK_EQ(r.get32(r.base() + KickCheckSum), 0xDEADBEEFu);
}

void sum_kick_data_bounds_cycles_and_bad_pointers() {
    Rig r;
    const u32 list = kData + 0x400;
    r.put32(list + LN_SUCC, list);
    r.put16(list + ML_NUMENTRIES, 1);
    r.put32(list + ML_ME + ME_ADDR, 1);
    r.put32(list + ML_ME + ME_LENGTH, 2);
    r.put32(r.base() + KickMemPtr, list);
    const u32 per_list = list + 1u + 1u + 2u;
    CHECK_EQ(sum_kick_data(r), per_list * 4096u);
    CHECK(logged_containing("has no end"));
    // An array that links to itself.
    const u32 tags = kData + 0x500;
    r.put32(tags, 0x80000000u | tags);
    r.put32(r.base() + KickMemPtr, 0);
    r.put32(r.base() + KickTagPtr, tags);
    g_lines.clear();
    CHECK_EQ(sum_kick_data(r), 0u);
    CHECK(logged_containing("has no end"));
    // The walks share one bound on the longwords they add, so that long
    // lists that link back to themselves cannot keep it going for minutes.
    constexpr u32 kLong = 0x100000;
    constexpr u32 kEntries = 1024;
    r.put32(kLong + LN_SUCC, kLong);
    r.put16(kLong + ML_NUMENTRIES, kEntries);
    for (u32 i = 0; i < kEntries; ++i) {
        r.put32(kLong + ML_ME + i * ME_SIZE + ME_ADDR, 1);
        r.put32(kLong + ML_ME + i * ME_SIZE + ME_LENGTH, 0);
    }
    r.put32(r.base() + KickMemPtr, kLong);
    r.put32(r.base() + KickTagPtr, 0);
    g_lines.clear();
    CHECK_EQ(sum_kick_data(r), (kLong + kEntries + kEntries) * 1024u);
    CHECK(logged_containing("has no end"));
    constexpr u32 kLongTags = 0x200000;
    for (u32 i = 0; i < 512; ++i) {
        r.put32(kLongTags + i * 4, 1);
    }
    r.put32(kLongTags + 512 * 4, 0x80000000u | kLongTags);
    r.put32(r.base() + KickMemPtr, 0);
    r.put32(r.base() + KickTagPtr, kLongTags);
    g_lines.clear();
    CHECK_EQ(sum_kick_data(r), 1u << 20);
    CHECK(logged_containing("has no end"));
    // A pointer outside guest memory ends the run at the read.
    r.put32(r.base() + KickTagPtr, 0);
    r.put32(r.base() + KickMemPtr, kTestGuestBytes - 4);
    r.cpu().d[0] = 0x1234;
    CHECK_EQ(r.exec(exec_lvo::SumKickData), ExitReason::BusError);
    CHECK_EQ(r.cpu().d[0], 0x1234u);
}

void set_sr_changes_the_condition_codes_only() {
    Rig r;
    r.cpu().sr = 0x2700;
    r.cpu().d[0] = 0x0012;
    r.cpu().d[1] = 0x1F;
    CHECK_EQ(r.exec(exec_lvo::SetSR), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x2700u);
    CHECK_EQ(r.cpu().sr, 0x2712u);
    // The mask may name the whole register, but only the condition codes
    // are the caller's to change: bits 5 to 7 do not exist on a 68000.
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 0xFFFF;
    CHECK_EQ(r.exec(exec_lvo::SetSR), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x2712u);
    CHECK_EQ(r.cpu().sr, 0x271Fu);
    // Supervisor state and interrupt level stay as they were.
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0x2700;
    CHECK_EQ(r.exec(exec_lvo::SetSR), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x271Fu);
    CHECK_EQ(r.cpu().sr, 0x271Fu);
    // A mask of 0 gives the register back and changes nothing.
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::SetSR), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x271Fu);
    CHECK_EQ(r.cpu().sr, 0x271Fu);
}

void add_mem_list_makes_the_region_allocatable() {
    Rig r;
    // Memory past fast memory and below the hardware's addresses is no
    // region's: it is what the call can add.
    CHECK(g_exec.init(r.m, kFreeStart, 0x400000, 0x600000));
    constexpr u32 kBase = 0x700000;
    constexpr u32 kBytes = 0x1000;
    const u32 fast = r.get32(r.base() + MemList + LH_HEAD);
    const u32 chip = r.get32(fast + LN_SUCC);
    const u32 name = r.str(kData + 0x600, "added memory");
    const u32 before = g_exec.free_bytes();
    r.cpu().d[0] = kBytes;
    r.cpu().d[1] = MEMF_PUBLIC;
    r.cpu().d[2] = 5;
    r.cpu().a[0] = kBase;
    r.cpu().a[1] = name;
    CHECK_EQ(r.exec(exec_lvo::AddMemList), ExitReason::Halt);
    CHECK_EQ(r.get8(kBase + LN_TYPE), NT_MEMORY);
    CHECK_EQ(r.get8(kBase + LN_PRI), 5u);
    CHECK_EQ(r.get16(kBase + MH_ATTRIBUTES), MEMF_PUBLIC);
    CHECK_EQ(r.get32(kBase + LN_NAME), name);
    CHECK_EQ(r.get32(kBase + MH_FIRST), kBase + MH_SIZE);
    CHECK_EQ(r.get32(kBase + MH_LOWER), kBase + MH_SIZE);
    CHECK_EQ(r.get32(kBase + MH_UPPER), kBase + kBytes);
    CHECK_EQ(r.get32(kBase + MH_FREE), kBytes - MH_SIZE);
    CHECK_EQ(r.get32(kBase + MH_SIZE + MC_NEXT), 0u);
    CHECK_EQ(r.get32(kBase + MH_SIZE + MC_BYTES), kBytes - MH_SIZE);
    CHECK(r.walk(r.base() + MemList) == (std::vector<u32>{kBase, fast, chip}));
    CHECK_EQ(g_exec.free_bytes(), before + kBytes - MH_SIZE);
    // The highest priority region is where AllocMem looks first.
    r.cpu().d[0] = 100;
    r.cpu().d[1] = MEMF_ANY;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 block = r.cpu().d[0];
    CHECK_EQ(block, kBase + MH_SIZE);
    CHECK_EQ(r.get32(kBase + MH_FREE), kBytes - MH_SIZE - 104);
    r.cpu().a[1] = block;
    r.cpu().d[0] = 100;
    CHECK_EQ(r.exec(exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(r.get32(kBase + MH_FREE), kBytes - MH_SIZE);
    CHECK_EQ(g_exec.free_bytes(), before + kBytes - MH_SIZE);
}

// A program that takes what MemList names, from a region's header on, must
// find none of the system's memory there.
void hiding_system_memory_leaves_mem_list_only_the_free_end() {
    Rig r;
    CHECK(g_exec.init(r.m, kFreeStart, 0x400000, 0x600000));
    const u32 fast = r.get32(r.base() + MemList + LH_HEAD);
    const u32 chip = r.get32(fast + LN_SUCC);
    const u32 early = g_exec.alloc_mem(256, MEMF_PUBLIC);
    const u32 hole = g_exec.alloc_mem(64, MEMF_PUBLIC);
    const u32 late = g_exec.alloc_mem(256, MEMF_PUBLIC);
    g_exec.free_mem(hole, 64);
    const u32 before = g_exec.free_bytes();

    g_exec.hide_system_memory();

    const u32 open = r.get32(r.base() + MemList + LH_HEAD);
    CHECK(open > r.base() && open > early && open > late);
    CHECK(r.walk(r.base() + MemList) == (std::vector<u32>{open, chip}));
    CHECK_EQ(r.get32(open + MH_LOWER), open + MH_SIZE);
    CHECK_EQ(r.get32(open + MH_FIRST), open + MH_SIZE);
    CHECK_EQ(r.get32(open + MH_UPPER), 0x600000u);
    CHECK_EQ(r.get32(open + MH_FREE), 0x600000u - open - MH_SIZE);
    CHECK_EQ(r.get8(open + LN_TYPE), NT_MEMORY);
    CHECK_EQ(r.get32(fast + MH_UPPER), open);
    CHECK_EQ(g_exec.free_bytes(), before - MH_SIZE);

    // New memory comes from what MemList names.
    CHECK(g_exec.alloc_mem(64, MEMF_PUBLIC) >= open + MH_SIZE);
    // What was allocated before can still be given back, and the hole
    // below the header is still there to use.
    const u32 free_now = g_exec.free_bytes();
    CHECK(g_exec.free_mem(early, 256));
    CHECK(g_exec.free_mem(late, 256));
    CHECK_EQ(g_exec.free_bytes(), free_now + 512);
    CHECK(g_lines.empty());
}

void add_mem_list_orders_by_priority_and_holds_eight_regions() {
    Rig r;
    CHECK(g_exec.init(r.m, kFreeStart, 0x400000, 0x600000));
    constexpr u32 kBytes = 0x1000;
    const u32 fast = r.get32(r.base() + MemList + LH_HEAD);
    const u32 chip = r.get32(fast + LN_SUCC);
    const i32 priorities[] = {-20, 10, 0, -10, 5, 0, 1};
    u32 at[7] = {};
    for (u32 i = 0; i < 7; ++i) {
        at[i] = 0x700000 + i * kBytes;
        r.cpu().d[0] = kBytes;
        r.cpu().d[1] = MEMF_PUBLIC | MEMF_FAST;
        r.cpu().d[2] = static_cast<u32>(priorities[i]);
        r.cpu().a[0] = at[i];
        r.cpu().a[1] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddMemList), ExitReason::Halt);
    }
    // The seventh would be a ninth region: the table has room for eight.
    CHECK(r.walk(r.base() + MemList) ==
          (std::vector<u32>{at[1], at[4], fast, at[2], at[5], chip, at[3], at[0]}));
    CHECK_EQ(r.get8(at[6] + LN_TYPE), 0u);
    // AllocMem looks at the regions in the order of the list.
    const u32 whole = kBytes - MH_SIZE;
    r.cpu().d[0] = whole;
    r.cpu().d[1] = MEMF_ANY;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], at[1] + MH_SIZE);
    r.cpu().d[0] = whole;
    r.cpu().d[1] = MEMF_ANY;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], at[4] + MH_SIZE);
    r.cpu().d[0] = whole;
    r.cpu().d[1] = MEMF_ANY;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    CHECK(r.cpu().d[0] >= fast && r.cpu().d[0] < 0x600000);
    // TypeOfMem knows an added region by its attributes.
    r.cpu().a[1] = at[0] + MH_SIZE;
    CHECK_EQ(r.exec(exec_lvo::TypeOfMem), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], MEMF_PUBLIC | MEMF_FAST);
}

void add_mem_list_leaves_bad_ranges_alone() {
    Rig r;
    const std::vector<u32> headers = r.walk(r.base() + MemList);
    const u32 before = g_exec.free_bytes();
    const u32 name = r.str(kData + 0x700, "bad");
    struct Bad {
        u32 base;
        u32 bytes;
    };
    // Below the free memory lie the vectors, the translator's stubs and the
    // boot stack: no region holds them, but they are not free either.
    const Bad bad[] = {{0x2000, MH_SIZE + MC_SIZE - 1}, {0x2004, 0x1000},
                       {kTestGuestBytes - 8, 0x1000}, {0, 0x1000},
                       {headers[0] + 0x800, 0x1000}, {headers[0] - 8, 0x100},
                       {8, 0x1000}, {0x2000, 0x1000}, {kFreeStart - 0x100, 0x100}};
    for (const Bad& one : bad) {
        r.cpu().d[0] = one.bytes;
        r.cpu().d[1] = MEMF_PUBLIC;
        r.cpu().d[2] = 0;
        r.cpu().a[0] = one.base;
        r.cpu().a[1] = name;
        CHECK_EQ(r.exec(exec_lvo::AddMemList), ExitReason::Halt);
    }
    CHECK(r.walk(r.base() + MemList) == headers);
    CHECK_EQ(g_exec.free_bytes(), before);
    CHECK(g_lines.empty());
}

void debug_logs_and_changes_nothing() {
    Rig r;
    r.cpu().d[0] = 0x12345678;
    CHECK_EQ(r.exec(exec_lvo::Debug), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
    CHECK(logged_containing("exec: Debug"));
}

void a_patched_debug_is_called() {
    Rig r;
    // MOVEQ #42,D0 ; RTS
    r.code(kSub, {0x702A, 0x4E75});
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::Debug;
    r.cpu().d[0] = kSub;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    g_jit.flush();
    r.cpu().d[0] = 0;
    CHECK_EQ(r.exec(exec_lvo::Debug), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 42u);
}

// --- FindResident ----------------------------------------------------------

// FindResident of the name at kNames; D0.
u32 find_resident(Rig& r, const char* name) {
    r.cpu().a[1] = r.str(kNames, name);
    CHECK_EQ(r.exec(exec_lvo::FindResident), ExitReason::Halt);
    return r.cpu().d[0];
}

void find_resident_finds_exec_and_the_native_libraries() {
    Rig r;
    const u32 modules = r.get32(r.base() + ResModules);
    const u32 exec_tag = r.get32(modules);
    CHECK_EQ(find_resident(r, "exec.library"), exec_tag);
    // Names compare exactly; unknown ones and NULL give 0.
    CHECK_EQ(find_resident(r, "EXEC.LIBRARY"), 0u);
    CHECK_EQ(find_resident(r, "exec.librar"), 0u);
    CHECK_EQ(find_resident(r, "MorphOS"), 0u);
    r.cpu().a[1] = 0;
    r.cpu().d[0] = 0x1234;
    CHECK_EQ(r.exec(exec_lvo::FindResident), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    // A device made later has its tag too, with its type and version.
    const u32 dev = g_exec.make_native_device("test.device", 7, nullptr, 0);
    CHECK(dev != 0);
    const u32 dev_tag = find_resident(r, "test.device");
    CHECK(dev_tag != 0 && dev_tag != exec_tag);
    CHECK_EQ(r.get32(modules + 4), dev_tag);
    CHECK_EQ(r.get32(modules + 8), 0u);
    CHECK_EQ(r.get8(dev_tag + RT_TYPE), NT_DEVICE);
    CHECK_EQ(r.get8(dev_tag + RT_VERSION), 7u);
    CHECK_EQ(r.get32(dev_tag + RT_NAME), r.get32(dev + LN_NAME));
    // InitResident of such a tag makes nothing.
    r.cpu().a[1] = dev_tag;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::InitResident), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(g_lines.empty());
}

// A tag at at with the name at name_at, or none with name 0.
void put_resident(Rig& r, u32 at, u32 name_at, const char* name) {
    for (u32 i = 0; i < RT_SIZE; ++i) {
        r.put8(at + i, 0);
    }
    r.put16(at + RT_MATCHWORD, RTC_MATCHWORD);
    r.put32(at + RT_MATCHTAG, at);
    r.put32(at + RT_ENDSKIP, at + RT_SIZE);
    r.put32(at + RT_NAME, name != nullptr ? r.str(name_at, name) : 0);
}

void rom_residents_join_the_array_and_are_remembered_as_code() {
    Rig r;
    const u32 modules = r.get32(r.base() + ResModules);
    const u32 exec_tag = r.get32(modules);
    const u32 tag = kData + 0x600;
    put_resident(r, tag, kData + 0x680, "rom.task");
    r.put32(tag + RT_ENDSKIP, tag + 40);
    CHECK(g_exec.add_rom_resident(tag));
    CHECK_EQ(find_resident(r, "rom.task"), tag);
    CHECK_EQ(r.get32(modules + 4), tag);
    CHECK_EQ(r.get32(modules + 8), 0u);
    CHECK(g_exec.in_rom_resident(tag));
    CHECK(g_exec.in_rom_resident(tag + 39));
    CHECK(!g_exec.in_rom_resident(tag + 40));
    CHECK(!g_exec.in_rom_resident(tag - 1));

    // A native device made afterwards follows it on the array.
    const u32 dev = g_exec.make_native_device("after.device", 3, nullptr, 0);
    CHECK(dev != 0);
    const u32 dev_tag = find_resident(r, "after.device");
    CHECK(dev_tag != 0 && dev_tag != exec_tag && dev_tag != tag);
    CHECK_EQ(r.get32(modules + 4), tag);
    CHECK_EQ(r.get32(modules + 8), dev_tag);
    CHECK_EQ(r.get32(modules + 12), 0u);

    // A tag without the match word is refused, with a line in the log.
    g_lines.clear();
    const u32 bad = kData + 0x640;
    put_resident(r, bad, kData + 0x6C0, "bad.task");
    r.put16(bad + RT_MATCHWORD, 0);
    CHECK(!g_exec.add_rom_resident(bad));
    CHECK(logged_containing("ROM resident"));
    CHECK_EQ(r.get32(modules + 4), tag);
    CHECK_EQ(r.get32(modules + 8), dev_tag);
    CHECK_EQ(r.get32(modules + 12), 0u);

    // kMaxRomResidents tags are kept; the next valid one is refused.
    const u32 max = ExecTest::max_rom_residents();
    for (u32 i = 1; i < max; ++i) {
        const u32 more = kData + 0x700 + i * 0x40;
        put_resident(r, more, kData + 0x800 + i * 0x20, "more.task");
        CHECK(g_exec.add_rom_resident(more));
    }
    g_lines.clear();
    const u32 overflow = kData + 0x900;
    put_resident(r, overflow, kData + 0x980, "full.task");
    CHECK(!g_exec.add_rom_resident(overflow));
    CHECK(logged_containing("ROM resident table full"));
}

void find_resident_follows_links_and_bounds_its_walk() {
    Rig r;
    const u32 first = kData + 0x600;
    const u32 second = kData + 0x640;
    const u32 alpha = kData + 0x700;
    const u32 beta = kData + 0x740;
    const u32 nameless = kData + 0x780;
    put_resident(r, alpha, kData + 0x7C0, "alpha.library");
    put_resident(r, beta, kData + 0x7E0, "beta.device");
    put_resident(r, nameless, 0, nullptr);
    r.put32(first + 0, nameless);
    r.put32(first + 4, alpha);
    r.put32(first + 8, 0x80000000u | second);
    r.put32(second + 0, beta);
    r.put32(second + 4, 0);
    r.put32(r.base() + ResModules, first);
    CHECK_EQ(find_resident(r, "alpha.library"), alpha);
    CHECK_EQ(find_resident(r, "beta.device"), beta);
    CHECK_EQ(find_resident(r, "exec.library"), 0u);  // not on this array

    // A link to address 0 ends the walk.
    r.put32(second + 0, 0x80000000u);
    CHECK_EQ(find_resident(r, "beta.device"), 0u);
    // An array that links to itself ends it with a line in the log.
    r.put32(second + 0, 0x80000000u | second);
    CHECK(g_lines.empty());
    CHECK_EQ(find_resident(r, "beta.device"), 0u);
    CHECK(logged_containing("has no end"));
    // No array at all.
    r.put32(r.base() + ResModules, 0);
    CHECK_EQ(find_resident(r, "alpha.library"), 0u);
    // An odd array address ends the program, as the read would on a 68000.
    r.put32(r.base() + ResModules, first + 1);
    r.cpu().a[1] = r.str(kNames, "alpha.library");
    CHECK_EQ(r.exec(exec_lvo::FindResident), ExitReason::AddressError);
}

// --- low memory handlers --------------------------------------------------

constexpr u32 kHandlerA = kData + 0x100;
constexpr u32 kHandlerB = kData + 0x140;
constexpr u32 kHandlerC = kData + 0x180;
constexpr u32 kHandlerDataA = kData + 0x200;
constexpr u32 kHandlerDataB = kData + 0x240;
constexpr u32 kHandlerDataC = kData + 0x280;
// The counter the stamp handlers share, at an address their code names.
constexpr u32 kHandlerCount = kData + 0x500;
static_assert(kHandlerCount == 0x9500);
// More than the guest has: an allocation no memory can meet.
constexpr u32 kTooMuch = 0x02000000;
// Where each handler's code goes.
constexpr u32 kRecorder = kSub;
constexpr u32 kFreer = kSub + 0x40;
constexpr u32 kStamp = kSub + 0x80;
constexpr u32 kTwice = kSub + 0xC0;
constexpr u32 kSelfRemover = kSub + 0x100;
constexpr u32 kRemoverOfB = kSub + 0x140;
constexpr u32 kAlwaysAgain = kSub + 0x180;
constexpr u32 kAllocMemPatch = kSub + 0x1C0;

void clear_guest(Rig& r, u32 at, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        r.put8(at + i, 0);
    }
}

// The Interrupt at node, made and added by AddMemHandler.
void add_handler(Rig& r, u32 node, i8 pri, u32 data, u32 code) {
    make_softint(r, node, pri, data, code);
    r.cpu().a[1] = node;
    CHECK_EQ(r.exec(exec_lvo::AddMemHandler), ExitReason::Halt);
}

// AllocMem or AllocVec, by lvo, of bytes with flags; D0.
u32 try_alloc(Rig& r, u32 lvo, u32 bytes, u32 flags) {
    r.cpu().d[0] = bytes;
    r.cpu().d[1] = flags;
    CHECK_EQ(r.exec(lvo), ExitReason::Halt);
    return r.cpu().d[0];
}

// Records what it was handed in its data: the MemHandlerData's three longs,
// A6 and a count of calls. Did nothing.
void put_recorder(Rig& r) {
    r.code(kRecorder, {0x2290,                  // MOVE.L (A0),(A1)
                       0x2368, 0x0004, 0x0004,  // MOVE.L 4(A0),4(A1)
                       0x2368, 0x0008, 0x0008,  // MOVE.L 8(A0),8(A1)
                       0x234E, 0x000C,          // MOVE.L A6,12(A1)
                       0x52A9, 0x0010,          // ADDQ.L #1,16(A1)
                       0x7000,                  // MOVEQ #0,D0
                       0x4E75});                // RTS
}

void mem_handlers_are_added_and_taken_off() {
    Rig r;
    const u32 list = r.base() + ex_MemHandlers;
    put_recorder(r);
    add_handler(r, kHandlerA, 0, kHandlerDataA, kRecorder);
    add_handler(r, kHandlerB, 5, kHandlerDataB, kRecorder);
    add_handler(r, kHandlerC, 0, kHandlerDataC, kRecorder);
    // By priority, and in the order they came within one.
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerB, kHandlerA, kHandlerC}));
    CHECK(g_lines.empty());
    // Added again: logged, the list unchanged.
    r.cpu().a[1] = kHandlerA;
    CHECK_EQ(r.exec(exec_lvo::AddMemHandler), ExitReason::Halt);
    CHECK(logged_containing("exec: AddMemHandler of a handler already added at"));
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerB, kHandlerA, kHandlerC}));
    // Taken off.
    r.cpu().a[1] = kHandlerA;
    CHECK_EQ(r.exec(exec_lvo::RemMemHandler), ExitReason::Halt);
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerB, kHandlerC}));
    // Taken off again, or one never added, or NULL: logged, nothing changes.
    g_lines.clear();
    for (u32 node : {kHandlerA, kData + 0x300, 0u}) {
        r.cpu().a[1] = node;
        CHECK_EQ(r.exec(exec_lvo::RemMemHandler), ExitReason::Halt);
    }
    CHECK_EQ(g_lines.size(), 3u);
    CHECK(logged_containing("exec: RemMemHandler of a handler not added at"));
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerB, kHandlerC}));
    // AddMemHandler(NULL) ends the program as the null pointer would.
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddMemHandler), ExitReason::BusError);
}

void low_memory_handlers_see_the_request_that_failed() {
    Rig r;
    put_recorder(r);
    clear_guest(r, kHandlerDataA, 20);
    add_handler(r, kHandlerA, 10, kHandlerDataA, kRecorder);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_PUBLIC | MEMF_CLEAR), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 0), kTooMuch);
    CHECK_EQ(r.get32(kHandlerDataA + 4), MEMF_PUBLIC | MEMF_CLEAR);
    CHECK_EQ(r.get32(kHandlerDataA + 8), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 12), r.base());
    CHECK_EQ(r.get32(kHandlerDataA + 16), 1u);
    CHECK_EQ(r.cpu().a[7], kStack);
    // MEMF_NO_EXPUNGE keeps them out; an allocation that succeeds, or one
    // of nothing, calls none.
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_PUBLIC | MEMF_NO_EXPUNGE), 0u);
    CHECK(try_alloc(r, exec_lvo::AllocMem, 64, MEMF_PUBLIC) != 0);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, 0, MEMF_PUBLIC), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 16), 1u);
    // AllocVec calls them with its own size and flags.
    CHECK_EQ(try_alloc(r, exec_lvo::AllocVec, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 0), kTooMuch);
    CHECK_EQ(r.get32(kHandlerDataA + 4), MEMF_ANY);
    CHECK_EQ(r.get32(kHandlerDataA + 16), 2u);
    CHECK(g_lines.empty());
}

void a_low_memory_handler_that_frees_memory_lets_the_allocation_succeed() {
    Rig r;
    // Its data: the block to free, its size and a count of calls. It frees
    // the block and asks for another try.
    r.code(kFreer, {0x52A9, 0x0008,                   // ADDQ.L #1,8(A1)
                    0x2029, 0x0004,                   // MOVE.L 4(A1),D0
                    0x2251,                           // MOVEA.L (A1),A1
                    0x4EAE, disp(exec_lvo::FreeMem),  // JSR FreeMem(A6)
                    0x7001,                           // MOVEQ #MEM_TRY_AGAIN,D0
                    0x4E75});                         // RTS
    r.cpu().d[1] = MEMF_FAST | MEMF_LARGEST;
    CHECK_EQ(r.exec(exec_lvo::AvailMem), ExitReason::Halt);
    const u32 largest = r.cpu().d[0];
    CHECK(largest > 0x1000);
    const u32 block = try_alloc(r, exec_lvo::AllocMem, largest, MEMF_FAST);
    CHECK(block != 0);
    // With no handler the same request fails.
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, largest, MEMF_FAST), 0u);

    r.put32(kHandlerDataA + 0, block);
    r.put32(kHandlerDataA + 4, largest);
    r.put32(kHandlerDataA + 8, 0);
    add_handler(r, kHandlerA, 0, kHandlerDataA, kFreer);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, largest, MEMF_FAST), block);
    CHECK_EQ(r.get32(kHandlerDataA + 8), 1u);
    // The same through AllocVec, which keeps the block's size below it.
    r.put32(kHandlerDataA + 8, 0);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocVec, largest - 8, MEMF_FAST), block + 8);
    CHECK_EQ(r.get32(kHandlerDataA + 8), 1u);
    CHECK_EQ(r.get32(block + 4), largest);
    CHECK(g_lines.empty());
}

void pools_and_entry_lists_run_the_low_memory_handlers() {
    Rig r;
    put_recorder(r);
    clear_guest(r, kHandlerDataA, 20);
    add_handler(r, kHandlerA, 0, kHandlerDataA, kRecorder);

    r.cpu().d[0] = MEMF_ANY;
    r.cpu().d[1] = 4096;
    r.cpu().d[2] = 2048;
    CHECK_EQ(r.exec(exec_lvo::CreatePool), ExitReason::Halt);
    const u32 pool = r.cpu().d[0];
    CHECK(pool != 0);
    r.cpu().a[0] = pool;
    r.cpu().d[0] = kTooMuch;
    CHECK_EQ(r.exec(exec_lvo::AllocPooled), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 16), 1u);

    // A list of one entry that cannot be had.
    constexpr u32 kEntryList = kData + 0x400;
    clear_guest(r, kEntryList, ML_ME + ME_SIZE);
    r.put16(kEntryList + ML_NUMENTRIES, 1);
    r.put32(kEntryList + ML_ME, MEMF_PUBLIC);
    r.put32(kEntryList + ML_ME + ME_LENGTH, kTooMuch);
    r.cpu().a[0] = kEntryList;
    CHECK_EQ(r.exec(exec_lvo::AllocEntry), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], MEMF_PUBLIC | 0x80000000u);
    CHECK_EQ(r.get32(kHandlerDataA + 16), 2u);
}

void low_memory_handlers_run_by_priority() {
    Rig r;
    // Numbers its call in the shared counter and keeps the number at +4.
    r.code(kStamp, {0x52B9, 0x0000, 0x9500,          // ADDQ.L #1,$9500
                    0x2379, 0x0000, 0x9500, 0x0004,  // MOVE.L $9500,4(A1)
                    0x7000,                          // MOVEQ #0,D0
                    0x4E75});                        // RTS
    r.put32(kHandlerCount, 0);
    clear_guest(r, kHandlerDataA, 8);
    clear_guest(r, kHandlerDataB, 8);
    add_handler(r, kHandlerA, -5, kHandlerDataA, kStamp);
    add_handler(r, kHandlerB, 5, kHandlerDataB, kStamp);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataB + 4), 1u);
    CHECK_EQ(r.get32(kHandlerDataA + 4), 2u);
    CHECK_EQ(r.get32(kHandlerCount), 2u);
}

void a_low_memory_handler_that_asks_again_is_called_again() {
    Rig r;
    // Counts its calls at +0, keeps memh_Flags of call n at +4n, asks to
    // try again the first time and did nothing the second.
    r.code(kTwice, {0x5291,                  // ADDQ.L #1,(A1)
                    0x2211,                  // MOVE.L (A1),D1
                    0xE589,                  // LSL.L #2,D1
                    0x23A8, 0x0008, 0x1800,  // MOVE.L 8(A0),0(A1,D1.L)
                    0x7002,                  // MOVEQ #2,D0
                    0x9091,                  // SUB.L (A1),D0
                    0x4E75});                // RTS
    clear_guest(r, kHandlerDataA, 12);
    add_handler(r, kHandlerA, 0, kHandlerDataA, kTwice);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 0), 2u);
    CHECK_EQ(r.get32(kHandlerDataA + 4), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 8), MEMHF_RECYCLE);
    CHECK(g_lines.empty());
}

void a_low_memory_handler_that_always_asks_again_is_let_go() {
    Rig r;
    r.code(kAlwaysAgain, {0x5291, 0x7001, 0x4E75});  // ADDQ.L #1,(A1) ; MOVEQ #1,D0 ; RTS
    put_recorder(r);
    clear_guest(r, kHandlerDataA, 4);
    clear_guest(r, kHandlerDataB, 20);
    add_handler(r, kHandlerA, 1, kHandlerDataA, kAlwaysAgain);
    add_handler(r, kHandlerB, 0, kHandlerDataB, kRecorder);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataA), 1024u);
    CHECK(logged_containing("asks to try again without end"));
    CHECK_EQ(r.get32(kHandlerDataB + 16), 1u);  // the next one still runs
}

void low_memory_handlers_may_take_themselves_and_others_off() {
    Rig r;
    const u32 list = r.base() + ex_MemHandlers;
    // Its data is its own node; counts its calls just past it, takes
    // itself off and says it did all it could.
    r.code(kSelfRemover, {0x52A9, 0x0016,                         // ADDQ.L #1,22(A1)
                          0x4EAE, disp(exec_lvo::RemMemHandler),  // JSR RemMemHandler(A6)
                          0x70FF,                                 // MOVEQ #MEM_ALL_DONE,D0
                          0x4E75});                               // RTS
    put_recorder(r);
    add_handler(r, kHandlerA, 20, kHandlerA, kSelfRemover);
    r.put32(kHandlerA + 22, 0);
    clear_guest(r, kHandlerDataC, 20);
    add_handler(r, kHandlerC, 10, kHandlerDataC, kRecorder);
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerA + 22), 1u);
    CHECK_EQ(r.get32(kHandlerDataC + 16), 1u);
    CHECK(r.walk(list) == std::vector<u32>{kHandlerC});
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerA + 22), 1u);
    CHECK_EQ(r.get32(kHandlerDataC + 16), 2u);

    // One whose data is the next handler takes that one off: it is passed
    // by and the rest still run.
    r.code(kRemoverOfB, {0x4EAE, disp(exec_lvo::RemMemHandler),  // JSR RemMemHandler(A6)
                         0x7000,                                 // MOVEQ #0,D0
                         0x4E75});                               // RTS
    clear_guest(r, kHandlerDataB, 20);
    add_handler(r, kHandlerB, 15, kHandlerDataB, kRecorder);
    add_handler(r, kHandlerA, 30, kHandlerB, kRemoverOfB);
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerA, kHandlerB, kHandlerC}));
    CHECK_EQ(try_alloc(r, exec_lvo::AllocMem, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataB + 16), 0u);
    CHECK_EQ(r.get32(kHandlerDataC + 16), 3u);
    CHECK(r.walk(list) == (std::vector<u32>{kHandlerA, kHandlerC}));
    CHECK(g_lines.empty());
}

void alloc_vec_through_a_patched_alloc_mem_runs_the_handlers_once() {
    Rig r;
    put_recorder(r);
    clear_guest(r, kHandlerDataA, 20);
    add_handler(r, kHandlerA, 0, kHandlerDataA, kRecorder);
    // A patch on AllocMem that jumps to the function it replaced.
    r.code(kAllocMemPatch, {0x4EF9, 0x0000, 0x0000});  // JMP old.L
    r.cpu().a[1] = r.base();
    r.cpu().a[0] = 0 - exec_lvo::AllocMem;
    r.cpu().d[0] = kAllocMemPatch;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    const u32 old = r.cpu().d[0];
    CHECK(old != 0);
    r.put32(kAllocMemPatch + 2, old);
    g_jit.flush();
    CHECK_EQ(try_alloc(r, exec_lvo::AllocVec, kTooMuch, MEMF_ANY), 0u);
    CHECK_EQ(r.get32(kHandlerDataA + 16), 1u);
    // They ran in exec's AllocMem behind the patch, for AllocVec's block
    // with its header.
    CHECK_EQ(r.get32(kHandlerDataA + 0), kTooMuch + 8);
}

void a_monitor_end_takes_the_programs_low_memory_handlers_off() {
    Rig r;
    FakeHostState host{};
    g_exec.set_task_host(make_fake_host(host));
    const u32 boot = make_test_task(r);
    CHECK(g_exec.begin_program(boot, program_segment(r), true) != 0);
    const u32 mine = program_alloc_mem(r, 64);
    const u32 other = kHandlerB;
    r.code(kRecorder, {0x7000, 0x4E75});  // MOVEQ #0,D0 ; RTS
    add_handler(r, mine, 0, 0, kRecorder);
    add_handler(r, other, 0, 0, kRecorder);
    CHECK(r.walk(r.base() + ex_MemHandlers) == (std::vector<u32>{mine, other}));
    end_boot_code_from_the_monitor(r, boot);
    CHECK(r.walk(r.base() + ex_MemHandlers) == std::vector<u32>{other});
    CHECK(logged_containing("exec: taking a low memory handler off"));
    g_exec.end_program(boot);
}

void patched_resident_and_handler_functions_are_called() {
    for (u32 lvo : {exec_lvo::FindResident, exec_lvo::AddMemHandler, exec_lvo::RemMemHandler}) {
        Rig r;
        // MOVEQ #42,D0 ; RTS
        r.code(kSub, {0x702A, 0x4E75});
        r.cpu().a[1] = r.base();
        r.cpu().a[0] = 0 - lvo;
        r.cpu().d[0] = kSub;
        CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        CHECK(r.cpu().d[0] != 0);
        g_jit.flush();
        r.cpu().d[0] = 0;
        CHECK_EQ(r.exec(lvo), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 42u);
    }
}

int main() {
    vertical_blank_servers_run_in_priority_order();
    set_int_vector_calls_the_handler_of_a_line();
    set_int_vector_keeps_the_task_of_each_interrupt();
    serving_brackets_the_handlers_exec_calls();
    vector_handlers_keep_to_the_interrupt_mask();
    a_faulting_handler_already_given_back_leaves_the_entry();
    an_interrupt_set_by_interrupt_code_belongs_to_its_code();
    copper_servers_turn_their_line_on_and_off();
    copper_servers_run_by_priority_and_are_acknowledged_after();
    a_copper_server_with_z_clear_ends_the_walk();
    a_copper_server_that_does_not_return_leaves_its_chain();
    a_set_int_vector_on_the_copper_wins_over_its_server_chain();
    a_handler_keeps_the_copper_line_its_chain_gives_up();
    an_ended_program_gives_back_its_copper_servers();
    a_program_the_monitor_ends_gives_back_all_its_copper_servers();
    version_is_hombres_own();
    layout_matches_the_ndk();
    exec_base_is_built();
    init_rejects_bad_ranges();
    alloc_is_aligned_and_disjoint();
    reverse_allocates_from_the_top();
    clear_zeroes_a_dirty_block();
    free_coalesces_and_survives_double_free();
    corrupt_free_list_fails_safely();
    memory_functions_through_vectors();
    pools_create_allocate_free_and_delete();
    a_pool_gives_its_blocks_the_requirements_it_was_made_with();
    a_pool_of_fast_memory_is_made_with_no_fast_memory_left();
    pool_creation_and_allocation_refuse_what_cannot_be_made();
    pool_functions_ignore_null_arguments();
    deleting_a_pool_frees_every_block_still_in_it();
    deleting_a_pool_stops_at_the_first_bad_block();
    a_foreign_block_is_ignored_by_free_pooled();
    free_pooled_trusts_the_size_it_kept();
    free_pooled_does_not_walk_the_chain();
    a_patched_create_pool_is_called();
    pool_functions_are_patchable_gates();
    alloc_entry_fills_a_mem_list_and_free_entry_empties_it();
    requirements_choose_the_region();
    chip_memory_starts_above_one_megabyte();
    full_fast_memory_falls_back_to_chip();
    avail_mem_counts_the_matching_regions();
    total_bytes_counts_the_region_sizes();
    type_of_mem_names_the_region();
    chip_memory_leaves_the_hardware_out();
    free_mem_returns_blocks_to_their_region();
    alloc_abs_takes_a_fixed_block_from_the_free_chunks();
    free_mem_rounds_an_unaligned_block_out_to_the_blocks();
    alloc_abs_takes_the_start_the_end_and_all_of_a_chunk();
    alloc_abs_rounds_to_the_blocks_and_contains_the_request();
    alloc_abs_takes_chip_memory_too();
    alloc_abs_refuses_what_is_not_free_memory();
    alloc_abs_stays_out_of_the_hardware();
    a_patched_alloc_abs_is_called();
    allocate_gives_the_first_block_that_fits();
    allocate_skips_a_chunk_that_is_too_small_and_ends_when_none_fits();
    allocate_stops_at_a_corrupt_chunk_list();
    allocate_works_on_a_region_of_exec_too();
    allocate_refuses_a_header_it_cannot_read();
    a_patched_allocate_is_called();
    deallocate_returns_blocks_and_joins_the_chunks();
    deallocate_frees_a_part_of_a_block_and_rounds_to_blocks();
    deallocate_ignores_nothing_and_refuses_what_is_free_already();
    deallocate_adds_a_region_in_address_order();
    deallocate_works_on_a_region_of_exec_too();
    a_patched_deallocate_is_called();
    lists_through_vectors();
    get_cc_gives_the_condition_codes_and_keeps_the_rest();
    a_patched_get_cc_is_called();
    new_min_list_makes_an_empty_list();
    resources_are_added_found_and_removed();
    list_functions_on_bad_pointers();
    open_exec_library();
    unknown_library_without_loader();
    native_library();
    native_libraries_take_kickstart_places();
    call_library_calls_native_and_68000_vectors();
    call_library_passes_every_register();
    call_library_refuses_softly_when_too_deep();
    call_library_does_not_revive_an_ended_run();
    class_library_makes_its_class_once();
    native_library_with_fields_past_the_node();
    unknown_exec_vector();
    library_loaded_through_the_segment_loader();
    library_that_opens_itself_from_its_init();
    library_provider_offers_a_library_without_a_disk_file();
    a_newer_disk_library_replaces_a_provider();
    an_older_disk_library_gives_way_to_the_provider();
    an_older_disk_library_is_unloaded_when_the_provider_fails();
    a_newer_disk_library_whose_init_fails_falls_back();
    a_plain_library_is_unaffected_by_a_provider();
    a_provider_answers_its_name_in_any_case();
    a_provider_looks_for_its_disk_copy_in_its_directory();
    a_newer_disk_copy_of_another_name_gives_way_for_good();
    a_newer_disk_copy_that_will_not_open_gives_way_for_good();
    at_the_deepest_load_the_disk_version_still_decides();
    a_provided_library_opened_while_it_loads_is_not_loaded_twice();
    host_open_and_close_library();
    init_resident_and_make_library_through_vectors();
    any_number_of_native_libraries();
    native_library_limits_are_logged();
    task_set_before_init_is_kept();
    raw_do_fmt_hex_case_and_null_strings();
    tasks_and_signals();
    forbid_and_disable_count();
    copy_mem();
    high_byte_pointers_reach_their_24_bit_alias();
    cache_clear_flushes_the_translations();
    cache_control_keeps_the_bits();
    cold_reboot_asks_for_a_restart_and_ends_the_program();
    cache_dma_calls_leave_the_memory_as_it_is();
    raw_do_fmt_into_a_buffer();
    raw_do_fmt_through_a_character_routine();
    raw_do_fmt_on_bad_input();
    calls_from_natives_share_the_block_budget();
    a_long_function_runs_to_its_end_when_let();
    raw_do_fmt_output_is_capped();
    text_formatted_for_cpp_runs_the_patch();
    create_and_delete_port_balance_memory_and_signals();
    delete_port_frees_the_signal_of_the_task_it_signals();
    alloc_signal_picks_bit_16_first_and_free_signal_releases_it();
    alloc_signal_specific_bit_and_taken_bit_fails();
    signal_numbers_are_bytes();
    alloc_trap_gives_a_trap_of_the_tasks_own();
    alloc_trap_keeps_the_pool_of_each_task_and_what_it_holds();
    a_patched_alloc_trap_is_called();
    free_trap_gives_a_trap_back();
    a_patched_free_trap_is_called();
    put_and_get_msg_preserve_order_and_signal_the_task();
    get_msg_on_empty_port_returns_zero();
    waitport_returns_a_queued_message_without_removing_it();
    wait_with_idle_hook_returns_when_the_hook_posts_a_message();
    wait_with_a_hook_that_returns_false_ends_the_run();
    wait_without_a_hook_is_unchanged();
    wait_on_an_unraisable_signal_ends_the_run_even_with_a_hook();
    wait_zero_mask_ends_the_run();
    wait_on_a_raisable_port_bit_with_a_hook_wakes_when_a_message_arrives();
    wait_for_unwanted_ctrl_c_ends_the_run_with_break();
    wait_for_wanted_ctrl_c_returns_it();
    waitport_never_returns_null_on_a_stale_signal();
    reset_task_signals_restores_the_initial_state();
    exit_reason_break_has_a_name();
    reply_msg_to_a_reply_port_queues_it_as_replymsg();
    reply_msg_without_a_reply_port_marks_the_message_free();
    reply_msg_runs_the_registered_handler_instead_of_queueing();
    add_find_remove_port_by_name();
    add_port_prepares_the_message_list();
    signal_sets_the_bit_for_the_current_task_only();
    null_and_unreadable_port_pointers_fault_cleanly();
    add_task_populates_lists_stack_and_d0();
    signal_wakes_waiting_task_and_switches_only_for_higher_priority();
    rem_task_ready_waiting_and_boot_refused();
    rem_task_frees_the_mem_lists_it_was_given();
    rem_task_of_itself_frees_its_task_and_stack();
    rem_task_stops_at_a_looping_or_overlong_mem_entry();
    task_end_hooks_of_several_contexts();
    set_task_pri_and_find_task_across_lists();
    forbid_holds_off_switch_until_permit();
    semaphores_exclusive_shared_nesting_and_attempt();
    procure_answers_by_message_and_vacate_takes_it_back();
    a_removed_task_leaves_no_bid_behind();
    task_main_clears_exit_logs_name_and_switches_away();
    spawn_native_runs_the_body_and_ends_the_task();
    wait_for_takes_signals_already_set_without_blocking();
    wait_for_gives_up_when_the_time_has_passed();
    wait_for_wakes_on_a_signal_before_the_time();
    signal_task_wakes_a_waiting_task();
    ctrl_c_wakes_boot_task_regardless_of_sigwait();
    add_task_rejects_duplicate_task();
    two_hundred_tasks_queue_on_one_semaphore();
    many_sleepers_wake_in_the_order_they_are_due();
    no_memory_for_another_task_fails_add_task();
    a_task_there_is_no_memory_for_adds_no_slot();
    semaphores_abort_break_release_guard_and_sigwait();
    shared_semaphore_nests_while_exclusive_waiter_queues();
    a_semaphore_wait_without_memory_ends_the_run();
    slice_end_calls_task_host_poll();
    end_child_tasks_removes_reaps_and_clears_sem_waiters();
    reset_nest_counts_clears_forbid_and_disable();
    end_tasks_of_ends_only_the_parents_tree_and_keeps_detached_tasks();
    reset_task_state_restores_a_non_running_task_only();
    enter_nested_run_stops_at_the_call_depth_limit();
    nested_runs_stop_when_the_host_stack_runs_short();
    timer_requests_of_a_removed_task_are_dropped();
    every_registered_timer_hook_runs();
    next_deadline_takes_sleepers_and_timer_requests();
    every_registered_drop_hook_sees_a_removed_task();
    yield_in_native_and_per_task_state();
    a_yield_at_the_end_of_a_slice_polls_the_devices();
    an_inline_permit_lets_the_waiting_task_run_at_once();
    an_inline_enable_serves_the_slice_end_owed_at_once();
    an_end_taken_by_a_yields_poll_ends_the_run_at_once();
    forbid_watch_ends_a_forbid_only_with_all_three();
    a_forbid_leaves_the_forbidden_poll_its_slice_ends();
    forbid_watch_leaves_a_forbid_missing_any_condition();
    forbid_watch_clock_restarts_after_permit_and_wait();
    forbid_watch_logs_once_per_task();
    task_info_reports_the_occupying_slots_only();
    a_task_holding_forbid_is_suspended_and_resumed();
    a_run_is_opened_only_where_nothing_holds_it();
    the_only_task_waits_while_suspended_until_resumed();
    a_task_woken_while_suspended_is_queued_once();
    ending_a_task_stops_its_code_or_removes_it();
    ending_a_damaged_task_leaves_the_running_task_alone();
    ending_the_damaged_running_task_from_its_wait();
    ending_the_damaged_waiting_boot_task();
    ending_a_damaged_task_from_a_waiting_tasks_poll();
    an_ended_program_gives_back_what_it_asked_for();
    a_program_exists_until_its_last_task_ends();
    a_message_is_unlinked_from_the_middle_of_a_port();
    every_hunk_of_a_program_counts();
    a_program_frees_an_unaligned_absolute_block_once();
    a_program_end_gives_its_private_memory_back();
    a_program_ends_with_its_root_unless_it_detached();
    a_refused_free_keeps_the_program_its_record();
    an_ended_commodity_keeps_its_port_deaf();
    a_program_that_ends_by_itself_keeps_what_it_left();
    program_end_hooks_hear_of_a_program_the_monitor_ends();
    let_run_switches_to_a_ready_task();
    only_calls_from_the_programs_code_are_recorded();
    blocks_freed_another_way_are_not_freed_again();
    blocks_the_system_still_holds_are_kept();
    a_programs_tasks_share_its_blocks_until_the_last_ends();
    ending_a_programs_task_from_the_monitor_frees_its_blocks();
    a_librarys_object_goes_back_through_its_own_release();
    an_ended_commands_device_requests_go_before_its_memory();
    a_keeper_keeps_what_a_library_still_uses();
    a_command_that_ends_by_itself_keeps_its_requests();
    blocks_there_is_no_memory_to_record_stay();
    ending_a_shell_stops_its_command_and_keeps_the_shell();
    device_create_open_do_send_check_wait_abort();
    do_io_refuses_a_private_buffer();
    send_io_refuses_a_private_buffer();
    device_loaded_through_the_segment_loader();
    a_device_that_cannot_be_loaded_is_no_device();
    the_serial_device_is_not_loaded();
    a_device_named_by_path_is_loaded_from_it();
    a_device_that_does_not_start_is_no_device();
    a_device_that_adds_itself();
    a_device_that_expunges_on_its_last_close_is_unloaded();
    device_that_opens_itself_is_loaded_once();
    devices_that_open_devices_stop_at_the_nesting_limit();
    another_task_does_not_load_a_device_being_loaded();
    device_vector_calling_open_device_stops_at_the_nesting_limit();
    guest_68k_device_vectors_use_call_guest();
    a_monitor_end_takes_patches_off_before_anything_is_freed();
    a_monitor_end_keeps_the_code_of_a_patch_it_takes_off();
    a_monitor_end_leaves_a_patch_under_another();
    a_program_ending_by_itself_leaves_its_patch();
    an_unimplemented_stub_names_its_vector();
    an_exception_goes_to_the_tasks_trap_code();
    an_interrupt_enters_the_handler_at_its_autovector();
    a_master_bit_set_under_disable_lets_interrupts_in();
    a_banked_program_takes_exceptions_on_its_supervisor_stack();
    the_supervisor_stack_is_the_tasks_stack_up_to_sixty_four_kilobytes();
    end_banked_stacks_puts_a_supervisor_mode_task_back_on_its_user_stack();
    a_task_without_memory_for_a_supervisor_stack_stays_unbanked();
    a_removed_task_gives_its_supervisor_stack_back();
    a_trap_gives_the_task_a_supervisor_stack_of_its_own();
    a_takeover_reads_a_table_through_sp_while_interrupts_come();
    a_task_that_stays_in_user_mode_gets_no_supervisor_stack();
    a_handler_that_faults_again_stops_at_the_bottom_of_the_supervisor_stack();
    level_three_enters_at_its_vector_below_level_six();
    level_two_enters_at_its_vector();
    an_interrupt_does_not_enter_the_system_handler();
    a_trap_goes_through_its_vector();
    an_illegal_goes_through_its_vector();
    a_task_takes_an_exception_through_its_vector();
    a_boot_blocks_other_tasks_keep_their_trap_code();
    a_trap_handler_may_read_usp_pass_on_or_fail();
    supervisor_runs_a_function_in_supervisor_mode();
    supervisor_nests();
    a_supervisor_function_may_take_an_exception();
    supervisor_ends_at_a_bad_function_or_a_full_stack();
    supervisor_stops_at_the_bottom_of_the_supervisor_stack();
    a_patched_supervisor_is_called();
    super_state_runs_privileged_code_on_the_callers_stack();
    super_state_from_supervisor_mode_gives_0();
    an_exception_between_super_state_and_user_state_returns_to_it();
    cause_runs_softints_highest_priority_first();
    cause_runs_softints_of_one_priority_in_the_order_they_came();
    cause_truncates_a_priority_to_the_five_queues();
    cause_leaves_an_interrupt_that_is_pending_already();
    a_software_interrupt_that_causes_itself_does_not_nest();
    a_software_interrupt_that_always_causes_itself_lets_the_caller_go_on();
    cause_waits_for_the_interrupt_level_to_drop();
    a_software_interrupt_a_server_causes_runs_after_the_chain();
    a_software_interrupt_runs_on_the_servers_stack();
    a_software_interrupt_runs_on_a_banked_tasks_supervisor_stack();
    a_software_interrupt_waits_while_the_run_stops();
    cause_calls_the_handler_with_the_interrupt_registers();
    cause_on_a_bad_interrupt_pointer_faults();
    a_message_to_a_pa_softint_port_causes_its_interrupt();
    a_pa_softint_port_without_an_interrupt_takes_the_message();
    stack_swap_returns_on_the_new_stack();
    stack_swap_twice_puts_the_old_stack_back();
    stack_swap_takes_bounds_as_given();
    stack_swap_ends_at_a_bad_struct_or_pointer();
    a_patched_stack_swap_is_called();
    rem_library_calls_the_expunge_vector();
    sum_kick_data_adds_the_mem_lists_and_tag_arrays();
    sum_kick_data_bounds_cycles_and_bad_pointers();
    set_sr_changes_the_condition_codes_only();
    add_mem_list_makes_the_region_allocatable();
    add_mem_list_orders_by_priority_and_holds_eight_regions();
    add_mem_list_leaves_bad_ranges_alone();
    hiding_system_memory_leaves_mem_list_only_the_free_end();
    debug_logs_and_changes_nothing();
    a_patched_debug_is_called();
    a_new_task_has_the_standard_trap_handler();
    find_resident_finds_exec_and_the_native_libraries();
    rom_residents_join_the_array_and_are_remembered_as_code();
    find_resident_follows_links_and_bounds_its_walk();
    mem_handlers_are_added_and_taken_off();
    pools_and_entry_lists_run_the_low_memory_handlers();
    low_memory_handlers_see_the_request_that_failed();
    a_low_memory_handler_that_frees_memory_lets_the_allocation_succeed();
    low_memory_handlers_run_by_priority();
    a_low_memory_handler_that_asks_again_is_called_again();
    a_low_memory_handler_that_always_asks_again_is_let_go();
    low_memory_handlers_may_take_themselves_and_others_off();
    alloc_vec_through_a_patched_alloc_mem_runs_the_handlers_once();
    a_monitor_end_takes_the_programs_low_memory_handlers_off();
    patched_resident_and_handler_functions_are_called();
    return check::finish("test_exec");
}
