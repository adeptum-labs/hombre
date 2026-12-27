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

#include "diskfont_internal.hpp"

#include "../raster_text.hpp"

// Fonts made in memory: laying one out as the segment of a font file, and
// scaling a font to another height.

namespace hombre {

using namespace diskfont_detail;

namespace {

constexpr u32 kSegmentHead = 8;  // the size and the link before a segment's data
constexpr u64 kMaxFontBytes = 0x7FFFFFFF;

u32 be16(const u8* p) {
    return u32{p[0]} << 8 | p[1];
}

i32 signed16(const u8* p) {
    return static_cast<i16>(be16(p));
}

u32 word(i32 v) {
    return static_cast<u32>(v) & 0xFFFF;
}

i32 clamp16(i64 v) {
    return static_cast<i32>(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

}

// The font's fields and tables, with planes its bitmap in guest memory, null
// for a plane it has none for. False when it has no usable bitmap.
bool DiskFont::read_shape(u32 font, Shape& out, const u8* (&planes)[8]) {
    Bus b(*machine_);
    out.y_size = b.r16(font + ndk::tf_YSize);
    out.x_size = b.r16(font + ndk::tf_XSize);
    out.baseline = b.r16(font + ndk::tf_Baseline);
    out.bold_smear = b.r16(font + ndk::tf_BoldSmear);
    out.style = b.r8(font + ndk::tf_Style) & ~ndk::FSF_TAGGED;
    out.flags = b.r8(font + ndk::tf_Flags);
    out.lo_char = b.r8(font + ndk::tf_LoChar);
    out.hi_char = b.r8(font + ndk::tf_HiChar);
    out.modulo = b.r16(font + ndk::tf_Modulo);
    if (!b.ok() || out.y_size == 0 || out.modulo == 0 || out.hi_char < out.lo_char) {
        return false;
    }
    const u32 count = out.hi_char - out.lo_char + 2;
    const u32 space = b.r32(font + ndk::tf_CharSpace);
    const u32 kern = b.r32(font + ndk::tf_CharKern);
    const u8* locs = b.bytes_at(b.r32(font + ndk::tf_CharLoc), count * 4);
    const u8* spaces = space != 0 ? b.bytes_at(space, count * 2) : nullptr;
    const u8* kerns = kern != 0 ? b.bytes_at(kern, count * 2) : nullptr;
    if (!b.ok() || locs == nullptr) {
        return false;
    }
    out.has_space = spaces != nullptr;
    out.has_kern = kerns != nullptr;
    out.glyphs.resize(count);
    for (u32 i = 0; i < count; ++i) {
        Glyph& g = out.glyphs[i];
        g.offset = be16(locs + i * 4);
        g.width = be16(locs + i * 4 + 2);
        if (g.offset + g.width > out.modulo * 8) {
            g.width = 0;  // as Text draws it
        }
        g.space = spaces != nullptr ? signed16(spaces + i * 2) : 0;
        g.kern = kerns != nullptr ? signed16(kerns + i * 2) : 0;
    }
    const u32 bytes = out.modulo * out.y_size;
    out.planes = 1;
    out.present = 1;
    if (!out.colour()) {
        planes[0] = b.bytes_at(b.r32(font + ndk::tf_CharData), bytes);
        return planes[0] != nullptr;
    }
    out.colour_flags = b.r16(font + ctf_Flags);
    out.planes = b.r8(font + ctf_Depth);
    out.foreground = b.r8(font + ctf_FgColor);
    out.low = b.r8(font + ctf_Low);
    out.high = b.r8(font + ctf_High);
    out.plane_pick = b.r8(font + ctf_PlanePick);
    out.plane_on_off = b.r8(font + ctf_PlaneOnOff);
    if (!b.ok() || out.planes == 0 || out.planes > kMaxPlanes) {
        return false;
    }
    out.present = 0;
    for (u32 p = 0; p < out.planes; ++p) {
        const u32 plane = b.r32(font + ctf_CharData + p * 4);
        planes[p] = plane != 0 ? b.bytes_at(plane, bytes) : nullptr;
        out.present |= planes[p] != nullptr ? 1u << p : 0;
    }
    const u32 colours = b.r32(font + ctf_ColorFontColors);
    out.has_colours = colours != 0;
    if (colours != 0) {
        const u32 table = b.r32(colours + cfc_ColorTable);
        const u32 entries = b.r16(colours + cfc_Count);
        for (u32 i = 0; i < entries && b.ok(); ++i) {
            out.colours.push_back(static_cast<u16>(b.r16(table + i * 2)));
        }
    }
    return b.ok() && out.present != 0;
}

// Lays the font out in a block of its own: a segment that holds the
// DiskFontHeader, the tables, the tags and cleared planes for the caller to
// fill.
bool DiskFont::build(const Shape& shape, const char* name, const std::vector<Tag>& tags,
                     Built& out) {
    const u32 count = static_cast<u32>(shape.glyphs.size());
    const u64 plane_bytes = u64{shape.modulo} * shape.y_size;
    u64 bytes = kCodeBytes + dfh_TF + (shape.colour() ? ColorTextFont_SIZEOF
                                                      : ndk::TextFont_SIZEOF);
    const auto place = [&bytes](u64 size) {
        bytes = (bytes + 3) & ~u64{3};
        const u64 at = bytes;
        bytes += size;
        return static_cast<u32>(at);
    };
    const u32 locs = place(u64{count} * 4);
    const u32 spaces = shape.has_space ? place(u64{count} * 2) : 0;
    const u32 kerns = shape.has_kern ? place(u64{count} * 2) : 0;
    const u32 colours = shape.has_colours ? place(ColorFontColors_SIZEOF) : 0;
    const u32 table = shape.has_colours ? place(shape.colours.size() * 2) : 0;
    const u32 list = tags.empty() ? 0 : place((tags.size() + 1) * tags::kItemBytes);
    u32 planes[kMaxPlanes]{};
    for (u32 p = 0; p < shape.planes; ++p) {
        if ((shape.present >> p & 1) != 0) {
            planes[p] = place(plane_bytes);
        }
        if (bytes > kMaxFontBytes) {
            return false;
        }
    }
    bytes = (bytes + 3) & ~u64{3};
    GuestBlock block(*exec_);
    if (bytes + kSegmentHead > kMaxFontBytes ||
        !block.allocate(static_cast<u32>(bytes) + kSegmentHead)) {
        return false;
    }

    Bus b(*machine_);
    const u32 data = block.address() + kSegmentHead;
    const u32 header = data + kCodeBytes;
    const u32 font = header + dfh_TF;
    out.pointers.clear();
    const auto point = [&](u32 field, u32 offset) {
        b.w32(field, data + offset);
        out.pointers.push_back(field - data);
    };
    b.w32(block.address(), block.bytes());
    b.w32(data, kReturnCode);
    b.w8(header + ndk::LN_TYPE, 12);  // NT_FONT
    point(header + ndk::LN_NAME, kCodeBytes + dfh_Name);
    b.w16(header + dfh_FileID, kFontFile);
    b.w16(header + dfh_Revision, 1);
    Text kept(name);
    kept.cut(kHeaderNameBytes - 1);
    write_text(b, header + dfh_Name, kept.c_str());
    b.w8(font + ndk::LN_TYPE, 12);
    point(font + ndk::LN_NAME, kCodeBytes + dfh_Name);
    b.w16(font + ndk::mn_Length, static_cast<u32>(bytes) & 0xFFFF);
    b.w16(font + ndk::tf_YSize, shape.y_size);
    b.w8(font + ndk::tf_Style, shape.style);
    b.w8(font + ndk::tf_Flags,
         (shape.flags | ndk::FPF_DISKFONT) & ~(ndk::FPF_ROMFONT | ndk::FPF_REMOVED) & 0xFF);
    b.w16(font + ndk::tf_XSize, shape.x_size);
    b.w16(font + ndk::tf_Baseline, shape.baseline);
    b.w16(font + ndk::tf_BoldSmear, shape.bold_smear);
    b.w8(font + ndk::tf_LoChar, shape.lo_char);
    b.w8(font + ndk::tf_HiChar, shape.hi_char);
    b.w16(font + ndk::tf_Modulo, shape.modulo);
    point(font + ndk::tf_CharLoc, locs);
    for (u32 i = 0; i < count; ++i) {
        const Glyph& g = shape.glyphs[i];
        b.w16(data + locs + i * 4, g.offset);
        b.w16(data + locs + i * 4 + 2, g.width);
        if (shape.has_space) {
            b.w16(data + spaces + i * 2, word(g.space));
        }
        if (shape.has_kern) {
            b.w16(data + kerns + i * 2, word(g.kern));
        }
    }
    if (shape.has_space) {
        point(font + ndk::tf_CharSpace, spaces);
    }
    if (shape.has_kern) {
        point(font + ndk::tf_CharKern, kerns);
    }
    bool first = true;
    for (u32 p = 0; p < shape.planes; ++p) {
        out.planes[p] = nullptr;
        if ((shape.present >> p & 1) == 0) {
            continue;
        }
        if (first) {
            point(font + ndk::tf_CharData, planes[p]);
            first = false;
        }
        if (shape.colour()) {
            point(font + ctf_CharData + p * 4, planes[p]);
        }
        out.planes[p] = b.bytes_at(data + planes[p], static_cast<u32>(plane_bytes));
    }
    if (shape.colour()) {
        b.w16(font + ctf_Flags, shape.colour_flags);
        b.w8(font + ctf_Depth, shape.planes);
        b.w8(font + ctf_FgColor, shape.foreground);
        b.w8(font + ctf_Low, shape.low);
        b.w8(font + ctf_High, shape.high);
        b.w8(font + ctf_PlanePick, shape.plane_pick);
        b.w8(font + ctf_PlaneOnOff, shape.plane_on_off);
    }
    if (shape.has_colours) {
        point(font + ctf_ColorFontColors, colours);
        b.w16(data + colours + cfc_Count, static_cast<u32>(shape.colours.size()));
        point(data + colours + cfc_ColorTable, table);
        for (usize i = 0; i < shape.colours.size(); ++i) {
            b.w16(data + table + static_cast<u32>(i) * 2, shape.colours[i]);
        }
    }
    if (!tags.empty()) {
        point(header + dfh_Segment, list);
        b.w8(font + ndk::tf_Style, shape.style | ndk::FSF_TAGGED);
        for (usize i = 0; i < tags.size(); ++i) {
            b.w32(data + list + static_cast<u32>(i) * tags::kItemBytes, tags[i].tag);
            b.w32(data + list + static_cast<u32>(i) * tags::kItemBytes + 4, tags[i].data);
        }
    }
    if (!b.ok()) {
        return false;
    }
    out.data = data;
    out.bytes = static_cast<u32>(bytes);
    out.header = header;
    out.font = font;
    out.seglist = (block.keep() + 4) >> 2;
    return true;
}

// The font drawn y_size rows high, each pixel from the nearest one of the
// font. from_dpi and to_dpi, 0 for unknown, tell the shapes of the dots: the
// width follows them so that the letters keep their proportions. False for a
// height Text does not draw.
bool DiskFont::scale(u32 font, u32 y_size, u32 from_dpi, u32 to_dpi, const char* name,
                     Built& out) {
    Shape shape;
    const u8* from[kMaxPlanes]{};
    if (y_size == 0 || y_size > raster::kMaxFontRows || !read_shape(font, shape, from)) {
        return false;
    }
    const auto aspect = [](u32 dpi) {
        return dpi >> 16 != 0 && (dpi & 0xFFFF) != 0 ? (u64{dpi >> 16} << 16) / (dpi & 0xFFFF)
                                                     : u64{1} << 16;
    };
    const u32 rows = shape.y_size;
    u64 factor = (u64{y_size} << 16) / rows;  // of the width, in 65536ths
    if (to_dpi != 0) {
        const u64 before = aspect(from_dpi);
        factor = factor * aspect(to_dpi) / (before != 0 ? before : 1);
    }
    constexpr u64 kMaxFactor = u64{0xFFFF} << 16;
    factor = factor > kMaxFactor ? kMaxFactor : factor;
    const auto across = [factor](i32 v) {
        const i64 scaled = i64{v} * static_cast<i64>(factor);
        return clamp16((scaled + (scaled < 0 ? -0x8000 : 0x8000)) / 0x10000);
    };

    const std::vector<Glyph> old = shape.glyphs;
    const u32 old_modulo = shape.modulo;
    u32 bits = 0;
    for (usize i = 0; i < old.size(); ++i) {
        Glyph& g = shape.glyphs[i];
        const u64 wide = (old[i].width * factor + 0x8000) >> 16;
        if (wide > kMaxStrikeBits) {
            return false;
        }
        g.width = old[i].width != 0 && wide == 0 ? 1 : static_cast<u32>(wide);
        g.offset = bits;
        g.space = across(old[i].space);
        g.kern = across(old[i].kern);
        bits += g.width;
        if (bits > kMaxStrikeBits) {
            return false;
        }
    }
    const u32 baseline = static_cast<u32>((u64{shape.baseline} * y_size + rows / 2) / rows);
    shape.modulo = bits == 0 ? 2 : (bits + 15) / 16 * 2;
    shape.x_size = word(across(static_cast<i32>(shape.x_size)));
    shape.x_size = shape.x_size == 0 ? 1 : shape.x_size;
    shape.bold_smear = word(across(static_cast<i32>(shape.bold_smear)));
    shape.bold_smear = shape.bold_smear == 0 ? 1 : shape.bold_smear;
    shape.baseline = baseline < y_size ? baseline : y_size - 1;
    shape.y_size = y_size;
    shape.flags &= ~ndk::FPF_DESIGNED;
    if (!build(shape, name, {}, out)) {
        return false;
    }
    for (u32 p = 0; p < shape.planes; ++p) {
        if (from[p] == nullptr) {
            continue;
        }
        for (u32 y = 0; y < y_size; ++y) {
            const u32 row = static_cast<u32>((u64{y} * 2 + 1) * rows / (u64{y_size} * 2));
            const u8* source = from[p] + usize{row} * old_modulo;
            u8* target = out.planes[p] + usize{y} * shape.modulo;
            for (usize i = 0; i < old.size(); ++i) {
                const Glyph& g = shape.glyphs[i];
                for (u32 x = 0; x < g.width; ++x) {
                    const u32 bit = old[i].offset +
                                    static_cast<u32>((u64{x} * 2 + 1) * old[i].width /
                                                     (u64{g.width} * 2));
                    if ((source[bit / 8] >> (7 - bit % 8) & 1) != 0) {
                        const u32 at = g.offset + x;
                        target[at / 8] = static_cast<u8>(target[at / 8] | 0x80 >> at % 8);
                    }
                }
            }
        }
    }
    return true;
}

// NewScaledDiskFont: the DiskFontHeader of a font the caller frees with
// StripFont and UnLoadSeg.
u32 DiskFont::new_scaled(u32 font, u32 attr) {
    Request request(*exec_);
    {
        const InternalCall own(*exec_);
        if (font == 0 || !read_request(attr, request)) {
            return 0;
        }
    }
    Bus b(*machine_);
    const u32 from_dpi = device_dpi(read_tags(b, graphics_->font_tags(font)));
    Built built;
    if (!b.ok() || !scale(font, request.y_size, from_dpi, request.dpi, request.name.c_str(), built)) {
        return 0;
    }
    b.w32(built.header + dfh_Segment, built.seglist);
    return built.header;
}

}
