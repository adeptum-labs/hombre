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
#include "libs/picasso96/picasso96.hpp"
#include "libs/raster.hpp"

#include <string>
#include <vector>

using namespace gfx_test;
using hombre::DeepBitmap;
using hombre::Picasso96;
using hombre::PixFmt;

namespace {

namespace lvo = hombre::picasso96_lvo;
namespace gfx_lvo = hombre::graphics_lvo;
namespace ndk = hombre::ndk;
namespace modes = hombre::display_modes;
using namespace hombre::p96;

constexpr u32 kRp = kData + 0x100;
constexpr u32 kInfo = kData + 0x200;
constexpr u32 kTagsAt = kData + 0x300;
constexpr u32 kValues = kData + 0x400;
constexpr u32 kArray = kData + 0x1000;
constexpr u32 kAllOnes = 0xFFFFFFFF;

// The modes of a 1280x800 display beside plenty of memory.
constexpr u32 k1280x800 = modes::hombre_id(4, 0);
constexpr u32 k1280x800x16 = modes::hombre_id(4, 1);
constexpr u32 k1280x800x24 = modes::hombre_id(4, 2);
constexpr u32 k1280x800any = modes::hombre_id(4, modes::kAnyDepth);

struct P96Rig : GfxRig {
    Picasso96 p96;

    explicit P96Rig(u32 window_bytes = 0) : GfxRig(window_bytes) {
        modes::configure_hombre(1280, 800, hombre::u64{256} << 20);
        CHECK(p96.init(machine, exec, graphics, intuition));
        CHECK(exec.open_library("Picasso96API.library", 0) != 0);
    }
    ~P96Rig() { modes::configure_hombre(0, 0, 0); }

    u32 p96_call(u32 offset) {
        CHECK_EQ(call_at(p96.base(), offset), ExitReason::Halt);
        return cpu().d[0];
    }

    u32 alloc(u32 width, u32 height, u32 depth, u32 flags, u32 beside, u32 format) {
        cpu().d[0] = width;
        cpu().d[1] = height;
        cpu().d[2] = depth;
        cpu().d[3] = flags;
        cpu().a[0] = beside;
        cpu().d[7] = format;
        return p96_call(lvo::p96AllocBitMap);
    }

    void release(u32 bitmap) {
        cpu().a[0] = bitmap;
        p96_call(lvo::p96FreeBitMap);
    }

    u32 planar(u32 width, u32 height, u32 depth) {
        const u32 bitmap = graphics.alloc_bitmap(width, height, depth, ndk::BMF_CLEAR, 0);
        CHECK(bitmap != 0);
        return bitmap;
    }

    u32 bitmap_attr(u32 bitmap, u32 attribute) {
        cpu().a[0] = bitmap;
        cpu().d[0] = attribute;
        return p96_call(lvo::p96GetBitMapAttr);
    }

    u32 mode_attr(u32 mode, u32 attribute) {
        cpu().d[0] = mode;
        cpu().d[1] = attribute;
        return p96_call(lvo::p96GetModeIDAttr);
    }

    u32 with_tags(u32 offset, std::initializer_list<std::pair<u32, u32>> list) {
        cpu().a[0] = tags(kTagsAt, list);
        return p96_call(offset);
    }

    // The nodes of a list.
    std::vector<u32> walk(u32 list) {
        std::vector<u32> nodes;
        for (u32 node = get32(list + ndk::LH_HEAD); get32(node) != 0; node = get32(node)) {
            nodes.push_back(node);
        }
        return nodes;
    }

    // The RastPort over a bitmap.
    u32 rastport(u32 bitmap) {
        cpu().a[1] = kRp;
        call(Base::Graphics, gfx_lvo::InitRastPort);
        put32(kRp + ndk::rp_BitMap, bitmap);
        return kRp;
    }

    void render_info(u32 memory, u32 bytes_per_row, u32 format) {
        put32(kInfo + gri_Memory, memory);
        put16(kInfo + gri_BytesPerRow, bytes_per_row);
        put16(kInfo + gri_pad, 0);
        put32(kInfo + gri_RGBFormat, format);
    }

    // A function of a structure, a place in its data, a RastPort, a place in
    // that and a size.
    u32 pixels(u32 offset, u32 x, u32 y, u32 rp, i32 rx, i32 ry, u32 width, u32 height) {
        cpu().a[0] = kInfo;
        cpu().a[1] = rp;
        cpu().d[0] = x;
        cpu().d[1] = y;
        cpu().d[2] = static_cast<u32>(rx);
        cpu().d[3] = static_cast<u32>(ry);
        cpu().d[4] = width;
        cpu().d[5] = height;
        return p96_call(offset);
    }

    u32 write_pixel(u32 rp, i32 x, i32 y, u32 colour) {
        cpu().a[1] = rp;
        cpu().d[0] = static_cast<u32>(x);
        cpu().d[1] = static_cast<u32>(y);
        cpu().d[2] = colour;
        return p96_call(lvo::p96WritePixel);
    }

    u32 read_pixel(u32 rp, i32 x, i32 y) {
        cpu().a[1] = rp;
        cpu().d[0] = static_cast<u32>(x);
        cpu().d[1] = static_cast<u32>(y);
        return p96_call(lvo::p96ReadPixel);
    }

    void rect_fill(u32 rp, i32 x0, i32 y0, i32 x1, i32 y1, u32 colour) {
        cpu().a[1] = rp;
        cpu().d[0] = static_cast<u32>(x0);
        cpu().d[1] = static_cast<u32>(y0);
        cpu().d[2] = static_cast<u32>(x1);
        cpu().d[3] = static_cast<u32>(y1);
        cpu().d[4] = colour;
        p96_call(lvo::p96RectFill);
    }

    u32 encode_color(u32 format, u32 colour) {
        cpu().d[0] = format;
        cpu().d[1] = colour;
        return p96_call(lvo::p96EncodeColor);
    }

    // The value of a pixel in the bitmap's memory.
    u32 value(u32 bitmap, u32 x, u32 y) {
        const DeepBitmap* deep = graphics.deep(bitmap);
        CHECK(deep != nullptr);
        const u32 bytes = hombre::bytes_per_pixel(deep->fmt);
        return hombre::rtg::load(host(deep->pixels + y * deep->bytes_per_row + x * bytes), bytes);
    }

