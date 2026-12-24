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

#include "gfx_rig.hpp"
#include "libs/accel2d.hpp"
#include "gfx/cpu_accel.hpp"
#include "libs/cybergraphics/cybergraphics.hpp"
#include "libs/raster.hpp"

using namespace gfx_test;
using namespace hombre;

namespace {

namespace lvo = hombre::graphics_lvo;
namespace cyber = hombre::cyber;
namespace ndk = hombre::ndk;

constexpr u32 kWindowBytes = 4u << 20;
constexpr u32 kBmfDisplayable = 1u << 1;
constexpr u32 kBmfSpecialFmt = 1u << 7;
constexpr u32 kPixFmtRgb16 = 5;
constexpr u32 kPixFmtArgb32 = 11;
constexpr u32 kRp = kData + 0x100;
constexpr u32 kRp2 = kData + 0x200;
constexpr u32 kArray = kData + 0x400;

// The kernel's hook over a VramHeap, its guest addresses from start on.
class FakeVideoMemory {
public:
    FakeVideoMemory(u32 start, u32 bytes) : start_(start), heap_(0, bytes) {}

    gfx::VideoMemory memory() { return {this, alloc, free, contains}; }

private:
    static u32 alloc(void* ctx, u32 bytes, gfx::VramHeap::Kind kind) {
        FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        const u32 offset = self.heap_.alloc(bytes, gfx::kVideoAlignment, kind);
        return offset == gfx::VramHeap::kFailed ? 0 : self.start_ + offset;
    }

    static void free(void* ctx, u32 address) {
        FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        self.heap_.free(address - self.start_);
    }

    static bool contains(void* ctx, u32 address) {
        const FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        return address >= self.start_ && address < self.start_ + self.heap_.capacity();
    }

    u32 start_;
    gfx::VramHeap heap_;
};

// Records what the raster library asks of the accelerator and draws it with
// the CPU engine, so that the pixels come out as they do without one.
class RecordingAccel {
public:
    struct Fill {
        gfx::Surface surface;
        u32 x, y, w, h, value;
    };
    struct Copy {
        gfx::Surface src;
        u32 sx, sy;
        gfx::Surface dst;
        u32 dx, dy, w, h;
    };
    struct Upload {
        gfx::Surface dst;
        u32 x, y, w, h;
    };

    RecordingAccel(u8* memory, u32 bytes) : cpu_(memory, bytes), engine_(cpu_.accel()) {}

    gfx::Accel2D accel() {
        gfx::Accel2D accel = engine_;
        accel.ctx = this;
        accel.fill = fill;
        accel.copy = copy;
        accel.upload = upload;
        accel.fence = fence;
        accel.wait = wait;
        return accel;
    }

    std::vector<Fill> fills;
    std::vector<Copy> copies;
    std::vector<Upload> uploads;
    u32 fences = 0;
    u32 waits = 0;

private:
    static bool fill(void* ctx, const gfx::Surface& s, u32 x, u32 y, u32 w, u32 h, u32 value) {
        RecordingAccel& self = *static_cast<RecordingAccel*>(ctx);
        if (!self.engine_.fill(self.engine_.ctx, s, x, y, w, h, value)) {
            return false;
        }
        self.fills.push_back(Fill{s, x, y, w, h, value});
        return true;
    }

    static bool copy(void* ctx, const gfx::Surface& src, u32 sx, u32 sy,
                     const gfx::Surface& dst, u32 dx, u32 dy, u32 w, u32 h) {
        RecordingAccel& self = *static_cast<RecordingAccel*>(ctx);
        if (!self.engine_.copy(self.engine_.ctx, src, sx, sy, dst, dx, dy, w, h)) {
            return false;
        }
        self.copies.push_back(Copy{src, sx, sy, dst, dx, dy, w, h});
        return true;
    }

    static bool upload(void* ctx, const gfx::Surface& dst, u32 x, u32 y, u32 w, u32 h,
                       const u8* src, u32 src_pitch) {
        RecordingAccel& self = *static_cast<RecordingAccel*>(ctx);
        if (!self.engine_.upload(self.engine_.ctx, dst, x, y, w, h, src, src_pitch)) {
            return false;
        }
        self.uploads.push_back(Upload{dst, x, y, w, h});
        return true;
    }

