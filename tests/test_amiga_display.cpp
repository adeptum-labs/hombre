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

#include "amiga_display.hpp"
#include "check.hpp"
#include "framebuffer.hpp"
#include "hardware/copper.hpp"
#include "pointer_image.hpp"
#include "read_trap.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

using namespace hombre;
using hombre::m68k::CpuState;
using hombre::m68k::GuestMemory;
using hombre::m68k::Machine;

namespace {

constexpr u8 kGuardByte = 0xAA;
constexpr usize kGuard = 64;
constexpr u32 kBgrx = kFramebufferBgrx8;
constexpr u32 kBorder = 0xAAAAAA;

constexpr u32 kScreen = 0x0800;
constexpr u32 kColourMap = 0x1000;
constexpr u32 kColourTable = 0x1100;
constexpr u32 kLowColourTable = 0x1400;
constexpr u32 kPlaneBase = 0x2000;
constexpr u32 kScreenWidth = 640;
constexpr u32 kScreenHeight = 400;
constexpr u32 kBytesPerRow = kScreenWidth / 8;
constexpr u32 kPlanes = 2;
constexpr u32 kPlaneBytes = kBytesPerRow * kScreenHeight;
constexpr u32 kPlanesBytes = kPlanes * kPlaneBytes;
constexpr u32 kMemoryBytes = 1 << 19;
constexpr u32 kScreen2 = 0x0C00;
constexpr u32 kPlanes2 = 0x20000;
constexpr u32 kOtherColourMap = 0x1800;
constexpr u32 kOtherColourTable = 0x1900;
constexpr u32 kSecondArea = 0x41000;

// Pixel memory on the heap with guard bytes before and after it, so that a
// write outside the buffer shows up in the guards (and in ASan).
class Screen {
public:
    Screen(u32 width, u32 height, u32 pitch_bytes, u32 format)
        : width_(width),
          height_(height),
          pitch_(pitch_bytes),
          size_(static_cast<usize>(pitch_bytes) * height),
          format_(format),
          memory_(kGuard + size_ + kGuard, kGuardByte) {
        // The pixel area itself starts out as a recognisable pattern.
        std::memset(base(), 0x11, size_);
    }

    u8* base() { return memory_.data() + kGuard; }
    Framebuffer framebuffer() { return Framebuffer(base(), width_, height_, pitch_, format_); }

    // The four bytes of one pixel, little endian: byte 0 is the lowest.
    u32 pixel(u32 x, u32 y) {
        u32 value;
        std::memcpy(&value, base() + static_cast<usize>(y) * pitch_ + static_cast<usize>(x) * 4, 4);
        return value;
    }

    bool guards_intact() const {
        for (usize i = 0; i < kGuard; ++i) {
            if (memory_[i] != kGuardByte || memory_[kGuard + size_ + i] != kGuardByte) {
                return false;
            }
        }
        return true;
    }

    std::vector<u8> snapshot() const {
        return std::vector<u8>(memory_.begin() + kGuard, memory_.begin() + kGuard + size_);
    }

    // Sets the bytes of the pixels of a rectangle, as another's drawing over
    // the screen would.
    void fill_inside(u32 left, u32 top, u32 width, u32 height, u8 byte) {
        for (u32 y = top; y < top + height && y < height_; ++y) {
            const u32 right = left + width < width_ ? left + width : width_;
            if (left < right) {
                std::memset(base() + static_cast<usize>(y) * pitch_ + left * 4, byte,
                            (right - left) * 4);
            }
        }
    }

private:
    u32 width_, height_, pitch_;
    usize size_;
    u32 format_;
    std::vector<u8> memory_;
};

// Guest memory holding a Screen, its BitMap, a ColorMap and the bitmap planes
// of a screen of up to 8 planes (640x400 unless the size is given), and a
// Machine without a Jit.
class Guest {
public:
    explicit Guest(u32 depth = kPlanes, u32 width = kScreenWidth, u32 height = kScreenHeight)
        : depth_(depth),
          width_(width),
          height_(height),
          bytes_per_row_(width / 8),
          plane_bytes_(bytes_per_row_ * height),
          memory_(kMemoryBytes, kGuardByte) {
        m_.cpu = CpuState{};
        m_.mem = GuestMemory{memory_.data(), kMemoryBytes};
        m_.jit = nullptr;
        clear_planes();
        write_screen();
    }

    Machine& machine() { return m_; }

    void clear_planes() { std::memset(memory_.data() + kPlaneBase, 0, depth_ * plane_bytes_); }

    // Gives every pixel of the screen the pen.
    void set_all_pixels(u32 pen) {
        for (u32 plane = 0; plane < depth_; ++plane) {
            std::memset(memory_.data() + kPlaneBase + plane * plane_bytes_,
                        ((pen >> plane) & 1) != 0 ? 0xFF : 0x00, plane_bytes_);
        }
    }

    void set_pixel(u32 x, u32 y, u32 pen) {
        const u32 mask = 0x80 >> (x & 7);
        const u32 at = y * bytes_per_row_ + (x >> 3);
        for (u32 plane = 0; plane < depth_; ++plane) {
            u8& byte = memory_[kPlaneBase + plane * plane_bytes_ + at];
            if (((pen >> plane) & 1) != 0) {
                byte = static_cast<u8>(byte | mask);
            } else {
                byte = static_cast<u8>(byte & ~mask);
            }
        }
    }

    void set_rgb24(u32 pen, u32 rgb) {
        const u32 r = (rgb >> 16) & 0xFF;
        const u32 g = (rgb >> 8) & 0xFF;
        const u32 b = rgb & 0xFF;
        const u32 hi = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
        const u32 lo = ((r & 0xF) << 8) | ((g & 0xF) << 4) | (b & 0xF);
        put16(kColourTable + pen * 2, hi);
        put16(kLowColourTable + pen * 2, lo);
    }

    // Another screen of the same colours at at, height rows high, its
    // planes from planes on, every pixel pen.
    void add_screen(u32 at, u32 planes, u32 pen, u32 height) {
        std::memcpy(memory_.data() + at, memory_.data() + kScreen, ndk::Screen_SIZEOF);
        put16(at + ndk::sc_Height, height);
        for (u32 plane = 0; plane < depth_; ++plane) {
            put32(at + ndk::sc_BitMap + ndk::bm_Planes + plane * 4, planes + plane * plane_bytes_);
            std::memset(memory_.data() + planes + plane * plane_bytes_,
                        ((pen >> plane) & 1) != 0 ? 0xFF : 0x00, plane_bytes_);
        }
    }

    // Gives the screen at at a ColorMap of its own, the same but for colour 0.
    void use_other_colours(u32 at, u32 rgb4) {
        std::memcpy(memory_.data() + kOtherColourMap, memory_.data() + kColourMap,
                    ndk::ColorMap_SIZEOF);
        std::memcpy(memory_.data() + kOtherColourTable, memory_.data() + kColourTable,
                    usize{2} << depth_);
        put32(kOtherColourMap + ndk::cm_ColorTable, kOtherColourTable);
        put16(kOtherColourTable, rgb4);
        put32(at + ndk::sc_ViewPort + ndk::vp_ColorMap, kOtherColourMap);
    }

    // Points the screen's planes outside the memory.
    void lose_planes() {
        for (u32 plane = 0; plane < depth_; ++plane) {
            put32(kScreen + ndk::sc_BitMap + ndk::bm_Planes + plane * 4, kMemoryBytes + 0x1000);
        }
    }

private:
    void put8(u32 at, u32 v) { memory_[at] = static_cast<u8>(v); }

    void put16(u32 at, u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
    }

    void put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    // Pen 0 is 0xAAAAAA, pen 1 black, pen 2 white and pen 3 0x6688BB.
    void write_screen() {
        put16(kScreen + ndk::sc_Width, width_);
        put16(kScreen + ndk::sc_Height, height_);
        put16(kScreen + ndk::sc_BitMap + ndk::bm_BytesPerRow, bytes_per_row_);
        put8(kScreen + ndk::sc_BitMap + ndk::bm_Depth, depth_);
        for (u32 plane = 0; plane < 8; ++plane) {
            put32(kScreen + ndk::sc_BitMap + ndk::bm_Planes + plane * 4,
                  plane < depth_ ? kPlaneBase + plane * plane_bytes_ : 0);
        }
        put32(kScreen + ndk::sc_ViewPort + ndk::vp_ColorMap, kColourMap);
        put8(kColourMap + ndk::cm_Flags, 0);
        put8(kColourMap + ndk::cm_Type,
             depth_ > 2 ? ndk::COLORMAP_TYPE_V39 : ndk::COLORMAP_TYPE_V1_2);
        put16(kColourMap + ndk::cm_Count, 1u << depth_);
        put32(kColourMap + ndk::cm_ColorTable, kColourTable);
        put32(kColourMap + ndk::cm_LowColorBits, depth_ > 2 ? kLowColourTable : 0);
        put16(kColourTable, 0x0AAA);
        put16(kColourTable + 2, 0x0000);
        put16(kColourTable + 4, 0x0FFF);
        put16(kColourTable + 6, 0x068B);
    }

    u32 depth_;
    u32 width_;
    u32 height_;
    u32 bytes_per_row_;
    u32 plane_bytes_;
    std::vector<u8> memory_;
    Machine m_;
};

// Guest memory holding the Screen of a deep screen of width by height in
// fmt, its pixels at kPlaneBase all black.
class DeepGuest {
public:
    explicit DeepGuest(u32 width, u32 height, PixFmt fmt = PixFmt::Argb32)
        : width_(width), fmt_(fmt), memory_(kMemoryBytes, kGuardByte) {
        m_.cpu = CpuState{};
        m_.mem = GuestMemory{memory_.data(), kMemoryBytes};
        m_.jit = nullptr;
        const u32 step = bytes_per_pixel(fmt_);
        std::memset(memory_.data() + kPlaneBase, 0, width * step * height);
        put16(kScreen + ndk::sc_Width, width);
        put16(kScreen + ndk::sc_Height, height);
        put16(kScreen + ndk::sc_BitMap + ndk::bm_BytesPerRow, width * step);
        put16(kScreen + ndk::sc_BitMap + ndk::bm_Rows, height);
        put8(kScreen + ndk::sc_BitMap + ndk::bm_Depth, colour_bits(fmt_));
        put32(kScreen + ndk::sc_BitMap + ndk::bm_Planes, kPlaneBase);
        put32(kScreen + ndk::sc_ViewPort + ndk::vp_ColorMap, kColourMap);
        put8(kColourMap + ndk::cm_Flags, 0);
        put8(kColourMap + ndk::cm_Type, ndk::COLORMAP_TYPE_V39);
        put16(kColourMap + ndk::cm_Count, 256);
        put32(kColourMap + ndk::cm_ColorTable, kColourTable);
        put32(kColourMap + ndk::cm_LowColorBits, kLowColourTable);
        for (u32 pen = 0; pen < 256; ++pen) {
            set_rgb24(pen, 0);
        }
    }

    Machine& machine() { return m_; }

    void set_pixel(u32 x, u32 y, u32 value) { set_pixel_at(kPlaneBase, x, y, value); }

    void set_pixel_at(u32 pixels, u32 x, u32 y, u32 value) {
        store_pixel(fmt_, memory_.data() + pixels + (y * width_ + x) * bytes_per_pixel(fmt_),
                    value);
    }

    void set_rgb24(u32 pen, u32 rgb) {
        const u32 r = (rgb >> 16) & 0xFF;
        const u32 g = (rgb >> 8) & 0xFF;
        const u32 b = rgb & 0xFF;
        put16(kColourTable + pen * 2, ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4));
        put16(kLowColourTable + pen * 2, ((r & 0xF) << 8) | ((g & 0xF) << 4) | (b & 0xF));
    }

    // Copies the screen to at with height rows, showing the same pixels.
    void copy_screen(u32 at, u32 height) {
        std::memcpy(memory_.data() + at, memory_.data() + kScreen, ndk::Screen_SIZEOF);
        put16(at + ndk::sc_Height, height);
        put16(at + ndk::sc_BitMap + ndk::bm_Rows, height);
    }

    // Points the screen's pixels outside the memory.
    void lose_pixels() {
        put32(kScreen + ndk::sc_BitMap + ndk::bm_Planes, kMemoryBytes + 0x1000);
    }

    // Gives the bitmap rows too short for the screen's width.
    void shorten_rows() {
        put16(kScreen + ndk::sc_BitMap + ndk::bm_BytesPerRow, width_ * bytes_per_pixel(fmt_) / 2);
    }

private:
    void put8(u32 at, u32 v) { memory_[at] = static_cast<u8>(v); }
    void put16(u32 at, u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
    }
    void put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    u32 width_;
    PixFmt fmt_;
    std::vector<u8> memory_;
    Machine m_;
};

void refresh(AmigaDisplay& display, Machine& m, u32 screen, Rect dirty) {
    const DisplaySink sink = display.sink();
    sink.refresh(sink.ctx, m, screen, dirty);
}

CopperTable* swap_copper(AmigaDisplay& display, u32 screen, CopperTable* table) {
    const CopperSink sink = display.copper_sink();
    return sink.swap(sink.ctx, screen, table);
}

CopperTable copper_table(std::initializer_list<CopperColour> colours) {
    CopperTable table;
    for (const CopperColour& colour : colours) {
        CHECK(table.colours.push_back(colour));
    }
    return table;
}

DisplayState two_screens(u32 front_top) {
    DisplayState state;
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, static_cast<u16>(front_top),
                                 640, 400, false, PixFmt::Lut8};
    state.shown[1] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 0, 640, 400, false,
                                 PixFmt::Lut8};
    state.shown_count = 2;
    return state;
}

// A deep screen of a 4:3 HOMBRE mode on a 16:10 framebuffer keeps its
// shape: black bars at the sides, its pixels in their own colours, and the
// Amiga box with its border comes back for an Amiga screen.
void deep_screen_is_square_and_pillarboxed() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    DeepGuest guest(80, 60);
    guest.set_pixel(0, 0, 0xFFFF0000u);
    guest.set_pixel(79, 59, 0xFF00FF00u);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state;
    state.mode_width = 80;
    state.mode_height = 60;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 79, 59});
    // 80x60 at 800 rows high is 1066 wide, from x 107.
    CHECK_EQ(display.box_x(), 107u);
    CHECK_EQ(display.box_width(), 1066u);
    CHECK_EQ(display.box_height(), 800u);
    CHECK_EQ(fb.pixel(107, 0), 0x00FF0000u);
    CHECK_EQ(fb.pixel(107 + 1065, 799), 0x0000FF00u);
    CHECK_EQ(fb.pixel(0, 400), 0u);
    CHECK_EQ(fb.pixel(1279, 400), 0u);
    CHECK_EQ(fb.pixel(500, 400), 0u);
    CHECK(fb.guards_intact());

    Guest amiga;
    state.mode_width = 640;
    state.mode_height = 400;
    state.mode_deep = false;
    amiga.set_all_pixels(1);
    refresh(display, amiga.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_width(), 1280u);
    CHECK(fb.guards_intact());
}

// The framebuffers a display adapter that can change mode gives, and the
// sizes it was asked for.
Screen* g_switch_small = nullptr;
Screen* g_switch_home = nullptr;
std::vector<std::pair<u32, u32>> g_switches;

bool fake_switch(u32 width, u32 height, Framebuffer& out) {
    g_switches.emplace_back(width, height);
    Screen* fb = width == 80 ? g_switch_small : width == 1280 ? g_switch_home : nullptr;
    if (fb == nullptr) {
        return false;
    }
    out = fb->framebuffer();
    return true;
}

// With an adapter that changes mode, a deep screen gets a display of its own
// size, pixel for pixel, and an Amiga screen the firmware's size back.
// While the framebuffer is covered by another's drawing, nothing reaches it,
// and the same refresh shows the screen once it is uncovered.
void a_covered_display_draws_nothing() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest amiga;
    amiga.set_all_pixels(1);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    const u32 border = fb.pixel(0, 0);
    display.set_covered(true);
    refresh(display, amiga.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), border);
    refresh(display, amiga.machine(), 0, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(640, 400), border);
    CHECK(!display.drawing());
    display.set_covered(false);
    refresh(display, amiga.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK(fb.pixel(0, 0) != border);
}

void adapter_switches_to_the_deep_screen_size_and_back() {
    Screen home(1280, 800, 1280 * 4, kBgrx);
    Screen small(80, 60, 80 * 4, kBgrx);
    g_switch_home = &home;
    g_switch_small = &small;
    g_switches.clear();
    DeepGuest guest(80, 60);
    guest.set_pixel(0, 0, 0xFFFF0000u);
    guest.set_pixel(79, 59, 0xFF00FF00u);
    AmigaDisplay display;
    display.init(home.framebuffer());
    display.set_mode_switch(&fake_switch);
    DisplayState state;
    state.mode_width = 80;
    state.mode_height = 60;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 79, 59});
    CHECK_EQ(g_switches.size(), 1u);
    CHECK_EQ(g_switches[0].first, 80u);
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_width(), 80u);
    CHECK_EQ(small.pixel(0, 0), 0x00FF0000u);
    CHECK_EQ(small.pixel(79, 59), 0x0000FF00u);
    CHECK(small.guards_intact());

    Guest amiga;
    state.mode_width = 640;
    state.mode_height = 400;
    state.mode_deep = false;
    amiga.set_all_pixels(1);
    refresh(display, amiga.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(g_switches.size(), 2u);
    CHECK_EQ(g_switches[1].first, 1280u);
    CHECK_EQ(display.box_width(), 1280u);
    CHECK_EQ(home.pixel(0, 0), 0u);
    CHECK(home.guards_intact());
}

void scale_two_at_1280x800_and_no_border() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 1280u);
    CHECK_EQ(display.box_height(), 800u);
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 0u);

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    // The screen fills the framebuffer, so every corner is screen.
    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(1279, 0), 0u);
    CHECK_EQ(fb.pixel(0, 799), 0u);
    CHECK_EQ(fb.pixel(1279, 799), 0u);
    CHECK(fb.guards_intact());
}

void wide_framebuffer_gets_a_centred_box_with_border_colour_beside_it() {
    Screen fb(1920, 1000, 1920 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 1600u);
    CHECK_EQ(display.box_height(), 1000u);
    CHECK_EQ(display.box_x(), 160u);
    CHECK_EQ(display.box_y(), 0u);

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    // The box covers x 160 to 1759.
    CHECK_EQ(fb.pixel(160, 0), 0u);
    CHECK_EQ(fb.pixel(1759, 999), 0u);
    CHECK_EQ(fb.pixel(0, 0), kBorder);
    CHECK_EQ(fb.pixel(159, 0), kBorder);
    CHECK_EQ(fb.pixel(1760, 0), kBorder);
    CHECK_EQ(fb.pixel(1919, 999), kBorder);
    CHECK(fb.guards_intact());
}

void tall_framebuffer_gets_a_centred_box_with_border_colour_above_and_below_it() {
    Screen fb(1600, 1200, 1600 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 1600u);
    CHECK_EQ(display.box_height(), 1000u);
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 100u);

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    CHECK_EQ(fb.pixel(0, 100), 0u);
    CHECK_EQ(fb.pixel(1599, 1099), 0u);
    CHECK_EQ(fb.pixel(0, 99), kBorder);
    CHECK_EQ(fb.pixel(0, 1100), kBorder);
    CHECK(fb.guards_intact());
}

void framebuffer_smaller_than_the_screen_shows_all_of_it_downscaled() {
    Screen fb(320, 200, 320 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 320u);
    CHECK_EQ(display.box_height(), 200u);

    guest.set_all_pixels(1);
    guest.set_pixel(2, 0, 2);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(319, 199), 0u);
    // Host column 1 shows screen column 2.
    CHECK_EQ(fb.pixel(1, 0), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(2, 0), 0u);
    CHECK(fb.guards_intact());
}

DisplayState pal_state() {
    DisplayState state;
    state.mode_width = 640;
    state.mode_height = 512;
    state.mode_ticks_x = 22;
    state.mode_ticks_y = 22;
    return state;
}

void a_pal_screen_doubles_exactly_on_1280x1024() {
    Screen fb(1280, 1024, 1280 * 4, kBgrx);
    Guest guest(2, 640, 512);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = pal_state();
    display.follow_pointer_shape(state);
    constexpr u32 kPen0 = 0x112233;
    constexpr u32 kPen1 = 0;
    guest.set_rgb24(0, kPen0);
    constexpr u32 kRows[] = {0, 1, 255, 510, 511};
    constexpr u32 kColumns[] = {0, 1, 639};
    for (const u32 y : kRows) {
        for (const u32 x : kColumns) {
            guest.set_pixel(x, y, 1);
        }
    }
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 511});
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 0u);
    CHECK_EQ(display.box_width(), 1280u);
    CHECK_EQ(display.box_height(), 1024u);
    const auto is_set = [&](u32 x, u32 y) {
        for (const u32 py : kRows) {
            for (const u32 px : kColumns) {
                if (x == px && y == py) {
                    return true;
                }
            }
        }
        return false;
    };
    for (u32 y = 0; y < 1024; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, y), is_set(x / 2, y / 2) ? kPen1 : kPen0);
            if ((y & 1) == 0) {
                CHECK_EQ(fb.pixel(x, y), fb.pixel(x, y + 1));
            }
        }
    }
    for (u32 x = 0; x < 640; ++x) {
        for (u32 y = 0; y < 1024; ++y) {
            CHECK_EQ(fb.pixel(2 * x, y), fb.pixel(2 * x + 1, y));
        }
    }
    CHECK(fb.guards_intact());
}

