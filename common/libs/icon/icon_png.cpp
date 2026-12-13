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

#include "icon_png.hpp"

#include "../../image/remap.hpp"

namespace hombre::icon_png {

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

u32 chunk_crc(const u8* type, const u8* data, u32 bytes) {
    u32 crc = 0xFFFFFFFFu;
    for (u32 i = 0; i < 4; ++i) {
        crc ^= type[i];
        for (u32 bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) != 0 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    for (u32 i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for (u32 bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) != 0 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return ~crc;
}

namespace {

u32 read_be32(const u8* at) {
    return (u32{at[0]} << 24) | (u32{at[1]} << 16) | (u32{at[2]} << 8) | at[3];
}

bool same_type(const u8* type, const char* id) {
    for (u32 i = 0; i < 4; ++i) {
        if (type[i] != static_cast<u8>(id[i])) {
            return false;
        }
    }
    return true;
}

bool letter(u8 c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Writes big-endian bytes to out while counting. A null out only measures:
// the caller then allocates the counted bytes and calls again.
struct ByteWriter {
    u8* out = nullptr;
    u32 pos = 0;
    bool full = false;

    void put(const u8* data, u32 bytes) {
        if (full || bytes == 0) {
            return;
        }
        if (bytes > 0xFFFFFFFFu - pos) {
            full = true;
            return;
        }
        if (out != nullptr) {
            __builtin_memcpy(out + pos, data, bytes);
        }
        pos += bytes;
    }

    void u8v(u32 value) {
        const u8 byte = static_cast<u8>(value);
        put(&byte, 1);
    }

    void u32v(u32 value) {
        const u8 bytes[4] = {static_cast<u8>(value >> 24), static_cast<u8>(value >> 16),
                             static_cast<u8>(value >> 8), static_cast<u8>(value)};
        put(bytes, 4);
    }
};

void write_number(ByteWriter& w, u32 tag, u32 value) {
    w.u32v(tag);
    w.u32v(value);
}

void write_text(ByteWriter& w, u32 tag, const u8* text, u32 bytes) {
    w.u32v(tag);
    w.put(text, bytes);
    w.u8v(0);
}

// The tags encode writes from its Fields; every other tag of the old data
// is copied through.
bool owned(u32 tag, bool has_drawer) {
    switch (tag) {
    case attr::IconX:
    case attr::IconY:
    case attr::StackSize:
    case attr::Type:
    case attr::DefaultTool:
    case attr::ToolWindow:
    case attr::ToolType: return true;
    case attr::DrawerX:
    case attr::DrawerY:
    case attr::DrawerWidth:
    case attr::DrawerHeight:
    case attr::DrawerCurrentX:
    case attr::DrawerCurrentY:
    case attr::DrawerFlags2:
    case attr::ViewModes: return has_drawer;
    default: return false;
    }
}

Split parse_stream(const u8* file, u32 bytes, u32 start, Stream& out) {
    out = Stream{};
    out.start = start;
    u32 pos = start + 8;
    bool first = true;
    for (;;) {
        if (bytes - pos < 8) {
            return Split::Malformed;
        }
        const u32 length = read_be32(file + pos);
        const u8* type = file + pos + 4;
        if (length > kMaxChunkLength ||
            static_cast<u64>(length) + 12 > static_cast<u64>(bytes) - pos) {
            return Split::Malformed;
        }
        for (u32 i = 0; i < 4; ++i) {
            if (!letter(type[i])) {
                return Split::Malformed;
            }
        }
        const u8* data = file + pos + 8;
        if (first) {
            if (!same_type(type, "IHDR") || length != 13) {
                return Split::Malformed;
            }
            out.width = read_be32(data);
            out.height = read_be32(data + 4);
            if (out.width == 0 || out.width > kMaxSide || out.height == 0 ||
                out.height > kMaxSide) {
                return Split::Malformed;
            }
            first = false;
        }
        if (out.icon_chunk == 0 && same_type(type, "icOn")) {
            out.icon_chunk = pos;
            out.icon_data = pos + 8;
            out.icon_bytes = length;
            out.icon_crc_ok = chunk_crc(type, data, length) == read_be32(data + length);
        }
        if (same_type(type, "IEND")) {
            out.end = pos + 12 + length;
            return Split::Ok;
        }
        pos += 12 + length;
    }
}

// The workbench palette's pen nearest to a cube colour, squared distance,
// the first pen on a tie.
constexpr u32 workbench_pen(u8 red, u8 green, u8 blue) {
    u32 best = 0;
    u32 best_distance = 0xFFFFFFFFu;
    for (u32 i = 0; i < 4; ++i) {
        const u32 colour = kWorkbenchColours[i];
        const i32 dr = static_cast<i32>(red) - static_cast<i32>((colour >> 16) & 0xFF);
        const i32 dg = static_cast<i32>(green) - static_cast<i32>((colour >> 8) & 0xFF);
        const i32 db = static_cast<i32>(blue) - static_cast<i32>(colour & 0xFF);
        const u32 distance = static_cast<u32>(dr * dr + dg * dg + db * db);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    return best;
}

constexpr u32 cube_pen(u32 index) {
    u8 red = 0;
    u8 green = 0;
    u8 blue = 0;
    image::remap::cube_colour(index, 2, red, green, blue);
    return workbench_pen(red, green, blue);
}

constexpr u32 kCubePens[8] = {cube_pen(0), cube_pen(1), cube_pen(2), cube_pen(3),
                              cube_pen(4), cube_pen(5), cube_pen(6), cube_pen(7)};

}  // namespace

Split split(const u8* file, u32 bytes, Layout& out) {
    out = Layout{};
    if (file == nullptr || bytes < sizeof kSignature ||
        __builtin_memcmp(file, kSignature, sizeof kSignature) != 0) {
        return Split::NotPng;
    }
    Stream first;
    if (parse_stream(file, bytes, 0, first) != Split::Ok) {
        return Split::Malformed;
    }
    out.first = first;
    out.rest = first.end;
    if (bytes - first.end >= sizeof kSignature &&
        __builtin_memcmp(file + first.end, kSignature, sizeof kSignature) == 0) {
        Stream second;
        if (parse_stream(file, bytes, first.end, second) == Split::Ok) {
            out.has_second = true;
            out.second = second;
            out.rest = second.end;
        }
    }
    return Split::Ok;
}

u32 strip_icon_chunks(const u8* file, const Stream& s, u8* out) {
    if (file == nullptr || out == nullptr || s.end < s.start || s.end - s.start < 8) {
        return 0;
    }
    __builtin_memcpy(out, file + s.start, sizeof kSignature);
    u32 written = sizeof kSignature;
    u32 pos = s.start + 8;
    while (pos < s.end) {
        if (s.end - pos < 8) {
            break;
        }
        const u32 length = read_be32(file + pos);
        if (static_cast<u64>(length) + 12 > static_cast<u64>(s.end) - pos) {
            break;
        }
        const u32 bytes = 12 + length;
        if (!same_type(file + pos + 4, "icOn")) {
            __builtin_memcpy(out + written, file + pos, bytes);
            written += bytes;
        }
        pos += bytes;
    }
    return written;
}

bool Reader::next(Item& item) {
    if (bad) {
        return false;
    }
    if (data == nullptr) {
        bad = bytes != 0;
        return false;
    }
    if (pos == bytes) {
        return false;
    }
    if (pos > bytes || bytes - pos < 4) {
        bad = true;
        return false;
    }
    item = Item{};
    const u32 at = pos;
    const u32 tag = read_be32(data + pos);
    pos += 4;
    item.tag = tag;
    item.at = at;
    if (tag == 0) {
        pos = at;
        return false;
    }
    if (is_text_tag(tag)) {
        u32 end = pos;
        while (end < bytes && data[end] != 0) {
            ++end;
        }
        if (end == bytes) {
            bad = true;
            return false;
        }
        item.text = data + pos;
        item.text_bytes = end - pos;
        pos = end + 1;
        item.bytes = pos - at;
        return true;
    }
    if (bytes - pos < 4) {
        bad = true;
        return false;
    }
    item.value = read_be32(data + pos);
    pos += 4;
    item.bytes = pos - at;
    return true;
}

void parse(const u8* data, u32 bytes, Attrs& out) {
    for (u32 i = 0; i < kNumbers; ++i) {
        out.value[i] = 0;
        out.has[i] = false;
    }
    out.has_default_tool = false;
    out.default_tool = nullptr;
    out.default_tool_bytes = 0;
    out.has_tool_window = false;
    out.tool_window = nullptr;
    out.tool_window_bytes = 0;
    out.tool_type_count = 0;
    out.tool_type_bytes = 0;
    out.bad = false;
    Reader reader{data, bytes};
    Item item;
    while (reader.next(item)) {
        const i32 index = number_index(item.tag);
        if (index >= 0) {
            out.value[static_cast<u32>(index)] = item.value;
            out.has[static_cast<u32>(index)] = true;
        } else if (item.tag == attr::DefaultTool) {
            out.has_default_tool = true;
            out.default_tool = item.text;
            out.default_tool_bytes = item.text_bytes;
        } else if (item.tag == attr::ToolWindow) {
            out.has_tool_window = true;
            out.tool_window = item.text;
            out.tool_window_bytes = item.text_bytes;
        } else if (item.tag == attr::ToolType) {
            ++out.tool_type_count;
            const u64 total = static_cast<u64>(out.tool_type_bytes) + item.text_bytes + 1;
            if (total > 0xFFFFFFFFu) {
                out.bad = true;
                return;
            }
            out.tool_type_bytes = static_cast<u32>(total);
        }
    }
    out.bad = reader.bad;
}

u32 encode(const Fields& f, const u8* old, u32 old_bytes, u8* out) {
    ByteWriter w;
    w.out = out;
    write_number(w, attr::StackSize, f.stack);
    write_number(w, attr::Type, f.type);
    if (f.has_position) {
        write_number(w, attr::IconX, f.icon_x);
        write_number(w, attr::IconY, f.icon_y);
    }
    if (f.has_drawer) {
        write_number(w, attr::DrawerX, f.drawer_x);
        write_number(w, attr::DrawerY, f.drawer_y);
        write_number(w, attr::DrawerWidth, f.drawer_width);
        write_number(w, attr::DrawerHeight, f.drawer_height);
        write_number(w, attr::DrawerCurrentX, f.drawer_current_x);
        write_number(w, attr::DrawerCurrentY, f.drawer_current_y);
        write_number(w, attr::DrawerFlags2, f.drawer_flags);
        write_number(w, attr::ViewModes, f.view_modes);
    }
    if (f.has_default_tool) {
        write_text(w, attr::DefaultTool, f.default_tool, f.default_tool_bytes);
    }
    if (f.has_tool_window) {
        write_text(w, attr::ToolWindow, f.tool_window, f.tool_window_bytes);
    }
    const u8* at = f.tool_types;
    u32 left = f.tool_type_bytes;
    for (u32 i = 0; i < f.tool_type_count; ++i) {
        u32 length = 0;
        while (length < left && at[length] != 0) {
            ++length;
        }
        if (length == left) {
            break;
        }
        write_text(w, attr::ToolType, at, length);
        at += length + 1;
        left -= length + 1;
    }
    if (old != nullptr && old_bytes != 0) {
        Reader reader{old, old_bytes};
        Item item;
        while (reader.next(item)) {
            if (!owned(item.tag, f.has_drawer)) {
                w.put(old + item.at, item.bytes);
            }
        }
    }
    return w.pos;
}

u32 encode_position(const u8* old, u32 old_bytes, bool has_position, u32 x, u32 y, u8* out) {
    ByteWriter w;
    w.out = out;
    if (has_position) {
        write_number(w, attr::IconX, x);
        write_number(w, attr::IconY, y);
    }
    if (old != nullptr && old_bytes != 0) {
        Reader reader{old, old_bytes};
        Item item;
        while (reader.next(item)) {
            if (item.tag != attr::IconX && item.tag != attr::IconY) {
                w.put(old + item.at, item.bytes);
            }
        }
    }
    return w.pos;
}

u32 rewrite(const u8* file, u32 bytes, const Layout& layout, const u8* icon_data,
            u32 icon_bytes, u8* out) {
    const Stream& s = layout.first;
    if (file == nullptr || (icon_data == nullptr && icon_bytes != 0) || s.end < s.start ||
        s.end > bytes || s.end - s.start < 8) {
        return 0;
    }
    ByteWriter w;
    w.out = out;
    w.put(file + s.start, 8);
    u32 pos = s.start + 8;
    bool wrote_icon = false;
    while (pos < s.end) {
        if (s.end - pos < 8) {
            return 0;
        }
        const u32 length = read_be32(file + pos);
        if (static_cast<u64>(length) + 12 > static_cast<u64>(s.end) - pos) {
            return 0;
        }
        const u32 chunk_bytes = 12 + length;
        const u8* type = file + pos + 4;
        if (same_type(type, "IEND")) {
            w.u32v(icon_bytes);
            w.put(kIconChunk, 4);
            w.put(icon_data, icon_bytes);
            w.u32v(chunk_crc(kIconChunk, icon_data, icon_bytes));
            w.put(file + pos, chunk_bytes);
            pos += chunk_bytes;
            wrote_icon = true;
            break;
        }
        if (!same_type(type, "icOn")) {
            w.put(file + pos, chunk_bytes);
        }
        pos += chunk_bytes;
    }
    if (!wrote_icon) {
        return 0;
    }
    if (s.end < bytes) {
        w.put(file + s.end, bytes - s.end);
    }
    return w.pos;
}

void rgba_to_argb(u8* pixels, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        u8* pixel = pixels + static_cast<usize>(i) * 4;
        const u8 red = pixel[0];
        const u8 green = pixel[1];
        const u8 blue = pixel[2];
        const u8 alpha = pixel[3];
        pixel[0] = alpha;
        pixel[1] = red;
        pixel[2] = green;
        pixel[3] = blue;
    }
}

void make_selected(const u8* argb, u8* out, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        const u8* from = argb + static_cast<usize>(i) * 4;
        u8* to = out + static_cast<usize>(i) * 4;
        to[0] = from[0];
        to[1] = selected_channel(from[1]);
        to[2] = selected_channel(from[2]);
        to[3] = selected_channel(from[3]);
    }
}

void to_planar(const u8* argb, u32 width, u32 height, u8* planes, u8* mask) {
    if (argb == nullptr || planes == nullptr || mask == nullptr || width == 0 || height == 0 ||
        width > kMaxSide || height > kMaxSide) {
        return;
    }
    const u32 row = row_bytes(width);
    const usize plane_bytes = static_cast<usize>(row) * height;
    __builtin_memset(planes, 0, plane_bytes * 2);
    __builtin_memset(mask, 0, plane_bytes);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const u8* pixel = argb + (static_cast<usize>(y) * width + x) * 4;
            const u32 alpha = pixel[0];
            if (alpha < 128) {
                continue;
            }
            const u8 red = image::remap::blend(pixel[1], 0xAA, alpha);
            const u8 green = image::remap::blend(pixel[2], 0xAA, alpha);
            const u8 blue = image::remap::blend(pixel[3], 0xAA, alpha);
            const u32 pen = kCubePens[image::remap::cube_index(red, green, blue, x, y, 2)];
            const usize at = static_cast<usize>(y) * row + (x >> 3);
            const u8 bit = static_cast<u8>(0x80u >> (x & 7));
            mask[at] = static_cast<u8>(mask[at] | bit);
            if ((pen & 1) != 0) {
                planes[at] = static_cast<u8>(planes[at] | bit);
            }
            if ((pen & 2) != 0) {
                planes[plane_bytes + at] = static_cast<u8>(planes[plane_bytes + at] | bit);
            }
        }
    }
}

}
