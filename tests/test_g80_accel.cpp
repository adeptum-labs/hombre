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
#include "fake_g80.hpp"
#include "gfx/cpu_accel.hpp"
#include "gfx/g80/g80_accel.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::gfx;
using namespace hombre::gfx::g80;

namespace {

constexpr u64 kPage = 30 * kMib;
constexpr u64 kVram = 32 * kMib;
constexpr u64 kWindowBase = 8 * kMib;
constexpr u64 kWindowBytes = 8 * kMib;

constexpr u32 align_to(u32 value, u32 align) {
    return (value + align - 1) & ~(align - 1);
}

struct Knobs {
    FakeG80::Overlap overlap = FakeG80::Overlap::Safe;
    u32 precision = 20;
    FakeG80::Origin origin = FakeG80::Origin::Control;
    u32 pitch_align = 0;
    u32 address_align = 0;
};

struct Rig {
    FakeG80 fake;
    G80Accel accel;
    std::vector<u8> host;
    CpuAccel cpu;
    Accel2D reference;
    Accel2D gpu;

    explicit Rig(const Knobs& knobs = {})
        : fake{kPage, kVram}, host(kWindowBytes, 0x5a),
          cpu{host.data(), static_cast<u32>(host.size())}, reference{cpu.accel()} {
        fake.overlap = knobs.overlap;
        fake.precision = knobs.precision;
        fake.origin = knobs.origin;
        fake.pitch_align = knobs.pitch_align;
        fake.address_align = knobs.address_align;
        const G80Config config{fake.bus(), fake.page_cpu(), kPage, kWindowBase, kWindowBytes,
                               kVram - 1};
        CHECK(accel.init(config));
        accel.self_test();
        CHECK(!accel.failed());
        gpu = accel.accel();
    }

    Surface surface(SurfaceFormat format, u32 offset, u32 width, u32 height) {
        return Surface{offset, align_to(width * bytes_per_pixel(format), gpu.caps.pitch_align),
                       width, height, format};
    }

    u8* at(const Surface& surface, u32 x, u32 y) {
        return host.data() + surface.offset + static_cast<usize>(y) * surface.pitch +
               x * bytes_per_pixel(surface.format);
    }

    u32 pixel(const Surface& surface, u32 x, u32 y) {
        return load_pixel(surface.format, at(surface, x, y));
    }

    void put(const Surface& surface, u32 x, u32 y, u32 value) {
        store_pixel(surface.format, at(surface, x, y), value);
    }

    void clear(u8 value) {
        std::memset(host.data(), value, host.size());
        sync();
    }

    void sync() {
        std::memcpy(fake.vram() + kWindowBase, host.data(), host.size());
    }

    bool same() {
        return std::memcmp(host.data(), fake.vram() + kWindowBase, host.size()) == 0;
    }

