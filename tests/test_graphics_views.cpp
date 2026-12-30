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

#include "failing_memory.hpp"
#include "hardware/copper.hpp"
#include "hardware/custom_chips.hpp"
#include "libs/intuition/intuition_lvo.hpp"

#include <algorithm>
#include <memory>

using namespace gfx_test;
using namespace hombre;
namespace lvo = hombre::graphics_lvo;

// Views a program builds are run through the chips as the kernel does and
// the picture they give is compared with the bitmaps they show.

namespace {

constexpr u32 kView = kData;
constexpr u32 kVp = kData + 0x100;
constexpr u32 kRasInfo = kData + 0x200;
constexpr u32 kBitMap = kData + 0x300;
constexpr u32 kColours = kData + 0x400;
constexpr u32 kPart = 0x40;  // from one ViewPort's structures to the next's
constexpr u32 kLace = 0x0004;
constexpr u32 kHires = 0x8000;

// A ViewPort to show and the bitmap it shows.
struct Shape {
    i32 dx = 0;
    i32 dy = 0;
    u32 width = 320;
    u32 height = 200;
    u32 modes = 0;
    u32 depth = 5;
    i32 rx = 0;
    i32 ry = 0;
    u32 bitmap_width = 320;
    u32 bitmap_height = 200;
    bool colour_map = true;
};

u32 rgb4(u32 value) {
    return ((value >> 8) & 15) * 0x110000 + ((value >> 4) & 15) * 0x1100 + (value & 15) * 0x11;
}

struct ViewRig : GfxRig {
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();
    u32 list = 0;
    u32 loads = 0;

    explicit ViewRig(Chipset set = Chipset::Aga) {
        chips.reset();
        chips.set_chipset(set);
        chips.write_word(CustomChips::DMACON, 0x8380);
        graphics.set_chip_rev_bits(chip_rev_bits(set));
        graphics.set_view_loaded(
            [](void* ctx, u32 loaded) {
                ViewRig& r = *static_cast<ViewRig*>(ctx);
                r.list = loaded;
                ++r.loads;
            },
            this);
        cpu().a[1] = kView;
        call(Base::Graphics, lvo::InitView);
    }

    u32 vp(u32 n) const { return kVp + n * kPart; }

    // The value of the bitmap's pixel, for ViewPort n.
    static u32 pen(u32 n, i32 x, i32 y, u32 depth) {
        const u32 mix = static_cast<u32>(x) * 7 + static_cast<u32>(y) * 13 +
                        static_cast<u32>(x / 16) * 5 + n * 3;
        return (mix ^ (mix >> 5)) & ((1u << depth) - 1);
    }

    static u32 colour(u32 n, u32 entry) { return (entry * 0x35 + n * 0x421 + 0x123) & 0xFFF; }

    // Makes ViewPort n of the View with a bitmap full of pixels.
    void add(u32 n, const Shape& shape) {
        cpu().a[0] = vp(n);
        call(Base::Graphics, lvo::InitVPort);
        const u32 bitmap = kBitMap + n * kPart;
        cpu().a[0] = bitmap;
        cpu().d[0] = shape.depth;
        cpu().d[1] = shape.bitmap_width;
        cpu().d[2] = shape.bitmap_height;
        call(Base::Graphics, lvo::InitBitMap);
        const u32 row = get16(bitmap + ndk::bm_BytesPerRow);
        for (u32 plane = 0; plane < shape.depth; ++plane) {
            cpu().d[0] = shape.bitmap_width;
            cpu().d[1] = shape.bitmap_height;
            const u32 data = result(Base::Graphics, lvo::AllocRaster);
            CHECK(data != 0);
            put32(bitmap + ndk::bm_Planes + plane * 4, data);
            for (u32 y = 0; y < shape.bitmap_height; ++y) {
                for (u32 x = 0; x < shape.bitmap_width; ++x) {
                    if ((pen(n, static_cast<i32>(x), static_cast<i32>(y), shape.depth) >> plane &
                         1) != 0) {
                        const u32 at = data + y * row + x / 8;
                        put8(at, get8(at) | 0x80 >> (x % 8));
                    }
                }
            }
        }
        const u32 ras = kRasInfo + n * kPart;
        put32(ras, 0);
        put32(ras + ndk::ri_BitMap, bitmap);
        put16(ras + ndk::ri_RxOffset, static_cast<u32>(shape.rx));
        put16(ras + ndk::ri_RyOffset, static_cast<u32>(shape.ry));
        put32(vp(n) + ndk::vp_RasInfo, ras);
        put16(vp(n) + ndk::vp_DWidth, shape.width);
        put16(vp(n) + ndk::vp_DHeight, shape.height);
        put16(vp(n) + ndk::vp_DxOffset, static_cast<u32>(shape.dx));
        put16(vp(n) + ndk::vp_DyOffset, static_cast<u32>(shape.dy));
        put16(vp(n) + ndk::vp_Modes, shape.modes);
        if (n == 0) {
            put32(kView + ndk::v_ViewPort, vp(0));
        } else {
            put32(vp(n - 1) + ndk::vp_Next, vp(n));
        }
        if (!shape.colour_map) {
            return;
        }
        const u32 colours = std::max(32u, 1u << shape.depth);
        cpu().d[0] = colours;
        put32(vp(n) + ndk::vp_ColorMap, result(Base::Graphics, lvo::GetColorMap));
        for (u32 i = 0; i < colours; ++i) {
            put16(kColours + i * 2, colour(n, i));
        }
        cpu().a[0] = vp(n);
        cpu().a[1] = kColours;
        cpu().d[0] = colours;
        call(Base::Graphics, lvo::LoadRGB4);
    }

    u32 make(u32 n) {
        cpu().a[0] = kView;
        cpu().a[1] = vp(n);
        return result(Base::Graphics, lvo::MakeVPort);
    }

    u32 merge() {
        cpu().a[1] = kView;
        return result(Base::Graphics, lvo::MrgCop);
    }

    void load(u32 view) {
        cpu().a[1] = view;
        call(Base::Graphics, lvo::LoadView);
    }

    void show(u32 viewports) {
        for (u32 n = 0; n < viewports; ++n) {
            CHECK_EQ(make(n), 0u);
        }
        CHECK_EQ(merge(), 0u);
        load(kView);
        run();
    }

    // Runs a frame of the system's list with COP2LC as LoadView left it.
    void run() {
        CHECK(list != 0);
        const u32 system = graphics.system_copper_list();
        chips.write_word(CustomChips::COP1LCH, static_cast<u16>(system >> 16));
        chips.write_word(CustomChips::COP1LCL, static_cast<u16>(system));
        chips.write_word(CustomChips::COP2LCH, static_cast<u16>(list >> 16));
        chips.write_word(CustomChips::COP2LCL, static_cast<u16>(list));
        run_copper_frame(CopperMemory{host(0), kTestChipEnd}, chips,
                         timing_of(VideoStandard::Pal), *frame);
    }

    // The colour shown at a high resolution column and a line, both from the
    // usual corner of a display.
    u32 at(u32 column, u32 line) const {
        const DisplayWindow window = display_window(VideoStandard::Pal);
        u32 row[kMaxWindowColumns];
        window_row(frame->line[window.first_line + line],
                   frame->bitplanes[window.first_line + line], window, row);
        return row[column];
    }

    // The same with the sprites over it.
    u32 at_with_sprites(u32 column, u32 line) const {
        const DisplayWindow window = display_window(VideoStandard::Pal);
        u32 row[kMaxWindowColumns];
        const u32 beam = window.first_line + line;
        window_row(frame->line[beam], frame->bitplanes[beam], window, row, frame->sprites[beam]);
        return row[column];
    }

    // GetSprite's result for the SimpleSprite.
    i32 get_sprite(u32 simple, i32 pick) {
        cpu().a[0] = simple;
        cpu().d[0] = static_cast<u32>(pick);
        return static_cast<i32>(result(Base::Graphics, lvo::GetSprite));
    }

    void free_sprite(u32 sprite) {
        cpu().d[0] = sprite;
        call(Base::Graphics, lvo::FreeSprite);
    }

    void change_sprite(u32 vp, u32 simple, u32 image) {
        cpu().a[0] = vp;
        cpu().a[1] = simple;
        cpu().a[2] = image;
        call(Base::Graphics, lvo::ChangeSprite);
    }

    void move_sprite(u32 vp, u32 simple, i32 x, i32 y) {
        cpu().a[0] = vp;
        cpu().a[1] = simple;
        cpu().d[0] = static_cast<u32>(x);
        cpu().d[1] = static_cast<u32>(y);
        call(Base::Graphics, lvo::MoveSprite);
    }

