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

// The tag values of IconControlA, GetIconTagList, PutIconTagList,
// DupDiskObjectA and DrawIconStateA, named for the function family each
// belongs to. All are offsets from the same base.
namespace tag {

constexpr u32 kIconaDummy = 0x80009000;

namespace ctrl {
constexpr u32 ErrorCode = kIconaDummy + 1;
constexpr u32 SetGlobalScreen = kIconaDummy + 2;
constexpr u32 GetGlobalScreen = kIconaDummy + 3;
constexpr u32 SetGlobalPrecision = kIconaDummy + 4;
constexpr u32 GetGlobalPrecision = kIconaDummy + 5;
constexpr u32 SetGlobalEmbossRect = kIconaDummy + 6;
constexpr u32 GetGlobalEmbossRect = kIconaDummy + 7;
constexpr u32 SetGlobalFrameless = kIconaDummy + 8;
constexpr u32 GetGlobalFrameless = kIconaDummy + 9;
constexpr u32 SetGlobalNewIconsSupport = kIconaDummy + 10;
constexpr u32 GetGlobalNewIconsSupport = kIconaDummy + 11;
constexpr u32 SetGlobalIdentifyHook = kIconaDummy + 12;
constexpr u32 GetGlobalIdentifyHook = kIconaDummy + 13;
constexpr u32 GetImageMask1 = kIconaDummy + 14;
constexpr u32 GetImageMask2 = kIconaDummy + 15;
constexpr u32 SetTransparentColor1 = kIconaDummy + 16;
constexpr u32 GetTransparentColor1 = kIconaDummy + 17;
constexpr u32 SetTransparentColor2 = kIconaDummy + 18;
constexpr u32 GetTransparentColor2 = kIconaDummy + 19;
constexpr u32 SetPalette1 = kIconaDummy + 20;
constexpr u32 GetPalette1 = kIconaDummy + 21;
constexpr u32 SetPalette2 = kIconaDummy + 22;
constexpr u32 GetPalette2 = kIconaDummy + 23;
constexpr u32 SetPaletteSize1 = kIconaDummy + 24;
constexpr u32 GetPaletteSize1 = kIconaDummy + 25;
constexpr u32 SetPaletteSize2 = kIconaDummy + 26;
constexpr u32 GetPaletteSize2 = kIconaDummy + 27;
constexpr u32 SetImageData1 = kIconaDummy + 28;
constexpr u32 GetImageData1 = kIconaDummy + 29;
constexpr u32 SetImageData2 = kIconaDummy + 30;
constexpr u32 GetImageData2 = kIconaDummy + 31;
constexpr u32 SetFrameless = kIconaDummy + 32;
constexpr u32 GetFrameless = kIconaDummy + 33;
constexpr u32 SetNewIconsSupport = kIconaDummy + 34;
constexpr u32 GetNewIconsSupport = kIconaDummy + 35;
constexpr u32 SetAspectRatio = kIconaDummy + 36;
constexpr u32 GetAspectRatio = kIconaDummy + 37;
constexpr u32 SetWidth = kIconaDummy + 38;
constexpr u32 GetWidth = kIconaDummy + 39;
constexpr u32 SetHeight = kIconaDummy + 40;
constexpr u32 GetHeight = kIconaDummy + 41;
constexpr u32 IsPaletteMapped = kIconaDummy + 42;
constexpr u32 GetScreen = kIconaDummy + 43;
constexpr u32 HasRealImage2 = kIconaDummy + 44;
constexpr u32 SetGlobalMaxNameLength = kIconaDummy + 67;
constexpr u32 GetGlobalMaxNameLength = kIconaDummy + 68;
constexpr u32 ErrorTagItem = kIconaDummy + 75;
constexpr u32 SetGlobalColorIconSupport = kIconaDummy + 77;
constexpr u32 GetGlobalColorIconSupport = kIconaDummy + 78;
constexpr u32 IsNewIcon = kIconaDummy + 79;
constexpr u32 IsNativeIcon = kIconaDummy + 80;
}

namespace get {
constexpr u32 GetDefaultType = kIconaDummy + 45;
constexpr u32 GetDefaultName = kIconaDummy + 46;
constexpr u32 FailIfUnavailable = kIconaDummy + 47;
constexpr u32 GetPaletteMappedIcon = kIconaDummy + 48;
constexpr u32 IsDefaultIcon = kIconaDummy + 49;
constexpr u32 RemapIcon = kIconaDummy + 50;
constexpr u32 GenerateImageMasks = kIconaDummy + 51;
constexpr u32 Label = kIconaDummy + 52;
constexpr u32 Screen = kIconaDummy + 69;
constexpr u32 ActivateImageData = kIconaDummy + 82;
constexpr u32 IdentifyBuffer = kIconaDummy + 122;
constexpr u32 IdentifyOnly = kIconaDummy + 123;
constexpr u32 GetArgbImageData1 = kIconaDummy + 301;
constexpr u32 GetArgbImageData2 = kIconaDummy + 303;
}

namespace put {
constexpr u32 NotifyWorkbench = kIconaDummy + 53;
constexpr u32 PutDefaultType = kIconaDummy + 54;
constexpr u32 PutDefaultName = kIconaDummy + 55;
constexpr u32 DropPlanarIconImage = kIconaDummy + 56;
constexpr u32 DropChunkyIconImage = kIconaDummy + 57;
constexpr u32 DropNewIconToolTypes = kIconaDummy + 58;
constexpr u32 OptimizeImageSpace = kIconaDummy + 59;
constexpr u32 OnlyUpdatePosition = kIconaDummy + 72;
constexpr u32 PreserveOldIconImages = kIconaDummy + 84;
}

namespace dup {
constexpr u32 DuplicateDrawerData = kIconaDummy + 60;
constexpr u32 DuplicateImages = kIconaDummy + 61;
constexpr u32 DuplicateImageData = kIconaDummy + 62;
constexpr u32 DuplicateDefaultTool = kIconaDummy + 63;
constexpr u32 DuplicateToolTypes = kIconaDummy + 64;
constexpr u32 DuplicateToolWindow = kIconaDummy + 65;
}

namespace draw {
constexpr u32 DrawInfo = kIconaDummy + 66;
constexpr u32 Frameless = kIconaDummy + 70;
constexpr u32 EraseBackground = kIconaDummy + 71;
constexpr u32 Borderless = kIconaDummy + 83;
constexpr u32 IsLink = kIconaDummy + 89;
constexpr u32 LabelShadow = kIconaDummy + 93;
constexpr u32 LabelOutline = kIconaDummy + 94;
}

}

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

