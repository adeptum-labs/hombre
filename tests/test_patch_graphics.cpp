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

// Patches seen by Hombre's own calls to graphics.library.

#include "all_libs_rig.hpp"
#include "abi/hombre_patch.h"
#include "libs/raster_text.hpp"
#include "libs/rom_fonts.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kMarker = 0x2A2A2A2A;

struct Seen {
    u32 calls = 0;
    HombreRegs regs{};
    u32 text_count = 0;
    u8 text[16]{};
};

void record(HombreCall* call, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.regs = *regs;
    if (seen.text_count != 0) {
        const u8* chars =
            hombre_patch_api(HOMBRE_PATCH_ABI)->guest_bytes(call, regs->a[0], seen.text_count);
        CHECK(chars != nullptr);
        for (u32 i = 0; i < seen.text_count; ++i) {
            seen.text[i] = chars[i];
        }
    }
    regs->d[0] = kMarker;
}

// A rig with every library in it, graphics' base kept.
struct Libraries {
    Rig r;
    u32 graphics = 0;

    Libraries() {
        make_every_library(r);
        graphics = g_graphics.graphics_base();
    }
};

void install(u32 library, u32 lvo, HombrePatchFn fn, void* user) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0, fn,
                               user, "graphics probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void install(u32 library, u32 lvo, Seen& seen) { install(library, lvo, record, &seen); }

void alloc_deep_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::AllocBitMap, seen);
    CHECK_EQ(g_graphics.alloc_deep_bitmap(0x1111, 0x2222, PixFmt::Rgb16), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 0x1111u);
    CHECK_EQ(seen.regs.d[1], 0x2222u);
    CHECK_EQ(seen.regs.d[2], 16u);
    CHECK_EQ(seen.regs.d[3], 0x80u | (5u << 24));
    CHECK_EQ(seen.regs.a[0], 0u);
}

void free_deep_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::FreeBitMap, seen);
    g_graphics.free_deep_bitmap(0x1234);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1234u);
}

void alloc_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::AllocBitMap, seen);
    CHECK_EQ(g_graphics.alloc_bitmap(0x111, 0x222, 3, 1, 0x4444), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 0x111u);
    CHECK_EQ(seen.regs.d[1], 0x222u);
    CHECK_EQ(seen.regs.d[2], 3u);
    CHECK_EQ(seen.regs.d[3], 1u);
    CHECK_EQ(seen.regs.a[0], 0x4444u);
}

void free_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::FreeBitMap, seen);
    g_graphics.free_bitmap(0x1234);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1234u);
}

void change_vp_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::ChangeVPBitMap, seen);
    g_graphics.change_vp_bitmap(0x111, 0x222, 0x333);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x111u);
    CHECK_EQ(seen.regs.a[1], 0x222u);
    CHECK_EQ(seen.regs.a[2], 0x333u);
}

void alloc_dbuf_info_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::AllocDBufInfo, seen);
    CHECK_EQ(g_graphics.alloc_dbuf_info(0x444), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x444u);
}

void free_dbuf_info_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::FreeDBufInfo, seen);
    g_graphics.free_dbuf_info(0x555);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x555u);
}

void open_font_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::OpenFont, seen);
    CHECK_EQ(g_graphics.open_font(0x2345), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x2345u);
}

void close_font_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::CloseFont, seen);
    g_graphics.close_font(0x3456);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x3456u);
}

void init_rastport_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::InitRastPort, seen);
    g_graphics.init_rastport(0x4567);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x4567u);
}

void set_a_pen_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SetAPen, seen);
    g_graphics.set_a_pen(0x5678, 0x12);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x5678u);
    CHECK_EQ(seen.regs.d[0], 0x12u);
}

void set_b_pen_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SetBPen, seen);
    g_graphics.set_b_pen(0x6789, 0x34);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x6789u);
    CHECK_EQ(seen.regs.d[0], 0x34u);
}

void set_soft_style_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SetSoftStyle, seen);
    CHECK_EQ(g_graphics.set_soft_style(0x89AB, 2, 7), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x89ABu);
    CHECK_EQ(seen.regs.d[0], 2u);
    CHECK_EQ(seen.regs.d[1], 7u);
}

void set_dr_md_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SetDrMd, seen);
    g_graphics.set_dr_md(0x789A, 0xC0);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x789Au);
    CHECK_EQ(seen.regs.d[0], 0xC0u);
}

void move_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::Move, seen);
    g_graphics.move(0x89AB, 0x111, 0x222);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x89ABu);
    CHECK_EQ(seen.regs.d[0], 0x111u);
    CHECK_EQ(seen.regs.d[1], 0x222u);
}

