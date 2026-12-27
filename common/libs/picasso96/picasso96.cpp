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

#include "picasso96_internal.hpp"

#include "../display_modes.hpp"
#include "../graphics/deep_lock.hpp"
#include "../graphics/graphics.hpp"
#include "../intuition/intuition.hpp"
#include "../tags.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;

using namespace ndk;
using namespace p96;

namespace {

constexpr char kName[] = "Picasso96API.library";
constexpr char kIdString[] = "Picasso96API.library 60.0 (Hombre)\r\n";
constexpr char kBoardName[] = "Hombre";

constexpr u32 kAllOnes = 0xFFFFFFFF;

// AllocBitMap's flag for a pixel format, which its top byte names as
// CyberGraphX numbers them.
constexpr u32 kSpecialFormat = 1u << 7;

u32 format_flags(u32 format) {
    const u32 number = format == RGBFB_CLUT ? 0 : format == RGBFB_R5G6B5 ? 5 : 11;
    return kSpecialFormat | number << 24;
}

// The bits a pixel of the format takes in memory, and those of its colour.
u32 pixel_bits(PixFmt fmt) { return bytes_per_pixel(fmt) * 8; }
u32 colour_bits(PixFmt fmt) { return fmt == PixFmt::Argb32 ? 24 : pixel_bits(fmt); }

// A mode as Picasso96 counts them: a size in one format.
bool is_board_mode(const display_modes::Mode& mode) { return mode.deep && !mode.any_depth; }

// The number of boards: the display, when it has modes of its own.
u32 board_count() {
    for (u32 i = 0; i < display_modes::count(); ++i) {
        if (is_board_mode(display_modes::at(i))) {
            return 1;
        }
    }
    return 0;
}

// The bytes of a row of a screen as wide as its mode.
u32 row_bytes(const display_modes::Mode& mode) {
    u32 row = 0;
    u32 bytes = 0;
    return mode.deep && deep_size(mode.width, mode.height, mode.pixfmt, row, bytes) ? row : 0;
}

// What a program asks of a mode.
struct Wanted {
    u32 width = 0;
    u32 height = 0;
    u32 bits = 0;
    u32 allowed = kAllOnes;
    u32 forbidden = 0;
};

bool takes_format(const Wanted& wanted, PixFmt fmt) {
    return ((wanted.allowed & ~wanted.forbidden) >> rgb_format(fmt) & 1) != 0;
}

u32 apart(u32 a, u32 b) { return a > b ? a - b : b - a; }

// Whether mode suits better than best: enough bits first, then a size that
// holds the one asked for, then the nearest size and the nearest depth.
bool suits_better(const Wanted& wanted, const display_modes::Mode& mode,
                  const display_modes::Mode& best) {
    const u32 bits = pixel_bits(mode.pixfmt);
    const u32 best_bits = pixel_bits(best.pixfmt);
    const bool deep = bits >= wanted.bits;
    const bool best_deep = best_bits >= wanted.bits;
    if (deep != best_deep) {
        return deep;
    }
    const auto holds = [&](const display_modes::Mode& m) {
        return m.width >= wanted.width && m.height >= wanted.height;
    };
    if (holds(mode) != holds(best)) {
        return holds(mode);
    }
    const auto distance = [&](const display_modes::Mode& m) {
        return u64{apart(m.width, wanted.width)} + apart(m.height, wanted.height);
    };
    if (distance(mode) != distance(best)) {
        return distance(mode) < distance(best);
    }
    return apart(bits, wanted.bits) < apart(best_bits, wanted.bits);
}

u32 best_mode(const Wanted& wanted) {
    const display_modes::Mode* best = nullptr;
    for (u32 i = 0; i < display_modes::count(); ++i) {
        const display_modes::Mode& mode = display_modes::at(i);
        if (is_board_mode(mode) && takes_format(wanted, mode.pixfmt) &&
            (best == nullptr || suits_better(wanted, mode, *best))) {
            best = &mode;
        }
    }
    return best != nullptr ? best->id : INVALID_ID;
}

bool write_text(Bus& b, u32 address, const char* text) {
    do {
        b.w8(address++, static_cast<u8>(*text));
    } while (*text++ != '\0');
    return b.ok();
}

void free_nodes(Exec& exec, Bus& b, u32 list) {
    ListLoop loop;
    u32 node = b.r32(list + LH_HEAD);
    while (b.ok()) {
        const u32 next = b.r32(node);
        if (!b.ok() || next == 0 || loop.met(node)) {
            break;
        }
        exec.free_mem(node, P96Mode_SIZEOF);
        node = next;
    }
    exec.free_mem(list, LH_SIZE);
}

// A P96Mode at the end of the list; false without memory.
bool add_mode(Exec& exec, Bus& b, u32 list, const display_modes::Mode& mode) {
    const u32 node = exec.alloc_mem(P96Mode_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return false;
    }
    const u32 last = b.r32(list + LH_TAILPRED);
    b.w32(node, list + LH_TAIL);
    b.w32(node + LN_PRED, last);
    b.w32(last, node);
    b.w32(list + LH_TAILPRED, node);
    b.w32(node + LN_NAME, node + p96m_Description);
    for (u32 i = 0; i + 1 < MODENAMELENGTH && mode.name[i] != '\0'; ++i) {
        b.w8(node + p96m_Description + i, static_cast<u8>(mode.name[i]));
    }
    b.w16(node + p96m_Width, mode.width);
    b.w16(node + p96m_Height, mode.height);
    b.w16(node + p96m_Depth, pixel_bits(mode.pixfmt));
    b.w32(node + p96m_DisplayID, mode.id);
    return b.ok();
}

// Writes a tag's answer where its ti_Data points.
void answer(Bus& b, u32 item, u32 value) {
    const u32 at = b.r32(item + 4);
    if (at != 0) {
        b.w32(at, value);
    }
}

// The mode a screen opens in, INVALID_ID when none does as the tags ask.
u32 screen_mode(Bus& b, u32 tags) {
    const u32 format_item = tags::find(b, P96SA_RGBFormat, tags);
    const u32 format = format_item != 0 ? b.r32(format_item + 4) : RGBFB_NONE;
    const u32 depth = tags::data(b, P96SA_Depth, tags, 8);
    const u32 id = tags::data(b, P96SA_DisplayID, tags, INVALID_ID);
    if (id == INVALID_ID) {
        Wanted wanted;
        wanted.width = tags::data(b, P96SA_Width, tags, 640);
        wanted.height = tags::data(b, P96SA_Height, tags, 480);
        wanted.bits = depth;
        if (format_item != 0) {
            wanted.allowed = format < 32 ? 1u << format : 0;
        }
        return best_mode(wanted);
    }
    const display_modes::Mode* mode = display_modes::find(id);
    if (mode == nullptr) {
        return INVALID_ID;
    }
    if (format_item == 0) {
        return display_modes::resolve(id, depth);
    }
    if (!mode->deep) {
        return format == RGBFB_NONE ? id : INVALID_ID;
    }
    // A mode of any depth has one of the same size in the format, if any.
    const u32 bits = format == RGBFB_CLUT ? 8 : format == RGBFB_R5G6B5 ? 16 : 24;
    const display_modes::Mode* own = display_modes::find(display_modes::resolve(id, bits));
    return own != nullptr && rgb_format(own->pixfmt) == format ? own->id : INVALID_ID;
}

// The tag of OpenScreenTagList a P96SA_ tag stands for, 0 for one of
// Picasso96's own.
u32 intuition_tag(u32 tag) {
    // From P96SA_Left on, in the order of their numbers.
    static constexpr u32 kTags[] = {
        SA_Left,      SA_Top,        SA_Width,    SA_Height,     SA_Depth,    SA_DetailPen,
        SA_BlockPen,  SA_Title,      SA_Colors,   SA_ErrorCode,  SA_Font,     SA_SysFont,
        SA_Type,      SA_BitMap,     SA_PubName,  SA_PubSig,     SA_PubTask,  SA_DisplayID,
        SA_DClip,     SA_ShowTitle,  SA_Behind,   SA_Quiet,      SA_AutoScroll, SA_Pens,
        SA_SharePens, SA_BackFill,   SA_Colors32, SA_VideoControl,
    };
    static_assert(sizeof kTags / sizeof kTags[0] == P96SA_VideoControl - P96SA_Dummy);
    if (tag > P96SA_Dummy && tag <= P96SA_VideoControl) {
        return kTags[tag - P96SA_Dummy - 1];
    }
    return tag > P96SA_VideoControl && tag <= P96SA_ConstantByteSwapping ? 0 : tag;
}

}