    u32 pen(u32 rp, u32 x, u32 y) {
        cpu().a[1] = rp;
        cpu().d[0] = x;
        cpu().d[1] = y;
        return result(Base::Graphics, gfx_lvo::ReadPixel);
    }
};

void it_is_made_when_opened_and_looked_for_on_disk_first() {
    GfxRig r;
    Picasso96 p96;
    std::vector<std::string> paths;
    r.exec.set_segment_loader(hombre::SegmentLoader{
        [](void* ctx, const char* path, u32&) {
            static_cast<std::vector<std::string>*>(ctx)->emplace_back(path);
            return false;
        },
        &paths});
    CHECK(p96.init(r.machine, r.exec, r.graphics, r.intuition));
    CHECK_EQ(p96.base(), 0u);
    const u32 base = r.exec.open_library("picasso96api.library", 2);
    CHECK(base != 0);
    CHECK_EQ(base, p96.base());
    CHECK_EQ(paths.size(), 1u);
    CHECK(paths[0] == "LIBS:Picasso96API.library");
    CHECK_EQ(r.get16(base + ndk::LIB_VERSION), 60u);
    CHECK_EQ(r.get16(base + ndk::LIB_NEGSIZE), 200u);
    CHECK(r.read_str(r.get32(base + ndk::LN_NAME)) == "Picasso96API.library");
    CHECK(r.read_str(r.get32(base + ndk::LIB_IDSTRING)).find("Picasso96API.library 60.0") == 0);
    CHECK_EQ(r.exec.open_library("Picasso96API.library", 61), 0u);
    r.exec.set_segment_loader(hombre::SegmentLoader{nullptr, nullptr});
}

void alloc_bitmap_takes_the_format_asked_for() {
    P96Rig r;
    const struct {
        u32 format;
        PixFmt fmt;
    } kinds[] = {{RGBFB_CLUT, PixFmt::Lut8},
                 {RGBFB_R5G6B5, PixFmt::Rgb16},
                 {RGBFB_A8R8G8B8, PixFmt::Argb32}};
    for (const auto& kind : kinds) {
        const u32 bitmap = r.alloc(33, 7, 32, BMF_USERPRIVATE | ndk::BMF_CLEAR, 0, kind.format);
        CHECK(bitmap != 0);
        const DeepBitmap* deep = r.graphics.deep(bitmap);
        CHECK(deep != nullptr);
        CHECK(deep->fmt == kind.fmt);
        CHECK_EQ(deep->width, 33u);
        CHECK_EQ(deep->height, 7u);
        r.release(bitmap);
        CHECK(r.graphics.deep(bitmap) == nullptr);
    }
    // No bitmaps in the formats of other boards, nor in none at all.
    for (const u32 format : {RGBFB_R8G8B8, RGBFB_B8G8R8A8, RGBFB_R5G5B5PC, 14u, 77u}) {
        CHECK_EQ(r.alloc(16, 16, 24, 0, 0, format), 0u);
    }
    CHECK_EQ(r.alloc(0, 16, 24, 0, 0, RGBFB_A8R8G8B8), 0u);
    r.release(0);
}

void alloc_bitmap_follows_a_friend() {
    P96Rig r;
    const u32 rgb16 = r.alloc(16, 16, 16, 0, 0, RGBFB_R5G6B5);
    const u32 beside = r.alloc(8, 8, 32, 0, rgb16, RGBFB_A8R8G8B8);
    CHECK(r.graphics.deep(beside) != nullptr);
    CHECK(r.graphics.deep(beside)->fmt == PixFmt::Rgb16);

    const u32 planes = r.planar(32, 8, 4);
    const u32 planar = r.alloc(40, 8, 8, 0, planes, RGBFB_A8R8G8B8);
    CHECK(planar != 0);
    CHECK(r.graphics.deep(planar) == nullptr);
    CHECK_EQ(r.get8(planar + ndk::bm_Depth), 8u);
    r.release(planar);
}

void bitmap_attributes() {
    P96Rig r;
    const u32 argb = r.alloc(20, 10, 32, 0, 0, RGBFB_A8R8G8B8);
    const DeepBitmap* deep = r.graphics.deep(argb);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_WIDTH), 20u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_HEIGHT), 10u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_DEPTH), 32u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_MEMORY), deep->pixels);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_BYTESPERROW), deep->bytes_per_row);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_BYTESPERPIXEL), 4u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_BITSPERPIXEL), 24u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_RGBFORMAT), RGBFB_A8R8G8B8);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_ISP96), 1u);
    CHECK_EQ(r.bitmap_attr(argb, P96BMA_ISONBOARD), 0u);
    CHECK_EQ(r.bitmap_attr(argb, 99), 0u);

    const u32 lut = r.alloc(20, 10, 8, 0, 0, RGBFB_CLUT);
    CHECK_EQ(r.bitmap_attr(lut, P96BMA_DEPTH), 8u);
    CHECK_EQ(r.bitmap_attr(lut, P96BMA_RGBFORMAT), RGBFB_CLUT);

    const u32 planar = r.planar(32, 8, 3);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_ISP96), 0u);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_RGBFORMAT), RGBFB_NONE);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_WIDTH), 32u);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_HEIGHT), 8u);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_DEPTH), 3u);
    CHECK_EQ(r.bitmap_attr(0, P96BMA_ISP96), 0u);
}

void lock_gives_a_render_info() {
    P96Rig r;
    const u32 bitmap = r.alloc(20, 10, 16, 0, 0, RGBFB_R5G6B5);
    const auto lock = [&](u32 bm, u32 buffer, u32 size) {
        r.cpu().a[0] = bm;
        r.cpu().a[1] = buffer;
        r.cpu().d[0] = size;
        return r.p96_call(lvo::p96LockBitMap);
    };
    const u32 held = lock(bitmap, kInfo, RenderInfo_SIZEOF);
    CHECK(held != 0);
    CHECK_EQ(r.get32(kInfo + gri_Memory), r.graphics.deep(bitmap)->pixels);
    CHECK_EQ(r.get16(kInfo + gri_BytesPerRow), r.graphics.deep(bitmap)->bytes_per_row);
    CHECK_EQ(r.get32(kInfo + gri_RGBFormat), RGBFB_R5G6B5);
    r.cpu().a[0] = bitmap;
    r.cpu().d[0] = held;
    r.p96_call(lvo::p96UnlockBitMap);

    CHECK_EQ(lock(bitmap, kInfo, RenderInfo_SIZEOF - 1), 0u);
    CHECK_EQ(lock(r.planar(32, 8, 3), kInfo, RenderInfo_SIZEOF), 0u);
}