    bool done() {
        const u64 fence = gpu.fence(gpu.ctx);
        if (fence == 0) {
            return false;
        }
        gpu.wait(gpu.ctx, fence);
        return !accel.failed();
    }
};

bool in_rect(const Box& box, const Rect& clip, i64 x, i64 y) {
    return x >= box.x && x < static_cast<i64>(box.x) + box.w && y >= box.y &&
           y < static_cast<i64>(box.y) + box.h && x >= clip.x0 && x <= clip.x1 && y >= clip.y0 &&
           y <= clip.y1;
}

void fill_all_formats(Rig& rig) {
    const struct {
        SurfaceFormat format;
        u32 value;
    } cases[] = {
        {SurfaceFormat::Lut8, 0xa7},          {SurfaceFormat::Rgb16, 0xabcd},
        {SurfaceFormat::Argb32, 0x11223344},  {SurfaceFormat::Bgrx32, 0x00112233},
        {SurfaceFormat::Rgbx32, 0x00332211},
    };
    for (const auto& c : cases) {
        const Surface surface = rig.surface(c.format, 64, 12, 6);
        rig.clear(0xee);
        const u32 empty = rig.pixel(surface, 0, 0);
        CHECK(rig.gpu.fill(rig.gpu.ctx, surface, 2, 1, 5, 3, c.value));
        CHECK(rig.reference.fill(rig.reference.ctx, surface, 2, 1, 5, 3, c.value));
        CHECK(rig.done());
        CHECK(rig.same());
        for (u32 y = 0; y < surface.height; ++y) {
            for (u32 x = 0; x < surface.width; ++x) {
                const bool inside = x >= 2 && x < 7 && y >= 1 && y < 4;
                CHECK_EQ(rig.pixel(surface, x, y), inside ? c.value : empty);
            }
        }
    }
}

void copy_overlaps(Rig& rig) {
    const Surface surface = rig.surface(SurfaceFormat::Argb32, 64, 8, 6);
    struct Shift {
        u32 sx, sy, dx, dy, w, h;
    };
    const Shift shifts[] = {
        {1, 0, 0, 0, 7, 6}, {0, 0, 1, 0, 7, 6}, {0, 1, 0, 0, 8, 5}, {0, 0, 0, 1, 8, 5},
        {0, 0, 1, 1, 7, 5}, {1, 0, 0, 1, 7, 5}, {1, 1, 0, 0, 7, 5}, {0, 1, 1, 0, 7, 5},
    };
    for (const Shift& shift : shifts) {
        rig.clear(0x5a);
        for (u32 y = 0; y < surface.height; ++y) {
            for (u32 x = 0; x < surface.width; ++x) {
                rig.put(surface, x, y, 0x1000u + x + y * 16);
            }
        }
        rig.sync();
        CHECK(rig.reference.copy(rig.reference.ctx, surface, shift.sx, shift.sy, surface,
                                 shift.dx, shift.dy, shift.w, shift.h));
        CHECK(rig.gpu.copy(rig.gpu.ctx, surface, shift.sx, shift.sy, surface, shift.dx,
                           shift.dy, shift.w, shift.h));
        CHECK(rig.done());
        CHECK(rig.same());
    }
}

void copy_between_surfaces(Rig& rig) {
    const Surface src = rig.surface(SurfaceFormat::Rgb16, 64, 6, 4);
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 256, 9, 6);
    rig.clear(0xcc);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, 0x1000u + x + y * 8);
        }
    }
    rig.sync();
    CHECK(rig.reference.copy(rig.reference.ctx, src, 1, 1, dst, 3, 2, 4, 3));
    CHECK(rig.gpu.copy(rig.gpu.ctx, src, 1, 1, dst, 3, 2, 4, 3));
    CHECK(rig.done());
    CHECK(rig.same());
}

void copy_refuses_format_mismatch(Rig& rig) {
    const Surface src = rig.surface(SurfaceFormat::Argb32, 64, 4, 4);
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 256, 4, 4);
    rig.clear(0xcc);
    rig.sync();
    CHECK(!rig.gpu.copy(rig.gpu.ctx, src, 0, 0, dst, 0, 0, 4, 4));
    CHECK(!rig.reference.copy(rig.reference.ctx, src, 0, 0, dst, 0, 0, 4, 4));
    CHECK(rig.same());
}

void scaled_copy_keeps_equal_format(Rig& rig) {
    const Surface src = rig.surface(SurfaceFormat::Rgb16, 64, 5, 3);
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 512, 17, 9);
    rig.clear(0x5a);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, 0x2000u + x + y * 5);
        }
    }
    rig.sync();
    const Box box{1, 1, 11, 7};
    const Rect clip{0, 0, 16, 8};
    CHECK(rig.reference.scaled_copy(rig.reference.ctx, src, dst, box, clip, nullptr));
    CHECK(rig.gpu.scaled_copy(rig.gpu.ctx, src, dst, box, clip, nullptr));
    CHECK(rig.done());
    CHECK(rig.same());
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            if (in_rect(box, clip, x, y)) {
                const u32 sx = static_cast<u32>((u64{x} - box.x) * src.width / box.w);
                const u32 sy = static_cast<u32>((u64{y} - box.y) * src.height / box.h);
                CHECK_EQ(rig.pixel(dst, x, y), rig.pixel(src, sx, sy));
            }
        }
    }
}

