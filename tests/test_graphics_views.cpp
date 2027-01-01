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
constexpr u32 kSecondBitMap = kData + 0x1600;
constexpr u32 kSecondRasInfo = kData + 0x1800;
constexpr u32 kPart = 0x40;  // from one ViewPort's structures to the next's
constexpr u32 kLace = 0x0004;
constexpr u32 kHires = 0x8000;
constexpr u32 kDual = 0x0400;
constexpr u32 kPf2Priority = 0x0040;
constexpr u32 kFieldMark = 0x1FE;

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
    i32 second_depth = -1;
    i32 second_rx = 0;
    i32 second_ry = 0;
    u32 second_bitmap_width = 320;
    u32 second_bitmap_height = 200;
    u32 colours = 32;
    // The playfields' colour bases that wrong and wrong_dual expect.
    u32 first_base = 0;
    u32 second_base = 8;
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

    static u32 pen2(u32 n, i32 x, i32 y, u32 depth) {
        return pen(n + 16, x, y, depth);
    }

    static u32 colour(u32 n, u32 entry) { return (entry * 0x35 + n * 0x421 + 0x123) & 0xFFF; }

    void make_bitmap(u32 bitmap, u32 width, u32 height, u32 depth, u32 n, bool second) {
        cpu().a[0] = bitmap;
        cpu().d[0] = depth;
        cpu().d[1] = width;
        cpu().d[2] = height;
        call(Base::Graphics, lvo::InitBitMap);
        const u32 row = get16(bitmap + ndk::bm_BytesPerRow);
        for (u32 plane = 0; plane < depth; ++plane) {
            cpu().d[0] = width;
            cpu().d[1] = height;
            const u32 data = result(Base::Graphics, lvo::AllocRaster);
            CHECK(data != 0);
            put32(bitmap + ndk::bm_Planes + plane * 4, data);
            for (u32 y = 0; y < height; ++y) {
                for (u32 x = 0; x < width; ++x) {
                    const i32 px = static_cast<i32>(x);
                    const i32 py = static_cast<i32>(y);
                    const u32 value = second ? pen2(n, px, py, depth) : pen(n, px, py, depth);
                    if ((value >> plane & 1) != 0) {
                        const u32 at = data + y * row + x / 8;
                        put8(at, get8(at) | 0x80 >> (x % 8));
                    }
                }
            }
        }
    }

    // Makes ViewPort n of the View with a bitmap full of pixels.
    void add(u32 n, const Shape& shape) {
        cpu().a[0] = vp(n);
        call(Base::Graphics, lvo::InitVPort);
        const u32 bitmap = kBitMap + n * kPart;
        make_bitmap(bitmap, shape.bitmap_width, shape.bitmap_height, shape.depth, n, false);
        const u32 ras = kRasInfo + n * kPart;
        put32(ras, 0);
        put32(ras + ndk::ri_BitMap, bitmap);
        put16(ras + ndk::ri_RxOffset, static_cast<u32>(shape.rx));
        put16(ras + ndk::ri_RyOffset, static_cast<u32>(shape.ry));
        if (shape.second_depth >= 0) {
            const u32 bitmap2 = kSecondBitMap + n * kPart;
            make_bitmap(bitmap2, shape.second_bitmap_width, shape.second_bitmap_height,
                        static_cast<u32>(shape.second_depth), n, true);
            const u32 ras2 = kSecondRasInfo + n * kPart;
            put32(ras2, 0);
            put32(ras2 + ndk::ri_BitMap, bitmap2);
            put16(ras2 + ndk::ri_RxOffset, static_cast<u32>(shape.second_rx));
            put16(ras2 + ndk::ri_RyOffset, static_cast<u32>(shape.second_ry));
            put32(ras + ndk::ri_Next, ras2);
        }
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
        const u32 colours = std::max(shape.colours, 1u << shape.depth);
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
        CopperBeam beam;
        beam.honour_field_marks(true);
        beam.start(CopperMemory{host(0), kTestChipEnd}, chips, timing_of(VideoStandard::Pal),
                   *frame, 0);
        beam.finish();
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
    // show its bitmap's, and the border's around them. A laced line's two
    // rows are both compared.
    u32 wrong(u32 n, const Shape& shape, u32 first, u32 stop) const {
        const DisplayWindow window = display_window(VideoStandard::Pal);
        const bool hires = (shape.modes & kHires) != 0;
        const u32 step = (shape.modes & kLace) != 0 ? 2 : 1;
        u32 row[kMaxWindowColumns];
        u32 bad = 0;
        for (u32 y = first; y < stop; ++y) {
            const u32 line = window.first_line + static_cast<u32>(shape.dy) / step + y;
            for (u32 field = 0; field < step; ++field) {
                window_row(frame->line[line], frame->field_planes(line, field), window, row);
                for (u32 column = 0; column < window.columns(); ++column) {
                    const i32 x = static_cast<i32>(hires ? column : column / 2) - shape.dx;
                    u32 want = rgb4(colour(n, 0));
                    if (x >= 0 && x < static_cast<i32>(shape.width)) {
                        const i32 py = static_cast<i32>(y * step + field) + shape.ry;
                        want = rgb4(colour(
                            n, pen(n, x + shape.rx, py, shape.depth) ^ shape.first_base));
                    }
                    bad += row[column] != want ? 1 : 0;
                }
            }
        }
        return bad;
    }

    // The pixels of both playfields of a dual playfield ViewPort, each with
    // its colours from its base on.
    u32 wrong_dual(u32 n, const Shape& shape, u32 first, u32 stop) const {
        const DisplayWindow window = display_window(VideoStandard::Pal);
        const bool hires = (shape.modes & kHires) != 0;
        const u32 step = (shape.modes & kLace) != 0 ? 2 : 1;
        const bool pf2_priority = (shape.modes & kPf2Priority) != 0;
        u32 row[kMaxWindowColumns];
        u32 bad = 0;
        for (u32 y = first; y < stop; ++y) {
            const u32 line = window.first_line + static_cast<u32>(shape.dy) / step + y;
            for (u32 field = 0; field < step; ++field) {
                window_row(frame->line[line], frame->field_planes(line, field), window, row);
                for (u32 column = 0; column < window.columns(); ++column) {
                    const i32 x = static_cast<i32>(hires ? column : column / 2) - shape.dx;
                    u32 want = rgb4(colour(n, 0));
                    if (x >= 0 && x < static_cast<i32>(shape.width)) {
                        const i32 py = static_cast<i32>(y * step + field);
                        const u32 one = pen(n, x + shape.rx, py + shape.ry, shape.depth);
                        const u32 two = pen2(n, x + shape.second_rx, py + shape.second_ry,
                                             static_cast<u32>(shape.second_depth));
                        u32 entry = 0;
                        if (two != 0 && (pf2_priority || one == 0)) {
                            entry = shape.second_base + two;
                        } else if (one != 0) {
                            entry = one;
                        }
                        want = rgb4(colour(n, entry ^ shape.first_base));
                    }
                    bad += row[column] != want ? 1 : 0;
                }
            }
        }
        return bad;
    }
};

constexpr Chipset kSets[] = {Chipset::Ocs, Chipset::Ecs, Chipset::Aga};

// The moves of the merged list that move reg to value.
u32 list_move_count(const ViewRig& r, u32 reg, u32 value) {
    const u32 want = (reg & 0x1FEu) << 16 | (value & 0xFFFFu);
    u32 count = 0;
    for (u32 i = 0; i < 4096; ++i) {
        const u32 instruction = r.get32(r.list + i * 4);
        if (instruction == 0xFFFFFFFE) {
            break;
        }
        if ((instruction & 0x10000) == 0 && instruction == want) {
            ++count;
        }
    }
    return count;
}

bool list_has_register(const ViewRig& r, u32 reg) {
    for (u32 i = 0; i < 4096; ++i) {
        const u32 instruction = r.get32(r.list + i * 4);
        if (instruction == 0xFFFFFFFE) {
            break;
        }
        if ((instruction & 0x10000) == 0 && ((instruction >> 16) & 0x1FEu) == reg) {
            return true;
        }
    }
    return false;
}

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

// A laced ViewPort has two rows a line, fetched from the row stride apart
// that the mark moves in its list give the copper.
void a_laced_viewport_shows_both_rows() {
    for (const Chipset set : kSets) {
        ViewRig r(set);
        const Shape shape{.dy = 20, .height = 400, .modes = kLace, .depth = 2,
                          .bitmap_height = 400};
        r.add(0, shape);
        r.show(1);
        CHECK_EQ(r.wrong(0, shape, 0, 200), 0u);
        CHECK(r.frame->laced);
        const DisplayWindow window = display_window(VideoStandard::Pal);
        CHECK(r.frame->paired[window.first_line + static_cast<u32>(shape.dy) / 2]);
        const u32 stride = r.get16(kBitMap + ndk::bm_BytesPerRow);
        CHECK_EQ(stride, 40u);
        CHECK_EQ(list_move_count(r, kFieldMark, stride), 1u);
        u32 first_pointer = ~0u;
        u32 last_pointer = 0;
        u32 mark_at = ~0u;
        u32 clear_at = ~0u;
        for (u32 i = 0; i < 4096; ++i) {
            const u32 instruction = r.get32(r.list + i * 4);
            if (instruction == 0xFFFFFFFE) {
                break;
            }
            if ((instruction & 0x10000) != 0) {
                continue;
            }
            const u32 reg = (instruction >> 16) & 0x1FEu;
            const u32 data = instruction & 0xFFFFu;
            if (reg == kFieldMark && data == stride && mark_at == ~0u) {
                mark_at = i;
            } else if (reg == kFieldMark && data == 0 && clear_at == ~0u) {
                clear_at = i;
            } else if (reg >= CustomChips::BPL1PTH && reg <= CustomChips::BPL8PTL) {
                first_pointer = first_pointer == ~0u ? i : first_pointer;
                last_pointer = i;
            }
        }
        CHECK(mark_at != ~0u && clear_at != ~0u);
        CHECK(mark_at < first_pointer);
        CHECK(clear_at > last_pointer);
    }
}

// A laced line's rows are the bitmap's whole row stride apart, even when
// that is wider than the row the display fetches.
void an_interleaved_bitmap_uses_its_whole_row_stride() {
    for (const Chipset set : kSets) {
        ViewRig r(set);
        const Shape shape{.dy = 20, .width = 320, .height = 400, .modes = kLace, .depth = 2,
                          .bitmap_width = 336, .bitmap_height = 400};
        r.add(0, shape);
        const u32 stride = r.get16(kBitMap + ndk::bm_BytesPerRow);
        CHECK_EQ(stride, 42u);
        r.show(1);
        CHECK(r.frame->laced);
        CHECK_EQ(list_move_count(r, kFieldMark, stride), 1u);
        CHECK_EQ(r.wrong(0, shape, 0, 200), 0u);
    }
}

// A ViewPort that is not laced writes no marks into its list.
void a_viewport_that_is_not_laced_has_no_marks() {
    ViewRig r;
    const Shape shape{.height = 60, .depth = 2, .bitmap_height = 60};
    r.add(0, shape);
    r.show(1);
    CHECK(!r.frame->laced);
    CHECK(!list_has_register(r, kFieldMark));
    CHECK_EQ(r.wrong(0, shape, 0, 60), 0u);
}