    // The pixels of ViewPort n's lines from first up to stop that do not
    // show its bitmap's, and the border's around them.
    u32 wrong(u32 n, const Shape& shape, u32 first, u32 stop) const {
        const DisplayWindow window = display_window(VideoStandard::Pal);
        const bool hires = (shape.modes & kHires) != 0;
        const u32 step = (shape.modes & kLace) != 0 ? 2 : 1;
        u32 row[kMaxWindowColumns];
        u32 bad = 0;
        for (u32 y = first; y < stop; ++y) {
            const u32 line = window.first_line + static_cast<u32>(shape.dy) / step + y;
            window_row(frame->line[line], frame->bitplanes[line], window, row);
            for (u32 column = 0; column < window.columns(); ++column) {
                const i32 x = static_cast<i32>(hires ? column : column / 2) - shape.dx;
                u32 want = rgb4(colour(n, 0));
                if (x >= 0 && x < static_cast<i32>(shape.width)) {
                    want = rgb4(colour(n, pen(n, x + shape.rx,
                                              static_cast<i32>(y * step) + shape.ry,
                                              shape.depth)));
                }
                bad += row[column] != want ? 1 : 0;
            }
        }
        return bad;
    }
};

constexpr Chipset kSets[] = {Chipset::Ocs, Chipset::Ecs, Chipset::Aga};

void init_calls_give_the_usual_values() {
    ViewRig r;
    for (u32 i = 0; i < 64; i += 2) {
        r.put16(kView + i, 0x5555);
        r.put16(kVp + i, 0x5555);
    }
    r.cpu().a[1] = kView;
    r.call(Base::Graphics, lvo::InitView);
    r.cpu().a[0] = kVp;
    r.call(Base::Graphics, lvo::InitVPort);
    for (u32 i = 0; i < ndk::View_SIZEOF; i += 2) {
        CHECK_EQ(r.get16(kView + i), i == 12 ? 0x2Cu : i == 14 ? 0x81u : 0u);
    }
    CHECK_EQ(r.get16(kView + ndk::View_SIZEOF), 0x5555u);
    for (u32 i = 0; i < ndk::ViewPort_SIZEOF; i += 2) {
        CHECK_EQ(r.get16(kVp + i), i == ndk::vp_SpritePriorities ? 0x2400u : 0u);
    }
    CHECK_EQ(r.get16(kVp + ndk::ViewPort_SIZEOF), 0x5555u);
}

void a_view_shows_its_bitmap_on_every_chip_set() {
    for (Chipset set : kSets) {
        ViewRig r(set);
        const Shape lores{};
        r.add(0, lores);
        r.show(1);
        CHECK_EQ(r.wrong(0, lores, 0, 200), 0u);
        // The lines below are the border.
        CHECK_EQ(r.at(100, 200), rgb4(ViewRig::colour(0, 0)));
        CHECK_EQ(r.at(100, 255), rgb4(ViewRig::colour(0, 0)));

        ViewRig h(set);
        const Shape hires{.width = 640, .height = 256, .modes = kHires, .depth = 4,
                          .bitmap_width = 640, .bitmap_height = 256};
        h.add(0, hires);
        h.show(1);
        CHECK_EQ(h.wrong(0, hires, 0, 256), 0u);
    }
}

void a_view_scrolls_over_a_larger_bitmap() {
    for (Chipset set : kSets) {
        for (i32 rx : {0, 1, 7, 8, 15, 16, 17, 31, 80}) {
            ViewRig r(set);
            const Shape lores{.height = 20, .depth = 3, .rx = rx, .ry = rx / 2,
                              .bitmap_width = 400, .bitmap_height = 60};
            r.add(0, lores);
            r.show(1);
            CHECK_EQ(r.wrong(0, lores, 0, 20), 0u);

            // A high resolution line scrolls by low resolution pixels.
            ViewRig h(set);
            const Shape hires{.width = 640, .height = 20, .modes = kHires, .depth = 2,
                              .rx = rx * 2, .ry = 5, .bitmap_width = 800, .bitmap_height = 25};
            h.add(0, hires);
            h.show(1);
            CHECK_EQ(h.wrong(0, hires, 0, 20), 0u);
        }
    }
}

void a_viewport_stands_where_its_offsets_say() {
    for (Chipset set : kSets) {
        for (i32 dx : {0, 3, 8, 16, 37}) {
            ViewRig r(set);
            const Shape shape{.dx = dx, .dy = 20, .width = 200, .height = 30, .depth = 2,
                              .bitmap_width = 208, .bitmap_height = 30};
            r.add(0, shape);
            r.show(1);
            CHECK_EQ(r.wrong(0, shape, 0, 30), 0u);
            CHECK_EQ(r.at(dx * 2 + 4, 19), rgb4(ViewRig::colour(0, 0)));
            CHECK_EQ(r.at(dx * 2 + 4, 50), rgb4(ViewRig::colour(0, 0)));
        }
    }
    // The original chips' window ends no further left than position 256.
    for (Chipset set : {Chipset::Ecs, Chipset::Aga}) {
        ViewRig r(set);
        const Shape narrow{.dx = 16, .width = 64, .height = 30, .depth = 2, .bitmap_width = 64,
                           .bitmap_height = 30};
        r.add(0, narrow);
        r.show(1);
        CHECK_EQ(r.wrong(0, narrow, 0, 30), 0u);
        ViewRig right(set);
        const Shape far{.dx = 200, .width = 64, .height = 30, .depth = 2, .bitmap_width = 64,
                        .bitmap_height = 30};
        right.add(0, far);
        right.show(1);
        CHECK_EQ(right.wrong(0, far, 0, 30), 0u);
    }
}

// A ViewPort that starts above or left of the display shows the part of its
// bitmap that is on it.
void a_viewport_off_the_edge_is_cut() {
    ViewRig r;
    const Shape shape{.dx = -200, .dy = -60, .width = 420, .height = 200, .depth = 2,
                      .bitmap_width = 432, .bitmap_height = 200};
    r.add(0, shape);
    r.show(1);
    u32 bad = 0;
    for (u32 y = 0; y < 140; ++y) {
        for (u32 x = 0; x < 320; x += 5) {
            const u32 want = x < 220 ? ViewRig::pen(0, static_cast<i32>(x) + 200,
                                                    static_cast<i32>(y) + 60, 2)
                                     : 0;
            bad += r.at(x * 2, y) != rgb4(ViewRig::colour(0, want)) ? 1 : 0;
        }
    }
    CHECK_EQ(bad, 0u);
}

void viewports_stand_one_below_the_other() {
    for (Chipset set : kSets) {
        ViewRig r(set);
        const Shape top{.height = 100, .bitmap_height = 100};
        const Shape middle{.dy = 103, .width = 640, .height = 100, .modes = kHires, .depth = 2,
                           .bitmap_width = 640, .bitmap_height = 100};
        // Crosses line 255 of the frame.
        const Shape bottom{.dy = 206, .height = 40, .depth = 1, .bitmap_height = 40};
        r.add(0, top);
        r.add(1, middle);
        r.add(2, bottom);
        r.show(3);
        CHECK_EQ(r.wrong(0, top, 0, 100), 0u);
        CHECK_EQ(r.wrong(1, middle, 0, 100), 0u);
        CHECK_EQ(r.wrong(2, bottom, 0, 40), 0u);
        CHECK_EQ(r.at(8, 246), rgb4(ViewRig::colour(2, 0)));
        CHECK_EQ(r.at(8, 255), rgb4(ViewRig::colour(2, 0)));

        // The next one starts below line 255, and is first in the list.
        ViewRig l(set);
        const Shape low{.dy = 220, .height = 20, .bitmap_height = 20};
        const Shape high{.dy = 100, .height = 117, .bitmap_height = 117};
        l.add(0, low);
        l.add(1, high);
        l.show(2);
        CHECK_EQ(l.wrong(0, low, 0, 20), 0u);
        CHECK_EQ(l.wrong(1, high, 0, 117), 0u);
    }
}

// With no lines between two ViewPorts the lower one is whole and the upper
// one loses the lines in which the lower one's registers load.
void a_viewport_close_below_cuts_the_one_above() {
    ViewRig r;
    const Shape top{.height = 100, .bitmap_height = 100};
    const Shape bottom{.dy = 100, .height = 100, .bitmap_height = 100};
    r.add(0, top);
    r.add(1, bottom);
    r.show(2);
    CHECK_EQ(r.wrong(0, top, 0, 97), 0u);
    CHECK_EQ(r.wrong(1, bottom, 0, 100), 0u);
}

void a_palette_of_256_colours_shows() {
    ViewRig r;
    const Shape top{.height = 60, .depth = 8, .bitmap_height = 60};
    const Shape bottom{.dy = 80, .width = 640, .height = 60, .modes = kHires, .depth = 8,
                       .bitmap_width = 640, .bitmap_height = 60};
    r.add(0, top);
    r.add(1, bottom);
    r.show(2);
    CHECK_EQ(r.wrong(0, top, 0, 60), 0u);
    CHECK_EQ(r.wrong(1, bottom, 0, 60), 0u);
}

// The other chips fetch no such planes: MakeVPort says so, MrgCop has
// nothing to do and the screens stay.
void modes_the_chips_lack_are_refused() {
    ViewRig r(Chipset::Ecs);
    r.add(0, Shape{.height = 10, .depth = 8, .bitmap_height = 10});
    CHECK_EQ(r.make(0), 4u);
    CHECK_EQ(r.merge(), 2u);
    r.load(kView);
    CHECK_EQ(r.list, 0u);
    // Planes outside chip memory cannot be fetched.
    ViewRig f;
    f.add(0, Shape{.height = 10, .depth = 1, .bitmap_height = 10});
    f.put32(kBitMap + ndk::bm_Planes, m68k::kChipBytes);
    CHECK_EQ(f.make(0), 4u);
}

void a_laced_viewport_shows_its_even_rows() {
    ViewRig r;
    const Shape shape{.dy = 20, .height = 400, .modes = kLace, .depth = 2, .bitmap_height = 400};
    r.add(0, shape);
    r.show(1);
    CHECK_EQ(r.wrong(0, shape, 0, 200), 0u);
}

void a_hidden_viewport_is_left_out() {
    ViewRig r;
    const Shape top{.height = 50, .bitmap_height = 50};
    r.add(0, top);
    r.add(1, Shape{.dy = 60, .height = 50, .modes = 0x2000, .bitmap_height = 50});
    r.show(2);
    CHECK_EQ(r.wrong(0, top, 0, 50), 0u);
    CHECK_EQ(r.at(100, 80), rgb4(ViewRig::colour(0, 0)));
}

// The colours of a View on the display change with no MakeVPort, and stay
// changed when MrgCop puts the same instructions together again.
void colours_change_in_the_view_shown() {
    for (Chipset set : kSets) {
        for (bool map : {true, false}) {
            ViewRig r(set);
            const Shape shape{.height = 20, .bitmap_height = 20, .colour_map = map};
            r.add(0, shape);
            r.show(1);
            const u32 pen = ViewRig::pen(0, 10, 0, 5);
            r.cpu().a[0] = kVp;
            r.cpu().d[0] = pen;
            r.cpu().d[1] = 0xF;
            r.cpu().d[2] = 0x3;
            r.cpu().d[3] = 0x9;
            r.call(Base::Graphics, lvo::SetRGB4);
            r.run();
            CHECK_EQ(r.at(20, 0), 0xFF3399u);
            CHECK_EQ(r.merge(), 0u);
            r.run();
            CHECK_EQ(r.at(20, 0), 0xFF3399u);

            r.cpu().a[0] = kVp;
            r.cpu().d[0] = pen;
            r.cpu().d[1] = 0x12345678;
            r.cpu().d[2] = 0x9ABCDEF0;
            r.cpu().d[3] = 0xFEDCBA98;
            r.call(Base::Graphics, lvo::SetRGB32);
            r.run();
            CHECK_EQ(r.at(20, 0), set == Chipset::Aga ? 0x129AFEu : 0x1199FFu);

            for (u32 i = 0; i < 32; ++i) {
                r.put16(kColours + i * 2, ViewRig::colour(3, i));
            }
            r.cpu().a[0] = kVp;
            r.cpu().a[1] = kColours;
            r.cpu().d[0] = 32;
            r.call(Base::Graphics, lvo::LoadRGB4);
            r.run();
            CHECK_EQ(r.at(20, 0), rgb4(ViewRig::colour(3, pen)));
            CHECK_EQ(r.at(20, 100), rgb4(ViewRig::colour(3, 0)));

            r.put32(kColours, 1u << 16 | pen);
            r.put32(kColours + 4, 0xFFFFFFFF);
            r.put32(kColours + 8, 0);
            r.put32(kColours + 12, 0xFFFFFFFF);
            r.put32(kColours + 16, 0);
            r.cpu().a[0] = kVp;
            r.cpu().a[1] = kColours;
            r.call(Base::Graphics, lvo::LoadRGB32);
            r.run();
            CHECK_EQ(r.at(20, 0), map ? 0xFF00FFu : rgb4(ViewRig::colour(3, pen)));
        }
    }
    // An entry of a later bank of a large palette.
    ViewRig r;
    const Shape shape{.height = 20, .depth = 8, .bitmap_height = 20};
    r.add(0, shape);
    r.show(1);
    u32 x = 0;
    while (ViewRig::pen(0, static_cast<i32>(x), 0, 8) < 200) {
        ++x;
    }
    r.cpu().a[0] = kVp;
    r.cpu().d[0] = ViewRig::pen(0, static_cast<i32>(x), 0, 8);
    r.cpu().d[1] = 0x12345678;
    r.cpu().d[2] = 0x9ABCDEF0;
    r.cpu().d[3] = 0xFEDCBA98;
    r.call(Base::Graphics, lvo::SetRGB32);
    r.run();
    CHECK_EQ(r.at(x * 2, 0), 0x129AFEu);
}

// A program that makes its View anew for every frame uses no more memory,
// and what it frees at its end is all it took.
void lists_are_used_again_and_freed() {
    ViewRig r;
    const Shape shape{.height = 100, .bitmap_width = 400, .bitmap_height = 100};
    r.add(0, shape);
    const u32 before = r.exec.avail_mem(0);
    r.show(1);
    const u32 made = r.exec.avail_mem(0);
    CHECK(made < before);
    const u32 dsp = r.get32(kVp + ndk::vp_DspIns);
    const u32 lof = r.get32(kView + ndk::v_LOFCprList);
    CHECK(dsp != 0);
    CHECK(lof != 0);
    CHECK_EQ(r.get32(lof + ndk::crl_start), r.list);
    for (u32 rx = 0; rx < 40; ++rx) {
        r.put16(kRasInfo + ndk::ri_RxOffset, rx);
        r.show(1);
        Shape scrolled = shape;
        scrolled.rx = static_cast<i32>(rx);
        CHECK_EQ(r.wrong(0, scrolled, 0, 3), 0u);
    }
    CHECK_EQ(r.exec.avail_mem(0), made);
    CHECK_EQ(r.get32(kVp + ndk::vp_DspIns), dsp);
    CHECK_EQ(r.get32(kView + ndk::v_LOFCprList), lof);

    // Another ViewPort makes the list longer: the one shown changes at once
    // and the short one goes.
    r.add(1, Shape{.dy = 110, .height = 20, .depth = 1, .bitmap_height = 20});
    CHECK_EQ(r.make(1), 0u);
    CHECK_EQ(r.merge(), 0u);
    CHECK_EQ(r.list, r.get32(r.get32(kView + ndk::v_LOFCprList) + ndk::crl_start));
    r.run();
    CHECK_EQ(r.wrong(1, Shape{.dy = 110, .height = 20, .depth = 1, .bitmap_height = 20}, 0, 20),
             0u);

    r.load(0);
    CHECK_EQ(r.list, 0u);
    for (u32 n = 0; n < 2; ++n) {
        r.cpu().a[0] = r.vp(n);
        r.call(Base::Graphics, lvo::FreeVPortCopLists);
        CHECK_EQ(r.get32(r.vp(n) + ndk::vp_DspIns), 0u);
        // Once more changes nothing.
        r.cpu().a[0] = r.vp(n);
        r.call(Base::Graphics, lvo::FreeVPortCopLists);
    }
    const u32 cpr = r.get32(kView + ndk::v_LOFCprList);
    for (u32 i = 0; i < 2; ++i) {
        r.cpu().a[0] = i == 0 ? cpr : 0;
        r.call(Base::Graphics, lvo::FreeCprList);
    }
}

void freed_lists_give_their_memory_back() {
    ViewRig r;
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    const u32 before = r.exec.avail_mem(0);
    r.show(1);
    // The list shown goes: the screens come back first.
    r.cpu().a[0] = r.get32(kView + ndk::v_LOFCprList);
    r.call(Base::Graphics, lvo::FreeCprList);
    CHECK_EQ(r.list, 0u);
    r.cpu().a[0] = kVp;
    r.call(Base::Graphics, lvo::FreeVPortCopLists);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

// Two copper lists for one View, swapped through its LOFCprList: each shows
// the bitmap its ViewPort had.
void a_program_swaps_two_lists() {
    ViewRig r;
    const Shape first{.height = 50, .depth = 2, .bitmap_height = 100};
    Shape second = first;
    second.ry = 50;
    r.add(0, first);
    CHECK_EQ(r.make(0), 0u);
    CHECK_EQ(r.merge(), 0u);
    const u32 one = r.get32(kView + ndk::v_LOFCprList);
    r.put32(kView + ndk::v_LOFCprList, 0);
    r.put16(kRasInfo + ndk::ri_RyOffset, 50);
    CHECK_EQ(r.make(0), 0u);
    CHECK_EQ(r.merge(), 0u);
    const u32 other = r.get32(kView + ndk::v_LOFCprList);
    CHECK(one != other);
    for (u32 round = 0; round < 2; ++round) {
        r.put32(kView + ndk::v_LOFCprList, one);
        r.load(kView);
        r.run();
        CHECK_EQ(r.wrong(0, first, 0, 50), 0u);
        r.put32(kView + ndk::v_LOFCprList, other);
        r.load(kView);
        r.run();
        CHECK_EQ(r.wrong(0, second, 0, 50), 0u);
    }
}

// ActiView names the screens' View, which ViewAddress gives, and a program
// that kept either brings the screens back with it, as RethinkDisplay does.
void the_old_view_brings_the_screens_back() {
    ViewRig r;
    const u32 base = r.base(Base::Graphics);
    const u32 screens = r.result(Base::Intuition, intuition_lvo::ViewAddress);
    CHECK_EQ(screens, r.base(Base::Intuition) + 34);
    CHECK_EQ(r.get32(base + 34), screens);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    r.show(1);
    CHECK(r.graphics.program_view_shown());
    CHECK_EQ(r.get32(base + 34), kView);
    CHECK_EQ(r.get32(base + 50), r.list);
    r.load(screens);
    CHECK_EQ(r.list, 0u);
    CHECK(!r.graphics.program_view_shown());
    CHECK_EQ(r.get32(base + 34), screens);
    CHECK_EQ(r.get32(base + 50), r.graphics.system_view_list());
    r.load(kView);
    CHECK(r.list != 0);
    r.call(Base::Intuition, intuition_lvo::RethinkDisplay);
    CHECK_EQ(r.list, 0u);
    CHECK_EQ(r.get32(base + 34), screens);
    // With the screens shown it leaves COP2LC as it is.
    const u32 loads = r.loads;
    r.call(Base::Intuition, intuition_lvo::RethinkDisplay);
    CHECK_EQ(r.loads, loads);
}

// Viewports whose list goes round end.
void a_list_that_goes_round_ends() {
    ViewRig r;
    const Shape shape{.height = 10, .bitmap_height = 10};
    r.add(0, shape);
    r.put32(kVp + ndk::vp_Next, kVp);
    CHECK_EQ(r.make(0), 0u);
    CHECK_EQ(r.merge(), 0u);
    r.load(kView);
    r.run();
    CHECK_EQ(r.wrong(0, shape, 0, 10), 0u);
}

// A View whose ViewPorts all hide or have left the display is blank: the
// picture it had before goes.
void a_view_of_hidden_viewports_is_blank() {
    ViewRig r;
    const Shape shape{.height = 50, .bitmap_height = 50};
    r.add(0, shape);
    r.show(1);
    CHECK_EQ(r.wrong(0, shape, 0, 50), 0u);
    const u32 shown = r.list;
    const auto lit = [&r] {
        u32 count = 0;
        for (u32 y = 0; y < 50; ++y) {
            for (u32 x = 0; x < 640; x += 2) {
                count += r.at(x, y) != rgb4(ViewRig::colour(0, 0)) ? 1 : 0;
            }
        }
        return count;
    };
    r.put16(kVp + ndk::vp_Modes, 0x2000);
    r.show(1);
    CHECK_EQ(r.list, shown);
    CHECK_EQ(lit(), 0u);
    r.put16(kVp + ndk::vp_Modes, 0);
    r.show(1);
    CHECK(lit() != 0);
    r.put16(kVp + ndk::vp_DyOffset, 400);
    r.show(1);
    CHECK_EQ(lit(), 0u);
}

// Six planes with EXTRA_HALFBRITE show the colours from 32 on as the first
// 32 at half brightness, though the ColorMap has 64.
void extra_half_brite_does_not_use_a_large_colormap() {
    for (const u32 modes : {0x0080u, 0u}) {
        ViewRig r;
        const Shape shape{.height = 20, .modes = modes, .depth = 6, .bitmap_height = 20};
        r.add(0, shape);
        r.show(1);
        u32 bad = 0;
        for (i32 y = 0; y < 20; ++y) {
            for (i32 x = 0; x < 320; ++x) {
                const u32 pen = ViewRig::pen(0, x, y, 6);
                const u32 half = rgb4(ViewRig::colour(0, pen & 31)) >> 1 & 0x7F7F7F;
                const u32 want =
                    modes != 0 && pen >= 32 ? half : rgb4(ViewRig::colour(0, pen));
                bad += r.at(static_cast<u32>(x) * 2, static_cast<u32>(y)) != want ? 1 : 0;
            }
        }
        CHECK_EQ(bad, 0u);
    }
}

// MrgCop goes by what MakeVPort made, not by what a program writes into the
// CopList, and takes a list for its own ViewPort only.
void a_changed_coplist_is_read_within_its_bounds() {
    ViewRig r;
    const Shape shape{.height = 10, .bitmap_height = 10};
    r.add(0, shape);
    CHECK_EQ(r.make(0), 0u);
    const u32 list = r.get32(kVp + ndk::vp_DspIns);
    r.put16(list + ndk::cl_Count, 0xFFFF);
    r.put32(list + ndk::cl_CopIns, kFreeStart);
    for (u32 n = 1; n < 4; ++n) {
        r.put32(r.vp(n - 1) + ndk::vp_Next, r.vp(n));
        r.put32(r.vp(n) + ndk::vp_DspIns, list);
    }
    CHECK_EQ(r.merge(), 0u);
    const u32 merged = r.get32(kView + ndk::v_LOFCprList);
    CHECK(r.get16(merged + ndk::crl_MaxCount) < 200u);
    r.load(kView);
    r.run();
    CHECK_EQ(r.wrong(0, shape, 0, 10), 0u);
}

// Has the program's own code, which calls the graphics.library function at
// call with argument in A0 the first time, run in front of exec's at lvo.
void patch_exec(ViewRig& r, u32 lvo, u32 call, u32 argument) {
    constexpr u32 kPatch = 0x1A00;
    constexpr u32 kCells = 0x1A80;
    r.cpu().a[1] = r.base(Base::Exec);
    r.cpu().a[0] = 0u - lvo;
    r.cpu().d[0] = kPatch;
    const u32 old = r.result(Base::Exec, exec_lvo::SetFunction);
    r.put16(kCells, 0);
    r.put32(kCells + 4, r.base(Base::Graphics));
    r.put32(kCells + 8, argument);
    const u32 code[] = {
        0x4A78, kCells,                // TST.W cells
        0x6618,                        // BNE.S to the JMP
        0x5278, kCells,                // ADDQ.W #1,cells
        0x48E7, 0xC0C2,                // MOVEM.L D0-D1/A0-A1/A6,-(SP)
        0x2C78, kCells + 4,            // MOVEA.L cells+4,A6
        0x2078, kCells + 8,            // MOVEA.L cells+8,A0
        0x4EAE, 0x10000 - call,        // JSR -call(A6)
        0x4CDF, 0x4303,                // MOVEM.L (SP)+,D0-D1/A0-A1/A6
        0x4EF9, old >> 16, old & 0xFFFF,
    };
    u32 at = kPatch;
    for (const u32 word : code) {
        r.put16(at, word);
        at += 2;
    }
    r.jit.flush();
}

// A patched FreeMem that frees the same list again, and a patched AllocMem
// that frees a ViewPort's list while MrgCop works on it, do no harm.
void patched_memory_calls_may_free_lists() {
    constexpr u32 kRan = 0x1A80;
    const Shape shape{.height = 10, .bitmap_height = 10};
    for (const bool copper : {true, false}) {
        ViewRig r;
        r.add(0, shape);
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(r.make(0), 0u);
        CHECK_EQ(r.merge(), 0u);
        const u32 merged = r.get32(kView + ndk::v_LOFCprList);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::FreeMem,
                   copper ? lvo::FreeCprList : lvo::FreeVPortCopLists, copper ? merged : kVp);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        r.cpu().a[0] = merged;
        CHECK_EQ(r.call(Base::Graphics, lvo::FreeCprList), ExitReason::Halt);
        CHECK_EQ(r.get16(kRan), 1u);
        r.cpu().a[0] = kVp;
        CHECK_EQ(r.call(Base::Graphics, lvo::FreeVPortCopLists), ExitReason::Halt);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK(!logged_containing("FreeMem of"));
    }
    ViewRig r;
    r.add(0, shape);
    CHECK_EQ(r.make(0), 0u);
    patch_exec(r, exec_lvo::AllocMem, lvo::FreeVPortCopLists, kVp);
    CHECK_EQ(r.merge(), 0u);
    CHECK_EQ(r.get16(kRan), 1u);
    CHECK_EQ(r.get32(kVp + ndk::vp_DspIns), 0u);
    r.load(kView);
    r.run();
    CHECK_EQ(r.wrong(0, shape, 0, 10), 0u);
}

// The memory of a list MrgCop replaced while it was shown stays the
// copper's until it has left the list.
void a_replaced_list_stays_until_the_copper_left_it() {
    ViewRig r;
    u64 now = 1000000;
    TaskHost host{};
    host.now_us = [](void* ctx) { return *static_cast<u64*>(ctx); };
    host.ctx = &now;
    r.exec.set_task_host(host);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    r.add(1, Shape{.dy = 30, .height = 10, .bitmap_height = 10});
    r.put32(kVp + ndk::vp_Next, 0);
    r.show(1);
    const u32 old = r.list;
    const u32 bytes = r.get16(r.get32(kView + ndk::v_LOFCprList) + ndk::crl_MaxCount) * 4;
    r.put32(kVp + ndk::vp_Next, r.vp(1));
    CHECK_EQ(r.make(1), 0u);
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(r.merge(), 0u);
    CHECK(r.list != old);
    const u32 longer = r.get16(r.get32(kView + ndk::v_LOFCprList) + ndk::crl_MaxCount) * 4;
    const auto rounded = [](u32 size) { return (size + 7) & ~7u; };
    const u32 taken = rounded(longer) + rounded(ndk::cprlist_SIZEOF);
    CHECK_EQ(r.exec.avail_mem(0), before - taken);
    r.load(kView);
    CHECK_EQ(r.exec.avail_mem(0), before - taken);
    now += 100000;
    r.load(kView);
    CHECK_EQ(r.exec.avail_mem(0), before - taken + rounded(bytes) +
                                      rounded(ndk::cprlist_SIZEOF));
}

// A program the system monitor ends gives the lists it had made back, and
// the screens are shown again.
void an_ended_program_gives_its_lists_back() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.exec.set_this_task(kTask);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    const u32 before = r.exec.avail_mem(0);
    // Its code is what the rig calls the libraries from.
    r.put32(kCall - 8, 0x808);
    r.put32(kCall - 4, 0);
    CHECK(r.exec.begin_program(kTask, (kCall - 4) >> 2, true) != 0);
    r.show(1);
    CHECK(r.exec.avail_mem(0) < before);
    r.put16(0x1000, 0x60FE);
    r.jit.flush();
    r.exec.request_rescue(Rescue::End, 0, kTask);
    r.cpu().pc = 0x1000;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.jit.run(100), ExitReason::Stopped);
    r.exec.end_program(kTask);
    CHECK_EQ(r.list, 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

// The screens of a program that showed a View of its own are published as
// such from then on, and only those: not one a program before it in the same
// task left, nor one of a program after it.
void a_program_with_a_view_has_its_screens_marked() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    constexpr u32 kCode = kData + 0xA00;
    constexpr u32 kNewScreen = kData + 0xB00;
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.put32(kCode, 0x40);
    r.put32(kCode + 4, 0);
    r.exec.set_this_task(kTask);
    const auto start = [&r] {
        CHECK(r.exec.begin_program(kTask, (kCode + 4) >> 2, true) != 0);
    };
    const auto open = [&r] {
        for (u32 i = 0; i < 32; i += 4) {
            r.put32(kNewScreen + i, 0);
        }
        r.put16(kNewScreen + 4, 320);
        r.put16(kNewScreen + 6, 200);
        r.put16(kNewScreen + 8, 2);
        r.put16(kNewScreen + 14, 0x000F);
        r.cpu().a[0] = kNewScreen;
        const u32 screen = r.result(Base::Intuition, intuition_lvo::OpenScreen);
        CHECK(screen != 0);
        return screen;
    };
    const auto call = [&r](u32 lvo, u32 screen) {
        r.cpu().a[0] = screen;
        r.call(Base::Intuition, lvo);
    };
    start();
    const u32 others = open();
    r.exec.end_program(kTask);
    start();
    const u32 mine = open();
    CHECK(!r.display.mode_as_view);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    // The View of the screens is not the program's own.
    r.load(r.result(Base::Intuition, intuition_lvo::ViewAddress));
    CHECK(!r.display.mode_as_view);
    const u32 serial = r.display.shown_serial;
    r.show(1);
    CHECK(r.display.mode_as_view);
    CHECK(r.display.shown_serial != serial);
    const u32 marked = r.display.shown_serial;
    r.load(kView);
    CHECK_EQ(r.display.shown_serial, marked);
    r.load(r.result(Base::Intuition, intuition_lvo::ViewAddress));
    CHECK(r.display.mode_as_view);

    call(intuition_lvo::ScreenToFront, others);
    CHECK(!r.display.mode_as_view);
    call(intuition_lvo::ScreenToFront, mine);
    CHECK(r.display.mode_as_view);
    const u32 later = open();
    CHECK(r.display.mode_as_view);
    call(intuition_lvo::CloseScreen, later);
    CHECK(r.display.mode_as_view);

    r.display.palette_dirty = false;
    r.exec.end_program(kTask);
    CHECK_EQ(r.display.front_screen, mine);
    CHECK(!r.display.mode_as_view);
    CHECK(r.display.palette_dirty);
    start();
    const u32 fresh = open();
    CHECK(!r.display.mode_as_view);
    call(intuition_lvo::CloseScreen, fresh);
    CHECK_EQ(r.display.front_screen, mine);
    CHECK(!r.display.mode_as_view);
}

