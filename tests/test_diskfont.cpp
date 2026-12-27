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

// diskfont.library with fonts the test makes: bitmap fonts as program files,
// and an outline font whose engine is a library of the test's.

#include "libs/diskfont/diskfont.hpp"
#include "libs/dos/dos.hpp"
#include "libs/dos/dos_lvo.hpp"
#include "libs/exec/exec.hpp"
#include "libs/exec/exec_lvo.hpp"
#include "libs/gfx.hpp"
#include "libs/graphics/graphics.hpp"
#include "libs/graphics/graphics_lvo.hpp"
#include "libs/intuition/intuition.hpp"
#include "libs/intuition/intuition_lvo.hpp"
#include "table_memory.hpp"
#include "check.hpp"
#include "guest_rig.hpp"
#include "ofs_writer.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace guest_rig;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;
constexpr u32 kAttr = kData + 0x400;
constexpr u32 kTags = kData + 0x500;
constexpr u32 kBuffer = kData + 0x1000;
constexpr u32 kFreeStart = 0x10000;

constexpr u32 kDeviceDpi = 0x80000001;
constexpr u32 kDesigned = FPF_DESIGNED | FPF_DISKFONT;

Jit g_jit;
Exec g_exec;
Dos g_dos;
DisplayState g_display;
Graphics g_graphics;
Intuition g_intuition;
DiskFont g_diskfont;

using Bytes = std::vector<u8>;
using TagList = std::vector<std::pair<u32, u32>>;

void put(Bytes& out, u32 value, u32 bytes) {
    for (u32 i = bytes; i-- != 0;) {
        out.push_back(i < 4 ? static_cast<u8>(value >> (i * 8)) : 0);
    }
}

void set32(Bytes& out, usize at, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        out[at + i] = static_cast<u8>(value >> (24 - i * 8));
    }
}

// A font of the characters A and B, both rows x rows / 2 pixels: A with its
// left column set, B with its top row set, and an empty one for the others.
struct FontFile {
    u32 rows = 8;
    u32 style = 0;
    u32 flags = kDesigned;
    TagList tags{};
    u32 planes = 1;
};

constexpr u32 kFileHead = 8 * 4;    // the hunk file before its data
constexpr u32 kTextFont = 4 + 54;   // in the data

Bytes font_file(const FontFile& f) {
    const u32 wide = f.rows / 2;
    const bool colour = (f.style & FSF_COLORFONT) != 0;
    const u32 locs = kTextFont + (colour ? 96 : 52);
    const u32 spaces = locs + 3 * 4;
    const u32 kerns = spaces + 3 * 2;
    const u32 list = kerns + 3 * 2;
    const u32 modulo = (wide * 2 + 15) / 16 * 2;
    const u32 bits = list + (f.tags.empty() ? 0 : static_cast<u32>(f.tags.size() + 1) * 8);
    std::vector<u32> pointers = {4 + 10, kTextFont + 10, kTextFont + 34, kTextFont + 40,
                                 kTextFont + 44, kTextFont + 48};
    Bytes d;
    put(d, 0x70004E75, 4);
    put(d, 0, 10);
    put(d, 4 + 22, 4);  // the header's name
    put(d, 0x0F80, 2);
    put(d, 1, 2);
    put(d, f.tags.empty() ? 0 : list, 4);
    put(d, 0, 32);
    put(d, 0, 10);
    put(d, 4 + 22, 4);  // the font's name
    put(d, 0, 6);
    put(d, f.rows, 2);
    put(d, f.style | (f.tags.empty() ? 0 : FSF_TAGGED), 1);
    put(d, f.flags, 1);
    put(d, wide, 2);
    put(d, f.rows * 3 / 4, 2);
    put(d, 1, 2);
    put(d, 0, 2);
    put(d, 'A', 1);
    put(d, 'B', 1);
    put(d, bits, 4);
    put(d, modulo, 2);
    put(d, locs, 4);
    put(d, spaces, 4);
    put(d, kerns, 4);
    if (colour) {
        put(d, 1, 2);
        put(d, f.planes, 1);
        put(d, 1, 1);
        put(d, 0x0003FF00, 4);
        put(d, 0, 4);
        for (u32 p = 0; p < 8; ++p) {
            put(d, p < f.planes ? bits + p * modulo * f.rows : 0, 4);
            if (p < f.planes) {
                pointers.push_back(kTextFont + 64 + p * 4);
            }
        }
    }
    for (const u32 v : {0u, wide, wide, wide, 0u, 0u}) {
        put(d, v, 2);
    }
    for (const u32 v : {wide + 1, wide + 1, wide, 0u, 0u, 0u}) {
        put(d, v, 2);
    }
    if (!f.tags.empty()) {
        pointers.push_back(4 + 18);
        for (const auto& [tag, data] : f.tags) {
            put(d, tag, 4);
            put(d, data, 4);
        }
        put(d, 0, 8);
    }
    for (u32 p = 0; p < f.planes; ++p) {
        for (u32 y = 0; y < f.rows; ++y) {
            Bytes row(modulo);
            const auto set = [&row](u32 x) { row[x / 8] |= static_cast<u8>(0x80 >> x % 8); };
            set(0);
            for (u32 x = 0; y == 0 && x < wide; ++x) {
                set(wide + x);
            }
            d.insert(d.end(), row.begin(), row.end());
        }
    }
    while (d.size() % 4 != 0) {
        d.push_back(0);
    }
    const u32 longs = static_cast<u32>(d.size() / 4);
    Bytes out;
    for (const u32 v : {0x3F3u, 0u, 1u, 0u, 0u, longs, 0x3E9u, longs}) {
        put(out, v, 4);
    }
    out.insert(out.end(), d.begin(), d.end());
    put(out, 0x3EC, 4);
    put(out, static_cast<u32>(pointers.size()), 4);
    put(out, 0, 4);
    for (const u32 at : pointers) {
        put(out, at, 4);
    }
    put(out, 0, 4);
    put(out, 0x3F2, 4);
    return out;
}

struct Entry {
    std::string file;
    u32 rows;
    u32 style = 0;
    u32 flags = kDesigned;
    TagList tags{};
};

Bytes contents_file(const std::vector<Entry>& entries, u32 id = 0x0F00) {
    Bytes out;
    put(out, id, 2);
    put(out, static_cast<u32>(entries.size()), 2);
    for (const Entry& e : entries) {
        Bytes item(256);
        std::copy(e.file.begin(), e.file.end(), item.begin());
        if (!e.tags.empty()) {
            const usize count = e.tags.size() + 1;
            usize at = 256 - count * 8;
            for (const auto& [tag, data] : e.tags) {
                set32(item, at, tag);
                set32(item, at + 4, data);
                at += 8;
            }
            item[254] = static_cast<u8>(count >> 8);
            item[255] = static_cast<u8>(count);
        }
        put(item, e.rows, 2);
        put(item, e.style, 1);
        put(item, e.flags, 1);
        out.insert(out.end(), item.begin(), item.end());
    }
    return out;
}

void write(const std::string& path, const Bytes& bytes) {
    u32 error = 0;
    CHECK(g_dos.write_file(path.c_str(), bytes.data(), static_cast<u32>(bytes.size()), error));
}

void drawer(const std::string& path) {
    u32 error = 0;
    CHECK(g_dos.make_dir(path.c_str(), error));
}

// The font engine of the outline tests. Every character but 0xA5 is a solid
// block half as wide as the font is high, standing a quarter below the
// baseline, with one empty column before and after it.
struct Engine {
    u32 opens = 0;
    u32 closes = 0;
    u32 height = 0;
    u32 dpi = 0;
    u32 shear = 0;
    u32 code = 0;
    u32 maps_out = 0;
    u32 map = 0;
    std::string path;
    bool refuse_embolden = false;
    u32 strange_tag = 0;
    // A character map to give in place of the solid block, for the character
    // odd_code or, with odd_code 0, for all.
    bool odd = false;
    u32 odd_code = 0;
    u32 odd_width = 0;
    u32 odd_rows = 0;
    bool dies = false;  // the program ends while the engine draws
};
Engine g_engine;

u32 g_engine_library = 0;

constexpr u32 kEngineHandle = 0x00ABCDE0;

