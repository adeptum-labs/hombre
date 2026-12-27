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

#include "../dos/dos.hpp"
#include "../gfx.hpp"
#include "../graphics/graphics.hpp"
#include "../native.hpp"
#include "../tags.hpp"
#include "diskfont.hpp"

#include <algorithm>
#include <vector>

// What the sources of diskfont.library share.

namespace hombre::diskfont_detail {

using m68k::Machine;
using native::Bus;

// GfxBase's TextFonts, the fonts in memory
constexpr u32 gb_TextFonts = 140;

// struct TTextAttr past struct TextAttr
constexpr u32 tta_Tags = 8;
constexpr u32 TTextAttr_SIZEOF = 12;
constexpr u32 kDeviceDpi = 0x80000001;  // TA_DeviceDPI

// struct FontContentsHeader and struct (T)FontContents
constexpr u32 kContents = 0x0F00;
constexpr u32 kTaggedContents = 0x0F02;
constexpr u32 kOutlineContents = 0x0F03;
constexpr u32 kContentsHeadBytes = 4;
constexpr u32 kMaxFontPath = 256;
constexpr u32 fc_TagCount = 254;
constexpr u32 fc_YSize = 256;
constexpr u32 fc_Style = 258;
constexpr u32 fc_Flags = 259;
constexpr u32 FontContents_SIZEOF = 260;

// struct DiskFontHeader, which four bytes of code come before
constexpr u32 kCodeBytes = 4;
constexpr u32 kReturnCode = 0x70004E75;  // MOVEQ #0,D0 ; RTS
constexpr u32 dfh_FileID = 14;
constexpr u32 dfh_Revision = 16;
constexpr u32 dfh_Segment = 18;
constexpr u32 dfh_Name = 22;
constexpr u32 dfh_TF = 54;
constexpr u32 kFontFile = 0x0F80;
constexpr u32 kHeaderNameBytes = 32;

// struct ColorTextFont
constexpr u32 ctf_Flags = 52;
constexpr u32 ctf_Depth = 54;
constexpr u32 ctf_FgColor = 55;
constexpr u32 ctf_Low = 56;
constexpr u32 ctf_High = 57;
constexpr u32 ctf_PlanePick = 58;
constexpr u32 ctf_PlaneOnOff = 59;
constexpr u32 ctf_ColorFontColors = 60;
constexpr u32 ctf_CharData = 64;
constexpr u32 ColorTextFont_SIZEOF = 96;
constexpr u32 kMaxPlanes = 8;
// struct ColorFontColors
constexpr u32 cfc_Count = 2;
constexpr u32 cfc_ColorTable = 4;
constexpr u32 ColorFontColors_SIZEOF = 8;

// How strongly bits of a font's data can be addressed: tf_CharLoc has words.
constexpr u32 kMaxStrikeBits = 0xFFFF;
constexpr u32 kExactMatch = 32767;  // MAXFONTMATCHWEIGHT

// Text that ends in a NUL, of any length.
class Text {
public:
    Text() : chars_(1, '\0') {}
    explicit Text(const char* s) : Text() { add(s); }

    const char* c_str() const { return chars_.data(); }
    u32 size() const { return static_cast<u32>(chars_.size() - 1); }
    bool empty() const { return size() == 0; }

    void add(char c) {
        chars_.back() = c;
        chars_.push_back('\0');
    }

    void add(const char* s) {
        for (; *s != '\0'; ++s) {
            add(*s);
        }
    }

    void cut(u32 length) {
        if (length < size()) {
            chars_.resize(length + 1);
            chars_.back() = '\0';
        }
    }

private:
    std::vector<char> chars_;
};

struct Tag {
    u32 tag;
    u32 data;
};

// Memory of exec's, given back with the object unless it was kept.
class GuestBlock {
public:
    explicit GuestBlock(Exec& exec) : exec_(&exec) {}
    ~GuestBlock() { free(); }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    bool allocate(u32 bytes) {
        free();
        address_ = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        bytes_ = address_ != 0 ? bytes : 0;
        return address_ != 0;
    }

    void free() {
        if (address_ != 0) {
            exec_->free_mem(address_, bytes_);
            address_ = 0;
        }
    }

