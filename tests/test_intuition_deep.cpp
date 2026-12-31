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


#include "abi/hombre_patch.h"
#include "gfx_rig.hpp"
#include "libs/cybergraphics/cybergraphics.hpp"
#include "libs/display_modes.hpp"

#include <utility>

using namespace gfx_test;
using hombre::PixFmt;
namespace ndk = hombre::ndk;
namespace display_modes = hombre::display_modes;

namespace hombre {

struct IntuitionTest {
    static bool copper_full(const Intuition& g, u32 screen) {
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        return rec != nullptr && rec->copper_full;
    }

    static bool copper_beyond(const Intuition& g, u32 screen) {
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        return rec != nullptr && rec->copper_beyond;
    }
};

}

using hombre::IntuitionTest;

namespace {

constexpr u32 kScreenTags = kData + 0x100;
constexpr u32 kWindowTags = kData + 0x200;
constexpr u32 kMiB = 1024 * 1024;
// The rig's fast memory is 8 MiB: 800x600 at 4 bytes a pixel fits twice.
const u32 k800x24 = display_modes::hombre_id(0, 2);
const u32 k800x16 = display_modes::hombre_id(0, 1);
const u32 k1600x24 = display_modes::hombre_id(2, 2);
const u32 k800x8 = display_modes::hombre_id(0, 0);

constexpr u32 kColor00 = 0x180;
constexpr u32 kBpl1mod = 0x108;
constexpr u32 kSpr0pth = 0x120;

hombre::u64 g_flash_time_us = 0;
hombre::u64 flash_clock() { return g_flash_time_us; }

struct CopperDisplay {
    u32 swaps = 0;
    hombre::CopperTable* table = nullptr;

    hombre::CopperSink sink() {
        return hombre::CopperSink{[](void* ctx, u32, hombre::CopperTable* table) {
                                      CopperDisplay& display = *static_cast<CopperDisplay*>(ctx);
                                      ++display.swaps;
                                      return std::exchange(display.table, table);
                                  },
                                  this};
    }
};

u32 new_ucop(GfxRig& r, u32 n) {
    const u32 ucl = r.exec.alloc_mem(ndk::UCopList_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = n;
    CHECK(r.result(Base::Graphics, hombre::graphics_lvo::UCopperListInit) != 0);
    return ucl;
}

void ucop_add(GfxRig& r, u32 ucl, i32 lvo, u32 first, u32 second) {
    r.cpu().a[1] = ucl;
    r.cpu().d[0] = first;
    r.cpu().d[1] = second;
    CHECK_EQ(r.result(Base::Graphics, lvo), 1u);
    r.cpu().a[1] = ucl;
    CHECK_EQ(r.call(Base::Graphics, hombre::graphics_lvo::CBump), hombre::m68k::ExitReason::Halt);
}

void ucop_move(GfxRig& r, u32 ucl, u32 reg, u32 value) {
    ucop_add(r, ucl, hombre::graphics_lvo::CMove, reg, value);
}

void ucop_wait(GfxRig& r, u32 ucl, i32 v, u32 h = 0) {
    ucop_add(r, ucl, hombre::graphics_lvo::CWait, static_cast<u32>(v), h);
}

u32 open_screen(GfxRig& r, u32 mode_id) {
    const u32 tags = r.tags(kScreenTags, {{ndk::SA_DisplayID, mode_id}, {ndk::SA_Depth, 8},
                                          {0, 0}});
    return r.intuition.open_screen(0, tags);
}

u32 open_window(GfxRig& r, u32 screen, i32 left, i32 top, i32 width, i32 height) {
    const u32 tags = r.tags(kWindowTags, {{ndk::WA_Left, static_cast<u32>(left)},
                                          {ndk::WA_Top, static_cast<u32>(top)},
                                          {ndk::WA_Width, static_cast<u32>(width)},
                                          {ndk::WA_Height, static_cast<u32>(height)},
                                          {ndk::WA_CustomScreen, screen},
                                          {0, 0}});
    return r.intuition.open_window(0, tags);
}

u32 value_at(GfxRig& r, u32 bitmap, u32 x, u32 y) {
    const hombre::DeepBitmap* d = r.graphics.deep(bitmap);
    const u32 at = d->pixels + y * d->bytes_per_row + x * hombre::bytes_per_pixel(d->fmt);
    return d->fmt == PixFmt::Argb32 ? r.get32(at) : d->fmt == PixFmt::Rgb16 ? r.get16(at)
                                                                            : r.get8(at);
}

void open_screen_hombre_800x600_24() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    CHECK(screen != 0);
    const u32 bitmap = screen + ndk::sc_BitMap;
    const hombre::DeepBitmap* deep = r.graphics.deep(bitmap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    CHECK_EQ(deep->width, 800u);
    CHECK_EQ(deep->height, 600u);
    CHECK(deep->pixels >= kTestChipEnd);
    CHECK(deep->palette != nullptr);
    CHECK_EQ(r.get16(screen + ndk::sc_Width), 800u);
    CHECK_EQ(r.get8(bitmap + ndk::bm_Depth), 24u);
    display_modes::configure_hombre(0, 0, 0);
}

void window_on_deep_screen_has_deep_bitmap() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x16);
    CHECK(screen != 0);
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    CHECK(window != 0);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    const hombre::DeepBitmap* deep = r.graphics.deep(r.get32(rp + ndk::rp_BitMap));
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Rgb16);
    CHECK(deep->palette == r.graphics.deep(screen + ndk::sc_BitMap)->palette);
    display_modes::configure_hombre(0, 0, 0);
}

