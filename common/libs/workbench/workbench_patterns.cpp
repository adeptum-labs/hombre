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

#include "workbench_internal.hpp"

#include "../../image/decode.hpp"
#include "../../image/ilbm.hpp"
#include "../../image/remap.hpp"
#include "../../pixel_format.hpp"

#include <new>

namespace hombre {

using namespace workbench_detail;

// --- backdrop patterns and pictures ---------------------------------------

namespace {

constexpr char kPatternPrefs[] = "ENV:Sys/WBPattern.prefs";
constexpr u32 kMaxPatternPrefs = 2048;
constexpr i32 kPatternSize = 16;
constexpr u32 kPatternPlaneBytes = 32;
constexpr u32 kPatternBlockBytes = ndk::BitMap_SIZEOF + 8 * kPatternPlaneBytes;
// struct WBPatternPrefs, after its four reserved longs.
constexpr u32 wbp_Which = 16;
constexpr u32 wbp_Flags = 18;
constexpr u32 wbp_Depth = 21;
constexpr u32 wbp_DataLength = 22;
constexpr u32 WBPatternPrefs_SIZEOF = 24;
constexpr u32 WBPF_PATTERN = 1;

u32 be32(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8) | p[3];
}

u32 be16(const u8* p) { return (static_cast<u32>(p[0]) << 8) | p[1]; }

bool is_id(const u8* p, const char* id) {
    return p[0] == id[0] && p[1] == id[1] && p[2] == id[2] && p[3] == id[3];
}

// A sum of the colours of the first pens of the ColorMap, which the pens
// and colours of a picture are worked out from.
u32 palette_sum(Graphics& graphics, u32 colormap, u32 pens) {
    u32 sum = pens;
    for (u32 pen = 0; pen < pens; ++pen) {
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        if (!graphics.color_of(colormap, pen, red, green, blue)) {
            break;
        }
        sum = sum * 31 + ((u32{red} << 16) | (u32{green} << 8) | blue);
    }
    return sum;
}

}

