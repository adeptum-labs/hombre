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
#include "libs/display_modes.hpp"

using namespace gfx_test;
using hombre::PixFmt;
namespace ndk = hombre::ndk;
namespace display_modes = hombre::display_modes;

namespace {

constexpr u32 kWindowBytes = 8u << 20;
constexpr u32 kMiB = 1024 * 1024;
constexpr u32 kBmfDisplayable = 1u << 1;
constexpr u32 kBmfSpecialFmt = 1u << 7;
constexpr u32 kPixFmtArgb32 = 11;
constexpr u32 kArgb32 = kBmfSpecialFmt | (kPixFmtArgb32 << 24);
constexpr u32 kScreenTags = kData + 0x100;
constexpr u32 kWindowTags = kData + 0x200;

// The kernel's hook over a VramHeap, its guest addresses from start on.
class FakeVideoMemory {
public:
    FakeVideoMemory(u32 start, u32 bytes) : start_(start), heap_(0, bytes) {}

    hombre::gfx::VideoMemory memory() { return {this, alloc, free, contains}; }

    u32 start() const { return start_; }
    u32 end() const { return start_ + heap_.capacity(); }

    u32 allocations = 0;
    u32 frees = 0;
    u32 screen_allocations = 0;
    u32 bitmap_allocations = 0;

private:
    static u32 alloc(void* ctx, u32 bytes, hombre::gfx::VramHeap::Kind kind) {
        FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        const u32 offset = self.heap_.alloc(bytes, hombre::gfx::kVideoAlignment, kind);
        if (offset == hombre::gfx::VramHeap::kFailed) {
            return 0;
        }
        ++self.allocations;
        if (kind == hombre::gfx::VramHeap::Kind::Screen) {
            ++self.screen_allocations;
        } else {
            ++self.bitmap_allocations;
        }
        return self.start_ + offset;
    }

    static void free(void* ctx, u32 address) {
        FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        self.heap_.free(address - self.start_);
        ++self.frees;
    }

    static bool contains(void* ctx, u32 address) {
        const FakeVideoMemory& self = *static_cast<FakeVideoMemory*>(ctx);
        return address >= self.start_ && address < self.start_ + self.heap_.capacity();
    }

    u32 start_;
    hombre::gfx::VramHeap heap_;
};

u32 logged_times(const std::string& text) {
    u32 count = 0;
    for (const std::string& line : g_lines) {
        count += line == text ? 1 : 0;
    }
    return count;
}

bool in_window(const FakeVideoMemory& vram, u32 address) {
    return address >= vram.start() && address < vram.end();
}

u32 alloc_bitmap(GfxRig& r, u32 width, u32 height, u32 depth, u32 flags, u32 friend_bm) {
    r.cpu().d[0] = width;
    r.cpu().d[1] = height;
    r.cpu().d[2] = depth;
    r.cpu().d[3] = flags;
    r.cpu().a[0] = friend_bm;
    return r.result(Base::Graphics, hombre::graphics_lvo::AllocBitMap);
}

void free_bitmap(GfxRig& r, u32 bitmap) {
    r.cpu().a[0] = bitmap;
    r.call(Base::Graphics, hombre::graphics_lvo::FreeBitMap);
}

u32 open_screen(GfxRig& r, u32 mode_id) {
    const u32 tags = r.tags(kScreenTags, {{ndk::SA_DisplayID, mode_id}, {ndk::SA_Depth, 8},
                                          {0, 0}});
    return r.intuition.open_screen(0, tags);
}

u32 open_window(GfxRig& r, u32 screen) {
    const u32 tags = r.tags(kWindowTags, {{ndk::WA_Left, 100}, {ndk::WA_Top, 50},
                                          {ndk::WA_Width, 200}, {ndk::WA_Height, 120},
                                          {ndk::WA_CustomScreen, screen}, {0, 0}});
    return r.intuition.open_window(0, tags);
}

void displayable_bitmap_lands_in_the_window() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 bm = alloc_bitmap(r, 100, 80, 32, kBmfDisplayable, 0);
    CHECK(bm != 0);
    const hombre::DeepBitmap* deep = r.graphics.deep(bm);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    CHECK(deep->vram);
    CHECK(in_window(vram, deep->pixels));
    CHECK_EQ(deep->pixels & (hombre::gfx::kVideoAlignment - 1), 0u);
    // Only the BitMap, in public memory, came from exec.
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast - ndk::BitMap_SIZEOF);
    CHECK_EQ(vram.allocations, 1u);
    CHECK_EQ(vram.bitmap_allocations, 1u);
    CHECK_EQ(r.get8(deep->pixels), 0u);
    CHECK_EQ(r.get8(deep->pixels + deep->pixel_bytes / 2), 0u);
    CHECK_EQ(r.get8(deep->pixels + deep->pixel_bytes - 1), 0u);
}

