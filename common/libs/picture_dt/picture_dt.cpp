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

#include "picture_dt_internal.hpp"

#include "../tags.hpp"

namespace hombre {

using namespace picture_dt_detail;

namespace {

// Attributes (datatypes/datatypesclass.h, datatypes/pictureclass.h).
constexpr u32 DTA_VisibleVert = DTA_Dummy + 12;
constexpr u32 DTA_TotalVert = DTA_Dummy + 13;
constexpr u32 DTA_VisibleHoriz = DTA_Dummy + 16;
constexpr u32 DTA_TotalHoriz = DTA_Dummy + 17;
constexpr u32 DTA_Methods = DTA_Dummy + 24;

constexpr u32 PDTA_ModeID = DTA_Dummy + 200;
constexpr u32 PDTA_BitMapHeader = DTA_Dummy + 201;
constexpr u32 PDTA_BitMap = DTA_Dummy + 202;
constexpr u32 PDTA_ColorRegisters = DTA_Dummy + 203;
constexpr u32 PDTA_CRegs = DTA_Dummy + 204;
constexpr u32 PDTA_GRegs = DTA_Dummy + 205;
constexpr u32 PDTA_ColorTable = DTA_Dummy + 206;
constexpr u32 PDTA_ColorTable2 = DTA_Dummy + 207;
constexpr u32 PDTA_Allocated = DTA_Dummy + 208;
constexpr u32 PDTA_NumColors = DTA_Dummy + 209;
constexpr u32 PDTA_NumAlloc = DTA_Dummy + 210;
constexpr u32 PDTA_Remap = DTA_Dummy + 211;
constexpr u32 PDTA_Screen = DTA_Dummy + 212;
constexpr u32 PDTA_FreeSourceBitMap = DTA_Dummy + 213;
constexpr u32 PDTA_Grab = DTA_Dummy + 214;
constexpr u32 PDTA_DestBitMap = DTA_Dummy + 215;
constexpr u32 PDTA_ClassBitMap = DTA_Dummy + 216;
constexpr u32 PDTA_NumSparse = DTA_Dummy + 217;
constexpr u32 PDTA_SparseTable = DTA_Dummy + 218;
constexpr u32 PDTA_SourceMode = DTA_Dummy + 250;
constexpr u32 PDTA_DestMode = DTA_Dummy + 251;
constexpr u32 PDTA_UseFriendBitMap = DTA_Dummy + 255;
constexpr u32 PDTA_AlphaChannel = DTA_Dummy + 256;
constexpr u32 PDTA_MaskPlane = DTA_Dummy + 258;
constexpr u32 PDTA_ObtainPixelBuffer = DTA_Dummy + 260;
constexpr u32 PDTA_SubClassRendersAll = DTA_Dummy + 261;

// The interface modes of PDTA_SourceMode and PDTA_DestMode, and the formats
// and masking kinds of the V43 pixel array messages.
constexpr u32 PMODE_V42 = 0;

// Methods.
constexpr u32 DTM_FRAMEBOX = 0x601;
constexpr u32 DTM_PROCLAYOUT = 0x602;
constexpr u32 DTM_ASYNCLAYOUT = 0x603;
constexpr u32 DTM_SELECT = 0x605;
constexpr u32 DTM_CLEARSELECTED = 0x606;
constexpr u32 DTM_COPY = 0x607;
constexpr u32 DTM_WRITE = 0x650;
constexpr u32 PDTM_WRITEPIXELARRAY = 0x660;
constexpr u32 PDTM_READPIXELARRAY = 0x661;

// The stipple a selection is marked with: four rows, a pixel in four.
constexpr u16 kStipple[] = {0x4444, 0x1111, 0x4444, 0x1111};

// struct DTSpecialInfo, which datatypesclass keeps for every object.
constexpr u32 si_VertUnit = 66;
constexpr u32 si_HorizUnit = 86;

// struct FrameInfo.
constexpr u32 fri_PropertyFlags = 0;
constexpr u32 fri_Resolution = 4;
constexpr u32 fri_RedBits = 8;
constexpr u32 fri_Width = 12;
constexpr u32 fri_Height = 16;
constexpr u32 fri_Depth = 20;

// struct DisplayInfo and struct DimensionInfo (graphics/displayinfo.h).
constexpr u32 DTAG_DISP = 0x80000000;
constexpr u32 DTAG_DIMS = 0x80001000;
constexpr u32 dis_NotAvailable = 16;
constexpr u32 dis_PropertyFlags = 18;
constexpr u32 dis_Resolution = 22;
constexpr u32 dis_RedBits = 40;
constexpr u32 DisplayInfo_SIZEOF = 56;
constexpr u32 dim_MaxDepth = 16;
constexpr u32 DimensionInfo_SIZEOF = 88;
constexpr u32 BIDTAG_DIPFMustHave = 0x80000001;
constexpr u32 BIDTAG_NominalWidth = 0x80000004;
constexpr u32 BIDTAG_NominalHeight = 0x80000005;
constexpr u32 BIDTAG_DesiredWidth = 0x80000006;
constexpr u32 BIDTAG_DesiredHeight = 0x80000007;
constexpr u32 BIDTAG_Depth = 0x80000008;
constexpr u32 BIDTAG_SourceID = 0x8000000A;
constexpr u32 DIPF_IS_HAM = 0x8;
constexpr u32 DIPF_IS_EXTRAHALFBRITE = 0x1000;
constexpr u32 kHalfBriteMode = 0x80;

// The instance data, in guest memory after datatypesclass's.
constexpr u32 kGrab = 24;
// One block of exec's memory for all colour tables, and its size.
constexpr u32 kColoursBytes = 48;
// From 96 on: the V43 interface's source and destination modes, the friend
// bitmap choice, the mask plane and the chunky source buffer.
constexpr u32 kDestMode = 100;
constexpr u32 kPixelBytes = 132;
constexpr u32 kInstBytes = 160;

constexpr char kIdString[] = "picture.datatype 60.0 (Hombre)\r\n";

// datatypes.library's DoAsyncLayout(object A0, gpLayout A1).
constexpr u32 kDoAsyncLayout = 84;

// The methods DTA_Methods lists, ~0 last.
constexpr u32 kMethods[] = {
    OM_NEW, OM_GET, OM_SET, OM_UPDATE, OM_DISPOSE,
    GM_LAYOUT, GM_HITTEST, GM_GOACTIVE, GM_HANDLEINPUT, GM_RENDER,
    DTM_FRAMEBOX, DTM_SELECT, DTM_CLEARSELECTED, DTM_COPY, DTM_WRITE,
    PDTM_WRITEPIXELARRAY, PDTM_READPIXELARRAY, 0xFFFFFFFF,
};

// GetBitMapAttr's attributes, the draw modes and the blit's copy minterm.
constexpr u32 BMA_HEIGHT = 0;
constexpr u32 BMA_DEPTH = 4;
constexpr u32 BMA_WIDTH = 8;

// The pixels x0 to x0 + count - 1 of row y as colour indexes.
bool read_indexes(Bus& b, const Planar& src, u32 y, u32 x0, u32 count, u8* out) {
    for (u32 i = 0; i < count; ++i) {
        out[i] = 0;
    }
    const u32 first = x0 >> 3;
    const u32 last = (x0 + count - 1) >> 3;
    for (u32 p = 0; p < src.depth; ++p) {
        const u8* row = b.bytes_at(src.planes[p] + y * src.bytes_per_row + first,
                                   last - first + 1);
        if (row == nullptr) {
            return false;
        }
        for (u32 i = 0; i < count; ++i) {
            const u32 x = x0 + i;
            out[i] |= static_cast<u8>(((row[(x >> 3) - first] >> (7 - (x & 7))) & 1) << p);
        }
    }
    return true;
}

}

// The chunky buffer a V43 write made is the source while it exists;
// otherwise the bitmap a subclass handed over, when it is planar.
Source PictureDataType::Ops::load_source() {
    Source source;
    const u32 pixels = get(kPixelData);
    if (pixels != 0) {
        source.pixels = pixels;
        source.width = get(kPixelWidth);
        source.height = get(kPixelHeight);
        source.depth = get(kPixelDepth);
        source.kind = source.depth <= 8 ? SourceKind::Indexed : SourceKind::Argb;
        return source;
    }
    const u32 bitmap = get(kSource);
    if (bitmap != 0 && p.graphics_->deep(bitmap) == nullptr &&
        load_planar(b, bitmap, source.planar)) {
        source.kind = SourceKind::Planar;
        source.bitmap = bitmap;
        source.width = source.planar.bytes_per_row * 8;
        source.height = source.planar.rows;
        source.depth = source.planar.depth;
    }
    return source;
}

// Whether the source is still the one src describes: the same buffer
// or bitmap, of the same size. Another task may have replaced or freed
// it while this one let others run.
bool PictureDataType::Ops::same_source(const Source& src) {
    const Source now = load_source();
    if (now.kind != src.kind || now.pixels != src.pixels || now.bitmap != src.bitmap ||
        now.width != src.width || now.height != src.height || now.depth != src.depth) {
        return false;
    }
    for (u32 plane = 0; plane < now.planar.depth; ++plane) {
        if (now.planar.planes[plane] != src.planar.planes[plane]) {
            return false;
        }
    }
    return true;
}

u32 PictureDataType::Ops::exec(u32 lvo, u32 a0) {
    LibraryCall args;
    args.a[0] = a0;
    return call(p.exec_->exec_base(), lvo, args);
}

// GetAttr on the object as its own class answers it; 0 if it does not.
u32 PictureDataType::Ops::attr(u32 id) {
    Scratch storage(*p.exec_, 4);
    if (storage.at() == 0) {
        return 0;
    }
    return boopsi().get_attr(id, object, storage.at()) != 0 ? b.r32(storage.at()) : 0;
}

// GM_RENDER to the object, as DoMethod sends it, through the RastPort of
// the GadgetInfo.
void PictureDataType::Ops::render(u32 ginfo, u32 redraw) {
    if (ginfo == 0) {
        return;
    }
    LibraryCall args;
    args.a[0] = ginfo;
    const u32 rp = intuition(intuition_lvo::ObtainGIRPort, args);
    if (rp == 0) {
        return;
    }
    if (!stopped()) {
        const u32 msg[] = {GM_RENDER, ginfo, rp, redraw};
        boopsi().send(boopsi().class_of(object), object, msg, 4);
    }
    LibraryCall release;
    release.a[0] = rp;
    intuition(intuition_lvo::ReleaseGIRPort, release);
}

void PictureDataType::Ops::free_bitmap(u32 bitmap) {
    if (bitmap == 0) {
        return;
    }
    LibraryCall args;
    args.a[0] = bitmap;
    gfx(graphics_lvo::FreeBitMap, args);
}

// Gives back the pens of the last remap, the destination it made and
// the mask that goes with it.
void PictureDataType::Ops::release_remap() {
    release_pens();
    const u32 mask = get(kMaskPlane);
    if (mask != 0) {
        p.exec_->free_mem(mask, get(kMaskBytes));
    }
    put(kMaskPlane, 0);
    put(kMaskBytes, 0);
    const u32 dest = get(kDest);
    if (dest != 0 && (flags() & kAlias) == 0) {
        wait_blit();
        free_bitmap(dest);
    }
    put(kDest, 0);
    put(kFlags, flags() & ~kAlias);
}

// The colour tables for count colours, all in one block: ColorRegisters
// (3 bytes a colour), CRegs and GRegs (3 longs), ColorTable,
// ColorTable2 and the allocated pens (a byte).
void PictureDataType::Ops::make_colour_tables(u32 count) {
    release_pens();
    // New tables hold no grey ramp, whatever the old ones did.
    put(kFlags, flags() & ~kGrey);
    const u32 old = get(kColours);
    if (old != 0) {
        p.exec_->free_mem(old, get(kColoursBytes));
    }
    const u32 registers = (count * 3 + 3) & ~3u;
    const u32 bytes = registers + count * 24 + ((count + 3) & ~3u) * 3;
    const u32 block = count != 0 ? p.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    const u32 bytes_table = (count + 3) & ~3u;
    put(kColours, block);
    put(kColoursBytes, block != 0 ? bytes : 0);
    put(kCRegs, block != 0 ? block + registers : 0);
    put(kGRegs, block != 0 ? block + registers + count * 12 : 0);
    put(kColorTable, block != 0 ? block + registers + count * 24 : 0);
    put(kColorTable2, block != 0 ? block + registers + count * 24 + bytes_table : 0);
    put(kAllocated, block != 0 ? block + registers + count * 24 + bytes_table * 2 : 0);
    if (block == 0 && count != 0) {
        LogLine().text("picture.datatype: no memory for ").dec(count).text(" colours").send();
    }
}

// The pens go back before the list that names them does.
void PictureDataType::Ops::release_pens() {
    const u32 count = b.r16(data + kNumAlloc);
    const u32 list = get(kAllocated);
    const u32 map = get(kColorMap);
    for (u32 i = count; i > 0 && list != 0 && map != 0; --i) {
        LibraryCall args;
        args.a[0] = map;
        args.d[0] = b.r8(list + i - 1);
        gfx(graphics_lvo::ReleasePen, args);
    }
    b.w16(data + kNumAlloc, 0);
}

// The chunky source buffer and what it was allocated with go; a mask
// belongs to the destination and is freed with it.
void PictureDataType::Ops::free_pixel_data() {
    const u32 block = get(kPixelData);
    if (block != 0) {
        p.exec_->free_mem(block, get(kPixelBytes));
    }
    put(kPixelData, 0);
    put(kPixelWidth, 0);
    put(kPixelHeight, 0);
    put(kPixelDepth, 0);
    put(kPixelBytes, 0);
    put(kFlags, flags() & ~kGrey);
}

// A first GREY8 write makes the indexed source's colours 256 greys.
void PictureDataType::Ops::make_grey_palette() {
    make_colour_tables(kMaxPens);
    b.w16(data + kNumColors, kMaxPens);
    const u32 registers = get(kColours);
    const u32 cregs = get(kCRegs);
    if (registers == 0 || cregs == 0) {
        return;
    }
    for (u32 i = 0; i < kMaxPens; ++i) {
        for (u32 k = 0; k < 3; ++k) {
            b.w8(registers + i * 3 + k, i);
        }
        for (u32 k = 0; k < 12; k += 4) {
            b.w32(cregs + i * 12 + k, i * 0x01010101u);
        }
    }
    const u32 info = frame_info();
    if (info != 0) {
        b.w32(info + fri_ColorMap, cregs);
    }
}

// The buffer a pixel array write fills, made from the header's size and
// depth the first time and again when those changed: a byte a pixel
// with colour tables up to eight planes, A, R, G, B deeper.
bool PictureDataType::Ops::ensure_pixel_buffer(u32 format) {
    const u32 width = header16(bmh_Width);
    const u32 height = header16(bmh_Height);
    const u32 depth = b.r8(data + kHeader + bmh_Depth);
    if (width == 0 || height == 0 || depth == 0) {
        return false;
    }
    const bool indexed = depth <= 8;
    if (indexed && format != PBPAFMT_LUT8 && format != PBPAFMT_GREY8) {
        return false;
    }
    const u32 bytes_per_pixel = indexed ? 1 : 4;
    const u64 bytes = u64{width} * height * bytes_per_pixel;
    if (bytes == 0 || bytes > 0xFFFFFFFFu) {
        return false;
    }
    if (get(kPixelData) != 0 && get(kPixelWidth) == width && get(kPixelHeight) == height &&
        get(kPixelDepth) == depth) {
        return true;
    }
    free_pixel_data();
    const u32 block = p.exec_->alloc_mem(static_cast<u32>(bytes), MEMF_PUBLIC | MEMF_CLEAR);
    if (block == 0) {
        return false;
    }
    put(kPixelData, block);
    put(kPixelWidth, width);
    put(kPixelHeight, height);
    put(kPixelDepth, depth);
    put(kPixelBytes, static_cast<u32>(bytes));
    if (indexed && b.r16(data + kNumColors) == 0) {
        make_colour_tables(kMaxPens);
        b.w16(data + kNumColors, kMaxPens);
        const u32 info = frame_info();
        if (info != 0) {
            b.w32(info + fri_ColorMap, get(kCRegs));
        }
    }
    source_changed();
    return b.ok();
}

void PictureDataType::Ops::load_colours(Colours& out) {
    const u32 count = b.r16(data + kNumColors);
    const u32 colours = get(kColours) == 0 ? 0 : count < kMaxPens ? count : kMaxPens;
    for (u32 i = 0; i < kMaxPens; ++i) {
        out.of[i] = i < colours ? creg(i) : Rgb{};
    }
    out.masking = masking();
    out.transparent = transparent();
}

// The colour indexes of count pixels of row y from x0 of a planar or
// indexed source.
bool PictureDataType::Ops::read_index_run(const Source& src, u32 y, u32 x0, u32 count, u8* out) {
    if (src.kind == SourceKind::Planar) {
        return read_indexes(b, src.planar, y, x0, count, out);
    }
    if (src.kind != SourceKind::Indexed) {
        return false;
    }
    const u64 from = u64{src.pixels} + u64{y} * src.width + x0;
    if (from + count > 0x100000000ull) {
        return false;
    }
    const u8* at = b.bytes_at(static_cast<u32>(from), count);
    if (at == nullptr) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        out[i] = at[i];
    }
    return true;
}

