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

#include "../rom_fonts.hpp"
#include "../tags.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// What GfxBase says of the video standard: its DisplayFlags, the size of a
// normal display in lines and hires pixels, and a line's length in
// microseconds times 256.
constexpr u32 kMaxFonts = 1024;
constexpr i32 kExactFontMatch = 32767;  // MAXFONTMATCHWEIGHT
constexpr u32 kMaxTextChars = 65536;

// graphics' gated functions.
constexpr FunctionDef kOpenFont{graphics_lvo::OpenFont, "OpenFont", GraphicsNatives::open_font, 1,
                                {Reg::A0}, false, 0, true};
constexpr FunctionDef kCloseFont{graphics_lvo::CloseFont, "CloseFont",
                                 GraphicsNatives::close_font, 1, {Reg::A1}, false, 0, true};
constexpr FunctionDef kSetFont{graphics_lvo::SetFont, "SetFont", GraphicsNatives::set_font, 2,
                               {Reg::A1, Reg::A0}, false, 0, true};
constexpr FunctionDef kText{graphics_lvo::Text, "Text", GraphicsNatives::text, 3,
                            {Reg::A1, Reg::A0, Reg::D0}, false, 0, true};

// struct TextFontExtension (graphics/text.h), which ExtendFont hangs on a
// font's tf_Extension.
constexpr u32 kTfeMatchWord = 0;
constexpr u32 kTfeBackPtr = 4;
constexpr u32 kTfeOrigReplyPort = 8;
constexpr u32 kTfeTags = 12;
constexpr u32 kTfeSize = 24;
constexpr u32 kTeMatchWord = 0xF100;
constexpr u32 kMaxFontTags = 64;
constexpr u32 kMaxFontTagSteps = 4 * kMaxFontTags;  // items a walk visits at most
constexpr u32 kSoftStyles = 0x07;  // FSF_UNDERLINED, FSF_BOLD and FSF_ITALIC

// The font's extension, 0 when it has none: FSF_TAGGED set and an
// extension that points back at the font.
u32 font_extension(Bus& b, u32 font) {
    if ((b.r8(font + ndk::tf_Style) & ndk::FSF_TAGGED) == 0) {
        return 0;
    }
    const u32 tfe = b.r32(font + ndk::mn_ReplyPort);
    if (tfe == 0 || (tfe & 1) != 0 || b.r16(tfe + kTfeMatchWord) != kTeMatchWord ||
        b.r32(tfe + kTfeBackPtr) != font || !b.ok()) {
        return 0;
    }
    return tfe;
}

// The data of tag in the font's extension, 0 when the font has no
// extension or no such tag. The tag list is walked the way ExtendFont
// copies it, TAG_MORE and TAG_SKIP included.
u32 extension_tag(Bus& b, u32 font, u32 wanted) {
    const u32 tfe = font_extension(b, font);
    u32 tags = tfe != 0 ? b.r32(tfe + kTfeTags) : 0;
    u32 budget = kMaxFontTagSteps;
    while (const u32 item = tags::next(b, tags, budget)) {
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        if (tag == wanted) {
            return data;
        }
    }
    return 0;
}

// Two names of the guest's alike, letter case aside.
bool names_equal_ci(Bus& b, u32 one, u32 other) {
    if (one == 0 || other == 0) {
        return false;
    }
    for (u32 i = 0; i < 256; ++i) {
        u32 c = b.r8(one + i);
        u32 d = b.r8(other + i);
        if (!b.ok()) {
            return false;
        }
        c = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
        d = d >= 'A' && d <= 'Z' ? d + ('a' - 'A') : d;
        if (c != d) {
            return false;
        }
        if (c == 0) {
            return true;
        }
    }
    return false;
}

// How well a font answers a request: dy is how far their heights are
// apart, style and flags the bits their styles and flags differ in.
// kExactFontMatch when they are the same, less for each way they differ,
// the height most. Only the styles a font is drawn in and the flags that
// tell its shape count: where a font came from, and whether it carries an
// extension, makes it no worse a match.
i32 font_match_weight(i32 dy, u32 style, u32 flags) {
    constexpr u32 kDrawnStyles = 0x0F;  // underlined, bold, italic, extended
    constexpr u32 kShapeFlags = 0x3C;   // REVPATH, TALLDOT, WIDEDOT, PROPORTIONAL
    style &= kDrawnStyles;
    flags &= kShapeFlags;
    i32 weight = kExactFontMatch;
    if (dy != 0) {
        weight -= 1024 + (dy < 0 ? -dy : dy) * 512;
    }
    for (u32 bit = 0; bit < 8; ++bit) {
        weight -= (style >> bit) & 1 ? 256 : 0;
        weight -= (flags >> bit) & 1 ? 64 : 0;
    }
    return weight < 1 ? 1 : weight;
}

}

// TextLength(rp A1, string A0, count D0): how far Text would move the
// pen for the characters.
void GraphicsNatives::text_length(void* ctx, Machine& m) {
    Bus b(m);
    const u32 count = m.cpu.d[0] & 0xFFFF;
    const u8* chars = b.bytes_at(m.cpu.a[0], count);
    raster::Font font;
    raster::TextStyle style;
    if (chars == nullptr || !of(ctx).text_font(b, m.cpu.a[1], font, style)) {
        return;
    }
    native::set_result(
        m, static_cast<u32>(raster::measure_text(font, style, chars, count).advance));
}

