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

#include "graphics_internal.hpp"

#include "../chrome_palette.hpp"
#include "../tags.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

void mark_viewport_dirty(DisplayState* display, Machine& m, u32 vp) {
    if (display == nullptr || display->front_screen == 0 || vp == 0) {
        return;
    }
    if (native::guest_address(m, vp) ==
        native::guest_address(m, display->front_screen + ndk::sc_ViewPort)) {
        display->palette_dirty = true;
    }
}

void mark_colormap_dirty(DisplayState* display, Machine& m, u32 map) {
    if (display == nullptr || display->front_screen == 0 || map == 0) {
        return;
    }
    Bus fb(m);
    const u32 front_map = fb.r32(display->front_screen + ndk::sc_ViewPort + ndk::vp_ColorMap);
    if (fb.ok() && front_map != 0 &&
        native::guest_address(m, map) == native::guest_address(m, front_map)) {
        display->palette_dirty = true;
    }
}

// The high and the low halves of a colour's components, as a ColorMap's two
// tables and COLOR00's two writes have them.
u32 high_halves(u32 r, u32 g, u32 b) {
    return (r >> 28) << 8 | (g >> 28) << 4 | b >> 28;
}

u32 low_halves(u32 r, u32 g, u32 b) {
    return ((r >> 24) & 0xF) << 8 | ((g >> 24) & 0xF) << 4 | ((b >> 24) & 0xF);
}

bool write_rgb32_entry(Bus& b, const ColorMapTables& t, u32 index, u32 r, u32 g, u32 bl) {
    if (!t.ok || index >= t.limit) {
        return false;
    }
    b.w16(t.table + index * 2, high_halves(r, g, bl));
    if (t.low_table != 0) {
        b.w16(t.low_table + index * 2, low_halves(r, g, bl));
    }
    return b.ok();
}

constexpr FunctionDef kSetRgb4{graphics_lvo::SetRGB4, "SetRGB4", GraphicsNatives::set_rgb4, 5,
                               {Reg::A0, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0, true};
constexpr FunctionDef kLoadRgb32{graphics_lvo::LoadRGB32, "LoadRGB32",
                                 GraphicsNatives::load_rgb32, 2, {Reg::A0, Reg::A1}, false, 0,
                                 true};

}

void GraphicsNatives::load_rgb4(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 vp = m.cpu.a[0];
    const u32 colors = m.cpu.a[1];
    const u32 count = m.cpu.d[0];
    if (vp == 0 || colors == 0) {
        return;
    }
    const ColorMapTables t = colormap_tables(b, b.r32(vp + ndk::vp_ColorMap));
    const u32 shown = std::min(count, t.ok ? t.limit : Graphics::kPens);
    for (u32 i = 0; i < shown; ++i) {
        const u32 rgb4 = b.r16(colors + i * 2);
        g.set_view_colour(b, vp, i, rgb4, rgb4);
    }
    if (!t.ok) {
        return;
    }
    const u32 n = count < t.limit ? count : t.limit;
    for (u32 i = 0; i < n; ++i) {
        const u32 rgb4 = b.r16(colors + i * 2);
        b.w16(t.table + i * 2, rgb4);
        if (t.low_table != 0) {
            b.w16(t.low_table + i * 2, rgb4 & 0x0FFF);
        }
    }
    if (n != 0 && b.ok()) {
        g.palettes_changed();
        mark_viewport_dirty(g.display_, m, vp);
    }
}

// SetRGB4(vp A0, n D0, r D1, g D2, b D3)
void GraphicsNatives::set_rgb4(void* ctx, Machine& m) {
    of(ctx).set_rgb4_body(m.cpu.a[0], m.cpu.d[0], m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]);
}

void Graphics::set_rgb4(u32 vp, u32 index, u32 red, u32 green, u32 blue) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetRGB4)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetRgb4, base_, args_of<kSetRgb4>(vp, index, red, green, blue))
                .state != CallState::Refused) {
        return;
    }
    set_rgb4_body(vp, index, red, green, blue);
}

// body of: SetRGB4 set_rgb4
void Graphics::set_rgb4_body(u32 vp, u32 index, u32 red, u32 green, u32 blue) {
    if (vp == 0 || machine_ == nullptr) {
        return;
    }
    Machine& m = *machine_;
    Bus b(m);
    const ColorMapTables t = colormap_tables(b, b.r32(vp + ndk::vp_ColorMap));
    const u32 value = ((red & 15) << 8) | ((green & 15) << 4) | (blue & 15);
    set_view_colour(b, vp, index, value, value);
    if (!t.ok || index >= t.limit) {
        return;
    }
    b.w16(t.table + index * 2, value);
    if (t.low_table != 0) {
        b.w16(t.low_table + index * 2, value);
    }
    if (b.ok()) {
        palettes_changed();
        mark_viewport_dirty(display_, m, vp);
    }
}