void the_smallest_displayable_bitmap_is_64_by_64() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 narrow = alloc_bitmap(r, 63, 100, 32, kBmfDisplayable | kArgb32, 0);
    const u32 short_bm = alloc_bitmap(r, 100, 63, 32, kBmfDisplayable | kArgb32, 0);
    const u32 exact = alloc_bitmap(r, 64, 64, 32, kBmfDisplayable | kArgb32, 0);
    CHECK(r.graphics.deep(narrow) != nullptr);
    CHECK(r.graphics.deep(short_bm) != nullptr);
    CHECK(r.graphics.deep(exact) != nullptr);
    CHECK(!r.graphics.deep(narrow)->vram);
    CHECK(!r.graphics.deep(short_bm)->vram);
    CHECK(r.graphics.deep(narrow)->pixels < kTestGuestBytes);
    CHECK(r.graphics.deep(short_bm)->pixels < kTestGuestBytes);
    CHECK(r.graphics.deep(exact)->vram);
    CHECK_EQ(vram.bitmap_allocations, 1u);
}

void other_bitmaps_stay_in_fast_memory() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 plain = alloc_bitmap(r, 100, 100, 32, kArgb32, 0);
    CHECK(r.graphics.deep(plain) != nullptr);
    CHECK(!r.graphics.deep(plain)->vram);
    CHECK(r.graphics.deep(plain)->pixels >= kTestChipEnd);
    CHECK(r.graphics.deep(plain)->pixels < kTestGuestBytes);
    CHECK_EQ(vram.allocations, 0u);
}

void a_friends_bitmap_follows_it_into_the_window() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 screen = alloc_bitmap(r, 64, 64, 32, kBmfDisplayable | kArgb32, 0);
    CHECK(r.graphics.deep(screen) != nullptr);
    CHECK(r.graphics.deep(screen)->vram);
    const u32 follower = alloc_bitmap(r, 90, 70, 0, 0, screen);
    CHECK(r.graphics.deep(follower) != nullptr);
    CHECK(r.graphics.deep(follower)->vram);
    CHECK(in_window(vram, r.graphics.deep(follower)->pixels));
    const u32 ram = alloc_bitmap(r, 90, 70, 32, kArgb32, 0);
    CHECK(!r.graphics.deep(ram)->vram);
    const u32 ram_follower = alloc_bitmap(r, 90, 70, 0, 0, ram);
    CHECK(!r.graphics.deep(ram_follower)->vram);
    const u32 small = alloc_bitmap(r, 32, 32, 0, 0, screen);
    CHECK(!r.graphics.deep(small)->vram);
    CHECK_EQ(vram.bitmap_allocations, 2u);
}

void a_full_window_falls_back_to_fast_memory_once() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, 4096);
    r.graphics.set_video_memory(vram.memory());
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 first = alloc_bitmap(r, 64, 64, 32, kBmfDisplayable | kArgb32, 0);
    const u32 second = alloc_bitmap(r, 64, 64, 32, kBmfDisplayable | kArgb32, 0);
    CHECK(first != 0);
    CHECK(second != 0);
    CHECK(!r.graphics.deep(first)->vram);
    CHECK(!r.graphics.deep(second)->vram);
    CHECK(r.graphics.deep(first)->pixels >= kTestChipEnd);
    CHECK(r.graphics.deep(second)->pixels >= kTestChipEnd);
    CHECK(r.exec.free_bytes(ndk::MEMF_FAST) <= fast - 2 * 16384);
    CHECK_EQ(vram.allocations, 0u);
    CHECK_EQ(logged_times("vram: full, bitmap in fast memory"), 1u);
    free_bitmap(r, first);
    free_bitmap(r, second);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
}

void a_bitmap_in_the_window_goes_back_to_the_hook() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 any = r.exec.free_bytes();
    const u32 bm = alloc_bitmap(r, 64, 64, 32, kBmfDisplayable | kArgb32, 0);
    CHECK(bm != 0);
    const hombre::DeepBitmap* deep = r.graphics.deep(bm);
    CHECK(deep != nullptr);
    CHECK(deep->vram);
    const u32 after_alloc = r.exec.free_bytes();
    // A program may free the pixels itself: exec has no such block and
    // changes nothing.
    CHECK(!r.exec.free_mem(deep->pixels, deep->pixel_bytes));
    CHECK_EQ(r.exec.free_bytes(), after_alloc);
    CHECK_EQ(vram.frees, 0u);
    CHECK(r.graphics.deep(bm) != nullptr);
    free_bitmap(r, bm);
    CHECK(r.graphics.deep(bm) == nullptr);
    CHECK_EQ(vram.frees, 1u);
    CHECK_EQ(r.exec.free_bytes(), any);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
}