// One fetch pair serves both playfields: DDFSTRT is the earlier of theirs,
// the later one fetches a word earlier with its delay kept, and each
// playfield keeps its own row stride, pointer offsets and modulo.
void a_dual_playfield_viewport_has_both_playfields() {
    for (const Chipset set : kSets) {
        ViewRig r(set);
        const Shape shape{.height = 20, .modes = kDual | kPf2Priority, .depth = 3,
                          .rx = 0, .ry = 1, .bitmap_width = 320, .bitmap_height = 32,
                          .second_depth = 3, .second_rx = 1, .second_ry = 2,
                          .second_bitmap_width = 336, .second_bitmap_height = 32};
        r.add(0, shape);
        r.show(1);
        CHECK_EQ(r.wrong_dual(0, shape, 0, 20), 0u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON0,
                                 (6u << 12) | 0x0200 | CustomChips::kDualPlayfield),
                 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON1, 0x00F0), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON2, 0x64), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::DDFSTRT, 0x30), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::DDFSTOP, 0xD0), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPL1MOD, 0xFFFEu), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPL2MOD, 0u), 1u);

        const u32 bitmap1 = kBitMap;
        const u32 bitmap2 = kSecondBitMap;
        for (u32 plane = 0; plane < 3; ++plane) {
            const u32 data1 = r.get32(bitmap1 + ndk::bm_Planes + plane * 4);
            const u32 at1 = data1 + static_cast<u32>(40 - 2);
            const u32 reg1 = CustomChips::BPL1PTH + plane * 8;
            CHECK_EQ(list_move_count(r, reg1, at1 >> 16), 1u);
            CHECK_EQ(list_move_count(r, reg1 + 2, at1), 1u);

            const u32 data2 = r.get32(bitmap2 + ndk::bm_Planes + plane * 4);
            const u32 at2 = data2 + static_cast<u32>(2 * 42);
            const u32 reg2 = CustomChips::BPL1PTH + 4 + plane * 8;
            CHECK_EQ(list_move_count(r, reg2, at2 >> 16), 1u);
            CHECK_EQ(list_move_count(r, reg2 + 2, at2), 1u);
        }
    }
}

void dual_playfields_show_both_bitmaps() {
    const struct Scroll {
        i32 rx1, ry1, rx2, ry2;
    } scrolls[] = {{0, 0, 1, 0}, {13, 1, 5, 2}, {16, 2, 17, 0}};
    for (const Chipset set : kSets) {
        for (const Scroll& s : scrolls) {
            ViewRig r(set);
            const Shape shape{.height = 20, .modes = kDual, .depth = 3,
                              .rx = s.rx1, .ry = s.ry1, .bitmap_width = 400,
                              .bitmap_height = 32, .second_depth = 3,
                              .second_rx = s.rx2, .second_ry = s.ry2,
                              .second_bitmap_width = 384, .second_bitmap_height = 32};
            r.add(0, shape);
            r.show(1);
            CHECK_EQ(r.wrong_dual(0, shape, 0, 20), 0u);
        }
    }
    ViewRig r;
    const Shape priority{.height = 20, .modes = kDual | kPf2Priority, .depth = 3,
                         .bitmap_width = 400, .bitmap_height = 32, .second_depth = 3,
                         .second_bitmap_width = 384, .second_bitmap_height = 32};
    r.add(0, priority);
    r.show(1);
    CHECK_EQ(r.wrong_dual(0, priority, 0, 20), 0u);

    ViewRig uneven;
    const Shape shallower{.height = 20, .modes = kDual, .depth = 3, .bitmap_width = 400,
                          .bitmap_height = 32, .second_depth = 2,
                          .second_bitmap_width = 384, .second_bitmap_height = 32};
    uneven.add(0, shallower);
    uneven.show(1);
    CHECK_EQ(uneven.wrong_dual(0, shallower, 0, 20), 0u);

    ViewRig ignored;
    const Shape with_modes{.height = 20, .modes = kDual | 0x0800 | 0x0080, .depth = 3,
                           .bitmap_width = 400, .bitmap_height = 32, .second_depth = 3,
                           .second_bitmap_width = 384, .second_bitmap_height = 32};
    ignored.add(0, with_modes);
    ignored.show(1);
    CHECK_EQ(ignored.wrong_dual(0, with_modes, 0, 20), 0u);
}

void a_hires_dual_playfield_has_a_wider_fetch() {
    ViewRig r(Chipset::Aga);
    const Shape shape{.width = 640, .height = 20, .modes = kHires | kDual, .depth = 4,
                      .rx = 0, .ry = 0, .bitmap_width = 800, .bitmap_height = 32,
                      .second_depth = 4, .second_rx = 6, .second_ry = 1,
                      .second_bitmap_width = 832, .second_bitmap_height = 32};
    r.add(0, shape);
    r.show(1);
    CHECK_EQ(r.wrong_dual(0, shape, 0, 20), 0u);
}

// One fetch shows every pair of offsets the delays and the fetched words can
// tell apart, for windows that start and end within a fetch and at its edge.
void dual_playfields_scroll_by_any_two_offsets() {
    const struct {
        Chipset set;
        u32 modes;
        u32 depth;
        i32 second;
    } cases[] = {
        {Chipset::Ocs, 0, 3, 3},     {Chipset::Ecs, 0, 3, 2},
        {Chipset::Aga, 0, 4, 4},     {Chipset::Ocs, kHires, 2, 2},
        {Chipset::Aga, kHires, 2, 2}, {Chipset::Aga, kHires, 4, 4},
    };
    const struct {
        i32 dx;
        u32 width;
    } windows[] = {{0, 320}, {0, 310}, {5, 290}, {0, 360}};
    for (const auto& c : cases) {
        const u32 scale = (c.modes & kHires) != 0 ? 2 : 1;
        ViewRig r(c.set);
        Shape shape{.height = 2, .modes = c.modes | kDual, .depth = c.depth,
                    .bitmap_width = 448 * scale, .bitmap_height = 4,
                    .second_depth = c.second, .second_ry = 1,
                    .second_bitmap_width = 416 * scale, .second_bitmap_height = 4};
        r.add(0, shape);
        for (const auto& window : windows) {
            shape.dx = window.dx * static_cast<i32>(scale);
            shape.width = window.width * scale;
            r.put16(r.vp(0) + ndk::vp_DxOffset, static_cast<u32>(shape.dx));
            r.put16(r.vp(0) + ndk::vp_DWidth, shape.width);
            u32 bad = 0;
            for (i32 one = 0; one < 16; ++one) {
                for (i32 two = 0; two < 16; ++two) {
                    shape.rx = (one + 16) * static_cast<i32>(scale);
                    shape.second_rx = (two + 16) * static_cast<i32>(scale);
                    r.put16(kRasInfo + ndk::ri_RxOffset, static_cast<u32>(shape.rx));
                    r.put16(kSecondRasInfo + ndk::ri_RxOffset,
                            static_cast<u32>(shape.second_rx));
                    r.show(1);
                    bad += r.wrong_dual(0, shape, 0, 2) != 0 ? 1 : 0;
                }
            }
            CHECK_EQ(bad, 0u);
        }
    }
}

// ScrollVPort shows new offsets, and a new bitmap, in the list the copper
// runs already.
void a_viewport_scrolls_in_the_list_shown() {
    for (const Chipset set : kSets) {
        for (const bool dual : {false, true}) {
            ViewRig r(set);
            const Shape above{.height = 20, .depth = 2, .bitmap_height = 20};
            Shape shape{.dy = 30, .height = 20, .modes = dual ? kDual : 0, .depth = 3,
                        .bitmap_width = 400, .bitmap_height = 40,
                        .second_depth = dual ? 3 : -1, .second_bitmap_width = 416,
                        .second_bitmap_height = 40};
            r.add(0, above);
            r.add(1, shape);
            r.show(2);
            const u32 list = r.list;
            const u32 loads = r.loads;
            const auto wrong = [&] {
                return dual ? r.wrong_dual(1, shape, 0, 20) : r.wrong(1, shape, 0, 20);
            };
            CHECK_EQ(wrong(), 0u);
            for (const i32 step : {1, 2, 3}) {
                shape.rx = 7 * step;
                shape.ry = 2 * step;
                r.put16(kRasInfo + kPart + ndk::ri_RxOffset, static_cast<u32>(shape.rx));
                r.put16(kRasInfo + kPart + ndk::ri_RyOffset, static_cast<u32>(shape.ry));
                if (dual) {
                    shape.second_rx = 16 * step + 5;
                    shape.second_ry = step;
                    r.put16(kSecondRasInfo + kPart + ndk::ri_RxOffset,
                            static_cast<u32>(shape.second_rx));
                    r.put16(kSecondRasInfo + kPart + ndk::ri_RyOffset,
                            static_cast<u32>(shape.second_ry));
                }
                r.cpu().a[0] = r.vp(1);
                r.call(Base::Graphics, lvo::ScrollVPort);
                r.run();
                CHECK_EQ(wrong(), 0u);
                CHECK_EQ(r.wrong(0, above, 0, 20), 0u);
            }
            CHECK_EQ(r.list, list);
            CHECK_EQ(r.loads, loads);
            // Its colours still reach the list shown.
            r.cpu().a[0] = r.vp(1);
            r.cpu().d[0] = 1;
            r.cpu().d[1] = 1;
            r.cpu().d[2] = 2;
            r.cpu().d[3] = 3;
            r.call(Base::Graphics, lvo::SetRGB4);
            CHECK_EQ(list_move_count(r, CustomChips::COLOR00 + 2, 0x123), set == Chipset::Aga
                                                                              ? 2u
                                                                              : 1u);
        }
    }
}

// Nothing to scroll: a ViewPort without a list, one never merged, and one
// whose list the program freed.
void scrolling_a_viewport_without_a_list_does_nothing() {
    ViewRig r;
    const auto scroll = [&r](u32 vp) {
        r.cpu().a[0] = vp;
        CHECK_EQ(r.call(Base::Graphics, lvo::ScrollVPort), ExitReason::Halt);
    };
    scroll(0);
    const Shape shape{.height = 20, .depth = 2, .bitmap_width = 400, .bitmap_height = 20};
    r.add(0, shape);
    scroll(r.vp(0));
    CHECK_EQ(r.get32(r.vp(0) + ndk::vp_DspIns), 0u);
    CHECK_EQ(r.make(0), 0u);
    scroll(r.vp(0));
    CHECK_EQ(r.merge(), 0u);
    r.cpu().a[0] = r.get32(kView + ndk::v_LOFCprList);
    r.call(Base::Graphics, lvo::FreeCprList);
    r.put32(kView + ndk::v_LOFCprList, 0);
    scroll(r.vp(0));
    r.cpu().a[0] = r.vp(0);
    r.call(Base::Graphics, lvo::FreeVPortCopLists);
    scroll(r.vp(0));
    CHECK_EQ(r.get32(r.vp(0) + ndk::vp_DspIns), 0u);
}

// Left of the first fetch the chips allow, the window opens with the first
// playfield that has pixels, whichever that is.
void dual_playfields_open_with_the_first_pixels() {
    for (const bool first : {true, false}) {
        ViewRig r(Chipset::Ecs);
        const Shape shape{.dx = -96, .height = 2, .modes = kDual, .depth = 2,
                          .rx = first ? 16 : 3, .bitmap_width = 448, .bitmap_height = 2,
                          .second_depth = 2, .second_rx = first ? 3 : 16,
                          .second_bitmap_width = 448, .second_bitmap_height = 2};
        r.add(0, shape);
        r.show(1);
        CHECK_EQ(list_move_count(r, CustomChips::DDFSTRT, 0x18), 1u);
        const u32 delays = first ? 0xD0 : 0x0D;
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON1, delays), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::DIWSTRT, 0x2C41), 1u);
    }
}