    u32 keep() {
        const u32 kept = address_;
        address_ = 0;
        return kept;
    }

    u32 address() const { return address_; }
    u32 bytes() const { return bytes_; }

private:
    Exec* exec_;
    u32 address_ = 0;
    u32 bytes_ = 0;
};

// A font held as if open, let go with the object unless it was kept.
class HeldFont {
public:
    // font is held already.
    HeldFont(Graphics& graphics, u32 font) : graphics_(&graphics), font_(font) {}
    ~HeldFont() { graphics_->let_go_font(font_); }

    HeldFont(const HeldFont&) = delete;
    HeldFont& operator=(const HeldFont&) = delete;

    // Another one, held already, in place of the font.
    void replace(u32 font) {
        graphics_->let_go_font(font_);
        font_ = font;
    }

    u32 keep() {
        const u32 kept = font_;
        font_ = 0;
        return kept;
    }

    u32 font() const { return font_; }

private:
    Graphics* graphics_;
    u32 font_;
};

// One height of a font on disk.
struct Size {
    Text file;  // from the directory of the contents file; none for an outline
    u32 y_size = 0;
    u32 style = 0;
    u32 flags = 0;
    std::vector<Tag> tags;
    bool outline = false;
};

// A font contents file and what it lists.
struct Family {
    Text dir;
    Text name;
    bool outline = false;   // it has an .otag file
    bool scalable = false;  // in any height
    std::vector<Size> sizes;
};

// What OpenDiskFont is asked for.
struct Request {
    explicit Request(Exec& exec) : attrs(exec) {}

    Text dir;       // the directory the name gives, if it gives one
    Text name;      // the name without it
    u32 y_size = 0;
    u32 style = 0;
    u32 flags = 0;
    u32 dpi = 0;    // TA_DeviceDPI, 0 for none
    bool no_memory = false;  // it could not be read for want of memory
    GuestBlock attrs;  // the TextAttr asked for, then room for the one weighed

    bool designed() const { return (flags & ndk::FPF_DESIGNED) != 0; }
};

constexpr u32 kWeighedAttr = 16;
constexpr u32 kRequestBytes = 32;

// One character of a font: where it is in the font's data and how the pen
// moves around it.
struct Glyph {
    u32 offset = 0;
    u32 width = 0;
    i32 space = 0;
    i32 kern = 0;
};

// A font's fields and tables without its bitmap.
struct Shape {
    u32 y_size = 0;
    u32 x_size = 0;
    u32 baseline = 0;
    u32 bold_smear = 1;
    u32 style = 0;
    u32 flags = 0;
    u32 lo_char = 0;
    u32 hi_char = 0;
    u32 modulo = 0;
    bool has_space = false;
    bool has_kern = false;
    std::vector<Glyph> glyphs;  // lo_char to hi_char, then the one for all others
    // A colour font's own fields.
    u32 planes = 1;
    u32 present = 1;  // a bit for each plane with data
    u32 colour_flags = 0;
    u32 foreground = 0;
    u32 low = 0;
    u32 high = 0;
    u32 plane_pick = 0;
    u32 plane_on_off = 0;
    bool has_colours = false;
    std::vector<u16> colours;

    bool colour() const { return (style & ndk::FSF_COLORFONT) != 0; }
};

// A font made in a block laid out as a segment, so that UnLoadSeg frees it.
struct Built {
    u32 seglist = 0;
    u32 header = 0;
    u32 font = 0;
    u32 data = 0;   // the segment's first byte
    u32 bytes = 0;  // from there
    u8* planes[kMaxPlanes]{};
    std::vector<u32> pointers;  // offsets from data of the addresses in it
};

// An .otag file in memory, its indirect tags made addresses.
struct Outline {
    explicit Outline(Exec& exec) : block(exec) {}