// struct TextExtent for a span of text in the font: te_Width, the pen's
// advance, te_Height, then te_Extent, the rectangle of its pixels
// relative to the pen position.
void GraphicsNatives::write_extent(Bus& b, u32 extent, const raster::Font& font,
                                   const raster::TextSpan& span) {
    b.w16(extent + 0, static_cast<u32>(span.advance));
    b.w16(extent + 2, static_cast<u32>(font.y_size));
    b.w16(extent + 4, static_cast<u32>(span.min_x));
    b.w16(extent + 6, static_cast<u32>(-font.baseline));
    b.w16(extent + 8, static_cast<u32>(span.max_x < span.min_x ? span.min_x : span.max_x));
    b.w16(extent + 10, static_cast<u32>(font.y_size - font.baseline - 1));
}

// TextExtent(rp A1, string A0, count D0, textExtent A2).
void GraphicsNatives::text_extent(void* ctx, Machine& m) {
    Bus b(m);
    const u32 extent = m.cpu.a[2];
    const u32 count = m.cpu.d[0] & 0xFFFF;
    if (extent == 0) {
        return;
    }
    const u8* chars = b.bytes_at(m.cpu.a[0], count);
    raster::Font font;
    raster::TextStyle style;
    if (chars == nullptr || !of(ctx).text_font(b, m.cpu.a[1], font, style)) {
        return;
    }
    write_extent(b, extent, font, raster::measure_text(font, style, chars, count));
}

// FontExtent(font A0, fontExtent A1): what the characters of the font span
// at most, drawn one at a time and in no style.
void GraphicsNatives::font_extent(void*, Machine& m) {
    const u32 font = m.cpu.a[0];
    const u32 extent = m.cpu.a[1];
    if (font == 0 || extent == 0) {
        return;
    }
    constexpr u32 kRevPath = 0x04;  // FPF_REVPATH
    Bus b(m);
    const i32 y_size = static_cast<i16>(b.r16(font + ndk::tf_YSize));
    const i32 x_size = static_cast<i16>(b.r16(font + ndk::tf_XSize));
    const i32 baseline = static_cast<i16>(b.r16(font + ndk::tf_Baseline));
    const bool reversed = (b.r8(font + ndk::tf_Flags) & kRevPath) != 0;
    const u32 lo = b.r8(font + ndk::tf_LoChar);
    const u32 hi = b.r8(font + ndk::tf_HiChar);
    const u32 loc = b.r32(font + ndk::tf_CharLoc);
    const u32 space = b.r32(font + ndk::tf_CharSpace);
    const u32 kern = b.r32(font + ndk::tf_CharKern);
    i32 width = 0;
    i32 min_x = 0;
    i32 max_x = 0;
    for (u32 i = 0; lo + i <= hi && b.ok(); ++i) {
        const i32 left = kern != 0 ? static_cast<i16>(b.r16(kern + i * 2)) : 0;
        const i32 step = left + (space != 0 ? static_cast<i16>(b.r16(space + i * 2)) : x_size);
        const i32 glyph = loc != 0 ? static_cast<i32>(b.r32(loc + i * 4) & 0xFFFF) : x_size;
        const i32 right = left + glyph - 1;
        width = std::max(width, reversed ? -step : step);
        min_x = i == 0 ? left : std::min(min_x, left);
        max_x = i == 0 ? right : std::max(max_x, right);
    }
    if (!b.ok()) {
        return;
    }
    b.w16(extent + 0, static_cast<u32>(width));
    b.w16(extent + 2, static_cast<u32>(y_size));
    b.w16(extent + 4, static_cast<u32>(min_x));
    b.w16(extent + 6, static_cast<u32>(-baseline));
    b.w16(extent + 8, static_cast<u32>(max_x));
    b.w16(extent + 10, static_cast<u32>(y_size - 1 - baseline));
}

// TextFit(rp A1, string A0, length D0, extent A2, limit A3, direction
// D1, width D2, height D3): how many characters, from the start of the
// string or with a negative direction from its end, fit in width by
// height pixels, with their TextExtent at A2.
void GraphicsNatives::text_fit(void* ctx, Machine& m) {
    Bus b(m);
    const u32 length = m.cpu.d[0] & 0xFFFF;
    u32 width = m.cpu.d[2] & 0xFFFF;
    u32 height = m.cpu.d[3] & 0xFFFF;
    // A constraining TextExtent limits the text to its box as well.
    const u32 limit = m.cpu.a[3];
    if (limit != 0) {
        const i32 box_w = static_cast<i16>(b.r16(limit + 8)) -
                          static_cast<i16>(b.r16(limit + 4)) + 1;
        const i32 box_h = static_cast<i16>(b.r16(limit + 10)) -
                          static_cast<i16>(b.r16(limit + 6)) + 1;
        const u32 w = box_w > 0 ? static_cast<u32>(box_w) : 0;
        const u32 h = box_h > 0 ? static_cast<u32>(box_h) : 0;
        width = width == 0 || w < width ? w : width;
        height = height == 0 || h < height ? h : height;
    }
    const u8* chars = b.bytes_at(m.cpu.a[0], length);
    raster::Font font;
    raster::TextStyle style;
    if (chars == nullptr || !of(ctx).text_font(b, m.cpu.a[1], font, style)) {
        return;
    }
    const bool from_end = static_cast<i16>(m.cpu.d[1]) < 0;
    raster::TextSpan fitted{};
    u32 fit = 0;
    for (; fit < length && height >= static_cast<u32>(font.y_size); ++fit) {
        raster::TextSpan longer = fitted;
        raster::extend_span(longer, font, style, chars[from_end ? length - 1 - fit : fit]);
        const raster::TextSpan drawn = raster::styled_span(longer, font, style);
        if (drawn.max_x - drawn.min_x + 1 > static_cast<i64>(width)) {
            break;
        }
        fitted = longer;
    }
    const u32 extent = m.cpu.a[2];
    if (extent != 0) {
        write_extent(b, extent, font, raster::styled_span(fitted, font, style));
    }
    if (b.ok()) {
        native::set_result(m, fit);
    }
}