// p96AllocBitMap(width D0, height D1, depth D2, flags D3, friend A0, format
// D7). A friend's format goes before the one given.
void Picasso96Natives::alloc_bitmap(void* ctx, Machine& m) {
    Graphics& graphics = *of(ctx).graphics_;
    const u32 width = m.cpu.d[0];
    const u32 height = m.cpu.d[1];
    const u32 beside = m.cpu.a[0];
    const u32 format = m.cpu.d[7];
    u32 flags = m.cpu.d[3] & (BMF_CLEAR | BMF_DISPLAYABLE);
    if ((m.cpu.d[3] & BMF_LOADBITMAP) != 0) {
        flags |= BMF_DISPLAYABLE;
    }
    const bool deep_friend = graphics.deep(beside) != nullptr;
    if (!deep_friend && (beside != 0 || format == RGBFB_NONE)) {
        const u32 depth = m.cpu.d[2] == 0 ? 1 : m.cpu.d[2] > 8 ? 8 : m.cpu.d[2];
        native::set_result(m, graphics.alloc_bitmap(width, height, depth, flags, beside));
        return;
    }
    if (!deep_friend) {
        if (!has_bitmaps(format)) {
            native::set_result(m, 0);
            return;
        }
        flags |= format_flags(format);
    }
    native::set_result(m, graphics.alloc_bitmap(width, height, 8, flags, beside));
}

