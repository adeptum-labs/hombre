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

#include "icon.hpp"

#include "../../image/decode.hpp"
#include "../dos/dos.hpp"
#include "../gfx.hpp"
#include "icon_internal.hpp"
#include "icon_png.hpp"

#include <new>

// PNG icons: the DiskObject of one built from its two colour images and its
// icOn chunk, and the icOn chunk rewritten without touching the images.

namespace hombre {

using native::Bus;
using namespace icon_detail;

namespace {

constexpr u32 kMaxNameChars = 255;
constexpr u32 kMaxToolTypeEntries = Icon::kMaxInfoBytes / 5;

void* decode_alloc(void*, usize bytes) {
    return ::operator new(bytes, std::nothrow_t{});
}

void decode_release(void*, void* block, usize) { ::operator delete(block); }

bool keep_decoding(void*) { return true; }

char lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

// Whether name is "<volume>:Disk", the icon a volume root gets, and the
// volume is there.
bool is_volume_disk(Dos& dos, const char* name) {
    if (name == nullptr) {
        return false;
    }
    const char* colon = nullptr;
    u32 chars = 0;
    while (chars <= kMaxNameChars && name[chars] != '\0') {
        if (name[chars] == ':') {
            if (colon != nullptr) {
                return false;
            }
            colon = name + chars;
        }
        ++chars;
    }
    if (colon == nullptr) {
        return false;
    }
    const char* rest = colon + 1;
    for (u32 i = 0; i < 4; ++i) {
        if (lower_ascii(rest[i]) != lower_ascii("Disk"[i])) {
            return false;
        }
    }
    if (rest[4] != '\0') {
        return false;
    }
    const u32 prefix = static_cast<u32>(colon - name) + 1;
    char volume[kMaxNameChars + 2];
    if (prefix >= sizeof volume) {
        return false;
    }
    __builtin_memcpy(volume, name, prefix);
    volume[prefix] = '\0';
    return dos.examine(volume).kind == Dos::TargetKind::VolumeRoot;
}

// Copies the NUL-terminated guest string at addr into out, NUL included;
// bytes gets its length without the NUL. False when it does not fit in
// capacity bytes or the bus faults.
bool read_guest_text(Bus& b, u32 addr, u8* out, u32 capacity, u32& bytes) {
    for (u32 i = 0; i < capacity; ++i) {
        const u32 c = b.r8(addr + i);
        if (!b.ok()) {
            return false;
        }
        out[i] = static_cast<u8>(c);
        if (c == 0) {
            bytes = i;
            return true;
        }
    }
    return false;
}

// Copies the tool type strings of the guest array into out, one after
// another with their NULs; count and bytes tell what is there.
bool read_guest_tool_types(Bus& b, u32 array, u8* out, u32 capacity, u32& count, u32& bytes) {
    u32 at = 0;
    count = 0;
    for (;;) {
        if (count > kMaxToolTypeEntries) {
            return false;
        }
        const u32 entry = b.r32(array + count * 4);
        if (!b.ok()) {
            return false;
        }
        if (entry == 0) {
            bytes = at;
            return true;
        }
        u32 length = 0;
        if (!read_guest_text(b, entry, out + at, capacity - at, length)) {
            return false;
        }
        at += length + 1;
        ++count;
    }
}

}  // namespace

u8 Icon::object_type(const char* name) {
    if (is_volume_disk(*dos_, name)) {
        return kWBDisk;
    }
    if (name == nullptr) {
        return kWBProject;
    }
    const Dos::Target target = dos_->examine(name);
    if (target.kind == Dos::TargetKind::Dir) {
        return kWBDrawer;
    }
    if (target.kind == Dos::TargetKind::VolumeRoot) {
        return kWBDisk;
    }
    if (target.kind == Dos::TargetKind::File) {
        u8 magic[4]{};
        if (dos_->read_head(name, magic, sizeof magic) && magic[0] == 0x00 && magic[1] == 0x00 &&
            magic[2] == 0x03 && magic[3] == 0xF3) {
            return kWBTool;
        }
    }
    return kWBProject;
}

u8 Icon::checked_type(const char* name, u32 type) {
    if (type < 1 || type > 8) {
        return object_type(name);
    }
    if (name == nullptr) {
        return static_cast<u8>(type);
    }
    if (is_volume_disk(*dos_, name)) {
        return kWBDisk;
    }
    const Dos::Target target = dos_->examine(name);
    if (target.kind == Dos::TargetKind::Dir &&
        (type == kWBTool || type == kWBProject || type == kWBDisk)) {
        return kWBDrawer;
    }
    if (target.kind == Dos::TargetKind::File &&
        (type == kWBDisk || type == kWBDrawer || type == kWBGarbage)) {
        return object_type(name);
    }
    return static_cast<u8>(type);
}

u32 Icon::build_png_object(const char* name, const u8* file, u32 bytes) {
    icon_png::Layout layout;
    if (icon_png::split(file, bytes, layout) != icon_png::Split::Ok) {
        set_io_error(ndk::ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    icon_png::Attrs attrs;
    if (layout.first.icon_chunk != 0) {
        icon_png::parse(file + layout.first.icon_data, layout.first.icon_bytes, attrs);
        if (!layout.first.icon_crc_ok || attrs.bad) {
            LogLine().text("icon: ").text(name != nullptr ? name : "icon")
                .text(" has a damaged icOn chunk").send();
        }
    }
    const u32 width = layout.first.width;
    const u32 height = layout.first.height;
    const u32 row = icon_png::row_bytes(width);
    const u32 image_bytes = width * height * 4;
    HostBuffer png(layout.first.end - layout.first.start);
    HostBuffer pixels(2 * image_bytes);
    HostBuffer planar(6 * row * height);
    if (png.data() == nullptr || pixels.data() == nullptr || planar.data() == nullptr) {
        set_io_error(ndk::ERROR_NO_FREE_STORE);
        return 0;
    }
    const u32 png_bytes = icon_png::strip_icon_chunks(file, layout.first, png.data());
    if (png_bytes == 0) {
        set_io_error(ndk::ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    const hombre::image::Allocator host{nullptr, decode_alloc, decode_release};
    const hombre::image::Allocator work{nullptr, decode_alloc, decode_release};
    const hombre::image::Progress progress{nullptr, keep_decoding};
    hombre::image::Status status =
        hombre::image::decode(png.data(), png_bytes, host, work, pixels.data(), image_bytes,
                              progress);
    if (status != hombre::image::Status::Ok && status != hombre::image::Status::Partial) {
        set_io_error(ndk::ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    u32 real = 1;
    if (layout.has_second && layout.second.width == width && layout.second.height == height) {
        HostBuffer second_png(layout.second.end - layout.second.start);
        if (second_png.data() == nullptr) {
            set_io_error(ndk::ERROR_NO_FREE_STORE);
            return 0;
        }
        const u32 second_bytes =
            icon_png::strip_icon_chunks(file, layout.second, second_png.data());
        status = second_bytes != 0
                     ? hombre::image::decode(second_png.data(), second_bytes, host, work,
                                             pixels.data() + image_bytes, image_bytes, progress)
                     : hombre::image::Status::Corrupt;
        if (status == hombre::image::Status::Ok ||
            status == hombre::image::Status::Partial) {
            real = 2;
        }
    }
    if (layout.has_second && real == 1) {
        LogLine().text("icon: ").text(name != nullptr ? name : "icon")
            .text(" keeps its second image but cannot show it").send();
    }
    icon_png::rgba_to_argb(pixels.data(), width * height);
    if (real == 2) {
        icon_png::rgba_to_argb(pixels.data() + image_bytes, width * height);
    } else {
        icon_png::make_selected(pixels.data(), pixels.data() + image_bytes, width * height);
    }
    u8* plane_data = planar.data();
    icon_png::to_planar(pixels.data(), width, height, plane_data, plane_data + 2 * row * height);
    if (real == 2) {
        icon_png::to_planar(pixels.data() + image_bytes, width, height,
                            plane_data + 3 * row * height, plane_data + 5 * row * height);
    }

    HostBuffer tools(attrs.tool_type_bytes + 4 * attrs.tool_type_count);
    u32 tool_count = 0;
    u32 tool_bytes = 0;
    if (attrs.tool_type_count != 0) {
        if (tools.data() == nullptr) {
            set_io_error(ndk::ERROR_NO_FREE_STORE);
            return 0;
        }
        icon_png::Reader reader{file + layout.first.icon_data, layout.first.icon_bytes};
        icon_png::Item item;
        while (reader.next(item)) {
            if (item.tag != icon_png::attr::ToolType) {
                continue;
            }
            write_be32(tools.data() + tool_bytes, item.text_bytes + 1);
            __builtin_memcpy(tools.data() + tool_bytes + 4, item.text, item.text_bytes);
            tools.data()[tool_bytes + 4 + item.text_bytes] = 0;
            tool_bytes += item.text_bytes + 5;
            ++tool_count;
        }
    }

    IconFile info;
    info.format = kFormatPng;
    info.width = static_cast<i32>(width);
    info.height = static_cast<i32>(height);
    info.flags = kGflgGadgImage | (real == 2 ? kGflgGadghImage : kGflgGadghComp);
    info.activation = ndk::GACT_RELVERIFY;
    info.gadget_type = 1;
    info.user_data = kDiskRevision;
    const u32 type_index = static_cast<u32>(icon_png::number_index(icon_png::attr::Type));
    info.type = checked_type(name, attrs.has[type_index] ? attrs.value[type_index] : 0);
    const u32 icon_x = static_cast<u32>(icon_png::number_index(icon_png::attr::IconX));
    const u32 icon_y = static_cast<u32>(icon_png::number_index(icon_png::attr::IconY));
    const bool has_position = attrs.has[icon_x] && attrs.has[icon_y];
    info.current_x =
        has_position ? static_cast<i32>(attrs.value[icon_x]) : static_cast<i32>(kNoIconPosition);
    info.current_y =
        has_position ? static_cast<i32>(attrs.value[icon_y]) : static_cast<i32>(kNoIconPosition);
    const u32 stack_index = static_cast<u32>(icon_png::number_index(icon_png::attr::StackSize));
    info.stack_size = attrs.has[stack_index] ? static_cast<i32>(attrs.value[stack_index])
                                             : static_cast<i32>(kDefaultStack);
    info.render.present = true;
    info.render.width = info.width;
    info.render.height = info.height;
    info.render.depth = 2;
    info.render.plane_pick = 3;
    info.render.plane_on_off = 0;
    info.render.has_data = true;
    info.render.data = plane_data;
    info.render.bytes = 2 * row * height;
    if (real == 2) {
        info.select.present = true;
        info.select.width = info.width;
        info.select.height = info.height;
        info.select.depth = 2;
        info.select.plane_pick = 3;
        info.select.plane_on_off = 0;
        info.select.has_data = true;
        info.select.data = plane_data + 3 * row * height;
        info.select.bytes = 2 * row * height;
    }
    if (attrs.has_default_tool) {
        info.has_default_tool = true;
        info.default_tool = reinterpret_cast<const char*>(attrs.default_tool);
        info.default_tool_bytes = attrs.default_tool_bytes + 1;
    }
    if (attrs.has_tool_window) {
        info.has_tool_window = true;
        info.tool_window = reinterpret_cast<const char*>(attrs.tool_window);
        info.tool_window_bytes = attrs.tool_window_bytes + 1;
    }
    if (tool_count != 0) {
        info.has_tool_types = true;
        info.tool_types = tools.data();
        info.tool_type_count = tool_count;
        info.tool_type_bytes = tool_bytes;
    }
    info.has_drawer = info.type == kWBDisk || info.type == kWBDrawer || info.type == kWBGarbage;
    if (info.has_drawer) {
        const u32 drawer_x = static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerX));
        const u32 drawer_y = static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerY));
        const u32 drawer_width =
            static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerWidth));
        const u32 drawer_height =
            static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerHeight));
        const u32 drawer_current_x =
            static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerCurrentX));
        const u32 drawer_current_y =
            static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerCurrentY));
        const u32 drawer_flags =
            static_cast<u32>(icon_png::number_index(icon_png::attr::DrawerFlags2));
        const u32 view_modes =
            static_cast<u32>(icon_png::number_index(icon_png::attr::ViewModes));
        u32 box_width = attrs.has[drawer_width] ? attrs.value[drawer_width] : 0;
        u32 box_height = attrs.has[drawer_height] ? attrs.value[drawer_height] : 0;
        if (box_width == 0) {
            box_width = 305;
        }
        if (box_height == 0) {
            box_height = 100;
        }
        write_be16(info.drawer_window + ndk::nw_LeftEdge,
                   attrs.has[drawer_x] ? attrs.value[drawer_x] : 0);
        write_be16(info.drawer_window + ndk::nw_TopEdge,
                   attrs.has[drawer_y] ? attrs.value[drawer_y] : 0);
        write_be16(info.drawer_window + ndk::nw_Width, box_width);
        write_be16(info.drawer_window + ndk::nw_Height, box_height);
        write_be32(info.drawer_window + drawer::CurrentX,
                   attrs.has[drawer_current_x] ? attrs.value[drawer_current_x] : 0);
        write_be32(info.drawer_window + drawer::CurrentY,
                   attrs.has[drawer_current_y] ? attrs.value[drawer_current_y] : 0);
        info.drawer_flags = attrs.has[drawer_flags] ? attrs.value[drawer_flags] : 0;
        info.drawer_view_modes =
            attrs.has[view_modes] ? attrs.value[view_modes] & 0xFFFF : 0;
    }
    info.colour.width = width;
    info.colour.height = height;
    info.colour.real = real;
    info.colour.argb[0] = pixels.data();
    info.colour.argb[1] = pixels.data() + image_bytes;
    info.colour.mask[0] = plane_data + 2 * row * height;
    info.colour.mask[1] = real == 2 ? plane_data + 5 * row * height : nullptr;
    const u32 frameless = static_cast<u32>(icon_png::number_index(icon_png::attr::Frameless));
    info.colour.frameless =
        !attrs.has[frameless] || attrs.value[frameless] != 0;
    info.keep = file;
    info.keep_bytes = bytes;
    return build_object(info);
}