void scaled_copy_converting_formats_refused(Rig& rig) {
    const Surface lut = rig.surface(SurfaceFormat::Lut8, 64, 4, 4);
    const Surface rgb16 = rig.surface(SurfaceFormat::Rgb16, 128, 4, 4);
    const Surface argb = rig.surface(SurfaceFormat::Argb32, 192, 4, 4);
    const Surface bgrx = rig.surface(SurfaceFormat::Bgrx32, 256, 4, 4);
    const Surface rgbx = rig.surface(SurfaceFormat::Rgbx32, 320, 4, 4);
    const Box box{0, 0, 4, 4};
    const Rect clip{0, 0, 3, 3};
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, lut, bgrx, box, clip, nullptr));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, lut, rgbx, box, clip, nullptr));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, rgb16, bgrx, box, clip, nullptr));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, argb, bgrx, box, clip, nullptr));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, bgrx, rgbx, box, clip, nullptr));
}

void scaled_identity_uses_copy(Rig& rig) {
    const Surface src = rig.surface(SurfaceFormat::Argb32, 64, 5, 3);
    const Surface dst = rig.surface(SurfaceFormat::Argb32, 512, 5, 3);
    rig.clear(0x5a);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, 0x33000000u + x + y * 7);
        }
    }
    rig.sync();
    const Box box{1, 1, 5, 3};
    const Rect clip{0, 0, 4, 2};
    const u32 copies = rig.fake.copy_operations();
    const u32 scales = rig.fake.scale_operations();
    CHECK(rig.reference.scaled_copy(rig.reference.ctx, src, dst, box, clip, nullptr));
    CHECK(rig.gpu.scaled_copy(rig.gpu.ctx, src, dst, box, clip, nullptr));
    CHECK(rig.done());
    CHECK(rig.same());
    CHECK_EQ(rig.fake.copy_operations(), copies + 1);
    CHECK_EQ(rig.fake.scale_operations(), scales);
}

void upload_rows_in_each_format(Rig& rig) {
    const SurfaceFormat formats[] = {SurfaceFormat::Lut8, SurfaceFormat::Rgb16,
                                     SurfaceFormat::Argb32, SurfaceFormat::Bgrx32,
                                     SurfaceFormat::Rgbx32};
    constexpr u32 kSrcPitch = 20;
    for (SurfaceFormat format : formats) {
        const Surface dst = rig.surface(format, 256, 6, 5);
        rig.clear(0xcc);
        std::vector<u8> src(kSrcPitch * 4);
        for (usize i = 0; i < src.size(); ++i) {
            src[i] = static_cast<u8>(i * 3 + 1);
        }
        CHECK(rig.reference.upload(rig.reference.ctx, dst, 1, 1, 4, 2, src.data(), kSrcPitch));
        CHECK(rig.gpu.upload(rig.gpu.ctx, dst, 1, 1, 4, 2, src.data(), kSrcPitch));
        CHECK(rig.done());
        CHECK(rig.same());
    }
}

void refusals(Rig& rig) {
    const Surface surface = rig.surface(SurfaceFormat::Argb32, 64, 4, 4);
    const Surface other = rig.surface(SurfaceFormat::Argb32, 256, 4, 4);
    rig.clear(0x5a);
    CHECK(!rig.gpu.fill(rig.gpu.ctx, surface, 1, 0, 4, 1, 0));
    CHECK(!rig.gpu.copy(rig.gpu.ctx, surface, 1, 0, other, 0, 0, 4, 1));
    CHECK(!rig.gpu.upload(rig.gpu.ctx, surface, 1, 0, 4, 1, rig.host.data(), 16));
    const Box wide{0, 0, 10, 4};
    const Rect far{0, 0, 5, 3};
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, surface, other, wide, far, nullptr));
    CHECK(rig.gpu.fill(rig.gpu.ctx, surface, 4, 0, 0, 1, 0));
    CHECK(rig.gpu.copy(rig.gpu.ctx, surface, 4, 0, other, 0, 0, 0, 1));
    CHECK(rig.gpu.upload(rig.gpu.ctx, surface, 4, 0, 0, 1, nullptr, 0));
    CHECK(rig.gpu.scaled_copy(rig.gpu.ctx, surface, other, Box{0, 0, 0, 0}, Rect{0, 0, 3, 3},
                              nullptr));
    CHECK(rig.gpu.scaled_copy(rig.gpu.ctx, surface, other, Box{0, 0, 2, 2}, Rect{3, 3, 2, 2},
                              nullptr));
    CHECK(rig.same());

    const Surface past{static_cast<u32>(kWindowBytes) - 64, 64, 4, 2,
                       SurfaceFormat::Argb32};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, past, 0, 0, 1, 1, 0));
    CHECK(!rig.gpu.upload(rig.gpu.ctx, past, 0, 0, 1, 1, rig.host.data(), 4));
    const Surface bad_pitch{0, 65, 4, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, bad_pitch, 0, 0, 1, 1, 0));
    const Surface bad_offset{65, 64, 4, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, bad_offset, 0, 0, 1, 1, 0));
}