    static u64 fence(void* ctx) {
        RecordingAccel& self = *static_cast<RecordingAccel*>(ctx);
        ++self.fences;
        return self.engine_.fence(self.engine_.ctx);
    }

    static void wait(void* ctx, u64 fence) {
        RecordingAccel& self = *static_cast<RecordingAccel*>(ctx);
        ++self.waits;
        self.engine_.wait(self.engine_.ctx, fence);
    }

    gfx::CpuAccel cpu_;
    gfx::Accel2D engine_;
};

// A graphics rig whose window is host memory at kTestGuestBytes, with the
// recording accelerator installed over it.
class AccelRig {
public:
    AccelRig()
        : rig(kWindowBytes), vram(kTestGuestBytes, kWindowBytes),
          engine(rig.host(kTestGuestBytes), kWindowBytes), accel_(engine.accel()) {
        rig.graphics.set_video_memory(vram.memory());
        raster::set_accel(&accel_, offset);
    }

    ~AccelRig() { raster::set_accel(nullptr, nullptr); }

    AccelRig(const AccelRig&) = delete;
    AccelRig& operator=(const AccelRig&) = delete;

    static u32 offset(u32 address) { return address - kTestGuestBytes; }

    GfxRig rig;
    FakeVideoMemory vram;
    RecordingAccel engine;

private:
    gfx::Accel2D accel_;
};

u32 pixfmt_flag(PixFmt fmt) {
    const u32 pixfmt =
        fmt == PixFmt::Lut8 ? 0u : fmt == PixFmt::Rgb16 ? kPixFmtRgb16 : kPixFmtArgb32;
    return kBmfSpecialFmt | (pixfmt << 24);
}

u32 displayable(AccelRig& a, PixFmt fmt) {
    a.rig.cpu().d[0] = 64;
    a.rig.cpu().d[1] = 64;
    a.rig.cpu().d[2] = 32;
    a.rig.cpu().d[3] = pixfmt_flag(fmt) | kBmfDisplayable;
    a.rig.cpu().a[0] = 0;
    const u32 bitmap = a.rig.result(Base::Graphics, lvo::AllocBitMap);
    CHECK(bitmap != 0);
    CHECK(a.rig.graphics.deep(bitmap)->vram);
    return bitmap;
}

u32 ram_bitmap(AccelRig& a, PixFmt fmt) {
    const u32 bitmap = a.rig.graphics.alloc_deep_bitmap(64, 64, fmt);
    CHECK(bitmap != 0);
    CHECK(!a.rig.graphics.deep(bitmap)->vram);
    return bitmap;
}

u32 rastport(AccelRig& a, u32 rp, u32 bitmap) {
    a.rig.cpu().a[1] = rp;
    a.rig.call(Base::Graphics, lvo::InitRastPort);
    a.rig.put32(rp + ndk::rp_BitMap, bitmap);
    return rp;
}

void set_pen(AccelRig& a, u32 rp, u32 pen) {
    a.rig.cpu().a[1] = rp;
    a.rig.cpu().d[0] = pen;
    a.rig.call(Base::Graphics, lvo::SetAPen);
}

void rect_fill(AccelRig& a, u32 rp, i32 x0, i32 y0, i32 x1, i32 y1) {
    a.rig.cpu().a[1] = rp;
    a.rig.cpu().d[0] = static_cast<u32>(x0);
    a.rig.cpu().d[1] = static_cast<u32>(y0);
    a.rig.cpu().d[2] = static_cast<u32>(x1);
    a.rig.cpu().d[3] = static_cast<u32>(y1);
    CHECK_EQ(a.rig.call(Base::Graphics, lvo::RectFill), ExitReason::Halt);
}

void scroll(AccelRig& a, u32 rp, i32 dx, i32 dy, i32 x0, i32 y0, i32 x1, i32 y1) {
    a.rig.cpu().a[1] = rp;
    a.rig.cpu().d[0] = static_cast<u32>(dx);
    a.rig.cpu().d[1] = static_cast<u32>(dy);
    a.rig.cpu().d[2] = static_cast<u32>(x0);
    a.rig.cpu().d[3] = static_cast<u32>(y0);
    a.rig.cpu().d[4] = static_cast<u32>(x1);
    a.rig.cpu().d[5] = static_cast<u32>(y1);
    CHECK_EQ(a.rig.call(Base::Graphics, lvo::ScrollRaster), ExitReason::Halt);
}

void blt(AccelRig& a, u32 src, u32 dst, i32 sx, i32 sy, i32 dx, i32 dy, i32 w, i32 h) {
    a.rig.cpu().a[0] = src;
    a.rig.cpu().d[0] = static_cast<u32>(sx);
    a.rig.cpu().d[1] = static_cast<u32>(sy);
    a.rig.cpu().a[1] = dst;
    a.rig.cpu().d[2] = static_cast<u32>(dx);
    a.rig.cpu().d[3] = static_cast<u32>(dy);
    a.rig.cpu().d[4] = static_cast<u32>(w);
    a.rig.cpu().d[5] = static_cast<u32>(h);
    a.rig.cpu().d[6] = 0xC0;
    a.rig.cpu().d[7] = 0xFF;
    a.rig.cpu().a[2] = 0;
    CHECK_EQ(a.rig.call(Base::Graphics, lvo::BltBitMap), ExitReason::Halt);
}

ExitReason call_cyber(AccelRig& a, CyberGraphics& c, u32 offset) {
    a.rig.put16(kCall, 0x4EAE);
    a.rig.put16(kCall + 2, static_cast<u16>(0x10000 - offset));
    a.rig.put16(kCall + 4, 0x4EF8);
    a.rig.put16(kCall + 6, 0x0400);
    a.rig.jit.flush();
    a.rig.machine.cpu.a[6] = c.base();
    a.rig.machine.cpu.a[7] = kStack;
    a.rig.machine.cpu.pc = kCall;
    return a.rig.jit.run(1000000);
}

std::vector<u8> pixels(AccelRig& a, u32 bitmap) {
    const hombre::DeepBitmap* deep = a.rig.graphics.deep(bitmap);
    std::vector<u8> bytes(deep->pixel_bytes);
    for (u32 i = 0; i < deep->pixel_bytes; ++i) {
        bytes[i] = static_cast<u8>(a.rig.get8(deep->pixels + i));
    }
    return bytes;
}

void put_pixels(AccelRig& a, u32 bitmap, const std::vector<u8>& bytes) {
    const hombre::DeepBitmap* deep = a.rig.graphics.deep(bitmap);
    CHECK_EQ(bytes.size(), deep->pixel_bytes);
    for (u32 i = 0; i < deep->pixel_bytes; ++i) {
        a.rig.put8(deep->pixels + i, bytes[i]);
    }
}

std::vector<u8> pattern(const hombre::DeepBitmap& deep) {
    std::vector<u8> bytes(deep.pixel_bytes);
    for (u32 i = 0; i < deep.pixel_bytes; ++i) {
        bytes[i] = static_cast<u8>(i * 37 + 11);
    }
    return bytes;
}

void rect_fill_uses_the_accelerator() {
    AccelRig a;
    const u32 vram = displayable(a, PixFmt::Argb32);
    const u32 ram = ram_bitmap(a, PixFmt::Argb32);
    const u32 vram_rp = rastport(a, kRp, vram);
    const u32 ram_rp = rastport(a, kRp2, ram);
    for (const u32 rp : {vram_rp, ram_rp}) {
        set_pen(a, rp, 2);
        rect_fill(a, rp, 4, 4, 20, 10);
    }
    CHECK_EQ(a.engine.fills.size(), 1u);
    const RecordingAccel::Fill& fill = a.engine.fills[0];
    CHECK_EQ(fill.surface.offset, a.rig.graphics.deep(vram)->pixels - kTestGuestBytes);
    CHECK_EQ(fill.x, 4u);
    CHECK_EQ(fill.y, 4u);
    CHECK_EQ(fill.w, 17u);
    CHECK_EQ(fill.h, 7u);
    CHECK_EQ(fill.value, 0xFFFFFFFFu);
    CHECK(pixels(a, vram) == pixels(a, ram));
}

void scroll_uses_a_copy_and_two_fills() {
    AccelRig a;
    const u32 vram = displayable(a, PixFmt::Argb32);
    const u32 ram = ram_bitmap(a, PixFmt::Argb32);
    const std::vector<u8> before = pattern(*a.rig.graphics.deep(vram));
    put_pixels(a, vram, before);
    put_pixels(a, ram, before);
    const u32 vram_rp = rastport(a, kRp, vram);
    const u32 ram_rp = rastport(a, kRp2, ram);
    scroll(a, vram_rp, 5, -3, 1, 1, 40, 30);
    scroll(a, ram_rp, 5, -3, 1, 1, 40, 30);
    CHECK_EQ(a.engine.copies.size(), 1u);
    CHECK_EQ(a.engine.fills.size(), 2u);
    const RecordingAccel::Copy& copy = a.engine.copies[0];
    CHECK_EQ(copy.sx, 6u);
    CHECK_EQ(copy.sy, 1u);
    CHECK_EQ(copy.dx, 1u);
    CHECK_EQ(copy.dy, 4u);
    CHECK_EQ(copy.w, 35u);
    CHECK_EQ(copy.h, 27u);
    const RecordingAccel::Fill& rows = a.engine.fills[0];
    CHECK_EQ(rows.x, 1u);
    CHECK_EQ(rows.y, 1u);
    CHECK_EQ(rows.w, 40u);
    CHECK_EQ(rows.h, 3u);
    const RecordingAccel::Fill& columns = a.engine.fills[1];
    CHECK_EQ(columns.x, 36u);
    CHECK_EQ(columns.y, 4u);
    CHECK_EQ(columns.w, 5u);
    CHECK_EQ(columns.h, 27u);
    CHECK_EQ(rows.value, 0xFFAAAAAAu);
    CHECK_EQ(columns.value, 0xFFAAAAAAu);
    CHECK(pixels(a, vram) == pixels(a, ram));
}

void blt_between_video_bitmaps_uses_a_copy() {
    AccelRig a;
    const u32 src = displayable(a, PixFmt::Argb32);
    const u32 dst = displayable(a, PixFmt::Argb32);
    const u32 ram = ram_bitmap(a, PixFmt::Argb32);
    put_pixels(a, src, pattern(*a.rig.graphics.deep(src)));
    blt(a, src, dst, 3, 2, 10, 5, 20, 14);
    blt(a, src, ram, 3, 2, 10, 5, 20, 14);
    CHECK_EQ(a.engine.copies.size(), 1u);
    const RecordingAccel::Copy& copy = a.engine.copies[0];
    CHECK_EQ(copy.src.offset, a.rig.graphics.deep(src)->pixels - kTestGuestBytes);
    CHECK_EQ(copy.dst.offset, a.rig.graphics.deep(dst)->pixels - kTestGuestBytes);
    CHECK_EQ(copy.sx, 3u);
    CHECK_EQ(copy.sy, 2u);
    CHECK_EQ(copy.dx, 10u);
    CHECK_EQ(copy.dy, 5u);
    CHECK_EQ(copy.w, 20u);
    CHECK_EQ(copy.h, 14u);
    CHECK(pixels(a, dst) == pixels(a, ram));
}

void write_pixel_array_uploads_a_raw_source() {
    AccelRig a;
    CyberGraphics c;
    CHECK(c.init(a.rig.machine, a.rig.exec, a.rig.graphics));
    const u32 vram = displayable(a, PixFmt::Argb32);
    const u32 ram = ram_bitmap(a, PixFmt::Argb32);
    const u32 vram_rp = rastport(a, kRp, vram);
    const u32 ram_rp = rastport(a, kRp2, ram);
    constexpr u32 kModulo = 64;
    constexpr u32 kWidth = 5;
    constexpr u32 kHeight = 4;
    for (u32 row = 0; row < kHeight; ++row) {
        for (u32 column = 0; column < kWidth; ++column) {
            const u32 at = kArray + row * kModulo + column * 4;
            const u32 value = 0xFF000000u | (row << 16) | (column << 8) | (row + column);
            a.rig.put8(at, value >> 24);
            a.rig.put8(at + 1, value >> 16);
            a.rig.put8(at + 2, value >> 8);
            a.rig.put8(at + 3, value);
        }
    }
    const auto write = [&](u32 rp) {
        a.rig.cpu().a[0] = kArray;
        a.rig.cpu().d[0] = 0;
        a.rig.cpu().d[1] = 0;
        a.rig.cpu().d[2] = kModulo;
        a.rig.cpu().a[1] = rp;
        a.rig.cpu().d[3] = 3;
        a.rig.cpu().d[4] = 2;
        a.rig.cpu().d[5] = kWidth;
        a.rig.cpu().d[6] = kHeight;
        a.rig.cpu().d[7] = cyber::RECTFMT_RAW;
        return call_cyber(a, c, hombre::cybergraphics_lvo::WritePixelArray);
    };
    CHECK_EQ(write(vram_rp), ExitReason::Halt);
    CHECK_EQ(write(ram_rp), ExitReason::Halt);
    CHECK_EQ(a.engine.uploads.size(), 1u);
    const RecordingAccel::Upload& upload = a.engine.uploads[0];
    CHECK_EQ(upload.dst.offset, a.rig.graphics.deep(vram)->pixels - kTestGuestBytes);
    CHECK_EQ(upload.x, 3u);
    CHECK_EQ(upload.y, 2u);
    CHECK_EQ(upload.w, kWidth);
    CHECK_EQ(upload.h, kHeight);
    CHECK(pixels(a, vram) == pixels(a, ram));
    // A source of another format is converted on the CPU, as before.
    a.rig.cpu().a[0] = kArray;
    a.rig.cpu().a[1] = vram_rp;
    a.rig.cpu().d[7] = cyber::RECTFMT_RGB;
    CHECK_EQ(call_cyber(a, c, hombre::cybergraphics_lvo::WritePixelArray), ExitReason::Halt);
    CHECK_EQ(a.engine.uploads.size(), 1u);
}

void ram_bitmaps_stay_on_the_cpu() {
    AccelRig a;
    const u32 one = ram_bitmap(a, PixFmt::Argb32);
    const u32 two = ram_bitmap(a, PixFmt::Argb32);
    const u32 rp = rastport(a, kRp, one);
    set_pen(a, rp, 2);
    rect_fill(a, rp, 1, 1, 8, 8);
    scroll(a, rp, 2, 2, 0, 0, 20, 20);
    blt(a, one, two, 0, 0, 4, 4, 10, 10);
    CyberGraphics c;
    CHECK(c.init(a.rig.machine, a.rig.exec, a.rig.graphics));
    a.rig.cpu().a[0] = kArray;
    a.rig.cpu().a[1] = rp;
    a.rig.cpu().d[2] = 16;
    a.rig.cpu().d[5] = 2;
    a.rig.cpu().d[6] = 2;
    a.rig.cpu().d[7] = cyber::RECTFMT_RAW;
    CHECK_EQ(call_cyber(a, c, hombre::cybergraphics_lvo::WritePixelArray), ExitReason::Halt);
    CHECK(a.engine.fills.empty());
    CHECK(a.engine.copies.empty());
    CHECK(a.engine.uploads.empty());
    CHECK_EQ(raster::g_cpu_accesses, 0u);
}

void cpu_access_waits_and_the_native_guard_waits_on_exit() {
    AccelRig a;
    const u32 vram = displayable(a, PixFmt::Argb32);
    const u32 rp = rastport(a, kRp, vram);
    set_pen(a, rp, 2);
    raster::Bitmap bitmap{};
    native::Bus bus(a.rig.machine);
    CHECK(raster::load_bitmap(bus, vram, bitmap));
    CHECK(bitmap.vram);

    raster::fill_rect(bus, bitmap, raster::Clip{0, 0, 63, 63}, Rect{2, 2, 9, 9}, 2);
    CHECK_EQ(a.engine.fills.size(), 1u);
    CHECK_EQ(a.engine.waits, 0u);
    const u32 accesses = raster::g_cpu_accesses;
    CHECK_EQ(raster::read_pixel(bus, bitmap, 3, 3), 2u);
    CHECK(a.engine.waits > 0u);
    CHECK(raster::g_cpu_accesses > accesses);

    const u32 waits = a.engine.waits;
    rect_fill(a, rp, 1, 1, 4, 4);
    CHECK_EQ(a.engine.fills.size(), 2u);
    CHECK(a.engine.waits > waits);
}

}

int main() {
    rect_fill_uses_the_accelerator();
    scroll_uses_a_copy_and_two_fills();
    blt_between_video_bitmaps_uses_a_copy();
    write_pixel_array_uploads_a_raw_source();
    ram_bitmaps_stay_on_the_cpu();
    cpu_access_waits_and_the_native_guard_waits_on_exit();
    return check::finish("test_raster_accel");
}