// count pixels of row y from x of the source, with the alpha the header
// gives them: the source's own on a true colour picture, none for the
// transparent index, opaque otherwise.
bool PictureDataType::Ops::read_pixels(const Source& src, u32 y, u32 x0, u32 count,
                                       const Colours& colours,
                                       Pixel* out) {
    if (src.kind == SourceKind::Argb) {
        const u64 from = u64{src.pixels} + (u64{y} * src.width + x0) * 4;
        if (from + u64{count} * 4 > 0x100000000ull) {
            return false;
        }
        const u8* at = b.bytes_at(static_cast<u32>(from), count * 4);
        if (at == nullptr) {
            return false;
        }
        for (u32 i = 0; i < count; ++i) {
            out[i].colour = Rgb{at[i * 4 + 1], at[i * 4 + 2], at[i * 4 + 3]};
            out[i].alpha = at[i * 4];
            out[i].index = 0;
        }
        return true;
    }
    u8 run[kRun];
    if (!read_index_run(src, y, x0, count, run)) {
        return false;
    }
    const bool keyed = colours.masking == mskHasTransparentColor;
    for (u32 i = 0; i < count; ++i) {
        const u32 index = run[i];
        const u8 alpha = keyed && index == colours.transparent ? u8{0} : u8{255};
        out[i] = Pixel{colours.of[index], alpha, run[i]};
    }
    return true;
}

