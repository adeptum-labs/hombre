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

#include "../../m68k/cpu.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "../native.hpp"
#include "diskfont_lvo.hpp"

#include <vector>

// diskfont.library written in C++: the fonts in the directories FONTS: stands
// for, bitmap fonts and outline fonts, beside the ones graphics.library has in
// memory.
//
// OpenDiskFont takes the font in memory or on disk that WeighTAMatch rates
// best. When none has the height asked for and FPF_DESIGNED is not asked for,
// an outline font is drawn in that height by its font engine, a library on
// disk such as bullet.library, or else the best designed font is scaled. A
// font stays in memory after its last CloseFont until memory runs short or
// RemLibrary asks for it. Font files are not trusted: every table of one must
// lie inside what LoadSeg loaded.
//
// Limits:
// - The only character set is ISO-8859-1, as in OS 3.1.4 and later:
//   DFCTRL_CHARSET stays at 4, AFF_CHARSET changes nothing, and
//   ObtainCharsetInfo knows no other set.
// - DFCTRL_SORTMODE orders names by their ISO-8859-1 codes with letter case
//   aside, not by the rules of the locale.
// - DFCTRL_CACHE keeps the list of disk fonts in memory, not in a file. A
//   directory whose date or files' names have changed is read again.
// - WriteDiskFontHeaderA has no published description beyond its arguments:
//   it writes the font as a file OpenDiskFont loads, with the tag list as the
//   font's tags.

namespace hombre {

class Dos;
class Graphics;

namespace diskfont_detail {
class GuestBlock;
class Text;
struct Built;
struct Family;
struct Outline;
struct Request;
struct Shape;
struct Tag;
}

class DiskFont {
public:
    // Makes diskfont.library and adds it to exec's library list. exec, dos and
    // graphics must be initialised. False if exec runs out of memory or native
    // ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Dos& dos, Graphics& graphics);

    // helper: gives the base
    u32 base() const { return base_; }

private:
    friend struct DiskFontNatives;

    using Text = diskfont_detail::Text;
    using GuestBlock = diskfont_detail::GuestBlock;
    using Tag = diskfont_detail::Tag;
    using Family = diskfont_detail::Family;
    using Request = diskfont_detail::Request;
    using Shape = diskfont_detail::Shape;
    using Built = diskfont_detail::Built;
    using Outline = diskfont_detail::Outline;

    static constexpr u32 kVectors = diskfont_lvo::Last / 6;

    // A font this library put among the fonts in memory.
    struct Loaded;
    // The disk fonts of one directory, as last read.
    struct Listing;
    // What it remembers between calls.
    struct State;

    // What SetDiskFontCtrlA sets, and ENV:diskfont.
    struct Settings {
        u32 x_dpi = 72;
        u32 y_dpi = 72;
        u32 x_dot = 100;
        u32 y_dot = 100;
        bool cache = false;
        i32 sort = 0;
    };

    // --- diskfont.cpp: the library, its settings and OpenDiskFont
    bool ended() const;
    // The D0 of a library function, 0 when it did not run to its end.
    u32 call(u32 base, u32 lvo, const LibraryCall& args);
    void read_settings();
    void apply_settings(const char* text);
    void set_control(u32 tag, u32 data);
    u32 control(u32 tag) const;
    u32 charset_info(u32 known_tag, u32 known, u32 wanted);
    bool read_request(u32 attr, Request& out);
    u32 open_font(u32 attr);
    // Its work. absent tells that no directory has a font of the name.
    u32 find_font(const Request& request, bool& absent);
    u32 weigh(const Request& request, u32 y_size, u32 style, u32 flags);
    // Whether the dots of a font in memory suit the request.
    bool dots_suit(u32 font, u32 wanted_dpi) const;
    u32 font_in_memory(const Request& request, bool& fits, u32& weight);
    // Lets go of fonts nobody has open; how many went.
    u32 free_unused();

    // --- diskfont_load.cpp: font files
    // Every font file function below gives a font with one accessor more.
    u32 load_font(const char* path, const char* name);
    u32 check_font(u32 seglist, u32& header) const;
    // any_dots: made for a request that named no TA_DeviceDPI.
    u32 adopt(u32 seglist, u32 header, u32 font, const char* name, const char* path,
              const std::vector<Tag>& tags, bool any_dots = false);
    std::vector<Tag> file_tags(u32 seglist, u32 header, u32 font) const;
    bool write_font(u32 font, const char* path, u32 tags);

    // --- diskfont_shape.cpp: fonts made here
    bool read_shape(u32 font, Shape& out, const u8* (&planes)[8]);
    bool build(const Shape& shape, const char* name, const std::vector<Tag>& tags, Built& out);
    bool scale(u32 font, u32 y_size, u32 from_dpi, u32 to_dpi, const char* name, Built& out);
    u32 new_scaled(u32 font, u32 attr);

    // --- diskfont_contents.cpp: directories and font contents files
    std::vector<Text> font_directories();
    bool read_family(const char* dir, const char* name, bool has_outline, Family& out);
    void read_directory(Listing& out);
    void disk_families(std::vector<Family>& out);
    u32 avail_fonts(u32 buffer, u32 bytes, u32 flags);
    bool lock_name(u32 lock, Text& out);
    Text full_directory(const Text& dir);
    u32 new_contents(u32 lock, u32 name);
    void dispose_contents(u32 header);
    bool write_contents(u32 lock, u32 name, u32 header);

    // --- diskfont_outline.cpp: outline fonts and their engines
    bool load_outline(const char* path, Outline& out);
    void add_outline_sizes(const char* path, Family& family);
    bool open_engine(u32 engine);
    void close_engine(u32 engine);
    u32 engine_call(u32 engine, u32 lvo, u32 tags);
    u32 open_outline(u32 name, u32 list, u32 flags);
    void close_outline(u32 outline, u32 list);
    u32 engine_library(const char* name, u32 list);
    void release_engine_library(u32 library, u32 list);
    u32 draw_outline(const Family& family, const Request& request, u32 missing);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Dos* dos_ = nullptr;
    Graphics* graphics_ = nullptr;
    u32 base_ = 0;
    Settings settings_{};
    State* state_ = nullptr;
    u32 charset_ = 0;              // the ISO-8859-1 names and table, made when asked for
    NativeVector vectors_[kVectors]{};
};

}