// p96FreeBitMap(bitmap A0).
void Picasso96Natives::free_bitmap(void* ctx, Machine& m) {
    if (m.cpu.a[0] != 0) {
        of(ctx).graphics_->free_bitmap(m.cpu.a[0]);
    }
    native::set_result(m, 0);
}

// p96GetBitMapAttr(bitmap A0, attribute D0): 0 for an attribute it does not
// know and for those of boards with registers.
void Picasso96Natives::get_bitmap_attr(void* ctx, Machine& m) {
    Bus b(m);
    const Graphics& graphics = *of(ctx).graphics_;
    const u32 bitmap = m.cpu.a[0];
    const u32 attribute = m.cpu.d[0];
    const DeepBitmap* deep = graphics.deep(bitmap);
    u32 value = 0;
    if (deep != nullptr) {
        gfx::VideoMemoryUsage board;
        switch (attribute) {
        case P96BMA_WIDTH:
            value = deep->width;
            break;
        case P96BMA_HEIGHT:
            value = deep->height;
            break;
        case P96BMA_DEPTH:
            value = pixel_bits(deep->fmt);
            break;
        case P96BMA_MEMORY:
            value = locked_pixels(b, *deep).base;
            break;
        case P96BMA_BYTESPERROW:
            value = deep->bytes_per_row;
            break;
        case P96BMA_BYTESPERPIXEL:
            value = bytes_per_pixel(deep->fmt);
            break;
        case P96BMA_BITSPERPIXEL:
            value = colour_bits(deep->fmt);
            break;
        case P96BMA_RGBFORMAT:
            value = rgb_format(deep->fmt);
            break;
        case P96BMA_ISP96:
            value = 1;
            break;
        case P96BMA_ISONBOARD:
            value = deep->vram ? 1 : 0;
            break;
        case P96BMA_BOARDMEMBASE:
            value = deep->vram && graphics.video_memory_usage(board) ? board.base : 0;
            break;
        default:
            break;
        }
    } else if (bitmap != 0) {
        switch (attribute) {
        case P96BMA_WIDTH:
            value = b.r16(bitmap + bm_BytesPerRow) * 8;
            break;
        case P96BMA_HEIGHT:
            value = b.r16(bitmap + bm_Rows);
            break;
        case P96BMA_DEPTH:
        case P96BMA_BITSPERPIXEL:
            value = b.r8(bitmap + bm_Depth);
            break;
        case P96BMA_MEMORY:
            value = b.r32(bitmap + bm_Planes);
            break;
        case P96BMA_BYTESPERROW:
            value = b.r16(bitmap + bm_BytesPerRow);
            break;
        default:
            break;
        }
    }
    native::set_result(m, value);
}