void an_ntsc_screen_is_letterboxed_on_1280x1024() {
    Screen fb(1280, 1024, 1280 * 4, kBgrx);
    Guest guest(2, 640, 400);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state;
    state.mode_width = 640;
    state.mode_height = 400;
    display.follow_pointer_shape(state);
    constexpr u32 kPen0 = 0x112233;
    guest.set_rgb24(0, kPen0);
    guest.set_pixel(0, 0, 1);
    guest.set_pixel(10, 255, 1);
    guest.set_pixel(639, 399, 1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 112u);
    CHECK_EQ(display.box_width(), 1280u);
    CHECK_EQ(display.box_height(), 800u);
    for (u32 y = 0; y < 112; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, y), kBorder);
        }
    }
    for (u32 y = 912; y < 1024; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, y), kBorder);
        }
    }
    for (u32 y = 0; y < 400; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, 112 + 2 * y), fb.pixel(x, 113 + 2 * y));
        }
    }
    CHECK_EQ(fb.pixel(0, 112), 0u);
    CHECK_EQ(fb.pixel(1, 113), 0u);
    CHECK_EQ(fb.pixel(20, 112 + 2 * 255), 0u);
    CHECK_EQ(fb.pixel(21, 112 + 2 * 255 + 1), 0u);
    CHECK_EQ(fb.pixel(1278, 112 + 2 * 399), 0u);
    CHECK_EQ(fb.pixel(1279, 112 + 2 * 399 + 1), 0u);
    CHECK_EQ(fb.pixel(100, 112), kPen0);
    CHECK(fb.guards_intact());
}

void a_pal_screen_fills_1280x800_as_before() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(2, 640, 512);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = pal_state();
    display.follow_pointer_shape(state);
    guest.set_all_pixels(1);
    for (u32 y = 1; y < 512; y += 2) {
        for (u32 x = 0; x < 640; ++x) {
            guest.set_pixel(x, y, 2);
        }
    }
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 511});
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 0u);
    CHECK_EQ(display.box_width(), 1280u);
    CHECK_EQ(display.box_height(), 800u);
    constexpr u32 kRowsPerScreenRow[16] = {2, 2, 1, 2, 1, 2, 1, 2, 2, 1, 2, 1, 2, 1, 2, 1};
    u32 doubles = 0;
    u32 singles = 0;
    u32 screen_row = 0;
    u32 y = 0;
    while (y < 800) {
        const u32 colour = fb.pixel(0, y);
        u32 run = 1;
        while (y + run < 800 && fb.pixel(0, y + run) == colour) {
            ++run;
        }
        CHECK_EQ(run, kRowsPerScreenRow[screen_row % 16]);
        doubles += run == 2 ? 1 : 0;
        singles += run == 1 ? 1 : 0;
        ++screen_row;
        y += run;
    }
    CHECK_EQ(screen_row, 512u);
    CHECK_EQ(doubles, 288u);
    CHECK_EQ(singles, 224u);
    CHECK(fb.guards_intact());
}

void a_pal_then_ntsc_screen_clears_the_rows_outside_the_new_box() {
    Screen fb(1280, 1024, 1280 * 4, kBgrx);
    Guest pal(2, 640, 512);
    Guest ntsc(2, 640, 400);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = pal_state();
    display.follow_pointer_shape(state);
    pal.set_all_pixels(1);
    refresh(display, pal.machine(), kScreen, Rect{0, 0, 639, 511});
    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(1279, 1023), 0u);
    state.mode_height = 400;
    ntsc.set_all_pixels(2);
    refresh(display, ntsc.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(display.box_y(), 112u);
    CHECK_EQ(display.box_height(), 800u);
    for (u32 y = 0; y < 112; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, y), kBorder);
        }
    }
    for (u32 y = 912; y < 1024; ++y) {
        for (u32 x = 0; x < 1280; ++x) {
            CHECK_EQ(fb.pixel(x, y), kBorder);
        }
    }
    CHECK_EQ(fb.pixel(0, 112), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(1279, 911), 0xFFFFFFu);
    CHECK(fb.guards_intact());
}

void the_pointer_lands_on_the_5_4_box() {
    Screen fb(1280, 1024, 1280 * 4, kBgrx);
    Guest guest(2, 640, 512);
    Machine& m = guest.machine();
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = pal_state();
    display.follow_pointer_shape(state);
    guest.set_all_pixels(3);
    refresh(display, m, kScreen, Rect{0, 0, 639, 511});
    display.set_pointer_visible(m, kScreen, true);
    display.move_pointer(m, kScreen, 320, 256);
    for (u32 y = 512; y <= 513; ++y) {
        for (u32 x = 640; x <= 641; ++x) {
            CHECK_EQ(fb.pixel(x, y), 0xE04040u);
        }
        for (u32 x = 642; x <= 643; ++x) {
            CHECK_EQ(fb.pixel(x, y), 0xE0E0C0u);
        }
    }
    for (u32 y = 514; y <= 515; ++y) {
        for (u32 x = 640; x <= 641; ++x) {
            CHECK_EQ(fb.pixel(x, y), 0x000000u);
        }
    }
    CHECK_EQ(fb.pixel(642, 514), 0xE04040u);
    CHECK_EQ(fb.pixel(639, 512), 0x6688BBu);
    CHECK_EQ(fb.pixel(644, 512), 0x6688BBu);
    CHECK_EQ(fb.pixel(648, 514), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void the_watch_draws_pairs_on_the_5_4_box() {
    Screen fb(1280, 1024, 1280 * 4, kBgrx);
    Guest guest(2, 640, 512);
    AmigaDisplay display;
    std::vector<u8> copy(kPlanes * (kScreenWidth / 8) * 512);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    DisplayState state = pal_state();
    display.follow_pointer_shape(state);
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 511});
    guest.set_pixel(10, 10, 2);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1ull << 30));
    for (u32 y = 20; y <= 21; ++y) {
        CHECK_EQ(fb.pixel(20, y), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(21, y), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, y), 0u);
        CHECK_EQ(fb.pixel(1279, y), 0u);
    }
    CHECK_EQ(fb.pixel(20, 19), 0u);
    CHECK_EQ(fb.pixel(20, 22), 0u);
    CHECK(fb.guards_intact());
}

// A program's writes straight into the planes are drawn by the watch, a
// few rows at a time; what a refresh drew already is not drawn again.
void the_watch_draws_what_was_written_into_the_planes() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(20, 20), 0u);
    // Nothing changed: nothing is drawn.
    fb.fill_inside(0, 0, 1280, 800, 0x55);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0x55555555u);

    guest.set_pixel(10, 10, 2);
    guest.set_pixel(10, 11, 3);
    guest.set_pixel(10, 300, 2);
    // A budget of one host pixel draws one row a call.
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1));
    CHECK_EQ(fb.pixel(20, 20), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(22, 20), 0u);
    CHECK_EQ(fb.pixel(20, 22), 0x55555555u);
    // The host pixels of one row, two host rows of 1280, end the call.
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 2 * 1280));
    CHECK_EQ(fb.pixel(20, 22), 0x6688BBu);
    CHECK_EQ(fb.pixel(21, 601), 0x55555555u);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(21, 601), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(20, 24), 0x55555555u);

    // A refresh keeps the copy: the watch does not draw its rows again.
    guest.set_pixel(30, 30, 0);
    refresh(display, guest.machine(), kScreen, Rect{30, 30, 30, 30});
    CHECK_EQ(fb.pixel(60, 60), 0xAAAAAAu);
    fb.fill_inside(60, 60, 2, 2, 0x55);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(60, 60), 0x55555555u);

    // The budget bounds the bytes compared: 160 bytes are a row of two
    // planes, so the row after the next one is not reached.
    guest.set_pixel(0, 100, 2);
    guest.set_pixel(0, 102, 2);
    for (u32 i = 0; i < 400 && fb.pixel(0, 200) != 0xFFFFFFu; ++i) {
        CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 160, 1u << 20));
    }
    CHECK_EQ(fb.pixel(0, 200), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 204), 0x55555555u);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 160, 1u << 20));
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 160, 1u << 20));
    CHECK_EQ(fb.pixel(0, 204), 0xFFFFFFu);
    CHECK(fb.guards_intact());
}

// While the planes are held, as they are while a screen is built up in
// them, the watch draws nothing; the holds nest.
void the_watch_leaves_held_planes_alone() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    const PlaneHold held = display.plane_hold();
    held.hold(held.ctx, true);
    held.hold(held.ctx, true);
    fb.fill_inside(0, 0, 1280, 800, 0x55);
    guest.set_pixel(10, 10, 2);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0x55555555u);
    held.hold(held.ctx, false);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0x55555555u);
    held.hold(held.ctx, false);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0xFFFFFFu);
    CHECK(fb.guards_intact());
}

// A refresh of some pixels of a byte keeps only their bits in the copy, so
// a write to a pixel beside them in the same byte, which the refresh did not
// draw, is still found by the watch.
void the_watch_draws_a_write_beside_a_refresh_in_the_same_byte() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    for (u32 i = 0; i < 100; ++i) {
        CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    }
    CHECK_EQ(fb.pixel(10, 20), 0u);

    guest.set_pixel(5, 10, 2);
    guest.set_pixel(6, 10, 2);
    refresh(display, guest.machine(), kScreen, Rect{6, 10, 7, 10});
    CHECK_EQ(fb.pixel(12, 20), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(10, 20), 0u);
    for (u32 i = 0; i < 400 && fb.pixel(10, 20) != 0xFFFFFFu; ++i) {
        CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    }
    CHECK_EQ(fb.pixel(10, 20), 0xFFFFFFu);
    CHECK(fb.guards_intact());
}

// The chip set's display fits its window by the width its pixels are
// square at, whatever the columns; put reports the host pixels it stored.
void the_chip_set_display_fits_by_its_aspect() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    std::vector<u32> row(768);
    for (u32 x = 0; x < 768; ++x) {
        row[x] = x < 384 ? 0xFF0000u : 0x0000FFu;
    }
    u64 stored = 0;
    CHECK(display.draw_chipset_if_idle(768, 100, 384, [&](auto put, bool whole) {
        CHECK(whole);
        for (u32 r = 0; r < 100; ++r) {
            stored += put(r, row.data());
        }
    }));
    // 384 by 100 square pixels on 1280 by 800: 1280 by 333 rows.
    CHECK_EQ(stored, 1280u * 333u);
    CHECK_EQ(fb.pixel(0, 400), 0xFF0000u);
    CHECK_EQ(fb.pixel(639, 400), 0xFF0000u);
    CHECK_EQ(fb.pixel(640, 400), 0x0000FFu);
    CHECK_EQ(fb.pixel(0, 200), 0u);
    CHECK(display.draw_chipset_if_idle(768, 100, 384, [&](auto, bool whole) { CHECK(!whole); }));
    CHECK(display.draw_chipset_if_idle(640, 100, 320, [&](auto, bool whole) { CHECK(whole); }));
    // Without a shadow the rows went straight to the framebuffer: the owner
    // is told once.
    CHECK(display.take_unbuffered_note());
    CHECK(!display.take_unbuffered_note());
    CHECK(fb.guards_intact());
}

// The overscan window, 384 pixels from 0x58 and 286 lines from 0x2C - 18,
// shown in its frame of 366 by 280 from 18 pixels and 6 lines in: a normal
// display in it, 320 pixels from 41 and 256 lines from 18, has as much
// border left of it as right of it and above it as below it, and the
// border reaches as far on each side, with no black bar beside it, on each
// framebuffer size, give or take the two host pixels the frame's and the
// rows' rounding may cost.
void the_chip_set_display_centres_a_normal_display_in_overscan() {
    struct Case {
        u32 width;
        u32 height;
    };
    struct Extent {
        u32 left;
        u32 right;
        u32 top;
        u32 bottom;
    };
    const auto symmetric = [](const Extent& e, const Case& c) {
        const u32 before = e.left;
        const u32 after = c.width - 1 - e.right;
        const u32 above = e.top;
        const u32 below = c.height - 1 - e.bottom;
        return before + 2 >= after && after + 2 >= before && above + 2 >= below &&
               below + 2 >= above;
    };
    for (const Case c : {Case{640, 512}, Case{1280, 1024}, Case{1280, 800}}) {
        Screen fb(c.width, c.height, c.width * 4, kBgrx);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        std::vector<u32> border(768, 0x330000u);
        std::vector<u32> picture(768, 0x330000u);
        for (u32 x = 2 * 41; x < 2 * (41 + 320); ++x) {
            picture[x] = 0xFF0000u;
        }
        CHECK(display.draw_chipset_if_idle(768, 286, 384, WindowFrame{366, 280, 18, 6},
                                           [&](auto put, bool) {
                                               for (u32 r = 0; r < 286; ++r) {
                                                   const bool in = r >= 18 && r < 18 + 256;
                                                   put(r, in ? picture.data() : border.data());
                                               }
                                           }));
        Extent red{c.width, 0, c.height, 0};
        Extent shown{c.width, 0, c.height, 0};
        for (u32 y = 0; y < c.height; ++y) {
            for (u32 x = 0; x < c.width; ++x) {
                const u32 pixel = fb.pixel(x, y);
                for (Extent* e : {pixel == 0xFF0000u ? &red : nullptr,
                                  pixel != 0 ? &shown : nullptr}) {
                    if (e != nullptr) {
                        e->left = x < e->left ? x : e->left;
                        e->right = x > e->right ? x : e->right;
                        e->top = y < e->top ? y : e->top;
                        e->bottom = y > e->bottom ? y : e->bottom;
                    }
                }
            }
        }
        CHECK(symmetric(red, c));
        CHECK(symmetric(shown, c));
        CHECK(fb.guards_intact());
    }
}

// Numbers that look random and are the same in every run.
class Noise {
public:
    explicit Noise(u64 seed) : state_(seed * 0x9E3779B97F4A7C15ull + 1) {}

    u32 next(u32 below) {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 7;
        state_ ^= state_ << 17;
        return static_cast<u32>((state_ >> 16) % below);
    }

private:
    u64 state_;
};

// A line of the chip set's display: its planes in low or high resolution,
// and a background that changes colour along the line.
struct ChipsetLine {
    CopperLine line;
    BitplaneLine planes;
};

ChipsetLine noise_line(u64 seed) {
    Noise noise(seed);
    ChipsetLine made{};
    made.line.count = 1 + noise.next(kCopperMaxSegments);
    u32 hpos = 0;
    for (u32 i = 0; i < made.line.count; ++i) {
        made.line.segments[i] =
            CopperSegment{static_cast<u8>(hpos), noise.next(0x1000000)};
        hpos += noise.next(32);
    }
    BitplaneLine& planes = made.planes;
    planes.planes = static_cast<u8>(noise.next(CustomChips::kBitplanes + 1));
    planes.hires = noise.next(2) != 0;
    planes.words = static_cast<u8>(planes.hires ? 40 + noise.next(11) : 20 + noise.next(6));
    planes.first = static_cast<u16>(0x58 + noise.next(0x40));
    planes.window_start = static_cast<u16>(0x58 + noise.next(0x40));
    planes.window_stop = static_cast<u16>(0x180 + noise.next(0x59));
    planes.delay[0] = static_cast<u8>(noise.next(16));
    planes.delay[1] = static_cast<u8>(noise.next(16));
    for (u32& colour : planes.palette) {
        colour = noise.next(0x1000000);
    }
    for (auto& plane : planes.data) {
        for (u16& word : plane) {
            word = static_cast<u16>(noise.next(0x10000));
        }
    }
    return made;
}

// The window's row worked out a column at a time, each colour on its own.
void reference_window_row(const ChipsetLine& from, const DisplayWindow& window, u32* rgb) {
    u8 pixels[kMaxWindowColumns];
    plane_pixels(from.planes, window.left * 2, window.columns(), pixels);
    u32 next = 1;
    u32 value = from.line.segments[0].rgb;
    for (u32 x = 0; x < window.columns(); ++x) {
        const u32 hpos = (window.left * 2 + x) / 4;
        for (; next < from.line.count && from.line.segments[next].hpos <= hpos; ++next) {
            value = from.line.segments[next].rgb;
        }
        rgb[x] = pixels[x] != 0 ? from.planes.palette[pixels[x]] : value;
    }
}

// A row of the window on its host rows, every host pixel's column and value
// worked out on its own. Returns the host pixels stored.
u64 reference_put(Framebuffer& fb, const DisplayWindow& window, u32 row, const u32* pixels) {
    const Fit fit = fit_square(fb.width(), fb.height(), window.width, window.height);
    const u64 top = fit.y + u64{row} * fit.height / window.height;
    const u64 bottom = fit.y + u64{row + 1} * fit.height / window.height;
    std::vector<u32> host(fit.width);
    for (u64 i = 0; i < fit.width; ++i) {
        host[i] = fb.pixel_value(pixels[i * window.columns() / fit.width]);
    }
    u64 stored = 0;
    for (u64 y = top; y < bottom && y < fb.height(); ++y) {
        fb.store_row(fit.x, y, host.data(), fit.width);
        stored += fit.width;
    }
    return stored;
}

// The chip set's display holds, byte for byte, what working out every host
// pixel on its own gives: on panels of several shapes and both orders of
// colour, for every window, after a whole drawing and after rows drawn
// again out of order, straight from the rows or through the back buffer.
void the_chip_set_display_matches_a_pixel_by_pixel_drawing() {
    struct Panel {
        u32 width, height, padding;
    };
    const Panel panels[] = {{1440, 900, 0}, {1280, 800, 0},  {1024, 768, 4},
                            {800, 600, 0},  {640, 480, 12},  {1366, 768, 0},
                            {1001, 701, 4}, {333, 201, 0}};
    const DisplayWindow windows[] = {display_window(VideoStandard::Pal),
                                     display_window(VideoStandard::Pal, true),
                                     display_window(VideoStandard::Ntsc),
                                     display_window(VideoStandard::Ntsc, true)};
    u64 seed = 0;
    for (const Panel& panel : panels) {
        for (const u32 format : {kBgrx, u32{kFramebufferRgbx8}}) {
            for (const bool buffered : {false, true}) {
                const u32 pitch = panel.width * 4 + panel.padding;
                Screen drawn(panel.width, panel.height, pitch, format);
                Screen expected(panel.width, panel.height, pitch, format);
                auto display = std::make_unique<AmigaDisplay>();
                std::vector<u32> shadow(buffered ? static_cast<usize>(panel.width) * panel.height
                                                 : 0);
                std::vector<u8> dirty(buffered ? panel.height : 0);
                display->set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
                display->init(drawn.framebuffer());
                Framebuffer reference = expected.framebuffer();
                // One display goes through the windows in turn, so that each
                // is entered after another.
                for (const DisplayWindow& window : windows) {
                    const auto frame = [&](u32 step, bool first) {
                        const Fit fit =
                            fit_square(panel.width, panel.height, window.width, window.height);
                        std::vector<u8> expect_dirty(panel.height, 0);
                        CHECK(display->draw_chipset_if_idle(
                            window.columns(), window.height, window.width,
                            [&](auto put, bool whole) {
                                CHECK_EQ(whole, first);
                                if (whole) {
                                    reference.fill(0);
                                    for (u32 y = fit.y; y < fit.y + fit.height; ++y) {
                                        expect_dirty[y] = 1;
                                    }
                                }
                                for (u32 n = 0; n < window.height; n += step) {
                                    const u32 row = step == 1 ? n : window.height - 1 - n;
                                    const ChipsetLine line = noise_line(++seed);
                                    u32 got[kMaxWindowColumns];
                                    u32 want[kMaxWindowColumns];
                                    window_row(line.line, line.planes, window, got);
                                    reference_window_row(line, window, want);
                                    const u64 stored = put(row, got);
                                    const u64 want_stored =
                                        reference_put(reference, window, row, want);
                                    CHECK_EQ(stored, buffered ? 0u : want_stored);
                                    const u32 top = fit.y + u64{row} * fit.height / window.height;
                                    const u32 bottom =
                                        fit.y + u64{row + 1} * fit.height / window.height;
                                    for (u32 y = top; y < bottom; ++y) {
                                        expect_dirty[y] = 1;
                                    }
                                }
                            }));
                        if (buffered) {
                            u64 want_presented = 0;
                            for (u32 y = 0; y < panel.height; ++y) {
                                want_presented += expect_dirty[y] != 0 ? fit.width : 0;
                            }
                            CHECK_EQ(display->present_chipset_if_idle(), want_presented);
                        }
                        CHECK(drawn.snapshot() == expected.snapshot());
                    };
                    frame(1, true);
                    frame(7, false);
                }
                CHECK(drawn.guards_intact());
                CHECK(expected.guards_intact());
            }
        }
    }
}

// No copy, another screen than the one drawn, or a covered display: the
// watch draws nothing.
void the_watch_needs_a_copy_and_the_screen_drawn() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_pixel(10, 10, 2);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0u);

    AmigaDisplay watched;
    std::vector<u8> copy(kPlanesBytes);
    watched.set_plane_copy(copy.data(), copy.size());
    watched.init(fb.framebuffer());
    refresh(watched, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_pixel(10, 10, 3);
    CHECK(watched.redraw_written_if_idle(guest.machine(), kScreen + 4, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0xFFFFFFu);
    watched.set_covered(true);
    CHECK(watched.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0xFFFFFFu);
    watched.set_covered(false);
    CHECK(watched.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);

    // Planes larger than the copy are not watched.
    AmigaDisplay small;
    std::vector<u8> little(1000);
    small.set_plane_copy(little.data(), little.size());
    small.init(fb.framebuffer());
    refresh(small, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_pixel(10, 10, 0);
    CHECK(small.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);
    CHECK(fb.guards_intact());
}

// The front screen moved 200 rows down shows the screen behind above it;
// below that screen's 100 rows the border colour shows. Back at the top
// the front screen covers the box again.
void a_screen_moved_down_shows_the_screen_behind_above_it() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(2);
    guest.add_screen(kScreen2, kPlanes2, 3, 100);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = two_screens(200);
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(10, 10), 0x006688BBu);
    CHECK_EQ(fb.pixel(10, 199), 0x006688BBu);
    CHECK_EQ(fb.pixel(10, 300), 0x00AAAAAAu);
    CHECK_EQ(fb.pixel(10, 400), 0x00FFFFFFu);
    CHECK_EQ(fb.pixel(1279, 799), 0x00FFFFFFu);

    state.shown[0].top = 0;
    state.shown[1] = ShownScreen{};
    state.shown_count = 1;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(10, 10), 0x00FFFFFFu);
    CHECK_EQ(fb.pixel(10, 300), 0x00FFFFFFu);
    CHECK(fb.guards_intact());
}