// Text(rp A1, string A0, count D0).
void GraphicsNatives::text(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const u32 addr = m.cpu.a[0];
    const u32 count = m.cpu.d[0] < kMaxTextChars ? m.cpu.d[0] : kMaxTextChars;
    if (rp == 0 || addr == 0 || count == 0) {
        return;
    }
    const u8* chars = b.bytes_at(addr, count);
    if (chars != nullptr) {
        of(ctx).text_body(rp, chars, count);
    }
}

void GraphicsNatives::set_font(void* ctx, Machine& m) {
    of(ctx).set_font_body(m.cpu.a[1], m.cpu.a[0]);
}

// OpenFont(textAttr A0): the font in memory of the name asked for
// that comes nearest the height, style and flags asked for, with one
// more accessor; 0 when no font in memory has the name.
void GraphicsNatives::open_font(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).open_font_body(m.cpu.a[0]));
}

// AddFont(textFont A1): the font, which its program loaded and keeps
// in memory, joins the fonts OpenFont finds, extended as ExtendFont
// extends one.
void GraphicsNatives::add_font(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 font = m.cpu.a[1];
    if (font == 0) {
        return;
    }
    const u32 fonts = g.base_ + gb_TextFonts;
    const u32 head = b.r32(fonts + ndk::LH_HEAD);
    b.w8(font + ndk::LN_TYPE, kNtFont);
    b.w8(font + ndk::tf_Flags, b.r8(font + ndk::tf_Flags) & ~ndk::FPF_REMOVED & 0xFF);
    b.w16(font + ndk::tf_Accessors, 0);
    b.w32(font + ndk::LN_SUCC, head);
    b.w32(font + ndk::LN_PRED, fonts + ndk::LH_HEAD);
    b.w32(head + ndk::LN_PRED, font);
    b.w32(fonts + ndk::LH_HEAD, font);
    if (b.ok()) {
        extend(g, b, font, 0);
    }
}

// RemFont(textFont A1): the font leaves the fonts OpenFont finds and
// is marked FPF_REMOVED; those that have it open keep using it.
void GraphicsNatives::rem_font(void*, Machine& m) {
    Bus b(m);
    const u32 font = m.cpu.a[1];
    if (font == 0 || (b.r8(font + ndk::tf_Flags) & ndk::FPF_REMOVED) != 0) {
        return;
    }
    const u32 next = b.r32(font + ndk::LN_SUCC);
    const u32 previous = b.r32(font + ndk::LN_PRED);
    if (next == 0 || previous == 0 || !b.ok()) {
        return;
    }
    b.w32(previous + ndk::LN_SUCC, next);
    b.w32(next + ndk::LN_PRED, previous);
    b.w8(font + ndk::tf_Flags, b.r8(font + ndk::tf_Flags) | ndk::FPF_REMOVED);
}

void GraphicsNatives::ask_font(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    const u32 attr = m.cpu.a[0];
    if (rp == 0 || attr == 0) {
        return;
    }
    Bus b(m);
    const u32 font = b.r32(rp + ndk::rp_Font);
    if (font == 0) {
        b.w32(attr + ndk::ta_Name, g.topaz_name_);
        b.w16(attr + ndk::ta_YSize, raster::kBuiltinSize);
        b.w8(attr + ndk::ta_Style, 0);
        b.w8(attr + ndk::ta_Flags, 0);
        return;
    }
    b.w32(attr + ndk::ta_Name, b.r32(font + ndk::LN_NAME));
    b.w16(attr + ndk::ta_YSize, b.r16(font + ndk::tf_YSize));
    // Without FSF_TAGGED: a struct TextAttr ends where the tags would be named.
    b.w8(attr + ndk::ta_Style, b.r8(font + ndk::tf_Style) & ~ndk::FSF_TAGGED & 0xFF);
    b.w8(attr + ndk::ta_Flags, b.r8(font + ndk::tf_Flags));
}