// A laced dual playfield ViewPort gives each playfield's planes the stride
// of its own bitmap before its pointers.
void a_laced_dual_playfield_shows_both_rows() {
    for (const Chipset set : kSets) {
        ViewRig r(set);
        const Shape shape{.dy = 20, .height = 400, .modes = kLace | kDual, .depth = 3,
                          .rx = 0, .ry = 0, .bitmap_width = 320, .bitmap_height = 400,
                          .second_depth = 3, .second_rx = 1, .second_ry = 0,
                          .second_bitmap_width = 336, .second_bitmap_height = 400};
        r.add(0, shape);
        r.show(1);
        CHECK(r.frame->laced);
        const u32 stride1 = r.get16(kBitMap + ndk::bm_BytesPerRow);
        const u32 stride2 = r.get16(kSecondBitMap + ndk::bm_BytesPerRow);
        CHECK_EQ(stride1, 40u);
        CHECK_EQ(stride2, 42u);
        CHECK_EQ(list_move_count(r, kFieldMark, stride1), 1u);
        CHECK_EQ(list_move_count(r, kFieldMark, stride2), 1u);
        CHECK_EQ(list_move_count(r, kFieldMark, 0), 1u);
        u32 mark1_at = ~0u;
        u32 mark2_at = ~0u;
        u32 clear_at = ~0u;
        u32 pf1_first = ~0u;
        u32 pf1_last = 0;
        u32 pf2_first = ~0u;
        u32 pf2_last = 0;
        for (u32 i = 0; i < 4096; ++i) {
            const u32 instruction = r.get32(r.list + i * 4);
            if (instruction == 0xFFFFFFFE) {
                break;
            }
            if ((instruction & 0x10000) != 0) {
                continue;
            }
            const u32 reg = (instruction >> 16) & 0x1FEu;
            const u32 data = instruction & 0xFFFFu;
            if (reg == kFieldMark) {
                if (data == stride1) {
                    mark1_at = i;
                } else if (data == stride2) {
                    mark2_at = i;
                } else if (data == 0) {
                    clear_at = i;
                }
            } else if (reg >= CustomChips::BPL1PTH && reg <= CustomChips::BPL8PTL) {
                const u32 plane = (reg - CustomChips::BPL1PTH) / 4;
                if ((plane & 1) == 0) {
                    pf1_first = std::min(pf1_first, i);
                    pf1_last = std::max(pf1_last, i);
                } else {
                    pf2_first = std::min(pf2_first, i);
                    pf2_last = std::max(pf2_last, i);
                }
            }
        }
        CHECK(mark1_at < pf1_first);
        CHECK(pf1_last < mark2_at);
        CHECK(mark2_at < pf2_first);
        CHECK(pf2_last < clear_at);
        CHECK_EQ(r.wrong_dual(0, shape, 0, 200), 0u);
    }
}

void dual_playfield_depth_pairs_are_refused() {
    const struct {
        Chipset set;
        u32 modes;
        u32 depth;
        u32 second;
    } cases[] = {
        {Chipset::Aga, kDual, 4, 2},
        {Chipset::Aga, kDual, 2, 3},
        {Chipset::Ecs, kDual, 4, 4},
        {Chipset::Ecs, kDual | kHires, 3, 3},
    };
    for (const auto& c : cases) {
        ViewRig r(c.set);
        const bool hires = (c.modes & kHires) != 0;
        const Shape shape{.width = hires ? 640u : 320u, .height = 10, .modes = c.modes,
                          .depth = c.depth, .bitmap_width = hires ? 640u : 320u,
                          .bitmap_height = 10, .second_depth = static_cast<i32>(c.second),
                          .second_bitmap_width = hires ? 640u : 320u,
                          .second_bitmap_height = 10};
        r.add(0, shape);
        CHECK_EQ(r.make(0), 4u);
    }
    ViewRig deep;
    const Shape dual{.height = 10, .modes = kDual, .depth = 2, .bitmap_height = 10,
                     .second_depth = 2, .second_bitmap_height = 10};
    deep.add(0, dual);
    const u32 second_bitmap = kSecondBitMap;
    const u32 pixels = deep.get32(second_bitmap + ndk::bm_Planes);
    CHECK(deep.graphics.attach_deep(second_bitmap, pixels, 1, 40, 320, 10,
                                    PixFmt::Lut8, nullptr, 0));
    CHECK_EQ(deep.make(0), 4u);
}

// Without both the mode and a second bitmap the ViewPort is the single
// playfield it was.
void dual_modes_without_a_second_bitmap_are_single() {
    const auto check_single = [](ViewRig& r, const Shape& shape) {
        r.show(1);
        CHECK_EQ(r.wrong(0, shape, 0, 20), 0u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON0, (2u << 12) | 0x0200u), 1u);
    };
    {
        ViewRig r;
        const Shape shape{.height = 20, .modes = kDual, .depth = 2, .bitmap_height = 20};
        r.add(0, shape);
        check_single(r, shape);
    }
    {
        ViewRig r;
        const Shape shape{.height = 20, .modes = 0, .depth = 2, .bitmap_height = 20,
                          .second_depth = 2, .second_bitmap_height = 20};
        r.add(0, shape);
        check_single(r, shape);
    }
    {
        ViewRig r;
        const Shape shape{.height = 20, .modes = kDual, .depth = 2, .bitmap_height = 20,
                          .second_depth = 2, .second_bitmap_height = 20};
        r.add(0, shape);
        r.put32(kSecondRasInfo + ndk::ri_BitMap, 0);
        check_single(r, shape);
    }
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
constexpr u32 kColour0 = CustomChips::COLOR00;
constexpr u32 kNextRoom = 16;

// What a block with room for n instructions takes of the free memory.
u32 user_block_bytes(u32 n) {
    return (ndk::CopList_SIZEOF + n * ndk::CopIns_SIZEOF + 7) & ~7u;
}

u32 user_ins(u32 block, u32 i) {
    return block + ndk::CopList_SIZEOF + i * ndk::CopIns_SIZEOF;
}

u32 user_init(ViewRig& r, u32 ucl, u32 n) {
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = n;
    return r.result(Base::Graphics, lvo::UCopperListInit);
}

u32 user_move(ViewRig& r, u32 ucl, u32 reg, u32 value) {
    r.cpu().a[1] = ucl;
    r.cpu().d[0] = reg;
    r.cpu().d[1] = value;
    return r.result(Base::Graphics, lvo::CMove);
}

u32 user_wait(ViewRig& r, u32 ucl, u32 v, u32 h) {
    r.cpu().a[1] = ucl;
    r.cpu().d[0] = v;
    r.cpu().d[1] = h;
    return r.result(Base::Graphics, lvo::CWait);
}

void user_bump(ViewRig& r, u32 ucl) {
    r.cpu().a[1] = ucl;
    CHECK_EQ(r.call(Base::Graphics, lvo::CBump), ExitReason::Halt);
}

// The CMOVE and CWAIT of graphics/copper.h's users: the call and a CBump.
void add_move(ViewRig& r, u32 ucl, u32 reg, u32 value) {
    CHECK_EQ(user_move(r, ucl, reg, value), 1u);
    user_bump(r, ucl);
}

void add_wait(ViewRig& r, u32 ucl, i32 v, u32 h = 0) {
    CHECK_EQ(user_wait(r, ucl, static_cast<u32>(v), h), 1u);
    user_bump(r, ucl);
}

// A wait for line v and a new colour 0.
void add_colour(ViewRig& r, u32 ucl, i32 v, u32 value) {
    add_wait(r, ucl, v);
    add_move(r, ucl, kColour0, value);
}

void end_list(ViewRig& r, u32 ucl, u32 vp) {
    add_wait(r, ucl, 10000, 255);
    r.put32(vp + ndk::vp_UCopIns, ucl);
}

void user_free(ViewRig& r, u32 block) {
    r.cpu().a[0] = block;
    CHECK_EQ(r.call(Base::Graphics, lvo::FreeCopList), ExitReason::Halt);
}

void free_vport_lists(ViewRig& r, u32 vp) {
    r.cpu().a[0] = vp;
    CHECK_EQ(r.call(Base::Graphics, lvo::FreeVPortCopLists), ExitReason::Halt);
}

// A UCopList in memory of its own, as programs make them: the system frees
// it with the ViewPort's lists.
u32 alloc_ucl(ViewRig& r) {
    return r.exec.alloc_mem(ndk::UCopList_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
}

// Calls VideoControl for one tag and returns the tag as it now stands.
u32 video_control_tag(ViewRig& r, u32 map, u32 tag) {
    r.put32(kUserTags, tag);
    r.put32(kUserTags + 4, 0x1234);
    r.put32(kUserTags + 8, 0);
    r.cpu().a[0] = map;
    r.cpu().a[1] = kUserTags;
    CHECK_EQ(r.result(Base::Graphics, lvo::VideoControl), 0u);
    CHECK_EQ(r.get32(kUserTags + 4), 0x1234u);
    return r.get32(kUserTags);
}

void video_control_set(ViewRig& r, u32 map, u32 tag, u32 data) {
    r.put32(kUserTags, tag);
    r.put32(kUserTags + 4, data);
    r.put32(kUserTags + 8, 0);
    r.cpu().a[0] = map;
    r.cpu().a[1] = kUserTags;
    CHECK_EQ(r.result(Base::Graphics, lvo::VideoControl), 0u);
}

void video_control_get(ViewRig& r, u32 map, u32 tag, u32 set_tag, u32 value) {
    r.put32(kUserTags, tag);
    r.put32(kUserTags + 4, 0);
    r.put32(kUserTags + 8, 0);
    r.cpu().a[0] = map;
    r.cpu().a[1] = kUserTags;
    CHECK_EQ(r.result(Base::Graphics, lvo::VideoControl), 0u);
    CHECK_EQ(r.get32(kUserTags), set_tag);
    CHECK_EQ(r.get32(kUserTags + 4), value);
}

// VideoControl's colour bases move each playfield's colours: playfield 1's
// through BPLAM and playfield 2's through PF2OF.
void video_control_moves_the_playfields_colours() {
    ViewRig r(Chipset::Aga);
    const Shape shape{.height = 10, .modes = kDual, .depth = 2, .bitmap_height = 10,
                      .second_depth = 2, .second_bitmap_height = 10};
    r.add(0, shape);
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    const auto get = [&](u32 tag) {
        r.put32(kUserTags, tag);
        r.put32(kUserTags + 8, 0);
        r.cpu().a[0] = map;
        r.cpu().a[1] = kUserTags;
        CHECK_EQ(r.result(Base::Graphics, lvo::VideoControl), 0u);
        return r.get32(kUserTags + 4);
    };
    CHECK_EQ(get(ndk::VTAG_PF1_BASE_GET), 0u);
    CHECK_EQ(get(ndk::VTAG_PF2_BASE_GET), 8u);

    video_control_set(r, map, ndk::VTAG_PF2_BASE_SET, 16);
    CHECK_EQ(get(ndk::VTAG_PF2_BASE_GET), 16u);
    r.show(1);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x1000), 2u);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0011), 1u);

    video_control_set(r, map, ndk::VTAG_PF1_BASE_SET, 4);
    CHECK_EQ(get(ndk::VTAG_PF1_BASE_GET), 4u);
    r.show(1);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0411), 1u);
}