// While covered, moving or showing the pointer over a moved screen draws
// nothing, not even the background above the screens.
void the_pointer_over_moved_screens_draws_nothing_while_covered() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(2);
    guest.add_screen(kScreen2, kPlanes2, 3, 100);
    Machine& m = guest.machine();
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = two_screens(200);
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(10, 10), 0x006688BBu);

    display.set_covered(true);
    const std::vector<u8> covered = fb.snapshot();
    display.set_pointer_visible(m, kScreen, true);
    display.move_pointer(m, kScreen, 5, 5);
    display.move_pointer(m, kScreen, 300, 150);
    CHECK(fb.snapshot() == covered);
    CHECK(!display.drawing());
    display.set_covered(false);
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(10, 300), 0x00AAAAAAu);
    CHECK(fb.guards_intact());
}

// A write into a moved front screen's planes is drawn by the watch on the
// host rows of its band, not at the top.
void the_watch_follows_a_moved_front_screen() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(2);
    guest.add_screen(kScreen2, kPlanes2, 3, 400);
    std::vector<u8> copy(256 * 1024);
    AmigaDisplay display;
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    DisplayState state = two_screens(200);
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_pixel(0, 10, 1);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1ull << 30));
    CHECK_EQ(fb.pixel(0, 420), 0u);
    CHECK_EQ(fb.pixel(2, 420), 0x00FFFFFFu);
    CHECK_EQ(fb.pixel(0, 20), 0x006688BBu);
}

// A deep screen moved down leaves the bars' black above it.
void a_deep_screen_moved_down_leaves_black_above_it() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    DeepGuest guest(80, 60);
    guest.set_pixel(0, 0, 0xFFFF0000u);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state;
    state.mode_width = 80;
    state.mode_height = 60;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 20, 80, 60, true,
                                 PixFmt::Argb32};
    state.shown_count = 1;
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 79, 59});
    // Row 20 of 60 is host row 267 of 800; the box starts at x 107.
    CHECK_EQ(fb.pixel(107, 0), 0u);
    CHECK_EQ(fb.pixel(107, 267), 0x00FF0000u);
    CHECK(fb.guards_intact());
}

void refresh_draws_pens_through_the_palette() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());

    guest.set_pixel(0, 0, 0);
    guest.set_pixel(1, 0, 1);
    guest.set_pixel(2, 0, 2);
    guest.set_pixel(3, 0, 3);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 3, 0});

    CHECK_EQ(fb.pixel(0, 0), 0xAAAAAAu);
    CHECK_EQ(fb.pixel(1, 1), 0xAAAAAAu);
    CHECK_EQ(fb.pixel(2, 0), 0u);
    CHECK_EQ(fb.pixel(3, 1), 0u);
    CHECK_EQ(fb.pixel(4, 0), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(5, 1), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(6, 0), 0x6688BBu);
    CHECK_EQ(fb.pixel(7, 1), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void dirty_rect_only_touches_its_blocks() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());

    // Pen 0 has the border's colour.
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_all_pixels(1);

    // Screen x 1 to 2 and y 1 to 2 are framebuffer x 2 to 5 and y 2 to 5.
    refresh(display, guest.machine(), kScreen, Rect{1, 1, 2, 2});

    CHECK_EQ(fb.pixel(2, 2), 0u);
    CHECK_EQ(fb.pixel(5, 5), 0u);
    CHECK_EQ(fb.pixel(1, 1), kBorder);
    CHECK_EQ(fb.pixel(6, 2), kBorder);
    CHECK_EQ(fb.pixel(2, 6), kBorder);
    CHECK(fb.guards_intact());
}

void dirty_rect_is_clipped_to_the_screen() {
    Screen fb(1600, 1000, 1600 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());

    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{600, 380, 10000, 10000});

    // Only screen x 600 to 639 and y 380 to 399 are drawn: framebuffer
    // x 1500 to 1599 and y 950 to 999, at 2.5 host pixels per screen pixel.
    CHECK_EQ(fb.pixel(1500, 950), 0u);
    CHECK_EQ(fb.pixel(1599, 999), 0u);
    CHECK_EQ(fb.pixel(1499, 950), kBorder);
    CHECK_EQ(fb.pixel(1500, 949), kBorder);
    CHECK_EQ(fb.pixel(1000, 500), kBorder);
    CHECK(fb.guards_intact());
}

void screen_zero_clears_to_border_colour() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Screen border(1280, 800, 1280 * 4, kBgrx);
    border.framebuffer().fill(kBorder);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), 0u);

    refresh(display, guest.machine(), 0, Rect{0, 0, 639, 399});
    CHECK(fb.snapshot() == border.snapshot());
    CHECK(fb.guards_intact());
}

void guards_intact() {
    Screen fb(320, 200, 320 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());

    guest.set_all_pixels(3);
    refresh(display, guest.machine(), kScreen, Rect{-1000, -1000, 100000, 100000});
    CHECK_EQ(fb.pixel(0, 0), 0x6688BBu);
    CHECK_EQ(fb.pixel(319, 199), 0x6688BBu);
    CHECK(fb.guards_intact());

    refresh(display, guest.machine(), 0, Rect{0, 0, 0, 0});
    CHECK(fb.guards_intact());
}

void pointer_image_has_a_tip_at_the_origin() {
    CHECK(pointer_pixel(0, 0) != 0);
    CHECK_EQ(pointer_pixel(0, 0), 1u);
    CHECK_EQ(pointer_pixel(15, 15), 0u);
    CHECK_EQ(pointer_pixel(15, 0), 0u);
    CHECK_EQ(pointer_pixel(0, 15), 0u);
    CHECK_EQ(pointer_pixel(16, 0), 0u);
    CHECK_EQ(pointer_pixel(0, 16), 0u);

    CHECK_EQ(kDefaultPointerShape.hot_x, 0);
    CHECK_EQ(kDefaultPointerShape.hot_y, 0);
    CHECK_EQ(kDefaultPointerShape.pixels[2][1], 2u);
    CHECK_EQ(kDefaultPointerShape.pixels[0][1], 3u);
    CHECK_EQ(kDefaultPointerShape.pixels[10][10], 1u);
    CHECK_EQ(kDefaultPointerShape.rgb[1], 0xE04040u);
    CHECK_EQ(kDefaultPointerShape.rgb[2], 0x000000u);
    CHECK_EQ(kDefaultPointerShape.rgb[3], 0xE0E0C0u);
}

void pointer_is_drawn_over_the_screen_on_refresh() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    // Tip at (10, 10) scaled by 2 is at framebuffer (20, 20), painted red.
    CHECK_EQ(fb.pixel(20, 20), 0xE04040u);
    // Pointer (1, 0) is cream and (1, 2) black, scaled by 2 to (22, 20) and
    // (22, 24).
    CHECK_EQ(fb.pixel(22, 20), 0xE0E0C0u);
    CHECK_EQ(fb.pixel(22, 24), 0x000000u);
    // Pixel outside pointer is screen colour (pen 3: 0x6688BB).
    CHECK_EQ(fb.pixel(18, 18), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void published_pointer_shape_is_drawn_offset_by_its_hot_spot_in_its_colours() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    PointerShape shape{};
    shape.width = 3;
    shape.height = 3;
    shape.hot_x = 1;
    shape.hot_y = 1;
    shape.pixels[0][0] = 1;
    shape.pixels[1][1] = 2;
    shape.pixels[2][2] = 3;
    shape.rgb[1] = 0x112233;
    shape.rgb[2] = 0x445566;
    shape.rgb[3] = 0x778899;
    DisplayState state;
    state.pointer = &shape;
    display.follow_pointer_shape(state);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    // The image starts at (9, 9), the hot spot pixel is on (10, 10); scaled by 2.
    CHECK_EQ(fb.pixel(18, 18), 0x112233u);
    CHECK_EQ(fb.pixel(20, 20), 0x445566u);
    CHECK_EQ(fb.pixel(22, 22), 0x778899u);
    CHECK_EQ(fb.pixel(20, 18), 0x6688BBu);
    CHECK_EQ(fb.pixel(16, 16), 0x6688BBu);
    CHECK_EQ(fb.pixel(24, 24), 0x6688BBu);

    // Moving redraws the old area, including the part left of the position.
    display.move_pointer(guest.machine(), kScreen, 30, 40);
    CHECK_EQ(fb.pixel(18, 18), 0x6688BBu);
    CHECK_EQ(fb.pixel(22, 22), 0x6688BBu);
    CHECK_EQ(fb.pixel(58, 78), 0x112233u);
    CHECK_EQ(fb.pixel(60, 80), 0x445566u);
    CHECK(fb.guards_intact());

    // Without a published shape the default pointer is back, red at its tip.
    state.pointer = nullptr;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(60, 80), 0xE04040u);
    CHECK_EQ(fb.pixel(58, 78), 0x6688BBu);
}

void pointer_is_not_drawn_when_hidden() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    CHECK(!display.pointer_visible());
    CHECK_EQ(display.pointer_x(), 10);
    CHECK_EQ(display.pointer_y(), 10);

    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);
    CHECK_EQ(fb.pixel(22, 24), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void move_pointer_restores_the_old_area_and_draws_the_new_one() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    CHECK_EQ(fb.pixel(20, 20), 0xE04040u);
    CHECK_EQ(fb.pixel(22, 24), 0x000000u);

    display.move_pointer(guest.machine(), kScreen, 30, 40);
    CHECK_EQ(display.pointer_x(), 30);
    CHECK_EQ(display.pointer_y(), 40);

    // Old position is restored to the guest screen pen colour.
    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);
    CHECK_EQ(fb.pixel(22, 24), 0x6688BBu);

    // New position (30, 40) is drawn: tip (60, 80) is black, fill (62, 84) is white.
    CHECK_EQ(fb.pixel(60, 80), 0xE04040u);
    CHECK_EQ(fb.pixel(62, 84), 0x000000u);
    CHECK(fb.guards_intact());
}

void pointer_is_clipped_at_the_screen_edge_and_never_writes_outside_the_framebuffer() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    display.set_pointer_visible(guest.machine(), kScreen, true);
    display.move_pointer(guest.machine(), kScreen, 635, 395);

    // Tip at (635*2, 395*2) = (1270, 790) is red.
    CHECK_EQ(fb.pixel(1270, 790), 0xE04040u);
    CHECK(fb.guards_intact());

    Screen small_fb(320, 200, 320 * 4, kBgrx);
    AmigaDisplay small_display;
    small_display.init(small_fb.framebuffer());
    small_display.set_pointer_visible(guest.machine(), kScreen, true);
    small_display.move_pointer(guest.machine(), kScreen, 635, 395);
    CHECK(small_fb.guards_intact());

    small_display.move_pointer(guest.machine(), kScreen, -10, -10);
    CHECK(small_fb.guards_intact());
}

void refresh_of_a_rectangle_not_touching_the_pointer_leaves_it_untouched() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{10, 10, 25, 25});

    CHECK_EQ(fb.pixel(20, 20), 0xE04040u);
    CHECK_EQ(fb.pixel(22, 24), 0x000000u);

    guest.set_pixel(100, 100, 2);
    refresh(display, guest.machine(), kScreen, Rect{100, 100, 100, 100});

    CHECK_EQ(fb.pixel(200, 200), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(20, 20), 0xE04040u);
    CHECK_EQ(fb.pixel(22, 24), 0x000000u);
    CHECK(fb.guards_intact());
}

void hiding_the_pointer_erases_it() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    CHECK_EQ(fb.pixel(20, 20), 0xE04040u);
    CHECK_EQ(fb.pixel(22, 24), 0x000000u);

    display.set_pointer_visible(guest.machine(), kScreen, false);
    CHECK(!display.pointer_visible());

    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);
    CHECK_EQ(fb.pixel(22, 24), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void pointer_overlay_respects_the_box_position_and_its_pixel_size() {
    Screen fb(1600, 1200, 1600 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_x(), 0u);
    CHECK_EQ(display.box_y(), 100u);

    guest.set_all_pixels(3);

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    // The box is 1600x1000, so a pointer pixel is 2x2 host pixels. The tip at
    // screen (10, 10) maps to framebuffer (10 * 2.5, 100 + 10 * 2.5) = (25, 125).
    CHECK_EQ(fb.pixel(25, 125), 0xE04040u);
    CHECK_EQ(fb.pixel(26, 125), 0xE04040u);
    CHECK_EQ(fb.pixel(25, 126), 0xE04040u);
    CHECK_EQ(fb.pixel(26, 126), 0xE04040u);
    CHECK_EQ(fb.pixel(27, 125), 0xE0E0C0u);

    // The black edge at pointer pixel (1, 2) is 2 pointer pixels down and 1 across.
    CHECK_EQ(fb.pixel(27, 129), 0x000000u);
    CHECK_EQ(fb.pixel(28, 129), 0x000000u);
    CHECK_EQ(fb.pixel(27, 130), 0x000000u);
    CHECK_EQ(fb.pixel(28, 130), 0x000000u);

    CHECK_EQ(fb.pixel(0, 0), kBorder);
    CHECK_EQ(fb.pixel(800, 600), 0x6688BBu);
    CHECK(fb.guards_intact());
}

void refresh_matches_pixel_reference() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 1280u);

    // The screen starts out plain, pen 0 in the border's colour.
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    u8* mem = guest.machine().mem.base;
    u32 rng = 0x13579BDFu;
    for (u32 i = 0; i < kPlanesBytes; ++i) {
        rng = rng * 1664525u + 1013904223u;
        mem[kPlaneBase + i] = static_cast<u8>(rng >> 24);
    }

    refresh(display, guest.machine(), kScreen, Rect{3, 5, 77, 41});

    u32 palette[4];
    for (u32 pen = 0; pen < 4; ++pen) {
        const u32 word =
            (static_cast<u32>(mem[kColourTable + pen * 2]) << 8) | mem[kColourTable + pen * 2 + 1];
        const u32 r = ((word >> 8) & 0xF) * 17;
        const u32 g = ((word >> 4) & 0xF) * 17;
        const u32 b = (word & 0xF) * 17;
        palette[pen] = (r << 16) | (g << 8) | b;
    }

    for (u32 fy = 0; fy < 100; ++fy) {
        for (u32 fx = 0; fx < 170; ++fx) {
            const u32 lx = fx / 2;
            const u32 ly = fy / 2;
            u32 expected = kBorder;
            if (lx >= 3 && lx <= 77 && ly >= 5 && ly <= 41) {
                const u32 at = ly * kBytesPerRow + (lx >> 3);
                const u32 mask = 0x80u >> (lx & 7);
                u32 pen = 0;
                for (u32 plane = 0; plane < kPlanes; ++plane) {
                    if ((mem[kPlaneBase + plane * kPlaneBytes + at] & mask) != 0) {
                        pen |= 1u << plane;
                    }
                }
                expected = palette[pen];
            }
            CHECK_EQ(fb.pixel(fx, fy), expected);
        }
    }
    CHECK(fb.guards_intact());
}

void depth8_pens_show_24bit_colours_at_scale_1_and_2() {
    Guest guest(8);
    constexpr u32 c0 = 0x123456;
    constexpr u32 c5 = 0xA0B1C2;
    constexpr u32 c200 = 0x7E8D9C;
    constexpr u32 c255 = 0xF0E1D2;
    guest.set_rgb24(0, c0);
    guest.set_rgb24(5, c5);
    guest.set_rgb24(200, c200);
    guest.set_rgb24(255, c255);

    guest.set_pixel(0, 0, 0);
    guest.set_pixel(1, 0, 5);
    guest.set_pixel(9, 0, 200);
    guest.set_pixel(15, 0, 255);

    Screen fb1(640, 400, 640 * 4, kBgrx);
    AmigaDisplay d1;
    d1.init(fb1.framebuffer());
    CHECK_EQ(d1.box_width(), 640u);
    refresh(d1, guest.machine(), kScreen, Rect{0, 0, 15, 0});
    CHECK_EQ(fb1.pixel(0, 0), c0);
    CHECK_EQ(fb1.pixel(1, 0), c5);
    CHECK_EQ(fb1.pixel(9, 0), c200);
    CHECK_EQ(fb1.pixel(15, 0), c255);
    CHECK(fb1.guards_intact());

    Screen fb2(1280, 800, 1280 * 4, kBgrx);
    AmigaDisplay d2;
    d2.init(fb2.framebuffer());
    CHECK_EQ(d2.box_width(), 1280u);
    refresh(d2, guest.machine(), kScreen, Rect{0, 0, 15, 0});
    CHECK_EQ(fb2.pixel(0, 0), c0);
    CHECK_EQ(fb2.pixel(1, 1), c0);
    CHECK_EQ(fb2.pixel(2, 0), c5);
    CHECK_EQ(fb2.pixel(3, 1), c5);
    CHECK_EQ(fb2.pixel(18, 0), c200);
    CHECK_EQ(fb2.pixel(19, 1), c200);
    CHECK_EQ(fb2.pixel(30, 0), c255);
    CHECK_EQ(fb2.pixel(31, 1), c255);
    CHECK(fb2.guards_intact());
}

void depth8_dirty_rect_matches_pixel_reference() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(8);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CHECK_EQ(display.box_width(), 1280u);

    guest.set_rgb24(0, kBorder);
    // The screen starts out plain, pen 0 in the border's colour.
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});

    u8* mem = guest.machine().mem.base;
    u32 rng = 0xCAFEBABEu;
    for (u32 pen = 0; pen < 256; ++pen) {
        rng = rng * 1664525u + 1013904223u;
        guest.set_rgb24(pen, (rng >> 8) & 0xFFFFFFu);
    }
    for (u32 i = 0; i < 8 * kPlaneBytes; ++i) {
        rng = rng * 1664525u + 1013904223u;
        mem[kPlaneBase + i] = static_cast<u8>(rng >> 24);
    }

    refresh(display, guest.machine(), kScreen, Rect{3, 5, 77, 41});

    u32 palette[256];
    for (u32 pen = 0; pen < 256; ++pen) {
        const u32 hi =
            (static_cast<u32>(mem[kColourTable + pen * 2]) << 8) | mem[kColourTable + pen * 2 + 1];
        const u32 lo = (static_cast<u32>(mem[kLowColourTable + pen * 2]) << 8) |
                       mem[kLowColourTable + pen * 2 + 1];
        const u32 r = (((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF);
        const u32 g = (((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF);
        const u32 b = ((hi & 0xF) << 4) | (lo & 0xF);
        palette[pen] = (r << 16) | (g << 8) | b;
    }

    for (u32 fy = 0; fy < 100; ++fy) {
        for (u32 fx = 0; fx < 170; ++fx) {
            const u32 lx = fx / 2;
            const u32 ly = fy / 2;
            u32 expected = kBorder;
            if (lx >= 3 && lx <= 77 && ly >= 5 && ly <= 41) {
                const u32 at = ly * kBytesPerRow + (lx >> 3);
                const u32 mask = 0x80u >> (lx & 7);
                u32 pen = 0;
                for (u32 plane = 0; plane < 8; ++plane) {
                    if ((mem[kPlaneBase + plane * kPlaneBytes + at] & mask) != 0) {
                        pen |= 1u << plane;
                    }
                }
                expected = palette[pen];
            }
            CHECK_EQ(fb.pixel(fx, fy), expected);
        }
    }
    CHECK(fb.guards_intact());
}

DisplayState mode_state(u16 width, u16 height) {
    DisplayState state;
    state.mode_width = width;
    state.mode_height = height;
    return state;
}

void low_res_screen_is_drawn_four_by_four() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 200);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    const DisplayState state = mode_state(320, 200);
    display.follow_pointer_shape(state);

    guest.set_all_pixels(1);
    guest.set_pixel(1, 0, 2);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});

    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 4; x < 8; ++x) {
            CHECK_EQ(fb.pixel(x, y), 0xFFFFFFu);
        }
    }
    CHECK_EQ(fb.pixel(3, 0), 0u);
    CHECK_EQ(fb.pixel(8, 0), 0u);
    CHECK_EQ(fb.pixel(4, 4), 0u);
    CHECK_EQ(fb.pixel(1279, 799), 0u);
    CHECK(fb.guards_intact());
}

void pal_low_res_screen_rows_are_three_or_four_host_rows_covering_the_box() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 256);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    const DisplayState state = mode_state(320, 256);
    display.follow_pointer_shape(state);

    // Even screen rows are black and odd rows white in the first column, so
    // every run of one colour down the first host column is one screen row.
    guest.set_all_pixels(1);
    for (u32 y = 1; y < 256; y += 2) {
        guest.set_pixel(0, y, 2);
    }
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 255});

    u32 runs = 0;
    u32 run_length = 0;
    for (u32 y = 0; y < 800; ++y) {
        const u32 colour = fb.pixel(0, y);
        CHECK(colour == 0u || colour == 0xFFFFFFu);
        if (y > 0 && colour != fb.pixel(0, y - 1)) {
            CHECK(run_length == 3 || run_length == 4);
            run_length = 0;
        }
        if (run_length == 0) {
            ++runs;
        }
        ++run_length;
    }
    CHECK(run_length == 3 || run_length == 4);
    CHECK_EQ(runs, 256u);
    CHECK(fb.guards_intact());
}