// Whether a pixel of the rectangle x0, y0, width by height has an alpha
// below half; false when the source could not be read to the end.
bool PictureDataType::Ops::any_clear_alpha(const Source& src, u32 x0, u32 y0, u32 width, u32 height,
                                           bool& found) {
    found = false;
    for (u32 y = 0; y < height; ++y) {
        if (!pause(y, width, src)) {
            return false;
        }
        const u64 from = u64{src.pixels} + (u64{y0 + y} * src.width + x0) * 4;
        if (from + u64{width} * 4 > 0x100000000ull) {
            return false;
        }
        const u8* at = b.bytes_at(static_cast<u32>(from), width * 4);
        if (at == nullptr) {
            return false;
        }
        for (u32 i = 0; i < width; ++i) {
            if (at[i * 4] < 128) {
                found = true;
                return true;
            }
        }
    }
    return true;
}

// Whether a pixel of a true colour source has an alpha below opaque;
// false when the source could not be read to the end.
bool PictureDataType::Ops::any_translucent(const Source& src, bool& found) {
    found = false;
    Colours colours;
    load_colours(colours);
    Pixel run[kRun];
    for (u32 y = 0; y < src.height; ++y) {
        if (!pause(y, src.width, src)) {
            return false;
        }
        for (u32 x = 0; x < src.width; x += kRun) {
            const u32 count = src.width - x < kRun ? src.width - x : kRun;
            if (!read_pixels(src, y, x, count, colours, run)) {
                return false;
            }
            for (u32 i = 0; i < count; ++i) {
                if (run[i].alpha < 255) {
                    found = true;
                    return true;
                }
            }
        }
    }
    return true;
}

