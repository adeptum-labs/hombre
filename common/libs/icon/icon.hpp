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
#include "../version.hpp"
#include "icon_lvo.hpp"

#include <vector>

// icon.library written in C++ for code run by the 68000 translator.
//
// GetDiskObject reads a Workbench icon ("<name>.info") from the volumes dos
// serves and builds a DiskObject in guest memory with the AmigaOS layout:
// the gadget, DrawerData, both Images and their plane data, the strings and
// the tool type array all live in one exec block, which FreeDiskObject
// returns. A null name gives a DiskObject with no parts to fill in.
// GetDiskObjectNew falls back to GetDefDiskObject whenever the icon does not
// load; its built-in shapes cover the standard types. A PNG icon, one or two
// whole PNG datastreams whose first holds the other fields in an icOn chunk,
// is loaded with both colour images and written back with only that chunk
// changed. Classic icons are written to RAM: as before, and DeleteDiskObject
// removes an icon. FindToolType, MatchToolValue and BumpRevision work on
// names and tool types as their autodocs describe.
//
// A missing or malformed icon leaves GetDiskObject's D0 0 with IoErr
// ERROR_OBJECT_NOT_FOUND or ERROR_OBJECT_WRONG_TYPE. The obsolete GetIcon
// vector logs "icon: unimplemented LVO -42" and ends the run; the obsolete
// free-list calls accept their arguments and free nothing.

namespace hombre {

class Dos;
class Graphics;
class Intuition;

namespace icon_detail {
struct IconFile;
class HostBuffer;
}

class Icon {
public:
    // Makes icon.library and adds it to exec's library list. exec and dos
    // must be initialised. False if exec runs out of memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Dos& dos);

    static constexpr u32 kMaxInfoBytes = 1024 * 1024;

    // helper: gives the base
    u32 base() const { return base_; }

    // GetDiskObject and GetDefDiskObject for code that is not the guest's:
    // the DiskObject of a host path, and the built-in shape of an object
    // type. Both return a block free_object gives back.
    u32 load_object(const char* path);  // gate: GetDiskObject
    u32 default_object(u32 type);       // gate: GetDefDiskObject
    // The Ram Disk's icon when RAM: has no Disk.info of its own.
    // helper: builds Hombre's own RAM Disk icon
    u32 ram_disk_object();
    void free_object(u32 object);  // gate: FreeDiskObject

    // PutDiskObject for code that is not the guest's: writes the object as
    // path's .info. False with the dos error code in error when it cannot,
    // ERROR_DISK_WRITE_PROTECTED on a volume dos cannot write.
    bool save_object(const char* path, u32 object, u32& error);  // gate: PutDiskObject

    // Whether the icon draws without the Workbench's 3D frame: the global
    // setting or the icon's own.
    // helper: reads the icon's state
    bool frameless(u32 object) const;
    // The size of the object's colour images; false when it has none that
    // are drawn.
    bool colour_size(u32 object, i32& width, i32& height) const;  // helper: layout query
    // helper: reads the icon's state
    bool colour_icons() const { return colour_icons_; }

    // The libraries DrawIconStateA draws with. Without them it draws nothing.
    // helper: wiring of the libraries made before this one's use
    void set_drawing(Graphics* graphics, Intuition* intuition);

    struct DrawOptions {
        bool frameless = false;     // ICONDRAWA_Frameless
        bool borderless = false;    // ICONDRAWA_Borderless
        bool erase = true;          // ICONDRAWA_EraseBackground
        bool is_link = false;       // ICONDRAWA_IsLink
        u32 draw_info = 0;          // ICONDRAWA_DrawInfo
    };
    // DrawIconStateA: the icon's image in state at left, top, with its frame
    // unless frameless, and label under it when not null.
    // gate: DrawIconStateA
    void draw_icon_state(u32 rp, u32 object, const char* label, i32 left, i32 top, u32 state,
                         const DrawOptions& options);

private:
    friend struct IconNatives;
    friend struct IconTest;

    static constexpr u32 kVectors = icon_lvo::Last / 6;
    static constexpr u32 kMaxObjects = 65536;
    static constexpr u32 kMaxNameChars = 255;
    static constexpr u32 kPathBytes = kMaxNameChars + 6;  // ".info" and the NUL

    // One DiskObject this library handed out, with the bytes of its block.
    struct Block {
        u32 addr = 0;
        u32 bytes = 0;
        u32 serial = 0;           // counts up per block made; a look-up after a gate compares it
        u8 format = 0;            // icon_detail::kFormatClassic or kFormatPng
        bool is_default = false;  // made by GetDefDiskObject or as a stand-in
        bool frameless = false;
        bool new_icons = true;    // ICONCTRLA_SetNewIconsSupport
        u8 aspect = 0;            // ICONCTRLA_SetAspectRatio
        u8 real_images = 0;       // colour images the file held: 0, 1 or 2
        u16 width = 0;            // of the colour images
        u16 height = 0;
        u32 argb = 0;             // block offset of the normal colour image; the selected one follows
        u32 mask[2]{};            // block offsets of the masks, 0 for none
        bool palette_mapped = false;  // IMAG images with indices and palettes
        u32 chunky[2]{};          // block offsets of the palette indices
        u32 palette[2]{};         // block offsets of the R,G,B triples
        u32 palette_colours[2]{};
        u32 transparent[2]{};     // palette index or 0xFFFFFFFF
        u32 keep = 0;             // block offset of the kept file bytes
        u32 keep_bytes = 0;
        u32 render = 0;           // block offsets of the Images made, 0 for none
        u32 select = 0;
        u32 image_sum = 0;        // image_sum of both Images as made
    };