void super_high_res_laced_screen_is_one_by_two() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 1280, 400);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    const DisplayState state = mode_state(1280, 400);
    display.follow_pointer_shape(state);

    guest.set_all_pixels(1);
    guest.set_pixel(1, 0, 2);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 1279, 399});

    CHECK_EQ(fb.pixel(1, 0), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(1, 1), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(2, 0), 0u);
    CHECK_EQ(fb.pixel(1, 2), 0u);
    CHECK_EQ(fb.pixel(1279, 799), 0u);
    CHECK(fb.guards_intact());
}

void screen_smaller_than_its_mode_leaves_the_rest_of_the_box_in_border_colour() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 160, 100);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    const DisplayState state = mode_state(320, 200);
    display.follow_pointer_shape(state);

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 159, 99});

    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(639, 399), 0u);
    CHECK_EQ(fb.pixel(640, 0), kBorder);
    CHECK_EQ(fb.pixel(0, 400), kBorder);
    CHECK_EQ(fb.pixel(1279, 799), kBorder);
    CHECK(fb.guards_intact());
}

void changing_the_mode_draws_the_whole_box_and_a_larger_screen_shows_its_top_left() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = mode_state(640, 400);
    display.follow_pointer_shape(state);

    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(1279, 799), 0u);

    // Only the first screen pixel is asked for, but the box holds the picture
    // of the old mode: all of it is drawn.
    guest.set_pixel(319, 199, 2);
    state.mode_width = 320;
    state.mode_height = 200;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 0, 0});
    CHECK_EQ(fb.pixel(3, 3), 0u);
    CHECK_EQ(fb.pixel(4, 0), 0u);
    CHECK_EQ(fb.pixel(1279, 799), 0xFFFFFFu);

    // The 640x400 screen shows its top left 320x200 pixels in the box.
    guest.set_pixel(320, 0, 2);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(1276, 796), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(1279, 799), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(1279, 0), 0u);
    CHECK(fb.guards_intact());
}

void pointer_keeps_its_host_size_in_a_low_res_mode_and_its_place_when_the_mode_changes() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 200);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    DisplayState state = mode_state(320, 200);
    display.follow_pointer_shape(state);
    guest.set_all_pixels(3);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});

    display.move_pointer(guest.machine(), kScreen, 10, 10);
    display.set_pointer_visible(guest.machine(), kScreen, true);

    // Screen (10, 10) is host (40, 40); a pointer pixel is still 2x2 host pixels.
    CHECK_EQ(fb.pixel(40, 40), 0xE04040u);
    CHECK_EQ(fb.pixel(41, 41), 0xE04040u);
    CHECK_EQ(fb.pixel(42, 40), 0xE0E0C0u);
    CHECK_EQ(fb.pixel(43, 41), 0xE0E0C0u);
    CHECK_EQ(fb.pixel(44, 40), 0x6688BBu);
    CHECK_EQ(fb.pixel(39, 39), 0x6688BBu);

    // Moving restores the screen under the old position.
    display.move_pointer(guest.machine(), kScreen, 160, 100);
    CHECK_EQ(fb.pixel(40, 40), 0x6688BBu);
    CHECK_EQ(fb.pixel(640, 400), 0xE04040u);

    // A 640x400 mode puts the pointer on the same place of the monitor.
    state.mode_width = 640;
    state.mode_height = 400;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 0, 0});
    CHECK_EQ(display.pointer_x(), 320);
    CHECK_EQ(display.pointer_y(), 200);
    CHECK(fb.guards_intact());
}


// A framebuffer in memory that counts its reads, and a hash of every byte
// of it, padding and the rest of its last page included.
class TrapScreen {
public:
    TrapScreen(u32 width, u32 height, u32 pitch_bytes, u32 format)
        : trap_(static_cast<usize>(pitch_bytes) * height),
          width_(width),
          height_(height),
          pitch_(pitch_bytes),
          format_(format) {
        std::memset(trap_.base(), 0x11, trap_.size());
    }

    Framebuffer framebuffer() { return Framebuffer(trap_.base(), width_, height_, pitch_, format_); }
    void arm() { trap_.arm(); }
    void disarm() { trap_.disarm(); }
    u64 reads() const { return trap_.reads(); }
    u64 writes() const { return trap_.writes(); }

    // Whether every write noted lay on a pixel inside(x, y) accepts.
    template <typename Inside>
    bool wrote_only(Inside inside) const {
        const u64 noted = writes() < ReadTrap::kWriteLog ? writes() : ReadTrap::kWriteLog;
        for (u64 i = 0; i < noted; ++i) {
            const usize offset = static_cast<usize>(trap_.written(i) - trap_.base());
            if (!inside(static_cast<i64>(offset % pitch_ / 4), static_cast<i64>(offset / pitch_))) {
                return false;
            }
        }
        return writes() <= ReadTrap::kWriteLog;
    }

    // The mapping is a whole number of pages, so of whole words.
    u64 hash() const {
        u64 value = 0xcbf29ce484222325ull;
        for (usize i = 0; i < trap_.size(); i += 8) {
            u64 word;
            std::memcpy(&word, trap_.base() + i, sizeof(word));
            value = (value ^ word) * 0x100000001b3ull;
            value ^= value >> 29;
        }
        return value;
    }

private:
    ReadTrap trap_;
    u32 width_, height_, pitch_;
    u32 format_;
};

struct Drawn {
    u64 hash;
    u64 reads;
};

// One step of a run. Steps that write much run unarmed, as each armed
// access costs a trap; the picture after every step still goes into the hash.
struct Stage {
    bool armed;
    std::function<void()> run;
};

Drawn draw_with_trap(TrapScreen& fb, const std::vector<Stage>& stages) {
    Drawn drawn{0xcbf29ce484222325ull, 0};
    for (const Stage& stage : stages) {
        if (stage.armed) {
            fb.arm();
        }
        stage.run();
        fb.disarm();
        drawn.reads += fb.reads();
        drawn.hash = (drawn.hash ^ fb.hash()) * 0x100000001b3ull;
    }
    return drawn;
}

void pattern_screen(Guest& guest) {
    guest.set_all_pixels(3);
    for (u32 x = 0; x < 640; ++x) {
        guest.set_pixel(x, x * 400 / 640, 1);
        guest.set_pixel(x, (x * 7) % 400, 2);
        guest.set_pixel(x, 399, 0);
    }
    for (u32 y = 0; y < 400; ++y) {
        guest.set_pixel(0, y, 2);
        guest.set_pixel(639, y, 1);
    }
}

// An Amiga screen drawn, the pointer shown and moved over it in steps, to the
// edges of the screen and past them. A framebuffer of up to 16000 pixels
// is drawn in full under the trap, a larger one only in small steps.
Drawn amiga_pointer_run(u32 width, u32 height, u32 pitch_bytes, u32 format,
                        bool shadowed = false) {
    TrapScreen fb(width, height, pitch_bytes, format);
    Guest guest;
    pattern_screen(guest);
    AmigaDisplay display;
    std::vector<u32> shadow(shadowed ? static_cast<usize>(width) * height : 0);
    std::vector<u8> dirty(shadowed ? height : 0);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    Machine& m = guest.machine();
    const bool small = width * height <= 16000;
    auto at = [&](bool armed, i32 x, i32 y) {
        return Stage{armed, [&display, &m, x, y] { display.move_pointer(m, kScreen, x, y); }};
    };
    const std::vector<Stage> stages = {
        {small,
         [&] {
             display.init(fb.framebuffer());
             refresh(display, m, kScreen, Rect{0, 0, 639, 399});
         }},
        {true, [&] { display.set_pointer_visible(m, kScreen, true); }},
        at(true, 1, 1),
        at(true, 4, 7),
        at(false, 300, 200),
        at(true, 301, 201),
        at(true, 303, 200),
        at(false, 630, 390),
        at(true, 634, 395),
        at(true, 639, 399),
        at(true, 636, 397),
        at(false, 8, 4),
        at(true, 1, 1),
        at(true, -3, -3),
        at(true, 0, 0),
        at(false, 639, 2),
        at(true, 637, 0),
        at(false, 2, 399),
        at(true, 0, 398),
        {true, [&] { display.set_pointer_visible(m, kScreen, false); }},
    };
    return draw_with_trap(fb, stages);
}

Drawn deep_pointer_run(u32 width, u32 height, u32 mode_width, u32 mode_height,
                       bool shadowed = false) {
    TrapScreen fb(width, height, width * 4, kBgrx);
    DeepGuest guest(mode_width, mode_height);
    for (u32 x = 0; x < mode_width; ++x) {
        guest.set_pixel(x, x * mode_height / mode_width, 0xFFFF0000u);
        guest.set_pixel(x, mode_height - 1, 0xFF00FF00u);
    }
    AmigaDisplay display;
    std::vector<u32> shadow(shadowed ? static_cast<usize>(width) * height : 0);
    std::vector<u8> dirty(shadowed ? height : 0);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state;
    state.mode_width = mode_width;
    state.mode_height = mode_height;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    Machine& m = guest.machine();
    const i32 right = static_cast<i32>(mode_width) - 1;
    const i32 bottom = static_cast<i32>(mode_height) - 1;
    auto at = [&](bool armed, i32 x, i32 y) {
        return Stage{armed, [&display, &m, x, y] { display.move_pointer(m, kScreen, x, y); }};
    };
    const std::vector<Stage> stages = {
        {false,
         [&] {
             display.init(fb.framebuffer());
             display.follow_pointer_shape(state);
             refresh(display, m, kScreen, Rect{0, 0, right, bottom});
         }},
        {true, [&] { display.set_pointer_visible(m, kScreen, true); }},
        at(true, 1, 1),
        at(true, 3, 2),
        at(false, right / 2, bottom / 2),
        at(true, right / 2 + 1, bottom / 2),
        at(false, right - 1, bottom - 1),
        at(true, right, bottom),
        at(true, right + 2, bottom + 2),
        at(false, 1, bottom - 1),
        at(true, 0, bottom),
    };
    return draw_with_trap(fb, stages);
}

// The hash is that of the picture the display drew before it stopped reading
// video memory, byte for byte.
void expect_old_picture(const Drawn& drawn, u64 hash) {
    CHECK_EQ(drawn.reads, 0u);
    CHECK_EQ(drawn.hash, hash);
}

// The chip set's picture drawn into the back buffer and presented, with rows
// put between the presents.
Drawn chipset_present_run(u32 width, u32 height, u32 pitch_bytes, u32 format) {
    TrapScreen fb(width, height, pitch_bytes, format);
    AmigaDisplay display;
    std::vector<u32> shadow(static_cast<usize>(width) * height);
    std::vector<u8> dirty(height);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    std::vector<u32> row(160);
    auto fill_row = [&row](u32 rgb) {
        for (u32& pixel : row) {
            pixel = rgb;
        }
    };
    const Fit fit = fit_square(width, height, 80, 50);
    const std::vector<Stage> stages = {
        {false,
         [&] {
             display.init(fb.framebuffer());
             CHECK(display.draw_chipset_if_idle(160, 50, 80, [&](auto put, bool whole) {
                 CHECK(whole);
                 for (u32 r = 0; r < 50; ++r) {
                     fill_row(0x010203u * (r + 1));
                     put(r, row.data());
                 }
             }));
         }},
        {true, [&] { CHECK_EQ(display.present_chipset_if_idle(), u64{fit.width} * fit.height); }},
        {true,
         [&] {
             CHECK(display.draw_chipset_if_idle(160, 50, 80, [&](auto put, bool whole) {
                 CHECK(!whole);
                 fill_row(0x102030u);
                 CHECK_EQ(put(10, row.data()), 0u);
                 fill_row(0x405060u);
                 CHECK_EQ(put(30, row.data()), 0u);
             }));
         }},
        {true, [&] { CHECK_EQ(display.present_chipset_if_idle(), u64{fit.width} * 4); }},
    };
    return draw_with_trap(fb, stages);
}

// Drawing and moving the pointer leaves the same pictures as ever, with a
// shadow or without, and reads no byte of the framebuffer; so do drawing
// chip set rows into the back buffer and presenting them.
void drawing_and_moving_the_pointer_never_reads_the_framebuffer() {
    if (!ReadTrap::supported()) {
        return;
    }
    for (const bool shadowed : {false, true}) {
        expect_old_picture(amiga_pointer_run(1280, 800, 1280 * 4, kBgrx, shadowed),
                           0x821f8889821f5a4full);
        expect_old_picture(
            amiga_pointer_run(1280, 800, 1280 * 4 + 96, kFramebufferRgbx8, shadowed),
            0xdac08efcf8172812ull);
        expect_old_picture(amiga_pointer_run(1000, 700, 1000 * 4, kBgrx, shadowed),
                           0x8b96919fb9b72b0full);
        expect_old_picture(
            amiga_pointer_run(641, 401, 641 * 4 + 12, kFramebufferRgbx8, shadowed),
            0x8c969d1dfd2ef3b5ull);
        expect_old_picture(amiga_pointer_run(320, 200, 320 * 4, kBgrx, shadowed),
                           0xd034e1ab35bafafeull);
        expect_old_picture(amiga_pointer_run(640, 400, 640 * 4, kBgrx, shadowed),
                           0x30cd09df1d621767ull);
        expect_old_picture(deep_pointer_run(640, 400, 80, 60, shadowed), 0x43804632ac6f7a97ull);
        expect_old_picture(deep_pointer_run(500, 300, 320, 200, shadowed),
                           0xd5fcac9400bde55aull);
    }
    CHECK_EQ(chipset_present_run(160, 100, 160 * 4, kBgrx).reads, 0u);
    CHECK_EQ(chipset_present_run(160, 100, 160 * 4 + 12, kFramebufferRgbx8).reads, 0u);
}

// A small generator of pseudo random numbers, the same run every time.
class Lcg {
public:
    explicit Lcg(u64 seed) : state_(seed) {}

    u32 next(u32 bound) {
        state_ = state_ * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<u32>((state_ >> 33) % bound);
    }

    i32 between(i32 low, i32 high) { return low + static_cast<i32>(next(high - low + 1)); }

private:
    u64 state_;
};

void random_shape(Lcg& random, PointerShape& shape) {
    shape = PointerShape{};
    shape.width = static_cast<u16>(random.between(1, 20));
    shape.height = static_cast<u16>(random.between(1, 20));
    shape.hot_x = static_cast<i16>(random.next(shape.width));
    shape.hot_y = static_cast<i16>(random.next(shape.height));
    for (u32 y = 0; y < shape.height; ++y) {
        for (u32 x = 0; x < shape.width; ++x) {
            shape.pixels[y][x] = static_cast<u8>(random.next(2) == 0 ? 0 : random.between(1, 3));
        }
    }
    for (u32 colour = 1; colour < 4; ++colour) {
        shape.rgb[colour] = random.next(0x1000000);
    }
}

// What the framebuffer of a display without a shadow shows when it draws the
// whole screen with the pointer where shown has it.
std::vector<u8> drawn_afresh(const AmigaDisplay& shown, const DisplayState& state, Machine& m,
                             u32 width, u32 height, u32 pitch_bytes, u32 format) {
    Screen fb(width, height, pitch_bytes, format);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 4095, 4095});
    display.move_pointer(m, kScreen, shown.pointer_x(), shown.pointer_y());
    display.set_pointer_visible(m, kScreen, shown.pointer_visible());
    return fb.snapshot();
}

// The screen's changes as the system makes them: a change of pixels, the
// palette, the mode or the screen in front is followed by a refresh of what
// changed, and the pointer moves, hides, shows, changes its shape and goes
// under the system monitor and back. After every step the framebuffer holds,
// byte for byte, what a display drawing everything afresh shows.
void the_overlay_shows_what_a_full_redraw_shows(u32 width, u32 height, u32 pitch_bytes,
                                                u32 format, u64 seed) {
    Screen fb(width, height, pitch_bytes, format);
    Guest guest(3);
    Machine& m = guest.machine();
    pattern_screen(guest);
    std::vector<u32> shadow(static_cast<usize>(width) * height);
    std::vector<u8> dirty(height);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state;
    PointerShape shapes[2];
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    display.set_pointer_visible(m, kScreen, true);
    Lcg random(seed);
    const Rect whole{0, 0, 639, 399};
    u32 mismatches = 0;
    for (u32 step = 0; step < 160; ++step) {
        const u32 op = random.next(16);
        if (op < 3) {
            display.move_pointer(m, kScreen, random.between(-30, 660), random.between(-30, 420));
        } else if (op < 6) {
            const AmigaDisplay::PointerAt at{random.between(-30, 660), random.between(-30, 420)};
            CHECK(display.move_pointer_if_idle([at] { return at; }));
        } else if (op < 10) {
            const i32 x = random.between(0, 620);
            const i32 y = random.between(0, 380);
            const Rect dirty{x, y, x + random.between(0, 40), y + random.between(0, 30)};
            const u32 pen = random.next(8);
            for (i32 py = dirty.y0; py <= dirty.y1 && py < 400; ++py) {
                for (i32 px = dirty.x0; px <= dirty.x1 && px < 640; ++px) {
                    if (random.next(3) != 0) {
                        guest.set_pixel(static_cast<u32>(px), static_cast<u32>(py), pen);
                    }
                }
            }
            refresh(display, m, kScreen, dirty);
        } else if (op == 10) {
            // A new shape, the arrow, or the colours of the shape shown
            // changed in place, as the pointer's preferences do.
            const u32 which = random.next(4);
            if (which < 2) {
                random_shape(random, shapes[which]);
                state.pointer = &shapes[which];
            } else if (which == 2 || state.pointer == nullptr) {
                state.pointer = nullptr;
            } else {
                PointerShape& shown = state.pointer == &shapes[0] ? shapes[0] : shapes[1];
                shown.rgb[random.between(1, 3)] = random.next(0x1000000);
            }
            const i32 x = random.between(0, 600);
            const i32 y = random.between(0, 380);
            refresh(display, m, kScreen, Rect{x, y, x + 10, y + 10});
        } else if (op == 11) {
            display.set_pointer_visible(m, kScreen, !display.pointer_visible());
        } else if (op == 12) {
            guest.set_rgb24(random.next(8), random.next(0x1000000));
            refresh(display, m, kScreen, whole);
        } else if (op == 13) {
            constexpr u16 kModes[][2] = {{640, 400}, {320, 200}, {640, 200}, {320, 256}};
            const u32 mode = random.next(4);
            state.mode_width = kModes[mode][0];
            state.mode_height = kModes[mode][1];
            refresh(display, m, kScreen, whole);
        } else if (op == 14) {
            refresh(display, m, 0, whole);
            refresh(display, m, kScreen, whole);
        } else {
            display.set_covered(true);
            fb.fill_inside(display.box_x(), display.box_y(), 200, 150, 0x5A);
            display.move_pointer(m, kScreen, random.between(0, 639), random.between(0, 399));
            guest.set_pixel(random.next(640), random.next(400), random.next(8));
            refresh(display, m, kScreen, whole);
            display.set_covered(false);
            refresh(display, m, kScreen, whole);
        }
        if (fb.snapshot() != drawn_afresh(display, state, m, width, height, pitch_bytes, format)) {
            if (mismatches++ == 0) {
                std::fprintf(stderr, "overlay differs after step %u, operation %u\n", step, op);
            }
        }
    }
    CHECK_EQ(mismatches, 0u);
    CHECK(fb.guards_intact());
}

void the_overlay_shows_what_a_full_redraw_shows() {
    the_overlay_shows_what_a_full_redraw_shows(1280, 800, 1280 * 4 + 64, kBgrx, 1);
    the_overlay_shows_what_a_full_redraw_shows(1000, 700, 1000 * 4, kFramebufferRgbx8, 2);
    the_overlay_shows_what_a_full_redraw_shows(641, 401, 641 * 4 + 12, kBgrx, 3);
    the_overlay_shows_what_a_full_redraw_shows(1920, 1080, 1920 * 4, kBgrx, 4);
}

// A deep screen keeps the pointer over its own pixels in the same way.
void the_overlay_over_a_deep_screen_shows_what_a_full_redraw_shows() {
    constexpr u32 kWidth = 500;
    constexpr u32 kHeight = 300;
    Screen fb(kWidth, kHeight, kWidth * 4, kBgrx);
    DeepGuest guest(320, 200);
    Machine& m = guest.machine();
    std::vector<u32> shadow(kWidth * kHeight);
    std::vector<u8> dirty(kHeight);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state;
    state.mode_width = 320;
    state.mode_height = 200;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 319, 199});
    display.set_pointer_visible(m, kScreen, true);
    Lcg random(5);
    u32 mismatches = 0;
    for (u32 step = 0; step < 120; ++step) {
        if (random.next(2) == 0) {
            display.move_pointer(m, kScreen, random.between(-20, 340), random.between(-20, 220));
        } else {
            const i32 x = random.between(0, 300);
            const i32 y = random.between(0, 180);
            const u32 argb = 0xFF000000u | random.next(0x1000000);
            for (i32 py = y; py < y + 12; ++py) {
                for (i32 px = x; px < x + 16; ++px) {
                    guest.set_pixel(static_cast<u32>(px), static_cast<u32>(py), argb);
                }
            }
            refresh(display, m, kScreen, Rect{x, y, x + 15, y + 11});
        }
        if (fb.snapshot() != drawn_afresh(display, state, m, kWidth, kHeight, kWidth * 4, kBgrx)) {
            ++mismatches;
        }
    }
    CHECK_EQ(mismatches, 0u);
}