void rect_fill_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::RectFill, seen);
    g_graphics.rect_fill(0x9ABC, 0x11, 0x22, 0x33, 0x44);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x9ABCu);
    CHECK_EQ(seen.regs.d[0], 0x11u);
    CHECK_EQ(seen.regs.d[1], 0x22u);
    CHECK_EQ(seen.regs.d[2], 0x33u);
    CHECK_EQ(seen.regs.d[3], 0x44u);
}

void draw_line_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::Draw, seen);
    g_graphics.draw_line(0xABCD, 0x55, 0x66);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0xABCDu);
    CHECK_EQ(seen.regs.d[0], 0x55u);
    CHECK_EQ(seen.regs.d[1], 0x66u);
}

void scroll_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::ScrollRaster, seen);
    g_graphics.scroll(0xBCDE, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0xBCDEu);
    CHECK_EQ(seen.regs.d[0], 0x71u);
    CHECK_EQ(seen.regs.d[1], 0x72u);
    CHECK_EQ(seen.regs.d[2], 0x73u);
    CHECK_EQ(seen.regs.d[3], 0x74u);
    CHECK_EQ(seen.regs.d[4], 0x75u);
    CHECK_EQ(seen.regs.d[5], 0x76u);
}

void set_font_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SetFont, seen);
    g_graphics.set_font(0xCDEF, 0x8888);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0xCDEFu);
    CHECK_EQ(seen.regs.a[0], 0x8888u);
}

void blt_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::BltBitMap, seen);
    CHECK_EQ(g_graphics.blt_bitmap(0x11111111, 1, 2, 0x22222222, 3, 4, 5, 6, 0xC0, 0xFF), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x11111111u);
    CHECK_EQ(seen.regs.d[0], 1u);
    CHECK_EQ(seen.regs.d[1], 2u);
    CHECK_EQ(seen.regs.a[1], 0x22222222u);
    CHECK_EQ(seen.regs.d[2], 3u);
    CHECK_EQ(seen.regs.d[3], 4u);
    CHECK_EQ(seen.regs.d[4], 5u);
    CHECK_EQ(seen.regs.d[5], 6u);
    CHECK_EQ(seen.regs.d[6], 0xC0u);
    CHECK_EQ(seen.regs.d[7], 0xFFu);
    CHECK_EQ(seen.regs.a[2], 0u);
}

void blt_bitmap_rastport_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::BltBitMapRastPort, seen);
    g_graphics.blt_bitmap_rastport(0x33333333, 0x21, 0x22, 0x44444444, 0x23, 0x24, 0x25, 0x26,
                                   0xC0);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x33333333u);
    CHECK_EQ(seen.regs.d[0], 0x21u);
    CHECK_EQ(seen.regs.d[1], 0x22u);
    CHECK_EQ(seen.regs.a[1], 0x44444444u);
    CHECK_EQ(seen.regs.d[2], 0x23u);
    CHECK_EQ(seen.regs.d[3], 0x24u);
    CHECK_EQ(seen.regs.d[4], 0x25u);
    CHECK_EQ(seen.regs.d[5], 0x26u);
    CHECK_EQ(seen.regs.d[6], 0xC0u);
}

void blt_mask_bitmap_rastport_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::BltMaskBitMapRastPort, seen);
    g_graphics.blt_mask_bitmap_rastport(0x55555555, 0x31, 0x32, 0x66666666, 0x33, 0x34, 0x35,
                                        0x36, 0x20, 0x77777777);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x55555555u);
    CHECK_EQ(seen.regs.d[0], 0x31u);
    CHECK_EQ(seen.regs.d[1], 0x32u);
    CHECK_EQ(seen.regs.a[1], 0x66666666u);
    CHECK_EQ(seen.regs.d[2], 0x33u);
    CHECK_EQ(seen.regs.d[3], 0x34u);
    CHECK_EQ(seen.regs.d[4], 0x35u);
    CHECK_EQ(seen.regs.d[5], 0x36u);
    CHECK_EQ(seen.regs.d[6], 0x20u);
    CHECK_EQ(seen.regs.a[2], 0x77777777u);
}

void copy_super_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::CopySBitMap, seen);
    g_graphics.copy_super_bitmap(0x2468);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x2468u);
}

void sync_super_bitmap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.graphics, graphics_lvo::SyncSBitMap, seen);
    g_graphics.sync_super_bitmap(0x1357);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1357u);
}