void compose_puts_window_pixels_on_screen() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    r.graphics.set_pens(rp, 2, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 20, 20, 30, 30);
    const u32 window_bitmap = r.get32(rp + ndk::rp_BitMap);
    const u32 expected = value_at(r, window_bitmap, 25, 25);
    CHECK(expected != 0);
    CHECK_EQ(value_at(r, screen + ndk::sc_BitMap, 125, 75), expected);
    display_modes::configure_hombre(0, 0, 0);
}

void window_partly_off_screen_clips() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    const u32 window = open_window(r, screen, 700, 500, 200, 200);
    CHECK(window != 0);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    r.graphics.set_pens(rp, 2, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 0, 0, 199, 199);
    const u32 bitmap = screen + ndk::sc_BitMap;
    const hombre::DeepBitmap* deep = r.graphics.deep(bitmap);
    // The window's visible corner shows; the screen's own memory ends where
    // it did, with the byte past it untouched by the compose.
    CHECK(value_at(r, bitmap, 799, 599) != 0);
    CHECK(deep->pixels + deep->pixel_bytes <= kTestGuestBytes);
    display_modes::configure_hombre(0, 0, 0);
}

void open_screen_fails_when_fast_memory_runs_out() {
    GfxRig r;
    // Listed as if fast memory were large; 1600x1200 at 4 bytes twice does
    // not fit the rig's 8 MiB.
    display_modes::configure_hombre(1280, 800, 512 * kMiB);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 any = r.exec.free_bytes();
    CHECK_EQ(open_screen(r, k1600x24), 0u);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    CHECK_EQ(r.exec.free_bytes(), any);
    display_modes::configure_hombre(0, 0, 0);
}

void close_screen_frees_deep_memory() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 screen = open_screen(r, k800x24);
    const u32 window = open_window(r, screen, 10, 10, 100, 100);
    const u32 window_bitmap = r.get32(r.get32(window + ndk::wd_RPort) + ndk::rp_BitMap);
    r.intuition.close_window(window);
    CHECK(r.graphics.deep(window_bitmap) == nullptr);
    CHECK(r.intuition.close_screen(screen));
    CHECK(r.graphics.deep(screen + ndk::sc_BitMap) == nullptr);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    display_modes::configure_hombre(0, 0, 0);
}