// The timer interrupt moves the pointer over the shadow when nobody draws,
// and otherwise leaves it for a later tick: while the display is held, as
// by a refresh on another processor, while it is covered, and without a
// shadow, it draws nothing.
void the_interrupt_moves_the_pointer_only_when_the_display_is_idle() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(3);
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    display.set_pointer_visible(m, kScreen, true);
    using At = AmigaDisplay::PointerAt;

    CHECK(display.move_pointer_if_idle([] { return At{30, 40}; }));
    CHECK_EQ(display.pointer_x(), 30);
    CHECK_EQ(fb.pixel(60, 80), 0xE04040u);
    CHECK_EQ(fb.pixel(20, 20), 0x6688BBu);

    bool moved_while_held = true;
    display.move_pointer_to(m, kScreen, [&] {
        moved_while_held = display.move_pointer_if_idle([] { return At{100, 100}; });
        return At{31, 41};
    });
    CHECK(!moved_while_held);
    CHECK_EQ(display.pointer_x(), 31);
    CHECK_EQ(fb.pixel(62, 82), 0xE04040u);
    CHECK_EQ(fb.pixel(200, 200), 0x6688BBu);
    CHECK(display.move_pointer_if_idle([] { return At{100, 100}; }));
    CHECK_EQ(fb.pixel(200, 200), 0xE04040u);
    CHECK_EQ(fb.pixel(62, 82), 0x6688BBu);

    display.set_covered(true);
    const std::vector<u8> covered = fb.snapshot();
    CHECK(!display.move_pointer_if_idle([] { return At{5, 5}; }));
    CHECK(fb.snapshot() == covered);
    display.set_covered(false);
    CHECK(!display.drawing());

    Screen plain_fb(1280, 800, 1280 * 4, kBgrx);
    AmigaDisplay plain;
    plain.init(plain_fb.framebuffer());
    refresh(plain, m, kScreen, Rect{0, 0, 639, 399});
    plain.set_pointer_visible(m, kScreen, true);
    const std::vector<u8> before = plain_fb.snapshot();
    CHECK(!plain.move_pointer_if_idle([] { return At{50, 50}; }));
    CHECK(plain_fb.snapshot() == before);
}

// The host pixels the 16x16 default pointer may cover at x, y of a 640x400
// screen on a 1280x800 framebuffer, two host pixels to a pointer pixel.
bool under_default_pointer(i32 x, i32 y, i64 px, i64 py) {
    return px >= 2 * x && px < 2 * x + 32 && py >= 2 * y && py < 2 * y + 32;
}

// With a shadow a move writes only where the pointer was and where it goes,
// whatever the distance, at the edges too, and reads nothing.
void a_shadowed_move_writes_only_the_old_and_new_pointer() {
    if (!ReadTrap::supported()) {
        return;
    }
    TrapScreen fb(1280, 800, 1280 * 4 + 64, kBgrx);
    Guest guest;
    pattern_screen(guest);
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    display.set_pointer_visible(m, kScreen, true);
    const struct {
        i32 x, y;
    } path[] = {{1, 1}, {4, 7}, {300, 200}, {303, 201}, {634, 395}, {639, 399}, {-3, -3},
                {0, 0}, {637, 0}, {0, 398}, {320, 200}, {320, 200}, {5, 390}};
    i32 x = 0;
    i32 y = 0;
    bool from_interrupt = false;
    for (const auto& to : path) {
        fb.arm();
        if (from_interrupt) {
            CHECK(display.move_pointer_if_idle([&] { return AmigaDisplay::PointerAt{to.x, to.y}; }));
        } else {
            display.move_pointer(m, kScreen, to.x, to.y);
        }
        fb.disarm();
        from_interrupt = !from_interrupt;
        CHECK_EQ(fb.reads(), 0u);
        CHECK(to.x == x && to.y == y ? fb.writes() == 0 : fb.writes() > 0);
        CHECK(fb.wrote_only([&](i64 px, i64 py) {
            return under_default_pointer(x, y, px, py) || under_default_pointer(to.x, to.y, px, py);
        }));
        x = to.x;
        y = to.y;
    }
}

// Rows put while a frame is drawn go to the back buffer and reach the
// framebuffer only when presented.
void chipset_rows_wait_for_the_present() {
    Screen fb(640, 512, 640 * 4, kBgrx);
    AmigaDisplay display;
    std::vector<u32> shadow(640 * 512);
    std::vector<u8> dirty(512);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    std::vector<u32> row(320, 0x112233u);
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        CHECK(whole);
        for (u32 r = 0; r < 100; ++r) {
            CHECK_EQ(put(r, row.data()), 0u);
        }
    }));
    // 320 by 100 square pixels on 640 by 512: 640 by 200 rows from row 156.
    // Until the first present the screen shown before stays, borders too.
    const u32 before = fb.pixel(0, 0);
    CHECK(before != 0);
    CHECK_EQ(fb.pixel(0, 156), before);
    CHECK_EQ(fb.pixel(639, 355), before);
    CHECK_EQ(fb.pixel(639, 511), before);
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 200u);
    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK_EQ(fb.pixel(639, 511), 0u);
    CHECK_EQ(fb.pixel(0, 156), 0x112233u);
    CHECK_EQ(fb.pixel(639, 355), 0x112233u);
    CHECK_EQ(fb.pixel(0, 155), 0u);
    CHECK_EQ(fb.pixel(0, 356), 0u);
    CHECK_EQ(display.present_chipset_if_idle(), 0u);
    CHECK(!display.take_unbuffered_note());
    CHECK(fb.guards_intact());
}

// A present copies only the host rows put since the last one, each once,
// and puts down the colour a row was put with last.
void a_present_copies_only_the_rows_put_since_the_last() {
    Screen fb(640, 512, 640 * 4, kBgrx);
    AmigaDisplay display;
    std::vector<u32> shadow(640 * 512);
    std::vector<u8> dirty(512);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    std::vector<u32> row(320);
    const auto fill = [&row](u32 rgb) {
        for (u32& pixel : row) {
            pixel = rgb;
        }
    };
    // 320 by 100 square pixels on 640 by 512: two host rows a chipset row.
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        CHECK(whole);
        fill(0x001122u);
        CHECK_EQ(put(10, row.data()), 0u);
        fill(0x334455u);
        CHECK_EQ(put(20, row.data()), 0u);
    }));
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 200u);
    CHECK_EQ(fb.pixel(0, 176), 0x001122u);
    CHECK_EQ(fb.pixel(0, 177), 0x001122u);
    CHECK_EQ(fb.pixel(0, 196), 0x334455u);
    CHECK_EQ(fb.pixel(0, 197), 0x334455u);
    const std::vector<u8> before = fb.snapshot();
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        CHECK(!whole);
        fill(0x667788u);
        CHECK_EQ(put(10, row.data()), 0u);
        fill(0x99AABBu);
        CHECK_EQ(put(10, row.data()), 0u);
    }));
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 2u);
    const std::vector<u8> after = fb.snapshot();
    CHECK_EQ(fb.pixel(0, 176), 0x99AABBu);
    CHECK_EQ(fb.pixel(639, 177), 0x99AABBu);
    CHECK_EQ(fb.pixel(0, 196), 0x334455u);
    u32 differing_rows = 0;
    for (u32 y = 0; y < 512; ++y) {
        differing_rows += std::memcmp(before.data() + static_cast<usize>(y) * 640 * 4,
                                      after.data() + static_cast<usize>(y) * 640 * 4,
                                      640 * 4) != 0
                              ? 1
                              : 0;
    }
    CHECK_EQ(differing_rows, 2u);
    CHECK_EQ(display.present_chipset_if_idle(), 0u);
    CHECK(fb.snapshot() == after);
    CHECK(fb.guards_intact());
}

// A covered display presents nothing and keeps its dirty rows; uncovered,
// the whole box is drawn again and presented.
void a_covered_chipset_presents_nothing() {
    Screen fb(640, 512, 640 * 4, kBgrx);
    AmigaDisplay display;
    std::vector<u32> shadow(640 * 512);
    std::vector<u8> dirty(512);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    std::vector<u32> row(320, 0x112233u);
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        CHECK(whole);
        CHECK_EQ(put(5, row.data()), 0u);
    }));
    display.set_covered(true);
    const std::vector<u8> covered = fb.snapshot();
    CHECK_EQ(display.present_chipset_if_idle(), 0u);
    CHECK(fb.snapshot() == covered);
    CHECK(!display.draw_chipset_if_idle(320, 100, 320, [&](auto, bool) {}));
    CHECK_EQ(display.present_chipset_if_idle(), 0u);
    CHECK(fb.snapshot() == covered);
    display.set_covered(false);
    // The rows marked while covered are still to be presented.
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 200u);
    CHECK_EQ(fb.pixel(0, 156), 0u);
    CHECK_EQ(fb.pixel(0, 166), 0x112233u);
    CHECK_EQ(fb.pixel(0, 167), 0x112233u);
    for (u32& pixel : row) {
        pixel = 0x445566u;
    }
    bool whole_seen = false;
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        whole_seen = whole;
        for (u32 r = 0; r < 100; ++r) {
            CHECK_EQ(put(r, row.data()), 0u);
        }
    }));
    CHECK(whole_seen);
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 200u);
    CHECK_EQ(fb.pixel(0, 156), 0x445566u);
    CHECK_EQ(fb.pixel(639, 355), 0x445566u);
    CHECK(fb.guards_intact());
}

// A new window enters the chip set display whole: the first present clears
// what lies beside its box and copies every row of it, whatever rows the
// frame puts.
void a_new_chipset_fit_presents_the_whole_box() {
    Screen fb(640, 512, 640 * 4, kBgrx);
    AmigaDisplay display;
    std::vector<u32> shadow(640 * 512);
    std::vector<u8> dirty(512);
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    std::vector<u32> row(320, 0x112233u);
    CHECK(display.draw_chipset_if_idle(320, 100, 320, [&](auto put, bool whole) {
        CHECK(whole);
        for (u32 r = 0; r < 100; ++r) {
            CHECK_EQ(put(r, row.data()), 0u);
        }
    }));
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 200u);
    CHECK_EQ(fb.pixel(0, 156), 0x112233u);
    // 320 by 50 square pixels on 640 by 512: 640 by 100 rows from row 206.
    bool whole_seen = false;
    CHECK(display.draw_chipset_if_idle(320, 50, 320, [&](auto put, bool whole) {
        whole_seen = whole;
        for (u32& pixel : row) {
            pixel = 0x445566u;
        }
        CHECK_EQ(put(0, row.data()), 0u);
    }));
    CHECK(whole_seen);
    CHECK_EQ(fb.pixel(0, 156), 0x112233u);
    CHECK_EQ(fb.pixel(0, 206), 0x112233u);
    CHECK_EQ(display.present_chipset_if_idle(), 640u * 100u);
    CHECK_EQ(fb.pixel(0, 156), 0u);
    CHECK_EQ(fb.pixel(639, 355), 0u);
    CHECK_EQ(fb.pixel(0, 206), 0x445566u);
    CHECK_EQ(fb.pixel(639, 207), 0x445566u);
    CHECK_EQ(fb.pixel(0, 208), 0u);
    CHECK_EQ(fb.pixel(0, 305), 0u);
    CHECK(fb.guards_intact());
}

// Leaving the chip set display clears the shadow for the front screen's box,
// which a full refresh rewrites; the pointer then restores front screen
// pixels and not the chip set's.
void leaving_the_chip_set_restores_the_front_screen() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    pattern_screen(guest);
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    display.set_pointer_visible(m, kScreen, true);
    const std::vector<u8> front = fb.snapshot();
    std::vector<u32> row(768, 0xFF0000u);
    CHECK(display.draw_chipset_if_idle(768, 100, 384, [&](auto put, bool whole) {
        CHECK(whole);
        for (u32 r = 0; r < 100; ++r) {
            CHECK_EQ(put(r, row.data()), 0u);
        }
    }));
    CHECK_EQ(display.present_chipset_if_idle(), 1280u * 333u);
    CHECK_EQ(fb.pixel(640, 400), 0xFF0000u);
    CHECK(display.end_chipset_if_idle());
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    CHECK(fb.snapshot() == front);
    display.move_pointer(m, kScreen, 500, 300);
    CHECK(fb.snapshot() == drawn_afresh(display, state, m, 1280, 800, 1280 * 4, kBgrx));
    CHECK(fb.guards_intact());
}


constexpr u32 kPanelRgb = 0x123456;

bool show_panel(AmigaDisplay& display) {
    return display.show_panel_if_idle(100, 20, [](u32, u32* pixels) {
        for (u32 x = 0; x < 100; ++x) {
            pixels[x] = kPanelRgb;
        }
    });
}

// On 1280x800 the panel is twice its size: 200 by 40 from 540, 660.
bool panel_is_whole(Screen& fb) {
    for (u32 y = 660; y < 700; ++y) {
        for (u32 x = 540; x < 740; ++x) {
            if (fb.pixel(x, y) != kPanelRgb) {
                return false;
            }
        }
    }
    return true;
}

// What is drawn under a panel, the pointer too, shows once it is hidden, with
// a shadow from there and without one when the tasks draw the screen again.
void a_panel_lies_over_the_screen_until_hidden() {
    for (const bool with_shadow : {true, false}) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        Guest guest;
        pattern_screen(guest);
        Machine& m = guest.machine();
        std::vector<u32> shadow(1280 * 800);
        std::vector<u8> dirty(800);
        AmigaDisplay display;
        if (with_shadow) {
            display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
        }
        DisplayState state;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        CHECK(!show_panel(display));
        refresh(display, m, kScreen, Rect{0, 0, 639, 399});
        display.set_pointer_visible(m, kScreen, true);
        CHECK(show_panel(display));
        CHECK(panel_is_whole(fb));
        guest.set_pixel(300, 340, 3);
        refresh(display, m, kScreen, Rect{0, 0, 639, 399});
        display.move_pointer(m, kScreen, 310, 338);
        CHECK(panel_is_whole(fb));
        bool redraw = false;
        CHECK(display.hide_panel_if_idle(redraw));
        CHECK_EQ(redraw, !with_shadow);
        if (redraw) {
            refresh(display, m, kScreen, Rect{0, 0, 639, 399});
        }
        CHECK(fb.snapshot() == drawn_afresh(display, state, m, 1280, 800, 1280 * 4, kBgrx));
        CHECK(fb.guards_intact());
    }
}

// The last screen closing under a panel leaves nothing of it.
void a_display_without_a_screen_has_no_panel() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    display.init(fb.framebuffer());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK(show_panel(display));
    refresh(display, guest.machine(), 0, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(640, 680), kBorder);
}

void a_covered_display_has_no_panel() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    pattern_screen(guest);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK(show_panel(display));
    display.set_covered(true);
    Framebuffer over = display.framebuffer();
    over.fill(0x777777);
    CHECK_EQ(fb.pixel(640, 680), 0x777777u);
    CHECK(!show_panel(display));
    bool redraw = false;
    CHECK(display.hide_panel_if_idle(redraw));
    CHECK(!redraw);
    CHECK_EQ(fb.pixel(640, 680), 0x777777u);
}

// The chip set's picture goes on around the panel and comes back under it,
// buffered or not, and the panel is gone when the picture gives way.
void a_panel_lies_over_the_chip_set_picture() {
    for (const bool with_shadow : {true, false}) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        Guest guest;
        guest.set_all_pixels(1);
        Machine& m = guest.machine();
        std::vector<u32> shadow(1280 * 800);
        std::vector<u8> dirty(800);
        AmigaDisplay display;
        if (with_shadow) {
            display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
        }
        display.init(fb.framebuffer());
        refresh(display, m, kScreen, Rect{0, 0, 639, 399});
        const std::vector<u8> front = fb.snapshot();
        const auto draw = [&](u32 rows, u32 rgb) {
            const std::vector<u32> row(640, rgb);
            CHECK(display.draw_chipset_if_idle(640, rows, 640, [&](auto put, bool) {
                for (u32 r = 0; r < rows; ++r) {
                    put(r, row.data());
                }
            }));
            display.present_chipset_if_idle();
        };
        draw(400, 0xFF0000);
        CHECK(show_panel(display));
        draw(400, 0x00FF00);
        CHECK(panel_is_whole(fb));
        CHECK_EQ(fb.pixel(539, 680), 0x00FF00u);
        CHECK_EQ(fb.pixel(740, 680), 0x00FF00u);
        bool redraw = false;
        CHECK(display.hide_panel_if_idle(redraw));
        CHECK(!redraw);
        draw(400, 0x00FF00);
        CHECK_EQ(fb.pixel(640, 680), 0x00FF00u);
        // A picture of another shape takes its place.
        CHECK(show_panel(display));
        draw(300, 0x0000FF);
        CHECK_EQ(fb.pixel(640, 680), 0x0000FFu);
        draw(400, 0xFF0000);
        CHECK(show_panel(display));
        CHECK(display.end_chipset_if_idle());
        refresh(display, m, kScreen, Rect{0, 0, 639, 399});
        CHECK(fb.snapshot() == front);
        CHECK(fb.guards_intact());
    }
}

// Coming back from the chip set's picture, or going from one screen to
// another, the new screen is drawn straight over the old picture: no pixel
// of it shows the border colour on the way.
void no_border_colour_shows_while_the_front_screen_changes() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(1);
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(640, 700), 0u);

    std::atomic<bool> done{false};
    std::atomic<u32> border{0};
    const Framebuffer shown = fb.framebuffer();
    const volatile u32* const watched =
        reinterpret_cast<const volatile u32*>(fb.base() + 700 * 1280 * 4) + 640;
    const u32 value = shown.pixel_value(kBorder);
    std::thread watcher([&] {
        while (!done.load(std::memory_order_relaxed)) {
            if (*watched == value) {
                border.fetch_add(1, std::memory_order_relaxed);
            }
        }
    });
    const std::vector<u32> row(768, 0xFF0000u);
    for (u32 turn = 0; turn < 20; ++turn) {
        if (turn % 2 == 0) {
            CHECK(display.draw_chipset_if_idle(768, 100, 384, [&](auto put, bool) {
                for (u32 r = 0; r < 100; ++r) {
                    (void)put(r, row.data());
                }
            }));
            (void)display.present_chipset_if_idle();
            CHECK(display.end_chipset_if_idle());
        }
        state.mode_width = turn % 4 < 2 ? 320 : 640;
        state.mode_height = turn % 4 < 2 ? 200 : 400;
        refresh(display, m, kScreen, Rect{0, 0, 639, 399});
    }
    done = true;
    watcher.join();
    CHECK_EQ(border.load(), 0u);
}

// One of the chip set's windows as the kernel draws it: its columns and
// rows, its width in pixels, the part shown, and where a normal display of
// lines lines starts in it.
struct ChipWindow {
    u32 rows;
    u32 width;
    WindowFrame frame;
    u32 left;
    u32 top;
    u32 lines;
};

constexpr ChipWindow kChipWindows[] = {
    {256, 320, {320, 256, 0, 0}, 0, 0, 256},
    {286, 384, {366, 280, 18, 6}, 41, 18, 256},
    {200, 320, {320, 200, 0, 0}, 0, 0, 200},
    {241, 384, {366, 236, 18, 5}, 41, 23, 200},
};

constexpr u32 kBlue = 0x224466;

// A guest whose screen of two planes has a pattern without a period that a
// wrong column or row would hide, on colour 0 kBlue.
void pattern_on_blue(Guest& guest, u32 width, u32 height) {
    guest.set_rgb24(0, kBlue);
    Noise noise(7);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            guest.set_pixel(x, y, noise.next(4));
        }
    }
}

u32 blue_pattern_colour(u32 pen) {
    constexpr u32 kColours[] = {kBlue, 0x000000, 0xFFFFFF, 0x6688BB};
    return kColours[pen];
}

DisplayState as_view(u32 width, u32 height) {
    DisplayState state;
    state.mode_width = static_cast<u16>(width);
    state.mode_height = static_cast<u16>(height);
    state.mode_as_view = true;
    return state;
}

// Shows the chip set's picture of a View with the pattern of width by
// height pixels at the top left of the normal display.
void show_pattern_view(AmigaDisplay& display, const ChipWindow& window, u32 width, u32 height) {
    std::vector<std::vector<u32>> rows(window.rows, std::vector<u32>(window.width * 2, kBlue));
    Noise noise(7);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const u32 colour = blue_pattern_colour(noise.next(4));
            const u32 wide = 640 / width;
            for (u32 i = 0; i < wide; ++i) {
                rows[window.top + y][window.left * 2 + x * wide + i] = colour;
            }
        }
    }
    CHECK(display.draw_chipset_if_idle(window.width * 2, window.rows, window.width, window.frame,
                                       [&](auto put, bool) {
                                           for (u32 r = 0; r < window.rows; ++r) {
                                               (void)put(r, rows[r].data());
                                           }
                                       }));
    (void)display.present_chipset_if_idle();
}

