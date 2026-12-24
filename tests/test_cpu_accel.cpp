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

#include "gfx/cpu_accel.hpp"
#include "libs/accel2d.hpp"
#include "pixel_format.hpp"
#include "check.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::gfx;

namespace {

constexpr u32 kMemory = 1 << 16;
constexpr u8 kClear = 0x5A;

class Rig {
public:
    Rig() : memory_(kMemory, kClear), cpu_(memory_.data(), kMemory), gpu_(cpu_.accel()) {}

    Surface surface(SurfaceFormat format, u32 offset, u32 width, u32 height, u32 padding = 0) {
        return Surface{offset, width * bytes_per_pixel(format) + padding, width, height, format};
    }

    u8* at(const Surface& surface, u32 x, u32 y) {
        return memory_.data() + surface.offset + static_cast<usize>(y) * surface.pitch +
               x * bytes_per_pixel(surface.format);
    }

    u32 pixel(const Surface& surface, u32 x, u32 y) {
        return load_pixel(surface.format, at(surface, x, y));
    }

    void put(const Surface& surface, u32 x, u32 y, u32 value) {
        store_pixel(surface.format, at(surface, x, y), value);
    }

    void clear(const Surface& surface, u8 value) {
        for (u32 y = 0; y < surface.height; ++y) {
            std::memset(memory_.data() + surface.offset + static_cast<usize>(y) * surface.pitch,
                        value, surface.width * bytes_per_pixel(surface.format));
        }
    }

    Accel2D& gpu() { return gpu_; }
    std::vector<u8>& memory() { return memory_; }

private:
    std::vector<u8> memory_;
    CpuAccel cpu_;
    Accel2D gpu_;
};

bool in_rect(const Box& box, const Rect& clip, i64 x, i64 y) {
    return x >= box.x && x < static_cast<i64>(box.x) + box.w && y >= box.y &&
           y < static_cast<i64>(box.y) + box.h && x >= clip.x0 && x <= clip.x1 && y >= clip.y0 &&
           y <= clip.y1;
}

void fill_all_formats() {
    Rig rig;
    const struct {
        SurfaceFormat format;
        u32 value;
    } cases[] = {
        {SurfaceFormat::Lut8, 0xA7},   {SurfaceFormat::Rgb16, 0xABCD},
        {SurfaceFormat::Argb32, 0x11223344}, {SurfaceFormat::Bgrx32, 0x00112233},
        {SurfaceFormat::Rgbx32, 0x00332211},
    };
    for (const auto& c : cases) {
        const Surface s = rig.surface(c.format, 64, 12, 6, 5);
        rig.clear(s, 0xEE);
        const u32 empty = rig.pixel(s, 0, 0);
        CHECK(rig.gpu().fill(rig.gpu().ctx, s, 2, 1, 5, 3, c.value));
        for (u32 y = 0; y < s.height; ++y) {
            for (u32 x = 0; x < s.width; ++x) {
                const bool inside = x >= 2 && x < 7 && y >= 1 && y < 4;
                CHECK_EQ(rig.pixel(s, x, y), inside ? c.value : empty);
            }
        }
    }
}

void copy_case(u32 sx, u32 sy, u32 dx, u32 dy, u32 w, u32 h) {
    Rig rig;
    const Surface s = rig.surface(SurfaceFormat::Argb32, 32, 8, 6, 12);
    std::vector<u32> before;
    for (u32 y = 0; y < s.height; ++y) {
        for (u32 x = 0; x < s.width; ++x) {
            rig.put(s, x, y, 0x1000u + x + y * 16);
            before.push_back(rig.pixel(s, x, y));
        }
    }
    CHECK(rig.gpu().copy(rig.gpu().ctx, s, sx, sy, s, dx, dy, w, h));
    for (u32 y = 0; y < s.height; ++y) {
        for (u32 x = 0; x < s.width; ++x) {
            const bool moved = x >= dx && x < dx + w && y >= dy && y < dy + h;
            const u32 expected = moved ? before[(y - dy + sy) * s.width + x - dx + sx]
                                       : before[y * s.width + x];
            CHECK_EQ(rig.pixel(s, x, y), expected);
        }
    }
}

void copy_overlaps_in_every_direction() {
    copy_case(1, 0, 0, 0, 7, 6);
    copy_case(0, 0, 1, 0, 7, 6);
    copy_case(0, 1, 0, 0, 8, 5);
    copy_case(0, 0, 0, 1, 8, 5);
    copy_case(0, 0, 1, 1, 7, 5);
    copy_case(1, 0, 0, 1, 7, 5);
}

void copy_between_surfaces() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Rgb16, 16, 6, 4, 4);
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 256, 9, 6, 10);
    rig.clear(dst, 0xCC);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, 0x1000u + x + y * 8);
        }
    }
    CHECK(rig.gpu().copy(rig.gpu().ctx, src, 1, 1, dst, 3, 2, 4, 3));
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            const bool moved = x >= 3 && x < 7 && y >= 2 && y < 5;
            const u32 expected = moved ? 0x1000u + (x - 3 + 1) + (y - 2 + 1) * 8 : 0xCCCCu;
            CHECK_EQ(rig.pixel(dst, x, y), expected);
        }
    }
}

