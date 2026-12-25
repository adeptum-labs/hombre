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

#include "libs/battclock_resource/battclock_resource.hpp"
#include "libs/dos/dos.hpp"
#include "libs/exec/exec.hpp"
#include "libs/icon/icon.hpp"
#include "libs/layers/layers.hpp"
#include "libs/expansion_library/expansion_library.hpp"
#include "libs/version_library/version_library.hpp"
#include "check.hpp"
#include "guest_rig.hpp"
#include "ofs_writer.hpp"

#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace guest_rig;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;

constexpr u32 do_Type = 48;
constexpr u8 kWBProject = 4;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
Dos g_dos;
Layers g_layers;
VersionLibrary g_version;
ExpansionLibrary g_expansion;
BattClockResource g_battclock;
Icon g_icon;

// The host time the battery clock reads, in microseconds.
u64 g_now_us = 0;

u64 now_us(void*) { return g_now_us; }

void add_written(void* ctx, u32 seconds) {
    static_cast<std::vector<u32>*>(ctx)->push_back(seconds);
}

// The shared rig with exec, layers.library, dos and icon.library over it.
class Rig : public GuestRig {
public:
    Rig()
        : GuestRig(g_jit, g_exec),
          image_(build_adf("LayersIcon", false, {{"Readme", std::vector<u8>{'h', 'i'}}})) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_layers.init(m, g_exec));
        CHECK(g_version.init(m, g_exec));
        CHECK(g_expansion.init(m, g_exec));
        g_now_us = 0;
        CHECK(g_battclock.init(m, g_exec, &now_us, nullptr));
        CHECK(adf_mount(image_.data(), image_.size(), volume) == FsError::Ok);
        CHECK(g_dos.init(m, g_exec, volume, nullptr, nullptr));
        CHECK(g_icon.init(m, g_exec, g_dos));
        m.cpu.a[7] = kStack;
    }

    AdfVolume volume{};

    u32 layers_base() const { return g_layers.base(); }
    u32 icon_base() const { return g_icon.base(); }

    // JSR -lvo(A6) with A6 = base, from hand-written 68000 code.
    ExitReason call(u32 base, u32 lvo) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, base, lvo);
    }

    // Calls the vector, which must return; D0 is what it gave.
    u32 result(u32 base, u32 lvo) {
        CHECK_EQ(call(base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

private:
    std::vector<u8> image_;
};

// Layers and Layer_Infos without semaphores, as a program may build them,
// have nothing to lock; UnlockLayers still answers TRUE.
void locks_without_semaphores_do_nothing() {
    Rig r;
    const u32 vectors[] = {layers_lvo::LockLayer,      layers_lvo::UnlockLayer,
                           layers_lvo::LockLayers,     layers_lvo::LockLayerInfo,
                           layers_lvo::UnlockLayerInfo};
    for (u32 lvo : vectors) {
        r.m.cpu.d[0] = 0x12345678;
        r.m.cpu.a[0] = kData;
        r.m.cpu.a[1] = kData + 0x100;
        CHECK_EQ(r.result(r.layers_base(), lvo), 0x12345678u);
    }
    r.m.cpu.a[0] = kData;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::UnlockLayers), 1u);
}

void install_clip_region_keeps_the_region_and_returns_the_one_before() {
    Rig r;
    const u32 layer = kData;
    const u32 first = kData + 0x100;
    const u32 second = kData + 0x200;
    CHECK_EQ(ly_ClipRegion, 126u);

    // A layer without a region gives none back and takes the new one.
    r.m.cpu.a[0] = layer;
    r.m.cpu.a[1] = first;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallClipRegion), 0u);
    CHECK_EQ(r.get32(layer + ly_ClipRegion), first);

    r.m.cpu.a[0] = layer;
    r.m.cpu.a[1] = second;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallClipRegion), first);
    CHECK_EQ(r.get32(layer + ly_ClipRegion), second);

    // No region takes the clip out again and hands the last one back.
    r.m.cpu.a[0] = layer;
    r.m.cpu.a[1] = 0;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallClipRegion), second);
    CHECK_EQ(r.get32(layer + ly_ClipRegion), 0u);

    // No layer has no region to give.
    r.m.cpu.a[0] = 0;
    r.m.cpu.a[1] = first;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallClipRegion), 0u);

    // InstallLayerHook swaps the layer's backfill hook.
    r.put16(layer + 118, 0);
    r.put16(layer + 120, 0);
    r.m.cpu.a[0] = layer;
    r.m.cpu.a[1] = 1;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallLayerHook), 0u);
    r.m.cpu.a[0] = layer;
    r.m.cpu.a[1] = 0;
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallLayerHook), 1u);
    CHECK_EQ(r.result(r.layers_base(), layers_lvo::InstallLayerInfoHook), 0u);
}