// A screen of a program that shows Views lies exactly where the chip set's
// picture has the View: the same bitmap gives the same framebuffer, the
// colour 0 below a short screen and beside an overscan window included.
void a_screen_shown_as_a_view_matches_the_view() {
    struct Size {
        u32 width;
        u32 height;
    };
    for (const Size size : {Size{640, 400}, Size{1280, 800}, Size{1920, 1080}, Size{1366, 768},
                            Size{1280, 1024}}) {
        for (const ChipWindow& window : kChipWindows) {
            for (const u32 width : {320u, 640u}) {
                for (const u32 height : {150u, 200u, window.lines}) {
                    for (const bool buffered : {true, false}) {
                        Screen fb(size.width, size.height, size.width * 4, kBgrx);
                        std::vector<u32> shadow(usize{size.width} * size.height);
                        std::vector<u8> dirty(size.height);
                        Guest guest(kPlanes, width, height);
                        pattern_on_blue(guest, width, height);
                        AmigaDisplay display;
                        if (buffered) {
                            display.set_shadow(shadow.data(), shadow.size(), dirty.data(),
                                               dirty.size());
                        }
                        DisplayState state = as_view(width, window.lines);
                        display.init(fb.framebuffer());
                        display.follow_pointer_shape(state);
                        show_pattern_view(display, window, width, height);
                        const std::vector<u8> view = fb.snapshot();
                        CHECK(display.end_chipset_if_idle());
                        if (!buffered) {
                            // Nothing that is not drawn passes for drawn.
                            fb.fill_inside(0, 0, size.width, size.height, 0x55);
                        }
                        refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
                        CHECK(fb.snapshot() == view);
                        CHECK(fb.guards_intact());
                    }
                }
            }
        }
    }
}

// The place is taken and left with the same screen, also where the box
// stays as it was, and never by a deep screen or one no normal display
// holds.
void a_screen_goes_to_the_place_of_a_view_and_back() {
    // A screen of the border's own grey takes its place as one of another.
    for (const auto& [height, colour0] : {std::pair{200u, kBlue}, std::pair{256u, kBlue},
                                          std::pair{200u, kBorder}, std::pair{256u, kBorder}}) {
        Screen fb(1280, 1024, 1280 * 4, kBgrx);
        Guest guest(kPlanes, 320, 200);
        pattern_on_blue(guest, 320, 200);
        guest.set_rgb24(0, colour0);
        AmigaDisplay display;
        DisplayState state = as_view(320, height);
        state.mode_as_view = false;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        const std::vector<u8> usual = fb.snapshot();
        state.mode_as_view = true;
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 0, 0});
        if (height == 200) {
            CHECK_EQ(display.box_y(), 112u);
            CHECK_EQ(display.box_height(), 800u);
            CHECK_EQ(fb.pixel(640, 50), 0u);
            CHECK_EQ(fb.pixel(640, 1000), 0u);
        } else {
            CHECK_EQ(display.box_height(), 1024u);
            CHECK_EQ(fb.pixel(640, 1000), colour0);
        }
        state.mode_as_view = false;
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 0, 0});
        CHECK(fb.snapshot() == usual);

        const u32 box_height = display.box_height();
        state.mode_height = 283;
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        const std::vector<u8> large = fb.snapshot();
        state.mode_as_view = true;
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK(fb.snapshot() == large);
        CHECK(box_height != 0);
    }
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    DeepGuest deep(320, 200);
    AmigaDisplay display;
    DisplayState state = as_view(320, 200);
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    state.mode_as_view = false;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, deep.machine(), kScreen, Rect{0, 0, 319, 199});
    const std::vector<u8> before = fb.snapshot();
    state.mode_as_view = true;
    refresh(display, deep.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK(fb.snapshot() == before);
}

// A program that fades colour 0 has all of it change, whatever part of the
// screen is drawn.
void a_changed_colour_0_shows_beside_and_below_the_screen() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 200);
    pattern_on_blue(guest, 320, 200);
    AmigaDisplay display;
    DisplayState state = as_view(320, 256);
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    show_pattern_view(display, kChipWindows[1], 320, 200);
    CHECK(display.end_chipset_if_idle());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK_EQ(fb.pixel(640, 740), kBlue);
    CHECK_EQ(fb.pixel(640, 10), kBlue);
    CHECK_EQ(fb.pixel(150, 400), kBlue);
    CHECK_EQ(fb.pixel(50, 400), 0u);
    guest.set_rgb24(0, 0x886644);
    refresh(display, guest.machine(), kScreen, Rect{5, 5, 5, 5});
    CHECK_EQ(fb.pixel(640, 740), 0x886644u);
    CHECK_EQ(fb.pixel(640, 10), 0x886644u);
    CHECK_EQ(fb.pixel(150, 400), 0x886644u);
    CHECK_EQ(fb.pixel(50, 400), 0u);
}

// Each of two screens has its own colour 0 below its last row, and the
// upper one's shows above both.
void stacked_screens_each_show_their_colour_0() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 100);
    guest.set_rgb24(0, kBlue);
    guest.set_all_pixels(1);
    guest.add_screen(kScreen2, kPlanes2, 2, 50);
    guest.use_other_colours(kScreen2, 0x0C40);
    AmigaDisplay display;
    DisplayState state = as_view(320, 200);
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 90, 320, 200, false,
                                 PixFmt::Lut8};
    state.shown[1] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 10, 320, 200, false,
                                 PixFmt::Lut8};
    state.shown_count = 2;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 99});
    CHECK_EQ(fb.pixel(640, 5 * 4), 0xCC4400u);     // above both
    CHECK_EQ(fb.pixel(640, 30 * 4), 0xFFFFFFu);    // the screen behind
    CHECK_EQ(fb.pixel(640, 75 * 4), 0xCC4400u);    // below it
    CHECK_EQ(fb.pixel(640, 120 * 4), 0x000000u);   // the front screen
    CHECK_EQ(fb.pixel(640, 195 * 4), kBlue);       // below that
}

// In a place inside an overscan picture two screens change over at the same
// host rows as two ViewPorts do.
void stacked_screens_change_over_where_viewports_do() {
    for (const ChipWindow& window : kChipWindows) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        Guest guest(kPlanes, 320, window.lines);
        guest.set_rgb24(0, kBlue);
        guest.set_all_pixels(1);
        guest.add_screen(kScreen2, kPlanes2, 2, window.lines);
        AmigaDisplay display;
        DisplayState state = as_view(320, window.lines);
        const u16 lines = static_cast<u16>(window.lines);
        state.shown[1] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 0, 320, lines, false,
                                     PixFmt::Lut8};
        state.shown_count = 2;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        u32 wrong = 0;
        for (u32 top = 1; top < window.lines; top += 7) {
            const std::vector<u32> white(window.width * 2, 0xFFFFFF);
            const std::vector<u32> black(window.width * 2, 0);
            CHECK(display.draw_chipset_if_idle(
                window.width * 2, window.rows, window.width, window.frame, [&](auto put, bool) {
                    for (u32 row = 0; row < window.rows; ++row) {
                        (void)put(row, row < window.top + top ? white.data() : black.data());
                    }
                }));
            (void)display.present_chipset_if_idle();
            std::vector<u32> view(800);
            for (u32 y = 0; y < 800; ++y) {
                view[y] = fb.pixel(640, y);
            }
            CHECK(display.end_chipset_if_idle());
            state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, static_cast<u16>(top),
                                         320, lines, false, PixFmt::Lut8};
            refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 255});
            for (u32 y = display.box_y(); y < display.box_y() + display.box_height(); ++y) {
                wrong += fb.pixel(640, y) != view[y] ? 1 : 0;
            }
        }
        CHECK_EQ(wrong, 0u);
    }
}

// What covered the display drew over all of it: the first refresh after it
// brings back what lies beside and below the screen as well.
void uncovering_repaints_beside_and_below_the_screen() {
    for (const bool view : {false, true}) {
        Screen fb(1920, 1080, 1920 * 4, kBgrx);
        Guest guest(kPlanes, 320, 200);
        pattern_on_blue(guest, 320, 200);
        AmigaDisplay display;
        DisplayState state = as_view(320, 256);
        state.mode_as_view = view;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        const std::vector<u8> before = fb.snapshot();
        display.set_covered(true);
        fb.fill_inside(0, 0, 1920, 1080, 0x55);
        display.set_covered(false);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 4095, 4095});
        CHECK(fb.snapshot() == before);
    }
}

// A screen whose planes cannot be read leaves nothing of the picture before.
void an_unreadable_screen_shows_the_background() {
    for (const bool view : {false, true}) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        Guest guest(kPlanes, 320, 200);
        pattern_on_blue(guest, 320, 200);
        AmigaDisplay display;
        DisplayState state = as_view(320, 200);
        state.mode_as_view = view;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        show_pattern_view(display, kChipWindows[2], 320, 200);
        CHECK(display.end_chipset_if_idle());
        guest.lose_planes();
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        u32 other = 0;
        for (u32 y = 0; y < 800; ++y) {
            for (u32 x = 0; x < 1280; ++x) {
                other += fb.pixel(x, y) != (view ? kBlue : kBorder) ? 1 : 0;
            }
        }
        CHECK_EQ(other, 0u);
    }
}

// After no screen, one in the same place has its surroundings drawn again.
void a_screen_after_none_gets_its_surroundings() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 200);
    pattern_on_blue(guest, 320, 200);
    AmigaDisplay display;
    DisplayState state = as_view(320, 256);
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    show_pattern_view(display, kChipWindows[1], 320, 200);
    CHECK(display.end_chipset_if_idle());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    const std::vector<u8> before = fb.snapshot();
    refresh(display, guest.machine(), 0, Rect{0, 0, 319, 199});
    CHECK_EQ(fb.pixel(150, 400), kBorder);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK(fb.snapshot() == before);
}

// The chip set's picture leaves nothing beside a screen that is not shown
// as a View, though its box is where it was.
void an_ordinary_screen_clears_the_picture_beside_it() {
    Screen fb(1920, 1080, 1920 * 4, kBgrx);
    Guest guest(kPlanes, 320, 200);
    pattern_on_blue(guest, 320, 200);
    AmigaDisplay display;
    DisplayState state = as_view(320, 256);
    state.mode_as_view = false;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    const std::vector<u8> before = fb.snapshot();
    show_pattern_view(display, kChipWindows[1], 320, 200);
    CHECK(fb.snapshot() != before);
    CHECK(display.end_chipset_if_idle());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK(fb.snapshot() == before);
}

// A deep screen whose pixels cannot be read leaves nothing either.
void an_unreadable_deep_screen_is_black() {
    for (const bool lost : {true, false}) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        DeepGuest guest(320, 200);
        AmigaDisplay display;
        DisplayState state;
        state.mode_width = 320;
        state.mode_height = 200;
        state.mode_deep = true;
        state.mode_fmt = PixFmt::Argb32;
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        show_pattern_view(display, kChipWindows[2], 320, 200);
        CHECK(display.end_chipset_if_idle());
        if (lost) {
            guest.lose_pixels();
        } else {
            guest.shorten_rows();
        }
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        u32 lit = 0;
        for (u32 y = 0; y < 800; ++y) {
            for (u32 x = 0; x < 1280; ++x) {
                lit += fb.pixel(x, y) != 0 ? 1 : 0;
            }
        }
        CHECK_EQ(lit, 0u);
    }
}

// A screen of twice the columns behind one shown as a View has them where
// the chip set's picture has them.
void a_wider_screen_behind_keeps_its_columns() {
    Screen fb(1920, 1080, 1920 * 4, kBgrx);
    Guest guest(kPlanes, 640, 256);
    pattern_on_blue(guest, 640, 256);
    guest.add_screen(kScreen2, kPlanes2, 1, 256);
    AmigaDisplay display;
    DisplayState state = as_view(320, 256);
    state.shown[0] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 200, 320, 256, false,
                                 PixFmt::Lut8};
    state.shown[1] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 0, 640, 256, false,
                                 PixFmt::Lut8};
    state.shown_count = 2;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    show_pattern_view(display, kChipWindows[1], 640, 256);
    const std::vector<u8> view = fb.snapshot();
    CHECK(display.end_chipset_if_idle());
    refresh(display, guest.machine(), kScreen2, Rect{0, 0, 319, 255});
    const NormalPlace place = normal_place(1920, 1080, kChipWindows[1].frame, 256);
    u32 wrong = 0;
    for (u32 y = 0; y < place.first_row(200, 256); ++y) {
        const usize at = (usize{place.box.y + y} * 1920 + place.box.x) * 4;
        wrong += std::memcmp(fb.base() + at, &view[at], place.box.width * 4) != 0 ? 1 : 0;
    }
    CHECK_EQ(wrong, 0u);
}

// The pixels of the framebuffer that differ from bare: how many, and the
// leftmost column and topmost row of them.
struct Differing {
    u32 left = ~0u;
    u32 top = ~0u;
    u32 count = 0;
    bool operator==(const Differing&) const = default;
};

Differing differing(const Screen& fb, const std::vector<u8>& bare, u32 width) {
    const std::vector<u8> now = fb.snapshot();
    Differing seen;
    for (u32 i = 0; i < now.size() / 4; ++i) {
        if (std::memcmp(&now[usize{i} * 4], &bare[usize{i} * 4], 4) != 0) {
            seen.left = std::min(seen.left, i % width);
            seen.top = std::min(seen.top, i / width);
            ++seen.count;
        }
    }
    return seen;
}

// Over the screens' picture from the chip set the pointer shows, moves
// without leaving anything behind, stays over a new frame and follows the
// front screen's mode. Over a program's View it does not show.
void the_pointer_shows_over_the_screens_chip_set_picture() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 256);
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    DisplayState state = as_view(320, 256);
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    display.set_pointer_visible(m, kScreen, true);
    display.move_pointer(m, kScreen, 100, 100);
    const NormalPlace place = normal_place(1280, 800, kChipWindows[1].frame, 256);
    // One colour, so that every pixel of the pointer is seen.
    const auto show_picture = [&display] {
        show_pattern_view(display, kChipWindows[1], 320, 0);
    };
    show_picture();
    const std::vector<u8> bare = fb.snapshot();
    display.move_pointer(m, kScreen, 110, 100);
    CHECK(fb.snapshot() == bare);

    display.set_chipset_pointer(true);
    (void)display.present_chipset_if_idle();
    const Differing first = differing(fb, bare, 1280);
    CHECK(first.count != 0);
    CHECK_EQ(first.left, place.box.x + place.first_column(110, 320));
    CHECK_EQ(first.top, place.box.y + place.first_row(100, 256));
    for (const i32 at : {111, 130, 20}) {
        if (at == 130) {
            display.move_pointer(m, kScreen, at, at);
        } else {
            CHECK(display.move_pointer_if_idle([at] { return AmigaDisplay::PointerAt{at, at}; }));
        }
        const u32 column = static_cast<u32>(at);
        CHECK((differing(fb, bare, 1280) ==
               Differing{place.box.x + place.first_column(column, 320),
                         place.box.y + place.first_row(column, 256), first.count}));
    }
    const std::vector<u8> pointed = fb.snapshot();
    show_picture();
    CHECK(fb.snapshot() == pointed);

    // A front screen of another mode leaves it there, and moves it in its
    // own pixels from then on.
    state.mode_width = 640;
    show_picture();
    CHECK(fb.snapshot() == pointed);
    display.move_pointer(m, kScreen, 300, 20);
    const Differing moved = differing(fb, bare, 1280);
    CHECK_EQ(moved.left, place.box.x + place.first_column(300, 640));
    CHECK_EQ(moved.count, first.count);

    display.set_chipset_pointer(false);
    (void)display.present_chipset_if_idle();
    CHECK(fb.snapshot() == bare);
    CHECK(display.end_chipset_if_idle());
    refresh(display, m, kScreen, Rect{0, 0, 639, 255});
    CHECK_EQ(display.pointer_x(), 300);
    CHECK_EQ(display.pointer_y(), 20);
    CHECK(fb.guards_intact());
}

// Only a display with a back buffer as large as its framebuffer shows the
// screens by the chip set.
void the_chip_set_shows_screens_only_with_a_back_buffer() {
    Screen home(80, 60, 80 * 4, kBgrx);
    Screen large(1280, 800, 1280 * 4, kBgrx);
    AmigaDisplay without;
    without.init(home.framebuffer());
    CHECK(!without.copper_sink().chipset);

    g_switch_small = &home;
    g_switch_home = &large;
    std::vector<u32> shadow(80 * 60);
    std::vector<u8> dirty(60);
    DeepGuest deep(80, 60);
    Guest guest;
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(home.framebuffer());
    display.set_mode_switch(&fake_switch);
    CHECK(display.copper_sink().chipset);
    CHECK(display.backs_framebuffer());
    DisplayState state;
    state.mode_width = 1280;
    state.mode_height = 800;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    display.follow_pointer_shape(state);
    refresh(display, deep.machine(), kScreen, Rect{0, 0, 79, 59});
    CHECK_EQ(display.framebuffer().width(), 1280u);
    CHECK(!display.backs_framebuffer());
    state = DisplayState{};
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(display.framebuffer().width(), 80u);
    CHECK(display.backs_framebuffer());
}

// The pointer on a screen shown as a View is as large as on others, points
// at the first host pixel of its screen pixel, and leaves nothing behind,
// with a back buffer and without.
void the_pointer_leaves_a_view_like_screen_as_it_was() {
    for (const bool buffered : {true, false}) {
        Screen fb(1280, 800, 1280 * 4, kBgrx);
        Guest guest(kPlanes, 320, 256);
        guest.set_rgb24(0, kBlue);
        std::vector<u32> shadow(1280 * 800);
        std::vector<u8> dirty(800);
        AmigaDisplay display;
        if (buffered) {
            display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
        }
        DisplayState state = as_view(320, 256);
        display.init(fb.framebuffer());
        display.follow_pointer_shape(state);
        // Where the pointer's pixels are, and how many.
        struct Seen {
            u32 left = 1280;
            u32 top = 800;
            u32 count = 0;
        };
        const auto look = [&fb](const std::vector<u8>& bare) {
            const std::vector<u8> now = fb.snapshot();
            Seen seen;
            for (u32 y = 0; y < 800; ++y) {
                for (u32 x = 0; x < 1280; ++x) {
                    const usize at = (usize{y} * 1280 + x) * 4;
                    if (std::memcmp(&now[at], &bare[at], 4) != 0) {
                        seen.left = x < seen.left ? x : seen.left;
                        seen.top = y < seen.top ? y : seen.top;
                        ++seen.count;
                    }
                }
            }
            return seen;
        };
        u32 usual = 0;
        for (const bool view : {false, true}) {
            state.mode_as_view = view;
            if (view) {
                show_pattern_view(display, kChipWindows[1], 320, 256);
                CHECK(display.end_chipset_if_idle());
            }
            refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 255});
            const std::vector<u8> bare = fb.snapshot();
            display.move_pointer(guest.machine(), kScreen, 100, 100);
            display.set_pointer_visible(guest.machine(), kScreen, true);
            if (!view) {
                usual = look(bare).count;
                CHECK(usual != 0);
            }
            for (i32 at = 0; view && at < 200; ++at) {
                display.move_pointer(guest.machine(), kScreen, at, at);
                const Seen seen = look(bare);
                CHECK_EQ(seen.count, usual);
                const NormalPlace place =
                    normal_place(1280, 800, kChipWindows[1].frame, 256);
                CHECK_EQ(seen.left, place.box.x + place.first_column(static_cast<u32>(at), 320));
                CHECK_EQ(seen.top, place.box.y + place.first_row(static_cast<u32>(at), 256));
            }
            display.set_pointer_visible(guest.machine(), kScreen, false);
            CHECK(fb.snapshot() == bare);
        }
        CHECK(fb.guards_intact());
    }
}

}

// A planar screen shows the colour 0 of its ColorMap as that changes.
void a_planar_screen_shows_its_colour_0_from_the_colormap() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 640, 400);
    guest.set_rgb24(0, kBlue);
    guest.set_all_pixels(0);
    guest.set_pixel(1, 0, 1);
    AmigaDisplay display;
    DisplayState state;
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 0, 640, 400, false,
                                 PixFmt::Lut8};
    state.shown_count = 1;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    const std::vector<u8> before = fb.snapshot();
    CHECK_EQ(fb.pixel(0, 0), kBlue);
    CHECK_EQ(fb.pixel(2, 0), 0u);

    guest.set_rgb24(0, 0xFFFFFF);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(2, 0), 0u);

    guest.set_rgb24(0, kBlue);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK(fb.snapshot() == before);
    CHECK(fb.guards_intact());
}

// Two stacked screens show their own colour 0, each behind its own rows
// and above both, and each stays as it was while only the other changes.
void stacked_screens_show_their_own_colour_0() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest(kPlanes, 320, 100);
    guest.set_rgb24(0, kBlue);
    guest.set_all_pixels(1);
    guest.add_screen(kScreen2, kPlanes2, 2, 50);
    guest.use_other_colours(kScreen2, 0x0EEE);
    AmigaDisplay display;
    DisplayState state = as_view(320, 200);
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 90, 320, 200, false,
                                 PixFmt::Lut8};
    state.shown[1] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 10, 320, 200, false,
                                 PixFmt::Lut8};
    state.shown_count = 2;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 99});
    const std::vector<u8> before = fb.snapshot();
    CHECK_EQ(fb.pixel(640, 5 * 4), 0xEEEEEEu);
    CHECK_EQ(fb.pixel(640, 30 * 4), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(640, 75 * 4), 0xEEEEEEu);
    CHECK_EQ(fb.pixel(640, 120 * 4), 0x000000u);
    CHECK_EQ(fb.pixel(640, 195 * 4), kBlue);

    guest.set_rgb24(0, 0xFFFFFF);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 99});
    CHECK_EQ(fb.pixel(640, 5 * 4), 0xEEEEEEu);
    CHECK_EQ(fb.pixel(640, 30 * 4), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(640, 75 * 4), 0xEEEEEEu);
    CHECK_EQ(fb.pixel(640, 120 * 4), 0x000000u);
    CHECK_EQ(fb.pixel(640, 195 * 4), 0xFFFFFFu);

    guest.use_other_colours(kScreen2, 0x0000);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 99});
    CHECK_EQ(fb.pixel(640, 5 * 4), 0x000000u);
    CHECK_EQ(fb.pixel(640, 30 * 4), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(640, 75 * 4), 0x000000u);
    CHECK_EQ(fb.pixel(640, 120 * 4), 0x000000u);
    CHECK_EQ(fb.pixel(640, 195 * 4), 0xFFFFFFu);

    guest.set_rgb24(0, kBlue);
    guest.use_other_colours(kScreen2, 0x0EEE);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 99});
    CHECK(fb.snapshot() == before);
    CHECK(fb.guards_intact());
}