// Neither the Workbench screen nor an alert is a program's own, though one
// that showed a View had it opened.
void the_systems_screens_are_never_marked() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    constexpr u32 kCode = kData + 0xA00;
    constexpr u32 kNewScreen = kData + 0xB00;
    constexpr u32 kText = kData + 0xC00;
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.put32(kCode, 0x40);
    r.put32(kCode + 4, 0);
    r.exec.set_this_task(kTask);
    CHECK(r.exec.begin_program(kTask, (kCode + 4) >> 2, true) != 0);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    r.show(1);
    for (u32 i = 0; i < 32; i += 4) {
        r.put32(kNewScreen + i, 0);
    }
    r.put16(kNewScreen + 4, 640);
    r.put16(kNewScreen + 6, 200);
    r.put16(kNewScreen + 8, 2);
    r.put16(kNewScreen + 12, 0x8000);
    r.put16(kNewScreen + 14, 0x000F);
    r.cpu().a[0] = kNewScreen;
    const u32 screen = r.result(Base::Intuition, intuition_lvo::OpenScreen);
    CHECK(screen != 0);
    CHECK(r.display.mode_as_view);
    r.intuition.set_default_screen(screen);
    CHECK(!r.display.mode_as_view);

    r.put16(kText, 16);
    r.put8(kText + 2, 14);
    r.put8(kText + 3, 'A');
    r.put8(kText + 4, 0);
    r.put8(kText + 5, 0);
    r.cpu().d[0] = 0x80000000;
    r.cpu().a[0] = kText;
    r.cpu().d[1] = 40;
    r.call(Base::Intuition, intuition_lvo::DisplayAlert);
    CHECK(r.display.front_screen != screen);
    CHECK(!r.display.mode_as_view);
}