// A copy of a tag list as one block, TAG_MORE followed and TAG_IGNORE
// and TAG_SKIP left out, at most kMaxFontTags items; the block's size
// sits in the long before the list. 0 for no tags.
u32 GraphicsNatives::copy_tags(Graphics& g, Bus& b, u32 tags) {
    if (tags == 0) {
        return 0;
    }
    u32 items[kMaxFontTags][2];
    u32 count = 0;
    u32 budget = kMaxFontTagSteps;
    while (count < kMaxFontTags) {
        const u32 item = tags::next(b, tags, budget);
        if (item == 0) {
            break;
        }
        items[count][0] = b.r32(item);
        items[count][1] = b.r32(item + 4);
        if (!b.ok()) {
            break;
        }
        ++count;
    }
    const u32 bytes = 4 + (count + 1) * 8;
    const u32 block = g.exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    b.w32(block, bytes);
    for (u32 i = 0; i < count; ++i) {
        b.w32(block + 4 + i * 8, items[i][0]);
        b.w32(block + 8 + i * 8, items[i][1]);
    }
    return block + 4;
}

void GraphicsNatives::free_tags(Graphics& g, Bus& b, u32 list) {
    if (list != 0) {
        g.exec_->free_mem(list - 4, b.r32(list - 4));
    }
}

