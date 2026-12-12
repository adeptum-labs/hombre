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

#pragma once

#include "graphics.hpp"

#include "../../hardware/custom_chips.hpp"
#include "../../hardware/video_timing.hpp"
#include "../../image/remap.hpp"
#include "../chrome_palette.hpp"
#include "../display_modes.hpp"
#include "../tags.hpp"

#include "../exec/exec.hpp"
#include "../lock_set.hpp"
#include "../raster_text.hpp"
#include "../rom_fonts.hpp"
#include "../version.hpp"

#include <algorithm>

namespace hombre {

using m68k::Machine;
using native::Bus;
using i16 = __INT16_TYPE__;

// What the parts of graphics.library share.
namespace graphics_detail {

// The system's copper list: the display shows the front screen while
// COP1LC points at it, without running it. As on an Amiga it points the
// sprites at a blank one and ends by jumping to the list COP2LC names,
// which is the end that follows it while the system draws. A program that
// turns interrupts off, so that nothing writes COP2LC again, can put a
// list of its own there and keep COP1LC at the system's. The two zero
// words after the end are the blank sprite.
inline constexpr u32 kSpritePointerWords = 2 * CustomChips::kSprites;
inline constexpr u32 kJumpOffset = kSpritePointerWords * 4;
inline constexpr u32 kViewListOffset = kJumpOffset + 4;
inline constexpr u32 kBlankSpriteOffset = kViewListOffset + 4;
inline constexpr u32 kCopperListBytes = kBlankSpriteOffset + 4;
inline constexpr u16 kJumpToViewList[] = {0x008A, 0x0000, 0xFFFF, 0xFFFE, 0x0000, 0x0000};
inline constexpr u32 gb_TextFonts = 140;
inline constexpr u32 gb_DefaultFont = 154;
// What GfxBase says of the video standard: its DisplayFlags, the size of a
// normal display in lines and hires pixels, and a line's length in
// microseconds times 256.
inline constexpr u32 gb_DisplayFlags = 206;
inline constexpr u32 gb_NormalDisplayRows = 216;
inline constexpr u32 gb_NormalDisplayColumns = 218;
inline constexpr u32 gb_MicrosPerLine = 232;
inline constexpr u32 kDisplayNtsc = 0x01;
inline constexpr u32 kDisplayPal = 0x04;
inline constexpr u32 kDisplayReallyPal = 0x10;
inline constexpr u32 kNtFont = 12;
inline constexpr u32 kMaxFonts = 1024;
inline constexpr i32 kExactFontMatch = 32767;  // MAXFONTMATCHWEIGHT
inline constexpr u32 kMaxTextChars = 65536;

// The BitMap, the clip and the origin of a RastPort's drawing.
using View = raster::RastPortView;

inline raster::Pens pens(Bus& b, u32 rp) {
    return raster::Pens{static_cast<u8>(b.r8(rp + ndk::rp_FgPen)),
                        static_cast<u8>(b.r8(rp + ndk::rp_BgPen)),
                        static_cast<u8>(b.r8(rp + ndk::rp_DrawMode))};
}

inline i32 cp_x(Bus& b, u32 rp) { return static_cast<i16>(b.r16(rp + ndk::rp_cp_x)); }

inline i32 cp_y(Bus& b, u32 rp) { return static_cast<i16>(b.r16(rp + ndk::rp_cp_y)); }

inline bool drawable(Bus& b, const View& v, i32 x, i32 y) {
    return x >= 0 && y >= 0 && x < raster::pixel_width(v.bitmap) &&
           static_cast<u32>(y) < v.bitmap.rows && raster::in_clip(b, v.clip, x, y);
}

inline Rect unite(Rect a, const Rect& b) {
    if (b.x1 < b.x0) {
        return a;
    }
    if (a.x1 < a.x0) {
        return b;
    }
    if (b.x0 < a.x0) {
        a.x0 = b.x0;
    }
    if (b.y0 < a.y0) {
        a.y0 = b.y0;
    }
    if (b.x1 > a.x1) {
        a.x1 = b.x1;
    }
    if (b.y1 > a.y1) {
        a.y1 = b.y1;
    }
    return a;
}

// Tells the display about a change in a shown screen's bitmap, and the
// damage sink about a change in any bitmap.
inline void report(const DisplayState* display, Machine& m, const View& v, const Rect& changed) {
    if (display == nullptr || changed.x1 < changed.x0) {
        return;
    }
    const u32 shown = screen_showing(*display, v.bitmap_addr);
    if (shown != 0 && display->sink.refresh != nullptr) {
        // The display reads the screen's pixels, so the accelerator must be
        // done with them first. A report of only a bitmap address has no
        // loaded View to say whether they are in video memory.
        if (v.bitmap.vram) {
            raster::cpu_access(v.bitmap);
        } else {
            raster::wait_accel();
        }
        display->sink.refresh(display->sink.ctx, m, shown, changed);
    }
    if (display->damage.damaged != nullptr) {
        display->damage.damaged(display->damage.ctx, m, v.bitmap_addr, changed);
    }
}

struct ColorMapTables {
    u32 limit = 0;
    u32 table = 0;
    u32 low_table = 0;
    bool ok = false;
};

inline ColorMapTables colormap_tables(Bus& b, u32 map) {
    ColorMapTables t;
    if (map == 0) {
        return t;
    }
    t.limit = b.r16(map + ndk::cm_Count);
    if (t.limit > 256) {
        t.limit = 256;
    }
    t.table = b.r32(map + ndk::cm_ColorTable);
    if (b.r8(map + ndk::cm_Type) >= ndk::COLORMAP_TYPE_V39) {
        t.low_table = b.r32(map + ndk::cm_LowColorBits);
    }
    t.ok = b.ok() && t.table != 0;
    return t;
}

inline void fill_span(Bus& b, const View& v, i32 y, i32 x0, i32 x1, u32 pen, Rect& dirty) {
    if (x1 < x0) {
        return;
    }
    const Rect r = raster::fill_rect(b, v.bitmap, v.clip, Rect{x0, y, x1, y}, pen);
    dirty = unite(dirty, r);
}

// How an area fill paints: in the A pen, or, when the RastPort has an
// area pattern, the pattern in its draw mode. The pattern is 2^AreaPtSz
// rows of 16 bits, a row to a line and the top bit leftmost, laid from
// the RastPort's own 0, 0, whose place in the BitMap the origin is.
struct AreaFill {
    u32 pen;
    u32 bg;
    u32 mode;
    u32 pattern;
    u32 rows;
    i32 origin_x;
    i32 origin_y;
};

// A pattern of several planes, which a negative AreaPtSz gives, fills in
// the A pen alone.
inline AreaFill area_fill(Bus& b, u32 rp, const View& v) {
    AreaFill f{b.r8(rp + ndk::rp_FgPen), b.r8(rp + ndk::rp_BgPen), b.r8(rp + ndk::rp_DrawMode),
               b.r32(rp + ndk::rp_AreaPtrn),  1, v.origin_x, v.origin_y};
    const i32 size = static_cast<i8>(b.r8(rp + ndk::rp_AreaPtSz));
    if (size < 0 || size > 8) {
        f.pattern = 0;
    } else {
        f.rows = 1u << size;
    }
    return f;
}

// One row of an area fill from x0 to x1. Through a pattern, a set bit
// paints the A pen and a clear one, in JAM2, the B pen; INVERSVID turns
// the bits over first, and COMPLEMENT turns over the pixels of the set
// bits instead.
inline void fill_area_span(Bus& b, const View& v, const AreaFill& f, i32 y, i32 x0, i32 x1,
                           Rect& dirty) {
    if (x1 < x0) {
        return;
    }
    if (f.pattern == 0) {
        fill_span(b, v, y, x0, x1, f.pen, dirty);
        return;
    }
    const u32 row = static_cast<u32>(y - f.origin_y) & (f.rows - 1);
    const u32 bits = b.r16(f.pattern + row * 2);
    if (!b.ok()) {
        return;
    }
    const bool invert = (f.mode & ndk::INVERSVID) != 0;
    const bool complement = (f.mode & ndk::COMPLEMENT) != 0;
    const bool jam2 = (f.mode & ndk::JAM2) != 0;
    // What a pixel gets: 0 nothing, 1 the A pen, 2 the B pen, 3 complemented.
    const auto action = [&](i32 x) {
        const u32 bit = 15 - (static_cast<u32>(x - f.origin_x) & 15);
        const bool set = (((bits >> bit) & 1u) != 0) != invert;
        if (complement) {
            return set ? 3 : 0;
        }
        return set ? 1 : jam2 ? 2 : 0;
    };
    for (i32 x = x0; x <= x1;) {
        const int what = action(x);
        i32 end = x;
        while (end < x1 && action(end + 1) == what) {
            ++end;
        }
        const Rect run{x, y, end, y};
        if (what == 1 || what == 2) {
            dirty = unite(dirty,
                          raster::fill_rect(b, v.bitmap, v.clip, run, what == 1 ? f.pen : f.bg));
        } else if (what == 3) {
            dirty = unite(dirty, raster::complement_rect(b, v.bitmap, v.clip, run, 0xFF));
        }
        x = end + 1;
    }
}

// The most rectangles one region keeps; an operation that would need more
// fails and leaves the region as it was.
inline constexpr u32 kMaxRegionRects = 256;

// A region's area as disjoint rectangles in absolute coordinates.
struct RectSet {
    Rect rects[kMaxRegionRects]{};
    u32 count = 0;
    bool overflow = false;