constexpr u32 kSimple = kData + 0x500;
constexpr u32 kImage = kData + 0x540;

// Sprite 0 is the pointer's, so the first a program gets is 1.
void sprites_are_given_once() {
    ViewRig r;
    CHECK_EQ(r.get_sprite(kSimple, 0), -1);
    CHECK_EQ(r.get_sprite(kSimple, 3), 3);
    CHECK_EQ(r.get16(kSimple + 10), 3u);
    CHECK_EQ(r.get_sprite(kSimple, 3), -1);
    CHECK_EQ(r.get16(kSimple + 10), 3u);
    for (const i32 next : {1, 2, 4, 5, 6, 7, -1}) {
        CHECK_EQ(r.get_sprite(kSimple, -1), next);
        CHECK_EQ(r.get16(kSimple + 10), static_cast<u32>(next) & 0xFFFF);
    }
    CHECK_EQ(r.get_sprite(kSimple, 8), -1);
    r.free_sprite(5);
    r.free_sprite(9);
    CHECK_EQ(r.get_sprite(kSimple, -1), 5);
}

// A sprite a program places shows over its View until it is freed.
void a_simple_sprite_shows_over_a_view() {
    ViewRig r;
    r.chips.write_word(CustomChips::DMACON, 0x8020);
    r.add(0, Shape{});
    const i32 sprite = r.get_sprite(kSimple, 2);
    CHECK_EQ(sprite, 2);
    r.put16(kSimple + 4, 2);
    r.put16(kSimple + 6, 0);
    r.put16(kSimple + 8, 0);
    // Two rows: colour 1 at the left, then colour 3 at the right.
    r.put32(kImage, 0);
    r.put32(kImage + 4, 0x80000000);
    r.put32(kImage + 8, 0x00010001);
    r.put32(kImage + 12, 0);
    r.change_sprite(r.vp(0), kSimple, kImage);
    CHECK_EQ(r.get32(kSimple), kImage);
    r.move_sprite(r.vp(0), kSimple, 10, 5);
    CHECK_EQ(r.get16(kSimple + 6), 10u);
    CHECK_EQ(r.get16(kSimple + 8), 5u);
    r.show(1);
    const u32 first = rgb4(ViewRig::colour(0, 21));
    const u32 third = rgb4(ViewRig::colour(0, 23));
    CHECK_EQ(r.at_with_sprites(20, 5), first);
    CHECK_EQ(r.at_with_sprites(21, 5), first);
    CHECK_EQ(r.at_with_sprites(22, 5), r.at(22, 5));
    CHECK_EQ(r.at_with_sprites(50, 6), third);
    CHECK_EQ(r.at_with_sprites(20, 4), r.at(20, 4));
    CHECK_EQ(r.at_with_sprites(50, 7), r.at(50, 7));

    // The attach bit is the program's and stays; lines past 255 carry over.
    r.put16(kImage + 2, 0x0080);
    r.move_sprite(r.vp(0), kSimple, 11, 0xD3);
    CHECK_EQ(r.get16(kImage), 0xFF45u);
    CHECK_EQ(r.get16(kImage + 2), 0x0183u);
    r.put16(kImage + 2, 0);

    r.move_sprite(0, kSimple, 10, 5);
    CHECK_EQ(r.get16(kImage), 0x3145u);
    CHECK_EQ(r.get16(kImage + 2), 0x3300u);
    // A finer ViewPort counts in its own pixels and rows.
    r.put16(r.vp(0) + ndk::vp_Modes, kHires | kLace);
    r.move_sprite(r.vp(0), kSimple, 20, 10);
    CHECK_EQ(r.get16(kImage), 0x3145u);

    r.free_sprite(2);
    CHECK_EQ(r.graphics.system_sprite(2), r.graphics.system_blank_sprite());
    r.run();
    CHECK_EQ(r.at_with_sprites(20, 5), r.at(20, 5));
}