constexpr u32 kNoTransparentColour = 0xFFFFFFFFu;

struct ColourImages {
    u32 width = 0;
    u32 height = 0;
    u32 real = 0;              // 0: none; 1 or 2 images the file held
    const u8* argb[2]{};       // host A,R,G,B bytes, width*height*4 each
    const u8* mask[2]{};       // host masks, row_bytes(width)*height each, or null
    bool frameless = false;
    // Palette-mapped images keep their indices and palettes for
    // ICONCTRLA_GetImageData and GetPalette; ARGB ones do not.
    bool palette_mapped = false;
    const u8* chunky[2]{};     // host palette indices, width*height each
    const u8* palette[2]{};    // host R,G,B triples, palette_colours each
    u32 palette_colours[2]{};
    u32 transparent[2]{};      // palette index, or kNoTransparentColour
};

enum class TailStatus : u8 { None, Ok, Bad };

// The FORM ICON part an OS 3.5 or OS 4 icon appends to its classic parts,
// read into host memory: A,R,G,B images or palette indices with palettes.
class ColourTail {
public:
    ColourTail() = default;
    ColourTail(const ColourTail&) = delete;
    ColourTail& operator=(const ColourTail&) = delete;
    ~ColourTail() { ::operator delete(data_); }

    // Fills images from the colour part in tail. None when the tail holds
    // no colour images, Bad when it holds a colour part whose bounds fail;
    // images stays empty unless the result is Ok.
    TailStatus read(const u8* tail, u32 bytes, ColourImages& images);

private:
    u8* data_ = nullptr;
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