// ExtendFont(font A0, fontTags A1): gives the font a TextFontExtension
// in tf_Extension, the field that otherwise holds its message's reply
// port, keeping the port in the extension, and marks the font
// FSF_TAGGED. The extension holds a copy of the tags. A font extended
// already stays as it is. TRUE when the font has its extension.
void GraphicsNatives::extend_font(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    native::set_result(m, extend(g, b, m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
}

bool GraphicsNatives::extend(Graphics& g, Bus& b, u32 font, u32 tags) {
    if (font == 0) {
        return false;
    }
    if (font_extension(b, font) != 0) {
        return true;
    }
    const u32 tfe = g.exec_->alloc_mem(kTfeSize, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (tfe == 0) {
        return false;
    }
    b.w16(tfe + kTfeMatchWord, kTeMatchWord);
    b.w32(tfe + kTfeBackPtr, font);
    b.w32(tfe + kTfeOrigReplyPort, b.r32(font + ndk::mn_ReplyPort));
    b.w32(tfe + kTfeTags, copy_tags(g, b, tags));
    b.w32(font + ndk::mn_ReplyPort, tfe);
    b.w8(font + ndk::tf_Style, b.r8(font + ndk::tf_Style) | ndk::FSF_TAGGED);
    return b.ok();
}

// StripFont(font A0): takes an ExtendFont extension off again, with
// the reply port back in its place.
void GraphicsNatives::strip_font(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 font = m.cpu.a[0];
    const u32 tfe = font != 0 ? font_extension(b, font) : 0;
    if (tfe == 0) {
        return;
    }
    b.w32(font + ndk::mn_ReplyPort, b.r32(tfe + kTfeOrigReplyPort));
    b.w8(font + ndk::tf_Style, b.r8(font + ndk::tf_Style) & ~ndk::FSF_TAGGED & 0xFF);
    free_tags(g, b, b.r32(tfe + kTfeTags));
    g.exec_->free_mem(tfe, kTfeSize);
}

// AskSoftStyle(rp A1): the styles that can be made for the
// RastPort's font by drawing: bold, italic and underlined, less those
// the font has of its own.
u32 GraphicsNatives::soft_styles(Bus& b, u32 rp) {
    const u32 font = rp != 0 ? b.r32(rp + ndk::rp_Font) : 0;
    const u32 own = font != 0 ? b.r8(font + ndk::tf_Style) : 0;
    return kSoftStyles & ~own;
}

void GraphicsNatives::ask_soft_style(void*, Machine& m) {
    Bus b(m);
    native::set_result(m, soft_styles(b, m.cpu.a[1]));
}

// SetSoftStyle(rp A1, style D0, enable D1): sets the drawn styles that
// enable lets through and AskSoftStyle offers; the answer is the style
// the text now has, the font's own included. Text draws those styles
// over the font's glyphs.
void GraphicsNatives::set_soft_style(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).set_soft_style_body(m.cpu.a[1], m.cpu.d[0], m.cpu.d[1]));
}

// WeighTAMatch(reqTextAttr A0, targetTextAttr A1, targetTags A2): how
// well the target font answers the request, MAXFONTMATCHWEIGHT for one
// of the same height, style and flags, less for each way it differs,
// the height most. The names are not compared.
void GraphicsNatives::weigh_ta_match(void*, Machine& m) {
    Bus b(m);
    const u32 want = m.cpu.a[0];
    const u32 have = m.cpu.a[1];
    if (want == 0 || have == 0) {
        native::set_result(m, 0);
        return;
    }
    const i32 dy = static_cast<i32>(b.r16(want + ndk::ta_YSize)) -
                   static_cast<i32>(b.r16(have + ndk::ta_YSize));
    const u32 style = b.r8(want + ndk::ta_Style) ^ b.r8(have + ndk::ta_Style);
    const u32 flags = b.r8(want + ndk::ta_Flags) ^ b.r8(have + ndk::ta_Flags);
    if (!b.ok()) {
        native::set_result(m, 0);
        return;
    }
    native::set_result(m, static_cast<u32>(font_match_weight(dy, style, flags)));
}

u32 Graphics::add_rom_font(Bus& b, const RomFont& font, u32 name) {
    const u32 glyphs = font.hi_char - font.lo_char + 2;
    const u32 loc_bytes = glyphs * 4;
    const u32 data_bytes = font.modulo * font.y_size;
    const u32 coverage_bytes = font.coverage != nullptr ? font.coverage_modulo * font.y_size : 0;
    const u32 tf = exec_->alloc_mem(
        ndk::TextFont_SIZEOF + loc_bytes + data_bytes + coverage_bytes,
        ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (tf == 0) {
        return 0;
    }
    const u32 loc = tf + ndk::TextFont_SIZEOF;
    const u32 data = loc + loc_bytes;
    const u32 coverage = data + data_bytes;
    u8* loc_at = b.bytes_at(loc, loc_bytes);
    u8* data_at = b.bytes_at(data, data_bytes);
    u8* coverage_at = coverage_bytes != 0 ? b.bytes_at(coverage, coverage_bytes) : nullptr;
    if (loc_at == nullptr || data_at == nullptr ||
        (coverage_bytes != 0 && coverage_at == nullptr)) {
        return 0;
    }
    raster::build_cell_loc(loc_at, glyphs, font.x_size);
    for (u32 i = 0; i < data_bytes; ++i) {
        data_at[i] = font.data[i];
    }
    for (u32 i = 0; i < coverage_bytes; ++i) {
        coverage_at[i] = font.coverage[i];
    }
    b.w8(tf + ndk::LN_TYPE, kNtFont);
    b.w32(tf + ndk::LN_NAME, name);
    b.w16(tf + ndk::tf_YSize, font.y_size);
    b.w8(tf + ndk::tf_Style, font.style);
    b.w8(tf + ndk::tf_Flags, ndk::FPF_ROMFONT | ndk::FPF_DESIGNED | font.flags);
    b.w16(tf + ndk::tf_XSize, font.x_size);
    b.w16(tf + ndk::tf_Baseline, font.baseline);
    b.w16(tf + ndk::tf_BoldSmear, font.bold_smear);
    b.w8(tf + ndk::tf_LoChar, font.lo_char);
    b.w8(tf + ndk::tf_HiChar, font.hi_char);
    b.w32(tf + ndk::tf_CharData, data);
    b.w16(tf + ndk::tf_Modulo, font.modulo);
    b.w32(tf + ndk::tf_CharLoc, loc);
    if (coverage_bytes != 0) {
        // The tag list ExtendFont copies onto the font holds Hombre's two
        // coverage tags and their terminator.
        constexpr u32 kTagItems = 3;
        const u32 tags = exec_->alloc_mem(kTagItems * 8, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (tags == 0) {
            return 0;
        }
        b.w32(tags, kTagCoverage);
        b.w32(tags + 4, coverage);
        b.w32(tags + 8, kTagCoverageModulo);
        b.w32(tags + 12, font.coverage_modulo);
        const bool extended = GraphicsNatives::extend(*this, b, tf, tags);
        exec_->free_mem(tags, kTagItems * 8);
        if (!extended) {
            return 0;
        }
    }
    const u32 fonts = base_ + gb_TextFonts;
    const u32 last = b.r32(fonts + ndk::LH_TAILPRED);
    b.w32(tf + ndk::LN_SUCC, fonts + ndk::LH_TAIL);
    b.w32(tf + ndk::LN_PRED, last);
    b.w32(last + ndk::LN_SUCC, tf);
    b.w32(fonts + ndk::LH_TAILPRED, tf);
    return b.ok() ? tf : 0;
}

bool Graphics::text_font(Bus& b, u32 rp, raster::Font& font, raster::TextStyle& style) {
    return text_font(b, rp, rp != 0 ? b.r32(rp + ndk::rp_Font) : 0, font, style);
}

bool Graphics::text_font(Bus& b, u32 rp, u32 own, raster::Font& font,
                         raster::TextStyle& style) {
    if (!raster::load_font(b, own, font)) {
        font = raster::builtin_font();
    } else if (own != 0) {
        const u32 plane = extension_tag(b, own, kTagCoverage);
        const u32 modulo = extension_tag(b, own, kTagCoverageModulo);
        const u64 coverage_bytes = static_cast<u64>(modulo) * static_cast<u32>(font.y_size);
        const u64 cell_pixels =
            static_cast<u64>(font.glyphs) * static_cast<u32>(font.x_size);
        if (plane != 0 && modulo != 0 && coverage_bytes <= 0xFFFFFFFF &&
            static_cast<u64>(modulo) * 2 >= cell_pixels) {
            const u8* coverage =
                b.bytes_at(plane, static_cast<u32>(coverage_bytes));
            if (coverage != nullptr) {
                font.coverage = coverage;
                font.coverage_modulo = modulo;
            }
        }
    }
    style.spacing = rp != 0 ? static_cast<i16>(b.r16(rp + ndk::rp_TxSpacing)) : 0;
    style.algo = rp != 0 ? b.r8(rp + ndk::rp_AlgoStyle) : 0;
    return b.ok();
}

text_blend::Cache* Graphics::blend_for(u32 bitmap_addr, u32 depth) {
    if (!text_blend::blends_on(depth) || bitmap_addr == 0 || machine_ == nullptr ||
        display_ == nullptr || display_->palette.colormap_of == nullptr) {
        return nullptr;
    }
    const u32 map = display_->palette.colormap_of(display_->palette.ctx, bitmap_addr);
    if (map == 0) {
        return nullptr;
    }
    BlendCache* entry = nullptr;
    for (u32 i = 0; i < kBlendCaches; ++i) {
        if (blend_caches_[i].map == map) {
            entry = &blend_caches_[i];
            break;
        }
    }
    if (entry == nullptr) {
        entry = &blend_caches_[0];
        for (u32 i = 1; i < kBlendCaches; ++i) {
            const BlendCache& other = blend_caches_[i];
            if (other.map == 0 || (entry->map != 0 && other.used < entry->used)) {
                entry = &blend_caches_[i];
            }
        }
    }
    entry->used = ++blend_clock_;
    if (entry->map == map && entry->palette_gen == display_->palette_gen) {
        return &entry->cache;
    }
    Bus b(*machine_);
    const ColorMapTables t = colormap_tables(b, map);
    if (!t.ok || t.limit == 0) {
        return nullptr;
    }
    const u32 count = t.limit < 256 ? t.limit : 256;
    u8 rgb[256][3]{};
    for (u32 pen = 0; pen < count; ++pen) {
        if (!color_of(map, pen, rgb[pen][0], rgb[pen][1], rgb[pen][2])) {
            return nullptr;
        }
    }
    entry->cache.set_palette(rgb, count);
    entry->map = map;
    entry->palette_gen = display_->palette_gen;
    return &entry->cache;
}

u32 Graphics::default_font() const {
    if (machine_ == nullptr || base_ == 0) {
        return topaz_;
    }
    Bus b(*machine_);
    const u32 font = b.r32(base_ + gb_DefaultFont);
    return font != 0 ? font : topaz_;
}

void Graphics::set_default_font(u32 font) {
    if (machine_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 previous = b.r32(base_ + gb_DefaultFont);
    if (font == 0) {
        font = topaz_;
    }
    if (font == previous || font == 0) {
        return;
    }
    acquire_font(b, font);
    release_font(b, previous);
    b.w32(base_ + gb_DefaultFont, font);
}

u32 Graphics::font_tags(u32 font) {
    if (machine_ == nullptr || font == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 tfe = font_extension(b, font);
    return tfe != 0 ? b.r32(tfe + kTfeTags) : 0;
}

u32 Graphics::open_font(u32 text_attr) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::OpenFont)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kOpenFont, base_,
                                                 args_of<kOpenFont>(text_attr));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return open_font_body(text_attr);
}

// body of: OpenFont open_font
u32 Graphics::open_font_body(u32 text_attr) {
    if (machine_ == nullptr || base_ == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 name = text_attr != 0 ? b.r32(text_attr + ndk::ta_Name) : 0;
    // No font answers a request for no height, as on AmigaOS.
    const bool sized = text_attr != 0 && b.r16(text_attr + ndk::ta_YSize) != 0;
    u32 result = 0;
    i32 best = 0;
    u32 font = name != 0 && sized ? b.r32(base_ + gb_TextFonts + ndk::LH_HEAD) : 0;
    for (u32 i = 0; font != 0 && i < kMaxFonts && b.ok(); ++i) {
        const u32 next = b.r32(font + ndk::LN_SUCC);
        if (next == 0) {
            break;
        }
        if ((b.r8(font + ndk::tf_Flags) & ndk::FPF_REMOVED) == 0 &&
            names_equal_ci(b, name, b.r32(font + ndk::LN_NAME))) {
            const i32 weight = font_match_weight(
                static_cast<i32>(b.r16(text_attr + ndk::ta_YSize)) -
                    static_cast<i32>(b.r16(font + ndk::tf_YSize)),
                b.r8(text_attr + ndk::ta_Style) ^ b.r8(font + ndk::tf_Style),
                b.r8(text_attr + ndk::ta_Flags) ^ b.r8(font + ndk::tf_Flags));
            if (weight > best) {
                best = weight;
                result = font;
            }
        }
        font = next;
    }
    if (result != 0) {
        acquire_font(b, result);
    }
    return b.ok() ? result : 0;
}

void Graphics::close_font(u32 font) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::CloseFont)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kCloseFont, base_, args_of<kCloseFont>(font)).state !=
            CallState::Refused) {
        return;
    }
    close_font_body(font);
}