// A program that ends with a sprite on gives it back: its image is gone.
void an_ended_program_gives_its_sprites_back() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    constexpr u32 kOwnImage = kCall + 0x700;
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.exec.set_this_task(kTask);
    r.put32(kCall - 8, 0x808);
    r.put32(kCall - 4, 0);
    CHECK(r.exec.begin_program(kTask, (kCall - 4) >> 2, true) != 0);
    CHECK_EQ(r.get_sprite(kSimple, 4), 4);
    r.put16(kSimple + 4, 1);
    r.put32(kOwnImage, 0);
    r.change_sprite(0, kSimple, kOwnImage);
    CHECK_EQ(r.graphics.system_sprite(4), kOwnImage);
    r.put16(0x1000, 0x60FE);
    r.jit.flush();
    r.exec.request_rescue(Rescue::End, 0, kTask);
    r.cpu().pc = 0x1000;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.jit.run(100), ExitReason::Stopped);
    r.exec.end_program(kTask);
    CHECK_EQ(r.graphics.system_sprite(4), r.graphics.system_blank_sprite());
    CHECK_EQ(r.get_sprite(kSimple, 4), 4);
}

constexpr u32 kUserUcl = kData + 0x1000;
constexpr u32 kOtherUcl = kData + 0x1040;
constexpr u32 kScratch = kData + 0x1080;
constexpr u32 kListVp = kData + 0x1200;
constexpr u32 kUserTags = kData + 0x1400;

u32 rounded_bytes(u32 bytes) {
    return (bytes + 7) & ~7u;
}

u32 user_init(ViewRig& r, u32 ucl, u32 n) {
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = n;
    return r.result(Base::Graphics, lvo::UCopperListInit);
}

u32 user_move(ViewRig& r, u32 ucl, u32 reg, u32 value) {
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = reg;
    r.cpu().d[1] = value;
    return r.result(Base::Graphics, lvo::CMove);
}

u32 user_wait(ViewRig& r, u32 ucl, u32 v, u32 h) {
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = v;
    r.cpu().d[1] = h;
    return r.result(Base::Graphics, lvo::CWait);
}

void user_bump(ViewRig& r, u32 ucl) {
    r.cpu().a[0] = ucl;
    CHECK_EQ(r.call(Base::Graphics, lvo::CBump), ExitReason::Halt);
}

void user_free(ViewRig& r, u32 block) {
    r.cpu().a[0] = block;
    CHECK_EQ(r.call(Base::Graphics, lvo::FreeCopList), ExitReason::Halt);
}

// Calls VideoControl for one tag and returns the tag as it now stands.
u32 video_control_tag(ViewRig& r, u32 map, u32 tag, u32 data, u32& out_data) {
    r.put32(kUserTags, tag);
    r.put32(kUserTags + 4, data);
    r.put32(kUserTags + 8, 0);
    r.cpu().a[0] = map;
    r.cpu().a[1] = kUserTags;
    CHECK_EQ(r.call(Base::Graphics, lvo::VideoControl), ExitReason::Halt);
    out_data = r.get32(kUserTags + 4);
    return r.get32(kUserTags);
}

// The index of an instruction in the merged list, or ~0u.
u32 merged_find(const ViewRig& r, u32 instruction, u32 from = 0) {
    for (u32 i = from; i < 4096; ++i) {
        const u32 word = r.get32(r.list + i * 4);
        if (word == instruction) {
            return i;
        }
        if (word == 0xFFFFFFFE) {
            break;
        }
    }
    return ~0u;
}

// Patches exec's AllocMem to return no memory.
// Returns the memory the patch itself takes.
u32 patch_alloc_zero(ViewRig& r) {
    const u32 before = r.exec.avail_mem(0);
    constexpr u32 kStub = 0x1B00;
    r.cpu().a[1] = r.base(Base::Exec);
    r.cpu().a[0] = 0u - exec_lvo::AllocMem;
    r.cpu().d[0] = kStub;
    (void)r.result(Base::Exec, exec_lvo::SetFunction);
    r.put16(kStub, 0x7000);      // MOVEQ #0,D0
    r.put16(kStub + 2, 0x4E75);  // RTS
    r.jit.flush();
    return before - r.exec.avail_mem(0);
}

void a_user_copper_list_builds_instructions() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
    const u32 block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    CHECK(block != 0);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), block);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_Next), 0u);
    const u32 code = block + ndk::CopList_SIZEOF;
    CHECK_EQ(r.get32(block + ndk::cl_Next), 0u);
    CHECK_EQ(r.get32(block + ndk::cl_ViewPort), 0u);
    CHECK_EQ(r.get32(block + ndk::cl_CopIns), code);
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), code);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 0u);
    CHECK_EQ(r.get16(block + ndk::cl_MaxCount), 2u);
    CHECK_EQ(r.get16(block + ndk::cl_DyOffset), 0u);

    // Moves and waits store the low words of their arguments.
    CHECK_EQ(user_move(r, kUserUcl, 0x1234FF80u, 0xABCD1234u), 1u);
    CHECK_EQ(r.get16(code + ndk::ci_OpCode), ndk::COPPER_MOVE);
    CHECK_EQ(r.get16(code + ndk::ci_DestAddr), 0xFF80u);
    CHECK_EQ(r.get16(code + ndk::ci_DestData), 0x1234u);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 1u);
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), code + ndk::CopIns_SIZEOF);

    CHECK_EQ(user_wait(r, kUserUcl, 12, 34), 1u);
    const u32 second = code + ndk::CopIns_SIZEOF;
    CHECK_EQ(r.get16(second + ndk::ci_OpCode), ndk::COPPER_WAIT);
    CHECK_EQ(r.get16(second + ndk::ci_VWaitPos), 12u);
    CHECK_EQ(r.get16(second + ndk::ci_HWaitPos), 34u);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 2u);
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), second + ndk::CopIns_SIZEOF);

    // A full block takes no more instructions.
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0), 0u);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 2u);

    // CEND's wait is kept as written, though h is past 222.
    CHECK_EQ(user_init(r, kOtherUcl, 1), kOtherUcl);
    CHECK_EQ(user_wait(r, kOtherUcl, 10000, 255), 1u);
    const u32 other = r.get32(kOtherUcl + ndk::ucl_FirstCopList);
    const u32 other_code = other + ndk::CopList_SIZEOF;
    CHECK_EQ(r.get16(other_code + ndk::ci_VWaitPos), 10000u);
    CHECK_EQ(r.get16(other_code + ndk::ci_HWaitPos), 255u);

    user_free(r, block);
    user_free(r, other);
    CHECK_EQ(r.exec.avail_mem(0), before);
    // The pointers now dangle and no record names them.
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0), 0u);
    CHECK_EQ(user_wait(r, kUserUcl, 1, 1), 0u);
}