void engine_open(void*, Machine& m) {
    ++g_engine.opens;
    m.cpu.d[0] = kEngineHandle;
}

void engine_close(void*, Machine& m) {
    CHECK_EQ(m.cpu.a[0], kEngineHandle);
    ++g_engine.closes;
}

void engine_set(void*, Machine& m) {
    native::Bus b(m);
    CHECK_EQ(m.cpu.a[0], kEngineHandle);
    u32 error = 0;
    for (u32 at = m.cpu.a[1]; b.r32(at) != 0; at += 8) {
        const u32 tag = b.r32(at);
        const u32 data = b.r32(at + 4);
        switch (tag) {
        case 0x80000001: g_engine.dpi = data; break;
        case 0x80000008: g_engine.height = data; break;
        case 0x8000000A: g_engine.shear = data; break;
        case 0x8000000E: error = g_engine.refuse_embolden && data != 0 ? 2 : error; break;
        case 0x80000011: g_engine.code = data; break;
        case 0x80008014: {
            char path[256];
            CHECK(b.string(data, path, sizeof path));
            g_engine.path = path;
            break;
        }
        case 0x80008015: CHECK_EQ(b.r32(data), 0x80001001u); break;
        case 0x80000101: g_engine.strange_tag = data; break;
        default: break;
        }
    }
    m.cpu.d[0] = error;
}

void engine_obtain(void*, Machine& m) {
    native::Bus b(m);
    const u32 at = m.cpu.a[1];
    if (b.r32(at) != 0x80008020 || g_engine.code == 0xA5) {
        m.cpu.d[0] = 12;
        return;
    }
    if (g_engine.dies) {
        m.cpu.exit = ExitReason::Break;
        return;
    }
    if (g_engine.odd && (g_engine.odd_code == 0 || g_engine.odd_code == g_engine.code)) {
        const u32 map = g_engine.map;
        b.w16(map, (g_engine.odd_width + 15) / 16 * 2);
        b.w16(map + 2, g_engine.odd_rows);
        b.w16(map + 4, 0);
        b.w16(map + 6, 0);
        b.w16(map + 8, g_engine.odd_width);
        b.w16(map + 10, g_engine.odd_rows);
        b.w16(map + 20, 0x8000);
        b.w16(map + 22, 0);
        b.w16(map + 24, 0x7FFF);
        b.w32(map + 32, map + 64);
        b.w32(b.r32(at + 4), map);
        ++g_engine.maps_out;
        m.cpu.d[0] = 0;
        return;
    }
    // Twice as many dots across to the inch make the block twice as wide.
    const u32 rows = g_engine.height >> 16;
    const u32 wide = rows / 2 * (g_engine.dpi >> 16) / (g_engine.dpi & 0xFFFF);
    const u32 modulo = (wide + 2 + 31) / 32 * 4;
    const u32 map = g_engine.map;
    b.w16(map, modulo);
    b.w16(map + 2, rows);
    b.w16(map + 4, 1);
    b.w16(map + 6, 0);
    b.w16(map + 8, wide);
    b.w16(map + 10, rows);
    b.w16(map + 20, 0);
    b.w16(map + 22, rows - rows / 4);
    b.w16(map + 24, wide + 2);
    b.w32(map + 32, map + 64);
    for (u32 y = 0; y < rows; ++y) {
        for (u32 x = 0; x < modulo; ++x) {
            b.w8(map + 64 + y * modulo + x, 0);
        }
        for (u32 x = 1; x <= wide; ++x) {
            const u32 byte = map + 64 + y * modulo + x / 8;
            b.w8(byte, b.r8(byte) | 0x80 >> x % 8);
        }
    }
    b.w32(b.r32(at + 4), map);
    ++g_engine.maps_out;
    m.cpu.d[0] = 0;
}

void engine_release(void*, Machine& m) {
    --g_engine.maps_out;
    m.cpu.d[0] = 0;
}

struct OtagTag {
    u32 tag;
    u32 data;
};

Bytes otag_file(const std::vector<u32>& sizes, const std::vector<OtagTag>& more = {}) {
    const std::string engine = "testengine";
    const u32 tag_bytes = static_cast<u32>(5 + more.size()) * 8;
    const u32 sizes_at = tag_bytes;
    const u32 name_at = sizes_at + 2 + static_cast<u32>(sizes.size()) * 2;
    const u32 total = name_at + static_cast<u32>(engine.size()) + 1;
    Bytes out;
    put(out, 0x80001001, 4);
    put(out, total, 4);
    put(out, 0x80009002, 4);
    put(out, name_at, 4);
    put(out, 0x80009020, 4);
    put(out, sizes_at, 4);
    put(out, 0x80001011, 4);
    put(out, 0x00010001, 4);
    for (const OtagTag& t : more) {
        put(out, t.tag, 4);
        put(out, t.data, 4);
    }
    put(out, 0, 8);
    put(out, static_cast<u32>(sizes.size()), 2);
    for (const u32 s : sizes) {
        put(out, s, 2);
    }
    out.insert(out.end(), engine.begin(), engine.end());
    out.push_back(0);
    return out;
}

u64 g_ticks = 1000;  // the clock of dos, 50 to the second

