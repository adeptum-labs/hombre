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

#include "cybergraphics.hpp"

#include "../display_modes.hpp"
#include "../graphics/graphics.hpp"
#include "../rtg/bitmaps.hpp"
#include "../rtg/modes.hpp"
#include "../rtg/pixel_ops.hpp"
#include "../tags.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;

namespace {

// The low word of a register: CyberGraphX takes coordinates, sizes, row
// bytes and formats as UWORDs, and a caller may leave the upper word set.
u32 word(u32 value) { return value & 0xFFFF; }
i32 place(u32 value) { return static_cast<i32>(word(value)); }

using namespace cyber;

constexpr u32 kAllOnes = 0xFFFFFFFF;

// Pixels have no alpha but in RECTFMT_RAW, and a single one is always read as
// a colour.
constexpr rtg::Rules kRules{.large_bitmaps = true, .writes_planar_pixel = true};

static_assert(rtg::from_rectfmt(RECTFMT_RGB) == rtg::ArrayFormat::R8G8B8);
static_assert(rtg::from_rectfmt(RECTFMT_RGBA) == rtg::ArrayFormat::R8G8B8A8);
static_assert(rtg::from_rectfmt(RECTFMT_ARGB) == rtg::ArrayFormat::A8R8G8B8);
static_assert(rtg::from_rectfmt(RECTFMT_LUT8) == rtg::ArrayFormat::Clut);
static_assert(rtg::from_rectfmt(RECTFMT_GREY8) == rtg::ArrayFormat::Grey8);
static_assert(rtg::from_rectfmt(RECTFMT_RAW) == rtg::ArrayFormat::OfBitmap);
static_assert(rtg::pixfmt_number(PixFmt::Lut8) == PIXFMT_LUT8);
static_assert(rtg::pixfmt_number(PixFmt::Rgb16) == PIXFMT_RGB16);
static_assert(rtg::pixfmt_number(PixFmt::Argb32) == PIXFMT_ARGB32);

// CyberGraphX asks for 8, 15 or 16 and 24 or 32 bits; Hombre's deep modes
// have 8, 16 and 24.
PixFmt wanted_format(u32 depth) {
    return depth >= 24 ? PixFmt::Argb32 : depth >= 15 ? PixFmt::Rgb16 : PixFmt::Lut8;
}

const display_modes::Mode* cyber_mode(u32 id) {
    return display_modes::is_hombre(id) ? display_modes::find(id) : nullptr;
}

// The registers of the functions between an array and a RastPort: the array A0
// with its place D0 and D1 and row bytes D2, the RastPort A1, the place there
// D3 and D4, the size D5 and D6, and the format D7.
rtg::PixelArray array_of(const Machine& m) {
    return {m.cpu.a[0], word(m.cpu.d[2]), word(m.cpu.d[0]), word(m.cpu.d[1]),
            rtg::from_rectfmt(word(m.cpu.d[7]))};
}

rtg::Target target_of(const Machine& m) {
    return {m.cpu.a[1], place(m.cpu.d[3]), place(m.cpu.d[4]), word(m.cpu.d[5]), word(m.cpu.d[6])};
}

// A RastPort A1, a place D0 and D1 in it and a size D2 and D3.
rtg::Target rectangle_of(const Machine& m) {
    return {m.cpu.a[1], place(m.cpu.d[0]), place(m.cpu.d[1]), word(m.cpu.d[2]), word(m.cpu.d[3])};
}

}

struct CyberGraphicsNatives {
    static CyberGraphics& of(void* ctx) { return *static_cast<CyberGraphics*>(ctx); }

    static void is_cyber_mode_id(void*, Machine& m) {
        native::set_result(m, cyber_mode(m.cpu.d[0]) != nullptr ? 1 : 0);
    }