void a_user_copper_list_bumps_and_frees() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
    const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
    CHECK_EQ(user_move(r, kUserUcl, 0x182, 2), 1u);
    CHECK_EQ(user_move(r, kUserUcl, 0x184, 3), 0u);

    user_bump(r, kUserUcl);
    const u32 second = r.get32(kUserUcl + ndk::ucl_CopList);
    CHECK(second != 0 && second != first);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), first);
    CHECK_EQ(r.get32(first + ndk::cl_Next), second);
    CHECK_EQ(r.get32(second + ndk::cl_Next), 0u);
    CHECK_EQ(r.get32(second + ndk::cl_CopIns), second + ndk::CopList_SIZEOF);
    CHECK_EQ(r.get32(second + ndk::cl_CopPtr), second + ndk::CopList_SIZEOF);
    CHECK_EQ(r.get16(second + ndk::cl_Count), 0u);
    CHECK_EQ(r.get16(second + ndk::cl_MaxCount), 2u);
    CHECK_EQ(r.get16(first + ndk::cl_MaxCount), 2u);
    CHECK_EQ(r.get16(first + ndk::cl_Count), 2u);

    CHECK_EQ(user_move(r, kUserUcl, 0x186, 4), 1u);
    const u32 second_code = second + ndk::CopList_SIZEOF;
    CHECK_EQ(r.get16(second_code + ndk::ci_DestAddr), 0x186u);
    CHECK_EQ(r.get16(second_code + ndk::ci_DestData), 4u);
    // The first block keeps what it had.
    const u32 first_code = first + ndk::CopList_SIZEOF;
    CHECK_EQ(r.get16(first_code + ndk::ci_DestAddr), 0x180u);
    CHECK_EQ(r.get16(first_code + ndk::ci_DestData), 1u);
    CHECK_EQ(r.get16(first_code + ndk::CopIns_SIZEOF + ndk::ci_DestData), 2u);

    // A third block chains on after the second.
    CHECK_EQ(user_wait(r, kUserUcl, 3, 0), 1u);
    user_bump(r, kUserUcl);
    const u32 third = r.get32(kUserUcl + ndk::ucl_CopList);
    CHECK(third != 0 && third != second && third != first);
    CHECK_EQ(r.get32(second + ndk::cl_Next), third);
    CHECK_EQ(r.get32(third + ndk::cl_Next), 0u);
    CHECK_EQ(r.get16(third + ndk::cl_MaxCount), 2u);
    CHECK_EQ(r.get16(third + ndk::cl_Count), 0u);
    u32 walk = first;
    u32 blocks = 0;
    while (walk != 0 && blocks < 8) {
        ++blocks;
        walk = r.get32(walk + ndk::cl_Next);
    }
    CHECK_EQ(blocks, 3u);
    CHECK_EQ(walk, 0u);

    CHECK_EQ(r.exec.avail_mem(0),
             before - 3 * rounded_bytes(ndk::CopList_SIZEOF + 2 * ndk::CopIns_SIZEOF));
    user_free(r, first);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 9), 0u);
    // Freeing again or freeing nothing changes nothing.
    user_free(r, first);
    user_free(r, 0);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

void a_user_copper_list_refuses_bad_sizes_and_reinits() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(user_init(r, kUserUcl, 0), 0u);
    CHECK_EQ(user_init(r, kUserUcl, 0x8000), 0u);
    CHECK_EQ(user_init(r, kUserUcl, 0xFFFF), 0u);
    CHECK_EQ(user_init(r, 0, 2), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), 0u);

    CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
    const u32 old_block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
    CHECK_EQ(r.exec.avail_mem(0),
             before - rounded_bytes(ndk::CopList_SIZEOF + 2 * ndk::CopIns_SIZEOF));
    // A refused size leaves the list it had.
    CHECK_EQ(user_init(r, kUserUcl, 0), 0u);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), old_block);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 2), 1u);
    // Re-init frees the old chain.
    CHECK_EQ(user_init(r, kUserUcl, 3), kUserUcl);
    const u32 new_block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    CHECK(new_block != 0);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), new_block);
    CHECK_EQ(r.get16(new_block + ndk::cl_MaxCount), 3u);
    CHECK_EQ(r.get16(new_block + ndk::cl_Count), 0u);
    CHECK_EQ(r.get32(new_block + ndk::cl_CopPtr), new_block + ndk::CopList_SIZEOF);
    CHECK_EQ(r.exec.avail_mem(0),
             before - rounded_bytes(ndk::CopList_SIZEOF + 3 * ndk::CopIns_SIZEOF));
    // The old block is not recorded any more.
    user_free(r, old_block);
    CHECK_EQ(r.exec.avail_mem(0),
             before - rounded_bytes(ndk::CopList_SIZEOF + 3 * ndk::CopIns_SIZEOF));
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 3), 1u);
    user_free(r, new_block);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 4), 0u);
}

void a_user_copper_list_reads_only_recorded_blocks() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    for (u32 i = 0; i < 0x80; i += 2) {
        r.put16(kScratch + i, 0x5A5A);
    }
    CHECK_EQ(user_init(r, kUserUcl, 4), kUserUcl);
    const u32 block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    const u32 code = block + ndk::CopList_SIZEOF;

    // cl_CopPtr is never followed.
    r.put32(block + ndk::cl_CopPtr, kScratch);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0x11), 1u);
    CHECK_EQ(r.get16(code + ndk::ci_DestData), 0x11u);
    CHECK_EQ(r.get16(kScratch), 0x5A5Au);
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), code + ndk::CopIns_SIZEOF);

    // Neither is cl_CopIns: the instructions stay in the recorded block.
    r.put32(block + ndk::cl_CopIns, kScratch);
    CHECK_EQ(user_move(r, kUserUcl, 0x182, 0x22), 1u);
    CHECK_EQ(r.get16(code + ndk::CopIns_SIZEOF + ndk::ci_DestData), 0x22u);
    CHECK_EQ(r.get16(kScratch), 0x5A5Au);
    r.put32(block + ndk::cl_CopIns, code);

    // cl_Count indexes within the recorded capacity, whatever the guest
    // says cl_MaxCount is.
    r.put16(block + ndk::cl_MaxCount, 0xFFFF);
    r.put16(block + ndk::cl_Count, 4);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0x33), 0u);
    r.put16(block + ndk::cl_Count, 0xFFFF);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0x33), 0u);
    r.put16(block + ndk::cl_Count, 2);
    CHECK_EQ(user_move(r, kUserUcl, 0x184, 0x44), 1u);
    CHECK_EQ(r.get16(code + 2 * ndk::CopIns_SIZEOF + ndk::ci_DestData), 0x44u);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 3u);
    r.put16(block + ndk::cl_Count, 3);

    // A UCopList that is not recorded names nothing, though its guest
    // fields point at a recorded block.
    r.put32(kScratch, block);
    r.put32(kScratch + ndk::ucl_CopList, block);
    r.put32(kScratch + ndk::ucl_FirstCopList, block);
    CHECK_EQ(user_move(r, kScratch, 0x180, 0x55), 0u);
    CHECK_EQ(user_wait(r, kScratch, 1, 2), 0u);
    user_bump(r, kScratch);
    CHECK_EQ(r.exec.avail_mem(0),
             before - rounded_bytes(ndk::CopList_SIZEOF + 4 * ndk::CopIns_SIZEOF));

    // A recorded block belongs only to the UCopList that owns it.
    CHECK_EQ(user_init(r, kOtherUcl, 1), kOtherUcl);
    const u32 other = r.get32(kOtherUcl + ndk::ucl_FirstCopList);
    r.put32(kUserUcl + ndk::ucl_CopList, other);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0x66), 0u);
    CHECK_EQ(user_wait(r, kUserUcl, 3, 4), 0u);
    user_bump(r, kUserUcl);
    CHECK_EQ(r.get32(kOtherUcl + ndk::ucl_CopList), other);
    CHECK_EQ(r.get16(other + ndk::cl_Count), 0u);
    r.put32(kUserUcl + ndk::ucl_CopList, block);
    CHECK_EQ(user_move(r, kUserUcl, 0x186, 0x77), 1u);
    CHECK_EQ(r.get16(code + 3 * ndk::CopIns_SIZEOF + ndk::ci_DestData), 0x77u);

    // A bogus current pointer leaves CBump alone.
    r.put32(kUserUcl + ndk::ucl_CopList, kScratch);
    const u32 settled = r.exec.avail_mem(0);
    user_bump(r, kUserUcl);
    CHECK_EQ(r.exec.avail_mem(0), settled);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), kScratch);

    // FreeCopList walks only recorded blocks: a fake one frees nothing.
    r.put32(kScratch + ndk::cl_Next, block);
    r.put32(kScratch + ndk::cl_CopIns, kScratch + ndk::CopList_SIZEOF);
    user_free(r, kScratch);
    CHECK_EQ(r.exec.avail_mem(0), settled);
    // Put the real current back and free both lists.
    r.put32(kUserUcl + ndk::ucl_CopList, block);
    user_free(r, block);
    user_free(r, other);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 0x88), 0u);
    CHECK_EQ(user_move(r, kOtherUcl, 0x180, 0x88), 0u);
}