// p96LockBitMap(bitmap A0, buffer A1, size D0): the lock, 0 for a bitmap
// that is not deep or a buffer too small for a RenderInfo. The bitmap's
// address serves as the lock.
void Picasso96Natives::lock_bitmap(void* ctx, Machine& m) {
    Bus b(m);
    Graphics& graphics = *of(ctx).graphics_;
    const u32 bitmap = m.cpu.a[0];
    const u32 buffer = m.cpu.a[1];
    const bool fits = buffer == 0 || m.cpu.d[0] >= RenderInfo_SIZEOF;
    const DeepBitmap* deep =
        fits && lock_deep_bitmap(graphics, bitmap) ? graphics.deep(bitmap) : nullptr;
    if (deep == nullptr) {
        native::set_result(m, 0);
        return;
    }
    const LockedPixels locked = locked_pixels(b, *deep);
    if (buffer != 0) {
        b.w32(buffer + gri_Memory, locked.base);
        b.w16(buffer + gri_BytesPerRow, deep->bytes_per_row);
        b.w16(buffer + gri_pad, 0);
        b.w32(buffer + gri_RGBFormat, rgb_format(deep->fmt));
    }
    native::set_result(m, bitmap);
}

// p96UnlockBitMap(bitmap A0, lock D0).
void Picasso96Natives::unlock_bitmap(void* ctx, Machine& m) {
    if (m.cpu.d[0] != 0 && m.cpu.d[0] == m.cpu.a[0]) {
        finish_deep_bitmap(*of(ctx).graphics_, m.cpu.a[0], true);
    }
    native::set_result(m, 0);
}

// p96BestModeIDTagList(tags A0).
void Picasso96Natives::best_mode_id(void*, Machine& m) {
    Bus b(m);
    const u32 list = m.cpu.a[0];
    Wanted wanted;
    wanted.width = tags::data(b, P96BIDTAG_NominalWidth, list, 320);
    wanted.height = tags::data(b, P96BIDTAG_NominalHeight, list, 200);
    wanted.bits = tags::data(b, P96BIDTAG_Depth, list, 0);
    wanted.allowed = tags::data(b, P96BIDTAG_FormatsAllowed, list, kAllOnes);
    wanted.forbidden = tags::data(b, P96BIDTAG_FormatsForbidden, list, 0);
    const bool module = tags::data(b, P96BIDTAG_PabloIVCompatible, list, 0) != 0 ||
                        tags::data(b, P96BIDTAG_PalomaIVCompatible, list, 0) != 0;
    native::set_result(m, module ? INVALID_ID : best_mode(wanted));
}

void Picasso96Natives::request_mode_id(void*, Machine& m) { native::set_result(m, INVALID_ID); }