    void add(const Rect& r) {
        if (r.x1 < r.x0 || r.y1 < r.y0) {
            return;
        }
        if (count == kMaxRegionRects) {
            overflow = true;
            return;
        }
        rects[count++] = r;
    }
};

inline Rect read_rect(Bus& b, u32 at) {
    return Rect{static_cast<i16>(b.r16(at)), static_cast<i16>(b.r16(at + 2)),
                static_cast<i16>(b.r16(at + 4)), static_cast<i16>(b.r16(at + 6))};
}

}

using namespace graphics_detail;

struct GraphicsNatives {
    static Graphics& of(void* ctx) { return *static_cast<Graphics*>(ctx); }

    static void clear_screen(void* ctx, Machine& m);

    static void text_length(void* ctx, Machine& m);

    static void write_extent(Bus& b, u32 extent, const raster::Font& font,
                             const raster::TextSpan& span);

    static void text_extent(void* ctx, Machine& m);

    static void text_fit(void* ctx, Machine& m);

    static void text(void* ctx, Machine& m);

    static void set_font(void* ctx, Machine& m);

    static void open_font(void* ctx, Machine& m);

    // CloseFont(textFont A1): one accessor fewer. The font stays in memory.
    static void close_font(void* ctx, Machine& m) { of(ctx).close_font_body(m.cpu.a[1]); }