void caps(Rig& rig) {
    const AccelCaps caps = rig.gpu.caps;
    CHECK(caps.hardware);
    CHECK(!caps.cpu_coherent);
    CHECK_EQ(caps.pitch_align, 64u);
    CHECK_EQ(caps.offset_align, 64u);
}

void copy_refuses_overlap_with_other_pitch(Rig& rig) {
    const Surface narrow{256, 256, 8, 6, SurfaceFormat::Argb32};
    const Surface wide{256, 320, 8, 6, SurfaceFormat::Argb32};
    rig.clear(0x5a);
    for (u32 y = 0; y < narrow.height; ++y) {
        for (u32 x = 0; x < narrow.width; ++x) {
            rig.put(narrow, x, y, 0x5000u + x + y * 16);
        }
    }
    rig.sync();
    CHECK(rig.accel.overlap_ok());
    CHECK(!rig.gpu.copy(rig.gpu.ctx, narrow, 1, 0, wide, 0, 1, 7, 5));
    CHECK(!rig.gpu.copy(rig.gpu.ctx, wide, 0, 1, narrow, 1, 0, 7, 5));
    CHECK(rig.done());
    CHECK(rig.same());
}

void rows_must_not_overlap(Rig& rig) {
    rig.clear(0x5a);
    CHECK(!rig.gpu.fill(rig.gpu.ctx, Surface{0, 0, 4, 1, SurfaceFormat::Argb32}, 0, 0, 1, 1, 0));
    CHECK(!rig.gpu.fill(rig.gpu.ctx, Surface{0, 64, 32, 2, SurfaceFormat::Argb32}, 0, 0, 1, 1,
                        0));
    CHECK(!rig.gpu.copy(rig.gpu.ctx, Surface{0, 0, 4, 4, SurfaceFormat::Lut8}, 0, 0,
                        Surface{256, 64, 4, 4, SurfaceFormat::Lut8}, 0, 0, 1, 1));
    CHECK(rig.done());
    CHECK(rig.same());
    CHECK(rig.gpu.fill(rig.gpu.ctx, Surface{0, 128, 32, 2, SurfaceFormat::Argb32}, 0, 0, 1, 1,
                       0));
    CHECK(rig.done());
}

void self_test_reads_little(Rig& rig) {
    CHECK(rig.accel.scratch_reads() > 0);
    CHECK(rig.accel.scratch_reads() < 1000000u);
}

// Fill, copy, upload and scaled copy on surfaces at 4 KiB boundaries, so
// they suit any alignment the self-test settles on.
void operations_on_aligned_surfaces(Rig& rig, bool copy_on) {
    const Surface a = rig.surface(SurfaceFormat::Argb32, 0x1000, 12, 6);
    const Surface b = rig.surface(SurfaceFormat::Argb32, 0x4000, 12, 6);
    const Surface big = rig.surface(SurfaceFormat::Argb32, 0x8000, 29, 13);
    rig.clear(0x5a);
    for (u32 y = 0; y < a.height; ++y) {
        for (u32 x = 0; x < a.width; ++x) {
            rig.put(a, x, y, 0x7000u + x + y * 32);
        }
    }
    rig.sync();
    std::vector<u8> source(20 * 3);
    for (usize i = 0; i < source.size(); ++i) {
        source[i] = static_cast<u8>(i * 5 + 2);
    }
    const Box box{0, 0, 29, 13};
    const Rect clip{0, 0, 28, 12};

    CHECK(rig.gpu.fill(rig.gpu.ctx, a, 1, 1, 4, 3, 0x11223344));
    CHECK(rig.reference.fill(rig.reference.ctx, a, 1, 1, 4, 3, 0x11223344));
    CHECK_EQ(rig.gpu.copy(rig.gpu.ctx, a, 0, 0, b, 1, 1, 10, 4), copy_on);
    if (copy_on) {
        CHECK(rig.reference.copy(rig.reference.ctx, a, 0, 0, b, 1, 1, 10, 4));
    }
    CHECK(rig.gpu.upload(rig.gpu.ctx, b, 2, 2, 5, 3, source.data(), 20));
    CHECK(rig.reference.upload(rig.reference.ctx, b, 2, 2, 5, 3, source.data(), 20));
    CHECK_EQ(rig.gpu.scaled_copy(rig.gpu.ctx, a, big, box, clip, nullptr), copy_on);
    if (copy_on) {
        CHECK(rig.reference.scaled_copy(rig.reference.ctx, a, big, box, clip, nullptr));
    }
    CHECK(rig.done());
    CHECK(rig.same());
}

