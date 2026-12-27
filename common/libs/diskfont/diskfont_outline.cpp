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

#include "../../table_memory.hpp"
#include "../exec/exec_lvo.hpp"
#include "../raster_text.hpp"

#include <algorithm>
#include <utility>

// Outline fonts: .otag files, the font engine libraries that draw them, and
// making a bitmap font of one.

namespace hombre {

using namespace diskfont_detail;

namespace {

// The vectors of a font engine such as bullet.library
constexpr u32 kOpenEngine = 30;
constexpr u32 kCloseEngine = 36;
constexpr u32 kSetInfo = 42;
constexpr u32 kObtainInfo = 48;
constexpr u32 kReleaseInfo = 54;

// struct EGlyphEngine
constexpr u32 ege_BulletBase = 4;
constexpr u32 ege_GlyphEngine = 8;
constexpr u32 EGlyphEngine_SIZEOF = 12;

// struct OutlineFont, and what is kept after it
constexpr u32 olf_OTagPath = 0;
constexpr u32 olf_OTagList = 4;
constexpr u32 olf_EngineName = 8;
constexpr u32 olf_LibraryName = 12;
constexpr u32 olf_EEngine = 16;
constexpr u32 OutlineFont_SIZEOF = 36;
constexpr u32 kOutlineBytes = 36;      // the size of its block
constexpr u32 kOutlineListBytes = 40;  // the size of the .otag file's block
constexpr u32 kOutlineStrings = 44;
constexpr u32 kOpenFlag = 1;  // OFF_OPEN

// A node of the list OpenOutlineFont's caller keeps: an engine library that
// is open, and for how many fonts.
constexpr u32 oln_Library = 14;
constexpr u32 oln_Users = 18;
constexpr u32 oln_Bytes = 22;
constexpr u32 oln_Name = 26;

// Tags of the engine
constexpr u32 kDotSize = 0x80000002;
constexpr u32 kPointHeight = 0x80000008;
constexpr u32 kShearSin = 0x8000000A;
constexpr u32 kShearCos = 0x8000000B;
constexpr u32 kEmboldenX = 0x8000000E;
constexpr u32 kEmboldenY = 0x8000000F;
constexpr u32 kGlyphCode = 0x80000011;
constexpr u32 kOTagPath = 0x80008014;
constexpr u32 kOTagList = 0x80008015;
constexpr u32 kGlyphMap = 0x80008020;
constexpr u32 kUnderLined = 0x80000024;
constexpr u32 kSolid = 1;
constexpr u32 kBroken = 2;

// Tags of an .otag file
constexpr u32 kYSizeFactor = 0x80001011;
constexpr u32 kStemWeight = 0x80001015;
constexpr u32 kSlantStyle = 0x80001016;
constexpr u32 kAvailSizes = 0x80009020;
constexpr u32 kSpaceWidth = 0x80002012;
constexpr u32 kIsFixed = 0x80002013;
constexpr u32 kInhibitStyle = 0x80002019;
constexpr u32 kBitmapSize = 0x80002021;
constexpr u32 kIsUnderlined = 0x80002023;
constexpr u32 kMaxAvailSizes = 20;  // OT_MAXAVAILSIZES
constexpr u32 kBoldWeight = 176;  // from here on the typeface is bold itself

// struct GlyphMap
constexpr u32 glm_BMModulo = 0;
constexpr u32 glm_BMRows = 2;
constexpr u32 glm_BlackLeft = 4;
constexpr u32 glm_BlackTop = 6;
constexpr u32 glm_BlackWidth = 8;
constexpr u32 glm_BlackHeight = 10;
constexpr u32 glm_X0 = 20;
constexpr u32 glm_Y0 = 22;
constexpr u32 glm_X1 = 24;
constexpr u32 glm_BitMap = 32;

constexpr u32 kFullDots = 100u << 16 | 100;
constexpr u32 kOne = 0x10000;
// How a slanted and a heavier face are made: 16 degrees, and strokes heavier
// by a thirtieth of the em-square.
constexpr u32 kSlantSin = 0x4690;
constexpr u32 kSlantCos = 0xF615;
constexpr u32 kEmbolden = 0x0888;

constexpr u32 kLoChar = 32;
constexpr u32 kHiChar = 255;
constexpr u32 kNoBreakSpace = 160;

u32 own_style(Bus& b, u32 list) {
    u32 style = 0;
    if (tags::data(b, kStemWeight, list, 0) >= kBoldWeight) {
        style |= ndk::FSF_BOLD;
    }
    if (tags::data(b, kSlantStyle, list, 0) != 0) {
        style |= ndk::FSF_ITALIC;
    }
    if (tags::data(b, kIsUnderlined, list, 0) != 0) {
        style |= ndk::FSF_UNDERLINED;
    }
    return style;
}

// Bytes for the pixels of a character. Their number comes from the font
// engine, so that there may be no memory for them is an answer.
class Pixels {
public:
    Pixels() = default;
    Pixels(Pixels&& o) noexcept : bytes_(std::exchange(o.bytes_, nullptr)) {}
    Pixels& operator=(Pixels&& o) noexcept {
        std::swap(bytes_, o.bytes_);
        return *this;
    }
    ~Pixels() { TableMemory::give(bytes_); }