void a_looped_user_chain_frees_its_recorded_blocks() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(user_init(r, kUserUcl, 1), kUserUcl);
    const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    user_bump(r, kUserUcl);
    const u32 second = r.get32(kUserUcl + ndk::ucl_CopList);
    user_bump(r, kUserUcl);
    const u32 third = r.get32(kUserUcl + ndk::ucl_CopList);
    CHECK(first != 0 && second != 0 && third != 0);
    CHECK_EQ(r.exec.avail_mem(0),
             before - 3 * rounded_bytes(ndk::CopList_SIZEOF + ndk::CopIns_SIZEOF));
    // The guest's links loop and cross; the recorded ones do not.
    r.put32(first + ndk::cl_Next, first);
    r.put32(second + ndk::cl_Next, third);
    r.put32(third + ndk::cl_Next, first);
    user_free(r, first);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
}

void a_user_copper_list_out_of_memory() {
    // A guest allocation that fails makes no list.
    {
        ViewRig r;
        u32 before = r.exec.avail_mem(0);
        before -= patch_alloc_zero(r);
        CHECK_EQ(user_init(r, kUserUcl, 2), 0u);
        CHECK_EQ(r.exec.avail_mem(0), before);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
        CHECK_EQ(user_wait(r, kUserUcl, 1, 2), 0u);
    }
    // A failed CBump leaves the next call false, even with room left.
    {
        ViewRig r;
        u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        const u32 allocated = r.exec.avail_mem(0);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
        const u32 cost = patch_alloc_zero(r);
        before -= cost;
        user_bump(r, kUserUcl);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), 0u);
        CHECK_EQ(r.exec.avail_mem(0), allocated - cost);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 2), 0u);
        CHECK_EQ(user_wait(r, kUserUcl, 1, 2), 0u);
        user_free(r, first);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
    // A failed re-init keeps the chain it had.
    {
        ViewRig r;
        u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        before -= patch_alloc_zero(r);
        CHECK_EQ(user_init(r, kUserUcl, 3), 0u);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), first);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
        user_free(r, first);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
    // Host tables out of memory leave no block behind.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        {
            const FailingMemory none(0);
            CHECK_EQ(user_init(r, kUserUcl, 2), 0u);
        }
        CHECK_EQ(r.exec.avail_mem(0), before);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), 0u);
        // The tables grow again once memory is back.
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        // The blocks table starts with room for eight records; fill it and
        // let CBump fail to grow it.
        for (u32 i = 0; i < 7; ++i) {
            user_bump(r, kUserUcl);
        }
        const u32 full = r.exec.avail_mem(0);
        CHECK(full < before - rounded_bytes(ndk::CopList_SIZEOF + 2 * ndk::CopIns_SIZEOF));
        {
            const FailingMemory none(0);
            user_bump(r, kUserUcl);
        }
        CHECK_EQ(r.exec.avail_mem(0), full);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), 0u);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
        user_free(r, first);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
}

void a_patched_alloc_frees_user_lists_on_reentry() {
    // Re-init with an AllocMem that frees the old list through its ViewPort:
    // the new list is still made and nothing is freed twice.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        const u32 old_block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        r.put32(kListVp + ndk::vp_UCopIns, old_block);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::AllocMem, lvo::FreeVPortCopLists, kListVp);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 3), kUserUcl);
        CHECK_EQ(r.get16(0x1A80), 1u);
        const u32 new_block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        CHECK(new_block != 0);
        CHECK_EQ(r.get32(kListVp + ndk::vp_UCopIns), 0u);
        CHECK_EQ(r.exec.avail_mem(0),
                 before - stub -
                     rounded_bytes(ndk::CopList_SIZEOF + 3 * ndk::CopIns_SIZEOF));
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
        CHECK_EQ(r.get16(new_block + ndk::cl_Count), 1u);
        user_free(r, new_block);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
    }
    // CBump with an AllocMem that frees the chain while it allocates adds no
    // block to a list that is gone.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        r.put32(kListVp + ndk::vp_UCopIns, first);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::AllocMem, lvo::FreeVPortCopLists, kListVp);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        user_bump(r, kUserUcl);
        CHECK_EQ(r.get16(0x1A80), 1u);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK_EQ(r.get32(kListVp + ndk::vp_UCopIns), 0u);
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
        CHECK_EQ(user_wait(r, kUserUcl, 2, 0), 0u);
        user_free(r, first);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
    }
}

void free_cop_list_frees_user_and_dsp_blocks() {
    // FreeCopList frees a user chain, even when a patched FreeMem calls it
    // again while it runs.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        user_bump(r, kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::FreeMem, lvo::FreeCopList, first);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        user_free(r, first);
        CHECK_EQ(r.get16(0x1A80), 1u);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK(!logged_containing("FreeMem of"));
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
    }
    // FreeCopList frees the block MakeVPort made for a ViewPort's DspIns.
    {
        ViewRig r;
        r.add(0, Shape{.height = 10, .bitmap_height = 10});
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(r.make(0), 0u);
        const u32 dsp = r.get32(kVp + ndk::vp_DspIns);
        CHECK(dsp != 0);
        CHECK(r.exec.avail_mem(0) < before);
        user_free(r, dsp);
        CHECK_EQ(r.exec.avail_mem(0), before);
        user_free(r, dsp);
        CHECK_EQ(r.exec.avail_mem(0), before);
        // The ViewPort still names it; FreeVPortCopLists lets it go
        // harmlessly.
        r.cpu().a[0] = kVp;
        CHECK_EQ(r.call(Base::Graphics, lvo::FreeVPortCopLists), ExitReason::Halt);
        CHECK_EQ(r.get32(kVp + ndk::vp_DspIns), 0u);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
    // FreeVPortCopLists frees the user list its UCopIns names and zeroes the
    // pointers before freeing, so a patched FreeMem calling back does no
    // harm.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
        user_bump(r, kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        r.put32(kListVp + ndk::vp_UCopIns, first);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::FreeMem, lvo::FreeVPortCopLists, kListVp);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        r.cpu().a[0] = kListVp;
        CHECK_EQ(r.call(Base::Graphics, lvo::FreeVPortCopLists), ExitReason::Halt);
        CHECK_EQ(r.get16(0x1A80), 1u);
        CHECK_EQ(r.get32(kListVp + ndk::vp_UCopIns), 0u);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK(!logged_containing("FreeMem of"));
        CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 0u);
    }
}

void an_ended_program_drops_user_lists() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.exec.set_this_task(kTask);
    r.put32(kCall - 8, 0x808);
    r.put32(kCall - 4, 0);
    CHECK(r.exec.begin_program(kTask, (kCall - 4) >> 2, true) != 0);
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
    user_bump(r, kUserUcl);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 1), 1u);
    const u32 head = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    r.put32(kListVp + ndk::vp_UCopIns, head);
    CHECK(r.exec.avail_mem(0) < before);
    r.put16(0x1000, 0x60FE);
    r.jit.flush();
    r.exec.request_rescue(Rescue::End, 0, kTask);
    r.cpu().pc = 0x1000;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.jit.run(100), ExitReason::Stopped);
    r.exec.end_program(kTask);
    CHECK_EQ(r.exec.avail_mem(0), before);
    // The pointers dangle but no record names them.
    CHECK(!user_move(r, kUserUcl, 0x180, 2));
    CHECK(!user_wait(r, kUserUcl, 1, 2));
    user_bump(r, kUserUcl);
    CHECK_EQ(r.exec.avail_mem(0), before);
    user_free(r, head);
    CHECK_EQ(r.exec.avail_mem(0), before);
    r.cpu().a[0] = kListVp;
    CHECK_EQ(r.call(Base::Graphics, lvo::FreeVPortCopLists), ExitReason::Halt);
    CHECK_EQ(r.get32(kListVp + ndk::vp_UCopIns), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);
    // The same UCopList can start a list again.
    CHECK_EQ(user_init(r, kUserUcl, 2), kUserUcl);
    const u32 fresh = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    CHECK_EQ(user_move(r, kUserUcl, 0x180, 3), 1u);
    user_free(r, fresh);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

void user_copper_lists_merge_into_an_own_view() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 100, .depth = 5, .bitmap_width = 64,
                      .bitmap_height = 100};
    r.add(0, shape);
    constexpr u32 blue = 0x00F;
    constexpr u32 green = 0x0F0;
    constexpr u32 red = 0xF00;
    CHECK_EQ(user_init(r, kUserUcl, 8), kUserUcl);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, blue), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 10, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, green), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 20, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, red), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
    r.put32(kVp + ndk::vp_UCopIns, r.get32(kUserUcl + ndk::ucl_FirstCopList));
    r.show(1);
    CHECK_EQ(r.at(400, 2), rgb4(blue));
    CHECK_EQ(r.at(400, 12), rgb4(green));
    CHECK_EQ(r.at(400, 22), rgb4(red));
    CHECK_EQ(r.at(400, 120), rgb4(red));

    // The system's load moves come first, then the wait for the top and its
    // BPLCON0 move, then the user instructions, interleaved with the off wait.
    const u32 top_wait = ((44u & 0xFFu) << 24) | 0x0001FFFE;
    const u32 bplcon0_on =
        u32{CustomChips::BPLCON0} << 16 | (5u << 12) | 0x0200u;
    const u32 blue_move = (CustomChips::COLOR00 & 0x1FE) << 16 | blue;
    const u32 wait_54 = ((44u + 10) & 0xFFu) << 24 | 0x0001FFFE;
    const u32 green_move = (CustomChips::COLOR00 & 0x1FE) << 16 | green;
    const u32 wait_64 = ((44u + 20) & 0xFFu) << 24 | 0x0001FFFE;
    const u32 red_move = (CustomChips::COLOR00 & 0x1FE) << 16 | red;
    const u32 off_wait = ((44u + 100) & 0xFFu) << 24 | 0x0001FFFE;
    const u32 planes_off = u32{CustomChips::BPLCON0} << 16 | 0x0200u;
    const u32 a = merged_find(r, top_wait);
    const u32 b = merged_find(r, bplcon0_on);
    const u32 c = merged_find(r, blue_move);
    const u32 d = merged_find(r, wait_54);
    const u32 e = merged_find(r, green_move);
    const u32 f = merged_find(r, wait_64);
    const u32 g = merged_find(r, red_move);
    const u32 h = merged_find(r, off_wait);
    const u32 i = merged_find(r, planes_off, g);
    CHECK(a != ~0u && b != ~0u && c != ~0u && d != ~0u && e != ~0u && f != ~0u &&
          g != ~0u && h != ~0u && i != ~0u);
    CHECK(a < b && b < c && c < d && d < e && e < f && f < g && g < h && h < i);

    // SetRGB4 still finds its instruction in the merged list.
    r.cpu().a[0] = kVp;
    r.cpu().d[0] = 4;
    r.cpu().d[1] = 0xF;
    r.cpu().d[2] = 0x3;
    r.cpu().d[3] = 0x9;
    CHECK_EQ(r.call(Base::Graphics, lvo::SetRGB4), ExitReason::Halt);
    r.run();
    CHECK_EQ(r.at(20, 0), 0xFF3399u);
    CHECK_EQ(r.at(400, 12), rgb4(green));
}