    GuestBlock block;
    u32 bytes = 0;
};

constexpr u32 kIndirect = 0x8000;
constexpr u32 kFileIdent = 0x80001001;
constexpr u32 kEngine = 0x80009002;

inline u8 folded(char c) {
    const u8 code = static_cast<u8>(c);
    const bool capital = (code >= 'A' && code <= 'Z') ||
                         (code >= 0xC0 && code <= 0xDE && code != 0xD7);
    return capital ? static_cast<u8>(code + 32) : code;
}

// Below, at or above 0 as a sorts before, with or after b, letter case aside.
inline i32 compare(const char* a, const char* b) {
    for (; *a != '\0' && folded(*a) == folded(*b); ++a, ++b) {
    }
    return i32{folded(*a)} - i32{folded(*b)};
}

inline bool ends_with(const Text& text, const char* end) {
    const Text tail(end);
    return text.size() >= tail.size() &&
           compare(text.c_str() + text.size() - tail.size(), end) == 0;
}

inline constexpr char kFontSuffix[] = ".font";
inline constexpr char kOutlineSuffix[] = ".otag";
inline constexpr char kFonts[] = "FONTS:";

// The name with the suffix in place of the ".font" it ends with.
inline Text with_suffix(const Text& name, const char* suffix) {
    Text out = name;
    if (ends_with(name, kFontSuffix)) {
        out.cut(name.size() - (sizeof kFontSuffix - 1));
    }
    out.add(suffix);
    return out;
}

inline Text joined(const char* dir, const char* name) {
    Text out(dir);
    if (!out.empty()) {
        const char last = out.c_str()[out.size() - 1];
        if (last != ':' && last != '/') {
            out.add('/');
        }
    }
    out.add(name);
    return out;
}

// The guest's string. False when it lies outside the guest's memory or is
// longer than any path dos takes.
inline bool read_text(Bus& b, u32 address, Text& out) {
    out = Text();
    if (address == 0) {
        return false;
    }
    char text[Dos::kMaxPath];
    if (!b.string(address, text, sizeof text)) {
        return false;
    }
    out.add(text);
    return true;
}

inline bool write_text(Bus& b, u32 address, const char* text) {
    u32 at = address;
    for (; *text != '\0'; ++text) {
        b.w8(at++, static_cast<u8>(*text));
    }
    b.w8(at, 0);
    return b.ok();
}

inline std::vector<Tag> read_tags(Bus& b, u32 list) {
    std::vector<Tag> out;
    u32 budget = tags::kMaxTagItems;
    while (const u32 item = tags::next(b, list, budget)) {
        out.push_back(Tag{b.r32(item), b.r32(item + 4)});
    }
    return out;
}

inline u32 device_dpi(const std::vector<Tag>& tags) {
    for (const Tag& t : tags) {
        if (t.tag == kDeviceDpi && t.data >> 16 != 0 && (t.data & 0xFFFF) != 0) {
            return t.data;
        }
    }
    return 0;
}

constexpr u32 kSquareDpi = 72u << 16 | 72;

// Whether dots of both resolutions have the same shape. A font that names
// none has square dots; a request that names none takes any.
inline bool same_aspect(u32 wanted, u32 has) {
    if (wanted == 0) {
        return true;
    }
    if (has == 0) {
        has = kSquareDpi;
    }
    return u64{wanted >> 16} * (has & 0xFFFF) == u64{has >> 16} * (wanted & 0xFFFF);
}

}

namespace hombre {

struct DiskFont::Loaded {
    u32 font = 0;
    u32 seglist = 0;
    u32 name = 0;  // a block of its own for a name the header has no room for
    u32 name_bytes = 0;
    diskfont_detail::Text path;  // of the file it came from
    bool any_dots = false;       // made for a request that named no shape of dots
};

struct DiskFont::Listing {
    diskfont_detail::Text dir;
    u32 days = 0;
    u32 minutes = 0;
    u32 ticks = 0;
    std::vector<diskfont_detail::Text> files;
    std::vector<diskfont_detail::Family> families;

    // The directory with the date and the files of the other.
    bool same_directory(const Listing& o) const {
        const auto same = [](const diskfont_detail::Text& x, const diskfont_detail::Text& y) {
            return diskfont_detail::compare(x.c_str(), y.c_str()) == 0;
        };
        return same(dir, o.dir) && days == o.days && minutes == o.minutes && ticks == o.ticks &&
               std::equal(files.begin(), files.end(), o.files.begin(), o.files.end(), same);
    }
};

struct DiskFont::State {
    diskfont_detail::Text env;  // ENV:diskfont as last read
    std::vector<Loaded> loaded;
    std::vector<Listing> cache;
};

}