void best_mode_fits_size_depth_and_formats() {
    P96Rig r;
    const auto best = [&](std::initializer_list<std::pair<u32, u32>> list) {
        return r.with_tags(lvo::p96BestModeIDTagList, list);
    };
    CHECK_EQ(best({{P96BIDTAG_NominalWidth, 1280},
                   {P96BIDTAG_NominalHeight, 800},
                   {P96BIDTAG_Depth, 24},
                   {0, 0}}),
             k1280x800x24);
    CHECK_EQ(best({{P96BIDTAG_NominalWidth, 1280},
                   {P96BIDTAG_NominalHeight, 800},
                   {P96BIDTAG_Depth, 15},
                   {0, 0}}),
             k1280x800x16);
    CHECK_EQ(best({{P96BIDTAG_NominalWidth, 1270},
                   {P96BIDTAG_NominalHeight, 790},
                   {P96BIDTAG_FormatsAllowed, 1u << RGBFB_CLUT},
                   {0, 0}}),
             k1280x800);
    CHECK_EQ(best({{P96BIDTAG_NominalWidth, 1280},
                   {P96BIDTAG_NominalHeight, 800},
                   {P96BIDTAG_Depth, 24},
                   {P96BIDTAG_FormatsForbidden, 1u << RGBFB_A8R8G8B8},
                   {0, 0}}),
             k1280x800x16);
    // The smallest mode holds a size none is smaller than.
    CHECK_EQ(best({{0, 0}}), modes::hombre_id(0, 0));
    CHECK_EQ(best({{P96BIDTAG_FormatsAllowed, 1u << RGBFB_B8G8R8A8}, {0, 0}}), INVALID_ID);
    CHECK_EQ(best({{P96BIDTAG_PabloIVCompatible, 1}, {0, 0}}), INVALID_ID);
}

void mode_list_has_the_modes_asked_for() {
    P96Rig r;
    const u32 before = r.exec.avail_mem(0);
    const auto list_of = [&](std::initializer_list<std::pair<u32, u32>> list) {
        return r.with_tags(lvo::p96AllocModeListTagList, list);
    };
    const u32 list = list_of({{P96MA_MinWidth, 1280},
                              {P96MA_MaxWidth, 1280},
                              {P96MA_MinHeight, 800},
                              {P96MA_MaxHeight, 800},
                              {0, 0}});
    CHECK(list != 0);
    std::vector<u32> ids;
    for (u32 node : r.walk(list)) {
        ids.push_back(r.get32(node + p96m_DisplayID));
        CHECK_EQ(r.get16(node + p96m_Width), 1280u);
        CHECK_EQ(r.get16(node + p96m_Height), 800u);
        CHECK_EQ(r.get32(node + ndk::LN_NAME), node + p96m_Description);
        CHECK(r.read_str(node + p96m_Description).find("HOMBRE:1280x800") == 0);
    }
    CHECK((ids == std::vector<u32>{k1280x800, k1280x800x16, k1280x800x24}));
    CHECK_EQ(r.get16(r.walk(list)[2] + p96m_Depth), 32u);
    r.cpu().a[0] = list;
    r.p96_call(lvo::p96FreeModeList);
    CHECK_EQ(r.exec.avail_mem(0), before);

    // A list without modes is a list; the default sizes end at 1600x1200.
    const u32 none = list_of({{P96MA_FormatsForbidden, kAllOnes}, {0, 0}});
    CHECK(none != 0);
    CHECK(r.walk(none).empty());
    const u32 all = list_of({{0, 0}});
    for (u32 node : r.walk(all)) {
        CHECK(r.get16(node + p96m_Width) <= 1600);
    }
    for (const u32 l : {none, all, 0u}) {
        r.cpu().a[0] = l;
        r.p96_call(lvo::p96FreeModeList);
    }
    CHECK_EQ(r.exec.avail_mem(0), before);
}

void mode_attributes() {
    P96Rig r;
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_WIDTH), 1280u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_HEIGHT), 800u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_DEPTH), 32u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_BYTESPERPIXEL), 4u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_BITSPERPIXEL), 24u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_RGBFORMAT), RGBFB_A8R8G8B8);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_ISP96), 1u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_BOARDNUMBER), 0u);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_STDBYTESPERROW), 5120u);
    CHECK(r.read_str(r.mode_attr(k1280x800x24, P96IDA_BOARDNAME)) == "Hombre");
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_COMPATIBLEFORMATS), kBitmapFormats);
    CHECK_EQ(r.mode_attr(k1280x800x24, P96IDA_PABLOIVCOMPATIBLE), 0u);
    CHECK_EQ(r.mode_attr(k1280x800x24, 14), kAllOnes);
    CHECK_EQ(r.mode_attr(k1280x800x16, P96IDA_RGBFORMAT), RGBFB_R5G6B5);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_ISP96), 0u);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_RGBFORMAT), RGBFB_NONE);
    CHECK_EQ(r.mode_attr(0x12345678, P96IDA_ISP96), 0u);
    CHECK_EQ(r.mode_attr(0x12345678, P96IDA_WIDTH), kAllOnes);
}