// GetColorMap(entries D0): a ColorMap of entries colours with the two
// tables and the type of a screen's, in chip memory.
void GraphicsNatives::get_color_map(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 entries = m.cpu.d[0];
    if (entries == 0 || entries > 0xFFFF || g.exec_ == nullptr) {
        native::set_result(m, 0);
        return;
    }
    const u32 color_bytes = entries * 2;
    constexpr u32 kType = ndk::MEMF_CHIP | ndk::MEMF_CLEAR;
    const u32 map = g.exec_->alloc_mem(ndk::ColorMap_SIZEOF, kType);
    const u32 colors = g.exec_->alloc_mem(color_bytes, kType);
    const u32 low = g.exec_->alloc_mem(color_bytes, kType);
    u32 result = 0;
    if (map != 0 && colors != 0 && low != 0) {
        Bus b(m);
        b.w16(map + ndk::cm_Count, entries);
        b.w32(map + ndk::cm_ColorTable, colors);
        b.w32(map + ndk::cm_LowColorBits, low);
        b.w8(map + ndk::cm_Type, ndk::COLORMAP_TYPE_V39);
        b.w16(map + ndk::cm_Bp_1_base, 8);
        b.w16(map + ndk::cm_SpriteBase_Even, 16);
        b.w16(map + ndk::cm_SpriteBase_Odd, 16);
        result = b.ok() ? map : 0;
    }
    if (result == 0) {
        g.exec_->free_mem(colors, color_bytes);
        g.exec_->free_mem(low, color_bytes);
        g.exec_->free_mem(map, ndk::ColorMap_SIZEOF);
    }
    native::set_result(m, result);
}

// FreeColorMap(colormap A0): the map GetColorMap made and its tables;
// 0 for a caller that has none.
void GraphicsNatives::free_color_map(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 map = m.cpu.a[0];
    if (map == 0 || g.exec_ == nullptr) {
        return;
    }
    Bus b(m);
    const u32 entries = b.r16(map + ndk::cm_Count);
    const u32 colors = b.r32(map + ndk::cm_ColorTable);
    const u32 low = b.r32(map + ndk::cm_LowColorBits);
    if (!b.ok()) {
        return;
    }
    g.exec_->free_mem(colors, entries * 2);
    g.exec_->free_mem(low, entries * 2);
    g.exec_->free_mem(map, ndk::ColorMap_SIZEOF);
}

void GraphicsNatives::get_rgb4(void*, Machine& m) {
    Bus b(m);
    const u32 map = m.cpu.a[0];
    const u32 entry = m.cpu.d[0];
    u32 result = 0xFFFFFFFF;
    if (map != 0) {
        const u32 limit = b.r16(map + ndk::cm_Count);
        const u32 table = b.r32(map + ndk::cm_ColorTable);
        if (table != 0 && entry < limit) {
            result = b.r16(table + entry * 2);
        }
    }
    if (b.ok()) {
        native::set_result(m, result);
    }
}

void GraphicsNatives::set_rgb32(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 vp = m.cpu.a[0];
    if (vp == 0) {
        return;
    }
    g.set_view_colour(b, vp, m.cpu.d[0], high_halves(m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]),
                      low_halves(m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]));
    const ColorMapTables t = colormap_tables(b, b.r32(vp + ndk::vp_ColorMap));
    if (write_rgb32_entry(b, t, m.cpu.d[0], m.cpu.d[1], m.cpu.d[2], m.cpu.d[3])) {
        g.palettes_changed();
        mark_viewport_dirty(g.display_, m, vp);
    }
}

// LoadRGB32(vp A0, table A1)
void GraphicsNatives::load_rgb32(void* ctx, Machine& m) {
    of(ctx).load_rgb32_body(m.cpu.a[0], m.cpu.a[1]);
}

void Graphics::load_rgb32(u32 vp, u32 table) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::LoadRGB32)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kLoadRgb32, base_, args_of<kLoadRgb32>(vp, table)).state !=
            CallState::Refused) {
        return;
    }
    load_rgb32_body(vp, table);
}