    static void add_font(void* ctx, Machine& m);

    static void rem_font(void*, Machine& m);

    static void load_rgb4(void* ctx, Machine& m);

    static void init_rastport(void* ctx, Machine& m);

    static void set_rast(void* ctx, Machine& m);

    static void move(void* ctx, Machine& m);

    static void draw(void* ctx, Machine& m);

    static void poly_draw(void* ctx, Machine& m);

    static void clip_blit(void* ctx, Machine& m);

    static void set_rgb4(void* ctx, Machine& m);



    // --- regions -------------------------------------------------------------

    static bool store_region(Graphics& g, Bus& b, u32 region, const RectSet& set);

    static void clear_rects(Graphics& g, Bus& b, u32 region);

    static Rect rect_arg(Bus& b, u32 at) { return read_rect(b, at); }

    static void new_region(void* ctx, Machine& m);

    static void dispose_region(void* ctx, Machine& m);

    static void clear_region(void* ctx, Machine& m);

    static void rect_op(void* ctx, Machine& m, int op);

    static void or_rect_region(void* ctx, Machine& m) { rect_op(ctx, m, 0); }
    static void and_rect_region(void* ctx, Machine& m) { rect_op(ctx, m, 1); }
    static void clear_rect_region(void* ctx, Machine& m) { rect_op(ctx, m, 2); }
    static void xor_rect_region(void* ctx, Machine& m) { rect_op(ctx, m, 3); }