class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec), image_(build_adf("TestDisk", false, {})) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(adf_mount(image_.data(), image_.size(), volume_) == FsError::Ok);
        CHECK(g_dos.init(m, g_exec, volume_, nullptr, nullptr));
        g_dos.set_clock([] { return g_ticks; });
        g_display = DisplayState{};
        CHECK(g_graphics.init(m, g_exec, g_display));
        CHECK(g_diskfont.init(m, g_exec, g_dos, g_graphics));
        m.cpu.a[7] = kStack;
        drawer("RAM:Fonts");
        drawer("RAM:Fonts/test");
        assign("RAM:Fonts", dos_lvo::AssignLock);
        g_engine = Engine{};
        g_engine.map = g_exec.raw_alloc(0x8000, MEMF_PUBLIC | MEMF_CLEAR);
        static const NativeVector fns[] = {
            {nullptr, nullptr},        {nullptr, nullptr},        {nullptr, nullptr},
            {nullptr, nullptr},        {engine_open, "Open"},     {engine_close, "Close"},
            {engine_set, "Set"},       {engine_obtain, "Obtain"}, {engine_release, "Release"},
        };
        g_engine_library = g_exec.make_native_library("testengine.library", 1, fns, 9);
        CHECK(g_engine_library != 0);
    }

    void assign(const std::string& path, u32 lvo) {
        const u32 lock = g_dos.lock_path(path.c_str());
        CHECK(lock != 0);
        m.cpu.d[1] = str(kData, "FONTS");
        m.cpu.d[2] = lock;
        CHECK(result(g_dos.dos_base(), lvo) != 0);
    }

    u32 result(u32 base, u32 lvo) {
        m.cpu.a[7] = kStack;
        CHECK_EQ(call_to_halt(kCall, base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

    u32 font_call(u32 lvo, u32 a0 = 0, u32 a1 = 0, u32 d0 = 0, u32 d1 = 0, u32 a2 = 0,
                  u32 d2 = 0) {
        m.cpu.a[0] = a0;
        m.cpu.a[1] = a1;
        m.cpu.a[2] = a2;
        m.cpu.d[0] = d0;
        m.cpu.d[1] = d1;
        m.cpu.d[2] = d2;
        return result(g_diskfont.base(), lvo);
    }

    u32 attr(const std::string& name, u32 rows, u32 style = 0, u32 flags = 0,
             const TagList& tags = {}) {
        put32(kAttr, str(kData, name));
        put16(kAttr + 4, rows);
        put8(kAttr + 6, style | (tags.empty() ? 0 : FSF_TAGGED));
        put8(kAttr + 7, flags);
        put32(kAttr + 8, tags.empty() ? 0 : list(tags));
        return kAttr;
    }

    u32 list(const TagList& items) {
        u32 at = kTags;
        for (const auto& [tag, data] : items) {
            put32(at, tag);
            put32(at + 4, data);
            at += 8;
        }
        put32(at, 0);
        return kTags;
    }

    u32 open(const std::string& name, u32 rows, u32 style = 0, u32 flags = 0,
             const TagList& tags = {}) {
        return font_call(diskfont_lvo::OpenDiskFont, attr(name, rows, style, flags, tags));
    }

    void close(u32 font) {
        m.cpu.a[1] = font;
        result(g_graphics.graphics_base(), graphics_lvo::CloseFont);
    }

    // Puts the code on the vector of graphics.library in place of what it had,
    // which is returned.
    u32 patch(u32 lvo, u32 at, std::initializer_list<u16> words) {
        code(at, words);
        m.cpu.a[1] = g_graphics.graphics_base();
        m.cpu.a[0] = 0u - lvo;
        m.cpu.d[0] = at;
        return result(g_exec.exec_base(), exec_lvo::SetFunction);
    }

    u32 avail_mem() {
        m.cpu.d[1] = 0;
        return result(g_exec.exec_base(), exec_lvo::AvailMem);
    }

    // A pixel of a character as Text would find it.
    bool pixel(u32 font, u32 c, u32 x, u32 y, u32 data = 0) const {
        const u32 loc = get32(font + tf_CharLoc) + (c - get8(font + tf_LoChar)) * 4;
        const u32 at = get16(loc) + x;
        data = data != 0 ? data : get32(font + tf_CharData);
        CHECK(x < get16(loc + 2));
        return (get8(data + y * get16(font + tf_Modulo) + at / 8) >> (7 - at % 8) & 1) != 0;
    }

    u32 width(u32 font, u32 c) const {
        return get16(get32(font + tf_CharLoc) + (c - get8(font + tf_LoChar)) * 4 + 2);
    }

    i32 word_of(u32 table, u32 font, u32 c) const {
        return static_cast<i16>(
            get16(get32(font + table) + (c - get8(font + tf_LoChar)) * 2));
    }

private:
    Bytes image_;
    AdfVolume volume_{};
};

// test.font in 8 and 16 rows.
void two_sizes() {
    write("RAM:Fonts/test/8", font_file({}));
    write("RAM:Fonts/test/16", font_file({.rows = 16}));
    write("RAM:Fonts/test.font", contents_file({{"test/8", 8}, {"test/16", 16}}));
}

void the_library_has_version_60_and_every_function() {
    Rig r;
    r.m.cpu.a[1] = r.str(kData, "diskfont.library");
    r.m.cpu.d[0] = 47;
    CHECK_EQ(r.result(g_exec.exec_base(), exec_lvo::OpenLibrary), g_diskfont.base());
    CHECK_EQ(r.get16(g_diskfont.base() + LIB_VERSION), 60u);
    // Null pointers are answered, not followed, by all that open or make.
    for (u32 lvo = diskfont_lvo::OpenDiskFont; lvo <= diskfont_lvo::Last; lvo += 6) {
        if (lvo != diskfont_lvo::AvailFonts) {
            r.font_call(lvo);
        }
    }
}

void a_designed_font_is_loaded_once() {
    Rig r;
    two_sizes();
    const u32 font = r.open("test.font", 8);
    CHECK(font != 0);
    CHECK_EQ(r.get16(font + tf_YSize), 8u);
    CHECK_EQ(r.get16(font + tf_Accessors), 1u);
    CHECK(r.read_str(r.get32(font + LN_NAME)) == "test.font");
    CHECK_EQ(r.get8(font + tf_Flags), kDesigned);
    CHECK(r.pixel(font, 'A', 0, 7) && !r.pixel(font, 'A', 1, 7));
    CHECK(r.pixel(font, 'B', 3, 0) && !r.pixel(font, 'B', 3, 1));
    CHECK_EQ(r.open("TEST.font", 8), font);
    CHECK_EQ(r.get16(font + tf_Accessors), 2u);
    // Now graphics.library knows it too.
    r.m.cpu.a[0] = r.attr("test.font", 8);
    CHECK_EQ(r.result(g_graphics.graphics_base(), graphics_lvo::OpenFont), font);
    CHECK_EQ(r.open("none.font", 8), 0u);
    CHECK_EQ(r.open("test.font", 0), 0u);
}

// A font in memory has tags of its own, a struct TextAttr has no room for
// them: what follows it must not be taken for their address.
void the_attributes_of_an_open_font_open_it_again() {
    Rig r;
    two_sizes();
    const u32 font = r.open("test.font", 16);
    const u32 rp = kData + 0x700;
    const u32 attr = kData + 0x780;
    r.put32(rp + rp_Font, font);
    r.put32(attr + 8, 0x746F7061);
    r.m.cpu.a[1] = rp;
    r.m.cpu.a[0] = attr;
    r.result(g_graphics.graphics_base(), graphics_lvo::AskFont);
    CHECK_EQ(r.font_call(diskfont_lvo::OpenDiskFont, attr), font);

    CHECK(g_intuition.init(r.m, g_exec, g_graphics, g_display));
    r.m.cpu.a[0] = 0;
    r.m.cpu.a[1] = r.list({{SA_Width, 320},
                           {SA_Height, 200},
                           {SA_Depth, 2},
                           {SA_Font, r.attr("test.font", 16)}});
    const u32 screen = r.result(g_intuition.intuition_base(), intuition_lvo::OpenScreenTagList);
    CHECK(screen != 0);
    CHECK_EQ(r.get32(screen + sc_RastPort + rp_Font), font);
    CHECK_EQ(r.font_call(diskfont_lvo::OpenDiskFont, r.get32(screen + sc_Font)), font);
}

void a_path_in_the_name_is_followed() {
    Rig r;
    drawer("RAM:Mine");
    drawer("RAM:Mine/own");
    write("RAM:Mine/own/8", font_file({}));
    write("RAM:Mine/own.font", contents_file({{"own/8", 8}}));
    const u32 font = r.open("RAM:Mine/own.font", 8);
    CHECK(font != 0);
    CHECK(r.read_str(r.get32(font + LN_NAME)) == "own.font");
    CHECK_EQ(r.open("own.font", 8), font);
}

void a_designed_font_is_all_that_is_given_when_asked_for() {
    Rig r;
    two_sizes();
    const u32 scaled = r.open("test.font", 13);
    CHECK_EQ(r.get16(scaled + tf_YSize), 13u);
    const u32 near = r.open("test.font", 13, 0, FPF_DESIGNED);
    CHECK_EQ(r.get16(near + tf_YSize), 16u);
    CHECK_EQ(r.get16(r.open("test.font", 10, 0, FPF_DESIGNED) + tf_YSize), 8u);
}

void another_height_is_scaled_and_kept() {
    Rig r;
    two_sizes();
    const u32 font = r.open("test.font", 32);
    CHECK(font != 0);
    CHECK_EQ(r.get16(font + tf_YSize), 32u);
    CHECK_EQ(r.get16(font + tf_XSize), 16u);
    CHECK_EQ(r.get16(font + tf_Baseline), 24u);
    CHECK_EQ(r.get8(font + tf_Flags) & kDesigned, FPF_DISKFONT);
    CHECK_EQ(r.width(font, 'A'), 16u);
    CHECK_EQ(r.word_of(tf_CharSpace, font, 'A'), 18);
    CHECK(r.pixel(font, 'A', 1, 31) && !r.pixel(font, 'A', 2, 31));
    CHECK(r.pixel(font, 'B', 15, 1) && !r.pixel(font, 'B', 15, 2));
    CHECK_EQ(r.open("test.font", 32), font);
    // The one it was made from is not held.
    const u32 source = r.open("test.font", 16);
    CHECK_EQ(r.get16(source + tf_Accessors), 1u);
    // topaz is only in memory, and is scaled as well.
    const u32 topaz = r.open("topaz.font", 23);
    CHECK_EQ(r.get16(topaz + tf_YSize), 23u);
}

void dots_of_another_shape_change_the_width() {
    Rig r;
    two_sizes();
    const TagList wide = {{kDeviceDpi, 144u << 16 | 72}};
    const u32 font = r.open("test.font", 8, 0, 0, wide);
    CHECK(font != 0);
    CHECK_EQ(r.get16(font + tf_YSize), 8u);
    CHECK_EQ(r.get16(font + tf_XSize), 8u);
    CHECK_EQ(r.open("test.font", 8, 0, 0, wide), font);
    const u32 square = r.open("test.font", 8, 0, 0, {{kDeviceDpi, 50u << 16 | 50}});
    CHECK(square != font);
    CHECK_EQ(r.get16(square + tf_XSize), 4u);
}

void a_tagged_colour_font_keeps_its_planes_and_tags() {
    Rig r;
    const TagList tags = {{kDeviceDpi, 72u << 16 | 72}, {0x80001234, 5}};
    const u32 style = FSF_COLORFONT;
    write("RAM:Fonts/test/8", font_file({.style = style, .tags = tags, .planes = 2}));
    write("RAM:Fonts/test.font",
          contents_file({{"test/8", 8, style | FSF_TAGGED, kDesigned, tags}}, 0x0F02));
    const u32 font = r.open("test.font", 8, style);
    CHECK(font != 0);
    CHECK_EQ(r.get8(font + tf_Style), style | FSF_TAGGED);
    const u32 list = g_graphics.font_tags(font);
    CHECK_EQ(r.get32(list + 8), 0x80001234u);
    CHECK_EQ(r.get32(list + 12), 5u);
    const u32 scaled = r.open("test.font", 16, style);
    CHECK_EQ(r.get8(scaled + 54), 2u);
    const u32 second = r.get32(scaled + 64 + 4);
    CHECK(second != 0 && second != r.get32(scaled + 64));
    CHECK(r.pixel(scaled, 'A', 1, 15, second) && !r.pixel(scaled, 'A', 2, 15, second));
}

// Whatever is wrong with a font file, opening it only fails.
void damaged_files_are_refused() {
    Rig r;
    const Bytes good = font_file({.style = FSF_COLORFONT, .tags = {{0x80001234, 5}}, .planes = 2});
    const Bytes list = contents_file({{"test/8", 8}});
    write("RAM:Fonts/test.font", list);
    for (usize length = 0; length < good.size(); length += 3) {
        write("RAM:Fonts/test/8", Bytes(good.begin(), good.begin() + static_cast<long>(length)));
        CHECK_EQ(r.open("test.font", 8, 0, FPF_DESIGNED), 0u);
    }
    // Tables that point outside the file, or need more than it has.
    const std::vector<std::pair<u32, u32>> faults = {
        {kTextFont + 20, 0xFFFF0040}, {kTextFont + 34, 0x7FFFFF00}, {kTextFont + 38, 0xFFFF0000},
        {kTextFont + 40, 0x00FFFFF0}, {kTextFont + 40, 0x00000061}, {kTextFont + 44, 0xFFFFFFF0},
        {kTextFont + 48, 0x00400000}, {kTextFont + 52, 0x0001FF00}, {kTextFont + 60, 0x00500000},
        {kTextFont + 68, 0x00600000}, {4 + 14, 0x12340000},
    };
    for (const auto& [at, value] : faults) {
        Bytes bad = good;
        set32(bad, kFileHead + at, value);
        write("RAM:Fonts/test/8", bad);
        CHECK_EQ(r.open("test.font", 8, 0, FPF_DESIGNED), 0u);
    }
    Bytes stray = good;
    set32(stray, kFileHead + 4 + 18, 0x00700000);  // its tags elsewhere
    write("RAM:Fonts/test/8", stray);
    CHECK(r.open("test.font", 8, 0, FPF_DESIGNED) != 0);

    // The contents file cut short, and with more entries than it holds.
    write("RAM:Fonts/test/8", good);
    for (usize length = 0; length < list.size(); length += 13) {
        write("RAM:Fonts/other.font",
              Bytes(list.begin(), list.begin() + static_cast<long>(length)));
        CHECK_EQ(r.open("other.font", 8, 0, FPF_DESIGNED), 0u);
    }
    Bytes many = list;
    many[2] = 0xFF;
    write("RAM:Fonts/other.font", many);
    CHECK(r.open("other.font", 8) != 0);
}

// A file that is not sound gives way to the next best one.
void a_damaged_size_gives_way_to_another() {
    Rig r;
    two_sizes();
    write("RAM:Fonts/test/16", Bytes(40));
    const u32 font = r.open("test.font", 16);
    CHECK_EQ(r.get16(font + tf_YSize), 16u);
    CHECK_EQ(r.get8(font + tf_Flags) & FPF_DESIGNED, 0u);
}

struct Listed {
    u32 type;
    std::string name;
    u32 rows;
    u32 style;
    u32 flags;
    u32 tags;
};

std::vector<Listed> avail(Rig& r, u32 flags) {
    const u32 missing = r.font_call(diskfont_lvo::AvailFonts, kBuffer, 0, 0, flags);
    CHECK(missing != 0);
    CHECK(r.font_call(diskfont_lvo::AvailFonts, kBuffer, 0, missing - 1, flags) == 1u);
    CHECK_EQ(r.get16(kBuffer), 0u);
    r.put32(kBuffer + missing, 0x5AA51234);
    CHECK_EQ(r.font_call(diskfont_lvo::AvailFonts, kBuffer, 0, missing, flags), 0u);
    CHECK_EQ(r.get32(kBuffer + missing), 0x5AA51234u);
    const bool tagged = (flags & 0x10000) != 0;
    std::vector<Listed> out;
    for (u32 i = 0; i < r.get16(kBuffer); ++i) {
        const u32 at = kBuffer + 2 + i * (tagged ? 14 : 10);
        out.push_back({r.get16(at), r.read_str(r.get32(at + 2)), r.get16(at + 6), r.get8(at + 8),
                       r.get8(at + 9), tagged ? r.get32(at + 10) : 0});
    }
    return out;
}

u32 count_of(const std::vector<Listed>& fonts, const std::string& name) {
    u32 n = 0;
    for (const Listed& f : fonts) {
        n += f.name == name ? 1 : 0;
    }
    return n;
}

void avail_fonts_lists_memory_and_disk() {
    Rig r;
    const TagList tags = {{kDeviceDpi, 72u << 16 | 72}};
    two_sizes();
    write("RAM:Fonts/alfa.font",
          contents_file({{"alfa/9", 9, FSF_BOLD | FSF_TAGGED, kDesigned, tags}}, 0x0F02));
    write("RAM:Fonts/line.font", contents_file({}, 0x0F03));
    write("RAM:Fonts/line.otag", otag_file({10, 20}, {{0x80001015, 200}}));

    std::vector<Listed> fonts = avail(r, 0x02);
    CHECK_EQ(fonts.size(), 5u);
    CHECK_EQ(count_of(fonts, "test.font"), 2u);
    CHECK_EQ(count_of(fonts, "line.font"), 2u);
    for (const Listed& f : fonts) {
        CHECK_EQ(f.type, 2u);
        CHECK_EQ(f.style & FSF_TAGGED, 0u);
        if (f.name == "line.font") {
            CHECK_EQ(f.style, FSF_BOLD);
        }
    }
    fonts = avail(r, 0x10002);
    for (const Listed& f : fonts) {
        const bool has = f.name == "alfa.font";
        CHECK_EQ((f.style & FSF_TAGGED) != 0, has);
        CHECK_EQ(f.tags != 0, has);
        if (has) {
            CHECK_EQ(f.tags & 1, 0u);
            CHECK_EQ(r.get32(f.tags), kDeviceDpi);
            CHECK_EQ(r.get32(f.tags + 4), 72u << 16 | 72);
            CHECK_EQ(r.get32(f.tags + 8), 0u);
        }
    }
    CHECK_EQ(count_of(avail(r, 0x0A), "line.font"), 0u);  // AFF_BITMAP
    fonts = avail(r, 0x12);                               // AFF_OTAG
    CHECK_EQ(fonts.size(), 2u);
    fonts = avail(r, 0x16);  // and AFF_SCALED: the outline in any height
    CHECK_EQ(fonts.size(), 3u);
    CHECK_EQ(fonts[2].rows, 0u);
    u32 types = 0;
    for (const Listed& f : avail(r, 0x42)) {  // AFF_TYPE
        types |= 1u << (f.type & 0x1F);
        CHECK_EQ(f.type == 0x16, f.rows == 0);
    }
    CHECK_EQ(types, 1u << 0x0A | 1u << 0x12 | 1u << 0x16);

    // Scaled fonts in memory only when asked for.
    const usize before = avail(r, 0x01).size();
    CHECK(r.open("test.font", 11) != 0);
    CHECK_EQ(avail(r, 0x01).size(), before + 1);  // the one it was made from
    CHECK_EQ(avail(r, 0x05).size(), before + 2);
}

// A tag count that does not fit between the file name and the end of the
// entry gives a font without tags.
void a_tag_count_too_large_is_no_tag_list() {
    for (const u32 count : {32u, 33u, 64u, 0xFFFFu}) {
        Rig r;
        const TagList tags = {{kDeviceDpi, 72u << 16 | 72}};
        Bytes file = contents_file({{"alfa/9", 9, 0, kDesigned, tags},
                                    {"alfa/12", 12, 0, kDesigned, tags}},
                                   0x0F02);
        for (const usize entry : {usize{4}, usize{4 + 260}}) {
            file[entry + 254] = static_cast<u8>(count >> 8);
            file[entry + 255] = static_cast<u8>(count);
        }
        write("RAM:Fonts/alfa.font", file);
        u32 seen = 0;
        for (const Listed& f : avail(r, 0x10002)) {
            if (f.name == "alfa.font") {
                ++seen;
                CHECK_EQ(f.tags, 0u);
                CHECK_EQ(f.style & FSF_TAGGED, 0u);
            }
        }
        CHECK_EQ(seen, 2u);
    }
}

void every_directory_of_fonts_counts() {
    Rig r;
    two_sizes();
    drawer("RAM:More");
    drawer("RAM:More/extra");
    write("RAM:More/extra/8", font_file({}));
    write("RAM:More/extra.font", contents_file({{"extra/8", 8}}));
    CHECK_EQ(r.open("extra.font", 8), 0u);
    r.assign("RAM:More", dos_lvo::AssignAdd);
    CHECK(r.open("extra.font", 8) != 0);
    CHECK(r.open("test.font", 8) != 0);
    CHECK_EQ(avail(r, 0x02).size(), 3u);
}

void the_settings_sort_and_cache_the_list() {
    Rig r;
    two_sizes();
    write("RAM:Fonts/Alfa.font", contents_file({{"alfa/9", 9}}));
    constexpr u32 kBase = 0x8B000000;
    const auto get = [&r](u32 n) { return r.font_call(diskfont_lvo::GetDiskFontCtrl, 0, 0, kBase + n); };
    const auto set = [&r](const TagList& tags) {
        r.font_call(diskfont_lvo::SetDiskFontCtrlA, r.list(tags));
    };
    CHECK_EQ(get(1), 72u);
    CHECK_EQ(get(3), 100u);
    CHECK_EQ(get(5), 0u);
    CHECK_EQ(get(8), 4u);
    set({{kBase + 1, 90}, {kBase + 2, 0}, {kBase + 6, 1}, {kBase + 8, 111}});
    CHECK_EQ(get(1), 90u);
    CHECK_EQ(get(2), 72u);
    CHECK_EQ(get(8), 4u);
    std::vector<Listed> fonts = avail(r, 0x02);
    CHECK(fonts[0].name == "Alfa.font");
    CHECK_EQ(fonts[1].rows, 8u);
    CHECK_EQ(fonts[2].rows, 16u);

    // The variable counts once its text changes.
    CHECK(g_dos.set_var("diskfont", "charset=111 cache=yes descending XDPI 100", GVF_GLOBAL_ONLY));
    CHECK_EQ(get(1), 100u);
    CHECK_EQ(get(5), 1u);
    CHECK_EQ(get(6), 0xFFFFFFFFu);
    fonts = avail(r, 0x02);
    CHECK_EQ(fonts[0].rows, 8u);
    CHECK(fonts[2].name == "Alfa.font");
    // What the cache holds serves until the directory's date changes.
    write("RAM:Fonts/Alfa.font", contents_file({{"alfa/9", 9}, {"alfa/10", 10}}));
    CHECK_EQ(avail(r, 0x02).size(), 3u);
    g_ticks += 50;
    write("RAM:Fonts/beta.font", contents_file({{"beta/9", 9}}));
    CHECK_EQ(avail(r, 0x02).size(), 5u);
    set({{kBase + 1, 50}});
    CHECK_EQ(get(1), 50u);
}

void contents_are_made_of_the_files_there_are() {
    Rig r;
    write("RAM:Fonts/test/16", font_file({.rows = 16}));
    write("RAM:Fonts/test/8", font_file({.tags = {{0x80001234, 5}}}));
    write("RAM:Fonts/test/junk", Bytes(100));
    const u32 lock = g_dos.lock_path("RAM:Fonts");
    r.font_call(diskfont_lvo::NewFontContents, lock, r.str(kData, "test.font"));
    const u32 free = r.avail_mem();
    const u32 made = r.font_call(diskfont_lvo::NewFontContents, lock, r.str(kData, "test.font"));
    CHECK(made != 0);
    CHECK_EQ(r.get32(made - 4), 4u + 4 + 2 * 260);  // FixFonts reads it
    CHECK_EQ(r.get32(made), 0x0F020002u);
    CHECK(r.read_str(made + 4) == "test/8");
    CHECK_EQ(r.get16(made + 4 + 254), 2u);
    CHECK_EQ(r.get32(made + 4 + 240), 0x80001234u);
    CHECK_EQ(r.get16(made + 4 + 256), 8u);
    CHECK(r.read_str(made + 264) == "test/16");
    CHECK_EQ(r.get16(made + 264 + 256), 16u);
    CHECK_EQ(r.font_call(diskfont_lvo::WriteFontContents, lock, r.str(kData, "test.font"), 0, 0,
                         made),
             1u);
    CHECK_EQ(avail(r, 0x02).size(), 2u);
    r.font_call(diskfont_lvo::DisposeFontContents, 0, made);
    u32 error = 0;
    CHECK(g_dos.delete_file("RAM:Fonts/test.font", error));
    CHECK_EQ(r.avail_mem(), free);
    CHECK_EQ(r.font_call(diskfont_lvo::NewFontContents, lock, r.str(kData, "test")), 0u);
    CHECK_EQ(r.font_call(diskfont_lvo::NewFontContents, lock, r.str(kData, "gone.font")), 0u);
}

void a_font_is_written_as_a_file_that_opens() {
    Rig r;
    two_sizes();
    const u32 font = r.open("test.font", 16);
    const u32 path = r.str(kData + 0x100, "RAM:Fonts/test/new");
    CHECK_EQ(r.font_call(diskfont_lvo::WriteDiskFontHeaderA, font, path, 0, 0,
                         r.list({{0x80001234, 77}})),
             1u);
    write("RAM:Fonts/copy.font", contents_file({{"test/new", 16}}));
    const u32 copy = r.open("copy.font", 16);
    CHECK(copy != 0 && copy != font);
    CHECK_EQ(r.get32(g_graphics.font_tags(copy) + 4), 77u);
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 8; ++x) {
            CHECK_EQ(r.pixel(copy, 'A', x, y), r.pixel(font, 'A', x, y));
            CHECK_EQ(r.pixel(copy, 'B', x, y), r.pixel(font, 'B', x, y));
        }
    }
}

