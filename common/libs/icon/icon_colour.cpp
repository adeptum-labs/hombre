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
// The colour part an OS 3.5 or OS 4 icon appends to a classic icon is read
// into the same colour images.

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

// The chunks of the FORM ICON tail OS 3.5 and OS 4 icons append to their
// classic parts.

constexpr u32 kFaceBytes = 6;
constexpr u32 kImagBytes = 10;
constexpr u32 kArgbBytes = 10;
constexpr u32 kPaletteBytesPerColour = 3;
constexpr u32 kMaxPaletteBytes = 256 * kPaletteBytesPerColour;

struct Chunk {
    const u8* id = nullptr;
    const u8* data = nullptr;
    u32 bytes = 0;
};

bool same_id(const u8* at, const char* id) {
    for (u32 i = 0; i < 4; ++i) {
        if (at[i] != static_cast<u8>(id[i])) {
            return false;
        }
    }
    return true;
}

u32 be16(const u8* at) { return (u32{at[0]} << 8) | at[1]; }

// Where the FORM ICON of a kept classic tail starts and ends.
TailStatus find_icon_form(const u8* tail, u32 bytes, u32& start, u32& end) {
    if (tail == nullptr || bytes < 12) {
        return TailStatus::None;
    }
    const u32 limit = bytes < 16 ? bytes : 16;
    u32 at = 0;
    while (at < limit) {
        if (at + 4 <= bytes && same_id(tail + at, "FORM")) {
            break;
        }
        ++at;
    }
    if (at == limit) {
        return TailStatus::None;
    }
    if (bytes - at < 12) {
        return TailStatus::Bad;
    }
    if (!same_id(tail + at + 8, "ICON")) {
        return TailStatus::None;
    }
    const u32 length = read_be32(tail + at + 4);
    if (length < 4 || static_cast<u64>(length) > static_cast<u64>(bytes - at - 8)) {
        return TailStatus::Bad;
    }
    start = at;
    end = at + 8 + length;
    return TailStatus::Ok;
}

// 1 for a chunk, 0 at the form's end, -1 when a chunk crosses it. Chunks
// are padded to an even length.
i32 next_chunk(const u8* tail, u32& pos, u32 end, Chunk& out) {
    if (pos == end) {
        return 0;
    }
    if (end - pos < 8) {
        return -1;
    }
    const u32 length = read_be32(tail + pos + 4);
    const u64 whole = 8ull + length + (length & 1u);
    if (whole > static_cast<u64>(end - pos)) {
        return -1;
    }
    out.id = tail + pos;
    out.data = tail + pos + 8;
    out.bytes = length;
    pos += static_cast<u32>(whole);
    return 1;
}

struct ImagHeader {
    u32 transparent = 0;
    u32 colours = 0;
    u32 flags = 0;
    u32 format = 0;
    u32 palette_format = 0;
    u32 depth = 0;
    u32 image_bytes = 0;
    u32 palette_bytes = 0;
};

bool read_imag_header(const Chunk& chunk, ImagHeader& h) {
    if (chunk.bytes < kImagBytes) {
        return false;
    }
    h.transparent = chunk.data[0];
    h.colours = u32{chunk.data[1]} + 1;
    h.flags = chunk.data[2];
    h.format = chunk.data[3];
    h.palette_format = chunk.data[4];
    h.depth = chunk.data[5];
    if (h.format > 1 || h.palette_format > 1 || h.depth < 1 || h.depth > 8) {
        return false;
    }
    h.image_bytes = be16(chunk.data + 6) + 1;
    h.palette_bytes = be16(chunk.data + 8) + 1;
    if (static_cast<u64>(h.image_bytes) > static_cast<u64>(chunk.bytes) - kImagBytes) {
        return false;
    }
    const u32 left = chunk.bytes - kImagBytes - h.image_bytes;
    if ((h.flags & 2) != 0 && h.palette_bytes > left) {
        return false;
    }
    return true;
}

// Values of depth bits, MSB-first, as the IMAG image and its RLE runs hold
// them.
struct Bits {
    const u8* data = nullptr;
    u32 bits = 0;
    u32 pos = 0;
    bool bad = false;

    u32 get(u32 count) {
        if (bad || static_cast<u64>(pos) + count > bits) {
            bad = true;
            return 0;
        }
        u32 value = 0;
        for (u32 i = 0; i < count; ++i) {
            value = (value << 1) | ((data[pos >> 3] >> (7 - (pos & 7))) & 1u);
            ++pos;
        }
        return value;
    }
};