    static void region_op(void* ctx, Machine& m, bool both);

    static void or_region_region(void* ctx, Machine& m) { region_op(ctx, m, false); }
    static void and_region_region(void* ctx, Machine& m) { region_op(ctx, m, true); }

    // --- area fill -----------------------------------------------------------

    static void init_area(void*, Machine& m);

    static i32 add_vector(Bus& b, u32 rp, i32 x, i32 y, u8 kind);

    static void area_move(void*, Machine& m);

    static void area_draw(void*, Machine& m);

    static void area_ellipse(void*, Machine& m);

    static void area_end(void* ctx, Machine& m);

    static void flood(void* ctx, Machine& m);

    static void draw_ellipse(void* ctx, Machine& m);

    // Drawing finishes before each call returns: there is no blitter to
    // wait for.
    static void wait_blit(void*, Machine&) {}

    // OwnBlitter() and DisownBlitter(): the native drawing does not use the
    // chip's blitter, so there is nothing to take or give back.
    static void own_blitter(void*, Machine&) {}
    static void disown_blitter(void*, Machine&) {}

    static void wait_tof(void* ctx, Machine&);

    static void load_view(void* ctx, Machine& m);

    static void v_beam_pos(void* ctx, Machine& m);

    static void lock_layer_rom(void* ctx, Machine& m);
    static void unlock_layer_rom(void* ctx, Machine& m);
    static void attempt_lock_layer_rom(void* ctx, Machine& m);

    static void sync_sbitmap(void* ctx, Machine& m);
    static void copy_sbitmap(void* ctx, Machine& m);

    static void blt_bitmap_rastport(void* ctx, Machine& m);

    static void blt_mask_bitmap_rastport(void* ctx, Machine& m);

    static void blt_bitmap(void* ctx, Machine& m);

    static void blt_clear(void*, Machine& m);

    static void init_tmp_ras(void*, Machine& m);

    static void rect_fill(void* ctx, Machine& m);

    static void erase_rect(void* ctx, Machine& m);

    static void get_color_map(void* ctx, Machine& m);

    static void free_color_map(void* ctx, Machine& m);

    static void pixel_array8(void* ctx, Machine& m, bool write);

    static void write_pixel_array8(void* ctx, Machine& m) { pixel_array8(ctx, m, true); }
    static void read_pixel_array8(void* ctx, Machine& m) { pixel_array8(ctx, m, false); }

    static void pixel_line8(void* ctx, Machine& m, bool write);

    static void write_pixel_line8(void* ctx, Machine& m) { pixel_line8(ctx, m, true); }
    static void read_pixel_line8(void* ctx, Machine& m) { pixel_line8(ctx, m, false); }

    static void write_chunky_pixels(void* ctx, Machine& m);

    static void read_pixel(void*, Machine& m);

    static void blt_template(void* ctx, Machine& m);

    static void write_pixel(void* ctx, Machine& m);

    static void set_apen(void* ctx, Machine& m);

    static void set_bpen(void* ctx, Machine& m);

    static void set_drmd(void* ctx, Machine& m);

    static void init_bitmap(void*, Machine& m);

    static void scroll_raster(void* ctx, Machine& m);