// body of: CloseFont close_font
void Graphics::close_font_body(u32 font) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    release_font(b, font);
}

void Graphics::acquire_font(Bus& b, u32 font) {
    if (font != 0) {
        b.w16(font + ndk::tf_Accessors, b.r16(font + ndk::tf_Accessors) + 1);
    }
}

void Graphics::release_font(Bus& b, u32 font) {
    if (font != 0 && b.r16(font + ndk::tf_Accessors) != 0) {
        b.w16(font + ndk::tf_Accessors, b.r16(font + ndk::tf_Accessors) - 1);
    }
}

// Text draws in the RastPort's font, styles and spacing, so the wanted ones
// are set around the patch and the old ones put back.
bool Graphics::text_through_patch(u32 rp, u32 font, const raster::TextStyle& style,
                                  const u8* chars, u32 count, u32& advance) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::Text)];
    if (exec_ == nullptr || machine_ == nullptr || rp == 0 || chars == nullptr) {
        return false;
    }
    advance = 0;
    GuestArgs args(*exec_);
    const u32 copy = args.bytes(chars, count);
    if (copy == 0) {
        native::LogLine().text("graphics: no memory to hand text to a patch").send();
        return true;
    }
    Bus b(*machine_);
    const u32 old = b.r32(rp + ndk::rp_Font);
    const u32 algo = b.r8(rp + ndk::rp_AlgoStyle);
    const u32 spacing = b.r16(rp + ndk::rp_TxSpacing);
    set_font(rp, font);
    b.w8(rp + ndk::rp_AlgoStyle, style.algo);
    b.w16(rp + ndk::rp_TxSpacing, static_cast<u32>(style.spacing) & 0xFFFF);
    const i32 before = cp_x(b, rp);
    const CallResult c = exec_->call_patched(s, kText, base_, args_of<kText>(rp, copy, count));
    if (c.state == CallState::Ran) {
        Bus after(*machine_);
        advance = static_cast<u32>(cp_x(after, rp) - before);
    }
    if (old != 0) {
        set_font(rp, old);
    }
    Bus restored(*machine_);
    restored.w8(rp + ndk::rp_AlgoStyle, algo);
    restored.w16(rp + ndk::rp_TxSpacing, spacing);
    return c.state != CallState::Refused;
}

