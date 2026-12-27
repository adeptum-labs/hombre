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

#include "../graphics/graphics_lvo.hpp"

// Font files: loading one as a font in memory and writing one.

namespace hombre {

using namespace diskfont_detail;

namespace {

// The memory of a seglist, which everything a font file points at must be in.
class Segments {
public:
    Segments(Bus& b, u32 seglist) : b_(b) {
        ListLoop loop;
        for (u32 at = seglist; at != 0 && b.ok() && !loop.met(at);) {
            const u32 link = at << 2;
            const u32 size = b.r32(link - 4);
            if (size >= 8) {
                parts_.push_back(Part{link + 4, size - 8});
            }
            at = b.r32(link);
        }
    }

    bool has(u32 address, u64 bytes) const {
        for (const Part& p : parts_) {
            if (address >= p.start && u64{address} + bytes <= u64{p.start} + p.bytes) {
                return b_.ok();
            }
        }
        return false;
    }

    bool has_words(u32 address, u64 bytes) const {
        return (address & 1) == 0 && has(address, bytes);
    }

    // The first segment's first byte, 0 when it holds fewer than bytes.
    u32 first(u32 bytes) const {
        return !parts_.empty() && parts_[0].bytes >= bytes ? parts_[0].start : 0;
    }

private:
    struct Part {
        u32 start;
        u32 bytes;
    };

