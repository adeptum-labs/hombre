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

#include "../../types.hpp"

#include <new>

// The model of an .info file the icon sources share: the fields of a
// DiskObject as the file holds them and the byte order they are stored in.

namespace hombre::icon_detail {

constexpr u16 kMagic = 0xE310;
constexpr u16 kVersion = 1;
constexpr u16 kGflgGadghImage = 2;
constexpr u16 kGflgGadgImage = 4;
constexpr u8 kGflgGadghComp = 0;
constexpr u8 kGflgGadghNone = 3;
constexpr u8 kGflgGadghBits = 3;
// The low byte of the gadget's UserData is the icon's revision; revision 1
// icons carry dd_Flags and dd_ViewModes after every other part.
constexpr u32 kDiskRevision = 1;
constexpr u32 kDiskRevisionMask = 255;
constexpr u32 kNoIconPosition = 0x80000000;
constexpr u32 kDefaultStack = 4096;

// workbench/workbench.h object types.
constexpr u8 kWBDisk = 1;
constexpr u8 kWBDrawer = 2;
constexpr u8 kWBTool = 3;
constexpr u8 kWBProject = 4;
constexpr u8 kWBGarbage = 5;
constexpr u8 kWBDevice = 6;
constexpr u8 kWBKick = 7;
constexpr u8 kWBAppIcon = 8;

// struct DiskObject (workbench/workbench.h).
namespace disk_object {
constexpr u32 Magic = 0;
constexpr u32 Version = 2;
constexpr u32 Gadget = 4;
constexpr u32 Type = 48;
constexpr u32 Pad = 49;
constexpr u32 DefaultTool = 50;
constexpr u32 ToolTypes = 54;
constexpr u32 CurrentX = 58;
constexpr u32 CurrentY = 62;
constexpr u32 DrawerData = 66;
constexpr u32 ToolWindow = 70;
constexpr u32 StackSize = 74;
constexpr u32 Bytes = 78;
}

// struct Image (intuition/intuition.h).
namespace image {
constexpr u32 LeftEdge = 0;
constexpr u32 TopEdge = 2;
constexpr u32 Width = 4;
constexpr u32 Height = 6;
constexpr u32 Depth = 8;
constexpr u32 ImageData = 10;
constexpr u32 PlanePick = 14;
constexpr u32 PlaneOnOff = 15;
constexpr u32 NextImage = 16;
constexpr u32 Bytes = 20;
}

// struct DrawerData: OldDrawerData and the OS 2 extension.
namespace drawer {
constexpr u32 CurrentX = 48;
constexpr u32 CurrentY = 52;
constexpr u32 Flags = 56;
constexpr u32 ViewModes = 60;
constexpr u32 Bytes = 62;
constexpr u32 OldBytes = 56;
}

// The NewWindow pointers gfx.hpp does not name, between FirstGadget and
// Title and after Screen.
constexpr u32 nw_check_mark = 22;
constexpr u32 nw_bit_map = 34;

// Host memory for one call: the bytes of an .info file and scratch space.
// Null data when the heap has no room.
class HostBuffer {
public:
    explicit HostBuffer(u32 bytes)
        : data_(static_cast<u8*>(::operator new(bytes, std::nothrow_t{}))),
          size_(data_ != nullptr ? bytes : 0) {}
    ~HostBuffer() { ::operator delete(data_); }
    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;
    u8* data() const { return data_; }
    u32 size() const { return size_; }

private:
    u8* data_ = nullptr;
    u32 size_ = 0;
};

constexpr u8 kFormatClassic = 0;
constexpr u8 kFormatPng = 1;

struct ColourImages {
    u32 width = 0;
    u32 height = 0;
    u32 real = 0;              // 0: none; 1 or 2 images the file held
    const u8* argb[2]{};       // host A,R,G,B bytes, width*height*4 each
    const u8* mask[2]{};       // host masks, row_bytes(width)*height each, or null
    bool frameless = false;
};

// The parts of an .info file a DiskObject is built from. Offsets point into
// the bytes the file was read from.
struct SourceImage {
    bool present = false;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    i32 depth = 0;
    u32 plane_pick = 0;
    u32 plane_on_off = 0;
    bool has_data = false;
    const u8* data = nullptr;
    u32 bytes = 0;
};

struct IconFile {
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    u32 flags = 0;
    u32 activation = 0;
    u32 gadget_type = 0;
    u32 gadget_id = 0;
    u32 user_data = 0;
    u8 type = 0;
    i32 current_x = 0;
    i32 current_y = 0;
    i32 stack_size = 0;
    bool has_drawer = false;
    u8 drawer_window[drawer::OldBytes]{};
    u32 drawer_flags = 0;
    u32 drawer_view_modes = 0;
    SourceImage render;
    SourceImage select;
    bool has_default_tool = false;
    const char* default_tool = nullptr;
    u32 default_tool_bytes = 0;
    bool has_tool_types = false;
    u32 tool_type_count = 0;
    // The first tool type as the file holds it, a LONG length and the
    // bytes; the others follow it. tool_type_bytes counts the bytes of
    // every string.
    const u8* tool_types = nullptr;
    u32 tool_type_bytes = 0;
    bool has_tool_window = false;
    const char* tool_window = nullptr;
    u32 tool_window_bytes = 0;
    u8 format = kFormatClassic;
    const u8* keep = nullptr;
    u32 keep_bytes = 0;
    ColourImages colour;
};

inline u32 read_be32(const u8* at) {
    return (u32{at[0]} << 24) | (u32{at[1]} << 16) | (u32{at[2]} << 8) | at[3];
}

inline void write_be16(u8* at, u32 value) {
    at[0] = static_cast<u8>(value >> 8);
    at[1] = static_cast<u8>(value);
}

inline void write_be32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value >> 24);
    at[1] = static_cast<u8>(value >> 16);
    at[2] = static_cast<u8>(value >> 8);
    at[3] = static_cast<u8>(value);
}

}