u32 Graphics::text(u32 rp, const u8* chars, u32 count) {
    const raster::AccelGuard accel;
    u32 advance = 0;
    if (exec_->patched(slots_[slot_of(graphics_lvo::Text)]) &&
        text_through_patch(rp, topaz_, raster::TextStyle{}, chars, count, advance)) {
        return advance;
    }
    return draw_text(rp, chars, count, false);
}

// body of: Text text
u32 Graphics::text_body(u32 rp, const u8* chars, u32 count) {
    return draw_text(rp, chars, count, true);
}

u32 Graphics::text_in(u32 rp, u32 font, const u8* chars, u32 count) {
    if (rp == 0) {
        return 0;
    }
    Bus b(*machine_);
    raster::TextStyle style;
    style.spacing = static_cast<i16>(b.r16(rp + ndk::rp_TxSpacing));
    style.algo = b.r8(rp + ndk::rp_AlgoStyle);
    return b.ok() ? styled_text_in(rp, font, style, chars, count) : 0;
}

u32 Graphics::plain_text_in(u32 rp, u32 font, const u8* chars, u32 count) {
    return styled_text_in(rp, font, raster::TextStyle{}, chars, count);
}

u32 Graphics::styled_text_in(u32 rp, u32 font, const raster::TextStyle& style, const u8* chars,
                             u32 count) {
    const raster::AccelGuard accel;
    if (rp == 0 || chars == nullptr) {
        return 0;
    }
    u32 advance = 0;
    if (exec_->patched(slots_[slot_of(graphics_lvo::Text)]) &&
        text_through_patch(rp, font != 0 ? font : topaz_, style, chars, count, advance)) {
        return advance;
    }
    Bus b(*machine_);
    raster::Font loaded = raster::builtin_font();
    raster::TextStyle none;
    if (!text_font(b, 0, font, loaded, none)) {
        return 0;
    }
    return draw_run(b, rp, loaded, style, chars, count, true);
}

u32 Graphics::text_on(Bus& b, const raster::Bitmap& bitmap, u32 bitmap_addr,
                      const raster::Clip& clip, u8 pen, u32 font,
                      const raster::TextStyle& style, i32 x, i32 baseline, const u8* chars,
                      u32 count) {
    raster::Font loaded = raster::builtin_font();
    raster::TextStyle none;
    if (chars == nullptr || !text_font(b, 0, font, loaded, none)) {
        return 0;
    }
    const raster::Pens pens{pen, 0, static_cast<u8>(ndk::JAM1)};
    u32 advance = 0;
    raster::draw_text(b, bitmap, clip, pens, loaded, style, x, baseline, chars, count, advance,
                      blend_for(bitmap_addr, bitmap.depth));
    return advance;
}

raster::TextStyle Graphics::asked_style(u32 attr, u32 font) const {
    constexpr u32 kSoftStyles = ndk::FSF_UNDERLINED | ndk::FSF_BOLD | ndk::FSF_ITALIC;
    raster::TextStyle style;
    if (attr != 0 && font != 0) {
        Bus b(*machine_);
        const u32 algo =
            b.r8(attr + ndk::ta_Style) & kSoftStyles & ~b.r8(font + ndk::tf_Style);
        style.algo = b.ok() ? algo : 0;
    }
    return style;
}