// WhichLayer walks the Layer_Info from its top layer backwards and gives
// the first layer whose bounds, edges included, hold the point.
void which_layer_finds_the_frontmost_layer_at_a_point() {
    Rig r;
    const u32 info = kData;
    const u32 front = kData + 0x100;
    const u32 back = kData + 0x200;
    const auto bounds = [&](u32 layer, u32 x0, u32 y0, u32 x1, u32 y1) {
        r.put16(layer + ly_MinX, x0);
        r.put16(layer + ly_MinY, y0);
        r.put16(layer + ly_MaxX, x1);
        r.put16(layer + ly_MaxY, y1);
    };
    bounds(front, 50, 50, 149, 99);
    bounds(back, 0, 0, 99, 79);
    r.put32(info + li_top_layer, front);
    r.put32(front + ly_front, 0);
    r.put32(front + ly_back, back);
    r.put32(back + ly_front, front);
    r.put32(back + ly_back, 0);

    const auto which = [&](u32 li, i32 x, i32 y) {
        r.m.cpu.a[0] = li;
        r.m.cpu.d[0] = static_cast<u32>(x);
        r.m.cpu.d[1] = static_cast<u32>(y);
        return r.result(r.layers_base(), layers_lvo::WhichLayer);
    };
    CHECK_EQ(which(info, 60, 60), front);
    CHECK_EQ(which(info, 50, 50), front);
    CHECK_EQ(which(info, 149, 99), front);
    CHECK_EQ(which(info, 10, 10), back);
    CHECK_EQ(which(info, 99, 49), back);
    CHECK_EQ(which(info, 150, 60), 0u);
    CHECK_EQ(which(info, 120, 100), 0u);
    CHECK_EQ(which(info, -1, 10), 0u);

    // A layer brought forward is found first.
    r.put32(info + li_top_layer, back);
    r.put32(back + ly_front, 0);
    r.put32(back + ly_back, front);
    r.put32(front + ly_front, back);
    r.put32(front + ly_back, 0);
    CHECK_EQ(which(info, 60, 60), back);
    CHECK_EQ(which(info, 120, 60), front);

    // No Layer_Info and one without layers hold none.
    CHECK_EQ(which(0, 60, 60), 0u);
    r.put32(info + li_top_layer, 0);
    CHECK_EQ(which(info, 60, 60), 0u);
}

void version_library_carries_the_system_version() {
    Rig r;
    // The library in the list answers; LIBS: is never asked.
    bool asked = false;
    g_exec.set_segment_loader(SegmentLoader{
        [](void* ctx, const char*, u32&) {
            *static_cast<bool*>(ctx) = true;
            return false;
        },
        &asked});
    r.m.cpu.a[1] = r.str(kData, "version.library");
    r.m.cpu.d[0] = 0;
    const u32 base = r.result(g_exec.exec_base(), exec_lvo::OpenLibrary);
    CHECK_EQ(base, g_version.base());
    CHECK(!asked);
    CHECK_EQ((r.get8(base + LIB_VERSION) << 8) | r.get8(base + LIB_VERSION + 1), kHombreLibVersion);
    CHECK_EQ((r.get8(base + LIB_REVISION) << 8) | r.get8(base + LIB_REVISION + 1), kHombreLibRevision);
    r.m.cpu.a[1] = base;
    r.result(g_exec.exec_base(), exec_lvo::CloseLibrary);
}

void expansion_library_lists_its_boot_nodes() {
    Rig r;
    r.m.cpu.a[1] = r.str(kData, "expansion.library");
    r.m.cpu.d[0] = 0;
    const u32 base = r.result(g_exec.exec_base(), exec_lvo::OpenLibrary);
    CHECK_EQ(base, g_expansion.base());
    const u32 list = base + ExpansionLibrary::kMountListOffset;
    CHECK_EQ(r.get32(list), list + 4);  // empty
    CHECK(g_expansion.add_boot_node(r.m, g_exec, 0x1234, 5));
    const u32 node = r.get32(list);
    CHECK_EQ(r.get8(node + 8), 16u);
    CHECK_EQ(r.get8(node + 9), 5u);
    CHECK_EQ(r.get32(node + 16), 0x1234u);
    CHECK_EQ(r.get32(node), list + 4);
    CHECK_EQ(r.get32(list + 8), node);
    r.m.cpu.a[1] = base;
    r.result(g_exec.exec_base(), exec_lvo::CloseLibrary);
}