void hardware_needing_256() {
    Rig rig{Knobs{.pitch_align = 256, .address_align = 256}};
    CHECK_EQ(rig.gpu.caps.pitch_align, 256u);
    CHECK_EQ(rig.gpu.caps.offset_align, 256u);
    CHECK(!rig.gpu.fill(rig.gpu.ctx, Surface{0x1000, 64, 4, 4, SurfaceFormat::Argb32}, 0, 0, 1,
                        1, 0));
    CHECK(!rig.gpu.fill(rig.gpu.ctx, Surface{0x1040, 256, 4, 4, SurfaceFormat::Argb32}, 0, 0,
                        1, 1, 0));
    operations_on_aligned_surfaces(rig, true);
}

void alignment_that_fails_twice_turns_off_copy() {
    Rig rig{Knobs{.address_align = 512}};
    CHECK_EQ(rig.gpu.caps.pitch_align, 256u);
    CHECK_EQ(rig.gpu.caps.offset_align, 256u);
    CHECK(!rig.accel.overlap_ok());
    operations_on_aligned_surfaces(rig, false);
}

void blit_control_follows_the_convention() {
    {
        Rig rig;
        CHECK_EQ(rig.accel.convention(), ScaleConvention::Center);
        CHECK_EQ(rig.fake.blit_control(), 0u);
    }
    {
        Rig rig{Knobs{.origin = FakeG80::Origin::AlwaysCorner}};
        CHECK_EQ(rig.accel.convention(), ScaleConvention::Corner);
        CHECK_EQ(rig.fake.blit_control(), kBlitControlOriginCorner);
        scaled_copy_keeps_equal_format(rig);
    }
    {
        Rig rig{Knobs{.origin = FakeG80::Origin::Swapped}};
        CHECK_EQ(rig.accel.convention(), ScaleConvention::Center);
        CHECK_EQ(rig.fake.blit_control(), 0u);
        const Surface src = rig.surface(SurfaceFormat::Argb32, 64, 5, 3);
        const Surface dst = rig.surface(SurfaceFormat::Argb32, 512, 17, 9);
        CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, src, dst, Box{1, 1, 11, 7}, Rect{0, 0, 16, 8},
                                   nullptr));
        copy_between_surfaces(rig);
    }
}

}

int main() {
    {
        Rig rig;
        caps(rig);
        fill_all_formats(rig);
        copy_overlaps(rig);
        copy_between_surfaces(rig);
        copy_refuses_format_mismatch(rig);
        scaled_copy_keeps_equal_format(rig);
        scaled_copy_converting_formats_refused(rig);
        scaled_identity_uses_copy(rig);
        upload_rows_in_each_format(rig);
        refusals(rig);
        copy_refuses_overlap_with_other_pitch(rig);
        rows_must_not_overlap(rig);
        self_test_reads_little(rig);
        operations_on_aligned_surfaces(rig, true);
    }
    {
        Rig rig{Knobs{.overlap = FakeG80::Overlap::Naive}};
        CHECK(!rig.accel.overlap_ok());
        copy_overlaps(rig);
        upload_rows_in_each_format(rig);
    }
    {
        Rig rig{Knobs{.precision = 32}};
        CHECK_EQ(rig.accel.convention(), ScaleConvention::Center);
        scaled_copy_keeps_equal_format(rig);
    }
    hardware_needing_256();
    alignment_that_fails_twice_turns_off_copy();
    blit_control_follows_the_convention();
    return check::finish("test_g80_accel");
}