void text_runs_the_patch_with_the_characters() {
    Libraries l;
    Seen seen;
    seen.text_count = 3;
    install(l.graphics, graphics_lvo::Text, seen);
    const u8 chars[] = {'h', 'o', 'i'};
    g_graphics.text(0xD000, chars, 3);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0xD000u);
    CHECK_EQ(seen.regs.d[0], 3u);
    CHECK(seen.regs.a[0] != 0);
    CHECK_EQ(seen.text[0], 'h');
    CHECK_EQ(seen.text[1], 'o');
    CHECK_EQ(seen.text[2], 'i');
}

struct Fonts {
    u32 rp = 0;
    u32 old = 0;
    u32 wanted = 0;
    u32 sets[2]{};
    u32 set_calls = 0;
    u32 text_calls = 0;
    u32 text_font = 0;
};

void record_set_font(HombreCall* call, HombreRegs* regs, void* user) {
    Fonts& fonts = *static_cast<Fonts*>(user);
    if (fonts.set_calls < 2) {
        fonts.sets[fonts.set_calls] = regs->a[0];
    }
    ++fonts.set_calls;
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

void record_text_font(HombreCall* call, HombreRegs* regs, void* user) {
    Fonts& fonts = *static_cast<Fonts*>(user);
    ++fonts.text_calls;
    const u8* at = hombre_patch_api(HOMBRE_PATCH_ABI)->guest_bytes(call, fonts.rp + rp_Font, 4);
    fonts.text_font = at != nullptr ? hombre_r32(at) : 0;
    regs->d[0] = kMarker;
}

void text_in_reaches_the_text_patch_and_restores_the_font() {
    Libraries l;
    Fonts fonts;
    fonts.rp = kData;
    fonts.old = 0x1111;
    fonts.wanted = 0x2222;
    l.r.put32(fonts.rp + rp_Font, fonts.old);
    install(l.graphics, graphics_lvo::SetFont, record_set_font, &fonts);
    install(l.graphics, graphics_lvo::Text, record_text_font, &fonts);
    const u8 chars[] = {'a', 'b'};
    g_graphics.text_in(fonts.rp, fonts.wanted, chars, 2);
    CHECK_EQ(fonts.text_calls, 1u);
    CHECK_EQ(fonts.text_font, fonts.wanted);
    CHECK_EQ(fonts.set_calls, 2u);
    CHECK_EQ(fonts.sets[0], fonts.wanted);
    CHECK_EQ(fonts.sets[1], fonts.old);
    CHECK_EQ(l.r.get32(fonts.rp + rp_Font), fonts.old);
}

void pass_on(HombreCall* call, HombreRegs* regs, void* user) {
    ++*static_cast<u32*>(user);
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

void a_patch_that_calls_on_allocates_the_same_format() {
    Libraries l;
    u32 calls = 0;
    install(l.graphics, graphics_lvo::AllocBitMap, pass_on, &calls);
    for (const PixFmt fmt : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        const u32 bitmap = g_graphics.alloc_deep_bitmap(32, 16, fmt);
        CHECK(g_graphics.deep(bitmap) != nullptr);
        CHECK(g_graphics.deep(bitmap) != nullptr && g_graphics.deep(bitmap)->fmt == fmt);
    }
    CHECK_EQ(calls, 3u);
}

// A deep RastPort at kData and a ROM font whose cells are not 8 wide.
u32 make_other_font(Libraries& l) {
    RomFont other{};
    u32 index = 0;
    while (rom_font(index, other) && other.x_size == 8) {
        ++index;
    }
    CHECK(other.x_size != 8);
    constexpr u32 kAttr = kData + 0x500;
    l.r.put32(kAttr + ta_Name, l.r.str(kData + 0x600, other.name));
    l.r.put16(kAttr + ta_YSize, other.y_size);
    const u32 font = g_graphics.open_font(kAttr);
    const u32 bitmap = g_graphics.alloc_deep_bitmap(64, 32, PixFmt::Argb32);
    CHECK(font != 0);
    CHECK(bitmap != 0);
    g_graphics.init_rastport(kData);
    l.r.put32(kData + rp_BitMap, bitmap);
    return font;
}

struct Styles {
    u32 calls = 0;
    u32 algo = 0;
    u32 spacing = 0;
};

void record_styles(HombreCall* call, HombreRegs*, void* user) {
    Styles& styles = *static_cast<Styles*>(user);
    ++styles.calls;
    const HombrePatchApi* api = hombre_patch_api(HOMBRE_PATCH_ABI);
    const u8* algo = api->guest_bytes(call, kData + rp_AlgoStyle, 1);
    const u8* spacing = api->guest_bytes(call, kData + rp_TxSpacing, 2);
    styles.algo = algo != nullptr ? *algo : 0;
    styles.spacing = spacing != nullptr ? hombre_r16(spacing) : 0;
}

// A patch on Text finds the styles and spacing asked for in the RastPort,
// which has its own back afterwards.
void text_reaches_its_patch_in_the_style_given() {
    Libraries l;
    Styles styles;
    l.r.put8(kData + rp_AlgoStyle, FSF_BOLD);
    l.r.put16(kData + rp_TxSpacing, 5);
    install(l.graphics, graphics_lvo::Text, record_styles, &styles);
    const u8 chars[] = {'a', 'b'};
    raster::TextStyle italic;
    italic.algo = FSF_ITALIC;
    italic.spacing = 3;
    g_graphics.styled_text_in(kData, 0, italic, chars, 2);
    CHECK_EQ(styles.algo, FSF_ITALIC);
    CHECK_EQ(styles.spacing, 3u);
    g_graphics.plain_text_in(kData, 0, chars, 2);
    CHECK_EQ(styles.algo, 0u);
    CHECK_EQ(styles.spacing, 0u);
    g_graphics.text_in(kData, 0, chars, 2);
    CHECK_EQ(styles.algo, FSF_BOLD);
    CHECK_EQ(styles.spacing, 5u);
    CHECK_EQ(styles.calls, 3u);
    CHECK_EQ(l.r.get8(kData + rp_AlgoStyle), FSF_BOLD);
    CHECK_EQ(l.r.get16(kData + rp_TxSpacing), 5u);
}

// A patch the scheduler may not run leaves the drawing to the library, which
// still draws in the font it was given.
void a_refused_text_in_draws_in_the_font_given() {
    Libraries l;
    const u32 font = make_other_font(l);
    Seen seen;
    install(l.graphics, graphics_lvo::Text, seen);
    const u8 chars[] = {'a', 'b'};
    const u32 width = g_graphics.text_width(font, chars, 2);
    CHECK(width != 16);
    const SchedBusy busy(g_exec);
    CHECK_EQ(g_graphics.text_in(kData, font, chars, 2), width);
    CHECK_EQ(g_graphics.plain_text_in(kData, font, chars, 2), width);
    CHECK_EQ(seen.calls, 0u);
}

void a_patch_that_calls_on_draws_in_the_font_given() {
    Libraries l;
    const u32 font = make_other_font(l);
    u32 calls = 0;
    install(l.graphics, graphics_lvo::Text, pass_on, &calls);
    const u8 chars[] = {'a', 'b'};
    CHECK_EQ(g_graphics.text_in(kData, font, chars, 2), g_graphics.text_width(font, chars, 2));
    CHECK_EQ(g_graphics.text(kData, chars, 2), 16u);
    CHECK_EQ(calls, 2u);
}

void an_unpatched_method_runs_its_body() {
    Libraries l;
    const u32 rp = kData;
    l.r.put8(rp + rp_FgPen, 0);
    g_graphics.set_a_pen(rp, 5);
    CHECK_EQ(l.r.get8(rp + rp_FgPen), 5u);
}

}  // namespace

int main() {
    alloc_deep_bitmap_runs_the_patch();
    free_deep_bitmap_runs_the_patch();
    alloc_bitmap_runs_the_patch();
    free_bitmap_runs_the_patch();
    change_vp_bitmap_runs_the_patch();
    alloc_dbuf_info_runs_the_patch();
    free_dbuf_info_runs_the_patch();
    open_font_runs_the_patch();
    close_font_runs_the_patch();
    init_rastport_runs_the_patch();
    set_a_pen_runs_the_patch();
    set_soft_style_runs_the_patch();
    set_b_pen_runs_the_patch();
    set_dr_md_runs_the_patch();
    move_runs_the_patch();
    rect_fill_runs_the_patch();
    draw_line_runs_the_patch();
    scroll_runs_the_patch();
    set_font_runs_the_patch();
    blt_bitmap_runs_the_patch();
    blt_bitmap_rastport_runs_the_patch();
    blt_mask_bitmap_rastport_runs_the_patch();
    copy_super_bitmap_runs_the_patch();
    sync_super_bitmap_runs_the_patch();
    text_runs_the_patch_with_the_characters();
    text_in_reaches_the_text_patch_and_restores_the_font();
    a_patch_that_calls_on_allocates_the_same_format();
    text_reaches_its_patch_in_the_style_given();
    a_refused_text_in_draws_in_the_font_given();
    a_patch_that_calls_on_draws_in_the_font_given();
    an_unpatched_method_runs_its_body();
    return check::finish("test_patch_graphics");
}