// A deep screen of more than 8 bits a pixel shows its pixels inverted while
// it flashes and in its own colours again afterwards.
void a_flashing_deep_screen_inverts_its_pixels_and_back() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    DeepGuest guest(320, 200);
    guest.set_pixel(0, 0, 0xFFFF0000u);
    guest.set_pixel(319, 199, 0xFF00FF00u);
    AmigaDisplay display;
    DisplayState state;
    state.mode_width = 320;
    state.mode_height = 200;
    state.mode_deep = true;
    state.mode_fmt = PixFmt::Argb32;
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 0, 320, 200, true,
                                 PixFmt::Argb32};
    state.shown_count = 1;
    display.init(fb.framebuffer());
    display.follow_pointer_shape(state);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    const std::vector<u8> before = fb.snapshot();
    CHECK_EQ(fb.pixel(0, 0), 0x00FF0000u);
    CHECK_EQ(fb.pixel(1279, 799), 0x0000FF00u);

    state.shown[0].flash = true;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK_EQ(fb.pixel(0, 0), 0x0000FFFFu);
    CHECK_EQ(fb.pixel(1279, 799), 0x00FF00FFu);

    state.shown[0].flash = false;
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
    CHECK(fb.snapshot() == before);
    CHECK(fb.guards_intact());
}

// Drawing a part of the screen begins with the colours of the rows above it.
void copper_colours_draw_from_the_first_dirty_row() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(1);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CopperTable table = copper_table({{0, 1, false, 0x112233},
                                      {4, 1, false, 0x223344},
                                      {12, 1, true, 0x050607},
                                      {12, 255, false, 0xFFFFFF}});
    CHECK(swap_copper(display, kScreen, &table) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 15, 639, 15});
    CHECK_EQ(fb.pixel(0, 30), 0x253647u);
    CHECK_EQ(fb.pixel(0, 28), 0u);
    refresh(display, guest.machine(), kScreen, Rect{0, 6, 639, 6});
    CHECK_EQ(fb.pixel(0, 12), 0x223344u);
    CHECK_EQ(fb.pixel(0, 10), 0u);
    CHECK(swap_copper(display, kScreen, nullptr) == &table);
    refresh(display, guest.machine(), kScreen, Rect{0, 12, 639, 12});
    CHECK_EQ(fb.pixel(0, 24), 0u);
    CHECK(fb.guards_intact());
}

void the_watch_draws_copper_colours() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    guest.set_all_pixels(1);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CopperTable table = copper_table({{0, 0, false, 0x111111}, {5, 0, false, 0x445566}});
    CHECK(swap_copper(display, kScreen, &table) == nullptr);
    guest.set_pixel(0, 3, 0);
    guest.set_pixel(0, 10, 0);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1u << 20));
    CHECK_EQ(fb.pixel(0, 6), 0x111111u);
    CHECK_EQ(fb.pixel(0, 20), 0x445566u);
    CHECK_EQ(fb.pixel(2, 20), 0u);
    CHECK(fb.guards_intact());
    CHECK(swap_copper(display, kScreen, nullptr) == &table);
}

void each_screen_has_its_own_copper_colours() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(1);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CopperTable one = copper_table({{0, 1, false, 0x112233}});
    CopperTable two = copper_table({{0, 1, false, 0x445566}});
    CopperTable other = copper_table({{0, 1, false, 0x778899}});
    CHECK(swap_copper(display, kScreen, &one) == nullptr);
    CHECK(swap_copper(display, kScreen2, &other) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), 0x112233u);
    CHECK(swap_copper(display, kScreen, &two) == &one);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), 0x445566u);
    CHECK(swap_copper(display, kScreen, nullptr) == &two);
    CHECK(swap_copper(display, kScreen, nullptr) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 0), 0u);
    CHECK(swap_copper(display, kScreen2, nullptr) == &other);
    CHECK(!display.drawing());
    CHECK(fb.guards_intact());
}

DisplayState single_deep_state(PixFmt fmt) {
    DisplayState state{};
    state.mode_width = 320;
    state.mode_height = 200;
    state.mode_deep = true;
    state.mode_fmt = fmt;
    state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 0, 320, 200, true, fmt};
    state.shown_count = 1;
    return state;
}

u32 deep_pixel(PixFmt fmt, u32 pen, u32 rgb) {
    if (fmt == PixFmt::Lut8) {
        return pen;
    }
    return encode_rgb(fmt, static_cast<u8>(rgb >> 16), static_cast<u8>(rgb >> 8),
                      static_cast<u8>(rgb));
}

void white_deep_screen(DeepGuest& guest, PixFmt fmt) {
    guest.set_rgb24(1, 0xFFFFFF);
    const u32 white = deep_pixel(fmt, 1, 0xFFFFFF);
    for (u32 y = 0; y < 200; ++y) {
        for (u32 x = 0; x < 320; ++x) {
            guest.set_pixel(x, y, white);
        }
    }
}

void deep_colours(DeepGuest& guest) {
    guest.set_rgb24(0, 0x0000AA);
    guest.set_rgb24(1, 0xFFFFFF);
    guest.set_rgb24(2, 0xFF0000);
    guest.set_rgb24(3, 0x00FF00);
    guest.set_rgb24(4, 0x0000FF);
}

u32 deep_white(PixFmt fmt) { return deep_pixel(fmt, 1, 0xFFFFFF); }
u32 deep_red(PixFmt fmt) { return deep_pixel(fmt, 2, 0xFF0000); }
u32 deep_green(PixFmt fmt) { return deep_pixel(fmt, 3, 0x00FF00); }
u32 deep_blue(PixFmt fmt) { return deep_pixel(fmt, 4, 0x0000FF); }

void fill_deep(DeepGuest& guest, u32 value) {
    for (u32 y = 0; y < 200; ++y) {
        for (u32 x = 0; x < 320; ++x) {
            guest.set_pixel(x, y, value);
        }
    }
}

void set_deep_row(DeepGuest& guest, u32 y, u32 value) {
    for (u32 x = 0; x < 320; ++x) {
        guest.set_pixel(x, y, value);
    }
}

CopperTable deep_row_table(u32 rows) {
    CopperTable table;
    const CopperRow plain{{0, 0}, 0xFF, 0};
    CHECK(table.rows.resize(rows, plain));
    table.planes = 1;
    return table;
}

void shift_deep_rows(CopperTable& table, u16 shift) {
    for (CopperRow& row : table.rows) {
        row.shift[0] = shift;
    }
}

CopperTable plane_row_table(u32 rows, u32 planes) {
    CopperTable table;
    const CopperRow plain{{0, 0}, 0xFF, 0};
    CHECK(table.rows.resize(rows, plain));
    table.planes = planes;
    return table;
}

void add_planar_sources(CopperTable& table, u32 height, u32 planes, u32 bytes_per_row,
                        u32 repeat_from) {
    for (u32 y = 0; y < height; ++y) {
        const u32 source_row = y < repeat_from ? y : repeat_from;
        for (u32 plane = 0; plane < planes; ++plane) {
            CHECK(table.sources.push_back(CopperSource{source_row * bytes_per_row, false}));
        }
    }
}

void deep_copper_whole_row_colour_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(319, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 199), 0x00FF00u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_mid_line_change_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CopperTable table = copper_table({{20, 1, false, 0x0000FF, 75}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(74, 20), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(75, 20), 0x0000FFu);
        CHECK_EQ(fb.pixel(319, 20), 0x0000FFu);
        CHECK_EQ(fb.pixel(75, 19), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 21), 0x0000FFu);
        CHECK_EQ(fb.pixel(75, 21), 0x0000FFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_refresh_of_one_row_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 60, 319, 60});
        CHECK_EQ(fb.pixel(0, 60), 0x00FF00u);
        CHECK_EQ(fb.pixel(319, 60), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 59), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 61), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
    }
}

void deep_copper_list_on_the_back_screen_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        guest.copy_screen(kScreen2, 200);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        state.shown[0] = ShownScreen{kScreen, kScreen + ndk::sc_BitMap, 100, 320, 200, true, fmt};
        state.shown[1] = ShownScreen{kScreen2, kScreen2 + ndk::sc_BitMap, 0, 320, 200, true, fmt};
        state.shown_count = 2;
        display.follow_pointer_shape(state);
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen2, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 99), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 100), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 199), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen2, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_flash_inverts_the_list_colour_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        state.shown[0].flash = true;
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        const u32 expected = fmt == PixFmt::Lut8 ? 0x00FF00u : (0x00FF00u ^ 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), expected);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
    }
}

void deep_copper_pointer_keeps_its_colours_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        white_deep_screen(guest, fmt);
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        display.move_pointer(guest.machine(), kScreen, 10, 50);
        display.set_pointer_visible(guest.machine(), kScreen, true);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(10, 50), 0x00E04040u);
        CHECK_EQ(fb.pixel(11, 52), 0x00000000u);
        CHECK_EQ(fb.pixel(40, 50), 0x00FF00u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_screens_without_a_table_show_their_pixels_as_before() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        guest.set_rgb24(1, 0xFFFFFF);
        guest.set_rgb24(2, 0xFF0000);
        const u32 white = deep_pixel(fmt, 1, 0xFFFFFF);
        const u32 red = deep_pixel(fmt, 2, 0xFF0000);
        for (u32 y = 0; y < 200; ++y) {
            for (u32 x = 0; x < 320; ++x) {
                guest.set_pixel(x, y, ((x / 16 + y / 16) & 1) != 0 ? red : white);
            }
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        const std::vector<u8> before = fb.snapshot();
        CopperTable table = copper_table({{50, 1, false, 0x00FF00}});
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK(fb.snapshot() != before);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK(fb.snapshot() == before);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_shift_shows_colour_zero_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        guest.set_pixel(0, 50, deep_red(fmt));
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CopperTable table = deep_row_table(200);
        shift_deep_rows(table, 8);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 50), 0x0000AAu);
        CHECK_EQ(fb.pixel(7, 50), 0x0000AAu);
        CHECK_EQ(fb.pixel(8, 50), 0xFF0000u);
        CHECK_EQ(fb.pixel(9, 50), 0xFFFFFFu);

        CopperTable moved = deep_row_table(200);
        shift_deep_rows(moved, 8);
        CopperColour change{0, 0, false, 0x00FF00};
        CHECK(moved.colours.push_back(change));
        CHECK(swap_copper(display, kScreen, &moved) == &table);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(7, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(8, 50), 0xFF0000u);
        CHECK(swap_copper(display, kScreen, nullptr) == &moved);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_repeated_rows_track_bitmap_rows_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        set_deep_row(guest, 50, deep_red(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            const u32 source_row = y < 50 ? y : 50;
            CHECK(table.sources.push_back(CopperSource{source_row * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0xFF0000u);
        CHECK_EQ(fb.pixel(0, 100), 0xFF0000u);
        CHECK_EQ(fb.pixel(0, 199), 0xFF0000u);

        set_deep_row(guest, 50, deep_green(fmt));
        refresh(display, guest.machine(), kScreen, Rect{0, 50, 319, 50});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 100), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 199), 0x00FF00u);

        set_deep_row(guest, 50, deep_blue(fmt));
        refresh(display, guest.machine(), kScreen, Rect{0, 60, 319, 60});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 100), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 199), 0x00FF00u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_skipped_rows_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        set_deep_row(guest, 51, deep_red(fmt));
        set_deep_row(guest, 52, deep_green(fmt));
        set_deep_row(guest, 54, deep_blue(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            const u32 source_row = (y < 50 || y >= 100) ? y : 50 + (y - 50) * 2;
            CHECK(table.sources.push_back(CopperSource{source_row * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 50), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 51), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 52), 0x0000FFu);
        CHECK_EQ(fb.pixel(0, 53), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_rows_going_up_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        set_deep_row(guest, 50, deep_red(fmt));
        set_deep_row(guest, 49, deep_green(fmt));
        set_deep_row(guest, 48, deep_blue(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            const u32 source_row = (y >= 50 && y < 80) ? 100 - y : y;
            CHECK(table.sources.push_back(CopperSource{source_row * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 47), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0xFF0000u);
        CHECK_EQ(fb.pixel(0, 51), 0x00FF00u);
        CHECK_EQ(fb.pixel(0, 52), 0x0000FFu);
        CHECK_EQ(fb.pixel(0, 53), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_pointer_to_second_area_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        for (u32 y = 0; y < 200; ++y) {
            for (u32 x = 0; x < 320; ++x) {
                guest.set_pixel_at(kSecondArea, x, y, deep_red(fmt));
            }
        }
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            CHECK(table.sources.push_back(
                CopperSource{kSecondArea + y * bpr, true}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 0), 0xFF0000u);
        CHECK_EQ(fb.pixel(100, 100), 0xFF0000u);
        CHECK_EQ(fb.pixel(319, 199), 0xFF0000u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void whole_refreshes_draw_rows_from_elsewhere_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            CHECK(table.sources.push_back(CopperSource{kSecondArea + y * bpr, true}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        for (u32 x = 0; x < 320; ++x) {
            guest.set_pixel_at(kSecondArea, x, 100, deep_red(fmt));
        }
        CHECK(fb.pixel(100, 100) != 0xFF0000u);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 318, 199});
        CHECK(fb.pixel(100, 100) != 0xFF0000u);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(100, 100), 0xFF0000u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void whole_refreshes_draw_planes_from_elsewhere() {
    Screen fb(640, 400, 640 * 4, kBgrx);
    Guest guest(2, 640, 400);
    guest.set_all_pixels(1);
    u8* const mem = guest.machine().mem.base;
    std::memset(mem + kPlanes2, 0, 2 * kPlaneBytes);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CopperTable table = plane_row_table(400, 2);
    for (u32 y = 0; y < 400; ++y) {
        for (u32 plane = 0; plane < 2; ++plane) {
            CHECK(table.sources.push_back(
                CopperSource{kPlanes2 + plane * kPlaneBytes + y * kBytesPerRow, true}));
        }
    }
    CHECK(swap_copper(display, kScreen, &table) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 100), 0xAAAAAAu);
    std::memset(mem + kPlanes2, 0xFF, 2 * kPlaneBytes);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 100), 0x6688BBu);
    CHECK(swap_copper(display, kScreen, nullptr) == &table);
}

void rows_below_the_shown_part_are_drawn_when_a_list_shows_them() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            CHECK(table.sources.push_back(CopperSource{(y + 100) % 200 * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        state.shown[0].top = 100;
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 150), 0xFFFFFFu);
        set_deep_row(guest, 150, deep_red(fmt));
        refresh(display, guest.machine(), kScreen, Rect{0, 150, 319, 150});
        CHECK_EQ(fb.pixel(0, 149), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 150), 0xFF0000u);
        CHECK_EQ(fb.pixel(0, 151), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_unreadable_pointer_shows_colour_zero_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        guest.lose_pixels();
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            CHECK(table.sources.push_back(CopperSource{y * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 0), 0x0000AAu);
        CHECK_EQ(fb.pixel(100, 100), 0x0000AAu);
        CHECK_EQ(fb.pixel(319, 199), 0x0000AAu);
        CHECK(guest.machine().cpu.exit == hombre::m68k::ExitReason::None);
        CHECK_EQ(guest.machine().cpu.fault_addr, 0u);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_blank_line_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        CopperTable table = deep_row_table(200);
        table.rows[50].planes = 0;
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(0, 50), 0x0000AAu);
        CHECK_EQ(fb.pixel(319, 50), 0x0000AAu);
        CHECK_EQ(fb.pixel(0, 51), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void deep_copper_pointer_move_draws_only_its_rows_for_each_format() {
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        Screen fb(320, 200, 320 * 4, kBgrx);
        DeepGuest guest(320, 200, fmt);
        deep_colours(guest);
        fill_deep(guest, deep_white(fmt));
        const u32 bpr = 320 * bytes_per_pixel(fmt);
        CopperTable table = deep_row_table(200);
        for (u32 y = 0; y < 200; ++y) {
            const u32 source_row = y < 50 ? y : 50;
            CHECK(table.sources.push_back(CopperSource{source_row * bpr, false}));
        }
        AmigaDisplay display;
        display.init(fb.framebuffer());
        DisplayState state = single_deep_state(fmt);
        display.follow_pointer_shape(state);
        CHECK(swap_copper(display, kScreen, &table) == nullptr);
        refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
        display.move_pointer(guest.machine(), kScreen, 10, 50);
        display.set_pointer_visible(guest.machine(), kScreen, true);
        set_deep_row(guest, 50, deep_red(fmt));
        display.move_pointer(guest.machine(), kScreen, 12, 50);
        CHECK_EQ(fb.pixel(40, 49), 0xFFFFFFu);
        CHECK_EQ(fb.pixel(40, 50), 0xFF0000u);
        CHECK_EQ(fb.pixel(40, 60), 0xFF0000u);
        CHECK_EQ(fb.pixel(40, 100), 0xFFFFFFu);
        CHECK(swap_copper(display, kScreen, nullptr) == &table);
        CHECK(fb.guards_intact());
    }
}

void planar_copper_mid_line_colour_for_both_sizes_and_copy() {
    for (const u32 width : {320u, 640u}) {
        const u32 height = width == 320 ? 200 : 400;
        for (const bool copied : {false, true}) {
            Screen fb(640, 400, 640 * 4, kBgrx);
            Guest guest(2, width, height);
            guest.set_all_pixels(1);
            AmigaDisplay display;
            std::vector<u8> copy(kPlanesBytes);
            if (copied) {
                display.set_plane_copy(copy.data(), copy.size());
            }
            display.init(fb.framebuffer());
            CopperTable table;
            CopperColour change{20, 1, false, 0x00FF00, 75};
            CHECK(table.colours.push_back(change));
            CHECK(swap_copper(display, kScreen, &table) == nullptr);
            refresh(display, guest.machine(), kScreen,
                    Rect{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1});
            CHECK_EQ(fb.pixel(74, 20), 0u);
            CHECK_EQ(fb.pixel(75, 20), 0x00FF00u);
            CHECK_EQ(fb.pixel(width - 1, 20), 0x00FF00u);
            CHECK_EQ(fb.pixel(75, 19), 0u);
            CHECK(swap_copper(display, kScreen, nullptr) == &table);
            CHECK(fb.guards_intact());
        }
    }
}

void planar_copper_shifts_for_both_sizes_and_copy() {
    for (const u32 width : {320u, 640u}) {
        const u32 height = width == 320 ? 200 : 400;
        for (const bool copied : {false, true}) {
            for (const bool both : {false, true}) {
                Screen fb(640, 400, 640 * 4, kBgrx);
                Guest guest(2, width, height);
                guest.set_all_pixels(3);
                AmigaDisplay display;
                std::vector<u8> copy(kPlanesBytes);
                if (copied) {
                    display.set_plane_copy(copy.data(), copy.size());
                }
                display.init(fb.framebuffer());
                CopperTable table = plane_row_table(height, 2);
                for (CopperRow& row : table.rows) {
                    row.shift[0] = 8;
                    row.shift[1] = both ? 8 : 0;
                }
                CHECK(swap_copper(display, kScreen, &table) == nullptr);
                refresh(display, guest.machine(), kScreen,
                        Rect{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1});
                const u32 gap = both ? 0xAAAAAAu : 0xFFFFFFu;
                CHECK_EQ(fb.pixel(0, 10), gap);
                CHECK_EQ(fb.pixel(7, 10), gap);
                CHECK_EQ(fb.pixel(8, 10), 0x6688BBu);
                CHECK_EQ(fb.pixel(width - 1, 10), 0x6688BBu);
                CHECK(swap_copper(display, kScreen, nullptr) == &table);
                CHECK(fb.guards_intact());
            }
        }
    }
}

void planar_copper_repeated_rows_for_both_sizes_and_copy() {
    for (const u32 width : {320u, 640u}) {
        const u32 height = width == 320 ? 200 : 400;
        const u32 bpr = width / 8;
        for (const bool copied : {false, true}) {
            Screen fb(640, 400, 640 * 4, kBgrx);
            Guest guest(2, width, height);
            guest.set_all_pixels(1);
            for (u32 x = 0; x < width; ++x) {
                guest.set_pixel(x, 50, 2);
            }
            AmigaDisplay display;
            std::vector<u8> copy(kPlanesBytes);
            if (copied) {
                display.set_plane_copy(copy.data(), copy.size());
            }
            display.init(fb.framebuffer());
            CopperTable table = plane_row_table(height, 2);
            add_planar_sources(table, height, 2, bpr, 50);
            CHECK(swap_copper(display, kScreen, &table) == nullptr);
            refresh(display, guest.machine(), kScreen,
                    Rect{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1});
            CHECK_EQ(fb.pixel(0, 49), 0u);
            CHECK_EQ(fb.pixel(0, 50), 0xFFFFFFu);
            CHECK_EQ(fb.pixel(width - 1, 50), 0xFFFFFFu);
            CHECK_EQ(fb.pixel(0, height - 1), 0xFFFFFFu);
            CHECK_EQ(fb.pixel(width - 1, height - 1), 0xFFFFFFu);
            CHECK(swap_copper(display, kScreen, nullptr) == &table);
            CHECK(fb.guards_intact());
        }
    }
}

void planar_copper_pointer_to_second_planes_for_both_sizes_and_copy() {
    for (const u32 width : {320u, 640u}) {
        const u32 height = width == 320 ? 200 : 400;
        const u32 bpr = width / 8;
        const u32 plane_bytes = bpr * height;
        for (const bool copied : {false, true}) {
            Screen fb(640, 400, 640 * 4, kBgrx);
            Guest guest(2, width, height);
            guest.set_all_pixels(1);
            u8* const mem = guest.machine().mem.base;
            for (u32 plane = 0; plane < 2; ++plane) {
                std::memset(mem + kPlanes2 + plane * plane_bytes, 0xFF, plane_bytes);
            }
            AmigaDisplay display;
            std::vector<u8> copy(kPlanesBytes);
            if (copied) {
                display.set_plane_copy(copy.data(), copy.size());
            }
            display.init(fb.framebuffer());
            CopperTable table = plane_row_table(height, 2);
            for (u32 y = 0; y < height; ++y) {
                for (u32 plane = 0; plane < 2; ++plane) {
                    CHECK(table.sources.push_back(
                        CopperSource{kPlanes2 + plane * plane_bytes + y * bpr, true}));
                }
            }
            CHECK(swap_copper(display, kScreen, &table) == nullptr);
            refresh(display, guest.machine(), kScreen,
                    Rect{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1});
            CHECK_EQ(fb.pixel(0, 0), 0x6688BBu);
            CHECK_EQ(fb.pixel(100, 100), 0x6688BBu);
            CHECK_EQ(fb.pixel(width - 1, height - 1), 0x6688BBu);
            CHECK(swap_copper(display, kScreen, nullptr) == &table);
            CHECK(fb.guards_intact());
        }
    }
}

void planar_copper_plane_mask_and_bplam_for_both_sizes_and_copy() {
    for (const u32 width : {320u, 640u}) {
        const u32 height = width == 320 ? 200 : 400;
        for (const bool copied : {false, true}) {
            for (const bool mask : {false, true}) {
                Screen fb(640, 400, 640 * 4, kBgrx);
                Guest guest(2, width, height);
                guest.set_all_pixels(3);
                AmigaDisplay display;
                std::vector<u8> copy(kPlanesBytes);
                if (copied) {
                    display.set_plane_copy(copy.data(), copy.size());
                }
                display.init(fb.framebuffer());
                CopperTable table = plane_row_table(height, 2);
                for (CopperRow& row : table.rows) {
                    if (mask) {
                        row.planes = 1;
                    } else {
                        row.exclusive = 1;
                    }
                }
                CHECK(swap_copper(display, kScreen, &table) == nullptr);
                refresh(display, guest.machine(), kScreen,
                        Rect{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1});
                const u32 expected = mask ? 0x000000u : 0xFFFFFFu;
                CHECK_EQ(fb.pixel(0, 0), expected);
                CHECK_EQ(fb.pixel(100, 100), expected);
                CHECK_EQ(fb.pixel(width - 1, height - 1), expected);
                CHECK(swap_copper(display, kScreen, nullptr) == &table);
                CHECK(fb.guards_intact());
            }
        }
    }
}

void planar_copper_laced_table_applies_mid_line_to_both_rows() {
    for (const bool copied : {false, true}) {
        for (const bool row_table : {false, true}) {
            Screen fb(640, 400, 640 * 4, kBgrx);
            Guest guest(2, 320, 200);
            guest.set_all_pixels(1);
            AmigaDisplay display;
            std::vector<u8> copy(kPlanesBytes);
            if (copied) {
                display.set_plane_copy(copy.data(), copy.size());
            }
            display.init(fb.framebuffer());
            CopperTable table;
            table.lace = 2;
            if (row_table) {
                table = plane_row_table(100, 2);
                table.lace = 2;
            }
            CopperColour change{4, 1, false, 0x00FF00, 75};
            CHECK(table.colours.push_back(change));
            CHECK(swap_copper(display, kScreen, &table) == nullptr);
            refresh(display, guest.machine(), kScreen, Rect{0, 0, 319, 199});
            CHECK_EQ(fb.pixel(74, 4), 0u);
            CHECK_EQ(fb.pixel(75, 4), 0x00FF00u);
            CHECK_EQ(fb.pixel(319, 4), 0x00FF00u);
            CHECK_EQ(fb.pixel(74, 5), 0u);
            CHECK_EQ(fb.pixel(75, 5), 0x00FF00u);
            CHECK_EQ(fb.pixel(319, 5), 0x00FF00u);
            CHECK_EQ(fb.pixel(75, 3), 0u);
            CHECK(swap_copper(display, kScreen, nullptr) == &table);
            CHECK(fb.guards_intact());
        }
    }
}

void planar_watch_draws_writes_to_a_repeated_source_row() {
    Screen fb(640, 400, 640 * 4, kBgrx);
    Guest guest(2, 640, 400);
    guest.set_all_pixels(2);
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    constexpr u32 kWidth = 640;
    constexpr u32 kBpr = kWidth / 8;
    CopperTable table = plane_row_table(400, 2);
    add_planar_sources(table, 400, 2, kBpr, 50);
    CHECK(swap_copper(display, kScreen, &table) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 50), 0xFFFFFFu);
    for (u32 x = 0; x < kWidth; ++x) {
        guest.set_pixel(x, 50, 3);
    }
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1ull << 30));
    CHECK_EQ(fb.pixel(0, 49), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 50), 0x6688BBu);
    CHECK_EQ(fb.pixel(0, 200), 0x6688BBu);
    CHECK_EQ(fb.pixel(0, 399), 0x6688BBu);
    CHECK_EQ(fb.pixel(639, 399), 0x6688BBu);

    const std::vector<u8> before = fb.snapshot();
    for (u32 x = 0; x < kWidth; ++x) {
        guest.set_pixel(x, 60, 1);
    }
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1ull << 30));
    CHECK(fb.snapshot() == before);
    CHECK(swap_copper(display, kScreen, nullptr) == &table);
    CHECK(fb.guards_intact());
}