// The colours the bases pick load and show, those past the first bank too,
// and a colour set later reaches the list shown.
void playfields_show_the_colours_from_their_bases() {
    struct Case {
        u32 depth;
        i32 second_depth;
        u32 first;
        u32 second;
    };
    for (const Case& c : {Case{3, 3, 0, 16}, Case{3, 3, 16, 8}, Case{4, 4, 0, 32},
                          Case{4, 4, 64, 128}, Case{4, -1, 16, 8}, Case{4, -1, 224, 8},
                          Case{6, -1, 64, 8}, Case{8, -1, 255, 8}}) {
        ViewRig r;
        const bool dual = c.second_depth >= 0;
        const Shape shape{.height = 20, .modes = dual ? kDual : 0, .depth = c.depth,
                          .bitmap_height = 20, .second_depth = c.second_depth,
                          .second_bitmap_height = 20, .colours = 256, .first_base = c.first,
                          .second_base = c.second};
        r.add(0, shape);
        const u32 map = r.get32(kVp + ndk::vp_ColorMap);
        video_control_set(r, map, ndk::VTAG_PF1_BASE_SET, c.first);
        video_control_set(r, map, ndk::VTAG_PF2_BASE_SET, c.second);
        r.show(1);
        CHECK_EQ(dual ? r.wrong_dual(0, shape, 0, 20) : r.wrong(0, shape, 0, 20), 0u);

        const u32 entry = (dual ? c.second + 1 : 1) ^ c.first;
        const u32 reg = CustomChips::COLOR00 + entry % 32 * 2;
        const u32 before = list_move_count(r, reg, 0x9A7);
        r.cpu().a[0] = kVp;
        r.cpu().d[0] = entry;
        r.cpu().d[1] = 0x9;
        r.cpu().d[2] = 0xA;
        r.cpu().d[3] = 0x7;
        r.call(Base::Graphics, lvo::SetRGB4);
        CHECK_EQ(list_move_count(r, reg, 0x9A7), before + 2);
        r.run();
        u32 shown = 0;
        for (u32 pixel = 0; pixel < 640 * 20; ++pixel) {
            shown += r.at(pixel % 640, pixel / 640) == rgb4(0x9A7) ? 1 : 0;
        }
        CHECK(shown != 0);
    }
}

// Six planes of extra half bright or hold-and-modify pick from the first
// colours whatever the base: no others load.
void half_bright_loads_no_colours_past_its_own() {
    for (const u32 modes : {0x0080u, 0x0800u}) {
        ViewRig r;
        r.add(0, Shape{.height = 10, .modes = modes, .depth = 6, .bitmap_height = 10,
                       .colours = 256});
        video_control_set(r, r.get32(kVp + ndk::vp_ColorMap), ndk::VTAG_PF1_BASE_SET, 0x80);
        r.show(1);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x8011), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x2C00), 0u);
    }
}

// A ColorMap from before V39 ends before its bases would come.
void an_old_colour_map_has_no_colour_bases() {
    ViewRig r;
    r.add(0, Shape{.height = 10, .modes = kDual, .depth = 2, .bitmap_height = 10,
                   .second_depth = 2, .second_bitmap_height = 10});
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    r.put8(map + ndk::cm_Type, ndk::COLORMAP_TYPE_V1_4);
    r.put32(map + ndk::cm_Bp_0_base, 0x12345678);
    video_control_set(r, map, ndk::VTAG_PF1_BASE_SET, 4);
    video_control_set(r, map, ndk::VTAG_PF2_BASE_SET, 16);
    CHECK_EQ(r.get32(map + ndk::cm_Bp_0_base), 0x12345678u);
    video_control_set(r, map, ndk::VTAG_PF1_BASE_GET, 0x55);
    CHECK_EQ(r.get32(kUserTags + 4), 0u);
    video_control_set(r, map, ndk::VTAG_PF2_BASE_GET, 0x55);
    CHECK_EQ(r.get32(kUserTags + 4), 8u);
    r.show(1);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0011), 1u);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x0C00), 2u);
}

// New bases wait for MakeVPort: ScrollVPort moves the planes alone.
void scrolling_keeps_the_colour_bases_shown() {
    ViewRig r;
    Shape shape{.height = 20, .modes = kDual, .depth = 3, .bitmap_width = 400,
                .bitmap_height = 20, .second_depth = 3, .second_bitmap_width = 400,
                .second_bitmap_height = 20, .colours = 256};
    r.add(0, shape);
    r.show(1);
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    for (const u32 second : {16u, 64u}) {
        video_control_set(r, map, ndk::VTAG_PF1_BASE_SET, 32);
        video_control_set(r, map, ndk::VTAG_PF2_BASE_SET, second);
        shape.rx += 5;
        r.put16(kRasInfo + ndk::ri_RxOffset, static_cast<u32>(shape.rx));
        r.cpu().a[0] = kVp;
        r.call(Base::Graphics, lvo::ScrollVPort);
        r.run();
        CHECK_EQ(r.wrong_dual(0, shape, 0, 20), 0u);
    }
    shape.first_base = 32;
    shape.second_base = 64;
    r.show(1);
    CHECK_EQ(r.wrong_dual(0, shape, 0, 20), 0u);
}

// The colour base tags have the numbers programs are built with: the four
// that ask come before the four that set.
void the_colour_base_tags_have_their_numbers() {
    ViewRig r;
    r.add(0, Shape{.height = 10, .depth = 4, .bitmap_height = 10});
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    const u32 fields[] = {ndk::cm_Bp_0_base, ndk::cm_Bp_1_base, ndk::cm_SpriteBase_Even,
                          ndk::cm_SpriteBase_Odd};
    for (u32 i = 0; i < 4; ++i) {
        const u32 set = 0x8000002A + i;
        video_control_set(r, map, set, 32 + i * 16);
        CHECK_EQ(r.get16(map + fields[i]), 32 + i * 16);
        video_control_get(r, map, 0x80000026 + i, set, 32 + i * 16);
    }
}

// VideoControl's sprite colour bases pick the sprite banks and load the
// colours they reach, as far as the ColorMap holds them.
void video_control_moves_the_sprites_colours() {
    for (const u32 entries : {64u, 32u}) {
        ViewRig r;
        const Shape shape{.height = 10, .depth = 4, .bitmap_height = 10, .colours = entries};
        r.add(0, shape);
        const u32 map = r.get32(kVp + ndk::vp_ColorMap);
        video_control_get(r, map, ndk::VTAG_SPEVEN_BASE_GET, ndk::VTAG_SPEVEN_BASE_SET, 16u);
        video_control_get(r, map, ndk::VTAG_SPODD_BASE_GET, ndk::VTAG_SPODD_BASE_SET, 16u);
        video_control_set(r, map, ndk::VTAG_SPEVEN_BASE_SET, 32);
        video_control_set(r, map, ndk::VTAG_SPODD_BASE_SET, 48);
        video_control_get(r, map, ndk::VTAG_SPEVEN_BASE_GET, ndk::VTAG_SPEVEN_BASE_SET, 32u);
        video_control_get(r, map, ndk::VTAG_SPODD_BASE_GET, ndk::VTAG_SPODD_BASE_SET, 48u);
        r.show(1);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0023), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x0C00), 2u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x0E00), 1u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x2C00), entries == 64 ? 1u : 0u);
        CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x2E00), entries == 64 ? 1u : 0u);
    }
}

// A ColorMap from before V39 ends before its sprite bases would come.
void sprite_colour_bases_need_a_v39_colour_map() {
    ViewRig r;
    r.add(0, Shape{.height = 10, .depth = 4, .bitmap_height = 10});
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    CHECK_EQ(r.get16(map + ndk::cm_Bp_0_base), 0u);
    CHECK_EQ(r.get16(map + ndk::cm_Bp_1_base), 8u);
    CHECK_EQ(r.get16(map + ndk::cm_SpriteBase_Even), 16u);
    CHECK_EQ(r.get16(map + ndk::cm_SpriteBase_Odd), 16u);
    r.put8(map + ndk::cm_Type, ndk::COLORMAP_TYPE_V1_4);
    r.put16(map + ndk::cm_SpriteBase_Even, 0x1234);
    r.put16(map + ndk::cm_SpriteBase_Odd, 0x5678);
    video_control_set(r, map, ndk::VTAG_SPEVEN_BASE_SET, 32);
    video_control_set(r, map, ndk::VTAG_SPODD_BASE_SET, 48);
    CHECK_EQ(r.get16(map + ndk::cm_SpriteBase_Even), 0x1234u);
    CHECK_EQ(r.get16(map + ndk::cm_SpriteBase_Odd), 0x5678u);
    video_control_get(r, map, ndk::VTAG_SPEVEN_BASE_GET, ndk::VTAG_SPEVEN_BASE_SET, 16u);
    video_control_get(r, map, ndk::VTAG_SPODD_BASE_GET, ndk::VTAG_SPODD_BASE_SET, 16u);
    r.show(1);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0011), 1u);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON3, 0x2C00), 0u);
}