void user_copper_waits_cross_line_255() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 220, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 220};
    r.add(0, shape);
    CHECK_EQ(user_init(r, kUserUcl, 6), kUserUcl);
    CHECK_EQ(user_wait(r, kUserUcl, 211, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x00F), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 212, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x0F0), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
    r.put32(kVp + ndk::vp_UCopIns, r.get32(kUserUcl + ndk::ucl_FirstCopList));
    r.show(1);
    CHECK_EQ(r.at(400, 210), rgb4(ViewRig::colour(0, 0)));
    CHECK_EQ(r.at(400, 211), rgb4(0x00F));
    CHECK_EQ(r.at(400, 212), rgb4(0x0F0));
}

void user_copper_lines_clip_to_the_first_shown_line() {
    ViewRig r;
    const Shape shape{.dy = -104, .width = 64, .height = 200, .depth = 2,
                      .bitmap_width = 64, .bitmap_height = 200};
    r.add(0, shape);
    CHECK_EQ(user_init(r, kUserUcl, 6), kUserUcl);
    CHECK_EQ(user_wait(r, kUserUcl, 0, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x00F), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 110, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x0F0), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
    r.put32(kVp + ndk::vp_UCopIns, r.get32(kUserUcl + ndk::ucl_FirstCopList));
    r.show(1);
    CHECK_EQ(r.at(400, 4), rgb4(0x00F));
    CHECK_EQ(r.at(400, 5), rgb4(0x00F));
    CHECK_EQ(r.at(400, 6), rgb4(0x0F0));
}

void video_control_tracks_user_clip() {
    ViewRig r;
    r.add(0, Shape{.width = 64, .height = 20, .depth = 2, .bitmap_width = 64,
                   .bitmap_height = 20});
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    u32 data = 0x1234;
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_GET, 0x1234, data),
             ndk::VTAG_USERCLIP_SET);
    CHECK_EQ(data, 0u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_SET, 0, data),
             ndk::VTAG_USERCLIP_SET);
    CHECK_EQ(r.get8(map + ndk::cm_Flags) & ndk::USER_COPPER_CLIP, ndk::USER_COPPER_CLIP);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_GET, 0, data),
             ndk::VTAG_USERCLIP_SET);
    CHECK_EQ(data, 1u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_CLR, 0, data),
             ndk::VTAG_USERCLIP_CLR);
    CHECK_EQ(r.get8(map + ndk::cm_Flags) & ndk::USER_COPPER_CLIP, 0u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_GET, 0, data),
             ndk::VTAG_USERCLIP_SET);
    CHECK_EQ(data, 0u);
    CHECK_EQ(video_control_tag(r, 0, ndk::VTAG_USERCLIP_GET, 0, data),
             ndk::VTAG_USERCLIP_SET);
    CHECK_EQ(data, 0u);
}

void user_copper_clip_stops_at_the_off_line() {
    for (const bool clip : {false, true}) {
        ViewRig r;
        const Shape shape{.width = 64, .height = 100, .depth = 2, .bitmap_width = 64,
                          .bitmap_height = 100};
        r.add(0, shape);
        CHECK_EQ(user_init(r, kUserUcl, 6), kUserUcl);
        CHECK_EQ(user_wait(r, kUserUcl, 10, 0), 1u);
        CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x00F), 1u);
        CHECK_EQ(user_wait(r, kUserUcl, 120, 0), 1u);
        CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x0F0), 1u);
        CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
        r.put32(kVp + ndk::vp_UCopIns, r.get32(kUserUcl + ndk::ucl_FirstCopList));
        if (clip) {
            u32 data = 0;
            video_control_tag(r, r.get32(kVp + ndk::vp_ColorMap),
                              ndk::VTAG_USERCLIP_SET, 0, data);
        }
        r.show(1);
        CHECK_EQ(r.at(400, 20), rgb4(0x00F));
        CHECK_EQ(r.at(400, 110), rgb4(0x00F));
        CHECK_EQ(r.at(400, 130), rgb4(clip ? 0x00F : 0x0F0));
    }
}

void user_copper_lists_ignore_bogus_and_looped_chains() {
    // A UCopIns that names no recorded block is ignored.
    {
        ViewRig r;
        const Shape shape{.width = 64, .height = 20, .depth = 2, .bitmap_width = 64,
                          .bitmap_height = 20};
        r.add(0, shape);
        r.put32(kVp + ndk::vp_UCopIns, kUserTags);
        r.show(1);
        CHECK_EQ(r.wrong(0, shape, 0, 20), 0u);
        CHECK_EQ(r.at(400, 10), rgb4(ViewRig::colour(0, 0)));
    }
    // Looped or bogus cl_Next fields terminate and reach only recorded blocks.
    {
        ViewRig r;
        const Shape shape{.width = 64, .height = 20, .depth = 2, .bitmap_width = 64,
                          .bitmap_height = 20};
        r.add(0, shape);
        CHECK_EQ(user_init(r, kUserUcl, 1), kUserUcl);
        CHECK_EQ(user_wait(r, kUserUcl, 10, 0), 1u);
        user_bump(r, kUserUcl);
        const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        const u32 second = r.get32(kUserUcl + ndk::ucl_CopList);
        CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x00F), 1u);
        r.put32(second + ndk::cl_Next, first);
        r.put32(kVp + ndk::vp_UCopIns, first);
        r.show(1);
        CHECK_EQ(r.at(400, 5), rgb4(ViewRig::colour(0, 0)));
        CHECK_EQ(r.at(400, 15), rgb4(0x00F));
        CHECK_EQ(r.at(400, 20), rgb4(0x00F));

        r.put32(second + ndk::cl_Next, kUserTags);
        CHECK_EQ(r.merge(), 0u);
        r.load(kView);
        r.run();
        CHECK_EQ(r.at(400, 15), rgb4(0x00F));
    }
}

void user_copper_lists_stop_at_the_next_viewport_load() {
    ViewRig r;
    const Shape top{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                    .bitmap_height = 50};
    const Shape bottom{.dy = 60, .width = 64, .height = 50, .depth = 2,
                       .bitmap_width = 64, .bitmap_height = 50};
    r.add(0, top);
    r.add(1, bottom);
    CHECK_EQ(user_init(r, kUserUcl, 6), kUserUcl);
    CHECK_EQ(user_wait(r, kUserUcl, 52, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x00F), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 70, 0), 1u);
    CHECK_EQ(user_move(r, kUserUcl, CustomChips::COLOR00, 0x0F0), 1u);
    CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
    r.put32(kVp + ndk::vp_UCopIns, r.get32(kUserUcl + ndk::ucl_FirstCopList));
    r.show(2);
    CHECK_EQ(r.at(400, 56), rgb4(0x00F));
    const u32 green_move = (CustomChips::COLOR00 & 0x1FE) << 16 | 0x0F0;
    CHECK_EQ(merged_find(r, green_move), ~0u);
}

void a_merged_list_over_32767_instructions_fails() {
    ViewRig r;
    r.add(0, Shape{.width = 64, .height = 20, .depth = 2, .bitmap_width = 64,
                   .bitmap_height = 20});
    CHECK_EQ(user_init(r, kUserUcl, 32767), kUserUcl);
    const u32 first = r.get32(kUserUcl + ndk::ucl_FirstCopList);
    r.put16(first + ndk::cl_Count, 32767);
    r.put32(kVp + ndk::vp_UCopIns, first);
    CHECK_EQ(r.make(0), 0u);
    CHECK_EQ(r.merge(), 1u);
    CHECK_EQ(r.get32(kView + ndk::v_LOFCprList), 0u);
    user_free(r, first);
}

}

int main() {
    sprites_are_given_once();
    a_simple_sprite_shows_over_a_view();
    an_ended_program_gives_its_sprites_back();
    the_systems_screens_are_never_marked();
    a_program_with_a_view_has_its_screens_marked();
    init_calls_give_the_usual_values();
    a_view_shows_its_bitmap_on_every_chip_set();
    a_view_scrolls_over_a_larger_bitmap();
    a_viewport_stands_where_its_offsets_say();
    a_viewport_off_the_edge_is_cut();
    viewports_stand_one_below_the_other();
    a_viewport_close_below_cuts_the_one_above();
    a_palette_of_256_colours_shows();
    modes_the_chips_lack_are_refused();
    a_laced_viewport_shows_its_even_rows();
    a_hidden_viewport_is_left_out();
    colours_change_in_the_view_shown();
    lists_are_used_again_and_freed();
    freed_lists_give_their_memory_back();
    a_program_swaps_two_lists();
    the_old_view_brings_the_screens_back();
    a_list_that_goes_round_ends();
    a_view_of_hidden_viewports_is_blank();
    extra_half_brite_does_not_use_a_large_colormap();
    a_changed_coplist_is_read_within_its_bounds();
    patched_memory_calls_may_free_lists();
    a_replaced_list_stays_until_the_copper_left_it();
    an_ended_program_gives_its_lists_back();
    a_user_copper_list_builds_instructions();
    a_user_copper_list_bumps_and_frees();
    a_user_copper_list_refuses_bad_sizes_and_reinits();
    a_user_copper_list_reads_only_recorded_blocks();
    a_looped_user_chain_frees_its_recorded_blocks();
    a_user_copper_list_out_of_memory();
    a_patched_alloc_frees_user_lists_on_reentry();
    free_cop_list_frees_user_and_dsp_blocks();
    an_ended_program_drops_user_lists();
    user_copper_lists_merge_into_an_own_view();
    user_copper_waits_cross_line_255();
    user_copper_lines_clip_to_the_first_shown_line();
    video_control_tracks_user_clip();
    user_copper_clip_stops_at_the_off_line();
    user_copper_lists_ignore_bogus_and_looped_chains();
    user_copper_lists_stop_at_the_next_viewport_load();
    a_merged_list_over_32767_instructions_fails();
    return check::finish("test_graphics_views");
}