    // Takes that many bytes, all clear.
    bool allocate(usize count) {
        TableMemory::give(bytes_);
        bytes_ = static_cast<u8*>(TableMemory::take(count));
        for (usize i = 0; bytes_ != nullptr && i < count; ++i) {
            bytes_[i] = 0;
        }
        return bytes_ != nullptr;
    }

    u8& operator[](usize i) { return bytes_[i]; }
    u8 operator[](usize i) const { return bytes_[i]; }

private:
    u8* bytes_ = nullptr;
};

// One character as the engine drew it, without the blank rows and columns
// around it.
struct Drawn {
    bool there = false;
    u32 width = 0;
    u32 rows = 0;
    i32 left = 0;     // from the pen to the first column
    i32 top = 0;      // from the baseline to the first row, negative above it
    i32 advance = 0;
    // The rows there are pixels of, in whole bytes: those the font can show.
    u32 first = 0;
    u32 kept = 0;
    Pixels bits;
};

i32 half(Bus& b, u32 at) {
    return static_cast<i16>(b.r16(at));
}

// Reads the character of a GlyphMap for a font of y_size rows whose data has
// room for that many pixels more across. A map that contradicts itself is
// none. False when it is too wide or there is no memory for it.
bool read_glyph(Bus& b, u32 map, u32 y_size, u32 room, Drawn& out) {
    const u32 modulo = b.r16(map + glm_BMModulo);
    const u32 rows = b.r16(map + glm_BMRows);
    const u32 left = b.r16(map + glm_BlackLeft);
    const u32 top = b.r16(map + glm_BlackTop);
    out.width = b.r16(map + glm_BlackWidth);
    out.rows = b.r16(map + glm_BlackHeight);
    out.left = static_cast<i32>(left) - half(b, map + glm_X0);
    out.top = static_cast<i32>(top) - half(b, map + glm_Y0);
    out.advance = half(b, map + glm_X1) - half(b, map + glm_X0);
    if (!b.ok() || left + out.width > modulo * 8 || top + out.rows > rows) {
        return true;
    }
    if (out.width == 0 || out.rows == 0) {
        out.width = 0;
        out.rows = 0;
        out.there = true;
        return true;
    }
    if (out.width > room) {
        return false;
    }
    const u8* bits = b.bytes_at(b.r32(map + glm_BitMap), modulo * rows);
    if (bits == nullptr) {
        return true;
    }
    out.there = true;
    // The baseline is one of the font's rows: what is further from it than the
    // font is high is never seen.
    const i32 high = static_cast<i32>(y_size);
    const i32 begin = std::max(0, -high - out.top);
    const i32 end = std::min(static_cast<i32>(out.rows), high - out.top);
    if (begin >= end) {
        return true;
    }
    out.first = static_cast<u32>(begin);
    out.kept = static_cast<u32>(end - begin);
    const u32 row_bytes = (out.width + 7) / 8;
    if (!out.bits.allocate(usize{row_bytes} * out.kept)) {
        return false;
    }
    for (u32 y = 0; y < out.kept; ++y) {
        const u8* from = bits + usize{top + out.first + y} * modulo;
        for (u32 x = 0; x < out.width; ++x) {
            const u32 at = left + x;
            if ((from[at / 8] >> (7 - at % 8) & 1) != 0) {
                u8& to = out.bits[usize{y} * row_bytes + x / 8];
                to = static_cast<u8>(to | 0x80 >> x % 8);
            }
        }
    }
    return true;
}

}

// Reads an .otag file: its first tag must name its size, its indirect tags
// must point inside it, and it must name its engine.
bool DiskFont::load_outline(const char* path, Outline& out) {
    const Dos::Target file = dos_->examine(path);
    if (file.kind != Dos::TargetKind::File || file.size < 2 * tags::kItemBytes ||
        file.size > 0x7FFFFFFF || !out.block.allocate(file.size + 2)) {
        return false;
    }
    Bus b(*machine_);
    const u32 start = out.block.address();
    u8* bytes = b.bytes_at(start, file.size);
    u32 got = 0;
    u32 error = 0;
    if (bytes == nullptr || !dos_->read_file(path, bytes, file.size, got, error) ||
        got != file.size || b.r32(start) != kFileIdent || b.r32(start + 4) != file.size) {
        return false;
    }
    out.bytes = file.size;
    bool engine = false;
    for (u32 at = 0; at + tags::kItemBytes <= file.size; at += tags::kItemBytes) {
        const u32 tag = b.r32(start + at);
        const u32 data = b.r32(start + at + 4);
        if (tag == tags::kTagDone) {
            return engine && b.ok();
        }
        if (tag == tags::kTagMore || tag == tags::kTagSkip) {
            return false;
        }
        if ((tag & kIndirect) != 0 && tag >> 16 == 0x8000) {
            if (data >= file.size) {
                return false;
            }
            b.w32(start + at + 4, start + data);
            engine = engine || (tag == kEngine && b.r8(start + data) != 0);
        }
    }
    return false;  // no TAG_DONE
}

void DiskFont::add_outline_sizes(const char* path, Family& family) {
    Outline outline(*exec_);
    if (!load_outline(path, outline)) {
        return;
    }
    Bus b(*machine_);
    const u32 list = outline.block.address();
    family.outline = true;
    family.scalable = tags::data(b, kBitmapSize, list, 0) == 0;
    const u32 sizes = tags::data(b, kAvailSizes, list, 0);
    const u32 end = list + outline.bytes;
    if (sizes == 0 || (sizes & 1) != 0 || end - sizes < 2) {
        return;
    }
    const u32 count = std::min({b.r16(sizes), (end - sizes - 2) / 2, kMaxAvailSizes});
    const u32 style = own_style(b, list);
    const bool fixed = tags::data(b, kIsFixed, list, 0) != 0;
    for (u32 i = 0; i < count; ++i) {
        Size size;
        size.outline = true;
        size.y_size = b.r16(sizes + 2 + i * 2);
        size.style = style;
        size.flags = ndk::FPF_DISKFONT | (fixed ? 0 : ndk::FPF_PROPORTIONAL);
        const bool listed = std::any_of(
            family.sizes.begin(), family.sizes.end(),
            [&size](const Size& s) { return s.y_size == size.y_size && s.style == size.style; });
        if (size.y_size != 0 && !listed) {
            family.sizes.push_back(size);
        }
    }
}

// --- the engine ------------------------------------------------------------

bool DiskFont::open_engine(u32 engine) {
    if (engine == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 library = b.r32(engine + ege_BulletBase);
    if (!b.ok()) {
        return false;
    }
    const u32 made = library != 0 ? call(library, kOpenEngine, LibraryCall{}) : 0;
    b.w32(engine + ege_GlyphEngine, made);
    return made != 0;
}

void DiskFont::close_engine(u32 engine) {
    if (engine == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 library = b.r32(engine + ege_BulletBase);
    LibraryCall args;
    args.a[0] = b.r32(engine + ege_GlyphEngine);
    if (b.ok() && library != 0 && args.a[0] != 0) {
        call(library, kCloseEngine, args);
        if (!ended()) {
            b.w32(engine + ege_GlyphEngine, 0);
        }
    }
}

// A function of the engine that takes a tag list; its error code, 0 for none.
u32 DiskFont::engine_call(u32 engine, u32 lvo, u32 list) {
    constexpr u32 kFailure = 0xFFFFFFFF;  // OTERR_Failure
    if (engine == 0) {
        return kFailure;
    }
    Bus b(*machine_);
    const u32 library = b.r32(engine + ege_BulletBase);
    LibraryCall args;
    args.a[0] = b.r32(engine + ege_GlyphEngine);
    args.a[1] = list;
    u32 d0 = 0;
    return b.ok() && library != 0 && args.a[0] != 0 &&
                   exec_->call_library(library, lvo, args, d0)
               ? d0
               : kFailure;
}

// The engine library, opened, or the one on list opened once more by name.
u32 DiskFont::engine_library(const char* name, u32 list) {
    Bus b(*machine_);
    if (list != 0) {
        ListLoop loop;
        u32 node = b.r32(list + ndk::LH_HEAD);
        while (node != 0 && b.ok() && !loop.met(node)) {
            const u32 next = b.r32(node + ndk::LN_SUCC);
            if (next != 0 && b.equals(node + oln_Name, name)) {
                b.w32(node + oln_Users, b.r32(node + oln_Users) + 1);
                return b.r32(node + oln_Library);
            }
            node = next;
        }
    }
    const u32 library = b.ok() ? exec_->open_library(name, 0) : 0;
    if (library == 0 || list == 0) {
        return library;
    }
    GuestBlock node(*exec_);
    if (!node.allocate(oln_Name + Text(name).size() + 1)) {
        exec_->close_library(library);
        return 0;
    }
    const u32 at = node.address();
    const u32 head = b.r32(list + ndk::LH_HEAD);
    b.w32(at + oln_Library, library);
    b.w32(at + oln_Users, 1);
    b.w32(at + oln_Bytes, node.bytes());
    write_text(b, at + oln_Name, name);
    b.w32(at + ndk::LN_SUCC, head);
    b.w32(at + ndk::LN_PRED, list + ndk::LH_HEAD);
    b.w32(head + ndk::LN_PRED, at);
    b.w32(list + ndk::LH_HEAD, at);
    node.keep();
    return library;
}

void DiskFont::release_engine_library(u32 library, u32 list) {
    Bus b(*machine_);
    if (list != 0) {
        ListLoop loop;
        u32 node = b.r32(list + ndk::LH_HEAD);
        while (node != 0 && b.ok() && !loop.met(node)) {
            const u32 next = b.r32(node + ndk::LN_SUCC);
            if (next != 0 && b.r32(node + oln_Library) == library) {
                const u32 users = b.r32(node + oln_Users) - 1;
                b.w32(node + oln_Users, users);
                if (users != 0) {
                    return;
                }
                const u32 previous = b.r32(node + ndk::LN_PRED);
                b.w32(previous + ndk::LN_SUCC, next);
                b.w32(next + ndk::LN_PRED, previous);
                exec_->free_mem(node, b.r32(node + oln_Bytes));
                break;
            }
            node = next;
        }
    }
    if (b.ok()) {
        exec_->close_library(library);
    }
}

// --- OpenOutlineFont -------------------------------------------------------

u32 DiskFont::open_outline(u32 name_at, u32 list, u32 flags) {
    const InternalCall own(*exec_);
    Bus b(*machine_);
    Text name;
    if (!read_text(b, name_at, name) || name.empty()) {
        return 0;
    }
    if (!ends_with(name, kOutlineSuffix)) {
        name = with_suffix(name, kOutlineSuffix);
    }
    bool absolute = false;
    for (const char* p = name.c_str(); *p != '\0'; ++p) {
        absolute = absolute || *p == ':';
    }
    std::vector<Text> dirs;
    if (absolute) {
        dirs.push_back(Text());
    } else {
        dirs = font_directories();
    }
    Outline outline(*exec_);
    Text path;
    bool loaded = false;
    for (const Text& dir : dirs) {
        path = joined(dir.c_str(), name.c_str());
        loaded = load_outline(path.c_str(), outline);
        if (loaded || ended()) {
            break;
        }
    }
    if (!loaded) {
        return 0;
    }
    Text engine;
    const u32 engine_at = tags::data(b, kEngine, outline.block.address(), 0);
    if (!read_text(b, engine_at, engine)) {
        return 0;
    }
    Text library = engine;
    library.add(".library");
    GuestBlock block(*exec_);
    if (!block.allocate(kOutlineStrings + path.size() + 1 + library.size() + 1)) {
        return 0;
    }
    const u32 font = block.address();
    const u32 library_at = font + kOutlineStrings + path.size() + 1;
    write_text(b, font + kOutlineStrings, path.c_str());
    write_text(b, library_at, library.c_str());
    b.w32(font + olf_OTagPath, font + kOutlineStrings);
    b.w32(font + olf_OTagList, outline.block.address());
    b.w32(font + olf_EngineName, engine_at);
    b.w32(font + olf_LibraryName, library_at);
    b.w32(font + kOutlineBytes, block.bytes());
    b.w32(font + kOutlineListBytes, outline.block.bytes());
    if ((flags & kOpenFlag) != 0) {
        const u32 opened = engine_library(library.c_str(), list);
        if (opened == 0) {
            return 0;
        }
        b.w32(font + olf_EEngine + ege_BulletBase, opened);
        GuestBlock select(*exec_);
        bool ready = open_engine(font + olf_EEngine) && select.allocate(3 * tags::kItemBytes);
        if (ready) {
            b.w32(select.address(), kOTagPath);
            b.w32(select.address() + 4, font + kOutlineStrings);
            b.w32(select.address() + 8, kOTagList);
            b.w32(select.address() + 12, outline.block.address());
            ready = engine_call(font + olf_EEngine, kSetInfo, select.address()) == 0;
        }
        if (!ready) {
            close_engine(font + olf_EEngine);
            if (!ended()) {
                release_engine_library(opened, list);
            }
            return 0;
        }
    }
    outline.block.keep();
    return block.keep();
}

void DiskFont::close_outline(u32 font, u32 list) {
    if (font == 0) {
        return;
    }
    const InternalCall own(*exec_);
    Bus b(*machine_);
    const u32 library = b.r32(font + olf_EEngine + ege_BulletBase);
    close_engine(font + olf_EEngine);
    // The library cannot be told once the program has ended; the memory goes
    // all the same.
    if (library != 0 && !ended()) {
        release_engine_library(library, list);
    }
    if (!b.ok()) {
        return;
    }
    exec_->free_mem(b.r32(font + olf_OTagList), b.r32(font + kOutlineListBytes));
    exec_->free_mem(font, b.r32(font + kOutlineBytes));
}

// --- a bitmap font of an outline -------------------------------------------

// The family's outline drawn in the height, dots and styles asked for, as a
// font in memory, opened. missing are the styles a bitmap of the height lacks,
// 0 without such a bitmap. 0 when the engine cannot do it, or has none of them
// to add.
u32 DiskFont::draw_outline(const Family& family, const Request& request, u32 missing) {
    if (request.y_size > raster::kMaxFontRows) {
        return 0;  // more than Text draws
    }
    Bus b(*machine_);
    const Text path = joined(family.dir.c_str(), with_suffix(family.name, kOutlineSuffix).c_str());
    GuestBlock name(*exec_);
    // Room for the longest tag list and the answer of ObtainInfoA.
    constexpr u32 kAnswer = 8 * tags::kItemBytes;
    GuestBlock scratch(*exec_);
    if (!name.allocate(path.size() + 1) || !scratch.allocate(kAnswer + 4)) {
        return 0;
    }
    write_text(b, name.address(), path.c_str());
    const u32 outline = open_outline(name.address(), 0, kOpenFlag);
    if (outline == 0) {
        return 0;
    }
    struct Closer {
        DiskFont& d;
        u32 outline;
        ~Closer() { d.close_outline(outline, 0); }
    } closer{*this, outline};

    const u32 engine = outline + olf_EEngine;
    const u32 list = b.r32(outline + olf_OTagList);
    const auto ask = [&](u32 lvo, std::initializer_list<Tag> items) {
        u32 at = scratch.address();
        for (const Tag& t : items) {
            b.w32(at, t.tag);
            b.w32(at + 4, t.data);
            at += tags::kItemBytes;
        }
        b.w32(at, tags::kTagDone);
        return engine_call(engine, lvo, scratch.address()) == 0;
    };

    const u32 dpi = request.dpi != 0 ? request.dpi : settings_.x_dpi << 16 | settings_.y_dpi;
    const u32 x_dpi = dpi >> 16;
    const u32 y_dpi = dpi & 0xFFFF;
    const u32 factor = tags::data(b, kYSizeFactor, list, 0);
    const u32 points = factor >> 16 != 0 && (factor & 0xFFFF) != 0 ? factor >> 16 : 1;
    const u32 black = points == factor >> 16 ? factor & 0xFFFF : 1;
    const u64 height = (u64{request.y_size} << 16) * 72 * points / (u64{y_dpi} * black);
    if (height == 0 || height > 0x7FFFFFFF ||
        !ask(kSetInfo, {{kDeviceDpi, dpi}, {kPointHeight, static_cast<u32>(height)}})) {
        return 0;
    }
    const u32 dots = settings_.x_dot << 16 | settings_.y_dot;
    if (dots != kFullDots && !ask(kSetInfo, {{kDotSize, dots}}) &&
        !ask(kSetInfo, {{kDotSize, kFullDots}})) {
        return 0;
    }

    u32 style = own_style(b, list);
    const u32 wanted = request.style & ~style & ~tags::data(b, kInhibitStyle, list, 0);
    if ((wanted & ndk::FSF_ITALIC) != 0) {
        if (ask(kSetInfo, {{kShearSin, kSlantSin}, {kShearCos, kSlantCos}})) {
            style |= ndk::FSF_ITALIC;
        } else {
            ask(kSetInfo, {{kShearSin, 0}, {kShearCos, kOne}});
        }
    }
    if ((wanted & ndk::FSF_BOLD) != 0) {
        if (ask(kSetInfo, {{kEmboldenX, kEmbolden}, {kEmboldenY, kEmbolden}})) {
            style |= ndk::FSF_BOLD;
        } else {
            ask(kSetInfo, {{kEmboldenX, 0}, {kEmboldenY, 0}});
        }
    }
    if ((wanted & ndk::FSF_UNDERLINED) != 0 &&
        (ask(kObtainInfo, {{kUnderLined, kBroken}}) ||
         ask(kObtainInfo, {{kUnderLined, kSolid}}))) {
        style |= ndk::FSF_UNDERLINED;
    }
    if (missing != 0 && (style & missing) == 0) {
        return 0;
    }
    // Made before with the styles it can have, since the request asked for
    // one the engine cannot give.
    for (const Loaded& l : state_->loaded) {
        if (compare(l.path.c_str(), path.c_str()) == 0 &&
            b.r16(l.font + ndk::tf_YSize) == request.y_size &&
            (b.r8(l.font + ndk::tf_Style) & ~ndk::FSF_TAGGED) == style &&
            (b.r8(l.font + ndk::tf_Flags) & ndk::FPF_REMOVED) == 0 &&
            device_dpi(read_tags(b, graphics_->font_tags(l.font))) == request.dpi) {
            graphics_->hold_font(l.font);
            return l.font;
        }
    }

    std::vector<Drawn> drawn(kHiChar - kLoChar + 1);
    u32 bits = 0;
    i32 above = 0;
    i32 below = 0;
    u32 seen = 0;
    i64 advances = 0;
    for (u32 c = kLoChar; c <= kHiChar; ++c) {
        const u32 answer = scratch.address() + kAnswer;
        b.w32(answer, 0);
        if (!ask(kSetInfo, {{kGlyphCode, c}}) || !ask(kObtainInfo, {{kGlyphMap, answer}})) {
            if (ended() || !b.ok()) {
                return 0;
            }
            continue;
        }
        const u32 map = b.r32(answer);
        if (map == 0) {
            continue;
        }
        Drawn glyph;
        const bool usable = read_glyph(b, map, request.y_size, kMaxStrikeBits - bits, glyph);
        ask(kReleaseInfo, {{kGlyphMap, map}});
        if (!usable || !b.ok() || ended()) {
            return 0;
        }
        if (!glyph.there) {
            continue;
        }
        bits += glyph.width;
        above = std::max(above, -glyph.top);
        below = std::max(below, glyph.top + static_cast<i32>(glyph.rows));
        advances += glyph.advance;
        ++seen;
        drawn[c - kLoChar] = std::move(glyph);
    }
    if (seen == 0) {
        return 0;
    }

    const i32 rows = static_cast<i32>(request.y_size);
    // The row the letters stand on: the part above gives way when the
    // characters are higher than the font, the empty rows go on top.
    i32 base = rows - below;
    base = base < 1 ? std::max(1, rows * above / std::max(1, above + below)) : base;
    if (above + below < rows) {
        base = above + (rows - above - below + 1) / 2;
    }

    // OT_SpaceWidth counts 1/2540 inches at 250 points.
    const u64 space_units = tags::data(b, kSpaceWidth, list, 0) & 0xFFFF;
    const u64 space_dots = (space_units * height / (2540 * 250) * x_dpi + 0x8000) >> 16;
    const i32 average = static_cast<i32>(advances / seen);
    const i32 space = space_dots != 0 && space_dots < 0x7FFF ? static_cast<i32>(space_dots)
                                                             : std::max(1, average / 2);
    Shape shape;
    shape.y_size = request.y_size;
    shape.baseline = static_cast<u32>(base - 1);
    shape.style = style;
    shape.lo_char = kLoChar;
    shape.hi_char = kHiChar;
    shape.has_space = true;
    shape.has_kern = true;
    shape.flags = ndk::FPF_DISKFONT;
    if (tags::data(b, kIsFixed, list, 0) == 0) {
        shape.flags |= ndk::FPF_PROPORTIONAL;
    }
    // The character for all the others is a box as high as the capitals.
    const Drawn& capital = drawn['H' - kLoChar];
    Drawn box;
    box.width = static_cast<u32>(std::max(3, average * 3 / 4));
    box.rows = capital.there && capital.rows > 2 ? std::min(capital.rows, request.y_size)
                                                 : static_cast<u32>(std::max(1, base * 3 / 4));
    box.kept = box.rows;
    box.top = -static_cast<i32>(box.rows);
    box.advance = static_cast<i32>(box.width) + 1;
    const u32 box_bytes = (box.width + 7) / 8;
    if (bits + box.width > kMaxStrikeBits ||
        !box.bits.allocate(usize{box_bytes} * box.rows)) {
        return 0;
    }
    for (u32 y = 0; y < box.rows; ++y) {
        for (u32 x = 0; x < box.width; ++x) {
            if (y == 0 || y + 1 == box.rows || x == 0 || x + 1 == box.width) {
                u8& to = box.bits[usize{y} * box_bytes + x / 8];
                to = static_cast<u8>(to | 0x80 >> x % 8);
            }
        }
    }
    u32 offset = 0;
    const auto add = [&](const Drawn& d) {
        Glyph g;
        g.offset = offset;
        g.width = d.width;
        g.kern = d.width != 0 ? d.left : 0;
        g.space = d.advance - g.kern;
        offset += d.width;
        shape.glyphs.push_back(g);
    };
    for (u32 c = kLoChar; c <= kHiChar; ++c) {
        Drawn& d = drawn[c - kLoChar];
        if ((c == kLoChar || c == kNoBreakSpace) && (!d.there || d.advance <= 0)) {
            d = Drawn{};
            d.there = true;
            d.advance = space;
        }
        if (d.there) {
            add(d);
        } else {
            shape.glyphs.push_back(Glyph{});  // the box's, once it is placed
        }
    }
    add(box);
    for (u32 c = kLoChar; c <= kHiChar; ++c) {
        if (!drawn[c - kLoChar].there) {
            shape.glyphs[c - kLoChar] = shape.glyphs.back();
        }
    }
    shape.modulo = (offset + 15) / 16 * 2;
    const i32 nominal = capital.there && capital.advance > 0 ? capital.advance : average;
    shape.x_size = static_cast<u32>(std::max(1, nominal));
    shape.bold_smear = std::max(1u, request.y_size / 16);
    Built built;
    if (!build(shape, family.name.c_str(), {}, built)) {
        return 0;
    }
    const auto paint = [&](const Drawn& d, const Glyph& g) {
        const u32 row_bytes = (d.width + 7) / 8;
        for (u32 y = 0; y < d.kept; ++y) {
            const i32 row = base + d.top + static_cast<i32>(d.first + y);
            if (row < 0 || row >= rows) {
                continue;
            }
            u8* to = built.planes[0] + usize{static_cast<u32>(row)} * shape.modulo;
            for (u32 x = 0; x < d.width; ++x) {
                if ((d.bits[usize{y} * row_bytes + x / 8] >> (7 - x % 8) & 1) != 0) {
                    const u32 at = g.offset + x;
                    to[at / 8] = static_cast<u8>(to[at / 8] | 0x80 >> at % 8);
                }
            }
        }
    };
    for (u32 c = kLoChar; c <= kHiChar; ++c) {
        if (drawn[c - kLoChar].there) {
            paint(drawn[c - kLoChar], shape.glyphs[c - kLoChar]);
        }
    }
    paint(box, shape.glyphs.back());
    std::vector<Tag> tags;
    if (request.dpi != 0) {
        tags.push_back(Tag{kDeviceDpi, request.dpi});
    }
    return adopt(built.seglist, built.header, built.font, request.name.c_str(), path.c_str(),
                 tags);
}

}