    // What a write of a new DiskObject does with the images it does not
    // take from the file.
    struct PutOptions {
        bool preserve_old_images = true;
        bool drop_chunky = false;
    };

    bool record(const Block& block);
    const Block* find_block(u32 object) const;
    Block* find_block(u32 object);
    void free_disk_object(u32 addr);
    u32 load_object_body(const char* path);
    u32 load_name_path(const char* name, bool keep_tail);
    u32 load_path(const char* name, const char* path, bool keep_tail);
    u32 build_from_bytes(const char* name, const u8* file, u32 bytes, bool keep_tail);
    u32 build_png_object(const char* name, const u8* file, u32 bytes);
    u8 object_type(const char* name);
    u8 checked_type(const char* name, u32 type);
    bool object_info_path(const char* name, char* path, u32 capacity) const;
    u32 default_object_body(u32 type);
    void free_object_body(u32 object);
    bool save_object_body(const char* path, u32 object, u32& error);
    // Records an object a native hands its caller as that program's, which
    // FreeDiskObject's way gives back when the program is ended.
    u32 claim(u32 object);
    static void release_object(void* ctx, u32 object);
    u32 build_object(const icon_detail::IconFile& info);
    u32 get_disk_object(native::Bus& bus, u32 name);
    u32 get_disk_object_new(native::Bus& bus, u32 name);
    u32 put_disk_object(native::Bus& bus, u32 name, u32 disk_object);
    u32 write_object(native::Bus& bus, const char* name, u32 disk_object, u32& error);
    bool encode_object(native::Bus& bus, u32 disk_object, const PutOptions& options,
                       icon_detail::HostBuffer& out, u32& length, u32& error,
                       const char* name = nullptr);
    bool encode_png(native::Bus& bus, u32 object, const Block& block,
                    icon_detail::HostBuffer& out, u32& length, u32& error);
    u32 delete_disk_object(native::Bus& bus, u32 name);
    u32 get_default_disk_object(u32 type);
    // A disk object of type drawn from one of the built-in pictures.
    u32 object_from_art(u32 type, const void* art);
    u32 find_tool_type(native::Bus& bus, u32 array, u32 name);
    u32 match_tool_value(native::Bus& bus, u32 types, u32 value);
    u32 bump_revision(native::Bus& bus, u32 new_name, u32 old_name, u32 max_chars);
    u32 free_free(u32 freelist, u32 memory);
    u32 bump_revision_length(native::Bus& bus, u32 new_name, u32 old_name, u32 length);
    void change_to_selected_icon_color(native::Bus& bus, u32 registers);
    u32 new_disk_object(u32 type);
    u32 layout_icon_a(u32 icon);
    u32 icon_control(native::Bus& bus, u32 object, u32 list);
    u32 get_icon_tag_list(native::Bus& bus, u32 name, u32 list);
    u32 put_icon_tag_list(native::Bus& bus, u32 name, u32 object, u32 list);
    u32 dup_disk_object(native::Bus& bus, u32 object, u32 list);
    u32 put_icon_tags(native::Bus& bus, u32 name, u32 object, u32 list);
    u32 dup_icon_object(native::Bus& bus, u32 object, u32 list);
    void report_error(native::Bus& bus, u32 list, bool failed);
    void draw_icon_state_native(native::Bus& bus, u32 rp, u32 object, u32 label, i32 left,
                                i32 top, u32 state, u32 list);
    void draw_icon_state_body(u32 rp, u32 object, const char* label, i32 left, i32 top,
                              u32 state, const DrawOptions& options);
    bool draw_colour(u32 rp, u32 object, const Block& block, u32 which, i32 x, i32 y);
    u32 get_icon_rectangle(u32 rp, u32 object, u32 label, u32 rect, u32 list);
    void set_io_error(u32 code);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Dos* dos_ = nullptr;
    Graphics* graphics_ = nullptr;
    Intuition* intuition_ = nullptr;
    u32 base_ = 0;
    std::vector<Block> blocks_;
    u32 max_objects_ = kMaxObjects;
    u32 next_serial_ = 1;
    u8 release_id_ = 0;
    u32 global_screen_ = 0;
    i32 global_precision_ = 16;  // PRECISION_ICON
    i16 emboss_[4] = {-3, -3, 3, 3};
    bool global_frameless_ = false;
    bool new_icons_ = true;
    bool colour_icons_ = true;
    u32 identify_hook_ = 0;
    u32 max_name_length_ = 25;
    NativeVector vectors_[kVectors]{};
    FunctionSlot slots_[kVectors]{};
};

}