// There are no expansion boards: FindConfigDev finds none, ConfigDevs can
// be made and given back, the binding is kept, and a call past the ones
// made ends the run as unimplemented instead of leaving the table.
void expansion_library_has_no_boards() {
    Rig r;
    r.m.cpu.a[1] = r.str(kData, "expansion.library");
    r.m.cpu.d[0] = 0;
    const u32 base = r.result(g_exec.exec_base(), exec_lvo::OpenLibrary);
    CHECK_EQ(base, g_expansion.base());

    r.m.cpu.a[0] = 0;
    r.m.cpu.d[0] = 0;
    r.m.cpu.d[1] = 0;
    CHECK_EQ(r.result(base, expansion_lvo::FindConfigDev), 0u);

    const u32 free_before = g_exec.free_bytes();
    const u32 cd = r.result(base, expansion_lvo::AllocConfigDev);
    CHECK(cd != 0);
    r.m.cpu.a[0] = cd;
    CHECK_EQ(r.call(base, expansion_lvo::FreeConfigDev), ExitReason::Halt);
    CHECK_EQ(g_exec.free_bytes(), free_before);

    for (u32 i = 0; i < 4; ++i) {
        r.put8(kData + 0x40 + i, 0x11);
        r.put8(kData + 0x44 + i, 0x22);
    }
    r.m.cpu.a[0] = kData + 0x40;
    r.m.cpu.d[0] = 8;
    CHECK_EQ(r.call(base, expansion_lvo::SetCurrentBinding), ExitReason::Halt);
    r.m.cpu.a[0] = kData + 0x80;
    r.m.cpu.d[0] = 8;
    CHECK_EQ(r.call(base, expansion_lvo::GetCurrentBinding), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0x80), 0x11111111u);
    CHECK_EQ(r.get32(kData + 0x84), 0x22222222u);

    CHECK_EQ(r.call(base, expansion_lvo::ObtainConfigBinding), ExitReason::Halt);
    CHECK_EQ(r.call(base, expansion_lvo::ReleaseConfigBinding), ExitReason::Halt);
    r.m.cpu.a[1] = base;
    r.m.cpu.d[0] = 0;
    CHECK_EQ(r.call(base, expansion_lvo::MakeDosNode), ExitReason::Unimplemented);
}

// battclock.resource is on the resource list. Its clock reads 0 until it is
// set, then counts whole seconds with the host time; WriteBattClock sets it
// for the machine's own clock too, ResetBattClock puts it back to the start
// of 1978, and the two private vectors return 0 instead of ending the run.
void battclock_resource_keeps_the_time() {
    Rig r;
    r.m.cpu.a[1] = r.str(kData, "battclock.resource");
    const u32 base = r.result(g_exec.exec_base(), exec_lvo::OpenResource);
    CHECK(base != 0);
    CHECK_EQ(base, g_battclock.base());
    CHECK_EQ(r.get8(base + LN_TYPE), static_cast<u32>(NT_RESOURCE));

    r.m.cpu.d[0] = 0x12345678;
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 0u);

    g_now_us = 5000000;
    g_battclock.set_time(1000);
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 1000u);
    g_now_us += 2500000;
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 1002u);

    std::vector<u32> written;
    g_battclock.set_writer(add_written, &written);
    r.m.cpu.d[0] = 50000;
    CHECK_EQ(r.call(base, battclock_lvo::WriteBattClock), ExitReason::Halt);
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 50000u);
    g_now_us += 1000000;
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 50001u);

    CHECK_EQ(r.call(base, battclock_lvo::ResetBattClock), ExitReason::Halt);
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 0u);
    g_now_us += 3000000;
    CHECK_EQ(r.result(base, battclock_lvo::ReadBattClock), 3u);
    CHECK(written == std::vector<u32>{50000});

    for (u32 lvo : {battclock_lvo::Private1, battclock_lvo::Private2}) {
        r.m.cpu.d[0] = 0x12345678;
        CHECK_EQ(r.result(base, lvo), 0u);
    }
}

void icon_reads_what_is_there_and_defaults_the_rest() {
    Rig r;
    r.str(kData, "NoIcon");
    r.m.cpu.a[0] = kData;
    CHECK_EQ(r.result(r.icon_base(), icon_lvo::GetDiskObject), 0u);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_NOT_FOUND);

    // A missing .info falls back to the default icon of the object's type.
    r.m.cpu.a[0] = kData;
    const u32 object = r.result(r.icon_base(), icon_lvo::GetDiskObjectNew);
    CHECK(object != 0);
    CHECK_EQ(r.get8(object + do_Type), kWBProject);
    r.m.cpu.a[0] = object;
    CHECK_EQ(r.call(r.icon_base(), icon_lvo::FreeDiskObject), ExitReason::Halt);

    r.m.cpu.a[0] = 0;
    r.m.cpu.a[1] = 0;
    CHECK_EQ(r.result(r.icon_base(), icon_lvo::FindToolType), 0u);
    CHECK_EQ(r.result(r.icon_base(), icon_lvo::MatchToolValue), 0u);

    r.m.cpu.d[0] = 0x12345678;
    r.m.cpu.a[0] = kData;
    CHECK_EQ(r.result(r.icon_base(), icon_lvo::FreeDiskObject), 0x12345678u);
    CHECK(logged_containing("FreeDiskObject"));
}

}

int main() {
    locks_without_semaphores_do_nothing();
    install_clip_region_keeps_the_region_and_returns_the_one_before();
    which_layer_finds_the_frontmost_layer_at_a_point();
    icon_reads_what_is_there_and_defaults_the_rest();
    version_library_carries_the_system_version();
    expansion_library_lists_its_boot_nodes();
    expansion_library_has_no_boards();
    battclock_resource_keeps_the_time();
    return check::finish("test_layers_icon");
}