    // The RPTAG_ attributes of a RastPort: its font, pens, mode, write mask
    // and largest pen, and for GetRPAttrsA the bounds drawing may reach.
    static constexpr u32 RPTAG_Font = 0x80000000;
    static constexpr u32 RPTAG_APen = 0x80000002;
    static constexpr u32 RPTAG_BPen = 0x80000003;
    static constexpr u32 RPTAG_DrMd = 0x80000004;
    static constexpr u32 RPTAG_OutlinePen = 0x80000005;
    static constexpr u32 RPTAG_WriteMask = 0x80000006;
    static constexpr u32 RPTAG_MaxPen = 0x80000007;
    static constexpr u32 RPTAG_DrawBounds = 0x80000008;

    static void rp_attrs(Machine& m, u32 rp, u32 tags, bool set);

    static void set_rp_attrs(void*, Machine& m) { rp_attrs(m, m.cpu.a[0], m.cpu.a[1], true); }
    static void get_rp_attrs(void*, Machine& m) { rp_attrs(m, m.cpu.a[0], m.cpu.a[1], false); }

    // ScrollRasterBF: ScrollRaster; the uncovered part takes pen 0, as the
    // layer's default backfill gives it.
    static void scroll_raster_bf(void* ctx, Machine& m) { scroll_raster(ctx, m); }

    static void ask_font(void* ctx, Machine& m);

    static void alloc_raster(void* ctx, Machine& m);

    // The pen and mode readers of V39, and their setters.
    static void get_a_pen(void*, Machine& m) { rp_byte(m, ndk::rp_FgPen); }
    static void get_b_pen(void*, Machine& m) { rp_byte(m, ndk::rp_BgPen); }
    static void get_dr_md(void*, Machine& m) { rp_byte(m, ndk::rp_DrawMode); }
    static void get_outline_pen(void*, Machine& m) { rp_byte(m, ndk::rp_AOlPen); }

    static void rp_byte(Machine& m, u32 offset) {
        Bus b(m);
        const u32 value = b.r8(m.cpu.a[0] + offset);
        if (b.ok()) {
            native::set_result(m, value);
        }
    }

    static void set_ab_pen_dr_md(void* ctx, Machine& m);

    static void set_outline_pen(void*, Machine& m);

    static void set_write_mask(void*, Machine& m);

    // SetMaxPen(rp A0, pen D0) only tells which pens drawing will use.
    static void set_max_pen(void*, Machine&) {}

    static void get_bitmap_attr(void* ctx, Machine& m);

    static void alloc_bitmap(void* ctx, Machine& m);

    // FreeBitMap(bitmap A0): one AllocBitMap made.
    static void free_bitmap(void* ctx, Machine& m) { of(ctx).free_bitmap_body(m.cpu.a[0]); }

    static void alloc_dbuf_info(void* ctx, Machine& m);

    // FreeDBufInfo(dbi A1)
    static void free_dbuf_info(void* ctx, Machine& m) { of(ctx).free_dbuf_info_body(m.cpu.a[1]); }

    static void change_vp_bitmap(void* ctx, Machine& m);

    static void free_raster(void* ctx, Machine& m);

    static void get_rgb4(void*, Machine& m);

    static void set_rgb32(void* ctx, Machine& m);

    static void load_rgb32(void* ctx, Machine& m);

    static void get_rgb32(void*, Machine& m);

    static u32 planes_of(u32 colors);

    static u32 pen_holders(const Graphics& g, u32 pen, u32 colors);

    static i32 free_pen(const Graphics& g, u32 colors);

    static i32 nearest_pen(Graphics& g, u32 map, u32 colors, u32 limit, u32 r, u32 gr, u32 bl,
                           bool shared_only);

    static void obtain_pen(void* ctx, Machine& m);

    static void release_pen(void* ctx, Machine& m);

    static void obtain_best_pen(void* ctx, Machine& m);

    static void find_color(void* ctx, Machine& m);

    static u32 mode_id_of_viewport(Graphics& g, Bus& b, u32 vp);

    static void get_vp_mode_id(void* ctx, Machine& m);