// The pointer sprite and other sprites show the colours of the banks their
// bases pick; scrolling keeps the bases shown until MakeVPort.
void sprites_show_the_colours_from_their_bases() {
    constexpr u32 kOddSimple = kData + 0x580;
    constexpr u32 kOddImage = kData + 0x5C0;
    constexpr u32 kPointerSimple = kData + 0x600;
    constexpr u32 kPointerImage = kData + 0x640;
    ViewRig r;
    r.chips.write_word(CustomChips::DMACON, 0x8020);
    const Shape shape{.height = 20, .depth = 7, .bitmap_width = 400, .bitmap_height = 20,
                      .colours = 128};
    r.add(0, shape);
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    const auto make_sprite = [&](u32 simple, u32 image, u32 number, i32 x) {
        r.put16(simple + 4, 2);
        r.put16(simple + 6, 0);
        r.put16(simple + 8, 0);
        r.put16(simple + 10, number);
        r.put32(image, 0);
        r.put32(image + 4, 0x80000000);
        r.put32(image + 8, 0x00010001);
        r.put32(image + 12, 0);
        r.change_sprite(r.vp(0), simple, image);
        r.move_sprite(r.vp(0), simple, x, 5);
    };
    make_sprite(kPointerSimple, kPointerImage, 0, 50);
    make_sprite(kSimple, kImage, 2, 10);
    make_sprite(kOddSimple, kOddImage, 5, 30);
    r.show(1);
    CHECK_EQ(r.at_with_sprites(100, 5), rgb4(ViewRig::colour(0, 17)));
    CHECK_EQ(r.at_with_sprites(130, 6), rgb4(ViewRig::colour(0, 19)));
    CHECK_EQ(r.at_with_sprites(20, 5), rgb4(ViewRig::colour(0, 21)));
    CHECK_EQ(r.at_with_sprites(50, 6), rgb4(ViewRig::colour(0, 23)));
    CHECK_EQ(r.at_with_sprites(60, 5), rgb4(ViewRig::colour(0, 25)));
    CHECK_EQ(r.at_with_sprites(90, 6), rgb4(ViewRig::colour(0, 27)));

    video_control_set(r, map, ndk::VTAG_SPEVEN_BASE_SET, 32);
    video_control_set(r, map, ndk::VTAG_SPODD_BASE_SET, 48);
    r.put16(kRasInfo + ndk::ri_RxOffset, 5);
    r.cpu().a[0] = kVp;
    CHECK_EQ(r.call(Base::Graphics, lvo::ScrollVPort), ExitReason::Halt);
    r.run();
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0011), 1u);
    CHECK_EQ(r.at_with_sprites(100, 5), rgb4(ViewRig::colour(0, 17)));
    CHECK_EQ(r.at_with_sprites(20, 5), rgb4(ViewRig::colour(0, 21)));
    CHECK_EQ(r.at_with_sprites(60, 5), rgb4(ViewRig::colour(0, 25)));

    r.show(1);
    CHECK_EQ(list_move_count(r, CustomChips::BPLCON4, 0x0023), 1u);
    CHECK_EQ(r.at_with_sprites(100, 5), rgb4(ViewRig::colour(0, 33)));
    CHECK_EQ(r.at_with_sprites(130, 6), rgb4(ViewRig::colour(0, 35)));
    CHECK_EQ(r.at_with_sprites(20, 5), rgb4(ViewRig::colour(0, 37)));
    CHECK_EQ(r.at_with_sprites(50, 6), rgb4(ViewRig::colour(0, 39)));
    CHECK_EQ(r.at_with_sprites(60, 5), rgb4(ViewRig::colour(0, 57)));
    CHECK_EQ(r.at_with_sprites(90, 6), rgb4(ViewRig::colour(0, 59)));

    r.cpu().a[0] = kVp;
    r.cpu().d[0] = 37;
    r.cpu().d[1] = 0x9;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x7;
    r.call(Base::Graphics, lvo::SetRGB4);
    CHECK_EQ(list_move_count(r, CustomChips::COLOR00 + (37 % 32) * 2, 0x9A7), 2u);
    r.run();
    CHECK_EQ(r.at_with_sprites(20, 5), rgb4(0x9A7));

    r.cpu().a[0] = kVp;
    r.cpu().d[0] = 57;
    r.cpu().d[1] = 0x12345678;
    r.cpu().d[2] = 0x9ABCDEF0;
    r.cpu().d[3] = 0xFEDCBA98;
    r.call(Base::Graphics, lvo::SetRGB32);
    const u32 odd_reg = CustomChips::COLOR00 + (57 % 32) * 2;
    CHECK_EQ(list_move_count(r, odd_reg, 0x19F), 1u);
    CHECK_EQ(list_move_count(r, odd_reg, 0x2AE), 1u);
    r.run();
    CHECK_EQ(r.at_with_sprites(60, 5), 0x129AFEu);

    // The pen calls show their colour on the ViewPort the map is attached to.
    r.put32(map + ndk::cm_vp, kVp);
    r.cpu().a[0] = map;
    r.cpu().a[1] = 0;
    r.cpu().d[0] = 59;
    r.cpu().d[1] = 0x34343434;
    r.cpu().d[2] = 0x56565656;
    r.cpu().d[3] = 0x78787878;
    r.cpu().d[4] = 0;
    CHECK_EQ(r.result(Base::Graphics, lvo::ObtainPen), 59u);
    const u32 pen_reg = CustomChips::COLOR00 + (59 % 32) * 2;
    CHECK_EQ(list_move_count(r, pen_reg, 0x357), 1u);
    CHECK_EQ(list_move_count(r, pen_reg, 0x468), 1u);
    r.run();
    CHECK_EQ(r.at_with_sprites(90, 6), 0x345678u);
}

// The instructions of the merged list from the first one equal to from on.
std::vector<u32> merged_from(const ViewRig& r, u32 from) {
    std::vector<u32> out;
    for (u32 i = 0; i < 4096 && (out.empty() || out.back() != 0xFFFFFFFE); ++i) {
        const u32 word = r.get32(r.list + i * 4);
        if (word == from || !out.empty()) {
            out.push_back(word);
        }
    }
    return out;
}

constexpr u32 copper_wait(u32 line, u32 h = 0) {
    return (line & 0xFF) << 24 | h << 16 | 0x0001FFFE;
}

constexpr u32 colour_move(u32 value) { return kColour0 << 16 | value; }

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

void a_user_copper_list_is_written_an_instruction_at_a_time() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    const u32 block = user_init(r, kUserUcl, 3);
    CHECK(block != 0);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), block);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), block);
    CHECK_EQ(r.get32(block + ndk::cl_Next), 0u);
    CHECK_EQ(r.get32(block + ndk::cl_CopIns), user_ins(block, 0));
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), user_ins(block, 0));
    CHECK_EQ(r.get16(block + ndk::cl_Count), 0u);
    CHECK_EQ(r.get16(block + ndk::cl_MaxCount), 3u);

    // Until CBump each call writes the same instruction, with the low words
    // of its arguments as they are.
    CHECK_EQ(user_wait(r, kUserUcl, 7, 8), 1u);
    CHECK_EQ(user_move(r, kUserUcl, 0x00DFF180u, 0xABCD1234u), 1u);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 0u);
    CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_OpCode), ndk::COPPER_MOVE);
    CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_DestAddr), 0xF180u);
    CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_DestData), 0x1234u);
    CHECK_EQ(r.get16(user_ins(block, 1) + ndk::ci_DestAddr), 0u);

    user_bump(r, kUserUcl);
    CHECK_EQ(r.get16(block + ndk::cl_Count), 1u);
    CHECK_EQ(r.get32(block + ndk::cl_CopPtr), user_ins(block, 1));
    CHECK_EQ(user_wait(r, kUserUcl, 10000, 255), 1u);
    CHECK_EQ(r.get16(user_ins(block, 1) + ndk::ci_OpCode), ndk::COPPER_WAIT);
    CHECK_EQ(r.get16(user_ins(block, 1) + ndk::ci_VWaitPos), 10000u);
    CHECK_EQ(r.get16(user_ins(block, 1) + ndk::ci_HWaitPos), 255u);
    CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_DestData), 0x1234u);

    CHECK_EQ(r.exec.avail_mem(0), before - user_block_bytes(3));
    user_free(r, block);
    CHECK_EQ(r.exec.avail_mem(0), before);
    // The pointers of the UCopList now name nothing.
    CHECK_EQ(user_move(r, kUserUcl, kColour0, 0), 0u);
    CHECK_EQ(user_wait(r, kUserUcl, 1, 1), 0u);
    user_bump(r, kUserUcl);
    user_free(r, block);
    user_free(r, 0);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

// Programs give CMove and CWait a cleared UCopList without UCopperListInit.
void a_cleared_ucoplist_begins_with_its_first_instruction() {
    for (const bool wait : {false, true}) {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        user_bump(r, kUserUcl);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), 0u);
        CHECK_EQ(r.exec.avail_mem(0), before);

        CHECK_EQ(wait ? user_wait(r, kUserUcl, 5, 7) : user_move(r, kUserUcl, 0x180, 7), 1u);
        const u32 block = r.get32(kUserUcl + ndk::ucl_FirstCopList);
        CHECK(block != 0);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), block);
        CHECK_EQ(r.get16(block + ndk::cl_MaxCount), kNextRoom);
        CHECK_EQ(r.get16(block + ndk::cl_Count), 0u);
        CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_OpCode),
                 wait ? ndk::COPPER_WAIT : ndk::COPPER_MOVE);
        CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_DestData), 7u);
        user_bump(r, kUserUcl);
        add_move(r, kUserUcl, 0x182, 8);
        CHECK_EQ(r.get16(block + ndk::cl_Count), 2u);
        CHECK_EQ(r.exec.avail_mem(0), before - user_block_bytes(kNextRoom));
        user_free(r, block);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
    ViewRig r;
    (void)patch_alloc_zero(r);
    CHECK_EQ(user_move(r, kUserUcl, kColour0, 1), 0u);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), 0u);
}

void a_full_user_block_goes_on_in_the_next() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    const u32 first = user_init(r, kUserUcl, 2);
    add_move(r, kUserUcl, 0x180, 1);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), first);
    add_move(r, kUserUcl, 0x182, 2);
    const u32 second = r.get32(kUserUcl + ndk::ucl_CopList);
    CHECK(second != 0 && second != first);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), first);
    CHECK_EQ(r.get32(first + ndk::cl_Next), second);
    CHECK_EQ(r.get16(first + ndk::cl_Count), 2u);
    CHECK_EQ(r.get16(user_ins(first, 0) + ndk::ci_DestData), 1u);
    CHECK_EQ(r.get16(user_ins(first, 1) + ndk::ci_OpCode), ndk::CPRNXTBUF);
    CHECK_EQ(r.get32(user_ins(first, 1) + ndk::ci_NxtList), second);
    // The last instruction made room for the link.
    CHECK_EQ(r.get16(second + ndk::cl_MaxCount), kNextRoom);
    CHECK_EQ(r.get16(second + ndk::cl_Count), 1u);
    CHECK_EQ(r.get32(second + ndk::cl_CopPtr), user_ins(second, 1));
    CHECK_EQ(r.get16(user_ins(second, 0) + ndk::ci_OpCode), ndk::COPPER_MOVE);
    CHECK_EQ(r.get16(user_ins(second, 0) + ndk::ci_DestAddr), 0x182u);
    CHECK_EQ(r.get16(user_ins(second, 0) + ndk::ci_DestData), 2u);

    for (u32 i = 3; i < 2 + kNextRoom; ++i) {
        add_move(r, kUserUcl, 0x180, i);
    }
    const u32 third = r.get32(kUserUcl + ndk::ucl_CopList);
    CHECK(third != second);
    CHECK_EQ(r.get32(second + ndk::cl_Next), third);
    CHECK_EQ(r.get16(user_ins(third, 0) + ndk::ci_DestData), 1 + kNextRoom);
    CHECK_EQ(r.exec.avail_mem(0),
             before - user_block_bytes(2) - 2 * user_block_bytes(kNextRoom));
    user_free(r, first);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

void a_user_copper_list_begins_again() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    for (const u32 n : {0u, 0x8000u, 0xFFFFu}) {
        CHECK_EQ(user_init(r, kUserUcl, n), 0u);
    }
    CHECK_EQ(user_init(r, 0, 2), 0u);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);

    const u32 first = user_init(r, kUserUcl, 2);
    add_move(r, kUserUcl, kColour0, 1);
    add_move(r, kUserUcl, kColour0, 2);
    // The first block is used again when it has the room, and the blocks
    // after it go.
    for (const u32 n : {2u, 0u, 1u}) {
        CHECK_EQ(user_init(r, kUserUcl, n), first);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), first);
        CHECK_EQ(r.get32(first + ndk::cl_Next), 0u);
        CHECK_EQ(r.get16(first + ndk::cl_Count), 0u);
        CHECK_EQ(r.get32(first + ndk::cl_CopPtr), user_ins(first, 0));
        CHECK_EQ(r.exec.avail_mem(0), before - user_block_bytes(2));
        add_move(r, kUserUcl, kColour0, 3);
    }
    CHECK_EQ(user_init(r, kUserUcl, 0x8000), 0u);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), first);

    const u32 larger = user_init(r, kUserUcl, 40);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), larger);
    CHECK_EQ(r.get32(kUserUcl + ndk::ucl_CopList), larger);
    CHECK_EQ(r.get16(larger + ndk::cl_MaxCount), 40u);
    CHECK_EQ(r.exec.avail_mem(0), before - user_block_bytes(40));
    user_free(r, larger);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