// A requester on a deep screen keeps what it covers in a deep bitmap and
// gives it back when it ends.
void requester_on_deep_screen_restores_what_it_covered() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    const u32 window_bitmap = r.get32(rp + ndk::rp_BitMap);
    const u32 before = value_at(r, window_bitmap, 40, 40);
    const u32 req = kData + 0x400;
    r.cpu().a[0] = req;
    r.call(Base::Intuition, hombre::intuition_lvo::InitRequester);
    r.put16(req + 4, 30);
    r.put16(req + 6, 30);
    r.put16(req + 8, 60);
    r.put16(req + 10, 40);
    r.put8(req + 30, 2);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::Request), 1u);
    CHECK(value_at(r, window_bitmap, 40, 40) != before);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    r.call(Base::Intuition, hombre::intuition_lvo::EndRequest);
    CHECK_EQ(value_at(r, window_bitmap, 40, 40), before);
    display_modes::configure_hombre(0, 0, 0);
}

// A window on an RGB screen casts its shadow by darkening the colours
// beside it, at 70% in the strong band.
void shadow_on_argb32_screen_darkens_the_colour() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    const u32 bitmap = screen + ndk::sc_BitMap;
    const u32 backdrop = value_at(r, bitmap, 400, 400) & 0xFFFFFF;
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    CHECK(window != 0);
    const u32 shadow = value_at(r, bitmap, 300, 100) & 0xFFFFFF;
    CHECK(shadow != backdrop);
    const u32 red = (backdrop >> 16) & 0xFF;
    CHECK_EQ((shadow >> 16) & 0xFF, red * 70 / 100);
    display_modes::configure_hombre(0, 0, 0);
}

void set_iprefs(GfxRig& r, u32 prefs, u32 size, u32 type) {
    r.cpu().a[0] = prefs;
    r.cpu().d[0] = size;
    r.cpu().d[1] = type;
    CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::SetIPrefs), 0u);
}

// IPrefs sends a screen mode and resets the Workbench, as ScreenMode's Use
// does.
void switch_workbench(GfxRig& r, u32 mode_id, u32 width, u32 height, u32 depth) {
    constexpr u32 kPrefs = kData + 0x600;
    r.put32(kPrefs, mode_id);
    r.put16(kPrefs + 4, width);
    r.put16(kPrefs + 6, height);
    r.put16(kPrefs + 8, depth);
    r.put16(kPrefs + 10, 3);
    set_iprefs(r, kPrefs, 12, 1);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::CloseWorkBench), 1u);
    r.cpu().a[0] = 0;
    r.call(Base::Intuition, hombre::intuition_lvo::OpenWorkBench);
}

// An AllocBitMap patch that serves a depth with a planar bitmap of its own.
void answer_planar(HombreCall*, HombreRegs* regs, void* user) {
    regs->d[0] = *static_cast<u32*>(user);
}

void install(u32 library, u32 lvo, HombrePatchFn fn, void* user) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0, fn,
                               user, "deep probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void a_requester_does_without_a_bitmap_that_is_not_deep() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x8);
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    CHECK(r.graphics.deep(screen + ndk::sc_BitMap) != nullptr);
    u32 planar = r.exec.raw_alloc(ndk::BitMap_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    CHECK(planar != 0);
    install(r.graphics.graphics_base(), hombre::graphics_lvo::AllocBitMap, answer_planar,
            &planar);
    const u32 req = kData + 0x400;
    r.cpu().a[0] = req;
    r.call(Base::Intuition, hombre::intuition_lvo::InitRequester);
    r.put16(req + 4, 30);
    r.put16(req + 6, 30);
    r.put16(req + 8, 60);
    r.put16(req + 10, 40);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::Request), 1u);
    display_modes::configure_hombre(0, 0, 0);
}