// Expands runs of width bit values into count bytes. False when the data
// ends early or a run goes past the end.
bool read_runs(Bits& bits, u32 width, u32 count, u8* out) {
    u32 at = 0;
    while (at < count) {
        const u32 control = bits.get(8);
        if (bits.bad) {
            return false;
        }
        if (control == 128) {
            continue;
        }
        const u32 run = control < 128 ? control + 1 : 257 - control;
        if (run > count - at) {
            return false;
        }
        if (control < 128) {
            for (u32 i = 0; i < run; ++i) {
                out[at++] = static_cast<u8>(bits.get(width));
            }
        } else {
            const u32 value = bits.get(width);
            for (u32 i = 0; i < run; ++i) {
                out[at++] = static_cast<u8>(value);
            }
        }
        if (bits.bad) {
            return false;
        }
    }
    return true;
}

// Fills indices with the image's palette indices and palette with its
// colours; a second image without a palette takes the first's. An image
// not run length encoded holds one byte a pixel, whatever its depth.
bool read_imag(const Chunk& chunk, u32 pixels, u8* indices, u32& colours, u32& transparent,
               u8* palette, const u8* reused_palette, u32 reused_colours) {
    ImagHeader h;
    if (!read_imag_header(chunk, h)) {
        return false;
    }
    const u8* image = chunk.data + kImagBytes;
    if (h.format == 0) {
        if (h.image_bytes < pixels) {
            return false;
        }
        __builtin_memcpy(indices, image, pixels);
    } else {
        Bits bits{image, h.image_bytes * 8, 0, false};
        if (!read_runs(bits, h.depth, pixels, indices)) {
            return false;
        }
    }
    if ((h.flags & 2) != 0) {
        const u32 bytes = h.colours * kPaletteBytesPerColour;
        if (h.palette_format == 0) {
            if (h.palette_bytes < bytes) {
                return false;
            }
            __builtin_memcpy(palette, image + h.image_bytes, bytes);
        } else {
            Bits bits{image + h.image_bytes, h.palette_bytes * 8, 0, false};
            if (!read_runs(bits, 8, bytes, palette)) {
                return false;
            }
        }
        colours = h.colours;
    } else if (reused_palette != nullptr) {
        __builtin_memcpy(palette, reused_palette, reused_colours * kPaletteBytesPerColour);
        colours = reused_colours;
    } else {
        return false;
    }
    transparent = (h.flags & 1) != 0 ? h.transparent : kNoTransparentColour;
    return true;
}

bool indices_to_argb(const u8* indices, u32 pixels, u32 colours, const u8* palette,
                     u32 transparent, u8* argb) {
    for (u32 i = 0; i < pixels; ++i) {
        const u32 index = indices[i];
        if (index >= colours) {
            return false;
        }
        u8* pixel = argb + static_cast<usize>(i) * 4;
        pixel[0] = index == transparent ? 0 : 255;
        pixel[1] = palette[index * kPaletteBytesPerColour];
        pixel[2] = palette[index * kPaletteBytesPerColour + 1];
        pixel[3] = palette[index * kPaletteBytesPerColour + 2];
    }
    return true;
}

void make_mask(const u8* argb, u32 width, u32 height, u8* mask) {
    const u32 row = icon_png::row_bytes(width);
    __builtin_memset(mask, 0, static_cast<usize>(row) * height);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const u8 alpha = argb[(static_cast<usize>(y) * width + x) * 4];
            if (alpha >= 128) {
                mask[y * row + (x >> 3)] |= static_cast<u8>(0x80u >> (x & 7));
            }
        }
    }
}

// An ARGB chunk: a ten-byte header and the zlib stream of A,R,G,B bytes.
bool read_argb(const Chunk& chunk, u32 image_bytes, u8* argb) {
    if (chunk.bytes < kArgbBytes || read_be32(chunk.data) != 1) {
        return false;
    }
    // The stream runs to the chunk's end, whatever length the header gives.
    const u32 compressed = chunk.bytes - kArgbBytes;
    const hombre::image::Allocator host{nullptr, decode_alloc, decode_release};
    const hombre::image::Allocator work{nullptr, decode_alloc, decode_release};
    return hombre::image::inflate_zlib(chunk.data + kArgbBytes, compressed, host, work, argb,
                                       image_bytes) == hombre::image::Status::Ok;
}

}  // namespace