    Bus& b_;
    std::vector<Part> parts_;
};

}

// The TextFont of a font file LoadSeg loaded, with header its DiskFontHeader;
// 0 when it is no font file or a table of it lies outside the file.
u32 DiskFont::check_font(u32 seglist, u32& header) const {
    Bus b(*machine_);
    const Segments segments(b, seglist);
    const u32 start = segments.first(kCodeBytes + dfh_TF + ndk::TextFont_SIZEOF);
    if (start == 0 || b.r16(start + kCodeBytes + dfh_FileID) != kFontFile) {
        return 0;
    }
    header = start + kCodeBytes;
    const u32 font = header + dfh_TF;
    const u32 lo = b.r8(font + ndk::tf_LoChar);
    const u32 hi = b.r8(font + ndk::tf_HiChar);
    const u32 rows = b.r16(font + ndk::tf_YSize);
    const u32 modulo = b.r16(font + ndk::tf_Modulo);
    const u32 space = b.r32(font + ndk::tf_CharSpace);
    const u32 kern = b.r32(font + ndk::tf_CharKern);
    if (hi < lo || rows == 0) {
        return 0;
    }
    const u32 glyphs = hi - lo + 2;
    const u64 plane_bytes = u64{modulo} * rows;
    if (!segments.has(b.r32(font + ndk::tf_CharData), plane_bytes) ||
        !segments.has_words(b.r32(font + ndk::tf_CharLoc), u64{glyphs} * 4) ||
        (space != 0 && !segments.has_words(space, u64{glyphs} * 2)) ||
        (kern != 0 && !segments.has_words(kern, u64{glyphs} * 2))) {
        return 0;
    }
    if ((b.r8(font + ndk::tf_Style) & ndk::FSF_COLORFONT) != 0) {
        if (!segments.has(font, ColorTextFont_SIZEOF)) {
            return 0;
        }
        const u32 depth = b.r8(font + ctf_Depth);
        if (depth == 0 || depth > kMaxPlanes) {
            return 0;
        }
        for (u32 p = 0; p < depth; ++p) {
            const u32 plane = b.r32(font + ctf_CharData + p * 4);
            if (plane != 0 && !segments.has(plane, plane_bytes)) {
                return 0;
            }
        }
        const u32 colours = b.r32(font + ctf_ColorFontColors);
        if (colours != 0 &&
            (!segments.has_words(colours, ColorFontColors_SIZEOF) ||
             !segments.has_words(b.r32(colours + cfc_ColorTable),
                                 u64{b.r16(colours + cfc_Count)} * 2))) {
            return 0;
        }
    }
    return b.ok() ? font : 0;
}

// The tags a tagged font file has for its font. Items outside the file end
// the list, and so does the longest a tag list is read for.
std::vector<Tag> DiskFont::file_tags(u32 seglist, u32 header, u32 font) const {
    Bus b(*machine_);
    std::vector<Tag> out;
    if ((b.r8(font + ndk::tf_Style) & ndk::FSF_TAGGED) == 0) {
        return out;
    }
    const Segments segments(b, seglist);
    u32 at = b.r32(header + dfh_Segment);
    ListLoop loop;
    while (segments.has_words(at, tags::kItemBytes) && !loop.met(at) &&
           out.size() < tags::kMaxTagItems) {
        const u32 tag = b.r32(at);
        const u32 data = b.r32(at + 4);
        if (tag == tags::kTagDone) {
            break;
        }
        if (tag == tags::kTagMore) {
            at = data;
            continue;
        }
        if (tag == tags::kTagSkip) {
            at += tags::kItemBytes * (data + 1);
            continue;
        }
        if (tag != tags::kTagIgnore) {
            out.push_back(Tag{tag, data});
        }
        at += tags::kItemBytes;
    }
    return out;
}

u32 DiskFont::load_font(const char* path, const char* name) {
    Bus b(*machine_);
    for (const Loaded& l : state_->loaded) {
        if (compare(l.path.c_str(), path) == 0 &&
            (b.r8(l.font + ndk::tf_Flags) & ndk::FPF_REMOVED) == 0) {
            const u32 font = l.font;
            graphics_->hold_font(font);
            return font;
        }
    }
    const u32 seglist = dos_->load_seg(path);
    if (seglist == 0) {
        return 0;
    }
    u32 header = 0;
    const u32 font = check_font(seglist, header);
    if (font == 0) {
        native::LogLine().text("diskfont: ").text(path).text(" is not a sound font file").send();
        dos_->unload_seg(seglist);
        return 0;
    }
    return adopt(seglist, header, font, name, path, file_tags(seglist, header, font));
}

// Puts the font of a seglist among the fonts in memory, opened once, and
// remembers it. A seglist that cannot be used is freed.
u32 DiskFont::adopt(u32 seglist, u32 header, u32 font, const char* name, const char* path,
                    const std::vector<Tag>& tags, bool any_dots) {
    Bus b(*machine_);
    Loaded entry;
    entry.any_dots = any_dots;
    entry.font = font;
    entry.seglist = seglist;
    entry.path = Text(path);
    const Text full(name);
    GuestBlock long_name(*exec_);
    GuestBlock list(*exec_);
    u32 name_at = header + dfh_Name;
    if (full.size() >= kHeaderNameBytes) {
        if (!long_name.allocate(full.size() + 1)) {
            dos_->unload_seg(seglist);
            return 0;
        }
        name_at = long_name.address();
        entry.name_bytes = long_name.bytes();
    }
    if (!tags.empty() && !list.allocate(static_cast<u32>(tags.size() + 1) * tags::kItemBytes)) {
        dos_->unload_seg(seglist);
        return 0;
    }
    for (usize i = 0; i < tags.size(); ++i) {
        const u32 at = list.address() + static_cast<u32>(i) * tags::kItemBytes;
        b.w32(at, tags[i].tag);
        b.w32(at + 4, tags[i].data);
    }
    write_text(b, name_at, name);
    b.w32(header + dfh_Segment, seglist);
    b.w32(font + ndk::LN_NAME, name_at);
    b.w32(font + ndk::mn_ReplyPort, 0);
    b.w16(font + ndk::tf_Accessors, 0);
    b.w8(font + ndk::tf_Style, b.r8(font + ndk::tf_Style) & ~ndk::FSF_TAGGED & 0xFF);
    b.w8(font + ndk::tf_Flags,
         (b.r8(font + ndk::tf_Flags) | ndk::FPF_DISKFONT) &
             ~(ndk::FPF_ROMFONT | ndk::FPF_REMOVED) & 0xFF);
    if (!b.ok()) {
        return 0;
    }
    if (!tags.empty()) {
        LibraryCall extend;
        extend.a[0] = font;
        extend.a[1] = list.address();
        call(graphics_->graphics_base(), graphics_lvo::ExtendFont, extend);
    }
    b.w32(font + ndk::LN_SUCC, 0);
    LibraryCall add;
    add.a[1] = font;
    call(graphics_->graphics_base(), graphics_lvo::AddFont, add);
    if (b.r32(font + ndk::LN_SUCC) == 0) {
        // The program ended before the font was on the list.
        dos_->unload_seg(seglist);
        return 0;
    }
    graphics_->hold_font(font);
    entry.name = long_name.keep();
    state_->loaded.push_back(entry);
    return font;
}

// --- writing ---------------------------------------------------------------

// Writes the font as a program file whose one hunk is the DiskFontHeader, its
// tables and bitmap, with the tags of the list if there is one.
bool DiskFont::write_font(u32 font, const char* path, u32 list) {
    constexpr u32 kHunkHeader = 0x3F3;
    constexpr u32 kHunkCode = 0x3E9;
    constexpr u32 kHunkReloc32 = 0x3EC;
    constexpr u32 kHunkEnd = 0x3F2;
    constexpr u32 kLongsAround = 8 + 5;  // before the hunk's data and after it

    const InternalCall own(*exec_);
    Bus b(*machine_);
    const std::vector<Tag> tags = read_tags(b, list);
    Text name;
    Shape shape;
    const u8* from[kMaxPlanes]{};
    if (font == 0 || !b.ok() || !read_text(b, b.r32(font + ndk::LN_NAME), name) ||
        !read_shape(font, shape, from)) {
        return false;
    }
    if (name.size() >= kHeaderNameBytes) {
        name.cut(kHeaderNameBytes - 1);
    }
    Built built;
    if (!build(shape, name.c_str(), tags, built)) {
        return false;
    }
    for (u32 p = 0; p < shape.planes; ++p) {
        const u32 bytes = shape.modulo * shape.y_size;
        for (u32 i = 0; built.planes[p] != nullptr && i < bytes; ++i) {
            built.planes[p][i] = from[p][i];
        }
    }
    const u32 longs = (built.bytes + 3) / 4;
    const u32 relocations = static_cast<u32>(built.pointers.size());
    GuestBlock file(*exec_);
    bool written = false;
    if (file.allocate((kLongsAround + longs + relocations) * 4)) {
        u32 at = file.address();
        const auto put = [&](u32 v) {
            b.w32(at, v);
            at += 4;
        };
        for (const u32 v : {kHunkHeader, 0u, 1u, 0u, 0u, longs, kHunkCode, longs}) {
            put(v);
        }
        const u32 data = at;
        for (u32 i = 0; i < longs; ++i) {
            put(b.r32(built.data + i * 4));
        }
        for (const u32 offset : built.pointers) {
            b.w32(data + offset, b.r32(data + offset) - built.data);
        }
        put(kHunkReloc32);
        put(relocations);
        put(0);
        for (const u32 offset : built.pointers) {
            put(offset);
        }
        put(0);
        put(kHunkEnd);
        const u32 bytes = at - file.address();
        const u8* image = b.bytes_at(file.address(), bytes);
        u32 error = 0;
        written = image != nullptr && dos_->replace_file(path, image, bytes, error);
    }
    dos_->unload_seg(built.seglist);
    return written;
}

}