    static void best_c_mode_id_tag_list(void*, Machine& m) {
        Bus b(m);
        const u32 list = m.cpu.a[0];
        rtg::WantedMode wanted;
        wanted.formats = rtg::format_bit(wanted_format(tags::data(b, CYBRBIDTG_Depth, list, 8)));
        wanted.width = tags::data(b, CYBRBIDTG_NominalWidth, list, 640);
        wanted.height = tags::data(b, CYBRBIDTG_NominalHeight, list, 480);
        wanted.fit = rtg::ModeFit::Area;
        const display_modes::Mode* best = rtg::choose_mode(wanted);
        native::set_result(m, best != nullptr ? best->id : INVALID_ID);
    }

    static void c_mode_request_tag_list(void*, Machine& m) { native::set_result(m, 0); }

    static void alloc_c_mode_list_tag_list(void*, Machine& m) { native::set_result(m, 0); }

    static void free_c_mode_list(void*, Machine& m) { native::set_result(m, 0); }

    static void get_cyber_map_attr(void* ctx, Machine& m) {
        Bus b(m);
        const rtg::BitmapInfo info =
            rtg::describe_bitmap(*of(ctx).graphics_, b, m.cpu.a[0]);
        const DeepBitmap* deep = info.deep;
        u32 value = 0;
        switch (m.cpu.d[0]) {
        case CYBRMATTR_WIDTH:
            value = info.width;
            break;
        case CYBRMATTR_HEIGHT:
            value = info.height;
            break;
        case CYBRMATTR_DEPTH:
            value = deep != nullptr ? colour_bits(deep->fmt) : info.planes;
            break;
        case CYBRMATTR_XMOD:
            value = deep != nullptr ? info.bytes_per_row : 0;
            break;
        case CYBRMATTR_BPPIX:
            value = deep != nullptr ? bytes_per_pixel(deep->fmt) : 0;
            break;
        case CYBRMATTR_PIXFMT:
            value = deep != nullptr ? rtg::pixfmt_number(deep->fmt) : 0;
            break;
        case CYBRMATTR_ISCYBERGFX:
        case CYBRMATTR_ISLINEARMEM:
            value = deep != nullptr ? kAllOnes : 0;
            break;
        case CYBRMATTR_COLORMAP:
            value = deep != nullptr ? deep->colormap : 0;
            break;
        default:
            break;
        }
        native::set_result(m, value);
    }

    static void get_cyber_id_attr(void*, Machine& m) {
        const u32 attr = m.cpu.d[0];
        const display_modes::Mode* mode = cyber_mode(m.cpu.d[1]);
        u32 value = 0;
        if (mode != nullptr) {
            switch (attr) {
            case CYBRIDATTR_PIXFMT:
                value = rtg::pixfmt_number(mode->pixfmt);
                break;
            case CYBRIDATTR_WIDTH:
                value = mode->width;
                break;
            case CYBRIDATTR_HEIGHT:
                value = mode->height;
                break;
            case CYBRIDATTR_DEPTH:
                value = mode->max_depth;
                break;
            case CYBRIDATTR_BPPIX:
                value = bytes_per_pixel(mode->pixfmt);
                break;
            default:
                break;
            }
        }
        native::set_result(m, value);
    }

    static void read_rgb_pixel(void*, Machine& m) {
        Bus b(m);
        native::set_result(m, rtg::read_pixel(b, kRules, m.cpu.a[1], place(m.cpu.d[0]),
                                              place(m.cpu.d[1])));
    }

    static void write_rgb_pixel(void* ctx, Machine& m) {
        Bus b(m);
        rtg::write_pixel(*of(ctx).graphics_, b, kRules, m.cpu.a[1], place(m.cpu.d[0]),
                         place(m.cpu.d[1]), m.cpu.d[2]);
        native::set_result(m, 0);
    }