icon_detail::TailStatus icon_detail::ColourTail::read(const u8* tail, u32 bytes,
                                                      ColourImages& images) {
    ::operator delete(data_);
    data_ = nullptr;
    u32 start = 0;
    u32 end = 0;
    const TailStatus form = find_icon_form(tail, bytes, start, end);
    if (form != TailStatus::Ok) {
        return form;
    }
    Chunk face;
    bool has_face = false;
    Chunk imag[2];
    u32 imag_count = 0;
    Chunk argb[2];
    u32 argb_count = 0;
    u32 pos = start + 12;
    for (;;) {
        Chunk chunk;
        const i32 more = next_chunk(tail, pos, end, chunk);
        if (more < 0) {
            return TailStatus::Bad;
        }
        if (more == 0) {
            break;
        }
        if (same_id(chunk.id, "FACE") && !has_face) {
            face = chunk;
            has_face = true;
        } else if (same_id(chunk.id, "IMAG")) {
            if (imag_count < 2) {
                imag[imag_count++] = chunk;
            }
        } else if (same_id(chunk.id, "ARGB")) {
            if (argb_count < 2) {
                argb[argb_count++] = chunk;
            }
        }
    }
    // ARGB images win when a file holds both kinds.
    bool argb_mode = argb_count != 0;
    if (!argb_mode && imag_count == 0) {
        return TailStatus::None;
    }
    if (!has_face || face.bytes < kFaceBytes) {
        return TailStatus::Bad;
    }
    const u32 width = u32{face.data[0]} + 1;
    const u32 height = u32{face.data[1]} + 1;
    const u32 pixels = width * height;
    const u32 mask_bytes = icon_png::row_bytes(width) * height;
    const u32 argb_bytes = pixels * 4;
    // Room for either kind, as a damaged ARGB image falls back to IMAG.
    const u64 need = 2ull * argb_bytes + 2ull * pixels + 2ull * kMaxPaletteBytes +
                     2ull * mask_bytes;
    u8* storage = static_cast<u8*>(::operator new(static_cast<usize>(need), std::nothrow_t{}));
    if (storage == nullptr) {
        return TailStatus::Bad;
    }
    u8* argb0 = storage;
    u8* argb1 = argb0 + argb_bytes;
    u8* chunky[2] = {nullptr, nullptr};
    u8* palette[2] = {nullptr, nullptr};
    u8* mask0 = nullptr;
    u8* mask1 = nullptr;
    chunky[0] = argb1 + argb_bytes;
    chunky[1] = chunky[0] + pixels;
    palette[0] = chunky[1] + pixels;
    palette[1] = palette[0] + kMaxPaletteBytes;
    mask0 = palette[1] + kMaxPaletteBytes;
    mask1 = mask0 + mask_bytes;
    ColourImages result;
    result.width = width;
    result.height = height;
    result.frameless = (face.data[2] & 1) != 0;
    result.argb[0] = argb0;
    result.argb[1] = argb1;
    result.mask[0] = mask0;
    for (u32 i = 0; i < 2; ++i) {
        result.transparent[i] = kNoTransparentColour;
    }
    u32 real = 0;
    if (argb_mode) {
        for (u32 i = 0; i < argb_count; ++i) {
            u8* image = i == 0 ? argb0 : argb1;
            if (!read_argb(argb[i], argb_bytes, image)) {
                if (imag_count == 0) {
                    ::operator delete(storage);
                    return TailStatus::Bad;
                }
                argb_mode = false;
                real = 0;
                break;
            }
            make_mask(image, width, height, i == 0 ? mask0 : mask1);
            ++real;
        }
    }
    result.palette_mapped = !argb_mode;
    if (!argb_mode) {
        for (u32 i = 0; i < imag_count; ++i) {
            u32 colours = 0;
            u32 transparent = kNoTransparentColour;
            const u8* reused = i != 0 ? palette[0] : nullptr;
            const u32 reused_colours = i != 0 ? result.palette_colours[0] : 0;
            if (!read_imag(imag[i], pixels, chunky[i], colours, transparent, palette[i],
                           reused, reused_colours)) {
                ::operator delete(storage);
                return TailStatus::Bad;
            }
            u8* image = i == 0 ? argb0 : argb1;
            if (!indices_to_argb(chunky[i], pixels, colours, palette[i], transparent, image)) {
                ::operator delete(storage);
                return TailStatus::Bad;
            }
            make_mask(image, width, height, i == 0 ? mask0 : mask1);
            result.palette_colours[i] = colours;
            result.transparent[i] = transparent;
            ++real;
        }
    }
    if (real == 1) {
        icon_png::make_selected(argb0, argb1, pixels);
    }
    result.real = real;
    result.mask[1] = real == 2 ? mask1 : nullptr;
    if (!argb_mode) {
        for (u32 i = 0; i < real; ++i) {
            result.chunky[i] = chunky[i];
            result.palette[i] = palette[i];
        }
    }
    data_ = storage;
    images = result;
    return TailStatus::Ok;
}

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