// A FreeMem patch that closes a window when its old planes go.
struct PlaneCloser {
    u32 intuition = 0;
    u32 window = 0;
    u32 planes = 0;
    bool done = false;
};

void close_on_free(HombreCall* call, HombreRegs* regs, void* user) {
    PlaneCloser& closer = *static_cast<PlaneCloser*>(user);
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
    if (!closer.done && regs->a[1] == closer.planes) {
        closer.done = true;
        HombreRegs close{};
        close.a[0] = closer.window;
        hombre_patch_api(HOMBRE_PATCH_ABI)
            ->call(call, closer.intuition,
                   -static_cast<i32>(hombre::intuition_lvo::CloseWindow), &close);
    }
}

void a_window_closed_while_its_planes_change_leaves_low_memory_alone() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, 0x8004);
    r.intuition.set_default_screen(screen);
    const u32 window = open_window(r, screen, 20, 30, 300, 200);
    r.intuition.keep_through_workbench_reset(window);
    const u32 bitmap = r.get32(r.get32(window + ndk::wd_RPort) + ndk::rp_BitMap);
    PlaneCloser closer{r.intuition.intuition_base(), window,
                       r.get32(bitmap + ndk::bm_Planes), false};
    const u32 exec_base = r.get32(4);
    const u32 low = r.get32(8);
    install(r.exec.exec_base(), hombre::exec_lvo::FreeMem, close_on_free, &closer);
    switch_workbench(r, k800x24, 0xFFFF, 0xFFFF, 8);
    CHECK(closer.done);
    CHECK(!r.intuition.window_open(window));
    CHECK_EQ(r.get32(4), exec_base);
    CHECK_EQ(r.get32(8), low);
    display_modes::configure_hombre(0, 0, 0);
}

// The Workbench goes from an Amiga mode to a HOMBRE one and back with its
// window kept: deep in the HOMBRE mode, planar again after.
void workbench_reopens_amiga_hombre_amiga() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, 0x8004);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 window = open_window(r, screen, 20, 30, 300, 200);
    r.intuition.keep_through_workbench_reset(window);
    const auto window_bitmap = [&]() {
        return r.get32(r.get32(window + ndk::wd_RPort) + ndk::rp_BitMap);
    };
    CHECK(r.graphics.deep(window_bitmap()) == nullptr);

    switch_workbench(r, k800x24, 0xFFFF, 0xFFFF, 8);
    CHECK(r.graphics.deep(screen + ndk::sc_BitMap) != nullptr);
    CHECK(r.graphics.deep(window_bitmap()) != nullptr);
    CHECK(r.graphics.deep(window_bitmap())->fmt == PixFmt::Argb32);
    CHECK(r.display.mode_deep);
    CHECK_EQ(r.get16(screen + ndk::sc_Width), 800u);
    CHECK(r.intuition.window_open(window));

    switch_workbench(r, 0x8004, 0xFFFF, 0xFFFF, 8);
    CHECK(r.graphics.deep(screen + ndk::sc_BitMap) == nullptr);
    CHECK(r.graphics.deep(window_bitmap()) == nullptr);
    CHECK_EQ(r.get8(window_bitmap() + ndk::bm_Depth), 8u);
    CHECK(!r.display.mode_deep);
    CHECK(r.intuition.window_open(window));
    display_modes::configure_hombre(0, 0, 0);
}