    static void write_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, rtg::write_array(*of(ctx).graphics_, b, kRules, array_of(m),
                                              target_of(m)));
    }

    static void read_pixel_array(void*, Machine& m) {
        Bus b(m);
        native::set_result(m, rtg::read_array(b, kRules, array_of(m), target_of(m)));
    }

    // The table is A2, its format D7.
    static void write_lut_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        const bool known = word(m.cpu.d[7]) == CTABFMT_XRGB8;
        native::set_result(m, known ? rtg::write_indexed(*of(ctx).graphics_, b, kRules,
                                                         array_of(m), m.cpu.a[2], target_of(m))
                                    : 0);
    }

    // D0 and D1 are the size of the array, which starts at its first pixel.
    static void scale_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        rtg::PixelArray from = array_of(m);
        from.x = 0;
        from.y = 0;
        native::set_result(m, rtg::scale_array(*of(ctx).graphics_, b, kRules, from,
                                               word(m.cpu.d[0]), word(m.cpu.d[1]), target_of(m)));
    }

    static void move_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        const rtg::Target to{m.cpu.a[1], place(m.cpu.d[2]), place(m.cpu.d[3]),
                             word(m.cpu.d[4]), word(m.cpu.d[5])};
        native::set_result(m, rtg::move(*of(ctx).graphics_, b, kRules, place(m.cpu.d[0]),
                                        place(m.cpu.d[1]), to));
    }

    static void invert_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, rtg::invert(*of(ctx).graphics_, b, kRules, rectangle_of(m)));
    }

    static void fill_pixel_array(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, rtg::fill(*of(ctx).graphics_, b, kRules, rectangle_of(m),
                                        m.cpu.d[4]));
    }

    static void do_c_draw_method_tag_list(void*, Machine& m) { native::set_result(m, 0); }

    static void c_video_ctrl_tag_list(void*, Machine& m) { native::set_result(m, 0); }

    // LockBitMapTagList(bitmap A0, tags A1): the deep bitmap's layout, for
    // the caller to write into until it unlocks the bitmap; 0 for others.
    static void lock_bit_map_tag_list(void* ctx, Machine& m) {
        Bus b(m);
        const u32 bitmap = m.cpu.a[0];
        LockedPixels locked;
        const DeepBitmap* deep = rtg::lock_bitmap(*of(ctx).graphics_, b, bitmap, locked);
        if (deep == nullptr) {
            native::set_result(m, 0);
            return;
        }
        u32 item = m.cpu.a[1];
        u32 budget = tags::kMaxTagItems;
        while (const u32 at = tags::next(b, item, budget)) {
            const u32 tag = b.r32(at);
            u32 value = 0;
            switch (tag) {
            case LBMI_WIDTH:
                value = locked.width;
                break;
            case LBMI_HEIGHT:
                value = locked.height;
                break;
            case LBMI_DEPTH:
                value = colour_bits(deep->fmt);
                break;
            case LBMI_PIXFMT:
                value = rtg::pixfmt_number(deep->fmt);
                break;
            case LBMI_BYTESPERPIX:
                value = bytes_per_pixel(deep->fmt);
                break;
            case LBMI_BYTESPERROW:
                value = deep->bytes_per_row;
                break;
            case LBMI_BASEADDRESS:
                value = locked.base;
                break;
            default:
                continue;
            }
            b.w32(b.r32(at + 4), value);
        }
        native::set_result(m, bitmap);
    }

    // UnLockBitMap(handle A0).
    static void unlock_bit_map(void* ctx, Machine& m) {
        finish_deep_bitmap(*of(ctx).graphics_, m.cpu.a[0], true);
        native::set_result(m, 0);
    }

    // UnLockBitMapTagList(handle A0, tags A1): with UBMI_REALLYUNLOCK false
    // the program only has what it wrote shown and keeps the bitmap.
    static void unlock_bit_map_tag_list(void* ctx, Machine& m) {
        Bus b(m);
        bool unlock = true;
        u32 item = m.cpu.a[1];
        u32 budget = tags::kMaxTagItems;
        while (const u32 at = tags::next(b, item, budget)) {
            if (b.r32(at) == UBMI_REALLYUNLOCK) {
                unlock = b.r32(at + 4) != 0;
            }
        }
        finish_deep_bitmap(*of(ctx).graphics_, m.cpu.a[0], unlock);
        native::set_result(m, 0);
    }

    // ExtractColor(rp A0, mask A1, colour D0, x D1, y D2, width D3, height D4):
    // the places and sizes are longs.
    static void extract_color(void* ctx, Machine& m) {
        Bus b(m);
        const rtg::Target from{m.cpu.a[0], static_cast<i32>(m.cpu.d[1]),
                               static_cast<i32>(m.cpu.d[2]), m.cpu.d[3], m.cpu.d[4]};
        rtg::extract_colour(*of(ctx).graphics_, b, kRules, m.cpu.d[0] & 0xFFFFFF, m.cpu.a[1],
                            from);
        native::set_result(m, 1);
    }
};