// p96AllocModeListTagList(tags A0): a List of P96Modes, 0 without memory.
void Picasso96Natives::alloc_mode_list(void* ctx, Machine& m) {
    Bus b(m);
    Exec& exec = *of(ctx).exec_;
    const u32 tags = m.cpu.a[0];
    const u32 min_width = tags::data(b, P96MA_MinWidth, tags, 160);
    const u32 min_height = tags::data(b, P96MA_MinHeight, tags, 100);
    const u32 min_depth = tags::data(b, P96MA_MinDepth, tags, 8);
    const u32 max_width = tags::data(b, P96MA_MaxWidth, tags, 1600);
    const u32 max_height = tags::data(b, P96MA_MaxHeight, tags, 1200);
    const u32 max_depth = tags::data(b, P96MA_MaxDepth, tags, 32);
    Wanted wanted;
    wanted.allowed = tags::data(b, P96MA_FormatsAllowed, tags, kAllOnes);
    wanted.forbidden = tags::data(b, P96MA_FormatsForbidden, tags, 0);
    if (tags::data(b, P96MA_PabloIVCompatible, tags, 0) != 0 ||
        tags::data(b, P96MA_PalomaIVCompatible, tags, 0) != 0) {
        wanted.allowed = 0;
    }
    const u32 list = b.ok() ? exec.alloc_mem(LH_SIZE, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    if (list == 0) {
        native::set_result(m, 0);
        return;
    }
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
    for (u32 i = 0; i < display_modes::count(); ++i) {
        const display_modes::Mode& mode = display_modes::at(i);
        const u32 bits = pixel_bits(mode.pixfmt);
        if (!is_board_mode(mode) || !takes_format(wanted, mode.pixfmt) ||
            mode.width < min_width || mode.width > max_width || mode.height < min_height ||
            mode.height > max_height || bits < min_depth || bits > max_depth) {
            continue;
        }
        if (!add_mode(exec, b, list, mode)) {
            free_nodes(exec, b, list);
            native::set_result(m, 0);
            return;
        }
    }
    native::set_result(m, list);
}

// p96FreeModeList(list A0).
void Picasso96Natives::free_mode_list(void* ctx, Machine& m) {
    Bus b(m);
    if (m.cpu.a[0] != 0) {
        free_nodes(*of(ctx).exec_, b, m.cpu.a[0]);
    }
    native::set_result(m, 0);
}

// p96GetModeIDAttr(mode D0, attribute D1): all ones for an attribute or a
// mode there is not, though such a mode is just not Picasso96's.
void Picasso96Natives::get_mode_id_attr(void* ctx, Machine& m) {
    const display_modes::Mode* mode = display_modes::find(m.cpu.d[0]);
    const u32 attribute = m.cpu.d[1];
    if (mode == nullptr) {
        native::set_result(m, attribute == P96IDA_ISP96 ? 0 : kAllOnes);
        return;
    }
    const bool deep = mode->deep;
    u32 value = kAllOnes;
    switch (attribute) {
    case P96IDA_WIDTH:
        value = mode->width;
        break;
    case P96IDA_HEIGHT:
        value = mode->height;
        break;
    case P96IDA_DEPTH:
        value = deep ? pixel_bits(mode->pixfmt) : mode->max_depth;
        break;
    case P96IDA_BYTESPERPIXEL:
        value = deep ? bytes_per_pixel(mode->pixfmt) : 0;
        break;
    case P96IDA_BITSPERPIXEL:
        value = deep ? colour_bits(mode->pixfmt) : mode->max_depth;
        break;
    case P96IDA_RGBFORMAT:
        value = deep ? rgb_format(mode->pixfmt) : RGBFB_NONE;
        break;
    case P96IDA_ISP96:
        value = deep ? 1 : 0;
        break;
    case P96IDA_BOARDNUMBER:
        value = deep ? 0 : kAllOnes;
        break;
    case P96IDA_STDBYTESPERROW:
        value = deep ? row_bytes(*mode) : (mode->width + 15u) / 16 * 2;
        break;
    case P96IDA_BOARDNAME:
        value = deep ? of(ctx).board_name_ : 0;
        break;
    case P96IDA_COMPATIBLEFORMATS:
        value = deep ? kBitmapFormats : 1u << RGBFB_NONE;
        break;
    case P96IDA_VIDEOCOMPATIBLE:
    case P96IDA_PABLOIVCOMPATIBLE:
    case P96IDA_PALOMAIVCOMPATIBLE:
        value = 0;
        break;
    default:
        break;
    }
    native::set_result(m, value);
}

// p96OpenScreenTagList(tags A0): OpenScreenTagList with each tag in place of
// the P96SA_ tag that stands for it, in the mode the tags ask for.
void Picasso96Natives::open_screen(void* ctx, Machine& m) {
    Bus b(m);
    Exec& exec = *of(ctx).exec_;
    const u32 tags = m.cpu.a[0];
    const u32 id = screen_mode(b, tags);
    if (!b.ok()) {
        return;
    }
    if (id == INVALID_ID) {
        const u32 error = tags::data(b, P96SA_ErrorCode, tags, 0);
        if (error != 0) {
            b.w32(error, OSERR_UNKNOWNMODE);
        }
        native::set_result(m, 0);
        return;
    }
    u32 items = 0;
    u32 item = tags;
    u32 budget = tags::kMaxTagItems;
    while (tags::next(b, item, budget) != 0) {
        ++items;
    }
    // The tags given, the mode and the end.
    const u32 list = exec.alloc_vec((items + 2) * tags::kItemBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (list == 0) {
        native::set_result(m, 0);
        return;
    }
    u32 out = list;
    const auto put = [&](u32 tag, u32 data) {
        b.w32(out, tag);
        b.w32(out + 4, data);
        out += tags::kItemBytes;
    };
    item = tags;
    budget = tags::kMaxTagItems;
    for (u32 i = 0; i < items; ++i) {
        const u32 at = tags::next(b, item, budget);
        if (at == 0) {
            break;
        }
        const u32 tag = intuition_tag(b.r32(at));
        const u32 data = b.r32(at + 4);
        if (tag == SA_Depth) {
            // Depth only counts pens here: the mode has the pixels' bits.
            put(tag, data > 8 ? 8 : data);
        } else if (tag != 0 && tag != SA_DisplayID) {
            put(tag, data);
        }
    }
    put(SA_DisplayID, id);
    put(tags::kTagDone, 0);
    const u32 screen = b.ok() ? of(ctx).intuition_->open_screen(0, list) : 0;
    exec.free_vec(list);
    native::set_result(m, screen);
}

// p96CloseScreen(screen A0).
void Picasso96Natives::close_screen(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).intuition_->close_screen(m.cpu.a[0]) ? 1 : 0);
}