// A listed HOMBRE mode opens in the format of the depth asked for: up to 8
// bits 8-bit, up to 16 bits 16-bit, deeper 24-bit. The screen's own ModeID
// is then the mode of that format.
void listed_mode_depth_picks_the_format() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 listed = display_modes::hombre_id(0, display_modes::kAnyDepth);
    const struct {
        u32 depth;
        PixFmt fmt;
        u32 bm_depth;
        u32 code;
    } cases[] = {{4, PixFmt::Lut8, 8, 0}, {16, PixFmt::Rgb16, 16, 1},
                 {24, PixFmt::Argb32, 24, 2}};
    for (const auto& c : cases) {
        const u32 tags = r.tags(kScreenTags, {{ndk::SA_DisplayID, listed},
                                              {ndk::SA_Depth, c.depth},
                                              {0, 0}});
        const u32 screen = r.intuition.open_screen(0, tags);
        CHECK(screen != 0);
        const hombre::DeepBitmap* deep = r.graphics.deep(screen + ndk::sc_BitMap);
        CHECK(deep != nullptr);
        CHECK(deep->fmt == c.fmt);
        CHECK_EQ(r.get8(screen + ndk::sc_BitMap + ndk::bm_Depth), c.bm_depth);
        r.cpu().a[0] = screen + ndk::sc_ViewPort;
        CHECK_EQ(r.result(Base::Graphics, hombre::graphics_lvo::GetVPModeID),
                 display_modes::hombre_id(0, c.code));
        r.cpu().a[0] = screen;
        r.call(Base::Intuition, hombre::intuition_lvo::CloseScreen);
    }
    display_modes::configure_hombre(0, 0, 0);
}

// ScreenMode's colours pick the Workbench's format on a listed mode.
void workbench_colours_pick_the_format() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, 0x8004);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 listed = display_modes::hombre_id(0, display_modes::kAnyDepth);
    switch_workbench(r, listed, 0xFFFF, 0xFFFF, 16);
    const hombre::DeepBitmap* deep = r.graphics.deep(screen + ndk::sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Rgb16);
    CHECK(r.display.mode_fmt == PixFmt::Rgb16);
    switch_workbench(r, listed, 0xFFFF, 0xFFFF, 24);
    deep = r.graphics.deep(screen + ndk::sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    switch_workbench(r, listed, 0xFFFF, 0xFFFF, 8);
    deep = r.graphics.deep(screen + ndk::sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Lut8);
    display_modes::configure_hombre(0, 0, 0);
}

// Palette prefs IPrefs sends reach what pens draw on a 24-bit screen.
void palette_prefs_reach_a_deep_screen() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    r.intuition.set_default_screen(screen);
    constexpr u32 kPrefs = kData + 0x700;
    r.put16(kPrefs, 2);
    r.put16(kPrefs + 2, 0xFFFF);
    r.put16(kPrefs + 4, 0);
    r.put16(kPrefs + 6, 0);
    r.put16(kPrefs + 8, 0xFFFF);
    set_iprefs(r, kPrefs, 10, 8);
    const u32 rp = screen + ndk::sc_RastPort;
    r.graphics.set_pens(rp, 2, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 0, 100, 0, 100);
    CHECK_EQ(value_at(r, screen + ndk::sc_BitMap, 0, 100) & 0xFFFFFF, 0xFF0000u);
    display_modes::configure_hombre(0, 0, 0);
}

// With the table of deep bitmaps full, a deep screen cannot open: 0, not a
// screen with a BitMap nothing draws into.
void open_screen_fails_when_the_deep_table_is_full() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    std::vector<u32> taken;
    for (u32 i = 0; i < hombre::DeepBitmaps::kCapacity; ++i) {
        const u32 bm = r.graphics.alloc_deep_bitmap(1, 1, PixFmt::Lut8);
        if (bm == 0) {
            break;
        }
        taken.push_back(bm);
    }
    CHECK_EQ(r.graphics.alloc_deep_bitmap(1, 1, PixFmt::Lut8), 0u);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    CHECK_EQ(open_screen(r, k800x24), 0u);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    r.graphics.free_deep_bitmap(taken.back());
    r.graphics.free_deep_bitmap(taken[0]);
    CHECK(open_screen(r, k800x24) != 0);
    display_modes::configure_hombre(0, 0, 0);
}