void screens_open_in_the_format_asked_for() {
    P96Rig r;
    const auto open = [&](std::initializer_list<std::pair<u32, u32>> list) {
        return r.with_tags(lvo::p96OpenScreenTagList, list);
    };
    const auto close = [&](u32 screen) {
        r.cpu().a[0] = screen;
        return r.p96_call(lvo::p96CloseScreen);
    };
    const auto format = [&](u32 screen) {
        return r.bitmap_attr(screen + ndk::sc_BitMap, P96BMA_RGBFORMAT);
    };
    const u32 before = r.exec.avail_mem(0);
    const u32 title = r.str(kValues + 0x40, "Deep");
    // Depth counts pens, so 24 is no error in a 16-bit mode.
    u32 screen = open({{P96SA_DisplayID, k1280x800x16},
                       {P96SA_Width, 1280},
                       {P96SA_Height, 800},
                       {P96SA_Depth, 24},
                       {P96SA_Title, title},
                       {0, 0}});
    CHECK(screen != 0);
    CHECK_EQ(format(screen), RGBFB_R5G6B5);
    CHECK_EQ(r.get16(screen + ndk::sc_Width), 1280u);
    CHECK(r.read_str(r.get32(screen + ndk::sc_DefaultTitle)) == "Deep");
    CHECK_EQ(close(screen), 1u);

    // A mode of any depth, then no mode at all, in the format given.
    screen = open({{P96SA_DisplayID, k1280x800any}, {P96SA_RGBFormat, RGBFB_CLUT}, {0, 0}});
    CHECK(screen != 0);
    CHECK_EQ(format(screen), RGBFB_CLUT);
    CHECK_EQ(close(screen), 1u);
    screen = open({{P96SA_Width, 1280},
                   {P96SA_Height, 800},
                   {P96SA_RGBFormat, RGBFB_A8R8G8B8},
                   {0, 0}});
    CHECK(screen != 0);
    CHECK_EQ(format(screen), RGBFB_A8R8G8B8);
    CHECK_EQ(close(screen), 1u);

    // A mode in another format, one there is not, and no screen.
    r.put32(kValues, 0);
    CHECK_EQ(open({{P96SA_DisplayID, k1280x800x16},
                   {P96SA_RGBFormat, RGBFB_A8R8G8B8},
                   {P96SA_ErrorCode, kValues},
                   {0, 0}}),
             0u);
    CHECK_EQ(r.get32(kValues), ndk::OSERR_UNKNOWNMODE);
    CHECK_EQ(open({{P96SA_DisplayID, 0x12345678}, {0, 0}}), 0u);
    CHECK_EQ(close(0), 0u);
    CHECK_EQ(r.exec.avail_mem(0), before);
}

// What a browser does with a decoded picture: alpha must arrive as it is.
void write_pixel_array_copies_the_same_format() {
    P96Rig r;
    const u32 bitmap = r.alloc(4, 3, 32, 0, 0, RGBFB_A8R8G8B8);
    const u32 rp = r.rastport(bitmap);
    for (u32 i = 0; i < 12; ++i) {
        r.put32(kArray + i * 4, 0x80112200 + i);
    }
    r.render_info(kArray, 16, RGBFB_A8R8G8B8);
    r.refreshes.clear();
    r.pixels(lvo::p96WritePixelArray, 1, 1, rp, 0, 0, 3, 2);
    CHECK_EQ(r.value(bitmap, 0, 0), 0x80112205u);
    CHECK_EQ(r.value(bitmap, 2, 1), 0x8011220Bu);
    CHECK_EQ(r.value(bitmap, 3, 0), 0u);
    CHECK_EQ(r.value(bitmap, 0, 2), 0u);
}

void write_pixel_array_converts_formats() {
    P96Rig r;
    // Red 0xFF, green 0x41, blue 0x08, alpha 0x7F where there is one.
    const struct {
        u32 format;
        std::vector<u32> bytes;
        u32 argb;
        u32 rgb16;
    } kinds[] = {
        {RGBFB_R8G8B8, {0xFF, 0x41, 0x08}, 0xFFFF4108, 0xFA01},
        {RGBFB_B8G8R8, {0x08, 0x41, 0xFF}, 0xFFFF4108, 0xFA01},
        {RGBFB_A8R8G8B8, {0x7F, 0xFF, 0x41, 0x08}, 0x7FFF4108, 0xFA01},
        {RGBFB_A8B8G8R8, {0x7F, 0x08, 0x41, 0xFF}, 0x7FFF4108, 0xFA01},
        {RGBFB_R8G8B8A8, {0xFF, 0x41, 0x08, 0x7F}, 0x7FFF4108, 0xFA01},
        {RGBFB_B8G8R8A8, {0x08, 0x41, 0xFF, 0x7F}, 0x7FFF4108, 0xFA01},
        {RGBFB_R5G6B5, {0xFA, 0x01}, 0xFFFF4108, 0xFA01},
        {RGBFB_R5G6B5PC, {0x01, 0xFA}, 0xFFFF4108, 0xFA01},
        {RGBFB_R5G5B5, {0x7D, 0x01}, 0xFFFF4208, 0xFA01},
        {RGBFB_R5G5B5PC, {0x01, 0x7D}, 0xFFFF4208, 0xFA01},
        {RGBFB_B5G6R5PC, {0x1F, 0x0A}, 0xFFFF4108, 0xFA01},
        {RGBFB_B5G5R5PC, {0x1F, 0x05}, 0xFFFF4208, 0xFA01},
    };
    const u32 argb = r.alloc(2, 1, 32, 0, 0, RGBFB_A8R8G8B8);
    const u32 rgb16 = r.alloc(2, 1, 16, 0, 0, RGBFB_R5G6B5);
    for (const auto& kind : kinds) {
        const u32 bytes = static_cast<u32>(kind.bytes.size());
        for (u32 i = 0; i < bytes; ++i) {
            r.put8(kArray + bytes + i, kind.bytes[i]);
        }
        r.render_info(kArray, 2 * bytes, kind.format);
        r.pixels(lvo::p96WritePixelArray, 1, 0, r.rastport(argb), 1, 0, 1, 1);
        CHECK_EQ(r.value(argb, 1, 0), kind.argb);
        r.pixels(lvo::p96WritePixelArray, 1, 0, r.rastport(rgb16), 1, 0, 1, 1);
        CHECK_EQ(r.value(rgb16, 1, 0), kind.rgb16);
    }
    // Formats without arrays draw nothing.
    r.render_info(kArray, 8, 14);
    r.pixels(lvo::p96WritePixelArray, 0, 0, r.rastport(argb), 0, 0, 1, 1);
    CHECK_EQ(r.value(argb, 0, 0), 0u);
}

void write_pixel_array_writes_pens() {
    P96Rig r;
    const u32 lut = r.alloc(4, 1, 8, 0, 0, RGBFB_CLUT);
    r.put32(kArray, 0x01020304);
    r.render_info(kArray, 4, RGBFB_CLUT);
    r.pixels(lvo::p96WritePixelArray, 0, 0, r.rastport(lut), 0, 0, 4, 1);
    CHECK_EQ(r.value(lut, 0, 0), 1u);
    CHECK_EQ(r.value(lut, 3, 0), 4u);
    const u32 planar = r.planar(16, 1, 4);
    const u32 rp = r.rastport(planar);
    r.pixels(lvo::p96WritePixelArray, 0, 0, rp, 0, 0, 4, 1);
    CHECK_EQ(r.pen(rp, 2, 0), 3u);
    const u32 argb = r.alloc(4, 1, 32, 0, 0, RGBFB_A8R8G8B8);
    r.pixels(lvo::p96WritePixelArray, 0, 0, r.rastport(argb), 0, 0, 4, 1);
    CHECK_EQ(r.value(argb, 1, 0), 0xFFFFFFFFu);  // pen 2 of the default palette
}