void a_scaled_font_of_the_callers_own() {
    Rig r;
    two_sizes();
    const u32 font = r.open("test.font", 8);
    const u32 free = r.avail_mem();
    const u32 header =
        r.font_call(diskfont_lvo::NewScaledDiskFont, font, r.attr("mine.font", 24));
    CHECK(header != 0);
    CHECK_EQ(r.get16(header + 14), 0x0F80u);
    CHECK_EQ(r.get16(header + 54 + tf_YSize), 24u);
    CHECK(r.read_str(r.get32(header + 54 + LN_NAME)) == "mine.font");
    CHECK_EQ(r.open("mine.font", 24), 0u);  // not among the fonts in memory
    r.m.cpu.d[1] = r.get32(header + 18);
    r.result(g_dos.dos_base(), dos_lvo::UnLoadSeg);
    CHECK_EQ(r.avail_mem(), free);
}

void fonts_nobody_has_open_go_when_memory_is_short() {
    Rig r;
    two_sizes();
    const u32 kept = r.open("test.font", 8);
    const u32 free = r.avail_mem();
    const u32 closed = r.open("test.font", 16);
    r.close(closed);
    CHECK(r.avail_mem() < free);
    r.m.cpu.a[1] = g_diskfont.base();
    r.result(g_exec.exec_base(), exec_lvo::RemLibrary);
    CHECK_EQ(r.avail_mem(), free);
    CHECK_EQ(r.open("test.font", 8), kept);
    // An allocation nothing can satisfy asks exec's handlers first.
    r.close(r.open("test.font", 16));
    CHECK(r.avail_mem() < free);
    r.m.cpu.d[0] = 0x70000000;
    r.m.cpu.d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.result(g_exec.exec_base(), exec_lvo::AllocMem), 0u);
    CHECK_EQ(r.avail_mem(), free);
    CHECK_EQ(r.get16(kept + tf_YSize), 8u);
}