void screen_buffers_live_in_the_window() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 screen = open_screen(r, display_modes::hombre_id(0, 2));
    CHECK(screen != 0);
    const hombre::DeepBitmap* deep = r.graphics.deep(screen + ndk::sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->vram);
    CHECK(in_window(vram, deep->pixels));
    CHECK_EQ(vram.screen_allocations, 2u);
    // Drawing through the screen's RastPort writes into the window.
    const u32 rp = screen + ndk::sc_RastPort;
    r.graphics.set_pens(rp, 2, 0, ndk::JAM1);
    r.graphics.rect_fill(rp, 400, 300, 420, 320);
    CHECK(r.get32(deep->pixels + 310 * deep->bytes_per_row + 410 * 4) != 0);
    // A window's own bitmap stays in fast memory.
    const u32 window = open_window(r, screen);
    CHECK(window != 0);
    const hombre::DeepBitmap* window_deep =
        r.graphics.deep(r.get32(r.get32(window + ndk::wd_RPort) + ndk::rp_BitMap));
    CHECK(window_deep != nullptr);
    CHECK(!window_deep->vram);
    CHECK(window_deep->pixels < kTestGuestBytes);
    r.intuition.close_window(window);
    CHECK(r.intuition.close_screen(screen));
    CHECK_EQ(vram.frees, 2u);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    display_modes::configure_hombre(0, 0, 0);
}

void a_small_window_keeps_a_screen_in_fast_memory() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, 1u << 20);
    r.graphics.set_video_memory(vram.memory());
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 screen = open_screen(r, display_modes::hombre_id(0, 2));
    CHECK(screen != 0);
    const hombre::DeepBitmap* deep = r.graphics.deep(screen + ndk::sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(!deep->vram);
    CHECK(deep->pixels >= kTestChipEnd);
    CHECK(deep->pixels < kTestGuestBytes);
    CHECK_EQ(vram.allocations, 0u);
    CHECK_EQ(logged_times("vram: full, bitmap in fast memory"), 1u);
    CHECK(r.intuition.close_screen(screen));
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    display_modes::configure_hombre(0, 0, 0);
}

void planar_screens_stay_in_chip_memory() {
    GfxRig r(kWindowBytes);
    FakeVideoMemory vram(kTestGuestBytes, kWindowBytes);
    r.graphics.set_video_memory(vram.memory());
    const u32 screen = open_screen(r, 0x8004);
    CHECK(screen != 0);
    CHECK(r.graphics.deep(screen + ndk::sc_BitMap) == nullptr);
    CHECK_EQ(vram.allocations, 0u);
    CHECK(r.intuition.close_screen(screen));
}

void without_a_hook_nothing_moves() {
    GfxRig r(kWindowBytes);
    const u32 fast = r.exec.free_bytes(ndk::MEMF_FAST);
    const u32 any = r.exec.free_bytes();
    const u32 bm = alloc_bitmap(r, 100, 80, 32, kBmfDisplayable | kArgb32, 0);
    CHECK(bm != 0);
    const hombre::DeepBitmap* deep = r.graphics.deep(bm);
    CHECK(deep != nullptr);
    CHECK(!deep->vram);
    CHECK(deep->pixels >= kTestChipEnd);
    CHECK(deep->pixels < kTestGuestBytes);
    free_bitmap(r, bm);
    CHECK_EQ(r.exec.free_bytes(ndk::MEMF_FAST), fast);
    CHECK_EQ(r.exec.free_bytes(), any);
}

}

int main() {
    displayable_bitmap_lands_in_the_window();
    the_smallest_displayable_bitmap_is_64_by_64();
    other_bitmaps_stay_in_fast_memory();
    a_friends_bitmap_follows_it_into_the_window();
    a_full_window_falls_back_to_fast_memory_once();
    a_bitmap_in_the_window_goes_back_to_the_hook();
    screen_buffers_live_in_the_window();
    a_small_window_keeps_a_screen_in_fast_memory();
    planar_screens_stay_in_chip_memory();
    without_a_hook_nothing_moves();
    return check::finish("test_vram_bitmaps");
}