// body of: LoadRGB32 load_rgb32
void Graphics::load_rgb32_body(u32 vp, u32 table) {
    if (vp == 0 || table == 0 || machine_ == nullptr) {
        return;
    }
    Machine& m = *machine_;
    Bus b(m);
    u32 p = table;
    const ColorMapTables t = colormap_tables(b, b.r32(vp + ndk::vp_ColorMap));
    if (!t.ok) {
        return;
    }
    bool changed = false;
    // Guest addresses wrap, so a table without its terminator would never
    // fault: the records and the entries read from each are both capped.
    constexpr u32 kMaxLoadRecords = 256;
    for (u32 rec = 0; rec < kMaxLoadRecords; ++rec) {
        const u32 header = b.r32(p);
        p += 4;
        if (!b.ok()) {
            return;
        }
        const u32 count = header >> 16;
        if (count == 0) {
            break;
        }
        const u32 first = header & 0xFFFF;
        const u32 room = first < t.limit ? t.limit - first : 0;
        const u32 used = count < room ? count : room;
        const u32 next = p + count * 12;
        for (u32 i = 0; i < used; ++i) {
            const u32 r = b.r32(p);
            const u32 gr = b.r32(p + 4);
            const u32 bl = b.r32(p + 8);
            p += 12;
            if (!b.ok()) {
                return;
            }
            set_view_colour(b, vp, first + i, high_halves(r, gr, bl), low_halves(r, gr, bl));
            if (write_rgb32_entry(b, t, first + i, r, gr, bl)) {
                changed = true;
            }
        }
        p = next;
    }
    if (changed && b.ok()) {
        palettes_changed();
        mark_viewport_dirty(display_, m, vp);
    }
}