bool Icon::encode_png(Bus& b, u32 object, const Block& block, HostBuffer& out, u32& length,
                      u32& error) {
    error = 0;
    length = 0;
    if (block.keep_bytes == 0) {
        error = ndk::ERROR_OBJECT_WRONG_TYPE;
        set_io_error(error);
        return false;
    }
    HostBuffer kept(block.keep_bytes);
    if (kept.data() == nullptr) {
        error = ndk::ERROR_NO_FREE_STORE;
        set_io_error(error);
        return false;
    }
    const u8* from = b.bytes_at(object + block.keep, block.keep_bytes);
    if (from == nullptr) {
        error = ndk::ERROR_REQUIRED_ARG_MISSING;
        set_io_error(error);
        return false;
    }
    __builtin_memcpy(kept.data(), from, block.keep_bytes);
    icon_png::Layout layout;
    if (icon_png::split(kept.data(), block.keep_bytes, layout) != icon_png::Split::Ok) {
        error = ndk::ERROR_OBJECT_WRONG_TYPE;
        set_io_error(error);
        return false;
    }
    HostBuffer strings(kMaxInfoBytes);
    if (strings.data() == nullptr) {
        error = ndk::ERROR_NO_FREE_STORE;
        set_io_error(error);
        return false;
    }
    icon_png::Fields fields;
    fields.stack = b.r32(object + disk_object::StackSize);
    fields.type = b.r8(object + disk_object::Type);
    const u32 current_x = b.r32(object + disk_object::CurrentX);
    const u32 current_y = b.r32(object + disk_object::CurrentY);
    fields.has_position = !(current_x == kNoIconPosition && current_y == kNoIconPosition);
    fields.icon_x = current_x;
    fields.icon_y = current_y;
    const u32 drawer = b.r32(object + disk_object::DrawerData);
    if (drawer != 0) {
        fields.has_drawer = true;
        fields.drawer_x = static_cast<u32>(
            static_cast<i32>(static_cast<i16>(b.r16(drawer + ndk::nw_LeftEdge))));
        fields.drawer_y = static_cast<u32>(
            static_cast<i32>(static_cast<i16>(b.r16(drawer + ndk::nw_TopEdge))));
        fields.drawer_width = b.r16(drawer + ndk::nw_Width);
        fields.drawer_height = b.r16(drawer + ndk::nw_Height);
        fields.drawer_current_x = b.r32(drawer + drawer::CurrentX);
        fields.drawer_current_y = b.r32(drawer + drawer::CurrentY);
        const u32 user_data = b.r32(object + disk_object::Gadget + ndk::gg_UserData);
        if ((user_data & kDiskRevisionMask) == kDiskRevision) {
            fields.drawer_flags = b.r32(drawer + drawer::Flags);
            fields.view_modes = b.r16(drawer + drawer::ViewModes) & 0xFFFF;
        }
    }
    u32 used = 0;
    const u32 default_tool = b.r32(object + disk_object::DefaultTool);
    if (default_tool != 0) {
        u32 text_bytes = 0;
        if (!read_guest_text(b, default_tool, strings.data() + used, kMaxInfoBytes - used,
                             text_bytes)) {
            error = ndk::ERROR_OBJECT_TOO_LARGE;
            set_io_error(error);
            return false;
        }
        fields.has_default_tool = true;
        fields.default_tool = strings.data() + used;
        fields.default_tool_bytes = text_bytes;
        used += text_bytes + 1;
    }
    const u32 tool_window = b.r32(object + disk_object::ToolWindow);
    if (tool_window != 0) {
        u32 text_bytes = 0;
        if (!read_guest_text(b, tool_window, strings.data() + used, kMaxInfoBytes - used,
                             text_bytes)) {
            error = ndk::ERROR_OBJECT_TOO_LARGE;
            set_io_error(error);
            return false;
        }
        fields.has_tool_window = true;
        fields.tool_window = strings.data() + used;
        fields.tool_window_bytes = text_bytes;
        used += text_bytes + 1;
    }
    const u32 tool_types = b.r32(object + disk_object::ToolTypes);
    if (tool_types != 0) {
        u32 count = 0;
        u32 bytes = 0;
        if (!read_guest_tool_types(b, tool_types, strings.data() + used, kMaxInfoBytes - used,
                                   count, bytes)) {
            error = ndk::ERROR_OBJECT_TOO_LARGE;
            set_io_error(error);
            return false;
        }
        fields.tool_types = strings.data() + used;
        fields.tool_type_count = count;
        fields.tool_type_bytes = bytes;
    }
    if (!b.ok()) {
        error = ndk::ERROR_REQUIRED_ARG_MISSING;
        set_io_error(error);
        return false;
    }
    const u8* old = layout.first.icon_chunk != 0 ? kept.data() + layout.first.icon_data : nullptr;
    const u32 old_bytes = layout.first.icon_bytes;
    const u32 icon_bytes = icon_png::encode(fields, old, old_bytes, nullptr);
    HostBuffer icon(icon_bytes);
    if (icon.data() == nullptr) {
        error = ndk::ERROR_NO_FREE_STORE;
        set_io_error(error);
        return false;
    }
    if (icon_png::encode(fields, old, old_bytes, icon.data()) != icon_bytes) {
        error = ndk::ERROR_OBJECT_WRONG_TYPE;
        set_io_error(error);
        return false;
    }
    const u32 total =
        icon_png::rewrite(kept.data(), block.keep_bytes, layout, icon.data(), icon_bytes, nullptr);
    if (total == 0) {
        error = ndk::ERROR_OBJECT_WRONG_TYPE;
        set_io_error(error);
        return false;
    }
    if (total > out.size()) {
        error = ndk::ERROR_OBJECT_TOO_LARGE;
        set_io_error(error);
        return false;
    }
    if (icon_png::rewrite(kept.data(), block.keep_bytes, layout, icon.data(), icon_bytes,
                          out.data()) != total) {
        error = ndk::ERROR_OBJECT_WRONG_TYPE;
        set_io_error(error);
        return false;
    }
    length = total;
    return true;
}

}