// A program that locks its window's bitmap and writes at the window's place
// on the screen, as on a graphics card, hits the window's own pixels.
void lock_on_a_window_bitmap_takes_screen_coordinates() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    hombre::CyberGraphics cgx;
    CHECK(cgx.init(r.machine, r.exec, r.graphics));
    const u32 screen = open_screen(r, k800x24);
    const u32 window = open_window(r, screen, 300, 200, 200, 120);
    const u32 bitmap = r.get32(r.get32(window + ndk::wd_RPort) + ndk::rp_BitMap);
    constexpr u32 kLockTags = kData + 0x800;
    constexpr u32 kOut = kData + 0x900;
    r.tags(kLockTags, {{0x84001007, kOut}, {0x84001006, kOut + 4}, {0x84001001, kOut + 8},
                       {0, 0}});
    r.put16(kCall, 0x4EAE);
    r.put16(kCall + 2, static_cast<u16>(0x10000 - 168));
    r.put16(kCall + 4, 0x4EF8);
    r.put16(kCall + 6, 0x0400);
    r.jit.flush();
    r.machine.cpu.a[0] = bitmap;
    r.machine.cpu.a[1] = kLockTags;
    r.machine.cpu.a[6] = cgx.base();
    r.machine.cpu.a[7] = kStack;
    r.machine.cpu.pc = kCall;
    CHECK(r.jit.run(1000000) == ExitReason::Halt);
    CHECK(r.machine.cpu.d[0] != 0);
    const u32 base = r.get32(kOut);
    const u32 row = r.get32(kOut + 4);
    CHECK(r.get32(kOut + 8) >= 500u);
    // Pixel 5,5 of the window is screen pixel 305,205.
    const hombre::DeepBitmap* deep = r.graphics.deep(bitmap);
    CHECK_EQ(base + 205 * row + 305 * 4, deep->pixels + 5 * deep->bytes_per_row + 5 * 4);
    display_modes::configure_hombre(0, 0, 0);
}

}

// A super bitmap window on a deep screen shows the pens of its planar
// BitMap in the window's colours, and SyncSBitMap brings them back as pens.
void super_bitmap_window_on_deep_screen() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    CHECK(screen != 0);
    constexpr u32 kSuper = kData + 0x400;
    constexpr u32 kBytesPerRow = 8;
    constexpr u32 kRows = 32;
    const u32 planes = r.exec.raw_alloc(kBytesPerRow * kRows * 2, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    CHECK(planes != 0);
    r.put16(kSuper + ndk::bm_BytesPerRow, kBytesPerRow);
    r.put16(kSuper + ndk::bm_Rows, kRows);
    r.put8(kSuper + ndk::bm_Depth, 2);
    r.put32(kSuper + ndk::bm_Planes, planes);
    r.put32(kSuper + ndk::bm_Planes + 4, planes + kBytesPerRow * kRows);
    // Pen 2 at 5, 3: the second plane's bit.
    r.put8(planes + kBytesPerRow * kRows + 3 * kBytesPerRow, 0x04);
    const u32 tags = r.tags(kWindowTags, {{ndk::WA_Left, 100}, {ndk::WA_Top, 50},
                                          {ndk::WA_InnerWidth, 64}, {ndk::WA_InnerHeight, 32},
                                          {ndk::WA_CustomScreen, screen},
                                          {ndk::WA_SuperBitMap, kSuper},
                                          {ndk::WA_GimmeZeroZero, 1}, {0, 0}});
    const u32 window = r.intuition.open_window(0, tags);
    CHECK(window != 0);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    const u32 layer = r.get32(window + ndk::wd_WLayer);
    const auto pixel = [&](i32 x, i32 y) {
        r.cpu().a[1] = rp;
        r.cpu().d[0] = static_cast<u32>(x);
        r.cpu().d[1] = static_cast<u32>(y);
        return r.result(Base::Graphics, hombre::graphics_lvo::ReadPixel);
    };
    CHECK_EQ(pixel(5, 3), 2u);
    CHECK_EQ(pixel(4, 3), 0u);

    r.graphics.set_pens(rp, 3, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 10, 10, 12, 12);
    r.cpu().a[0] = layer;
    CHECK_EQ(r.call(Base::Graphics, hombre::graphics_lvo::SyncSBitMap), ExitReason::Halt);
    CHECK_EQ(r.get8(planes + 11 * kBytesPerRow + 1) & 0x10, 0x10u);
    CHECK_EQ(r.get8(planes + kBytesPerRow * kRows + 11 * kBytesPerRow + 1) & 0x10, 0x10u);
    CHECK_EQ(r.get8(planes + kBytesPerRow * kRows + 3 * kBytesPerRow), 0x04u);
    display_modes::configure_hombre(0, 0, 0);
}