// What the display mode says of the picture's frame: its properties,
// resolution and colour bits, and at most its deepest depth. A mode the
// display database does not have is replaced by the best one there is
// for the picture.
void PictureDataType::Ops::mode_changed() {
    const u32 info = frame_info();
    Scratch disp(*p.exec_, DimensionInfo_SIZEOF);
    Scratch tags(*p.exec_, 8 * 8);
    if (info == 0 || disp.at() == 0 || tags.at() == 0 || stopped()) {
        return;
    }
    const auto display_info = [&](u32 id) {
        b.w16(disp.at() + dis_NotAvailable, 1);
        LibraryCall args;
        args.a[0] = 0;
        args.a[1] = disp.at();
        args.d[0] = DisplayInfo_SIZEOF;
        args.d[1] = DTAG_DISP;
        args.d[2] = id;
        return gfx(graphics_lvo::GetDisplayInfoData, args) != 0 &&
               b.r16(disp.at() + dis_NotAvailable) == 0;
    };
    u32 id = get(kModeId);
    if (!display_info(id)) {
        const u32 must = (id & kHamMode) != 0         ? DIPF_IS_HAM
                         : (id & kHalfBriteMode) != 0 ? DIPF_IS_EXTRAHALFBRITE
                                                      : 0;
        const u32 pairs[] = {BIDTAG_SourceID,      id,
                             BIDTAG_DIPFMustHave,  must,
                             BIDTAG_NominalWidth,  header16(bmh_PageWidth),
                             BIDTAG_NominalHeight, header16(bmh_PageHeight),
                             BIDTAG_DesiredWidth,  header16(bmh_Width),
                             BIDTAG_DesiredHeight, header16(bmh_Height),
                             BIDTAG_Depth,         b.r8(data + kHeader + bmh_Depth)};
        for (u32 i = 0; i < 14; ++i) {
            b.w32(tags.at() + i * 4, pairs[i]);
        }
        b.w32(tags.at() + 56, tags::kTagDone);
        LibraryCall args;
        args.a[0] = tags.at();
        const u32 best = gfx(graphics_lvo::BestModeIDA, args);
        if (stopped() || best == kInvalidId) {
            return;
        }
        id = best;
        put(kModeId, id);
        if (!display_info(id)) {
            return;
        }
    }
    const u32 property = b.r32(disp.at() + dis_PropertyFlags);
    const u32 resolution = b.r32(disp.at() + dis_Resolution);
    const u32 bits = b.r32(disp.at() + dis_RedBits) & 0xFFFFFF00;
    b.w32(info + fri_PropertyFlags, property);
    b.w32(info + fri_Resolution, resolution);
    b.w8(info + fri_RedBits, bits >> 24);
    b.w8(info + fri_RedBits + 1, bits >> 16);
    b.w8(info + fri_RedBits + 2, bits >> 8);
    LibraryCall args;
    args.a[1] = disp.at();
    args.d[0] = DimensionInfo_SIZEOF;
    args.d[1] = DTAG_DIMS;
    args.d[2] = id;
    if (gfx(graphics_lvo::GetDisplayInfoData, args) != 0) {
        const u32 deepest = b.r16(disp.at() + dim_MaxDepth);
        if (b.r32(info + fri_Depth) > deepest) {
            b.w32(info + fri_Depth, deepest);
        }
    }
}