// p96PIP_OpenTagList(tags A0).
void Picasso96Natives::pip_open(void*, Machine& m) {
    Bus b(m);
    const u32 error = tags::data(b, P96PIP_ErrorCode, m.cpu.a[0], 0);
    if (error != 0) {
        b.w32(error, PIPERR_NOTAVAILABLE);
    }
    native::set_result(m, 0);
}

void Picasso96Natives::pip_close(void*, Machine& m) { native::set_result(m, 0); }

void Picasso96Natives::pip_set_tags(void*, Machine& m) { native::set_result(m, 0); }

void Picasso96Natives::pip_get_tags(void*, Machine& m) { native::set_result(m, 0); }

// p96PIP_GetIMsg(port A0).
void Picasso96Natives::pip_get_imsg(void* ctx, Machine& m) {
    native::set_result(m, m.cpu.a[0] != 0 ? of(ctx).exec_->get_message(m.cpu.a[0]) : 0);
}

// p96PIP_ReplyIMsg(message A1).
void Picasso96Natives::pip_reply_imsg(void* ctx, Machine& m) {
    if (m.cpu.a[1] != 0) {
        (void)of(ctx).exec_->reply_message(m.cpu.a[1]);
    }
    native::set_result(m, 0);
}

// p96GetRTGDataTagList(tags A0): the number of tags it answered.
void Picasso96Natives::get_rtg_data(void*, Machine& m) {
    Bus b(m);
    u32 done = 0;
    u32 item = m.cpu.a[0];
    u32 budget = tags::kMaxTagItems;
    while (const u32 at = tags::next(b, item, budget)) {
        if (b.r32(at) == P96RD_NumberOfBoards) {
            answer(b, at, board_count());
            ++done;
        }
    }
    native::set_result(m, done);
}

// p96GetBoardDataTagList(board D0, tags A0): the number of tags it answered,
// -1 without such a board. Without video memory of its own a board's bitmaps
// lie in fast memory. The board's output always shows, and it has no memory
// clock to tell.
void Picasso96Natives::get_board_data(void* ctx, Machine& m) {
    if (m.cpu.d[0] >= board_count()) {
        native::set_result(m, kAllOnes);
        return;
    }
    Bus b(m);
    const Picasso96& p = of(ctx);
    gfx::VideoMemoryUsage memory;
    if (!p.graphics_->video_memory_usage(memory)) {
        memory.total = p.exec_->avail_mem(MEMF_FAST | MEMF_TOTAL);
        memory.free = p.exec_->avail_mem(MEMF_FAST);
        memory.largest = p.exec_->avail_mem(MEMF_FAST | MEMF_LARGEST);
    }
    u32 done = 0;
    u32 item = m.cpu.a[0];
    u32 budget = tags::kMaxTagItems;
    while (const u32 at = tags::next(b, item, budget)) {
        u32 value = 0;
        switch (b.r32(at)) {
        case P96BD_BoardName:
        case P96BD_ChipName:
            value = p.board_name_;
            break;
        case P96BD_TotalMemory:
            value = memory.total;
            break;
        case P96BD_FreeMemory:
            value = memory.free;
            break;
        case P96BD_LargestFreeMemory:
            value = memory.largest;
            break;
        case P96BD_MonitorSwitch:
            value = 1;
            break;
        case P96BD_RGBFormats:
            value = kBitmapFormats;
            break;
        case P96BD_MemoryClock:
            break;
        default:
            continue;
        }
        answer(b, at, value);
        ++done;
    }
    native::set_result(m, done);
}