// Reads the backdrop patterns from WBPattern's prefs: a PTRN chunk for the
// root window (WBP_ROOT) and one for drawers (WBP_DRAWER), each a pattern
// of depth planes of 16 words. A picture, or a pattern of only pen 0,
// leaves the plain backdrop. True when the file is not what it was, or the
// screen is another one, changed its format or, with a picture shown, its
// colours.
bool Workbench::load_patterns() {
    static u8 file[kMaxPatternPrefs];
    u32 got = 0;
    u32 error = 0;
    if (!dos_->read_file(kPatternPrefs, file, sizeof file, got, error)) {
        got = 0;
    }
    u32 sum = got;
    for (u32 i = 0; i < got; ++i) {
        sum = sum * 31 + file[i];
    }
    Bus b(*machine_);
    // A picture is made for the screen's bitmap format and palette: a
    // screen that changed mode needs the pictures made again, and so does
    // one whose colours SetRGB4, LoadRGB4 or Palette's prefs changed, since
    // the pens a picture took may show other colours now.
    const u32 screen_bitmap = screen_ + ndk::sc_BitMap;
    const DeepBitmap* deep = graphics_->deep(screen_bitmap);
    const u32 depth = b.r8(screen_bitmap + ndk::bm_Depth);
    const u32 format = deep != nullptr ? 0x100u | static_cast<u32>(deep->fmt) : depth;
    const u32 colormap = b.r32(screen_ + ndk::sc_ViewPort + ndk::vp_ColorMap);
    if (!b.ok()) {
        return false;
    }
    const u32 palette =
        palette_sum(*graphics_, colormap, deep != nullptr ? 256 : 1u << std::min(depth, 8u));
    const bool pictures = patterns_[0].picture != 0 || patterns_[1].picture != 0;
    const bool other_screen = screen_ != pattern_screen_ || colormap != pattern_colormap_ ||
                              format != pattern_format_ ||
                              (pictures && palette != pattern_palette_);
    pattern_screen_ = screen_;
    pattern_colormap_ = colormap;
    pattern_format_ = format;
    pattern_palette_ = palette;
    if (sum == pattern_sum_ && !other_screen) {
        return false;
    }
    pattern_sum_ = sum;
    for (u32 which = 0; which < 2; ++which) {
        drop_picture(which);
        Pattern& pattern = patterns_[which];
        if (pattern.bitmap == 0) {
            pattern.bitmap = exec_->alloc_mem(kPatternBlockBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
            if (pattern.bitmap == 0) {
                continue;
            }
            b.w16(pattern.bitmap + ndk::bm_BytesPerRow, 2);
            b.w16(pattern.bitmap + ndk::bm_Rows, kPatternSize);
            for (u32 plane = 0; plane < 8; ++plane) {
                b.w32(pattern.bitmap + ndk::bm_Planes + plane * 4,
                      pattern.bitmap + ndk::BitMap_SIZEOF + plane * kPatternPlaneBytes);
            }
        }
    }
    if (got < 12 || !is_id(file, "FORM") || !is_id(file + 8, "PREF")) {
        return true;
    }
    for (u32 at = 12; at + 8 <= got;) {
        const u32 length = be32(file + at + 4);
        const u8* data = file + at + 8;
        if (length > got - at - 8) {
            break;
        }
        if (is_id(file + at, "PTRN") && length >= WBPatternPrefs_SIZEOF) {
            const u32 which = be16(data + wbp_Which);
            const u32 flags = be16(data + wbp_Flags);
            const u32 depth = data[wbp_Depth];
            const u32 bytes = be16(data + wbp_DataLength);
            bool any = false;
            if (which < 2 && (flags & WBPF_PATTERN) != 0 && depth >= 1 && depth <= 8 &&
                bytes >= depth * kPatternPlaneBytes &&
                WBPatternPrefs_SIZEOF + depth * kPatternPlaneBytes <= length &&
                patterns_[which].bitmap != 0) {
                const u32 planes = patterns_[which].bitmap + ndk::BitMap_SIZEOF;
                for (u32 i = 0; i < depth * kPatternPlaneBytes; ++i) {
                    const u8 v = data[WBPatternPrefs_SIZEOF + i];
                    b.w8(planes + i, v);
                    any = any || v != 0;
                }
                b.w8(patterns_[which].bitmap + ndk::bm_Depth, depth);
                patterns_[which].depth = any ? depth : 0;
            } else if (which < 2 && (flags & WBPF_PATTERN) == 0 && bytes != 0 &&
                       WBPatternPrefs_SIZEOF + bytes <= length) {
                // A picture: its file name follows.
                char name[Dos::kMaxPath];
                u32 n = 0;
                for (; n < bytes && n + 1 < sizeof name; ++n) {
                    const u8 c = data[WBPatternPrefs_SIZEOF + n];
                    if (c == 0) {
                        break;
                    }
                    name[n] = static_cast<char>(c);
                }
                name[n] = '\0';
                load_picture(which, name);
            }
        }
        at += 8 + length + (length & 1);
    }
    LogLine().text("workbench: backdrop patterns read").send();
    return true;
}

// The window's pattern over its inner area, in tiles from its top-left
// corner; the window's clip keeps them inside.
// The tiles lie from the inner area's corner, whichever part is painted:
// of each tile only the part inside area is blitted, from its offset in
// the tile.
void Workbench::fill_pattern(const DrawerWindow& drawer, u32 which, const Rect& area) {
    const Pattern& pattern = patterns_[which];
    const u32 bitmap = pattern.picture != 0 ? pattern.picture : pattern.bitmap;
    if (pattern.depth == 0 || bitmap == 0 || pattern.width <= 0 || pattern.height <= 0) {
        return;
    }
    const u32 window_id = drawer.id;
    const i32 first_x =
        drawer.inner_left + (area.x0 - drawer.inner_left) / pattern.width * pattern.width;
    const i32 first_y =
        drawer.inner_top + (area.y0 - drawer.inner_top) / pattern.height * pattern.height;
    for (i32 y = first_y; y <= area.y1; y += pattern.height) {
        const i32 top = std::max(y, area.y0);
        const i32 bottom = std::min(y + pattern.height - 1, area.y1);
        if (top > bottom) {
            continue;
        }
        for (i32 x = first_x; x <= area.x1; x += pattern.width) {
            const i32 left = std::max(x, area.x0);
            const i32 right = std::min(x + pattern.width - 1, area.x1);
            if (left > right) {
                continue;
            }
            graphics_->blt_bitmap_rastport(bitmap, left - x, top - y, drawer.rp, left, top,
                                           right - left + 1, bottom - top + 1, 0xC0);
            // A patch on the blit may close the window.
            if (find_window(window_id) != &drawer) {
                return;
            }
        }
    }
}

void Workbench::drop_picture(u32 which) {
    Pattern& pattern = patterns_[which];
    if (pattern.picture != 0) {
        if (pattern.picture_deep) {
            graphics_->free_deep_bitmap(pattern.picture);
        } else {
            exec_->free_mem(pattern.picture, pattern.picture_bytes);
        }
    }
    pattern.picture = 0;
    pattern.picture_bytes = 0;
    pattern.picture_deep = false;
    pattern.depth = 0;
    pattern.width = kPatternSize;
    pattern.height = kPatternSize;
}

namespace {

constexpr u32 kMaxPictureBytes = 64u * 1024u * 1024u;
constexpr u32 kMaxPictureSide = 4096;

// A block of guest memory that goes back when the block leaves the scope.
class GuestBlock {
public:
    GuestBlock(Exec& exec, u32 bytes, u32 flags = ndk::MEMF_PUBLIC)
        : exec_(exec), bytes_(bytes) {
        if (bytes_ != 0) {
            address_ = exec_.alloc_mem(bytes_, flags);
        }
    }
    ~GuestBlock() {
        if (address_ != 0) {
            exec_.free_mem(address_, bytes_);
        }
    }
    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    u8* at(Bus& b) { return address_ != 0 ? b.bytes_at(address_, bytes_) : nullptr; }

    // Gives the block back before the scope ends.
    void release() {
        if (address_ != 0) {
            exec_.free_mem(address_, bytes_);
            address_ = 0;
        }
    }

private:
    Exec& exec_;
    u32 address_ = 0;
    u32 bytes_;
};

// The guest memory the work buffer and the pixels of a decode come from.
struct DecodeMemory {
    Exec* exec;
    u8* base;
};

void* decode_alloc(void* ctx, usize bytes) {
    DecodeMemory& memory = *static_cast<DecodeMemory*>(ctx);
    if (bytes == 0 || bytes > 0xFFFFFFFFu) {
        return nullptr;
    }
    const u32 block = memory.exec->alloc_mem(static_cast<u32>(bytes), ndk::MEMF_PUBLIC);
    return block != 0 ? memory.base + block : nullptr;
}

void decode_release(void* ctx, void* block, usize bytes) {
    DecodeMemory& memory = *static_cast<DecodeMemory*>(ctx);
    const u32 address = static_cast<u32>(static_cast<const u8*>(block) - memory.base);
    if (bytes <= 0xFFFFFFFFu) {
        memory.exec->free_mem(address, static_cast<u32>(bytes));
    }
}

// The decoder's own objects come from the kernel heap. A heap that has no
// room gives null, which the decoder takes as NoMemory.
void* kernel_alloc(void*, usize bytes) { return ::operator new(bytes, std::nothrow_t{}); }
void kernel_release(void*, void* block, usize) { ::operator delete(block); }

// The load does not yield, so no decode step stops early.
bool continue_decoding(void*) { return true; }

bool is_png(const u8* file, u32 bytes) {
    constexpr u8 kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes < sizeof kSignature) {
        return false;
    }
    for (u32 i = 0; i < sizeof kSignature; ++i) {
        if (file[i] != kSignature[i]) {
            return false;
        }
    }
    return true;
}

bool is_jpeg(const u8* file, u32 bytes) {
    return bytes >= 3 && file[0] == 0xFF && file[1] == 0xD8 && file[2] == 0xFF;
}

u8 nearest_pen(Graphics& graphics, u32 colormap, u32 pens, u8 red, u8 green, u8 blue) {
    u32 best = 0;
    i32 best_distance = -1;
    for (u32 pen = 0; pen < pens; ++pen) {
        u8 r = 0;
        u8 g = 0;
        u8 b = 0;
        if (!graphics.color_of(colormap, pen, r, g, b)) {
            break;
        }
        const i32 dr = static_cast<i32>(red) - r;
        const i32 dg = static_cast<i32>(green) - g;
        const i32 db = static_cast<i32>(blue) - b;
        const i32 distance = dr * dr + dg * dg + db * db;
        if (best_distance < 0 || distance < best_distance) {
            best_distance = distance;
            best = pen;
        }
    }
    return static_cast<u8>(best);
}

void set_planar_pixel(u8* const* planes, u32 row_bytes, u32 x, u32 y, u32 pen, u32 depth) {
    const u8 bit = static_cast<u8>(0x80u >> (x & 7));
    for (u32 plane = 0; plane < depth; ++plane) {
        if (((pen >> plane) & 1u) != 0) {
            planes[plane][y * row_bytes + x / 8] |= bit;
        }
    }
}

// The value of the plane rows of one picture row at x.
u32 plane_index(const u8* rows, u32 row_bytes, u32 x, u32 planes) {
    const u32 shift = 7 - (x & 7);
    u32 value = 0;
    for (u32 plane = 0; plane < planes; ++plane) {
        value |= ((rows[plane * row_bytes + x / 8] >> shift) & 1u) << plane;
    }
    return value;
}

}