void an_outline_is_drawn_by_its_engine() {
    Rig r;
    write("RAM:Fonts/line.font", contents_file({}, 0x0F03));
    write("RAM:Fonts/line.otag", otag_file({10, 20}));
    const u32 font = r.open("line.font", 24);
    CHECK(font != 0);
    CHECK_EQ(g_engine.height, 24u << 16);
    CHECK(g_engine.path == "Ram Disk:Fonts/line.otag");
    CHECK_EQ(g_engine.opens, 1u);
    CHECK_EQ(g_engine.closes, 1u);
    CHECK_EQ(g_engine.maps_out, 0u);
    CHECK_EQ(r.get16(font + tf_YSize), 24u);
    CHECK_EQ(r.get16(font + tf_Baseline), 17u);
    CHECK_EQ(r.get8(font + tf_Flags), FPF_DISKFONT | FPF_PROPORTIONAL);
    CHECK_EQ(r.width(font, 'x'), 12u);
    CHECK_EQ(r.word_of(tf_CharKern, font, 'x'), 1);
    CHECK_EQ(r.word_of(tf_CharSpace, font, 'x'), 13);
    CHECK(r.pixel(font, 'x', 0, 0) && r.pixel(font, 'x', 11, 23));
    // The character it does not have is the box, hollow.
    CHECK(r.pixel(font, 0xA5, 0, 5) && !r.pixel(font, 0xA5, 1, 5));
    CHECK_EQ(r.open("line.font", 24), font);
    CHECK_EQ(g_engine.opens, 1u);

    const u32 wide = r.open("line.font", 24, 0, 0, {{kDeviceDpi, 144u << 16 | 72}});
    CHECK_EQ(r.width(wide, 'x'), 24u);
    const u32 slanted = r.open("line.font", 24, FSF_ITALIC);
    CHECK(slanted != font);
    CHECK_EQ(r.get8(slanted + tf_Style) & FSF_ITALIC, FSF_ITALIC);
    CHECK(g_engine.shear != 0);
    // A style the engine refuses is left out, and the plain font serves.
    g_engine.refuse_embolden = true;
    CHECK_EQ(r.open("line.font", 24, FSF_BOLD), font);
}