void write_pixel_array_clips() {
    P96Rig r;
    const u32 bitmap = r.alloc(4, 4, 32, 0, 0, RGBFB_A8R8G8B8);
    const u32 rp = r.rastport(bitmap);
    for (u32 i = 0; i < 64; ++i) {
        r.put32(kArray + i * 4, 0xFF000000 | i);
    }
    r.render_info(kArray, 32, RGBFB_A8R8G8B8);
    // Two columns and one row lie before the RastPort.
    r.pixels(lvo::p96WritePixelArray, 0, 0, rp, -2, -1, 8, 8);
    CHECK_EQ(r.value(bitmap, 0, 0), 0xFF00000Au);
    CHECK_EQ(r.value(bitmap, 3, 3), 0xFF000025u);
    // An array past the end of guest memory is a bus error, not a crash.
    r.render_info(kTestGuestBytes - 16, 32, RGBFB_A8R8G8B8);
    r.cpu().a[0] = kInfo;
    r.cpu().a[1] = rp;
    for (u32 i = 0; i < 4; ++i) {
        r.cpu().d[i] = 0;
    }
    r.cpu().d[4] = 4;
    r.cpu().d[5] = 4;
    CHECK_EQ(r.call_at(r.p96.base(), lvo::p96WritePixelArray), ExitReason::BusError);
}

// A picture may be higher than what other drawing works on.
void pixel_arrays_reach_past_4096_rows() {
    P96Rig r;
    const u32 bitmap = r.alloc(2, 6000, 32, 0, 0, RGBFB_A8R8G8B8);
    CHECK(bitmap != 0);
    const u32 rp = r.rastport(bitmap);
    r.put32(kArray, 0xFF123456);
    r.render_info(kArray, 4, RGBFB_A8R8G8B8);
    r.pixels(lvo::p96WritePixelArray, 0, 0, rp, 1, 5999, 1, 1);
    CHECK_EQ(r.value(bitmap, 1, 5999), 0xFF123456u);
    CHECK_EQ(r.read_pixel(rp, 1, 5999), 0xFF123456u);
}

void read_pixel_array_gives_the_format_asked_for() {
    P96Rig r;
    const u32 bitmap = r.alloc(4, 2, 32, 0, 0, RGBFB_A8R8G8B8);
    const u32 rp = r.rastport(bitmap);
    r.write_pixel(rp, 1, 1, 0x40102030);
    r.render_info(kArray, 16, RGBFB_A8R8G8B8);
    r.pixels(lvo::p96ReadPixelArray, 2, 1, rp, 1, 1, 1, 1);
    CHECK_EQ(r.get32(kArray + 16 + 8), 0x40102030u);
    r.render_info(kArray, 16, RGBFB_B8G8R8);
    r.pixels(lvo::p96ReadPixelArray, 0, 0, rp, 1, 1, 1, 1);
    CHECK_EQ(r.get8(kArray), 0x30u);
    CHECK_EQ(r.get8(kArray + 1), 0x20u);
    CHECK_EQ(r.get8(kArray + 2), 0x10u);

    const u32 lut = r.alloc(4, 1, 8, 0, 0, RGBFB_CLUT);
    const u32 lut_rp = r.rastport(lut);
    r.put32(kArray, 0x02000000);
    r.render_info(kArray, 4, RGBFB_CLUT);
    r.pixels(lvo::p96WritePixelArray, 0, 0, lut_rp, 0, 0, 1, 1);
    r.render_info(kArray + 8, 4, RGBFB_CLUT);
    r.pixels(lvo::p96ReadPixelArray, 0, 0, lut_rp, 0, 0, 1, 1);
    CHECK_EQ(r.get8(kArray + 8), 2u);
    r.render_info(kArray + 8, 4, RGBFB_A8R8G8B8);
    r.pixels(lvo::p96ReadPixelArray, 0, 0, lut_rp, 0, 0, 1, 1);
    CHECK_EQ(r.get32(kArray + 8), 0xFFFFFFFFu);
}

void single_pixels() {
    P96Rig r;
    const u32 rgb16 = r.alloc(4, 4, 16, 0, 0, RGBFB_R5G6B5);
    u32 rp = r.rastport(rgb16);
    CHECK_EQ(r.write_pixel(rp, 1, 2, 0x00FF4108), 0u);
    CHECK_EQ(r.value(rgb16, 1, 2), 0xFA01u);
    CHECK_EQ(r.read_pixel(rp, 1, 2), 0xFFFF4108u);
    CHECK_EQ(r.read_pixel(rp, 4, 0), kAllOnes);
    CHECK_EQ(r.read_pixel(rp, -1, 0), kAllOnes);
    CHECK_EQ(r.write_pixel(rp, 9, 9, 0xFFFFFFFF), 0u);
    // Pens: the nearest one is written, and the pen itself is read.
    const u32 lut = r.alloc(4, 4, 8, 0, 0, RGBFB_CLUT);
    rp = r.rastport(lut);
    r.write_pixel(rp, 0, 0, 0xFFFFFFFF);
    CHECK_EQ(r.read_pixel(rp, 0, 0), 2u);
}

void rect_fill_takes_a_colour() {
    P96Rig r;
    const u32 bitmap = r.alloc(6, 5, 32, 0, 0, RGBFB_A8R8G8B8);
    u32 rp = r.rastport(bitmap);
    r.rect_fill(rp, 1, 1, 3, 9, 0x11223344);
    CHECK_EQ(r.value(bitmap, 1, 1), 0x11223344u);
    CHECK_EQ(r.value(bitmap, 3, 4), 0x11223344u);
    CHECK_EQ(r.value(bitmap, 0, 1), 0u);
    CHECK_EQ(r.value(bitmap, 4, 1), 0u);
    CHECK_EQ(r.value(bitmap, 1, 0), 0u);
    r.rect_fill(rp, 5, 0, 4, 0, 0xFFFFFFFF);
    CHECK_EQ(r.value(bitmap, 5, 0), 0u);
    const u32 planar = r.planar(16, 4, 2);
    rp = r.rastport(planar);
    r.rect_fill(rp, 2, 0, 5, 1, 0x00FFFFFF);
    CHECK_EQ(r.pen(rp, 5, 1), 2u);
    CHECK_EQ(r.pen(rp, 6, 1), 0u);
}

