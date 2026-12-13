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

// The PNG icon format of MorphOS, AROS, AmigaOS 4 and PowerIcons: one PNG
// datastream, or two back to back (normal, selected), whose first carries
// the DiskObject's other fields in an "icOn" chunk. Pure byte work: nothing
// here calls the OS.

namespace hombre::icon_png {

inline constexpr u8 kSignature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
inline constexpr u8 kIconChunk[4] = {'i', 'c', 'O', 'n'};
inline constexpr u32 kMaxSide = 256;       // either side of a colour image
inline constexpr u32 kMaxChunkLength = 0x7FFFFFFF;

namespace attr {
inline constexpr u32 IconX = 0x80001001;
inline constexpr u32 IconY = 0x80001002;
inline constexpr u32 DrawerX = 0x80001003;
inline constexpr u32 DrawerY = 0x80001004;
inline constexpr u32 DrawerWidth = 0x80001005;
inline constexpr u32 DrawerHeight = 0x80001006;
inline constexpr u32 DrawerFlags = 0x80001007;
inline constexpr u32 ToolWindow = 0x80001008;    // string
inline constexpr u32 StackSize = 0x80001009;
inline constexpr u32 DefaultTool = 0x8000100A;   // string
inline constexpr u32 ToolType = 0x8000100B;      // string, one per tool type
inline constexpr u32 ViewModes = 0x8000100C;
inline constexpr u32 DrawerCurrentX = 0x8000100D;
inline constexpr u32 DrawerCurrentY = 0x8000100E;
inline constexpr u32 Type = 0x8000100F;
inline constexpr u32 Frameless = 0x80001010;
inline constexpr u32 DrawerFlags3 = 0x80001011;
inline constexpr u32 ViewModes2 = 0x80001012;
inline constexpr u32 DrawerFlags2 = 0x80001107;
}

constexpr bool is_text_tag(u32 tag) {
    return tag == attr::ToolWindow || tag == attr::DefaultTool || tag == attr::ToolType;
}

// The numeric tags Attrs keeps, in this order; -1 for any other tag.
inline constexpr u32 kNumbers = 16;
constexpr i32 number_index(u32 tag) {
    switch (tag) {
    case attr::IconX: return 0;
    case attr::IconY: return 1;
    case attr::DrawerX: return 2;
    case attr::DrawerY: return 3;
    case attr::DrawerWidth: return 4;
    case attr::DrawerHeight: return 5;
    case attr::DrawerFlags: return 6;
    case attr::StackSize: return 7;
    case attr::ViewModes: return 8;
    case attr::DrawerCurrentX: return 9;
    case attr::DrawerCurrentY: return 10;
    case attr::Type: return 11;
    case attr::Frameless: return 12;
    case attr::DrawerFlags3: return 13;
    case attr::ViewModes2: return 14;
    case attr::DrawerFlags2: return 15;
    default: return -1;
    }
}

// The PNG CRC of a chunk: over its four type bytes and its data.
u32 chunk_crc(const u8* type, const u8* data, u32 bytes);

struct Stream {
    u32 start = 0;        // offset of the signature
    u32 end = 0;          // one past the IEND chunk's CRC
    u32 width = 0;        // from IHDR
    u32 height = 0;
    u32 icon_chunk = 0;   // offset of the first icOn chunk's length field, 0 for none
    u32 icon_data = 0;    // offset of its data
    u32 icon_bytes = 0;   // its data length
    bool icon_crc_ok = false;
};

struct Layout {
    Stream first;
    bool has_second = false;  // a whole second datastream follows the first
    Stream second;
    u32 rest = 0;             // offset of the bytes after the streams read
};

enum class Split : u8 { Ok, NotPng, Malformed };
Split split(const u8* file, u32 bytes, Layout& out);

// Copies the stream s of file to out without its icOn chunks; out holds
// s.end - s.start bytes. The bytes written.
u32 strip_icon_chunks(const u8* file, const Stream& s, u8* out);

struct Item {
    u32 tag = 0;
    u32 value = 0;              // numeric items
    const u8* text = nullptr;   // string items, without the NUL
    u32 text_bytes = 0;
    u32 at = 0;                 // the item's offset in the data
    u32 bytes = 0;              // the item's whole length, tag included
};

struct Reader {
    const u8* data = nullptr;
    u32 bytes = 0;
    u32 pos = 0;
    bool bad = false;
    bool next(Item& item);
};

struct Attrs {
    u32 value[kNumbers]{};
    bool has[kNumbers]{};
    bool has_default_tool = false;
    const u8* default_tool = nullptr;  // without the NUL
    u32 default_tool_bytes = 0;
    bool has_tool_window = false;
    const u8* tool_window = nullptr;
    u32 tool_window_bytes = 0;
    u32 tool_type_count = 0;
    u32 tool_type_bytes = 0;           // every tool type's bytes with its NUL
    bool bad = false;                  // the data ended inside an item
};
void parse(const u8* data, u32 bytes, Attrs& out);

// What a DiskObject says, for the encoder. Strings are host bytes; tool
// types are tool_type_count NUL-terminated strings one after another.
struct Fields {
    u32 stack = 0;
    u32 type = 0;
    bool has_position = false;
    u32 icon_x = 0;
    u32 icon_y = 0;
    bool has_drawer = false;
    u32 drawer_x = 0;        // sign-extended nw_LeftEdge
    u32 drawer_y = 0;
    u32 drawer_width = 0;
    u32 drawer_height = 0;
    u32 drawer_current_x = 0;
    u32 drawer_current_y = 0;
    u32 drawer_flags = 0;    // dd_Flags
    u32 view_modes = 0;      // dd_ViewModes
    bool has_default_tool = false;
    const u8* default_tool = nullptr;
    u32 default_tool_bytes = 0;     // without the NUL
    bool has_tool_window = false;
    const u8* tool_window = nullptr;
    u32 tool_window_bytes = 0;
    const u8* tool_types = nullptr;
    u32 tool_type_count = 0;
    u32 tool_type_bytes = 0;        // with every NUL
};

// The icOn data for f followed by every item of old (the file's icOn data,
// may be null) whose tag f does not own, in old's order and byte for byte.
// out null only measures. The length.
u32 encode(const Fields& f, const u8* old, u32 old_bytes, u8* out);

// old's items without IconX and IconY, after IconX x and IconY y when
// has_position. out null only measures. The length.
u32 encode_position(const u8* old, u32 old_bytes, bool has_position, u32 x, u32 y, u8* out);

// The icon file again: the first stream's chunks without its icOn chunks,
// then an icOn chunk of icon_data, then its IEND chunk, then every byte
// from layout.first.end to the file's end as it was. out null only
// measures. The length.
u32 rewrite(const u8* file, u32 bytes, const Layout& layout, const u8* icon_data,
            u32 icon_bytes, u8* out);

// A channel of a selected image made from a normal one, and the colour
// ChangeToSelectedIconColor gives.
constexpr u8 selected_channel(u8 c) { return static_cast<u8>(c * 2u / 3u); }

// R,G,B,A bytes to A,R,G,B, in place.
void rgba_to_argb(u8* pixels, u32 count);
// The selected image made from an A,R,G,B one: selected_channel on R, G, B.
void make_selected(const u8* argb, u8* out, u32 count);

inline constexpr u32 kWorkbenchColours[4] = {0xAAAAAA, 0x000000, 0xFFFFFF, 0x6688BB};
constexpr u32 row_bytes(u32 width) { return (width + 15) / 16 * 2; }
// Two planes in kWorkbenchColours and a one-plane mask of an A,R,G,B
// image. planes: 2 * row_bytes(width) * height bytes, plane 0 first;
// mask: row_bytes(width) * height bytes. Both cleared first.
void to_planar(const u8* argb, u32 width, u32 height, u8* planes, u8* mask);

}