// The frame's size and depth are the chunky buffer's, or the source
// bitmap's.
void PictureDataType::Ops::source_changed() {
    const u32 info = frame_info();
    if (info == 0 || stopped()) {
        return;
    }
    if (get(kPixelData) != 0) {
        b.w32(info + fri_Width, get(kPixelWidth));
        b.w32(info + fri_Height, get(kPixelHeight));
        b.w32(info + fri_Depth, b.r8(data + kHeader + bmh_Depth));
        return;
    }
    const u32 source = get(kSource);
    if (source == 0) {
        return;
    }
    const auto bitmap_attr = [&](u32 which) {
        LibraryCall args;
        args.a[0] = source;
        args.d[1] = which;
        return gfx(graphics_lvo::GetBitMapAttr, args);
    };
    b.w32(info + fri_Width, bitmap_attr(BMA_WIDTH));
    b.w32(info + fri_Height, bitmap_attr(BMA_HEIGHT));
    b.w32(info + fri_Depth, bitmap_attr(BMA_DEPTH));
}

// A bitmap the class owned and that PDTA_BitMap replaces is freed; a
// destination that was that bitmap itself goes with it.
void PictureDataType::Ops::replace_owned(u32 bitmap) {
    const u32 old = get(kOwnedSource);
    if (old == 0 || old == bitmap) {
        return;
    }
    if (get(kDest) == old) {
        put(kDest, 0);
        put(kFlags, flags() & ~kAlias);
    }
    wait_blit();
    free_bitmap(old);
    put(kOwnedSource, 0);
}