// A window's layer moves and clips what is drawn through its RastPort.
void drawing_stays_inside_a_window() {
    P96Rig r;
    const u32 screen = r.with_tags(lvo::p96OpenScreenTagList,
                                   {{P96SA_DisplayID, k1280x800x24}, {0, 0}});
    CHECK(screen != 0);
    r.cpu().a[0] = 0;
    r.cpu().a[1] = r.tags(kTagsAt, {{ndk::WA_CustomScreen, screen},
                                    {ndk::WA_Left, 40},
                                    {ndk::WA_Top, 30},
                                    {ndk::WA_Width, 100},
                                    {ndk::WA_Height, 50},
                                    {ndk::WA_Borderless, 1},
                                    {0, 0}});
    const u32 window = r.result(Base::Intuition, hombre::intuition_lvo::OpenWindowTagList);
    CHECK(window != 0);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    r.refreshes.clear();
    r.rect_fill(rp, 90, 40, 2000, 2000, 0xFF102030);
    CHECK_EQ(r.read_pixel(rp, 99, 49), 0xFF102030u);
    CHECK_EQ(r.read_pixel(rp, 100, 49), kAllOnes);
    CHECK(!r.refreshes.empty());
    // Locked, the window's bitmap is the screen's: its first pixel lies at
    // the window's place.
    r.cpu().a[0] = r.get32(rp + ndk::rp_BitMap);
    r.cpu().a[1] = kInfo;
    r.cpu().d[0] = RenderInfo_SIZEOF;
    const u32 held = r.p96_call(lvo::p96LockBitMap);
    CHECK(held != 0);
    const u32 at = r.get32(kInfo + gri_Memory) + (30 + 40) * r.get16(kInfo + gri_BytesPerRow) +
                   (40 + 90) * 4;
    CHECK_EQ(r.get32(at), 0xFF102030u);
    r.cpu().a[0] = r.get32(rp + ndk::rp_BitMap);
    r.cpu().d[0] = held;
    r.p96_call(lvo::p96UnlockBitMap);
}

void true_color_data() {
    P96Rig r;
    const auto info = [&](u32 distance, u32 row, u32 red, u32 green, u32 blue) {
        r.put32(kInfo + tci_PixelDistance, distance);
        r.put32(kInfo + tci_BytesPerRow, row);
        r.put32(kInfo + tci_RedData, red);
        r.put32(kInfo + tci_GreenData, green);
        r.put32(kInfo + tci_BlueData, blue);
    };
    // Components apart from each other.
    const u32 argb = r.alloc(3, 2, 32, 0, 0, RGBFB_A8R8G8B8);
    for (u32 i = 0; i < 6; ++i) {
        r.put8(kArray + i, 0x10 + i);
        r.put8(kArray + 0x100 + i, 0x20 + i);
        r.put8(kArray + 0x200 + i, 0x30 + i);
    }
    info(1, 3, kArray, kArray + 0x100, kArray + 0x200);
    r.pixels(lvo::p96WriteTrueColorData, 1, 1, r.rastport(argb), 0, 0, 2, 1);
    CHECK_EQ(r.value(argb, 0, 0), 0xFF142434u);
    CHECK_EQ(r.value(argb, 1, 0), 0xFF152535u);
    // Side by side, read back.
    info(3, 9, kArray, kArray + 1, kArray + 2);
    r.pixels(lvo::p96ReadTrueColorData, 0, 1, kRp, 1, 0, 1, 1);
    CHECK_EQ(r.get8(kArray + 9), 0x15u);
    CHECK_EQ(r.get8(kArray + 10), 0x25u);
    CHECK_EQ(r.get8(kArray + 11), 0x35u);
    // A 16-bit bitmap has five, six and five bits, at the low end.
    const u32 rgb16 = r.alloc(2, 1, 16, 0, 0, RGBFB_R5G6B5);
    r.put8(kArray, 0x1F);
    r.put8(kArray + 1, 0x10);
    r.put8(kArray + 2, 0x01);
    r.pixels(lvo::p96WriteTrueColorData, 0, 0, r.rastport(rgb16), 0, 0, 1, 1);
    CHECK_EQ(r.value(rgb16, 0, 0), 0xFA01u);
    r.pixels(lvo::p96ReadTrueColorData, 1, 0, kRp, 0, 0, 1, 1);
    CHECK_EQ(r.get8(kArray + 3), 0x1Fu);
    CHECK_EQ(r.get8(kArray + 4), 0x10u);
    CHECK_EQ(r.get8(kArray + 5), 0x01u);
    // Nothing on a bitmap of pens.
    const u32 lut = r.alloc(2, 1, 8, 0, 0, RGBFB_CLUT);
    r.pixels(lvo::p96WriteTrueColorData, 0, 0, r.rastport(lut), 0, 0, 1, 1);
    CHECK_EQ(r.value(lut, 0, 0), 0u);
}

void transparent_blit_leaves_a_pen_out() {
    P96Rig r;
    const auto blit = [&](u32 source, i32 x, i32 y, u32 rp, i32 dx, i32 dy, u32 width,
                          u32 height, u32 pen) {
        r.cpu().a[0] = source;
        r.cpu().a[1] = rp;
        r.cpu().d[0] = static_cast<u32>(x);
        r.cpu().d[1] = static_cast<u32>(y);
        r.cpu().d[2] = static_cast<u32>(dx);
        r.cpu().d[3] = static_cast<u32>(dy);
        r.cpu().d[4] = width;
        r.cpu().d[5] = height;
        r.cpu().d[6] = pen;
        return r.p96_call(lvo::p96BltBitMapTransparentRastPort);
    };
    const u32 lut = r.alloc(4, 1, 8, 0, 0, RGBFB_CLUT);
    r.put32(kArray, 0x01020103);
    r.render_info(kArray, 4, RGBFB_CLUT);
    r.pixels(lvo::p96WritePixelArray, 0, 0, r.rastport(lut), 0, 0, 4, 1);
    const u32 argb = r.alloc(8, 1, 32, 0, 0, RGBFB_A8R8G8B8);
    u32 rp = r.rastport(argb);
    r.rect_fill(rp, 0, 0, 7, 0, 0xFF010101);
    CHECK_EQ(blit(lut, 0, 0, rp, 2, 0, 4, 1, 1), 1u);
    CHECK_EQ(r.value(argb, 2, 0), 0xFF010101u);
    CHECK_EQ(r.value(argb, 3, 0), 0xFFFFFFFFu);
    CHECK_EQ(r.value(argb, 4, 0), 0xFF010101u);
    CHECK_EQ(r.value(argb, 5, 0), 0xFF6688BBu);
    // The pen's colour is the clear one of a source with colours, and a blit
    // over itself takes the pixels as they were.
    CHECK_EQ(blit(argb, 2, 0, rp, 3, 0, 4, 1, 2), 1u);
    CHECK_EQ(r.value(argb, 3, 0), 0xFF010101u);
    CHECK_EQ(r.value(argb, 4, 0), 0xFF010101u);
    CHECK_EQ(r.value(argb, 5, 0), 0xFF010101u);
    CHECK_EQ(r.value(argb, 6, 0), 0xFF6688BBu);
    CHECK_EQ(blit(0, 0, 0, rp, 0, 0, 1, 1, 0), 0u);
}

