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
#include "exec_rig.hpp"
#include "fake_private.hpp"
#include "failing_memory.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;
using fake_private::FakeMmu;
using fake_private::Reservation;

namespace {

constexpr u32 kPrivateCode = 0x3000;
constexpr u32 kMiB = 1u << 20;

u32 call(Rig& r, u32 lvo) {
    CHECK_EQ(r.exec(lvo), ExitReason::Halt);
    return r.cpu().d[0];
}

u32 alloc_private(Rig& r, u32 bytes, u32 flags) {
    r.cpu().d[0] = bytes;
    r.cpu().d[1] = flags;
    return call(r, exec_lvo::AllocPrivate);
}

u32 map_private(Rig& r, u32 store, u32 offset, u32 bytes, u32 address) {
    r.cpu().a[0] = store;
    r.cpu().d[0] = offset;
    r.cpu().d[1] = bytes;
    r.cpu().a[1] = address;
    return call(r, exec_lvo::MapPrivate);
}

void unmap_private(Rig& r, u32 address, u32 bytes) {
    r.cpu().a[1] = address;
    r.cpu().d[0] = bytes;
    call(r, exec_lvo::UnmapPrivate);
}

// The memory is cleared, shows at once, and translated code reaches it.
void alloc_private_shows_cleared_memory() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    CHECK_EQ(alloc_private(r, 3 * kMiB, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.taken(), 2u);
    CHECK_EQ(res.base[kPrivateWindowStart + 4 * kMiB - 1], 0u);
    r.code(kPrivateCode, {0x2080, 0x4EF8, 0x0400});  // MOVE.L D0,(A0); JMP $400.w
    r.cpu().a[0] = kPrivateWindowStart + kPrivateUnit;
    r.cpu().d[0] = 0xCAFEF00D;
    CHECK_EQ(r.go(kPrivateCode), ExitReason::Halt);
    CHECK_EQ(res.base[kPrivateWindowStart + kPrivateUnit], 0xCAu);
    // Freed, it is gone from the window and from the machine. (Translated
    // code would now take a host SIGSEGV, which the kernel turns into a bus
    // error; the host test asks a native instead.)
    r.cpu().a[1] = kPrivateWindowStart;
    call(r, exec_lvo::FreePrivate);
    CHECK_EQ(mmu.taken(), 0u);
    r.cpu().a[0] = kPrivateWindowStart + kPrivateUnit;
    r.cpu().a[1] = 0x2000;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
}

void arguments_are_checked() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    CHECK_EQ(alloc_private(r, 1, MEMF_CLEAR), 0u);
    CHECK_EQ(alloc_private(r, 0, 0), 0u);
    r.cpu().a[1] = 0;
    call(r, exec_lvo::FreePrivate);
    const u32 a = alloc_private(r, 1, 0);
    CHECK_EQ(a, kPrivateWindowStart);
    // AllocPrivate memory does not unmap.
    unmap_private(r, a, kPrivateUnit);
    CHECK_EQ(mmu.taken(), 1u);
    CHECK(mmu.phys_at(0, 0) != 0);
    r.cpu().d[0] = 4 * kMiB;
    r.cpu().d[1] = 0;
    const u32 store = call(r, exec_lvo::CreatePrivateStore);
    CHECK(store != 0);
    CHECK_EQ(map_private(r, store, 4096, kPrivateUnit, 0), 0u);
    CHECK_EQ(map_private(r, store, 0, kPrivateUnit, a), 0u);
    CHECK_EQ(map_private(r, store + 1, 0, kPrivateUnit, 0), 0u);
}

void a_store_switches_banks() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    r.cpu().d[0] = 2 * kPrivateUnit;
    r.cpu().d[1] = 0;
    const u32 store = call(r, exec_lvo::CreatePrivateStore);
    CHECK(store != 0);
    CHECK_EQ(map_private(r, store, 0, kPrivateUnit, 0), kPrivateWindowStart);
    res.base[kPrivateWindowStart] = 'A';
    unmap_private(r, kPrivateWindowStart, kPrivateUnit);
    CHECK(mmu.calls.back() == "unmap 0 0 1");
    CHECK_EQ(map_private(r, store, kPrivateUnit, kPrivateUnit, kPrivateWindowStart),
             kPrivateWindowStart);
    CHECK_EQ(res.base[kPrivateWindowStart], 0u);
    CHECK_EQ(map_private(r, store, 0, kPrivateUnit, 0), kPrivateWindowStart + kPrivateUnit);
    CHECK_EQ(res.base[kPrivateWindowStart + kPrivateUnit], u32{'A'});
    r.cpu().a[0] = store;
    call(r, exec_lvo::DeletePrivateStore);
    CHECK_EQ(mmu.taken(), 0u);
}