    // struct MonitorSpec (graphics/monitor.h): its ExtendedNode, the ratios
    // of the display to a standard one, its open count and its size.
    static constexpr u32 xln_Subsystem = 14;
    static constexpr u32 xln_Subtype = 15;
    static constexpr u32 ms_ratioh = 26;
    static constexpr u32 ms_ratiov = 30;
    static constexpr u32 ms_total_rows = 34;
    static constexpr u32 ms_total_colorclocks = 36;
    static constexpr u32 ms_OpenCount = 48;
    static constexpr u32 kMonitorSpecBytes = 160;
    static constexpr u32 kRatioUnity = 16;
    static constexpr u32 kNtGraphics = 9;
    static constexpr u32 kSsGraphics = 2;
    static constexpr u32 kMonitorSpecType = 0;

    static u32 make_monitor_spec(Graphics& g, Bus& b, const char* name, u32 total_rows,
                                 u32 colorclocks);

    static u32 monitor_spec(Graphics& g, Bus& b, u32 monitor);

    // SetChipRev(want D0): the machine has the whole chip set, whatever
    // is asked for: the AGA bits with the ECS ones.
    static void set_chip_rev(void*, Machine& m) { native::set_result(m, 0xF); }

    static void video_control(void*, Machine& m);

    static void open_monitor(void* ctx, Machine& m);

    static void close_monitor(void* ctx, Machine& m);

    static u32 monitor_of(u32 id);

    static void find_display_info(void*, Machine& m);

    static void next_display_info(void*, Machine& m);

    static void get_display_info_data(void* ctx, Machine& m);

    static void best_mode_id(void* ctx, Machine& m);

    static void mode_not_available(void*, Machine& m);

    static u32 copy_tags(Graphics& g, Bus& b, u32 tags);

    static void free_tags(Graphics& g, Bus& b, u32 list);

    static void extend_font(void* ctx, Machine& m);

    static bool extend(Graphics& g, Bus& b, u32 font, u32 tags);

    static void strip_font(void* ctx, Machine& m);

    static u32 soft_styles(Bus& b, u32 rp);

    static void ask_soft_style(void*, Machine& m);

    static void set_soft_style(void* ctx, Machine& m);

    static void weigh_ta_match(void*, Machine& m);