// A deep bitmap of the screen's format and colours, as a friend of the
// screen's bitmap is. Made directly, since the desktop opens outside any
// 68000 call.
u32 Workbench::make_picture_bitmap(u32 width, u32 height) {
    if (graphics_ == nullptr) {
        return 0;
    }
    const DeepBitmap* screen = graphics_->deep(screen_ + ndk::sc_BitMap);
    if (screen == nullptr) {
        return 0;
    }
    const u32 bitmap = graphics_->alloc_deep_bitmap(width, height, screen->fmt);
    if (bitmap == 0) {
        return 0;
    }
    // The table of deep bitmaps may have moved: both are looked up again.
    DeepBitmap* made = graphics_->deep(bitmap);
    screen = graphics_->deep(screen_ + ndk::sc_BitMap);
    if (made == nullptr || screen == nullptr) {
        graphics_->free_deep_bitmap(bitmap);
        return 0;
    }
    made->palette = screen->palette;
    made->colormap = screen->colormap;
    return bitmap;
}

// A backdrop picture: an ILBM of one to eight planes or twenty-four, with
// or without a mask plane, or a PNG or JPEG. It tiles the window at its own
// size. A deep screen takes a deep bitmap of its own format, holding the
// picture's colours; a planar one the nearest pens, true colour pictures
// through a dither into the colour cube, on RGB16 through the same dither
// into its colours. A clear pixel, a clear mask bit of a true colour ILBM
// among them, shows pen 0, as the plain backdrop does; an indexed ILBM's
// mask plane is not used. The file's first bytes tell its kind before
// the whole of it is read. A file that cannot be read or decoded, or has no
// room, leaves the plain backdrop.
void Workbench::load_picture(u32 which, const char* name) {
    Bus b(*machine_);
    drop_picture(which);
    auto no_picture = [&] { LogLine().text("workbench: no picture in ").text(name).send(); };
    auto cannot_show = [&] {
        drop_picture(which);
        LogLine().text("workbench: cannot show the picture ").text(name).send();
    };
    const Dos::Target target = dos_->examine(name);
    if (target.kind != Dos::TargetKind::File || target.size == 0 ||
        target.size > kMaxPictureBytes) {
        no_picture();
        return;
    }
    constexpr u32 kHeadBytes = 12;
    u8 head[kHeadBytes]{};
    if (!dos_->read_head(name, head, kHeadBytes)) {
        no_picture();
        return;
    }
    const bool ilbm = is_id(head, "FORM") && is_id(head + 8, "ILBM");
    if (!ilbm && !is_png(head, kHeadBytes) && !is_jpeg(head, kHeadBytes)) {
        no_picture();
        return;
    }
    GuestBlock stored(*exec_, target.size);
    u8* file = stored.at(b);
    u32 got = 0;
    u32 error = 0;
    if (file == nullptr || !dos_->read_file(name, file, target.size, got, error) || got == 0) {
        no_picture();
        return;
    }

    image::ilbm::Reader reader;
    image::Info info;
    u32 width = 0;
    u32 height = 0;
    bool indexed = false;
    bool true_colour = false;
    if (ilbm) {
        if (!image::ilbm::open(file, got, reader)) {
            cannot_show();
            return;
        }
        width = reader.header.width;
        height = reader.header.height;
        indexed = reader.indexed();
        true_colour = reader.true_colour();
        if ((!indexed && !true_colour) || width > kMaxPictureSide ||
            height > kMaxPictureSide) {
            cannot_show();
            return;
        }
    } else {
        const image::Allocator host{nullptr, kernel_alloc, kernel_release};
        const image::Status status = image::probe(file, got, host, info);
        if (status != image::Status::Ok ||
            (info.format != image::Format::Png && info.format != image::Format::Jpeg) ||
            info.width == 0 || info.height == 0 || info.width > kMaxPictureSide ||
            info.height > kMaxPictureSide) {
            cannot_show();
            return;
        }
        width = info.width;
        height = info.height;
    }

    const u32 pixel_bytes = ilbm ? 0 : static_cast<u32>(u64{width} * height * 4);
    GuestBlock picture(*exec_, pixel_bytes);
    u8* rgba = nullptr;
    if (pixel_bytes != 0) {
        rgba = picture.at(b);
        if (rgba == nullptr) {
            cannot_show();
            return;
        }
        DecodeMemory memory{exec_, machine_->mem.base};
        const image::Allocator host{nullptr, kernel_alloc, kernel_release};
        const image::Allocator work{&memory, decode_alloc, decode_release};
        const image::Progress progress{nullptr, continue_decoding};
        const image::Status status =
            image::decode(file, got, host, work, rgba, pixel_bytes, progress);
        if (status != image::Status::Ok && status != image::Status::Partial) {
            cannot_show();
            return;
        }
        // Only the pixels are needed from here on: the file goes back.
        stored.release();
    }

    const u32 screen_bitmap = screen_ + ndk::sc_BitMap;
    const DeepBitmap* screen_deep = graphics_->deep(screen_bitmap);
    const bool deep = screen_deep != nullptr;
    const PixFmt format = deep ? screen_deep->fmt : PixFmt::Lut8;
    const u32 screen_depth = b.r8(screen_bitmap + ndk::bm_Depth);
    const u32 colormap = b.r32(screen_ + ndk::sc_ViewPort + ndk::vp_ColorMap);
    if (!b.ok() || screen_depth == 0 || (!deep && screen_depth > 8)) {
        cannot_show();
        return;
    }
    const bool screen_pens = !deep || format == PixFmt::Lut8;
    const u32 levels = image::remap::levels(screen_depth);
    const u32 pen_count = 1u << (deep ? 8 : screen_depth);
    u8 background[3]{};
    graphics_->color_of(colormap, 0, background[0], background[1], background[2]);

    const u32 row_bytes = image::ilbm::row_bytes(width);
    u32 bitmap = 0;
    u32 planar_bytes = 0;
    if (deep) {
        bitmap = make_picture_bitmap(width, height);
    } else {
        planar_bytes = ndk::BitMap_SIZEOF + screen_depth * row_bytes * height;
        bitmap = exec_->alloc_mem(planar_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (bitmap == 0) {
        LogLine().text("workbench: no memory for the picture ").text(name).send();
        return;
    }
    Pattern& pattern = patterns_[which];
    pattern.picture = bitmap;
    pattern.picture_deep = deep;
    pattern.picture_bytes = deep ? 0 : planar_bytes;
    pattern.width = static_cast<i32>(width);
    pattern.height = static_cast<i32>(height);
    pattern.depth = screen_depth;

    u8* pixels = nullptr;
    u32 pixel_row = 0;
    u8* planes[8]{};
    if (deep) {
        const DeepBitmap* made = graphics_->deep(bitmap);
        if (made == nullptr) {
            cannot_show();
            return;
        }
        pixel_row = made->bytes_per_row;
        pixels = b.bytes_at(made->pixels, made->pixel_bytes);
        if (pixels == nullptr) {
            cannot_show();
            return;
        }
    } else {
        const u32 plane_bytes = row_bytes * height;
        b.w16(bitmap + ndk::bm_BytesPerRow, row_bytes);
        b.w16(bitmap + ndk::bm_Rows, height);
        b.w8(bitmap + ndk::bm_Depth, screen_depth);
        for (u32 plane = 0; plane < screen_depth; ++plane) {
            const u32 plane_at = bitmap + ndk::BitMap_SIZEOF + plane * plane_bytes;
            b.w32(bitmap + ndk::bm_Planes + plane * 4, plane_at);
            planes[plane] = b.bytes_at(plane_at, plane_bytes);
        }
        if (!b.ok()) {
            cannot_show();
            return;
        }
    }

    u8 indexed_pens[256]{};
    if (indexed && screen_pens) {
        for (u32 colour = 0; colour < (1u << reader.header.depth); ++colour) {
            const bool known = colour < reader.colour_count;
            indexed_pens[colour] = nearest_pen(
                *graphics_, colormap, pen_count, known ? reader.colours[colour * 3] : 0,
                known ? reader.colours[colour * 3 + 1] : 0,
                known ? reader.colours[colour * 3 + 2] : 0);
        }
    }
    u8 cube_pens[125]{};
    if (screen_pens && (!ilbm || true_colour)) {
        for (u32 index = 0; index < levels * levels * levels; ++index) {
            u8 red = 0;
            u8 green = 0;
            u8 blue = 0;
            image::remap::cube_colour(index, levels, red, green, blue);
            cube_pens[index] = nearest_pen(*graphics_, colormap, pen_count, red, green, blue);
        }
    }

    auto pen_pixel = [&](u8 pen, u32 x, u32 y) {
        if (deep) {
            store_pixel(PixFmt::Lut8, pixels + y * pixel_row + x, pen);
        } else {
            set_planar_pixel(planes, row_bytes, x, y, pen, screen_depth);
        }
    };
    auto exact_pixel = [&](u8 red, u8 green, u8 blue, u32 x, u32 y) {
        store_pixel(format, pixels + y * pixel_row + x * bytes_per_pixel(format),
                    encode_rgb(format, red, green, blue));
    };
    // A pixel of true colour: dithered into the colour cube's pens, or
    // into RGB16's colours as picture.datatype does, or exact.
    auto true_pixel = [&](u8 red, u8 green, u8 blue, u32 x, u32 y) {
        if (screen_pens) {
            pen_pixel(cube_pens[image::remap::cube_index(red, green, blue, x, y, levels)], x,
                      y);
        } else if (format == PixFmt::Rgb16) {
            store_pixel(format, pixels + y * pixel_row + x * bytes_per_pixel(format),
                        image::remap::rgb16(red, green, blue, x, y));
        } else {
            exact_pixel(red, green, blue, x, y);
        }
    };
    // A clear pixel: pen 0, or its colour, as the plain backdrop.
    auto clear_pixel = [&](u32 x, u32 y) {
        if (screen_pens) {
            pen_pixel(0, x, y);
        } else {
            exact_pixel(background[0], background[1], background[2], x, y);
        }
    };
    auto cut_short = [&] {
        drop_picture(which);
        LogLine().text("workbench: the picture ").text(name).text(" is cut short").send();
    };

    if (indexed) {
        // An indexed picture's mask plane is read past: its pens are shown
        // as the colour map says, as the disk's ilbm.datatype shows them.
        const u32 plane_count = reader.header.depth;
        const u32 picture_row = reader.row_bytes();
        GuestBlock row_block(*exec_, plane_count * picture_row);
        u8* rows = row_block.at(b);
        if (rows == nullptr) {
            cannot_show();
            return;
        }
        for (u32 y = 0; y < height; ++y) {
            for (u32 plane = 0; plane < plane_count; ++plane) {
                if (!reader.read_row(rows + plane * picture_row)) {
                    cut_short();
                    return;
                }
            }
            for (u32 x = 0; x < width; ++x) {
                const u32 index = plane_index(rows, picture_row, x, plane_count);
                if (screen_pens) {
                    pen_pixel(indexed_pens[index], x, y);
                } else {
                    const bool known = index < reader.colour_count;
                    exact_pixel(known ? reader.colours[index * 3] : 0,
                                known ? reader.colours[index * 3 + 1] : 0,
                                known ? reader.colours[index * 3 + 2] : 0, x, y);
                }
            }
        }
    } else if (true_colour) {
        const bool masked = reader.header.masking == image::ilbm::kMaskHasMask;
        const u32 plane_count = reader.header.depth;
        const u32 picture_row = reader.row_bytes();
        GuestBlock row_block(*exec_, (plane_count + (masked ? 1u : 0u)) * picture_row);
        u8* rows = row_block.at(b);
        if (rows == nullptr) {
            cannot_show();
            return;
        }
        u8* mask_row = masked ? rows + plane_count * picture_row : nullptr;
        for (u32 y = 0; y < height; ++y) {
            for (u32 plane = 0; plane < plane_count; ++plane) {
                u8* mask = plane + 1 == plane_count ? mask_row : nullptr;
                if (!reader.read_row(rows + plane * picture_row, mask)) {
                    cut_short();
                    return;
                }
            }
            for (u32 x = 0; x < width; ++x) {
                if (mask_row != nullptr &&
                    ((mask_row[x / 8] >> (7 - (x & 7))) & 1u) == 0) {
                    clear_pixel(x, y);
                    continue;
                }
                u32 red = 0;
                u32 green = 0;
                u32 blue = 0;
                const u32 shift = 7 - (x & 7);
                for (u32 plane = 0; plane < 8; ++plane) {
                    const u32 byte = plane * picture_row + x / 8;
                    red |= ((rows[byte] >> shift) & 1u) << plane;
                    green |= ((rows[byte + 8 * picture_row] >> shift) & 1u) << plane;
                    blue |= ((rows[byte + 16 * picture_row] >> shift) & 1u) << plane;
                }
                true_pixel(static_cast<u8>(red), static_cast<u8>(green), static_cast<u8>(blue),
                           x, y);
            }
        }
    } else {
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                const u8* pixel = rgba + (static_cast<usize>(y) * width + x) * 4;
                const u32 alpha = pixel[3];
                if (alpha == 0) {
                    clear_pixel(x, y);
                    continue;
                }
                true_pixel(image::remap::blend(pixel[0], background[0], alpha),
                           image::remap::blend(pixel[1], background[1], alpha),
                           image::remap::blend(pixel[2], background[2], alpha), x, y);
            }
        }
    }
    LogLine().text("workbench: backdrop picture ").text(name).send();
}

}