void a_user_copper_list_writes_only_blocks_it_was_given() {
    ViewRig r;
    const u32 before = r.exec.avail_mem(0);
    for (u32 i = 0; i < 0x80; i += 2) {
        r.put16(kScratch + i, 0x5A5A);
    }
    const u32 block = user_init(r, kUserUcl, 4);
    // cl_CopPtr, cl_CopIns and cl_MaxCount are not believed.
    r.put32(block + ndk::cl_CopPtr, kScratch);
    r.put32(block + ndk::cl_CopIns, kScratch);
    r.put16(block + ndk::cl_MaxCount, 0xFFFF);
    add_move(r, kUserUcl, kColour0, 0x11);
    CHECK_EQ(r.get16(user_ins(block, 0) + ndk::ci_DestData), 0x11u);
    for (const u32 count : {4u, 5u, 0xFFFFu}) {
        r.put16(block + ndk::cl_Count, count);
        CHECK_EQ(user_move(r, kUserUcl, kColour0, 0x33), 0u);
        user_bump(r, kUserUcl);
        CHECK_EQ(r.get16(block + ndk::cl_Count), count);
    }
    r.put16(block + ndk::cl_Count, 1);
    CHECK_EQ(r.exec.avail_mem(0), before - user_block_bytes(4));

    // A block that is not one of graphics.library's is left alone.
    r.put32(kUserUcl + ndk::ucl_CopList, kScratch);
    CHECK_EQ(user_move(r, kUserUcl, kColour0, 0x44), 0u);
    CHECK_EQ(user_wait(r, kUserUcl, 1, 2), 0u);
    user_bump(r, kUserUcl);
    user_free(r, kScratch);
    for (u32 i = 0; i < 0x80; i += 2) {
        CHECK_EQ(r.get16(kScratch + i), 0x5A5Au);
    }
    r.put32(kUserUcl + ndk::ucl_CopList, block);

    // Links that loop free every block once.
    for (u32 i = 0; i < 25; ++i) {
        add_move(r, kUserUcl, kColour0, i);
    }
    const u32 second = r.get32(block + ndk::cl_Next);
    const u32 third = r.get32(second + ndk::cl_Next);
    CHECK(second != 0 && third != 0 && r.get32(third + ndk::cl_Next) == 0);
    r.put32(third + ndk::cl_Next, second);
    user_free(r, block);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK(!logged_containing("FreeMem of"));
}

void a_user_copper_list_out_of_memory() {
    {
        ViewRig r;
        const u32 block = user_init(r, kUserUcl, 2);
        add_move(r, kUserUcl, kColour0, 1);
        (void)patch_alloc_zero(r);
        const u32 before = r.exec.avail_mem(0);
        CHECK_EQ(user_init(r, kOtherUcl, 2), 0u);
        CHECK_EQ(r.get32(kOtherUcl + ndk::ucl_FirstCopList), 0u);
        // Without a next block the list keeps what it has and takes no more.
        add_move(r, kUserUcl, kColour0, 2);
        CHECK_EQ(user_move(r, kUserUcl, kColour0, 3), 0u);
        CHECK_EQ(user_wait(r, kUserUcl, 1, 2), 0u);
        user_bump(r, kUserUcl);
        CHECK_EQ(r.get16(block + ndk::cl_Count), 2u);
        CHECK_EQ(r.get16(user_ins(block, 1) + ndk::ci_DestData), 2u);
        // So does one that cannot become larger.
        CHECK_EQ(user_init(r, kUserUcl, 3), 0u);
        CHECK_EQ(r.get32(kUserUcl + ndk::ucl_FirstCopList), block);
        CHECK_EQ(r.exec.avail_mem(0), before);
    }
    // No room in the host's table of blocks, which first holds eight.
    {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        {
            const FailingMemory none(0);
            CHECK_EQ(user_init(r, kUserUcl, 2), 0u);
        }
        CHECK_EQ(r.exec.avail_mem(0), before);
        for (u32 i = 0; i < 8; ++i) {
            CHECK(user_init(r, kOtherUcl + i * ndk::UCopList_SIZEOF, 1) != 0);
        }
        const u32 full = r.exec.avail_mem(0);
        {
            const FailingMemory none(0);
            add_move(r, kOtherUcl, kColour0, 1);
        }
        CHECK_EQ(user_move(r, kOtherUcl, kColour0, 2), 0u);
        CHECK_EQ(r.exec.avail_mem(0), full);
    }
}

// Patched AllocMem and FreeMem that free the list being worked on.
void user_copper_lists_survive_patched_memory_calls() {
    for (const bool bump : {false, true}) {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        const u32 first = user_init(r, kUserUcl, 1);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::AllocMem, lvo::FreeCopList, first);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        if (bump) {
            user_bump(r, kUserUcl);
        } else {
            const u32 larger = user_init(r, kUserUcl, 3);
            CHECK(larger != 0);
            user_free(r, larger);
        }
        CHECK_EQ(r.get16(0x1A80), 1u);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK(!logged_containing("FreeMem of"));
    }
    for (const bool through_vp : {false, true}) {
        ViewRig r;
        const u32 before = r.exec.avail_mem(0);
        const u32 ucl = alloc_ucl(r);
        const u32 first = user_init(r, ucl, 1);
        user_bump(r, ucl);
        r.put32(kListVp + ndk::vp_UCopIns, ucl);
        const u32 unpatched = r.exec.avail_mem(0);
        patch_exec(r, exec_lvo::FreeMem,
                   through_vp ? lvo::FreeVPortCopLists : lvo::FreeCopList,
                   through_vp ? kListVp : first);
        const u32 stub = unpatched - r.exec.avail_mem(0);
        free_vport_lists(r, kListVp);
        CHECK_EQ(r.get16(0x1A80), 1u);
        CHECK_EQ(r.exec.avail_mem(0), before - stub);
        CHECK(!logged_containing("FreeMem of"));
    }
}

void a_viewports_lists_are_freed_with_the_ucoplist() {
    ViewRig r;
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    const u32 before = r.exec.avail_mem(0);
    CHECK_EQ(r.make(0), 0u);
    const u32 dsp = r.get32(kVp + ndk::vp_DspIns);
    CHECK(r.exec.avail_mem(0) < before);
    user_free(r, dsp);
    CHECK_EQ(r.exec.avail_mem(0), before);
    // The ViewPort still names the list that went.
    free_vport_lists(r, kVp);
    CHECK_EQ(r.get32(kVp + ndk::vp_DspIns), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);

    CHECK_EQ(r.make(0), 0u);
    const u32 ucl = alloc_ucl(r);
    CHECK(user_init(r, ucl, 2) != 0);
    add_colour(r, ucl, 1, 0xF00);
    end_list(r, ucl, kVp);
    free_vport_lists(r, kVp);
    CHECK_EQ(r.get32(kVp + ndk::vp_DspIns), 0u);
    CHECK_EQ(r.get32(kVp + ndk::vp_UCopIns), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);

    // A UCopIns that names no list of graphics.library's is only cleared.
    const u32 memory = alloc_ucl(r);
    r.put32(kVp + ndk::vp_UCopIns, memory);
    r.put32(memory + ndk::ucl_FirstCopList, kScratch);
    const u32 held = r.exec.avail_mem(0);
    free_vport_lists(r, kVp);
    CHECK_EQ(r.get32(kVp + ndk::vp_UCopIns), 0u);
    CHECK_EQ(r.exec.avail_mem(0), held);
    CHECK(!logged_containing("FreeMem of"));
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
    const u32 head = user_init(r, kUserUcl, 2);
    add_move(r, kUserUcl, kColour0, 1);
    add_move(r, kUserUcl, kColour0, 2);
    r.put32(kListVp + ndk::vp_UCopIns, kUserUcl);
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
    CHECK_EQ(user_move(r, kUserUcl, kColour0, 2), 0u);
    user_bump(r, kUserUcl);
    user_free(r, head);
    free_vport_lists(r, kListVp);
    CHECK_EQ(r.get32(kListVp + ndk::vp_UCopIns), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);
    CHECK(!logged_containing("FreeMem of"));
}

constexpr Shape kNarrow{.width = 64, .height = 100, .depth = 5, .bitmap_width = 64,
                        .bitmap_height = 100};

void user_copper_lists_merge_into_an_own_view() {
    ViewRig r;
    r.add(0, kNarrow);
    CHECK(user_init(r, kUserUcl, 4) != 0);
    // The ViewPort's palette loads over what comes before the first wait.
    add_move(r, kUserUcl, kColour0, 0x00F);
    add_wait(r, kUserUcl, 10);
    add_wait(r, kUserUcl, 10);
    add_move(r, kUserUcl, kColour0, 0x0F0);
    add_wait(r, kUserUcl, 20, 101);
    add_move(r, kUserUcl, kColour0, 0xF00);
    add_colour(r, kUserUcl, 100, 0xFF0);
    // The beam is past this line already.
    add_colour(r, kUserUcl, 50, 0x0FF);
    end_list(r, kUserUcl, kVp);
    add_colour(r, kUserUcl, 110, 0xFFF);
    r.show(1);
    const u32 background = rgb4(ViewRig::colour(0, 0));
    CHECK_EQ(r.at(400, 9), background);
    CHECK_EQ(r.at(400, 10), rgb4(0x0F0));
    CHECK_EQ(r.at(400, 21), rgb4(0xF00));
    CHECK_EQ(r.at(400, 99), rgb4(0xF00));
    CHECK_EQ(r.at(400, 101), rgb4(0x0FF));
    CHECK_EQ(r.at(400, 120), rgb4(0x0FF));

    const u32 planes_off = u32{CustomChips::BPLCON0} << 16 | 0x0200;
    const std::vector<u32> want{
        copper_wait(44),    u32{CustomChips::BPLCON0} << 16 | 0x5200,
        copper_wait(54),    colour_move(0x0F0),
        copper_wait(64, 100), colour_move(0xF00),
        copper_wait(144),   planes_off,
        colour_move(0xFF0), colour_move(0x0FF),
        0xFFFFFFFE};
    CHECK(merged_from(r, copper_wait(44)) == want);

    // SetRGB4 still finds its instruction in the merged list.
    r.cpu().a[0] = kVp;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0x3;
    r.cpu().d[2] = 0x9;
    r.cpu().d[3] = 0xF;
    CHECK_EQ(r.call(Base::Graphics, lvo::SetRGB4), ExitReason::Halt);
    r.run();
    CHECK_EQ(r.at(400, 9), rgb4(0x39F));
    CHECK_EQ(r.at(400, 10), rgb4(0x0F0));
}

// A program's move to the mark register is neutral in the merged list.
void a_user_move_to_the_mark_register_gets_zero() {
    ViewRig r;
    r.add(0, kNarrow);
    CHECK(user_init(r, kUserUcl, 4) != 0);
    add_move(r, kUserUcl, kFieldMark, 0x1234);
    add_wait(r, kUserUcl, 5);
    add_move(r, kUserUcl, kFieldMark, 0xABCD);
    end_list(r, kUserUcl, kVp);
    r.show(1);
    CHECK_EQ(list_move_count(r, kFieldMark, 0), 2u);
    CHECK_EQ(list_move_count(r, kFieldMark, 0x1234), 0u);
    CHECK_EQ(list_move_count(r, kFieldMark, 0xABCD), 0u);
}

// The first row a wait for v is seen on, from the shown display's top.
i32 first_row_of(const Shape& shape, i32 v) {
    ViewRig r;
    r.add(0, shape);
    CHECK(user_init(r, kUserUcl, 8) != 0);
    add_colour(r, kUserUcl, v, 0x0F0);
    end_list(r, kUserUcl, kVp);
    r.show(1);
    for (i32 line = 0; line < 256; ++line) {
        if (r.at(600, static_cast<u32>(line)) == rgb4(0x0F0)) {
            return line;
        }
    }
    return -1;
}