void private_info_fills_what_fits() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    r.cpu().d[0] = 40;
    r.cpu().d[1] = MEMF_PUBLIC;
    const u32 info = call(r, exec_lvo::AllocMem);
    for (u32 i = 0; i < 40; ++i) {
        r.put8(info + i, 0xEE);
    }
    r.put32(info, 12);
    r.cpu().a[0] = info;
    CHECK_EQ(call(r, exec_lvo::PrivateInfo), 12u);
    CHECK_EQ(r.get32(info), 12u);
    CHECK_EQ(r.get32(info + 4), kPrivateUnit);
    CHECK_EQ(r.get32(info + 8), kPrivateWindowStart);
    CHECK_EQ(r.get8(info + 12), 0xEEu);
    CHECK_EQ(alloc_private(r, 1, 0), kPrivateWindowStart);
    r.put32(info, 36);
    r.cpu().a[0] = info;
    CHECK_EQ(call(r, exec_lvo::PrivateInfo), 36u);
    CHECK_EQ(r.get32(info + 12), 896u);  // window units
    CHECK_EQ(r.get32(info + 16), 895u);  // free
    CHECK_EQ(r.get32(info + 20), 895u);  // largest free run
    CHECK_EQ(r.get32(info + 24), 7u);    // pool
    CHECK_EQ(r.get32(info + 28), 1u);    // the program's
    CHECK_EQ(r.get32(info + 32), 8u);    // its limit
    CHECK_EQ(r.get8(info + 36), 0xEEu);
}

void without_a_host_there_is_none() {
    Rig r;
    CHECK_EQ(alloc_private(r, 1, 0), 0u);
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 0;
    CHECK_EQ(call(r, exec_lvo::CreatePrivateStore), 0u);
    r.cpu().d[0] = 40;
    r.cpu().d[1] = MEMF_PUBLIC;
    const u32 info = call(r, exec_lvo::AllocMem);
    r.put32(info, 36);
    r.cpu().a[0] = info;
    CHECK_EQ(call(r, exec_lvo::PrivateInfo), 0u);
}

// With no memory for the books, AllocPrivate and CreatePrivateStore answer
// 0, take no block, and work again once there is memory.
void no_memory_for_the_books_answers_zero() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    {
        const FailingMemory none(0);
        CHECK_EQ(alloc_private(r, 1, 0), 0u);
        r.cpu().d[0] = kPrivateUnit;
        r.cpu().d[1] = 0;
        CHECK_EQ(call(r, exec_lvo::CreatePrivateStore), 0u);
        CHECK(FailingMemory::refused() > 0);
    }
    CHECK_EQ(mmu.taken(), 0u);
    CHECK_EQ(alloc_private(r, 1, 0), kPrivateWindowStart);
    CHECK_EQ(mmu.taken(), 1u);
}

struct FakeHighFigures {
    static void read(void* ctx, HighFigures& out) {
        const HighFigures& f = *static_cast<const HighFigures*>(ctx);
        out.pool = f.pool;
        out.free = f.free;
        out.ram_disk = f.ram_disk;
        out.ram_spare = f.ram_spare;
        out.caches = f.caches;
    }
};

void high_figures_add_private_memory() {
    Reservation res(kTestGuestBytes);
    FakeMmu mmu(8, res.base);
    Rig r(res.base);
    g_exec.set_private_host(mmu.host(), 8);
    HighFigures source;
    source.pool = 1ull << 30;
    source.free = 512ull << 20;
    source.ram_disk = 4096000;
    source.ram_spare = 98304;
    source.caches = 532676608;
    g_exec.set_high_figures_source(HighFiguresSource{&source, &FakeHighFigures::read});
    CHECK_EQ(alloc_private(r, 5 * kMiB, 0), kPrivateWindowStart);
    const HighFigures f = g_exec.high_figures();
    CHECK_EQ(f.pool, source.pool);
    CHECK_EQ(f.free, source.free);
    CHECK_EQ(f.ram_disk, source.ram_disk);
    CHECK_EQ(f.ram_spare, source.ram_spare);
    CHECK_EQ(f.caches, source.caches);
    CHECK_EQ(f.private_memory, 6291456ull);
    PrivateFigures pf{};
    CHECK(g_exec.private_figures(pf));
    CHECK_EQ(pf.program_units, 3u);
    g_exec.set_high_figures_source(HighFiguresSource{});
    g_exec.set_private_host(PrivateHost{}, 0);
    const HighFigures none = g_exec.high_figures();
    CHECK_EQ(none.pool, 0u);
    CHECK_EQ(none.free, 0u);
    CHECK_EQ(none.ram_disk, 0u);
    CHECK_EQ(none.ram_spare, 0u);
    CHECK_EQ(none.caches, 0u);
    CHECK_EQ(none.private_memory, 0u);
    PrivateFigures nofigures{};
    CHECK(!g_exec.private_figures(nofigures));
}

void exec_says_60_1() {
    Rig r;
    CHECK_EQ(r.get16(r.base() + LIB_VERSION), 60u);
    CHECK_EQ(r.get16(r.base() + LIB_REVISION), 1u);
    CHECK(r.read_str(r.get32(r.base() + LIB_IDSTRING)).find("(Hombre)") != std::string::npos);
}

}  // namespace

int main() {
    alloc_private_shows_cleared_memory();
    arguments_are_checked();
    a_store_switches_banks();
    private_info_fills_what_fits();
    without_a_host_there_is_none();
    no_memory_for_the_books_answers_zero();
    high_figures_add_private_memory();
    exec_says_60_1();
    return check::finish("test_private_exec");
}