void GraphicsNatives::get_rgb32(void*, Machine& m) {
    Bus b(m);
    const u32 map = m.cpu.a[0];
    const u32 first = m.cpu.d[0];
    const u32 ncolors = m.cpu.d[1];
    const u32 out = m.cpu.a[1];
    if (map == 0 || out == 0 || ncolors == 0) {
        return;
    }
    const ColorMapTables t = colormap_tables(b, map);
    if (!t.ok || first >= t.limit) {
        return;
    }
    const u32 avail = t.limit - first;
    const u32 count = ncolors < avail ? ncolors : avail;
    for (u32 i = 0; i < count; ++i) {
        const u32 idx = first + i;
        const u32 hi = b.r16(t.table + idx * 2);
        const u32 lo = t.low_table != 0 ? b.r16(t.low_table + idx * 2) : hi;
        const u32 r8 = (((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF);
        const u32 g8 = (((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF);
        const u32 b8 = ((hi & 0xF) << 4) | (lo & 0xF);
        b.w32(out + i * 12, r8 * 0x01010101u);
        b.w32(out + i * 12 + 4, g8 * 0x01010101u);
        b.w32(out + i * 12 + 8, b8 * 0x01010101u);
    }
}

// The planes of a screen whose colour map has this many colours, 0 when
// the count is not a power of two.
u32 GraphicsNatives::planes_of(u32 colors) {
    u32 planes = 0;
    while ((1u << planes) < colors) {
        ++planes;
    }
    return (1u << planes) == colors ? planes : 0;
}

// How many hold pen of a colour map of this many colours: the programs
// that obtained it, and the system, which keeps the first kSystemPens
// and the chrome's pens of a screen of that many planes. Programs may
// share those but never hold one alone.
u32 GraphicsNatives::pen_holders(const Graphics& g, u32 pen, u32 colors) {
    const bool system = pen < Graphics::kSystemPens ||
                        chrome::logical_pen(pen, planes_of(colors)) != 0;
    return g.pen_users_[pen] + (system ? 1u : 0u);
}

// The highest pen of a colour map of this many colours that nobody holds
// and no program has had, -1 when there is none.
i32 GraphicsNatives::untouched_pen(const Graphics& g, u32 colors) {
    for (u32 pen = colors < Graphics::kPens ? colors : Graphics::kPens;
         pen-- > Graphics::kSystemPens;) {
        if (!g.pen_had_[pen] && pen_holders(g, pen, colors) == 0) {
            return static_cast<i32>(pen);
        }
    }
    return -1;
}

// The pen nobody holds to set to r, g, b, -1 when there is none: one no
// program has had, or the released one whose colour that changes least, as
// what was drawn with it may still be shown.
i32 GraphicsNatives::free_pen(Graphics& g, u32 map, u32 colors, u32 r, u32 gr, u32 bl) {
    const i32 pen = untouched_pen(g, colors);
    return pen >= 0 ? pen : nearest_pen(g, map, colors, colors, r, gr, bl, PenSet::Released);
}

// How far the pen's colour is from r, g, b (32-bit components): the sum of
// the squares of the differences in eight bits, 0xFFFFFFFF for no pen.
u32 GraphicsNatives::pen_distance(Graphics& g, u32 map, u32 pen, u32 r, u32 gr, u32 bl) {
    u8 pr = 0;
    u8 pg = 0;
    u8 pb = 0;
    if (!g.color_of(map, pen, pr, pg, pb)) {
        return 0xFFFFFFFF;
    }
    const i32 dr = static_cast<i32>(pr) - static_cast<i32>(r >> 24);
    const i32 dg = static_cast<i32>(pg) - static_cast<i32>(gr >> 24);
    const i32 db = static_cast<i32>(pb) - static_cast<i32>(bl >> 24);
    return static_cast<u32>(dr * dr + dg * dg + db * db);
}

// The pen of the colour map closest to r, g, b (32-bit components),
// among those of the first limit pens of its colors that are in set.
i32 GraphicsNatives::nearest_pen(Graphics& g, u32 map, u32 colors, u32 limit, u32 r, u32 gr, u32 bl,
                                 PenSet set) {
    i32 best = -1;
    u32 best_distance = 0xFFFFFFFF;
    for (u32 pen = 0; pen < limit && pen < Graphics::kPens; ++pen) {
        const bool held = set != PenSet::All && pen_holders(g, pen, colors) != 0;
        if ((set == PenSet::Shared && (!held || g.pen_exclusive_[pen])) ||
            (set == PenSet::Released && (held || !g.pen_had_[pen]))) {
            continue;
        }
        const u32 distance = pen_distance(g, map, pen, r, gr, bl);
        if (distance < best_distance) {
            best_distance = distance;
            best = static_cast<i32>(pen);
        }
    }
    return best;
}

// Gives a pen of the map its colour, on the display too. False when the map
// has no such pen.
bool GraphicsNatives::set_pen_colour(Graphics& g, Machine& m, u32 map, u32 pen, u32 r, u32 gr,
                                     u32 bl) {
    Bus b(m);
    if (!write_rgb32_entry(b, colormap_tables(b, map), pen, r, gr, bl)) {
        return false;
    }
    if (const u32 vp = attached_viewport(m, map); vp != 0) {
        g.set_view_colour(b, vp, pen, high_halves(r, gr, bl), low_halves(r, gr, bl));
    }
    g.palettes_changed();
    mark_colormap_dirty(g.display_, m, map);
    return true;
}

// ObtainPen(cm A0, n D0, r D1, g D2, b D3, flags D4): pen n, or any free
// one when n is -1, for the caller; PENF_EXCLUSIVE keeps it from being
// shared, and its colour is set unless PENF_NO_SETCOLOR. -1 when none.
void GraphicsNatives::obtain_pen(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    constexpr u32 kExclusive = 1;
    constexpr u32 kNoSetColor = 2;
    const u32 map = m.cpu.a[0];
    const ColorMapTables t = colormap_tables(b, map);
    const u32 count = std::min(drawn_colours(m, map, t), Graphics::kPens);
    const u32 flags = m.cpu.d[4];
    const bool exclusive = (flags & kExclusive) != 0;
    i32 pen = -1;
    const u32 wanted = m.cpu.d[0];
    if (wanted == 0xFFFFFFFF) {
        pen = free_pen(g, map, count, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]);
    } else if (wanted < count && !g.pen_exclusive_[wanted] &&
               (pen_holders(g, wanted, count) == 0 || !exclusive)) {
        pen = static_cast<i32>(wanted);
    }
    if (pen < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    const bool fresh = pen_holders(g, static_cast<u32>(pen), count) == 0;
    ++g.pen_users_[pen];
    g.pen_exclusive_[pen] = exclusive;
    g.pen_had_[pen] = true;
    if (fresh && (flags & kNoSetColor) == 0) {
        set_pen_colour(g, m, map, static_cast<u32>(pen), m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]);
    }
    native::set_result(m, static_cast<u32>(pen));
}

// ReleasePen(cm A0, n D0): one user fewer of pen n.
void GraphicsNatives::release_pen(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 pen = m.cpu.d[0];
    if (pen < Graphics::kPens && g.pen_users_[pen] > 0) {
        if (--g.pen_users_[pen] == 0) {
            g.pen_exclusive_[pen] = false;
        }
    }
}

// ObtainBestPenA(cm A0, r D1, g D2, b D3, tags A1): a pen with the colour,
// shared or released, or a free one set to it. Once every free pen has been
// a program's, one near enough for OBP_Precision will do as it is, so that
// what other pens were used for keeps its colours. With no pen free it is
// the shared one closest to the colour.
void GraphicsNatives::obtain_best_pen(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    constexpr u32 kObpPrecision = 0x84000000;
    constexpr u32 kPrecisionExact = 0xFFFFFFFF;
    constexpr u32 kPrecisionImage = 0;
    // The least difference a component may have, and the most: a precision is
    // about the difference it stands for.
    constexpr u32 kLeastNear = 16;
    constexpr u32 kMostNear = 255;
    const u32 map = m.cpu.a[0];
    const ColorMapTables t = colormap_tables(b, map);
    const u32 count = std::min(drawn_colours(m, map, t), Graphics::kPens);
    const u32 r = m.cpu.d[1];
    const u32 gr = m.cpu.d[2];
    const u32 bl = m.cpu.d[3];
    const u32 precision = tags::data(b, kObpPrecision, m.cpu.a[1], kPrecisionImage);
    u32 near = 0;
    if (precision != kPrecisionExact && untouched_pen(g, count) < 0) {
        const u32 component = std::clamp(precision, kLeastNear, kMostNear);
        near = 3 * component * component;
    }
    i32 pen = nearest_pen(g, map, count, count, r, gr, bl, PenSet::Shared);
    u32 distance =
        pen >= 0 ? pen_distance(g, map, static_cast<u32>(pen), r, gr, bl) : 0xFFFFFFFF;
    const i32 released = nearest_pen(g, map, count, count, r, gr, bl, PenSet::Released);
    if (released >= 0) {
        const u32 other = pen_distance(g, map, static_cast<u32>(released), r, gr, bl);
        if (other < distance && other <= near) {
            pen = released;
            distance = other;
        }
    }
    if (distance > near) {
        const i32 spare = free_pen(g, map, count, r, gr, bl);
        if (spare >= 0 && set_pen_colour(g, m, map, static_cast<u32>(spare), r, gr, bl)) {
            pen = spare;
        }
    }
    if (pen < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    ++g.pen_users_[pen];
    g.pen_had_[pen] = true;
    native::set_result(m, static_cast<u32>(pen));
}

// FindColor(cm A3, r D1, g D2, b D3, maxpen D4): the closest pen up to
// maxpen, or of those that can be drawn with when maxpen is -1. Nothing is
// obtained.
void GraphicsNatives::find_color(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 map = m.cpu.a[3];
    const ColorMapTables t = colormap_tables(b, map);
    const u32 max_pen = m.cpu.d[4];
    const u32 count = max_pen == 0xFFFFFFFF ? drawn_colours(m, map, t)
                      : max_pen < t.limit   ? max_pen + 1
                                            : t.limit;
    const i32 pen =
        nearest_pen(g, map, t.limit, count, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], PenSet::All);
    native::set_result(m, pen < 0 ? 0 : static_cast<u32>(pen));
}

void GraphicsNatives::set_rgb32_cm(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const ColorMapTables t = colormap_tables(b, m.cpu.a[0]);
    if (write_rgb32_entry(b, t, m.cpu.d[0], m.cpu.d[1], m.cpu.d[2], m.cpu.d[3])) {
        g.palettes_changed();
        mark_colormap_dirty(g.display_, m, m.cpu.a[0]);
    }
}

// SetRGB4CM(cm A0, n D0, r D1, g D2, b D3): colour n of the ColorMap, four
// bits a gun, whether or not a ViewPort shows the map. n is a WORD, so
// only the low half of D0 counts; a colour past the map's count is left
// alone.
void GraphicsNatives::set_rgb4_cm(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 map = m.cpu.a[0];
    const u32 index = m.cpu.d[0] & 0xFFFF;
    const ColorMapTables t = colormap_tables(b, map);
    if (!t.ok || index >= t.limit) {
        return;
    }
    const u32 value =
        ((m.cpu.d[1] & 15) << 8) | ((m.cpu.d[2] & 15) << 4) | (m.cpu.d[3] & 15);
    b.w16(t.table + index * 2, value);
    if (t.low_table != 0) {
        b.w16(t.low_table + index * 2, value);
    }
    if (b.ok()) {
        g.palettes_changed();
        mark_colormap_dirty(g.display_, m, map);
    }
}

bool Graphics::color_of(u32 colormap, u32 index, u8& red, u8& green, u8& blue) {
    if (machine_ == nullptr || colormap == 0) {
        return false;
    }
    Bus b(*machine_);
    const ColorMapTables t = colormap_tables(b, colormap);
    if (!t.ok || index >= t.limit) {
        return false;
    }
    const u32 hi = b.r16(t.table + index * 2);
    const u32 lo = t.low_table != 0 ? b.r16(t.low_table + index * 2) : hi;
    red = static_cast<u8>((((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF));
    green = static_cast<u8>((((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF));
    blue = static_cast<u8>(((hi & 0xF) << 4) | (lo & 0xF));
    return b.ok();
}

}