void copy_refuses_format_mismatch() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Argb32, 16, 4, 4, 0);
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 256, 4, 4, 0);
    rig.clear(dst, 0xCC);
    CHECK(!rig.gpu().copy(rig.gpu().ctx, src, 0, 0, dst, 0, 0, 4, 4));
    CHECK_EQ(rig.pixel(dst, 0, 0), 0xCCCCu);
}

void scaled_copy_lut8_to_scanout() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Lut8, 100, 5, 3, 3);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, y * 5 + x);
        }
    }
    const Surface dst = rig.surface(SurfaceFormat::Bgrx32, 1024, 20, 10, 4);
    rig.clear(dst, 0x00);
    u32 lut[256] = {};
    for (u32 pen = 0; pen < 256; ++pen) {
        lut[pen] = (pen * 0x010203u) & 0x00FFFFFFu;
    }
    const Box box{2, 1, 17, 8};
    const Rect clip{5, 2, 16, 7};
    CHECK(rig.gpu().scaled_copy(rig.gpu().ctx, src, dst, box, clip, lut));
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            u32 expected = 0;
            if (in_rect(box, clip, x, y)) {
                const u32 source_x = static_cast<u32>((static_cast<u64>(x) - box.x) * src.width /
                                                      box.w);
                const u32 source_y = static_cast<u32>((static_cast<u64>(y) - box.y) * src.height /
                                                      box.h);
                row_to_framebuffer(PixFmt::Lut8, rig.at(src, source_x, source_y), 1, lut, true,
                                   &expected);
            }
            CHECK_EQ(rig.pixel(dst, x, y), expected);
        }
    }
}

void scaled_copy_rgb16_to_rgbx() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Rgb16, 32, 7, 4, 4);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, encode_rgb(PixFmt::Rgb16, static_cast<u8>(x * 31),
                                          static_cast<u8>(y * 63), static_cast<u8>(x * y * 11)));
        }
    }
    const Surface dst = rig.surface(SurfaceFormat::Rgbx32, 2048, 25, 13, 8);
    rig.clear(dst, 0x00);
    const Box box{3, 2, 19, 9};
    const Rect clip{6, 4, 21, 10};
    CHECK(rig.gpu().scaled_copy(rig.gpu().ctx, src, dst, box, clip, nullptr));
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            u32 expected = 0;
            if (in_rect(box, clip, x, y)) {
                const u32 source_x = static_cast<u32>((static_cast<u64>(x) - box.x) * src.width /
                                                      box.w);
                const u32 source_y = static_cast<u32>((static_cast<u64>(y) - box.y) * src.height /
                                                      box.h);
                row_to_framebuffer(PixFmt::Rgb16, rig.at(src, source_x, source_y), 1, nullptr,
                                   false, &expected);
            }
            CHECK_EQ(rig.pixel(dst, x, y), expected);
        }
    }
}

void scaled_copy_argb32_to_scanout() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Argb32, 64, 6, 3, 0);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, encode_rgb(PixFmt::Argb32, static_cast<u8>(x * 40),
                                          static_cast<u8>(y * 80), static_cast<u8>(x + y)));
        }
    }
    const Surface dst = rig.surface(SurfaceFormat::Bgrx32, 4096, 15, 8, 0);
    rig.clear(dst, 0x00);
    const Box box{0, 0, 15, 8};
    const Rect clip{2, 1, 13, 6};
    CHECK(rig.gpu().scaled_copy(rig.gpu().ctx, src, dst, box, clip, nullptr));
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            u32 expected = 0;
            if (in_rect(box, clip, x, y)) {
                const u32 source_x = static_cast<u32>(static_cast<u64>(x) * src.width / box.w);
                const u32 source_y = static_cast<u32>(static_cast<u64>(y) * src.height / box.h);
                row_to_framebuffer(PixFmt::Argb32, rig.at(src, source_x, source_y), 1, nullptr,
                                   true, &expected);
            }
            CHECK_EQ(rig.pixel(dst, x, y), expected);
        }
    }
}

void scaled_copy_keeps_equal_format() {
    Rig rig;
    const Surface src = rig.surface(SurfaceFormat::Rgb16, 32, 5, 3, 6);
    for (u32 y = 0; y < src.height; ++y) {
        for (u32 x = 0; x < src.width; ++x) {
            rig.put(src, x, y, 0x2000u + x + y * 5);
        }
    }
    const Surface dst = rig.surface(SurfaceFormat::Rgb16, 512, 17, 9, 2);
    rig.clear(dst, 0x00);
    const Box box{1, 1, 11, 7};
    const Rect clip{0, 0, 16, 8};
    CHECK(rig.gpu().scaled_copy(rig.gpu().ctx, src, dst, box, clip, nullptr));
    for (u32 y = 0; y < dst.height; ++y) {
        for (u32 x = 0; x < dst.width; ++x) {
            u32 expected = 0;
            if (in_rect(box, clip, x, y)) {
                const u32 source_x = static_cast<u32>((static_cast<u64>(x) - box.x) * src.width /
                                                      box.w);
                const u32 source_y = static_cast<u32>((static_cast<u64>(y) - box.y) * src.height /
                                                      box.h);
                expected = rig.pixel(src, source_x, source_y);
            }
            CHECK_EQ(rig.pixel(dst, x, y), expected);
        }
    }
}

