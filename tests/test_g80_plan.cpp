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
#include "g80/g80_plan.hpp"
#include "g80_fake.hpp"
#include "g80_vbios_builder.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::g80;
using g80_test::FakeG84;
using g80_test::VbiosBuilder;

namespace {

u32* method_slot(DisplaySnapshot& snapshot, u32 method) {
    for (u32 i = 0; i < snapshot.method_count; ++i) {
        if (snapshot.methods[i].method == method) {
            return &snapshot.methods[i].armed;
        }
    }
    return nullptr;
}

u32& armed(DisplaySnapshot& snapshot, u32 method) {
    u32* slot = method_slot(snapshot, method);
    CHECK(slot != nullptr);
    return *slot;
}

// Sets a method's pending and effective copies alike, as a firmware that
// finished its update leaves them.
void settled(DisplaySnapshot& snapshot, u32 method, u32 value) {
    for (u32 i = 0; i < snapshot.method_count; ++i) {
        if (snapshot.methods[i].method == method) {
            snapshot.methods[i].armed = value;
            snapshot.methods[i].assembly = value;
            return;
        }
    }
    CHECK(false);
}

VbiosInfo good_vbios(std::vector<u8>& image) {
    VbiosBuilder builder;
    image = builder.bytes();
    VbiosInfo info{};
    CHECK_EQ(parse_vbios(image.data(), image.size(), info), Refusal::None);
    return info;
}

void make_edid(u8* edid, u32 width, u32 height) {
    std::memset(edid, 0, kEdidBytes);
    static constexpr u8 header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    for (u32 i = 0; i < 8; ++i) {
        edid[i] = header[i];
    }
    u8* timing = edid + 54;
    timing[0] = static_cast<u8>(8875);
    timing[1] = static_cast<u8>(8875 >> 8);
    timing[2] = static_cast<u8>(width);
    timing[4] = static_cast<u8>((width >> 8) << 4);
    timing[3] = 160;
    timing[5] = static_cast<u8>(height);
    timing[7] = static_cast<u8>((height >> 8) << 4);
    timing[6] = 26;
    timing[8] = 48;
    timing[9] = 8;
    timing[10] = 0x36;
    u8 sum = 0;
    for (u32 i = 0; i < kEdidBytes - 1; ++i) {
        sum = static_cast<u8>(sum + edid[i]);
    }
    edid[kEdidBytes - 1] = static_cast<u8>(0x100 - sum);
}

Refusal run_plan(const DisplaySnapshot& snapshot, const VbiosInfo& vbios, const u8* edid,
                 const FramebufferInfo& fb, u64 vram, u64 bar1, u64 bar1_phys,
                 TakeoverPlan& out) {
    return plan_takeover(snapshot, vbios, edid, fb, vram, bar1, bar1_phys, out);
}

}