void outline_files_are_checked() {
    Rig r;
    write("RAM:Fonts/line.font", contents_file({}, 0x0F03));
    const Bytes good = otag_file({10, 20});
    for (usize length = 0; length < good.size(); ++length) {
        write("RAM:Fonts/line.otag",
              Bytes(good.begin(), good.begin() + static_cast<long>(length)));
        CHECK_EQ(r.open("line.font", 24), 0u);
    }
    for (usize at = 4; at < 24; at += 8) {
        Bytes bad = good;
        set32(bad, at, 0x00FFFFFF);
        write("RAM:Fonts/line.otag", bad);
        CHECK_EQ(r.open("line.font", 24), 0u);
    }
    write("RAM:Fonts/line.otag", good);
    CHECK(r.open("line.font", 24) != 0);
}

void outline_fonts_share_the_engine_library_on_a_list() {
    Rig r;
    write("RAM:Fonts/line.otag", otag_file({10}));
    const u32 list = kData + 0x800;
    r.put32(list, list + 4);
    r.put32(list + 4, 0);
    r.put32(list + 8, list);
    const u32 opens = r.get16(g_engine_library + LIB_OPENCNT);
    const u32 free = r.avail_mem();
    const auto open = [&](const std::string& name) {
        return r.font_call(diskfont_lvo::OpenOutlineFont, r.str(kData, name), list, 1);
    };
    const u32 one = open("line.font");
    const u32 two = open("RAM:Fonts/line");
    CHECK(one != 0 && two != 0);
    CHECK_EQ(r.get16(g_engine_library + LIB_OPENCNT), opens + 1);
    CHECK(r.read_str(r.get32(one)) == "Ram Disk:Fonts/line.otag");
    CHECK(r.read_str(r.get32(one + 8)) == "testengine");
    CHECK(r.read_str(r.get32(one + 12)) == "testengine.library");
    CHECK_EQ(r.get32(one + 16 + 4), g_engine_library);
    CHECK_EQ(r.get32(one + 16 + 8), kEngineHandle);
    // A tag this library knows nothing of reaches the engine.
    CHECK_EQ(r.font_call(diskfont_lvo::ESetInfoA, one + 16, r.list({{0x80000101, 3}})), 0u);
    CHECK_EQ(g_engine.strange_tag, 3u);
    r.font_call(diskfont_lvo::CloseOutlineFont, one, list);
    CHECK_EQ(r.get16(g_engine_library + LIB_OPENCNT), opens + 1);
    r.font_call(diskfont_lvo::CloseOutlineFont, two, list);
    CHECK_EQ(r.get16(g_engine_library + LIB_OPENCNT), opens);
    CHECK_EQ(r.get32(list), list + 4);
    CHECK_EQ(g_engine.closes, 2u);
    CHECK_EQ(r.avail_mem(), free);
    // Without OFF_OPEN the engine is the caller's business.
    const u32 plain = r.font_call(diskfont_lvo::OpenOutlineFont, r.str(kData, "line.otag"));
    CHECK(plain != 0);
    CHECK_EQ(r.get32(plain + 20), 0u);
    r.font_call(diskfont_lvo::CloseOutlineFont, plain);
}

void latin_1_is_the_character_set() {
    Rig r;
    constexpr u32 kNumber = 0x8B000000;
    const auto info = [&r](u32 tag, u32 value, u32 wanted) {
        return r.font_call(diskfont_lvo::ObtainCharsetInfo, 0, 0, tag, value, 0, wanted);
    };
    CHECK_EQ(info(kNumber, 3, kNumber + 1), 4u);
    CHECK_EQ(info(kNumber, 4, kNumber + 1), 0u);
    CHECK(r.read_str(info(kNumber, 4, kNumber + 3)) == "ISO-8859-1");
    CHECK_EQ(info(kNumber + 3, r.str(kData, "iso-8859-1"), kNumber), 4u);
    const u32 table = info(kNumber, 4, kNumber + 4);
    CHECK_EQ(r.get32(table + 0xE5 * 4), 0xE5u);
    CHECK_EQ(info(kNumber, 111, kNumber + 4), 0u);
}

extern "C" int __sanitizer_install_malloc_and_free_hooks(
    void (*taken)(const volatile void*, size_t), void (*given)(const volatile void*));

// The largest block of the host's memory taken since it was set to 0.
usize g_largest = 0;

void note_block(const volatile void*, size_t bytes) {
    g_largest = std::max<usize>(g_largest, bytes);
}

void forget_block(const volatile void*) {}