// What a program draws through a deep screen's own RastPort stays when the
// screen is composed again: a window opened and closed over it gives it
// back, and the pixels beside the window keep it too.
void screen_writes_stay_when_a_window_closes_over_them() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 screen = open_screen(r, k800x24);
    CHECK(screen != 0);
    const u32 bitmap = screen + ndk::sc_BitMap;
    const u32 rp = screen + ndk::sc_RastPort;
    r.graphics.set_pens(rp, 2, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 40, 40, 400, 300);
    const u32 drawn = value_at(r, bitmap, 150, 100);
    const u32 window = open_window(r, screen, 100, 50, 200, 120);
    CHECK(window != 0);
    CHECK(value_at(r, bitmap, 150, 100) != drawn);
    r.intuition.close_window(window);
    CHECK_EQ(value_at(r, bitmap, 150, 100), drawn);
    CHECK_EQ(value_at(r, bitmap, 50, 250), drawn);
    CHECK_EQ(value_at(r, bitmap, 400, 300), drawn);
    CHECK(value_at(r, bitmap, 401, 300) != drawn);
    display_modes::configure_hombre(0, 0, 0);
}

void deep_screens_make_copper_tables() {
    const u32 modes[] = {k800x8, k800x16, k800x24};
    for (const u32 mode_id : modes) {
        GfxRig r;
        display_modes::configure_hombre(1280, 800, 8 * kMiB);
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = open_screen(r, mode_id);
        CHECK(screen != 0);
        const u32 ucl = new_ucop(r, 8);
        ucop_wait(r, ucl, 11, 100);
        ucop_move(r, ucl, kColor00, 0xF00);
        ucop_wait(r, ucl, 20);
        ucop_move(r, ucl, kBpl1mod, 0x10000u - 100u);
        r.put32(screen + ndk::sc_ViewPort + ndk::vp_UCopIns, ucl);
        CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::RethinkDisplay), 0u);
        CHECK(IntuitionTest::copper_full(r.intuition, screen));
        CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
        CHECK(display.table != nullptr);
        CHECK_EQ(display.table->colours.size(), 1u);
        CHECK_EQ(display.table->colours[0].row, 11u);
        CHECK_EQ(display.table->colours[0].x, 187u);
        CHECK_EQ(display.table->sources.size(), 600u);
        CHECK(r.intuition.close_screen(screen));
        display_modes::configure_hombre(0, 0, 0);
    }
}

void deep_screens_ignore_registers_beyond_their_table() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = open_screen(r, k800x8);
    CHECK(screen != 0);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 0);
    ucop_move(r, ucl, kSpr0pth, 0x1234);
    r.put32(screen + ndk::sc_ViewPort + ndk::vp_UCopIns, ucl);
    CHECK_EQ(r.result(Base::Intuition, hombre::intuition_lvo::RethinkDisplay), 0u);
    CHECK(!IntuitionTest::copper_beyond(r.intuition, screen));
    CHECK(r.intuition.close_screen(screen));
    display_modes::configure_hombre(0, 0, 0);
}