    static void set_rgb32_cm(void* ctx, Machine& m);
};

// graphics' gated functions.
inline constexpr FunctionDef kAllocBitMap{graphics_lvo::AllocBitMap, "AllocBitMap",
                                          GraphicsNatives::alloc_bitmap, 5,
                                          {Reg::D0, Reg::D1, Reg::D2, Reg::D3, Reg::A0}, false, 0,
                                          false};
inline constexpr FunctionDef kFreeBitMap{graphics_lvo::FreeBitMap, "FreeBitMap",
                                         GraphicsNatives::free_bitmap, 1, {Reg::A0}, false, 0,
                                         true};
inline constexpr FunctionDef kChangeVPBitMap{graphics_lvo::ChangeVPBitMap, "ChangeVPBitMap",
                                             GraphicsNatives::change_vp_bitmap, 3,
                                             {Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
inline constexpr FunctionDef kAllocDBufInfo{graphics_lvo::AllocDBufInfo, "AllocDBufInfo",
                                            GraphicsNatives::alloc_dbuf_info, 1, {Reg::A0}, false,
                                            0, false};
inline constexpr FunctionDef kFreeDBufInfo{graphics_lvo::FreeDBufInfo, "FreeDBufInfo",
                                           GraphicsNatives::free_dbuf_info, 1, {Reg::A1}, false, 0,
                                           true};
inline constexpr FunctionDef kOpenFont{graphics_lvo::OpenFont, "OpenFont",
                                       GraphicsNatives::open_font, 1, {Reg::A0}, false, 0, true};
inline constexpr FunctionDef kCloseFont{graphics_lvo::CloseFont, "CloseFont",
                                        GraphicsNatives::close_font, 1, {Reg::A1}, false, 0, true};
inline constexpr FunctionDef kInitRastPort{graphics_lvo::InitRastPort, "InitRastPort",
                                           GraphicsNatives::init_rastport, 1, {Reg::A1}, false, 0,
                                           true};
inline constexpr FunctionDef kSetAPen{graphics_lvo::SetAPen, "SetAPen", GraphicsNatives::set_apen,
                                      2, {Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kSetBPen{graphics_lvo::SetBPen, "SetBPen", GraphicsNatives::set_bpen,
                                      2, {Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kSetDrMd{graphics_lvo::SetDrMd, "SetDrMd", GraphicsNatives::set_drmd,
                                      2, {Reg::A1, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kMove{graphics_lvo::Move, "Move", GraphicsNatives::move, 3,
                                   {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
inline constexpr FunctionDef kRectFill{graphics_lvo::RectFill, "RectFill",
                                       GraphicsNatives::rect_fill, 5,
                                       {Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0,
                                       true};
inline constexpr FunctionDef kDraw{graphics_lvo::Draw, "Draw", GraphicsNatives::draw, 3,
                                   {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
inline constexpr FunctionDef kScrollRaster{graphics_lvo::ScrollRaster, "ScrollRaster",
                                           GraphicsNatives::scroll_raster, 7,
                                           {Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::D3, Reg::D4,
                                            Reg::D5}, false, 0, true};
inline constexpr FunctionDef kSetFont{graphics_lvo::SetFont, "SetFont", GraphicsNatives::set_font,
                                      2, {Reg::A1, Reg::A0}, false, 0, true};
inline constexpr FunctionDef kBltBitMap{graphics_lvo::BltBitMap, "BltBitMap",
                                        GraphicsNatives::blt_bitmap, 11,
                                        {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2, Reg::D3,
                                         Reg::D4, Reg::D5, Reg::D6, Reg::D7, Reg::A2}, false, 0,
                                        true};
inline constexpr FunctionDef kBltBitMapRastPort{graphics_lvo::BltBitMapRastPort,
                                                "BltBitMapRastPort",
                                                GraphicsNatives::blt_bitmap_rastport, 9,
                                                {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2,
                                                 Reg::D3, Reg::D4, Reg::D5, Reg::D6}, false, 0,
                                                true};
inline constexpr FunctionDef kBltMaskBitMapRastPort{graphics_lvo::BltMaskBitMapRastPort,
                                                    "BltMaskBitMapRastPort",
                                                    GraphicsNatives::blt_mask_bitmap_rastport, 10,
                                                    {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2,
                                                     Reg::D3, Reg::D4, Reg::D5, Reg::D6, Reg::A2},
                                                    false, 0, true};
inline constexpr FunctionDef kCopySBitMap{graphics_lvo::CopySBitMap, "CopySBitMap",
                                          GraphicsNatives::copy_sbitmap, 1, {Reg::A0}, false, 0,
                                          true};
inline constexpr FunctionDef kSyncSBitMap{graphics_lvo::SyncSBitMap, "SyncSBitMap",
                                          GraphicsNatives::sync_sbitmap, 1, {Reg::A0}, false, 0,
                                          true};
inline constexpr FunctionDef kSetSoftStyle{graphics_lvo::SetSoftStyle, "SetSoftStyle",
                                           GraphicsNatives::set_soft_style, 3,
                                           {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
inline constexpr FunctionDef kText{graphics_lvo::Text, "Text", GraphicsNatives::text, 3,
                                   {Reg::A1, Reg::A0, Reg::D0}, false, 0, true};
inline constexpr FunctionDef kOwnBlitter{graphics_lvo::OwnBlitter, "OwnBlitter",
                                         GraphicsNatives::own_blitter, 0, {}, false, 0, true};
inline constexpr FunctionDef kDisownBlitter{graphics_lvo::DisownBlitter, "DisownBlitter",
                                            GraphicsNatives::disown_blitter, 0, {}, false, 0, true};

// The slot of the vector at lvo, as make_native_library fills them.
inline constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

}