void encode_color_in_every_format() {
    P96Rig r;
    constexpr u32 kColour = 0x7FFF4108;
    CHECK_EQ(r.encode_color(RGBFB_R8G8B8, kColour), 0xFF4108u);
    CHECK_EQ(r.encode_color(RGBFB_B8G8R8, kColour), 0x0841FFu);
    CHECK_EQ(r.encode_color(RGBFB_A8R8G8B8, kColour), 0x7FFF4108u);
    CHECK_EQ(r.encode_color(RGBFB_A8B8G8R8, kColour), 0x7F0841FFu);
    CHECK_EQ(r.encode_color(RGBFB_R8G8B8A8, kColour), 0xFF41087Fu);
    CHECK_EQ(r.encode_color(RGBFB_B8G8R8A8, kColour), 0x0841FF7Fu);
    CHECK_EQ(r.encode_color(RGBFB_R5G6B5, kColour), 0xFA01u);
    CHECK_EQ(r.encode_color(RGBFB_R5G6B5PC, kColour), 0x01FAu);
    CHECK_EQ(r.encode_color(RGBFB_R5G5B5, kColour), 0x7D01u);
    CHECK_EQ(r.encode_color(RGBFB_R5G5B5PC, kColour), 0x017Du);
    CHECK_EQ(r.encode_color(RGBFB_B5G6R5PC, kColour), 0x1F0Au);
    CHECK_EQ(r.encode_color(RGBFB_B5G5R5PC, kColour), 0x1F05u);
    CHECK_EQ(r.encode_color(RGBFB_CLUT, 7), 7u);
    CHECK_EQ(r.encode_color(20, kColour), 0u);
}

void there_is_one_board() {
    P96Rig r;
    CHECK_EQ(r.with_tags(lvo::p96GetRTGDataTagList,
                         {{P96RD_NumberOfBoards, kValues}, {0x80001234, kValues + 4}, {0, 0}}),
             1u);
    CHECK_EQ(r.get32(kValues), 1u);
    r.cpu().d[0] = 0;
    CHECK_EQ(r.with_tags(lvo::p96GetBoardDataTagList, {{P96BD_BoardName, kValues},
                                                       {P96BD_ChipName, kValues + 4},
                                                       {P96BD_TotalMemory, kValues + 8},
                                                       {P96BD_FreeMemory, kValues + 12},
                                                       {P96BD_LargestFreeMemory, kValues + 16},
                                                       {P96BD_MonitorSwitch, kValues + 20},
                                                       {P96BD_RGBFormats, kValues + 24},
                                                       {P96BD_MemoryClock, kValues + 28},
                                                       {0, 0}}),
             8u);
    CHECK(r.read_str(r.get32(kValues)) == "Hombre");
    CHECK(r.get32(kValues + 8) >= r.get32(kValues + 12));
    CHECK(r.get32(kValues + 12) >= r.get32(kValues + 16));
    CHECK(r.get32(kValues + 16) > 0);
    CHECK_EQ(r.get32(kValues + 20), 1u);
    CHECK_EQ(r.get32(kValues + 24), kBitmapFormats);
    r.cpu().d[0] = 1;
    CHECK_EQ(r.with_tags(lvo::p96GetBoardDataTagList, {{P96BD_BoardName, kValues}, {0, 0}}),
             kAllOnes);

    // With video memory, the board's is that.
    r.graphics.set_video_memory(hombre::gfx::VideoMemory{
        nullptr, nullptr, nullptr, nullptr,
        [](void*) { return hombre::gfx::VideoMemoryUsage{0x1000000, 4096, 1024, 512}; }});
    r.cpu().d[0] = 0;
    CHECK_EQ(r.with_tags(lvo::p96GetBoardDataTagList, {{P96BD_TotalMemory, kValues},
                                                       {P96BD_FreeMemory, kValues + 4},
                                                       {P96BD_LargestFreeMemory, kValues + 8},
                                                       {0, 0}}),
             3u);
    CHECK_EQ(r.get32(kValues), 4096u);
    CHECK_EQ(r.get32(kValues + 4), 1024u);
    CHECK_EQ(r.get32(kValues + 8), 512u);
    r.graphics.set_video_memory({});
}

void stubs_fail_as_described() {
    P96Rig r;
    CHECK_EQ(r.with_tags(lvo::p96RequestModeIDTagList, {{0, 0}}), INVALID_ID);
    r.put32(kValues, 0);
    CHECK_EQ(r.with_tags(lvo::p96PIP_OpenTagList, {{P96PIP_ErrorCode, kValues}, {0, 0}}), 0u);
    CHECK_EQ(r.get32(kValues), PIPERR_NOTAVAILABLE);
    CHECK_EQ(r.with_tags(lvo::p96PIP_Close, {{0, 0}}), 0u);
    CHECK_EQ(r.with_tags(lvo::p96PIP_SetTagList, {{0, 0}}), 0u);
    CHECK_EQ(r.with_tags(lvo::p96PIP_GetTagList, {{0, 0}}), 0u);
}