// p96EncodeColor(format D0, colour D1).
void Picasso96Natives::encode_color(void*, Machine& m) {
    native::set_result(m, encode(m.cpu.d[0], m.cpu.d[1]));
}

namespace {

using N = Picasso96Natives;

const NativeVector kVectors[] = {
    {nullptr, "Open"},
    {nullptr, "Close"},
    {nullptr, "Expunge"},
    {nullptr, "Reserved"},
    {N::alloc_bitmap, "p96AllocBitMap"},
    {N::free_bitmap, "p96FreeBitMap"},
    {N::get_bitmap_attr, "p96GetBitMapAttr"},
    {N::lock_bitmap, "p96LockBitMap"},
    {N::unlock_bitmap, "p96UnlockBitMap"},
    {N::best_mode_id, "p96BestModeIDTagList"},
    {N::request_mode_id, "p96RequestModeIDTagList"},
    {N::alloc_mode_list, "p96AllocModeListTagList"},
    {N::free_mode_list, "p96FreeModeList"},
    {N::get_mode_id_attr, "p96GetModeIDAttr"},
    {N::open_screen, "p96OpenScreenTagList"},
    {N::close_screen, "p96CloseScreen"},
    {N::write_pixel_array, "p96WritePixelArray"},
    {N::read_pixel_array, "p96ReadPixelArray"},
    {N::write_pixel, "p96WritePixel"},
    {N::read_pixel, "p96ReadPixel"},
    {N::rect_fill, "p96RectFill"},
    {N::write_true_color_data, "p96WriteTrueColorData"},
    {N::read_true_color_data, "p96ReadTrueColorData"},
    {N::pip_open, "p96PIP_OpenTagList"},
    {N::pip_close, "p96PIP_Close"},
    {N::pip_set_tags, "p96PIP_SetTagList"},
    {N::pip_get_tags, "p96PIP_GetTagList"},
    {N::pip_get_imsg, "p96PIP_GetIMsg"},
    {N::pip_reply_imsg, "p96PIP_ReplyIMsg"},
    {N::get_rtg_data, "p96GetRTGDataTagList"},
    {N::get_board_data, "p96GetBoardDataTagList"},
    {N::encode_color, "p96EncodeColor"},
    {N::blt_transparent, "p96BltBitMapTransparentRastPort"},
};
static_assert(sizeof kVectors / sizeof kVectors[0] == picasso96_lvo::Last / LIB_VECTSIZE);

}

bool Picasso96::init(Machine& m, Exec& exec, Graphics& graphics, Intuition& intuition) {
    machine_ = &m;
    exec_ = &exec;
    graphics_ = &graphics;
    intuition_ = &intuition;
    base_ = 0;
    board_name_ = 0;
    return exec.add_library_provider(
        LibraryProvider{kName, kHombreLibVersion, make_library, this});
}

u32 Picasso96::make_library(void* ctx) {
    Picasso96& self = *static_cast<Picasso96*>(ctx);
    Exec& exec = *self.exec_;
    // The board's name and the ID string in one block, made once and kept.
    if (self.board_name_ == 0) {
        self.board_name_ = exec.alloc_mem(sizeof kBoardName + sizeof kIdString, MEMF_PUBLIC);
        if (self.board_name_ == 0) {
            return 0;
        }
        Bus b(*self.machine_);
        write_text(b, self.board_name_, kBoardName);
        write_text(b, self.board_name_ + sizeof kBoardName, kIdString);
    }
    self.base_ = exec.make_native_library(kName, kHombreLibVersion, kVectors,
                                          sizeof kVectors / sizeof kVectors[0], ctx);
    if (self.base_ != 0) {
        Bus b(*self.machine_);
        b.w16(self.base_ + LIB_REVISION, kHombreLibRevision);
        b.w32(self.base_ + LIB_IDSTRING, self.board_name_ + sizeof kBoardName);
    }
    return self.base_;
}

}