// The attributes of OM_NEW, OM_SET and OM_UPDATE: 1 when one that moves
// the view changed, so the picture is drawn again.
u32 PictureDataType::Ops::set_attrs(u32 list) {
    const u32 old_colours = b.r16(data + kNumColors);
    const u32 old_source = get(kSource);
    const u32 old_mode = get(kModeId);
    u32 changed = 0;
    u32 budget = tags::kMaxTagItems;
    for (u32 item = tags::next(b, list, budget); item != 0;
         item = tags::next(b, list, budget)) {
        const u32 tag = b.r32(item);
        const u32 value = b.r32(item + 4);
        switch (tag) {
        case DTA_VisibleVert:
        case DTA_TotalVert:
        case DTA_VisibleHoriz:
        case DTA_TotalHoriz:
            changed = 1;
            break;
        case PDTA_ModeID:
            put(kModeId, value);
            break;
        case PDTA_BitMap:
            replace_owned(value);
            put(kOwnedSource, value);
            put(kSource, value);
            break;
        case PDTA_ClassBitMap:
            put(kSource, value);
            break;
        case PDTA_NumColors:
            b.w16(data + kNumColors, value & 0xFFFF);
            break;
        case PDTA_Remap:
            put(kFlags, value != 0 ? flags() | kRemap : flags() & ~kRemap);
            break;
        case PDTA_Screen:
            put(kScreen, value);
            break;
        case PDTA_FreeSourceBitMap:
            put(kFlags, value != 0 ? flags() | kFreeSource : flags() & ~kFreeSource);
            break;
        case PDTA_Grab:
            if (value != 0) {
                put(kGrab, b.r32(value));
            }
            break;
        case PDTA_NumSparse:
            b.w16(data + kNumSparse, value & 0xFFFF);
            put(kFlags, value != 0 ? flags() | kSparse : flags() & ~kSparse);
            break;
        case PDTA_SparseTable:
            put(kSparseTable, value);
            break;
        case PDTA_SourceMode:
            put(kSourceMode, value);
            if (value != PMODE_V43) {
                free_pixel_data();
                source_changed();
            }
            break;
        case PDTA_DestMode:
            put(kDestMode, value);
            break;
        case PDTA_UseFriendBitMap:
            put(kUseFriend, value != 0 ? 1 : 0);
            break;
        // A subclass writing straight into the frame buffer, and one
        // that leaves it dirty, are not taken: the buffer is the
        // class's and starts cleared.
        case PDTA_ObtainPixelBuffer:
        case PDTA_SubClassRendersAll:
            break;
        case OBP_Precision:
            put(kPrecision, value);
            break;
        default:
            break;
        }
    }
    if (!b.ok()) {
        return 0;
    }
    const u32 colours = b.r16(data + kNumColors);
    if (colours != old_colours) {
        make_colour_tables(colours);
        const u32 info = frame_info();
        if (info != 0) {
            b.w32(info + fri_ColorMap, get(kCRegs));
        }
    }
    if (get(kSource) != old_source) {
        source_changed();
    }
    if (get(kModeId) != old_mode) {
        mode_changed();
    }
    return changed;
}