// A layer over the whole bitmap whose region is [1, 2] and [5, 5] of rows 0
// and 1.
void clip_to_region(P96Rig& r, u32 rp, u32 width, u32 height) {
    constexpr u32 kLayer = kData + 0x3000;
    constexpr u32 kRect = kData + 0x3200;
    for (u32 i = 0; i < 0x100; i += 4) {
        r.put32(kLayer + i, 0);
    }
    const u32 region = r.result(Base::Graphics, gfx_lvo::NewRegion);
    CHECK(region != 0);
    for (const u32 span : {0x00010002u, 0x00050005u}) {
        r.put16(kRect, span >> 16);
        r.put16(kRect + 2, 0);
        r.put16(kRect + 4, span & 0xFFFF);
        r.put16(kRect + 6, 1);
        r.cpu().a[0] = region;
        r.cpu().a[1] = kRect;
        CHECK(r.result(Base::Graphics, gfx_lvo::OrRectRegion) != 0);
    }
    r.put16(kLayer + ndk::ly_MaxX, width - 1);
    r.put16(kLayer + ndk::ly_MaxY, height - 1);
    r.put32(kLayer + ndk::ly_ClipRegion, region);
    r.put32(rp + ndk::rp_Layer, kLayer);
}

void a_region_clips_every_operation() {
    P96Rig r;
    const u32 bitmap = r.alloc(8, 3, 16, 0, 0, RGBFB_R5G6B5);
    const u32 rp = r.rastport(bitmap);
    clip_to_region(r, rp, 8, 3);
    const auto row = [&](u32 y) {
        u32 set = 0;
        for (u32 x = 0; x < 8; ++x) {
            set = set << 1 | (r.value(bitmap, x, y) != 0 ? 1 : 0);
        }
        return set;
    };
    r.rect_fill(rp, 0, 0, 7, 2, 0xFFFFFFFF);
    CHECK_EQ(row(0), 0x64u);
    CHECK_EQ(row(1), 0x64u);
    CHECK_EQ(row(2), 0u);
    CHECK_EQ(r.read_pixel(rp, 5, 0), kAllOnes);
    CHECK_EQ(r.read_pixel(rp, 3, 0), kAllOnes);  // no pixel to read
    for (u32 i = 0; i < 48; i += 2) {
        r.put16(kArray + i, 0x1000 + i);
    }
    r.render_info(kArray, 16, RGBFB_R5G6B5);
    r.pixels(lvo::p96WritePixelArray, 0, 0, rp, 0, 0, 8, 3);
    CHECK_EQ(row(0), 0x64u);
    CHECK_EQ(r.value(bitmap, 5, 1), 0x1000u + 16 + 10);
    for (u32 i = 0; i < 48; i += 2) {
        r.put16(kArray + i, 0xEEEE);
    }
    r.pixels(lvo::p96ReadPixelArray, 0, 0, rp, 0, 0, 8, 3);
    CHECK_EQ(r.get16(kArray), 0xEEEEu);
    CHECK_EQ(r.get16(kArray + 2), 0x1002u);
    CHECK_EQ(r.get16(kArray + 6), 0xEEEEu);
    CHECK_EQ(r.get16(kArray + 10), 0x100Au);
}

// Planar bitmaps in memory, and their pens as opaque colours.
void planar_bitmaps() {
    P96Rig r;
    const u32 planar = r.planar(32, 8, 3);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_BYTESPERROW), r.get16(planar + ndk::bm_BytesPerRow));
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_MEMORY), r.get32(planar + ndk::bm_Planes));
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_BITSPERPIXEL), 3u);
    CHECK_EQ(r.bitmap_attr(planar, P96BMA_BYTESPERPIXEL), 0u);
    const u32 rp = r.rastport(planar);
    CHECK_EQ(r.write_pixel(rp, 1, 0, 0x006688BB), 0u);
    CHECK_EQ(r.read_pixel(rp, 1, 0), 3u);
    r.render_info(kArray, 4, RGBFB_A8R8G8B8);
    r.pixels(lvo::p96ReadPixelArray, 0, 0, rp, 1, 0, 1, 1);
    CHECK_EQ(r.get32(kArray), 0xFF6688BBu);
    // Its pens go through the bitmap's palette, all but the one left out.
    const u32 argb = r.alloc(4, 1, 32, 0, 0, RGBFB_A8R8G8B8);
    const u32 to = r.rastport(argb);
    r.cpu().a[0] = planar;
    r.cpu().a[1] = to;
    for (u32 i = 0; i < 4; ++i) {
        r.cpu().d[i] = 0;
    }
    r.cpu().d[4] = 4;
    r.cpu().d[5] = 1;
    r.cpu().d[6] = 0;
    CHECK_EQ(r.p96_call(lvo::p96BltBitMapTransparentRastPort), 1u);
    CHECK_EQ(r.value(argb, 0, 0), 0u);
    CHECK_EQ(r.value(argb, 1, 0), 0xFF6688BBu);
}

// The mode nearest to a size none holds.
void best_mode_is_the_nearest() {
    P96Rig r;
    CHECK_EQ(r.with_tags(lvo::p96BestModeIDTagList, {{P96BIDTAG_NominalWidth, 900},
                                                     {P96BIDTAG_NominalHeight, 3000},
                                                     {P96BIDTAG_Depth, 24},
                                                     {0, 0}}),
             modes::hombre_id(1, 2));
    CHECK_EQ(r.mode_attr(k1280x800any, P96IDA_ISP96), 1u);
    CHECK_EQ(r.mode_attr(k1280x800any, P96IDA_DEPTH), 32u);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_DEPTH), 8u);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_BITSPERPIXEL), 8u);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_STDBYTESPERROW), 80u);
    CHECK_EQ(r.mode_attr(modes::kHires, P96IDA_BOARDNUMBER), kAllOnes);
}

constexpr void (*kTests[])() = {
    it_is_made_when_opened_and_looked_for_on_disk_first,
    alloc_bitmap_takes_the_format_asked_for,
    alloc_bitmap_follows_a_friend,
    bitmap_attributes,
    lock_gives_a_render_info,
    best_mode_fits_size_depth_and_formats,
    mode_list_has_the_modes_asked_for,
    mode_attributes,
    screens_open_in_the_format_asked_for,
    write_pixel_array_copies_the_same_format,
    write_pixel_array_converts_formats,
    write_pixel_array_writes_pens,
    write_pixel_array_clips,
    pixel_arrays_reach_past_4096_rows,
    read_pixel_array_gives_the_format_asked_for,
    single_pixels,
    rect_fill_takes_a_colour,
    drawing_stays_inside_a_window,
    true_color_data,
    transparent_blit_leaves_a_pen_out,
    encode_color_in_every_format,
    a_region_clips_every_operation,
    planar_bitmaps,
    best_mode_is_the_nearest,
    there_is_one_board,
    stubs_fail_as_described,
};

}

int main() {
    for (const auto test : kTests) {
        test();
    }
    return check::finish("test_picasso96");
}