void user_copper_waits_count_from_the_viewports_top() {
    CHECK_EQ(first_row_of(kNarrow, 0), 0);
    CHECK_EQ(first_row_of(kNarrow, 1), 1);
    CHECK_EQ(first_row_of(kNarrow, 210), 210);
    CHECK_EQ(first_row_of(kNarrow, 211), 211);
    CHECK_EQ(first_row_of(kNarrow, 212), 212);
    CHECK_EQ(first_row_of(kNarrow, 255), 255);
    Shape lower = kNarrow;
    lower.dy = 20;
    CHECK_EQ(first_row_of(lower, 5), 25);
    // The registers load two lines above the ViewPort.
    CHECK_EQ(first_row_of(lower, -2), 18);
    CHECK_EQ(first_row_of(lower, -3), -1);
    // A line holds two rows of a laced ViewPort.
    Shape laced = kNarrow;
    laced.modes = kLace;
    CHECK_EQ(first_row_of(laced, 0), 0);
    CHECK_EQ(first_row_of(laced, 9), 5);
    CHECK_EQ(first_row_of(laced, 10), 5);
    CHECK_EQ(first_row_of(laced, 11), 6);
}

void a_user_copper_wait_below_the_frame_waits_for_its_last_line() {
    ViewRig r;
    r.add(0, kNarrow);
    CHECK(user_init(r, kUserUcl, 8) != 0);
    add_colour(r, kUserUcl, 9999, 0x0F0);
    end_list(r, kUserUcl, kVp);
    r.show(1);
    const std::vector<u32> want{0xFFDFFFFE, copper_wait(311), colour_move(0x0F0), 0xFFFFFFFE};
    CHECK(merged_from(r, 0xFFDFFFFE) == want);
}

void video_control_tracks_user_clip() {
    ViewRig r;
    r.add(0, kNarrow);
    const u32 map = r.get32(kVp + ndk::vp_ColorMap);
    CHECK_EQ(ndk::VTAG_USERCLIP_GET, 0x80000023u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_GET), 0x80000025u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_SET), 0x80000024u);
    CHECK_EQ(r.get8(map + ndk::cm_Flags), 0x20u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_GET), 0x80000024u);
    CHECK_EQ(video_control_tag(r, map, ndk::VTAG_USERCLIP_CLR), 0x80000025u);
    CHECK_EQ(r.get8(map + ndk::cm_Flags), 0u);
    CHECK_EQ(video_control_tag(r, 0, ndk::VTAG_USERCLIP_GET), 0x80000025u);
}

void a_user_copper_list_goes_on_below_unless_clipped() {
    for (const bool clip : {false, true}) {
        ViewRig r;
        Shape below = kNarrow;
        below.dy = 110;
        r.add(0, kNarrow);
        r.add(1, below);
        CHECK(user_init(r, kUserUcl, 8) != 0);
        add_colour(r, kUserUcl, 99, 0x00F);
        add_colour(r, kUserUcl, 100, 0x0F0);
        add_colour(r, kUserUcl, 130, 0xF00);
        end_list(r, kUserUcl, kVp);
        if (clip) {
            (void)video_control_tag(r, r.get32(kVp + ndk::vp_ColorMap), ndk::VTAG_USERCLIP_SET);
        }
        r.show(2);
        CHECK_EQ(r.at(400, 99), rgb4(0x00F));
        CHECK_EQ(r.at(400, 102), rgb4(clip ? 0x00F : 0x0F0));
        // The palette of the ViewPort below loads in between.
        CHECK_EQ(r.at(400, 112), rgb4(ViewRig::colour(1, 0)));
        CHECK_EQ(r.at(400, 135), clip ? rgb4(ViewRig::colour(1, 0)) : rgb4(0xF00));
    }
}

void the_user_copper_lists_of_two_viewports_interleave() {
    ViewRig r;
    Shape below = kNarrow;
    below.dy = 110;
    r.add(0, kNarrow);
    r.add(1, below);
    CHECK(user_init(r, kUserUcl, 8) != 0);
    add_colour(r, kUserUcl, 120, 0x00F);
    add_colour(r, kUserUcl, 140, 0x0F0);
    end_list(r, kUserUcl, kVp);
    CHECK(user_init(r, kOtherUcl, 8) != 0);
    add_colour(r, kOtherUcl, 20, 0xF00);
    add_colour(r, kOtherUcl, 40, 0xFF0);
    end_list(r, kOtherUcl, r.vp(1));
    r.show(2);
    CHECK_EQ(r.at(400, 125), rgb4(0x00F));
    CHECK_EQ(r.at(400, 135), rgb4(0xF00));
    CHECK_EQ(r.at(400, 145), rgb4(0x0F0));
    CHECK_EQ(r.at(400, 155), rgb4(0xFF0));
}

void bad_user_copper_lists_show_what_is_good_of_them() {
    ViewRig r;
    r.add(0, kNarrow);
    const u32 background = rgb4(ViewRig::colour(0, 0));
    for (const u32 bogus : {kUserTags, 0xFFFFFFF0u, 1u}) {
        r.put32(kVp + ndk::vp_UCopIns, bogus);
        r.show(1);
        CHECK_EQ(r.at(400, 50), background);
    }

    const u32 block = user_init(r, kUserUcl, 3);
    add_colour(r, kUserUcl, 10, 0x00F);
    r.put32(kVp + ndk::vp_UCopIns, kUserUcl);
    // The count is not believed past the block's room; what lies there is
    // no instruction.
    r.put16(block + ndk::cl_Count, 0xFFFF);
    r.put16(user_ins(block, 2) + ndk::ci_OpCode, ndk::COPPER_MOVE | ndk::CPR_NT_LOF);
    r.put16(user_ins(block, 2) + ndk::ci_DestAddr, kColour0);
    r.put16(user_ins(block, 2) + ndk::ci_DestData, 0xFFF);
    r.show(1);
    CHECK_EQ(r.at(400, 50), rgb4(0x00F));
    // Links to a block of its own and to one it does not know.
    for (const u32 link : {block, kUserTags, 0xFFFFFFF0u}) {
        r.put16(user_ins(block, 2) + ndk::ci_OpCode, ndk::CPRNXTBUF);
        r.put32(user_ins(block, 2) + ndk::ci_NxtList, link);
        r.show(1);
        CHECK_EQ(r.at(400, 5), background);
        CHECK_EQ(r.at(400, 50), rgb4(0x00F));
    }
}

void a_screens_copper_list_shows_screens_and_user_moves() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 60, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 60};
    r.add(0, shape);
    CHECK(user_init(r, kUserUcl, 8) != 0);
    add_colour(r, kUserUcl, 50, 0xF00);
    end_list(r, kUserUcl, r.vp(0));
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 60}));
    CHECK(r.graphics.show_screens(parts));
    const u32 list = r.graphics.system_cop2_list();
    CHECK(list != 0 && list != r.graphics.system_view_list());
    r.list = list;
    r.run();
    const u32 background = rgb4(ViewRig::colour(0, 0));
    CHECK_EQ(r.at(400, 49), background);
    CHECK_EQ(r.at(400, 50), rgb4(0xF00));
    // SetRGB4 updates the screens' list too.
    r.cpu().a[0] = r.vp(0);
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = 0xF;
    r.call(Base::Graphics, lvo::SetRGB4);
    r.run();
    CHECK_EQ(r.at(400, 49), rgb4(0x00F));
    CHECK_EQ(r.at(400, 50), rgb4(0xF00));
    r.graphics.drop_screens_list();
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    free_vport_lists(r, r.vp(0));
}

void a_screens_copper_list_shows_two_screens_and_moves_one() {
    ViewRig r;
    Shape top{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64, .bitmap_height = 50};
    Shape below = top;
    below.dy = 100;
    r.add(0, top);
    r.add(1, below);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(1), 0x2C + 100, 50}));
    CHECK(r.graphics.show_screens(parts));
    r.list = r.graphics.system_cop2_list();
    r.run();
    CHECK_EQ(r.wrong(0, top, 0, 50), 0u);
    CHECK_EQ(r.wrong(1, below, 0, 50), 0u);

    r.put16(r.vp(1) + ndk::vp_DyOffset, 120);
    parts[1].top = 0x2C + 120;
    CHECK(r.graphics.show_screens(parts));
    r.list = r.graphics.system_cop2_list();
    r.run();
    below.dy = 120;
    CHECK_EQ(r.wrong(0, top, 0, 50), 0u);
    CHECK_EQ(r.wrong(1, below, 0, 50), 0u);
    for (u32 i = 0; i < 2; ++i) {
        free_vport_lists(r, r.vp(i));
    }
}

// The old list is freed only once the copper has been given the new one.
void a_replaced_screens_list_outlives_the_switch() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    r.add(0, shape);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    CHECK(r.graphics.show_screens(parts));
    struct Seen {
        ViewRig& r;
        u32 free = 0;
        u32 list = 0;
    } seen{r};
    const u32 old = r.graphics.system_cop2_list();
    r.graphics.set_view_loaded(
        [](void* ctx, u32) {
            Seen& s = *static_cast<Seen*>(ctx);
            s.free = s.r.exec.free_bytes();
            s.list = s.r.graphics.system_cop2_list();
        },
        &seen);
    CHECK(r.graphics.show_screens(parts));
    CHECK(seen.list != 0 && seen.list != old);
    CHECK(seen.free < r.exec.free_bytes());
    r.graphics.drop_screens_list();
    CHECK_EQ(seen.list, r.graphics.system_view_list());
    CHECK(seen.free < r.exec.free_bytes());
    free_vport_lists(r, r.vp(0));
}

void screens_copper_refusals_keep_the_old_list() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    r.add(0, shape);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    CHECK(r.graphics.show_screens(parts));
    const u32 old = r.graphics.system_cop2_list();
    r.list = old;
    r.run();
    CHECK_EQ(r.wrong(0, shape, 0, 50), 0u);

    // A plane outside chip memory refuses the part, leaving the old list.
    const u32 plane = r.get32(kBitMap + ndk::bm_Planes);
    r.put32(kBitMap + ndk::bm_Planes, m68k::kChipBytes);
    CHECK(!r.graphics.show_screens(parts));
    CHECK_EQ(r.graphics.system_cop2_list(), old);
    r.run();
    CHECK_EQ(r.wrong(0, shape, 0, 50), 0u);
    r.put32(kBitMap + ndk::bm_Planes, plane);
    r.graphics.drop_screens_list();
    free_vport_lists(r, r.vp(0));
}

void a_merged_list_over_32767_instructions_fails() {
    ViewRig r;
    r.add(0, kNarrow);
    const u32 first = user_init(r, kUserUcl, 32767);
    CHECK(first != 0);
    r.put16(first + ndk::cl_Count, 32767);
    r.put32(kVp + ndk::vp_UCopIns, kUserUcl);
    CHECK_EQ(r.make(0), 0u);
    CHECK_EQ(r.merge(), 1u);
    CHECK_EQ(r.get32(kView + ndk::v_LOFCprList), 0u);
    r.put16(first + ndk::cl_Count, 1000);
    CHECK_EQ(r.merge(), 0u);
    {
        const FailingMemory none(0);
        CHECK_EQ(r.merge(), 1u);
    }
    CHECK_EQ(r.merge(), 0u);
}

// LOFlist always names the system's end while the system has the display,
// even when the screens have a list of their own.
void lof_list_names_the_systems_end_with_screens() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    r.add(0, shape);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    const u32 base = r.base(Base::Graphics);
    CHECK(!r.graphics.program_list_shown());
    CHECK(r.graphics.show_screens(parts));
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK_EQ(r.get32(base + 50), r.graphics.system_view_list());
    constexpr u32 kProgramList = kData + 0x2800;
    r.put32(base + 50, kProgramList);
    CHECK(r.graphics.program_list_shown());
    r.graphics.show_system_view();
    CHECK_EQ(r.get32(base + 50), r.graphics.system_view_list());
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK(!r.graphics.program_list_shown());
    r.graphics.drop_screens_list();
    free_vport_lists(r, r.vp(0));
}