u32 PictureDataType::Ops::om_new(u32 msg) {
    const u32 made = p.intuition_->boopsi().call_super(cl, object, msg);
    if (made == 0 || stopped()) {
        return 0;
    }
    object = made;
    data = made + b.r16(p.class_ptr() + cl_InstOffset);
    put(kModeId, kInvalidId);
    put(kFlags, kRemap);
    put(kPrecision, 0);
    put(kSourceMode, PMODE_V42);
    put(kDestMode, PMODE_V42);
    put(kUseFriend, 1);
    put(kMaskPlane, 0);
    put(kMaskBytes, 0);
    put(kPixelData, 0);
    put(kPixelWidth, 0);
    put(kPixelHeight, 0);
    put(kPixelDepth, 0);
    put(kPixelBytes, 0);
    const u32 si = special_info();
    if (si != 0) {
        b.w32(si + si_HorizUnit, 1);
        b.w32(si + si_VertUnit, 1);
        b.w32(si + si_OTopHoriz, 0xFFFFFFFF);
        b.w32(si + si_OTopVert, 0xFFFFFFFF);
    }
    set_attrs(b.r32(msg + 4));
    return b.ok() ? made : 0;
}

u32 PictureDataType::Ops::om_dispose(u32 msg) {
    wait_blit();
    release_remap();
    const u32 block = get(kColours);
    if (block != 0) {
        p.exec_->free_mem(block, get(kColoursBytes));
        put(kColours, 0);
    }
    free_bitmap(get(kOwnedSource));
    put(kOwnedSource, 0);
    put(kSource, 0);
    free_pixel_data();
    return stopped() ? 0 : boopsi().pass_on(cl, object, msg);
}

u32 PictureDataType::Ops::om_set(u32 msg) {
    const u32 result = boopsi().call_super(cl, object, msg);
    if (stopped()) {
        return 0;
    }
    if (result + set_attrs(b.r32(msg + 4)) != 0 && !stopped()) {
        render(b.r32(msg + 8), GREDRAW_UPDATE);
    }
    return 0;
}

u32 PictureDataType::Ops::om_get(u32 msg) {
    const u32 id = b.r32(msg + 4);
    const u32 storage = b.r32(msg + 8);
    u32 value = 0;
    switch (id) {
    case DTA_Methods:
        value = p.methods_;
        break;
    case PDTA_ModeID:
        value = get(kModeId);
        break;
    case PDTA_BitMapHeader:
        value = data + kHeader;
        break;
    case PDTA_BitMap:
    case PDTA_DestBitMap:
    case PDTA_ClassBitMap:
        value = get(kDest);
        break;
    case PDTA_ColorRegisters:
        value = get(kColours);
        break;
    case PDTA_CRegs:
        value = get(kCRegs);
        break;
    case PDTA_GRegs:
        value = get(kGRegs);
        break;
    case PDTA_ColorTable:
        value = get(kColorTable);
        break;
    case PDTA_ColorTable2:
        value = get(kColorTable2);
        break;
    case PDTA_Allocated:
        value = get(kAllocated);
        break;
    case PDTA_NumColors:
        value = static_cast<u32>(static_cast<i32>(static_cast<i16>(b.r16(data + kNumColors))));
        break;
    case PDTA_NumAlloc:
        value = static_cast<u32>(static_cast<i32>(static_cast<i16>(b.r16(data + kNumAlloc))));
        break;
    case PDTA_Grab:
        value = data + kGrab;
        break;
    case PDTA_SourceMode:
        value = get(kSourceMode);
        break;
    case PDTA_DestMode:
        value = get(kDestMode);
        break;
    case PDTA_UseFriendBitMap:
        value = get(kUseFriend);
        break;
    case PDTA_MaskPlane:
        value = get(kMaskPlane);
        break;
    // While the source is there it answers; after it was freed, what
    // the first layout found does.
    case PDTA_AlphaChannel: {
        const SourceKind kind = load_source().kind;
        value = kind != SourceKind::None
                    ? (kind == SourceKind::Argb && masking() == mskHasAlpha ? 1 : 0)
                    : ((flags() & kAlphaSource) != 0 ? 1 : 0);
        break;
    }
    default:
        return boopsi().pass_on(cl, object, msg);
    }
    b.w32(storage, value);
    return b.ok() ? 1 : 0;
}