void eight_bit_deep_screen_beep_changes_colour_zero() {
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    r.intuition.set_clock(flash_clock);
    g_flash_time_us = 10000000;
    const u32 screen = open_screen(r, k800x8);
    CHECK(screen != 0);
    const u32 map = r.get32(screen + ndk::sc_ViewPort + ndk::vp_ColorMap);
    const u32 table = r.get32(map + ndk::cm_ColorTable);
    const u32 low = r.get32(map + ndk::cm_LowColorBits);
    const u16 table_before = r.get16(table);
    const u16 low_before = r.get16(low);
    const u16 flags_before = r.get16(screen + ndk::sc_Flags);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, hombre::intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(r.get16(table) != table_before || r.get16(low) != low_before);
    CHECK_EQ(r.get16(screen + ndk::sc_Flags), static_cast<u16>(flags_before | 0x20));
    CHECK_EQ(r.display.shown_count, 1u);
    CHECK(!r.display.shown[0].flash);
    g_flash_time_us += 200000;
    r.intuition.intui_ticks();
    CHECK_EQ(r.get16(table), table_before);
    CHECK_EQ(r.get16(low), low_before);
    CHECK_EQ(r.get16(screen + ndk::sc_Flags), flags_before);
    CHECK(r.intuition.close_screen(screen));
    display_modes::configure_hombre(0, 0, 0);
}

void true_colour_deep_screen_beep_sets_flash() {
    for (const u32 mode_id : {k800x16, k800x24}) {
        GfxRig r;
        display_modes::configure_hombre(1280, 800, 8 * kMiB);
        r.intuition.set_clock(flash_clock);
        g_flash_time_us = 10000000;
        const u32 screen = open_screen(r, mode_id);
        CHECK(screen != 0);
        const u32 map = r.get32(screen + ndk::sc_ViewPort + ndk::vp_ColorMap);
        const u32 table = r.get32(map + ndk::cm_ColorTable);
        const u32 low = r.get32(map + ndk::cm_LowColorBits);
        const u16 table_before = r.get16(table);
        const u16 low_before = r.get16(low);
        r.cpu().a[0] = screen;
        CHECK_EQ(r.call(Base::Intuition, hombre::intuition_lvo::DisplayBeep),
                 ExitReason::Halt);
        CHECK_EQ(r.get16(table), table_before);
        CHECK_EQ(r.get16(low), low_before);
        CHECK_EQ(r.display.shown_count, 1u);
        CHECK(r.display.shown[0].flash);
        g_flash_time_us += 200000;
        r.intuition.intui_ticks();
        CHECK(!r.display.shown[0].flash);
        CHECK_EQ(r.get16(table), table_before);
        CHECK_EQ(r.get16(low), low_before);
        CHECK(r.intuition.close_screen(screen));
        display_modes::configure_hombre(0, 0, 0);
    }
}

int main() {
    listed_mode_depth_picks_the_format();
    workbench_colours_pick_the_format();
    open_screen_hombre_800x600_24();
    window_on_deep_screen_has_deep_bitmap();
    compose_puts_window_pixels_on_screen();
    window_partly_off_screen_clips();
    open_screen_fails_when_fast_memory_runs_out();
    close_screen_frees_deep_memory();
    requester_on_deep_screen_restores_what_it_covered();
    a_requester_does_without_a_bitmap_that_is_not_deep();
    a_window_closed_while_its_planes_change_leaves_low_memory_alone();
    shadow_on_argb32_screen_darkens_the_colour();
    workbench_reopens_amiga_hombre_amiga();
    palette_prefs_reach_a_deep_screen();
    open_screen_fails_when_the_deep_table_is_full();
    lock_on_a_window_bitmap_takes_screen_coordinates();
    super_bitmap_window_on_deep_screen();
    screen_writes_stay_when_a_window_closes_over_them();
    deep_screens_make_copper_tables();
    deep_screens_ignore_registers_beyond_their_table();
    eight_bit_deep_screen_beep_changes_colour_zero();
    true_colour_deep_screen_beep_sets_flash();
    return check::finish("test_intuition_deep");
}