void scaled_copy_refusals() {
    Rig rig;
    const Surface lut = rig.surface(SurfaceFormat::Lut8, 16, 4, 4, 0);
    const Surface rgb16 = rig.surface(SurfaceFormat::Rgb16, 64, 4, 4, 0);
    const Surface scanout = rig.surface(SurfaceFormat::Bgrx32, 256, 4, 4, 0);
    CHECK(!rig.gpu().scaled_copy(rig.gpu().ctx, lut, rgb16, Box{0, 0, 4, 4}, Rect{0, 0, 3, 3},
                                 nullptr));
    CHECK(!rig.gpu().scaled_copy(rig.gpu().ctx, lut, scanout, Box{0, 0, 4, 4}, Rect{0, 0, 3, 3},
                                 nullptr));
    CHECK(!rig.gpu().scaled_copy(rig.gpu().ctx, rgb16, lut, Box{0, 0, 4, 4}, Rect{0, 0, 3, 3},
                                 nullptr));
}

void upload_rows_in_each_format() {
    const SurfaceFormat formats[] = {SurfaceFormat::Lut8, SurfaceFormat::Rgb16,
                                     SurfaceFormat::Argb32};
    constexpr u32 kSrcPitch = 20;
    for (SurfaceFormat format : formats) {
        Rig rig;
        const Surface dst = rig.surface(format, 256, 6, 5, 7);
        rig.clear(dst, 0xCC);
        const u32 empty = rig.pixel(dst, 0, 0);
        std::vector<u8> src(kSrcPitch * 4);
        for (usize i = 0; i < src.size(); ++i) {
            src[i] = static_cast<u8>(i * 3 + 1);
        }
        CHECK(rig.gpu().upload(rig.gpu().ctx, dst, 1, 1, 4, 2, src.data(), kSrcPitch));
        for (u32 y = 0; y < dst.height; ++y) {
            for (u32 x = 0; x < dst.width; ++x) {
                const bool moved = x >= 1 && x < 5 && y >= 1 && y < 3;
                const u32 expected =
                    moved ? load_pixel(format, src.data() + (y - 1) * kSrcPitch +
                                                    (x - 1) * bytes_per_pixel(format))
                          : empty;
                CHECK_EQ(rig.pixel(dst, x, y), expected);
            }
        }
    }
}

void refuses_surfaces_past_memory() {
    Rig rig;
    const Surface fitting =
        rig.surface(SurfaceFormat::Argb32, kMemory - 4 * 4 * 2, 4, 2, 0);
    CHECK(rig.gpu().fill(rig.gpu().ctx, fitting, 0, 0, 1, 1, 0x11223344));
    const Surface past = rig.surface(SurfaceFormat::Argb32, kMemory - 4 * 4 * 2 + 1, 4, 2, 0);
    CHECK(!rig.gpu().fill(rig.gpu().ctx, past, 0, 0, 1, 1, 0x11223344));
    CHECK(!rig.gpu().upload(rig.gpu().ctx, past, 0, 0, 1, 1, rig.memory().data(), 4));
    CHECK(!rig.gpu().copy(rig.gpu().ctx, past, 0, 0, fitting, 0, 0, 1, 1));
    CHECK(!rig.gpu().copy(rig.gpu().ctx, fitting, 0, 0, past, 0, 0, 1, 1));
    CHECK(!rig.gpu().scaled_copy(rig.gpu().ctx, past, fitting, Box{0, 0, 1, 1},
                                 Rect{0, 0, 0, 0}, nullptr));
    CHECK(!rig.gpu().scaled_copy(rig.gpu().ctx, fitting, past, Box{0, 0, 1, 1},
                                 Rect{0, 0, 0, 0}, nullptr));
    CHECK_EQ(rig.memory()[kMemory - 1], kClear);
}

void caps_and_fence() {
    Rig rig;
    CHECK(!rig.gpu().caps.hardware);
    CHECK(rig.gpu().caps.cpu_coherent);
    CHECK_EQ(rig.gpu().fence(rig.gpu().ctx), 0u);
    rig.gpu().wait(rig.gpu().ctx, rig.gpu().fence(rig.gpu().ctx));
}

}

int main() {
    fill_all_formats();
    copy_overlaps_in_every_direction();
    copy_between_surfaces();
    copy_refuses_format_mismatch();
    scaled_copy_lut8_to_scanout();
    scaled_copy_rgb16_to_rgbx();
    scaled_copy_argb32_to_scanout();
    scaled_copy_keeps_equal_format();
    scaled_copy_refusals();
    upload_rows_in_each_format();
    refuses_surfaces_past_memory();
    caps_and_fence();
    return check::finish("test_cpu_accel");
}