// A LOFlist value that is no list's address in chip memory is no program's
// list, so a new screens' list still reaches the copper.
void a_lof_list_that_names_no_list_is_ignored() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    r.add(0, shape);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    const u32 base = r.base(Base::Graphics);
    CHECK(r.graphics.show_screens(parts));
    CHECK_EQ(r.graphics.list_named_by(r.graphics.system_view_list()),
             r.graphics.system_cop2_list());
    for (const u32 list : {0u, kData + 0x2801, 0xDFF000u, 0x01000000u, 0xFFFFFFFEu}) {
        r.put32(base + 50, list);
        CHECK_EQ(r.graphics.list_named_by(list), 0u);
        CHECK(!r.graphics.program_list_shown());
        const u32 loads = r.loads;
        CHECK(r.graphics.show_screens(parts));
        CHECK_EQ(r.loads, loads + 1);
    }
    CHECK_EQ(r.graphics.list_named_by(kData + 0x2800), kData + 0x2800);
    r.graphics.drop_screens_list();
    free_vport_lists(r, r.vp(0));
}

// made_list names the screens' list and the View list shown, and no other.
void made_list_names_the_lists_graphics_shows() {
    ViewRig screens;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    screens.add(0, shape);
    CHECK(!screens.graphics.made_list(screens.graphics.system_cop2_list()));
    CHECK(!screens.graphics.made_list(screens.graphics.system_copper_list()));
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{screens.vp(0), 0x2C, 50}));
    CHECK(screens.graphics.show_screens(parts));
    const u32 screens_list = screens.graphics.system_cop2_list();
    CHECK(screens.graphics.made_list(screens_list));
    CHECK(!screens.graphics.made_list(screens_list + 4));
    screens.graphics.drop_screens_list();
    CHECK(!screens.graphics.made_list(screens_list));
    free_vport_lists(screens, screens.vp(0));

    ViewRig view;
    view.add(0, shape);
    view.show(1);
    const u32 shown = view.list;
    CHECK(view.graphics.made_list(shown));
    CHECK(!view.graphics.made_list(view.graphics.system_copper_list()));
    view.graphics.show_system_view();
    CHECK(!view.graphics.made_list(shown));
}

// LoadView copies the View's modes, and 0 when the system's display is shown.
void load_view_writes_the_views_modes() {
    ViewRig r;
    const u32 base = r.base(Base::Graphics);
    CHECK_EQ(r.get16(base + 158), 0u);
    const Shape shape{.height = 20, .modes = kLace, .depth = 2, .bitmap_height = 20};
    r.add(0, shape);
    r.put16(kView + ndk::v_Modes, kHires | kLace);
    r.show(1);
    CHECK_EQ(r.get16(base + 158), kHires | kLace);
    r.load(r.result(Base::Intuition, intuition_lvo::ViewAddress));
    CHECK_EQ(r.get16(base + 158), 0u);
    r.load(kView);
    CHECK_EQ(r.get16(base + 158), kHires | kLace);
    r.load(0);
    CHECK_EQ(r.get16(base + 158), 0u);
    r.load(kView);
    r.graphics.show_system_view();
    CHECK_EQ(r.get16(base + 158), 0u);
}

// LoadView leaves SHFlist alone for a View without a SHFCprList and writes
// the short list's start for one that has it.
void a_view_without_shf_cpr_list_leaves_shf_list() {
    ViewRig r;
    const u32 base = r.base(Base::Graphics);
    CHECK_EQ(r.get32(base + 54), r.graphics.system_view_list());
    constexpr u32 kSentinel = 0x12345678;
    r.put32(base + 54, kSentinel);
    r.add(0, Shape{.height = 10, .bitmap_height = 10});
    r.show(1);
    CHECK_EQ(r.get32(base + 54), kSentinel);
    const u32 lof = r.get32(kView + ndk::v_LOFCprList);
    CHECK(lof != 0);
    r.put32(kView + ndk::v_SHFCprList, lof);
    r.load(kView);
    CHECK_EQ(r.get32(base + 54), r.list);
    constexpr u32 kOtherCpr = kData + 0x2800;
    constexpr u32 kOtherStart = 0x12340;
    r.put32(kOtherCpr + ndk::crl_start, kOtherStart);
    r.put32(kView + ndk::v_SHFCprList, kOtherCpr);
    r.load(kView);
    CHECK_EQ(r.get32(base + 54), kOtherStart);
    r.put32(base + 54, kSentinel);
    r.put32(kView + ndk::v_SHFCprList, 0);
    r.load(kView);
    CHECK_EQ(r.get32(base + 54), kSentinel);
}

// A new screens list does not take the display from a program's LOFlist.
void screens_list_leaves_a_program_list_in_lof_list() {
    ViewRig r;
    const Shape shape{.width = 64, .height = 50, .depth = 2, .bitmap_width = 64,
                      .bitmap_height = 50};
    r.add(0, shape);
    NothrowArray<Graphics::ScreenPart> parts;
    CHECK(parts.push_back(Graphics::ScreenPart{r.vp(0), 0x2C, 50}));
    const u32 base = r.base(Base::Graphics);
    constexpr u32 kProgramList = kData + 0x2800;
    r.put32(base + 50, kProgramList);
    CHECK(r.graphics.program_list_shown());
    const u32 loads = r.loads;
    CHECK(r.graphics.show_screens(parts));
    CHECK_EQ(r.loads, loads);
    CHECK_EQ(r.get32(base + 50), kProgramList);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    r.graphics.drop_screens_list();
    CHECK_EQ(r.loads, loads);
    CHECK_EQ(r.get32(base + 50), kProgramList);

    r.put32(base + 50, r.graphics.system_view_list());
    CHECK(!r.graphics.program_list_shown());
    CHECK(r.graphics.show_screens(parts));
    CHECK_EQ(r.loads, loads + 1);
    CHECK_EQ(r.get32(base + 50), r.graphics.system_view_list());
    r.graphics.drop_screens_list();
    CHECK_EQ(r.loads, loads + 2);
    free_vport_lists(r, r.vp(0));
}

// A list a program wrote into LOFlist goes when the program that holds its
// memory ends, and stays when another program ends.
void an_ended_program_gives_back_the_list_it_holds() {
    ViewRig r;
    constexpr u32 kTask = kData + 0x800;
    constexpr u32 kOtherTask = kData + 0x900;
    constexpr u32 kOtherStack = kData + 0x2800;
    const u32 base = r.base(Base::Graphics);
    r.put8(kTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.exec.set_this_task(kTask);
    r.put32(kCall - 8, 0x808);
    r.put32(kCall - 4, 0);
    CHECK(r.exec.begin_program(kTask, (kCall - 4) >> 2, true) != 0);
    for (u32 i = 0; i < ndk::TC_SIZE; ++i) {
        r.put8(kOtherTask + i, 0);
    }
    r.put8(kOtherTask + ndk::LN_TYPE, ndk::NT_TASK);
    r.put32(kOtherTask + ndk::TC_SIGALLOC, 0xFFFF);
    r.put32(kOtherTask + ndk::TC_SPLOWER, kOtherStack - 0x1000);
    r.put32(kOtherTask + ndk::TC_SPUPPER, kOtherStack);
    r.put32(kOtherTask + ndk::TC_SPREG, kOtherStack);
    r.cpu().a[1] = kOtherTask;
    r.cpu().a[2] = 0;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.call(Base::Exec, exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kOtherTask);
    constexpr u32 kOtherCode = 0x2000;
    r.put32(kOtherCode - 4, 0x800);
    r.put32(kOtherCode, 0);
    CHECK(r.exec.begin_program(kOtherTask, kOtherCode >> 2, true) != 0);

    constexpr u32 kProgramList = 0x1800;
    r.put32(base + 50, kProgramList);
    CHECK(r.graphics.program_list_shown());
    const i32 other_slot = r.exec.scheduler().find(kOtherTask);
    CHECK(other_slot > 0);
    r.exec.request_rescue(Rescue::End, static_cast<u32>(other_slot), kOtherTask);
    r.exec.run_rescue();
    CHECK(r.exec.scheduler().find(kOtherTask) < 0);
    CHECK_EQ(r.get32(base + 50), kProgramList);
    CHECK(r.graphics.program_list_shown());

    r.put16(0x1000, 0x60FE);
    r.jit.flush();
    r.exec.request_rescue(Rescue::End, 0, kTask);
    r.cpu().pc = 0x1000;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.jit.run(100), ExitReason::Stopped);
    CHECK_EQ(r.get32(base + 50), r.graphics.system_view_list());
    CHECK(!r.graphics.program_list_shown());
    r.exec.end_program(kTask);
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
    a_laced_viewport_shows_both_rows();
    an_interleaved_bitmap_uses_its_whole_row_stride();
    a_viewport_that_is_not_laced_has_no_marks();
    a_dual_playfield_viewport_has_both_playfields();
    dual_playfields_show_both_bitmaps();
    a_hires_dual_playfield_has_a_wider_fetch();
    dual_playfields_scroll_by_any_two_offsets();
    dual_playfields_open_with_the_first_pixels();
    a_viewport_scrolls_in_the_list_shown();
    scrolling_a_viewport_without_a_list_does_nothing();
    a_laced_dual_playfield_shows_both_rows();
    dual_playfield_depth_pairs_are_refused();
    dual_modes_without_a_second_bitmap_are_single();
    video_control_moves_the_playfields_colours();
    playfields_show_the_colours_from_their_bases();
    half_bright_loads_no_colours_past_its_own();
    an_old_colour_map_has_no_colour_bases();
    scrolling_keeps_the_colour_bases_shown();
    the_colour_base_tags_have_their_numbers();
    video_control_moves_the_sprites_colours();
    sprite_colour_bases_need_a_v39_colour_map();
    sprites_show_the_colours_from_their_bases();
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
    a_user_copper_list_is_written_an_instruction_at_a_time();
    a_cleared_ucoplist_begins_with_its_first_instruction();
    a_full_user_block_goes_on_in_the_next();
    a_user_copper_list_begins_again();
    a_user_copper_list_writes_only_blocks_it_was_given();
    a_user_copper_list_out_of_memory();
    user_copper_lists_survive_patched_memory_calls();
    a_viewports_lists_are_freed_with_the_ucoplist();
    an_ended_program_drops_user_lists();
    user_copper_lists_merge_into_an_own_view();
    a_user_move_to_the_mark_register_gets_zero();
    user_copper_waits_count_from_the_viewports_top();
    a_user_copper_wait_below_the_frame_waits_for_its_last_line();
    video_control_tracks_user_clip();
    a_user_copper_list_goes_on_below_unless_clipped();
    the_user_copper_lists_of_two_viewports_interleave();
    bad_user_copper_lists_show_what_is_good_of_them();
    a_screens_copper_list_shows_screens_and_user_moves();
    a_screens_copper_list_shows_two_screens_and_moves_one();
    a_replaced_screens_list_outlives_the_switch();
    screens_copper_refusals_keep_the_old_list();
    a_merged_list_over_32767_instructions_fails();
    lof_list_names_the_systems_end_with_screens();
    a_lof_list_that_names_no_list_is_ignored();
    made_list_names_the_lists_graphics_shows();
    load_view_writes_the_views_modes();
    a_view_without_shf_cpr_list_leaves_shf_list();
    screens_list_leaves_a_program_list_in_lof_list();
    an_ended_program_gives_back_the_list_it_holds();
    return check::finish("test_graphics_views");
}