// Sizes from a font engine, or a name without an end, do not make the library
// take memory by the megabyte.
void sizes_out_of_reason_take_no_memory() {
    static const int hooked = __sanitizer_install_malloc_and_free_hooks(note_block, forget_block);
    CHECK(hooked != 0);
    Rig r;
    write("RAM:Fonts/line.font", contents_file({}, 0x0F03));
    write("RAM:Fonts/line.otag", otag_file({10}));
    g_engine.map = g_exec.raw_alloc(0xC0000, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(g_engine.map != 0);

    // One character a pixel wide and as high as can be, among sound ones.
    g_engine.odd = true;
    g_engine.odd_code = 'H';
    g_engine.odd_width = 1;
    g_engine.odd_rows = 0xFFFF;
    g_largest = 0;
    const u32 font = r.open("line.font", 24);
    CHECK(font != 0);
    CHECK(g_largest < 0x40000);
    CHECK_EQ(r.get16(font + tf_YSize), 24u);
    CHECK_EQ(r.width(font, 'x'), 12u);

    // The same for all of them, and all too wide for one font.
    g_engine.odd_code = 0;
    CHECK(r.open("line.font", 25) != 0);
    CHECK(g_largest < 0x40000);
    g_engine.odd_width = 30000;
    g_engine.odd_rows = 200;
    g_largest = 0;
    CHECK_EQ(r.open("line.font", 26), 0u);
    CHECK(g_largest < 0x40000);

    // No memory at all for the characters.
    g_engine.odd = false;
    TableMemory::take = [](usize) -> void* { return nullptr; };
    const u32 none = r.open("line.font", 27);
    TableMemory::take = &TableMemory::from_heap;
    CHECK_EQ(none, 0u);
    CHECK_EQ(g_engine.maps_out, 0u);
    CHECK(r.open("line.font", 27) != 0);

    const u32 name = g_exec.raw_alloc(0x100000, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(name != 0);
    for (u32 i = 0; i < 0xFFFFF; ++i) {
        r.put8(name + i, 'A');
    }
    r.attr("", 8);
    r.put32(kAttr, name);
    g_largest = 0;
    CHECK_EQ(r.font_call(diskfont_lvo::OpenDiskFont, kAttr), 0u);
    CHECK(g_largest < 0x10000);
}

// A patch on WeighTAMatch that runs exec out of memory does not lose the font
// that is being weighed.
void a_font_is_kept_while_it_is_weighed() {
    Rig r;
    two_sizes();
    const u32 other = r.open("test.font", 16);
    const u32 font = r.open("test.font", 8);
    r.close(font);
    r.close(other);
    const u32 exec = g_exec.exec_base();
    // MOVEM.L D2/A6,-(SP) ; MOVEA.L #exec,A6 ; MOVE.L #$70000000,D0
    // MOVEQ #1,D1 ; JSR AllocMem(A6) ; MOVEM.L (SP)+,D2/A6
    // MOVE.L #32767,D0 ; RTS
    r.patch(graphics_lvo::WeighTAMatch, 0x7000,
            {0x48E7, 0x2002, 0x2C7C, static_cast<u16>(exec >> 16), static_cast<u16>(exec), 0x203C,
             0x7000, 0x0000, 0x7201, 0x4EAE, disp(exec_lvo::AllocMem), 0x4CDF, 0x4004, 0x203C,
             0x0000, 0x7FFF, 0x4E75});
    CHECK_EQ(r.open("test.font", 8), font);
    CHECK_EQ(r.get16(font + tf_Accessors), 1u);
    CHECK_EQ(r.get8(font + tf_Flags) & FPF_REMOVED, 0u);
    CHECK_EQ(r.get16(other + tf_Accessors), 0u);
}

// The outline takes the place of a bitmap of the height asked for only with a
// style the bitmap does not have.
void a_style_the_engine_refuses_keeps_the_bitmap() {
    Rig r;
    write("RAM:Fonts/test/24", font_file({.rows = 24}));
    write("RAM:Fonts/test.font", contents_file({{"test/24", 24}}, 0x0F03));
    write("RAM:Fonts/test.otag", otag_file({10}));
    const u32 bitmap = r.open("test.font", 24);
    CHECK_EQ(r.get8(bitmap + tf_Flags), kDesigned);
    g_engine.refuse_embolden = true;
    CHECK_EQ(r.open("test.font", 24, FSF_BOLD), bitmap);
    CHECK_EQ(r.open("test.font", 24), bitmap);
    const u32 slanted = r.open("test.font", 24, FSF_BOLD | FSF_ITALIC);
    CHECK_EQ(r.get8(slanted + tf_Style) & 0x0F, FSF_ITALIC);
    g_engine.refuse_embolden = false;
    const u32 bold = r.open("test.font", 24, FSF_BOLD);
    CHECK_EQ(r.get8(bold + tf_Style) & 0x0F, FSF_BOLD);

    drawer("RAM:Fonts/plain");
    write("RAM:Fonts/plain/24", font_file({.rows = 24}));
    write("RAM:Fonts/plain.font", contents_file({{"plain/24", 24}}, 0x0F03));
    write("RAM:Fonts/plain.otag", otag_file({10}, {{0x80002019, FSF_BOLD}}));
    CHECK_EQ(r.get8(r.open("plain.font", 24, FSF_BOLD) + tf_Flags), kDesigned);
}

void no_font_is_made_higher_than_text_draws() {
    Rig r;
    two_sizes();
    CHECK_EQ(r.get16(r.open("test.font", 1024) + tf_YSize), 1024u);
    const u32 font = r.open("test.font", 1025);  // a designed one instead
    CHECK_EQ(r.get8(font + tf_Flags), kDesigned);
    CHECK(r.font_call(diskfont_lvo::NewScaledDiskFont, font, r.attr("mine.font", 1024)) != 0);
    CHECK_EQ(r.font_call(diskfont_lvo::NewScaledDiskFont, font, r.attr("mine.font", 1025)), 0u);
}

// Each font on disk is weighed once, however many of them do not load, and an
// .otag file has no more sizes than it may have.
void a_long_list_of_fonts_is_gone_through_once() {
    Rig r;
    std::vector<Entry> entries;
    for (u32 i = 0; i < 200; ++i) {
        entries.push_back({"gone/" + std::to_string(i), i + 1});
    }
    write("RAM:Fonts/gone.font", contents_file(entries));
    const u32 counter = kData + 0x900;
    r.put32(counter, 0);
    // ADDQ.L #1,counter ; MOVEQ #100,D0 ; RTS
    r.patch(graphics_lvo::WeighTAMatch, 0x7000,
            {0x52B9, static_cast<u16>(counter >> 16), static_cast<u16>(counter), 0x7064, 0x4E75});
    CHECK_EQ(r.open("gone.font", 8), 0u);
    CHECK_EQ(r.get32(counter), 200u);

    std::vector<u32> sizes;
    for (u32 i = 0; i < 1000; ++i) {
        sizes.push_back(i + 1);
    }
    write("RAM:Fonts/gone.font", contents_file({}, 0x0F03));
    write("RAM:Fonts/gone.otag", otag_file(sizes));
    CHECK_EQ(avail(r, 0x02).size(), 20u);
}

// The fonts nobody has open make room for the one asked for.
void a_font_opens_when_closed_ones_hold_the_memory() {
    Rig r;
    two_sizes();
    r.close(r.open("test.font", 1000));
    r.close(r.open("test.font", 16));
    for (u32 bytes = 0x1000000; bytes >= 16; bytes /= 2) {
        while (g_exec.raw_alloc(bytes, MEMF_PUBLIC) != 0) {
        }
    }
    const u32 font = r.open("test.font", 8);
    CHECK(font != 0);
    CHECK_EQ(r.get16(font + tf_YSize), 8u);
    // A name no font has costs none of them.
    r.close(font);
    CHECK_EQ(r.open("none.font", 8), 0u);
    CHECK_EQ(r.open("test.font", 8), font);
}

// A font made for dots of another shape does not serve who names none.
void a_stretched_font_is_not_given_to_others() {
    Rig r;
    two_sizes();
    const TagList wide = {{kDeviceDpi, 144u << 16 | 72}};
    const u32 stretched = r.open("test.font", 8, 0, 0, wide);
    const u32 plain = r.open("test.font", 8);
    CHECK(plain != stretched);
    CHECK_EQ(r.get16(plain + tf_XSize), 4u);
    CHECK_EQ(r.open("test.font", 8), plain);
    CHECK_EQ(r.open("test.font", 8, 0, 0, wide), stretched);
    // One scaled for such a request from a font for wide dots serves again.
    write("RAM:Fonts/test/8", font_file({.tags = wide}));
    write("RAM:Fonts/wide.font",
          contents_file({{"test/8", 8, FSF_TAGGED, kDesigned, wide}}, 0x0F02));
    const u32 scaled = r.open("wide.font", 12);
    CHECK_EQ(r.get16(scaled + tf_YSize), 12u);
    CHECK_EQ(r.open("wide.font", 12), scaled);
}

// The tags of a contents file reach the caller of AvailFonts, so none of them
// may lead anywhere else.
void control_tags_of_a_contents_file_are_not_passed_on() {
    Rig r;
    write("RAM:Fonts/more.font",
          contents_file({{"more/9", 9, 0, kDesigned, {{2, 0x00F00001}}}}, 0x0F02));
    write("RAM:Fonts/skip.font",
          contents_file({{"skip/9", 9, 0, kDesigned,
                          {{1, 7}, {0x80001234, 5}, {3, 100}, {0x80001235, 6}}}},
                        0x0F02));
    const std::vector<Listed> fonts = avail(r, 0x10002);
    CHECK_EQ(fonts.size(), 2u);
    for (const Listed& f : fonts) {
        CHECK_EQ(f.tags != 0, f.name == "skip.font");
        if (f.tags != 0) {
            CHECK_EQ(r.get32(f.tags), 0x80001234u);
            CHECK_EQ(r.get32(f.tags + 4), 5u);
            CHECK_EQ(r.get32(f.tags + 8), 0u);
        }
    }
}

void a_font_in_two_directories_is_listed_once() {
    Rig r;
    two_sizes();
    drawer("RAM:More");
    const TagList tags = {{kDeviceDpi, 72u << 16 | 72}};
    write("RAM:More/TEST.font", contents_file({{"test/8", 8},
                                               {"test/8b", 8, FSF_BOLD},
                                               {"test/8t", 8, 0, kDesigned, tags},
                                               {"test/9", 9}},
                                              0x0F02));
    r.assign("RAM:More", dos_lvo::AssignAdd);
    const std::vector<Listed> fonts = avail(r, 0x10002);
    CHECK_EQ(fonts.size(), 5u);
    CHECK(fonts[0].name == "test.font" && fonts[0].rows == 8);
    CHECK(fonts[1].name == "test.font" && fonts[1].rows == 16);
    CHECK(fonts[2].name == "TEST.font" && (fonts[2].style & FSF_BOLD) != 0);
}

// A directory in the name is one below the current directory, for an outline
// as for a bitmap, and its engine is told where it is.
void an_outline_below_the_current_directory_is_drawn() {
    Rig r;
    drawer("RAM:Mine");
    write("RAM:Mine/line.font", contents_file({}, 0x0F03));
    write("RAM:Mine/line.otag", otag_file({10}));
    r.m.cpu.d[1] = g_dos.lock_path("RAM:");
    r.result(g_dos.dos_base(), dos_lvo::CurrentDir);
    CHECK(r.open("Mine/line.font", 24) != 0);
    CHECK(g_engine.path == "Ram Disk:Mine/line.otag");
}

// A program that ends inside its engine leaves no memory taken and no font
// open.
void a_program_that_ends_in_the_engine_leaves_nothing() {
    Rig r;
    write("RAM:Fonts/test/24", font_file({.rows = 24}));
    write("RAM:Fonts/test.font", contents_file({{"test/24", 24}}, 0x0F03));
    write("RAM:Fonts/test.otag", otag_file({10}));
    const u32 bitmap = r.open("test.font", 24);
    r.close(r.open("test.font", 30));
    r.close(bitmap);
    const u32 free = r.avail_mem();
    g_engine.dies = true;
    for (const u32 rows : {24u, 31u}) {
        r.m.cpu.a[0] = r.attr("test.font", rows, FSF_BOLD);
        r.m.cpu.a[7] = kStack;
        CHECK_EQ(r.call_to_halt(kCall, g_diskfont.base(), diskfont_lvo::OpenDiskFont),
                 ExitReason::Break);
        CHECK_EQ(r.get16(bitmap + tf_Accessors), 0u);
        CHECK_EQ(r.avail_mem(), free);
    }
    g_engine.dies = false;
    CHECK_EQ(r.open("test.font", 24), bitmap);
}

// What NewFontContents gives is the program's, and goes with it.
void font_contents_belong_to_the_program() {
    Rig r;
    write("RAM:Fonts/test/8", font_file({}));
    const u32 lock = g_dos.lock_path("RAM:Fonts");
    const u32 task = g_exec.this_task();
    const auto make = [&] {
        return r.font_call(diskfont_lvo::NewFontContents, lock, r.str(kData, "test.font"));
    };
    r.font_call(diskfont_lvo::DisposeFontContents, 0, make());
    const u32 free = r.avail_mem();
    for (const bool disposed : {false, true}) {
        r.put32(kCall - 8, 0x808);
        r.put32(kCall - 4, 0);
        CHECK(g_exec.begin_program(task, (kCall - 4) >> 2, true) != 0);
        const u32 made = make();
        CHECK(made != 0);
        if (disposed) {
            r.font_call(diskfont_lvo::DisposeFontContents, 0, made);
        }
        // The system monitor ends the program, which spins.
        r.put16(kCall, 0x60FE);
        g_jit.flush();
        g_exec.request_rescue(Rescue::End, static_cast<u32>(g_exec.scheduler().current()), task);
        r.m.cpu.pc = kCall;
        r.m.cpu.a[7] = kStack;
        CHECK_EQ(g_jit.run(100), ExitReason::Stopped);
        g_exec.end_program(task);
        CHECK_EQ(r.avail_mem(), free);
    }
}

// A contents file written over the old one counts although neither the
// directory's date nor its files' names change.
void contents_written_here_replace_cached_ones() {
    Rig r;
    two_sizes();
    r.font_call(diskfont_lvo::SetDiskFontCtrlA, r.list({{0x8B000005, 1}}));
    CHECK_EQ(avail(r, 0x02).size(), 2u);
    write("RAM:Fonts/test/24", font_file({.rows = 24}));
    CHECK_EQ(avail(r, 0x02).size(), 2u);
    const u32 lock = g_dos.lock_path("RAM:Fonts");
    const u32 name = r.str(kData, "test.font");
    const u32 made = r.font_call(diskfont_lvo::NewFontContents, lock, name);
    CHECK_EQ(r.font_call(diskfont_lvo::WriteFontContents, lock, name, 0, 0, made), 1u);
    CHECK_EQ(avail(r, 0x02).size(), 3u);
}

}

int main() {
    the_library_has_version_60_and_every_function();
    a_designed_font_is_loaded_once();
    the_attributes_of_an_open_font_open_it_again();
    a_path_in_the_name_is_followed();
    a_designed_font_is_all_that_is_given_when_asked_for();
    another_height_is_scaled_and_kept();
    dots_of_another_shape_change_the_width();
    a_tagged_colour_font_keeps_its_planes_and_tags();
    damaged_files_are_refused();
    a_damaged_size_gives_way_to_another();
    avail_fonts_lists_memory_and_disk();
    a_tag_count_too_large_is_no_tag_list();
    every_directory_of_fonts_counts();
    the_settings_sort_and_cache_the_list();
    contents_are_made_of_the_files_there_are();
    a_font_is_written_as_a_file_that_opens();
    a_scaled_font_of_the_callers_own();
    fonts_nobody_has_open_go_when_memory_is_short();
    an_outline_is_drawn_by_its_engine();
    outline_files_are_checked();
    outline_fonts_share_the_engine_library_on_a_list();
    latin_1_is_the_character_set();
    sizes_out_of_reason_take_no_memory();
    a_font_is_kept_while_it_is_weighed();
    a_style_the_engine_refuses_keeps_the_bitmap();
    no_font_is_made_higher_than_text_draws();
    a_long_list_of_fonts_is_gone_through_once();
    a_font_opens_when_closed_ones_hold_the_memory();
    a_stretched_font_is_not_given_to_others();
    control_tags_of_a_contents_file_are_not_passed_on();
    a_font_in_two_directories_is_listed_once();
    an_outline_below_the_current_directory_is_drawn();
    a_program_that_ends_in_the_engine_leaves_nothing();
    font_contents_belong_to_the_program();
    contents_written_here_replace_cached_ones();
    return check::finish("test_diskfont");
}