namespace {

const NativeVector kCyberVectors[] = {
    {nullptr, "Open"},
    {nullptr, "Close"},
    {nullptr, "Expunge"},
    {nullptr, "Reserved"},
    {nullptr, "Private"},
    {nullptr, "Private"},
    {nullptr, "Private"},
    {nullptr, "Private"},
    {CyberGraphicsNatives::is_cyber_mode_id, "IsCyberModeID"},
    {CyberGraphicsNatives::best_c_mode_id_tag_list, "BestCModeIDTagList"},
    {CyberGraphicsNatives::c_mode_request_tag_list, "CModeRequestTagList"},
    {CyberGraphicsNatives::alloc_c_mode_list_tag_list, "AllocCModeListTagList"},
    {CyberGraphicsNatives::free_c_mode_list, "FreeCModeList"},
    {nullptr, "Private"},
    {CyberGraphicsNatives::scale_pixel_array, "ScalePixelArray"},
    {CyberGraphicsNatives::get_cyber_map_attr, "GetCyberMapAttr"},
    {CyberGraphicsNatives::get_cyber_id_attr, "GetCyberIDAttr"},
    {CyberGraphicsNatives::read_rgb_pixel, "ReadRGBPixel"},
    {CyberGraphicsNatives::write_rgb_pixel, "WriteRGBPixel"},
    {CyberGraphicsNatives::read_pixel_array, "ReadPixelArray"},
    {CyberGraphicsNatives::write_pixel_array, "WritePixelArray"},
    {CyberGraphicsNatives::move_pixel_array, "MovePixelArray"},
    {nullptr, "Private"},
    {CyberGraphicsNatives::invert_pixel_array, "InvertPixelArray"},
    {CyberGraphicsNatives::fill_pixel_array, "FillPixelArray"},
    {CyberGraphicsNatives::do_c_draw_method_tag_list, "DoCDrawMethodTagList"},
    {CyberGraphicsNatives::c_video_ctrl_tag_list, "CVideoCtrlTagList"},
    {CyberGraphicsNatives::lock_bit_map_tag_list, "LockBitMapTagList"},
    {CyberGraphicsNatives::unlock_bit_map, "UnLockBitMap"},
    {CyberGraphicsNatives::unlock_bit_map_tag_list, "UnLockBitMapTagList"},
    {CyberGraphicsNatives::extract_color, "ExtractColor"},
    {nullptr, "Private"},
    {CyberGraphicsNatives::write_lut_pixel_array, "WriteLUTPixelArray"},
};

}

bool CyberGraphics::init(Machine&, Exec& exec, Graphics& graphics) {
    graphics_ = &graphics;
    base_ = exec.make_native_library("cybergraphics.library", kVersion, kCyberVectors,
                                     sizeof kCyberVectors / sizeof kCyberVectors[0], this);
    if (base_ == 0) {
        graphics_ = nullptr;
        return false;
    }
    return true;
}

}