u32 Graphics::draw_text(u32 rp, const u8* chars, u32 count, bool own_font) {
    if (rp == 0 || chars == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    raster::Font font = raster::builtin_font();
    raster::TextStyle style;
    if (own_font && !text_font(b, rp, font, style)) {
        return 0;
    }
    return draw_run(b, rp, font, style, chars, count, own_font);
}

u32 Graphics::draw_run(Bus& b, u32 rp, const raster::Font& font,
                       const raster::TextStyle& style, const u8* chars, u32 count,
                       bool blend) {
    const DrawLock lock(*this, rp);
    if (!lock) {
        // The pen moves past text that cannot be drawn for a lock.
        const u32 skipped =
            static_cast<u32>(raster::measure_text(font, style, chars, count).advance);
        b.w16(rp + ndk::rp_cp_x, static_cast<u32>(cp_x(b, rp)) + skipped);
        return skipped;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return 0;
    }
    const i32 cursor_x = cp_x(b, rp);
    const i32 cursor_y = cp_y(b, rp);
    text_blend::Cache* cache = blend ? blend_for(v.bitmap_addr, v.bitmap.depth) : nullptr;
    raster::Pens p = pens(b, rp);
    const i32 x = cursor_x + v.origin_x;
    const i32 baseline = cursor_y + v.origin_y;
    Rect dirty{0, 0, -1, -1};
    // Where something else stands for the B pen, the rest of the text's
    // box takes it, and the glyphs are drawn as JAM1 draws them.
    Rect keep{0, 0, -1, -1};
    const raster::TextSpan span = raster::measure_text(font, style, chars, count);
    const Rect box{x + static_cast<i32>(span.min_x), baseline - font.baseline,
                   x + static_cast<i32>(span.max_x), baseline - font.baseline + font.y_size - 1};
    const Rect rp_box{box.x0 - v.origin_x, box.y0 - v.origin_y, box.x1 - v.origin_x,
                      box.y1 - v.origin_y};
    if (p.mode == ndk::JAM2 && text_backdrop_ != nullptr && box.x0 <= box.x1 &&
        text_backdrop_(text_backdrop_ctx_, rp, p.bg, rp_box, keep)) {
        const Rect inside{
            keep.x0 + v.origin_x > box.x0 ? keep.x0 + v.origin_x : box.x0,
            keep.y0 + v.origin_y > box.y0 ? keep.y0 + v.origin_y : box.y0,
            keep.x1 + v.origin_x < box.x1 ? keep.x1 + v.origin_x : box.x1,
            keep.y1 + v.origin_y < box.y1 ? keep.y1 + v.origin_y : box.y1};
        if (box.x0 <= box.x1 && inside.x0 <= inside.x1 && inside.y0 <= inside.y1) {
            const Rect around[] = {
                {box.x0, box.y0, box.x1, inside.y0 - 1},
                {box.x0, inside.y1 + 1, box.x1, box.y1},
                {box.x0, inside.y0, inside.x0 - 1, inside.y1},
                {inside.x1 + 1, inside.y0, box.x1, inside.y1},
            };
            for (const Rect& part : around) {
                if (part.x0 <= part.x1 && part.y0 <= part.y1) {
                    dirty = unite(dirty, raster::fill_rect(b, v.bitmap, v.clip, part, p.bg));
                }
            }
            p.mode = ndk::JAM1;
        }
    }
    u32 advance = 0;
    dirty = unite(dirty, raster::draw_text(b, v.bitmap, v.clip, p, font, style, x, baseline,
                                           chars, count, advance, cache));
    b.w16(rp + ndk::rp_cp_x, static_cast<u32>(cursor_x) + advance);
    if (b.ok()) {
        report(display_, *machine_, v, dirty);
    }
    return advance;
}

u32 Graphics::text_width(u32 font, const u8* chars, u32 count) {
    if (machine_ == nullptr || chars == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    raster::Font loaded;
    if (!raster::load_font(b, font, loaded)) {
        loaded = raster::builtin_font();
    }
    const raster::TextSpan span = raster::measure_text(loaded, raster::TextStyle{}, chars, count);
    return static_cast<u32>(span.advance);
}

u32 Graphics::text_fit(u32 font, const u8* chars, u32 count, i32 width) {
    if (machine_ == nullptr || chars == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    raster::Font loaded;
    if (!raster::load_font(b, font, loaded)) {
        loaded = raster::builtin_font();
    }
    i64 used = 0;
    u32 fits = 0;
    while (fits < count) {
        used += raster::measure_text(loaded, raster::TextStyle{}, chars + fits, 1).advance;
        if (used > width) {
            break;
        }
        ++fits;
    }
    return fits;
}

void Graphics::hold_font(u32 font) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    acquire_font(b, font);
}

void Graphics::let_go_font(u32 font) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    release_font(b, font);
}

Graphics::FontMetrics Graphics::font_metrics(u32 font) {
    raster::Font loaded;
    if (machine_ != nullptr) {
        Bus b(*machine_);
        if (!raster::load_font(b, font, loaded)) {
            loaded = raster::builtin_font();
        }
    } else {
        loaded = raster::builtin_font();
    }
    return FontMetrics{loaded.y_size, loaded.baseline, loaded.x_size};
}

void Graphics::set_font(u32 rp, u32 font) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetFont)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetFont, base_, args_of<kSetFont>(rp, font)).state !=
            CallState::Refused) {
        return;
    }
    set_font_body(rp, font);
}

// body of: SetFont set_font
void Graphics::set_font_body(u32 rp, u32 font) {
    if (rp == 0 || font == 0) {
        return;
    }
    Bus b(*machine_);
    b.w32(rp + ndk::rp_Font, font);
    b.w16(rp + ndk::rp_TxHeight, b.r16(font + ndk::tf_YSize));
    b.w16(rp + ndk::rp_TxWidth, b.r16(font + ndk::tf_XSize));
    b.w16(rp + ndk::rp_TxBaseline, b.r16(font + ndk::tf_Baseline));
}

}