void planar_watch_forgets_the_copy_when_sourced_tables_swap() {
    Screen fb(640, 400, 640 * 4, kBgrx);
    Guest guest(2, 640, 400);
    guest.set_all_pixels(2);
    AmigaDisplay display;
    std::vector<u8> copy(kPlanesBytes);
    display.set_plane_copy(copy.data(), copy.size());
    display.init(fb.framebuffer());
    constexpr u32 kWidth = 640;
    constexpr u32 kBpr = kWidth / 8;
    CopperTable old_table = plane_row_table(400, 2);
    add_planar_sources(old_table, 400, 2, kBpr, 50);
    CHECK(swap_copper(display, kScreen, &old_table) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    fb.fill_inside(0, 0, 640, 400, 0x55);
    CopperTable new_table = plane_row_table(400, 2);
    for (u32 y = 0; y < 400; ++y) {
        for (u32 plane = 0; plane < 2; ++plane) {
            CHECK(new_table.sources.push_back(CopperSource{y * kBpr, false}));
        }
    }
    CHECK(swap_copper(display, kScreen, &new_table) == &old_table);
    CHECK(display.redraw_written_if_idle(guest.machine(), kScreen, 1u << 20, 1ull << 30));
    CHECK_EQ(fb.pixel(0, 0), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 200), 0xFFFFFFu);
    CHECK_EQ(fb.pixel(0, 399), 0xFFFFFFu);
    CHECK(swap_copper(display, kScreen, nullptr) == &new_table);
    CHECK(fb.guards_intact());
}

void redrawing_a_swapped_table_stores_only_due_rows() {
    Screen fb(640, 400, 640 * 4, kBgrx);
    Guest guest;
    guest.set_all_pixels(1);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    CopperTable before;
    CopperColour red{50, 1, false, 0xFF0000};
    CopperColour back{51, 1, false, 0x000000};
    CHECK(before.colours.push_back(red));
    CHECK(before.colours.push_back(back));
    CHECK(swap_copper(display, kScreen, &before) == nullptr);
    refresh(display, guest.machine(), kScreen, Rect{0, 0, 639, 399});
    CHECK_EQ(fb.pixel(0, 50), 0xFF0000u);
    CopperTable now;
    CopperColour green{50, 1, false, 0x00FF00};
    CHECK(now.colours.push_back(green));
    CHECK(now.colours.push_back(back));
    CHECK(swap_copper(display, kScreen, &now) == &before);
    fb.fill_inside(0, 0, 640, 400, 0x55);
    const CopperSink sink = display.copper_sink();
    CHECK(sink.redraw != nullptr);
    sink.redraw(sink.ctx, guest.machine(), kScreen, before);
    CHECK_EQ(fb.pixel(0, 50), 0x00FF00u);
    CHECK_EQ(fb.pixel(639, 50), 0x00FF00u);
    CHECK_EQ(fb.pixel(0, 49), 0x55555555u);
    CHECK_EQ(fb.pixel(0, 51), 0x55555555u);
    CHECK_EQ(fb.pixel(0, 0), 0x55555555u);
    CHECK_EQ(fb.pixel(0, 399), 0x55555555u);
    CHECK(swap_copper(display, kScreen, nullptr) == &now);
    CHECK(fb.guards_intact());
}

// Two rows a line put row 2n and row 2n + 1 on different host rows of the
// same box, all of a 286 line window in 1080 host rows.
void two_rows_a_line_put_their_rows_on_different_host_rows() {
    Screen fb(1920, 1080, 1920 * 4, kBgrx);
    AmigaDisplay display;
    display.init(fb.framebuffer());
    constexpr u32 kLines = 286;
    constexpr u32 kRowsPerLine = 2;
    const WindowFrame frame{384, kLines, 0, 0};
    std::vector<u32> row(768);
    const auto colour = [](u32 r) { return (0x112233u + r * 0x010203u) & 0xFFFFFFu; };
    u64 stored = 0;
    CHECK(display.draw_chipset_if_idle(
        768, kLines, 384, frame,
        [&](auto put, bool whole) {
            CHECK(whole);
            for (u32 r = 0; r < kLines * kRowsPerLine; ++r) {
                for (u32& pixel : row) {
                    pixel = colour(r);
                }
                stored += put(r, row.data());
            }
            CHECK_EQ(put(kLines * kRowsPerLine, row.data()), 0u);
        },
        kRowsPerLine));
    const Fit box = fit_square(1920, 1080, frame.width, frame.height);
    CHECK_EQ(box.height, 1080u);
    CHECK_EQ(stored, u64{box.width} * box.height);
    const u64 frame_rows = u64{kLines} * kRowsPerLine;
    const auto top = [&](u32 at) {
        return box.y + static_cast<u32>(u64{at} * box.height / frame_rows);
    };
    for (u32 n = 0; n < kLines; ++n) {
        const u32 first = top(2 * n);
        const u32 second = top(2 * n + 1);
        CHECK(first != second);
        CHECK_EQ(fb.pixel(box.x, first), colour(2 * n));
        CHECK_EQ(fb.pixel(box.x, second), colour(2 * n + 1));
    }
    CHECK_EQ(fb.pixel(box.x, box.y + box.height - 1),
             colour(kLines * kRowsPerLine - 1));
    CHECK(fb.guards_intact());
}

// A line's rows share its frame line: the box and the pointer's place are
// the same as with one row a line, and changing rows_per_line draws all
// again.
void changing_rows_per_line_keeps_the_box_and_pointer_and_redraws_all() {
    Screen fb(1280, 800, 1280 * 4, kBgrx);
    Guest guest;
    Machine& m = guest.machine();
    std::vector<u32> shadow(1280 * 800);
    std::vector<u8> dirty(800);
    AmigaDisplay display;
    display.set_shadow(shadow.data(), shadow.size(), dirty.data(), dirty.size());
    display.init(fb.framebuffer());
    DisplayState state;
    state.mode_width = 640;
    state.mode_height = 512;
    display.follow_pointer_shape(state);
    display.set_pointer_visible(m, kScreen, true);
    display.move_pointer(m, kScreen, 100, 100);
    const WindowFrame frame{366, 280, 18, 6};
    constexpr u32 kColumns = 768;
    constexpr u32 kLines = 286;
    constexpr u32 kColour = 0x224466;
    std::vector<u32> row(kColumns, kColour);
    bool whole = false;
    const auto draw = [&](u32 rows_per_line) {
        CHECK(display.draw_chipset_if_idle(
            kColumns, kLines, 384, frame,
            [&](auto put, bool now_whole) {
                whole = now_whole;
                for (u32 r = 0; r < kLines * rows_per_line; ++r) {
                    (void)put(r, row.data());
                }
            },
            rows_per_line));
        return display.present_chipset_if_idle();
    };
    const u64 first = draw(1);
    CHECK(whole);
    const Fit box = fit_square(1280, 800, frame.width, frame.height);
    const u32 box_left = box.x;
    const u32 box_top = box.y;
    const u32 box_width = box.width;
    const u32 box_height = box.height;
    CHECK_EQ(first, u64{box_width} * box_height);
    (void)draw(1);
    CHECK(!whole);

    const std::vector<u8> bare = fb.snapshot();
    display.set_chipset_pointer(true);
    (void)display.present_chipset_if_idle();
    const Differing pointer = differing(fb, bare, 1280);
    CHECK(pointer.count != 0);
    const NormalPlace place = normal_place(1280, 800, frame, normal_lines(640, 512));
    CHECK_EQ(pointer.left, place.box.x + place.first_column(100, 640));
    CHECK_EQ(pointer.top, place.box.y + place.first_row(100, 512));

    display.set_chipset_pointer(false);
    (void)display.present_chipset_if_idle();
    CHECK(fb.snapshot() == bare);
    const u64 changed = draw(2);
    CHECK(whole);
    CHECK_EQ(changed, u64{box_width} * box_height);
    const std::vector<u8> bare_laced = fb.snapshot();
    display.set_chipset_pointer(true);
    (void)display.present_chipset_if_idle();
    CHECK(differing(fb, bare_laced, 1280) == pointer);

    display.set_chipset_pointer(false);
    (void)display.present_chipset_if_idle();
    whole = false;
    CHECK(display.draw_chipset_if_idle(
        kColumns, kLines, 384, frame,
        [&](auto, bool now_whole) { whole = now_whole; }, 1));
    CHECK(whole);
    CHECK_EQ(display.present_chipset_if_idle(), u64{box_width} * box_height);
    CHECK_EQ(fb.pixel(box_left, box_top + box_height / 2), 0u);
    CHECK(fb.guards_intact());
}

int main() {
    a_screen_shown_as_a_view_matches_the_view();
    a_screen_goes_to_the_place_of_a_view_and_back();
    a_changed_colour_0_shows_beside_and_below_the_screen();
    stacked_screens_each_show_their_colour_0();
    stacked_screens_change_over_where_viewports_do();
    uncovering_repaints_beside_and_below_the_screen();
    an_unreadable_screen_shows_the_background();
    the_pointer_shows_over_the_screens_chip_set_picture();
    the_chip_set_shows_screens_only_with_a_back_buffer();
    the_pointer_leaves_a_view_like_screen_as_it_was();
    a_screen_after_none_gets_its_surroundings();
    an_ordinary_screen_clears_the_picture_beside_it();
    an_unreadable_deep_screen_is_black();
    a_wider_screen_behind_keeps_its_columns();
    deep_screen_is_square_and_pillarboxed();
    the_watch_draws_what_was_written_into_the_planes();
    the_watch_leaves_held_planes_alone();
    the_watch_draws_a_write_beside_a_refresh_in_the_same_byte();
    the_chip_set_display_fits_by_its_aspect();
    the_chip_set_display_centres_a_normal_display_in_overscan();
    the_chip_set_display_matches_a_pixel_by_pixel_drawing();
    chipset_rows_wait_for_the_present();
    a_present_copies_only_the_rows_put_since_the_last();
    a_covered_chipset_presents_nothing();
    a_new_chipset_fit_presents_the_whole_box();
    leaving_the_chip_set_restores_the_front_screen();
    a_panel_lies_over_the_screen_until_hidden();
    a_covered_display_has_no_panel();
    a_display_without_a_screen_has_no_panel();
    a_panel_lies_over_the_chip_set_picture();
    no_border_colour_shows_while_the_front_screen_changes();
    the_watch_needs_a_copy_and_the_screen_drawn();
    a_screen_moved_down_shows_the_screen_behind_above_it();
    the_pointer_over_moved_screens_draws_nothing_while_covered();
    the_watch_follows_a_moved_front_screen();
    a_deep_screen_moved_down_leaves_black_above_it();
    adapter_switches_to_the_deep_screen_size_and_back();
    a_covered_display_draws_nothing();
    scale_two_at_1280x800_and_no_border();
    wide_framebuffer_gets_a_centred_box_with_border_colour_beside_it();
    tall_framebuffer_gets_a_centred_box_with_border_colour_above_and_below_it();
    framebuffer_smaller_than_the_screen_shows_all_of_it_downscaled();
    a_pal_screen_doubles_exactly_on_1280x1024();
    an_ntsc_screen_is_letterboxed_on_1280x1024();
    a_pal_screen_fills_1280x800_as_before();
    a_pal_then_ntsc_screen_clears_the_rows_outside_the_new_box();
    the_pointer_lands_on_the_5_4_box();
    the_watch_draws_pairs_on_the_5_4_box();
    refresh_draws_pens_through_the_palette();
    dirty_rect_only_touches_its_blocks();
    dirty_rect_is_clipped_to_the_screen();
    screen_zero_clears_to_border_colour();
    guards_intact();
    pointer_image_has_a_tip_at_the_origin();
    pointer_is_drawn_over_the_screen_on_refresh();
    published_pointer_shape_is_drawn_offset_by_its_hot_spot_in_its_colours();
    pointer_is_not_drawn_when_hidden();
    move_pointer_restores_the_old_area_and_draws_the_new_one();
    pointer_is_clipped_at_the_screen_edge_and_never_writes_outside_the_framebuffer();
    refresh_of_a_rectangle_not_touching_the_pointer_leaves_it_untouched();
    hiding_the_pointer_erases_it();
    pointer_overlay_respects_the_box_position_and_its_pixel_size();
    refresh_matches_pixel_reference();
    depth8_pens_show_24bit_colours_at_scale_1_and_2();
    depth8_dirty_rect_matches_pixel_reference();
    low_res_screen_is_drawn_four_by_four();
    pal_low_res_screen_rows_are_three_or_four_host_rows_covering_the_box();
    super_high_res_laced_screen_is_one_by_two();
    screen_smaller_than_its_mode_leaves_the_rest_of_the_box_in_border_colour();
    changing_the_mode_draws_the_whole_box_and_a_larger_screen_shows_its_top_left();
    pointer_keeps_its_host_size_in_a_low_res_mode_and_its_place_when_the_mode_changes();
    drawing_and_moving_the_pointer_never_reads_the_framebuffer();
    a_shadowed_move_writes_only_the_old_and_new_pointer();
    the_interrupt_moves_the_pointer_only_when_the_display_is_idle();
    the_overlay_shows_what_a_full_redraw_shows();
    the_overlay_over_a_deep_screen_shows_what_a_full_redraw_shows();
    a_planar_screen_shows_its_colour_0_from_the_colormap();
    stacked_screens_show_their_own_colour_0();
    a_flashing_deep_screen_inverts_its_pixels_and_back();
    copper_colours_draw_from_the_first_dirty_row();
    the_watch_draws_copper_colours();
    each_screen_has_its_own_copper_colours();
    deep_copper_whole_row_colour_for_each_format();
    deep_copper_mid_line_change_for_each_format();
    deep_copper_refresh_of_one_row_for_each_format();
    deep_copper_list_on_the_back_screen_for_each_format();
    deep_copper_flash_inverts_the_list_colour_for_each_format();
    deep_copper_pointer_keeps_its_colours_for_each_format();
    deep_screens_without_a_table_show_their_pixels_as_before();
    deep_copper_shift_shows_colour_zero_for_each_format();
    deep_copper_repeated_rows_track_bitmap_rows_for_each_format();
    deep_copper_skipped_rows_for_each_format();
    deep_copper_rows_going_up_for_each_format();
    deep_copper_pointer_to_second_area_for_each_format();
    two_rows_a_line_put_their_rows_on_different_host_rows();
    changing_rows_per_line_keeps_the_box_and_pointer_and_redraws_all();
    whole_refreshes_draw_rows_from_elsewhere_for_each_format();
    whole_refreshes_draw_planes_from_elsewhere();
    rows_below_the_shown_part_are_drawn_when_a_list_shows_them();
    deep_copper_unreadable_pointer_shows_colour_zero_for_each_format();
    deep_copper_blank_line_for_each_format();
    deep_copper_pointer_move_draws_only_its_rows_for_each_format();
    planar_copper_mid_line_colour_for_both_sizes_and_copy();
    planar_copper_shifts_for_both_sizes_and_copy();
    planar_copper_repeated_rows_for_both_sizes_and_copy();
    planar_copper_pointer_to_second_planes_for_both_sizes_and_copy();
    planar_copper_plane_mask_and_bplam_for_both_sizes_and_copy();
    planar_copper_laced_table_applies_mid_line_to_both_rows();
    planar_watch_draws_writes_to_a_repeated_source_row();
    planar_watch_forgets_the_copy_when_sourced_tables_swap();
    redrawing_a_swapped_table_stores_only_due_rows();
    return check::finish("test_amiga_display");
}