int main() {
    std::vector<u8> image;
    const VbiosInfo vbios = good_vbios(image);
    FakeG84 fake;
    const FramebufferInfo fb = fake.framebuffer();
    const DisplaySnapshot base = fake.snapshot();
    TakeoverPlan plan{};

    CHECK_EQ(run_plan(base, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                      fake.bar1_phys(), plan),
             Refusal::None);
    CHECK_EQ(plan.head, 0u);
    CHECK_EQ(plan.sor, 0u);
    CHECK_EQ(plan.raster.width, 1440u);
    CHECK_EQ(plan.raster.height, 900u);
    CHECK_EQ(plan.raster.clock_khz, 88750u);
    CHECK_EQ(plan.layout.base, 0u);
    CHECK_EQ(plan.layout.surface_pitch, 5888u);
    CHECK_EQ(plan.layout.surface_bytes, 5299200u);
    CHECK_EQ(plan.layout.reserve, 6u << 20);
    CHECK_EQ(plan.layout.cursor_offset, (6u << 20) - (64u << 10));
    CHECK_EQ(plan.layout.lut_offset, (6u << 20) - (48u << 10));
    CHECK(!plan.edid_valid);

    u8 edid[kEdidBytes];
    make_edid(edid, 1440, 900);
    CHECK_EQ(run_plan(base, vbios, edid, fb, fake.vram_bytes(), fake.bar1_bytes(),
                      fake.bar1_phys(), plan),
             Refusal::None);
    CHECK(plan.edid_valid);
    make_edid(edid, 1280, 800);
    CHECK_EQ(run_plan(base, vbios, edid, fb, fake.vram_bytes(), fake.bar1_bytes(),
                      fake.bar1_phys(), plan),
             Refusal::EdidMismatch);
    make_edid(edid, 1440, 900);
    edid[127] = static_cast<u8>(edid[127] + 1);
    CHECK_EQ(run_plan(base, vbios, edid, fb, fake.vram_bytes(), fake.bar1_bytes(),
                      fake.bar1_phys(), plan),
             Refusal::None);

    {
        VbiosInfo no_lvds = vbios;
        no_lvds.has_lvds = false;
        CHECK_EQ(run_plan(base, no_lvds, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::NoLvdsInDcb);
    }
    {
        DisplaySnapshot snapshot = base;
        armed(snapshot, 0x0600) = 0x00000101;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorNotLvds);
    }
    {
        DisplaySnapshot snapshot = base;
        armed(snapshot, 0x0600) = 0x00000000;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorOwnerInvalid);
        armed(snapshot, 0x0600) = 0x00000003;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorOwnerInvalid);
        armed(snapshot, 0x0600) = 0x00000004;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorOwnerInvalid);
    }
    {
        DisplaySnapshot snapshot = base;
        VbiosInfo one_head = vbios;
        one_head.lvds_head_mask = 1;
        armed(snapshot, 0x0600) = 0x00000002;
        snapshot.active_heads = 0x300;
        CHECK_EQ(run_plan(snapshot, one_head, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::DcbHeadMismatch);
    }
    {
        DisplaySnapshot snapshot = base;
        snapshot.active_heads = 0;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::HeadNotActive);
    }
    {
        DisplaySnapshot snapshot = base;
        snapshot.sor_power[0] = 0;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorNotPowered);
        snapshot.sor_power[0] = 0x80000001;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SorNotPowered);
    }
    {
        DisplaySnapshot snapshot = base;
        armed(snapshot, 0x0814) = 0;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::RasterInvalid);
    }
    {
        DisplaySnapshot snapshot = base;
        armed(snapshot, 0x08d8) = 0x03840578;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::RasterMismatch);
    }
    {
        DisplaySnapshot snapshot = base;
        armed(snapshot, 0x086c) = 0x00001700;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        armed(snapshot, 0x086c) = 0x00101701;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        armed(snapshot, 0x086c) = 0x00101600;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        armed(snapshot, 0x086c) = 0x00101700;
        armed(snapshot, 0x0868) = 0x0384059f;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        armed(snapshot, 0x0868) = 0x038405A0;
        armed(snapshot, 0x0870) = 0x0000CE00;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        armed(snapshot, 0x0870) = 0x0000CF00;
        armed(snapshot, 0x0860) = 1;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
    }
    {
        DisplaySnapshot snapshot = base;
        FramebufferInfo below = fb;
        below.phys = fake.bar1_phys() - 1;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, below, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
        FramebufferInfo tall = fb;
        tall.height = 960;
        armed(snapshot, 0x0868) = 0x03C005A0;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, tall, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::SurfaceMismatch);
    }
    {
        DisplaySnapshot snapshot = base;
        snapshot.core_control |= 1u << 4;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::ChannelBusy);
        snapshot = base;
        snapshot.method_port |= 1u << 31;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::ChannelBusy);
    }
    {
        // Only a pending value the takeover never overwrites refuses: the
        // panel head's scan-out and cleared methods and the replayable ones
        // are written before the first update anyway.
        struct Dirty {
            u32 method;
            Refusal expected;
        };
        static constexpr Dirty cases[] = {
            {0x0868, Refusal::None},          {0x0084, Refusal::None},
            {0x0800, Refusal::None},          {0x082c, Refusal::None},
            {0x0804, Refusal::None},          {0x0600, Refusal::None},
            {0x0830, Refusal::AssemblyDirty}, {0x0c68, Refusal::AssemblyDirty},
            {0x0c00, Refusal::AssemblyDirty}, {0x0878, Refusal::AssemblyDirty},
        };
        for (const Dirty& dirty : cases) {
            DisplaySnapshot snapshot = base;
            for (u32 i = 0; i < snapshot.method_count; ++i) {
                if (snapshot.methods[i].method == dirty.method) {
                    snapshot.methods[i].assembly ^= 1;
                }
            }
            CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(),
                              fake.bar1_bytes(), fake.bar1_phys(), plan),
                     dirty.expected);
            const MethodState* found = dirty_unwritten_method(snapshot, 0);
            CHECK_EQ(found == nullptr ? 0u : found->method,
                     dirty.expected == Refusal::None ? 0u : dirty.method);
        }
    }
    {
        // The rollback writes the firmware's context handles back, so only
        // the video memory object or none will do.
        struct Handle {
            u32 method;
            u32 value;
            Refusal expected;
        };
        static constexpr Handle cases[] = {
            {0x0874, 1, Refusal::None},
            {0x0874, 0, Refusal::ContextHandleUnknown},
            {0x0874, 2, Refusal::ContextHandleUnknown},
            {0x085c, 0, Refusal::None},
            {0x085c, 2, Refusal::ContextHandleUnknown},
            {0x089c, 0, Refusal::None},
            {0x089c, 0xf00, Refusal::ContextHandleUnknown},
            {0x0c74, 0, Refusal::None},
        };
        for (const Handle& handle : cases) {
            DisplaySnapshot snapshot = base;
            settled(snapshot, handle.method, handle.value);
            CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(),
                              fake.bar1_bytes(), fake.bar1_phys(), plan),
                     handle.expected);
        }
    }
    {
        struct Pio {
            u32 words[4];
            Refusal expected;
        };
        static constexpr Pio cases[] = {
            {{0, 0x0FFFFFFF, 0x00150000, 0}, Refusal::None},
            {{0, 0, 0x00150000, 0}, Refusal::None},
            {{0x1000, 0x0FFFFFFF, 0x00150000, 0}, Refusal::PioMemoryUnknown},
            {{0, 0x0FFFFFFF, 0x00140000, 0}, Refusal::PioMemoryUnknown},
            {{0, 0x0FFFFFFF, 0x00150000, 1}, Refusal::PioMemoryUnknown},
        };
        for (const Pio& pio : cases) {
            DisplaySnapshot snapshot = base;
            for (u32 i = 0; i < 4; ++i) {
                snapshot.pio_memory[i] = pio.words[i];
            }
            CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(),
                              fake.bar1_bytes(), fake.bar1_phys(), plan),
                     pio.expected);
        }
    }
    {
        CHECK_EQ(run_plan(base, vbios, nullptr, fb, 5u << 20, fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::VramLayoutConflict);
        CHECK_EQ(run_plan(base, vbios, nullptr, fb, fake.vram_bytes(), 5u << 20,
                          fake.bar1_phys(), plan),
                 Refusal::VramLayoutConflict);
        DisplaySnapshot snapshot = base;
        snapshot.rom_window = 0x1009;
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::VramLayoutConflict);
    }

    {
        // The firmware's LUT and shown cursor must lie outside the reserve.
        DisplaySnapshot snapshot = base;
        FirmwareBuffers firmware{};
        CHECK_EQ(plan_takeover(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                               fake.bar1_phys(), plan, &firmware),
                 Refusal::None);
        CHECK(firmware.lut);
        CHECK_EQ(firmware.lut_offset, FakeG84::kFirmwareLut);
        CHECK(!firmware.cursor);
        CHECK_EQ(firmware.cursor_offset, FakeG84::kFirmwareCursor);

        settled(snapshot, 0x0844, 0x00001000);
        CHECK_EQ(plan_takeover(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                               fake.bar1_phys(), plan, &firmware),
                 Refusal::FirmwareBufferInReserve);
        CHECK_EQ(firmware.lut_offset, 0x100000u);
        settled(snapshot, 0x0844, 0x00005fff);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::FirmwareBufferInReserve);
        settled(snapshot, 0x0844, 0x00006000);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::None);
        settled(snapshot, 0x0844, 0x00001000);
        settled(snapshot, 0x0840, 0x40000000);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::None);

        snapshot = base;
        settled(snapshot, 0x0884, 0x00002000);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::None);
        settled(snapshot, 0x0880, 0x85000000);
        CHECK_EQ(plan_takeover(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                               fake.bar1_phys(), plan, &firmware),
                 Refusal::FirmwareBufferInReserve);
        CHECK(firmware.cursor);
        CHECK_EQ(firmware.cursor_offset, 0x200000u);
    }
    {
        DisplaySnapshot snapshot = base;
        settled(snapshot, 0x0870, 0x0011CF01);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, fb, fake.vram_bytes(), fake.bar1_bytes(),
                          fake.bar1_phys(), plan),
                 Refusal::None);
        CHECK_EQ(plan.params, 0x0011CF01u);
        ScanoutSpec spec{};
        spec.params = 0x0011AB01;
        CHECK_EQ(build_scanout(spec).entries[7].value, 0x0011CF01u);
        spec.params = 0;
        CHECK_EQ(build_scanout(spec).entries[7].value, 0x0000CF00u);
    }

    {
        VramLayout layout{};
        CHECK_EQ(layout_vram(0, 1440, 900, 900, 5888, 512u << 20, 512u << 20, 0, 0, layout),
                 Refusal::None);
        CHECK_EQ(layout.reserve, 6u << 20);
        CHECK_EQ(layout_vram(1, 1440, 900, 900, 5888, 512u << 20, 512u << 20, 0, 0, layout),
                 Refusal::VramLayoutConflict);
        CHECK_EQ(layout_vram(0, 1440, 900, 900, 5888, 5u << 20, 512u << 20, 0, 0, layout),
                 Refusal::VramLayoutConflict);
        CHECK_EQ(layout_vram(0, 1440, 900, 900, 5888, 512u << 20, 5u << 20, 0, 0, layout),
                 Refusal::VramLayoutConflict);
        CHECK_EQ(layout_vram(0, 1440, 900, 900, 5888, 512u << 20, 512u << 20, 0x100000, 0x10000,
                             layout),
                 Refusal::VramLayoutConflict);
    }

    {
        FakeG84 scaled;
        scaled.set_method(0x0868, 0x03000400);
        scaled.set_method(0x086c, 0x00101000);
        scaled.set_method(0x0860, 0);
        scaled.set_method(0x08d8, 0x038405A0);
        scaled.set_method(0x08a4, 9);
        const DisplaySnapshot snapshot = scaled.snapshot();
        const FramebufferInfo vesa = scaled.framebuffer();
        CHECK_EQ(vesa.width, 1024u);
        CHECK_EQ(vesa.height, 768u);
        CHECK_EQ(vesa.pitch_bytes, 4096u);
        CHECK_EQ(run_plan(snapshot, vbios, nullptr, vesa, scaled.vram_bytes(),
                          scaled.bar1_bytes(), scaled.bar1_phys(), plan),
                 Refusal::None);
        CHECK_EQ(plan.raster.width, 1440u);
        CHECK_EQ(plan.raster.height, 900u);
        CHECK_EQ(plan.layout.surface_pitch, 5888u);
        CHECK_EQ(plan.layout.surface_bytes, 5299200u);
    }

    {
        ScanoutSpec spec{};
        spec.head = 0;
        spec.surface_offset = 0;
        spec.surface_width = 1440;
        spec.surface_height = 900;
        spec.surface_pitch = 5888;
        spec.out_width = 1440;
        spec.out_height = 900;
        spec.lut_offset = (6u << 20) - (48u << 10);
        spec.cursor_offset = (6u << 20) - (64u << 10);
        spec.cursor_visible = false;
        spec.scaler = 0;
        const ScanoutBatch native = build_scanout(spec);
        CHECK_EQ(native.count, 17u);
        static constexpr u32 expected_methods[17] = {
            0x0840, 0x0844, 0x085c, 0x0860, 0x0864, 0x0868, 0x086c, 0x0870, 0x0874,
            0x0880, 0x0884, 0x089c, 0x08a4, 0x08c0, 0x08c8, 0x08d8, 0x08dc};
        static constexpr u32 expected_values[17] = {
            0xC0000000, 0x00005f40, 0x00000001, 0x00000000, 0x00000000, 0x038405A0,
            0x00101700, 0x0000CF00, 0x00000001, 0x05000000, 0x00005f00, 0x00000001,
            0x00000000, 0x00000000, 0x038405A0, 0x038405A0, 0x038405A0};
        for (u32 i = 0; i < 17; ++i) {
            CHECK_EQ(native.entries[i].method, expected_methods[i]);
            CHECK_EQ(native.entries[i].value, expected_values[i]);
        }
        spec.head = 1;
        const ScanoutBatch second = build_scanout(spec);
        CHECK_EQ(second.count, 17u);
        for (u32 i = 0; i < 17; ++i) {
            CHECK_EQ(second.entries[i].method, expected_methods[i] + 0x400);
            CHECK_EQ(second.entries[i].value, expected_values[i]);
        }
    }
    {
        ScanoutSpec spec{};
        spec.surface_width = 800;
        spec.surface_height = 600;
        spec.surface_pitch = pitch_for(800);
        spec.out_width = 1200;
        spec.out_height = 900;
        spec.cursor_visible = true;
        spec.scaler = 9;
        const ScanoutBatch batch = build_scanout(spec);
        CHECK_EQ(batch.count, 17u);
        CHECK_EQ(batch.entries[5].value, 0x02580320u);
        CHECK_EQ(batch.entries[6].value, 0x00100d00u);
        CHECK_EQ(batch.entries[9].value, 0x85000000u);
        CHECK_EQ(batch.entries[12].value, 9u);
        CHECK_EQ(batch.entries[14].value, 0x02580320u);
        CHECK_EQ(batch.entries[15].value, 0x038404B0u);
        CHECK_EQ(batch.entries[16].value, 0x038404B0u);
        spec.head = 1;
        const ScanoutBatch second = build_scanout(spec);
        CHECK_EQ(second.entries[5].method, 0x0c68u);
        CHECK_EQ(second.entries[5].value, 0x02580320u);
        CHECK_EQ(second.entries[15].value, 0x038404B0u);

        const ScanoutBatch cursor = build_cursor_scanout(1, 0x5f0000, true);
        CHECK_EQ(cursor.count, 3u);
        CHECK_EQ(cursor.entries[0].method, 0x0c80u);
        CHECK_EQ(cursor.entries[0].value, 0x85000000u);
        CHECK_EQ(cursor.entries[1].value, 0x00005f00u);
        CHECK_EQ(cursor.entries[2].method, 0x0c9cu);
    }
    {
        u8 lut[kG80LutBytes];
        build_lut(lut);
        CHECK_EQ(lut[0], 0u);
        CHECK_EQ(lut[8], 0x40u);
        CHECK_EQ(lut[9], 0u);
        const u32 last = 255 * 8;
        CHECK_EQ(lut[last], 0xFFu);
        CHECK_EQ(lut[last + 1], 0x3Fu);
        CHECK_EQ(lut[256 * 8], 0xFFu);
        CHECK_EQ(lut[256 * 8 + 1], 0x3Fu);
    }
    {
        DisplaySnapshot snapshot = base;
        settled(snapshot, 0x0084, 0x40000000);
        settled(snapshot, 0x082c, 0x00000123);
        const ScanoutBatch restore = build_restore(snapshot, 0);
        CHECK_EQ(restore.count, 22u);
        static constexpr u32 cleared[5] = {0x0084, 0x0088, 0x0800, 0x0810, 0x082c};
        static constexpr u32 values[5] = {0x40000000, 0, 0, 0, 0x123};
        for (u32 i = 0; i < 5; ++i) {
            CHECK_EQ(restore.entries[i].method, cleared[i]);
            CHECK_EQ(restore.entries[i].value, values[i]);
        }
        CHECK_EQ(restore.entries[5].method, 0x0840u);
        CHECK_EQ(restore.entries[5].value, 0xC0000000u);
        CHECK_EQ(restore.entries[10].value, 0x038405A0u);
        const ScanoutBatch head1 = build_restore(snapshot, 1);
        CHECK_EQ(head1.entries[0].method, 0x0084u);
        CHECK_EQ(head1.entries[2].method, 0x0c00u);
        CHECK_EQ(head1.entries[4].method, 0x0c2cu);
        CHECK_EQ(head1.entries[5].method, 0x0c40u);
    }
    {
        // The first batch of a takeover clears what xf86-video-nv clears
        // after it takes the channel, then sends the scan-out methods; the
        // ISO handle keeps the video memory object.
        ScanoutSpec spec{};
        spec.head = 1;
        spec.surface_width = 1440;
        spec.surface_height = 900;
        spec.surface_pitch = 5888;
        spec.out_width = 1440;
        spec.out_height = 900;
        const ScanoutBatch takeover = build_takeover(spec);
        const ScanoutBatch scanout = build_scanout(spec);
        CHECK_EQ(takeover.count, scanout.count + 5);
        static constexpr u32 cleared[5] = {0x0084, 0x0088, 0x0c00, 0x0c10, 0x0c2c};
        for (u32 i = 0; i < 5; ++i) {
            CHECK_EQ(takeover.entries[i].method, cleared[i]);
            CHECK_EQ(takeover.entries[i].value, 0u);
        }
        for (u32 i = 0; i < scanout.count; ++i) {
            CHECK_EQ(takeover.entries[i + 5].method, scanout.entries[i].method);
            CHECK_EQ(takeover.entries[i + 5].value, scanout.entries[i].value);
        }
        bool iso = false;
        for (u32 i = 0; i < takeover.count; ++i) {
            if (takeover.entries[i].method == 0x0c74) {
                CHECK_EQ(takeover.entries[i].value, kG80VramHandle);
                iso = true;
            }
        }
        CHECK(iso);
        CHECK(g80_has_cleared_method(0x0c2c, 1));
        CHECK(!g80_has_cleared_method(0x082c, 1));
        CHECK(g80_has_cleared_method(0x0088, 1));
        CHECK(!g80_has_cleared_method(0x0874, 0));
    }

    CHECK_EQ(fake.illegal_write(), 0u);
    return check::finish("test_g80_plan");
}