u32 PictureDataType::Ops::gm_layout(u32 msg) {
    const u32 ginfo = b.r32(msg + 4);
    notify_busy(ginfo);
    const u32 result = boopsi().call_super(cl, object, msg);
    if (stopped()) {
        return 0;
    }
    // datatypes.library's layout process needs the GadgetInfo; without
    // one the layout runs here.
    if (ginfo == 0) {
        return result + layout(msg);
    }
    LibraryCall args;
    args.a[0] = object;
    args.a[1] = msg;
    return result + call(p.datatypes_, kDoAsyncLayout, args);
}

u32 PictureDataType::Ops::proc_layout(u32 msg) {
    notify_busy(b.r32(msg + 4));
    const u32 result = boopsi().call_super(cl, object, msg);
    return stopped() ? 0 : result + layout(msg);
}

bool PictureDataType::init(Machine& m, Exec& exec, Graphics& graphics, Intuition& intuition) {
    machine_ = &m;
    exec_ = &exec;
    graphics_ = &graphics;
    intuition_ = &intuition;
    datatypes_ = 0;
    dos_ = 0;
    methods_ = 0;
    stipple_ = 0;
    return exec.add_library_provider(LibraryProvider{kLeaf, kHombreLibVersion, make_library, this,
                                                     kDir});
}

u32 PictureDataType::make_library(void* ctx) {
    PictureDataType& self = *static_cast<PictureDataType*>(ctx);
    return self.library_.make(*self.machine_, *self.exec_, kLeaf, kIdString, make_class, ctx);
}

// The class over datatypesclass, which datatypes.library makes when it is
// first opened; it stays open while the class lives.
u32 PictureDataType::make_class(void* ctx, u32) {
    PictureDataType& self = *static_cast<PictureDataType*>(ctx);
    Boopsi& boopsi = self.intuition_->boopsi();
    if (self.datatypes_ == 0) {
        self.datatypes_ = self.exec_->open_library("datatypes.library", 0);
    }
    const u32 super = boopsi.find_class_named("datatypesclass");
    if (super == 0) {
        LogLine().text("picture.datatype: no datatypesclass").send();
        self.exec_->close_library(self.datatypes_);
        self.datatypes_ = 0;
        return 0;
    }
    // The methods list and the stipple in one block, made once and kept.
    if (self.methods_ == 0) {
        const u32 block = self.exec_->alloc_mem(sizeof kMethods + sizeof kStipple, MEMF_PUBLIC);
        if (block == 0) {
            return 0;
        }
        Bus b(*self.machine_);
        for (u32 i = 0; i < sizeof kMethods / sizeof kMethods[0]; ++i) {
            b.w32(block + i * 4, kMethods[i]);
        }
        for (u32 i = 0; i < sizeof kStipple / sizeof kStipple[0]; ++i) {
            b.w16(block + sizeof kMethods + i * 2, kStipple[i]);
        }
        if (!b.ok()) {
            self.exec_->free_mem(block, sizeof kMethods + sizeof kStipple);
            return 0;
        }
        self.methods_ = block;
        self.stipple_ = block + sizeof kMethods;
    }
    return boopsi.make_native_class(kLeaf, super, kInstBytes, dispatch, ctx);
}

u32 PictureDataType::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    PictureDataType& self = *static_cast<PictureDataType*>(ctx);
    Ops ops(self, cl, object);
    const u32 method = ops.b.r32(msg);
    if (!ops.b.ok()) {
        return 0;
    }
    switch (method) {
    case OM_NEW:
        return ops.om_new(msg);
    case OM_DISPOSE:
        return ops.om_dispose(msg);
    case OM_SET:
    case OM_UPDATE:
        return ops.om_set(msg);
    case OM_GET:
        return ops.om_get(msg);
    case GM_LAYOUT:
        return ops.gm_layout(msg);
    case GM_RENDER:
        return ops.gm_render(msg);
    case DTM_FRAMEBOX:
        return ops.frame_box(msg);
    case DTM_PROCLAYOUT:
        return ops.proc_layout(msg);
    case DTM_ASYNCLAYOUT:
        return ops.layout(msg);
    case DTM_SELECT:
        return ops.select(msg, false);
    case DTM_CLEARSELECTED:
        return ops.select(msg, true);
    case DTM_COPY:
        return ops.copy(msg);
    case DTM_WRITE:
        return ops.write(msg);
    case PDTM_WRITEPIXELARRAY:
        return ops.write_pixel_array(msg);
    case PDTM_READPIXELARRAY:
        return ops.read_pixel_array(msg);
    default:
        return self.intuition_->boopsi().pass_on(cl, object, msg);
    }
}

}
