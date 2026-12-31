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

#include "graphics_internal.hpp"

#include "../../hardware/video_timing.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// graphics' gated functions.
constexpr FunctionDef kAllocBitMap{graphics_lvo::AllocBitMap, "AllocBitMap",
                                   GraphicsNatives::alloc_bitmap, 5,
                                   {Reg::D0, Reg::D1, Reg::D2, Reg::D3, Reg::A0}, false, 0,
                                   false};
constexpr FunctionDef kFreeBitMap{graphics_lvo::FreeBitMap, "FreeBitMap",
                                  GraphicsNatives::free_bitmap, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kChangeVPBitMap{graphics_lvo::ChangeVPBitMap, "ChangeVPBitMap",
                                      GraphicsNatives::change_vp_bitmap, 3,
                                      {Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
constexpr FunctionDef kAllocDBufInfo{graphics_lvo::AllocDBufInfo, "AllocDBufInfo",
                                     GraphicsNatives::alloc_dbuf_info, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kFreeDBufInfo{graphics_lvo::FreeDBufInfo, "FreeDBufInfo",
                                    GraphicsNatives::free_dbuf_info, 1, {Reg::A1}, false, 0,
                                    true};

// BitMap flags (graphics/gfx.h) and the CyberGraphX pixel formats a
// BMF_SPECIALFMT AllocBitMap names in its top byte (cybergraphx).
constexpr u32 kBmfStandard = 1u << 3;
constexpr u32 kBmfDisplayable = 1u << 1;
constexpr u32 kBmfSpecialFmt = 1u << 7;
constexpr u32 kPixFmtLut8 = 0;
constexpr u32 kPixFmtRgb16 = 5;
constexpr u32 kPixFmtArgb32 = 11;
// The depth a deep bitmap reports, by PixFmt.
constexpr u32 kDeepDepth[] = {8, 16, 24};
// The bits of a pixel and the CyberGraphX format AllocBitMap's flags name,
// by PixFmt.
constexpr u32 kPixFmtBits[] = {8, 16, 32};
constexpr u32 kPixFmtSpecial[] = {kPixFmtLut8, kPixFmtRgb16, kPixFmtArgb32};

// The bytes AllocRaster hands out for width and height, which are UWORDs: a
// caller that loaded them with MOVE.W leaves anything above them. 0 if they
// do not fit in a guest block.
u32 raster_bytes(u32 width, u32 height) {
    const u64 row = (static_cast<u64>(width & 0xFFFF) + 15) / 16 * 2;
    const u64 total = row * (height & 0xFFFF);
    return total <= 0xFFFFFFFF ? static_cast<u32>(total) : 0;
}

// Whether all the planes of a planar bitmap lie in chip memory. A plane
// pointer of 0 or -1 stands for a plane of zeros or ones and lies nowhere.
bool planes_in_chip_memory(Exec& exec, Bus& b, u32 bitmap) {
    const u32 depth = std::min<u32>(b.r8(bitmap + ndk::bm_Depth), 8);
    bool chip = false;
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = b.r32(bitmap + ndk::bm_Planes + plane * 4);
        if (at == 0 || at == 0xFFFFFFFF) {
            continue;
        }
        if ((exec.type_of_mem(at) & ndk::MEMF_CHIP) == 0) {
            return false;
        }
        chip = true;
    }
    return chip;
}

}

// InitBitMap(bitmap A0, depth D0.B, width D1.W, height D2.W): what lies above
// them in the registers does not count.
void GraphicsNatives::init_bitmap(void*, Machine& m) {
    const u32 bitmap = m.cpu.a[0];
    if (bitmap == 0) {
        return;
    }
    Bus b(m);
    const u32 row = ((m.cpu.d[1] & 0xFFFF) + 15) / 16 * 2;
    b.w16(bitmap + ndk::bm_BytesPerRow, row);
    b.w16(bitmap + ndk::bm_Rows, m.cpu.d[2]);
    b.w8(bitmap + ndk::bm_Flags, 0);
    b.w8(bitmap + ndk::bm_Depth, m.cpu.d[0]);
    b.w16(bitmap + 6, 0);  // the pad word
}

void GraphicsNatives::alloc_raster(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 bytes = raster_bytes(m.cpu.d[0], m.cpu.d[1]);
    u32 result = 0;
    if (bytes != 0 && g.exec_ != nullptr) {
        result = g.exec_->alloc_mem(bytes, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    }
    native::set_result(m, result);
}

// GetBitMapAttr(bitmap A0, attribute D1): BMA_HEIGHT, BMA_DEPTH,
// BMA_WIDTH or BMA_FLAGS. BMF_STANDARD says where the planes are, whatever
// the bitmap's own flags hold.
void GraphicsNatives::get_bitmap_attr(void* ctx, Machine& m) {
    Bus b(m);
    const u32 bitmap = m.cpu.a[0];
    u32 value = 0;
    // A deep bitmap reports its pixel width and depth, and is not a
    // standard planar one.
    if (const DeepBitmap* deep = of(ctx).deep(bitmap)) {
        const u32 attribute = m.cpu.d[1];
        value = attribute == 0   ? deep->height
                : attribute == 4 ? kDeepDepth[static_cast<u32>(deep->fmt)]
                : attribute == 8 ? deep->width
                : attribute == 12 ? (b.r8(bitmap + ndk::bm_Flags) & ~kBmfStandard)
                                  : 0;
        if (b.ok()) {
            native::set_result(m, value);
        }
        return;
    }
    switch (m.cpu.d[1]) {
    case 0:
        value = b.r16(bitmap + ndk::bm_Rows);
        break;
    case 4:
        value = b.r8(bitmap + ndk::bm_Depth);
        break;
    case 8:
        value = b.r16(bitmap + ndk::bm_BytesPerRow) * 8;
        break;
    case 12:
        value = b.r8(bitmap + ndk::bm_Flags) & ~kBmfStandard;
        if (of(ctx).exec_ != nullptr && planes_in_chip_memory(*of(ctx).exec_, b, bitmap)) {
            value |= kBmfStandard;
        }
        break;
    default:
        break;
    }
    if (b.ok()) {
        native::set_result(m, value);
    }
}

// AllocBitMap(width D0, height D1, depth D2, flags D3, friend A0)
void GraphicsNatives::alloc_bitmap(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).alloc_bitmap_body(m.cpu.d[0], m.cpu.d[1], m.cpu.d[2],
                                                    m.cpu.d[3], m.cpu.a[0]));
}

// AllocDBufInfo(vp A0)
void GraphicsNatives::alloc_dbuf_info(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).alloc_dbuf_info_body(m.cpu.a[0]));
}

// ChangeVPBitMap(vp A0, bitmap A1, dbi A2)
void GraphicsNatives::change_vp_bitmap(void* ctx, Machine& m) {
    of(ctx).change_vp_bitmap_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]);
}

void GraphicsNatives::free_raster(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 p = m.cpu.a[0];
    const u32 bytes = raster_bytes(m.cpu.d[0], m.cpu.d[1]);
    if (p != 0 && bytes != 0 && g.exec_ != nullptr) {
        g.exec_->free_mem(p, bytes);
    }
}

bool Graphics::attach_deep(u32 bitmap, u32 pixels, u32 pixel_bytes, u32 bytes_per_row,
                           u32 width, u32 height, PixFmt fmt, const u32* palette,
                           u32 colormap) {
    if (machine_ == nullptr || bitmap == 0) {
        return false;
    }
    deep_bitmaps_.remove(bitmap);
    DeepBitmap entry{bitmap, pixels, pixel_bytes, width, height, bytes_per_row, fmt, colormap};
    entry.palette = palette;
    entry.vram = in_video_memory(pixels);
    if (!deep_bitmaps_.add(entry)) {
        return false;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < ndk::BitMap_SIZEOF; ++i) {
        b.w8(bitmap + i, 0);
    }
    b.w16(bitmap + ndk::bm_BytesPerRow, bytes_per_row);
    b.w16(bitmap + ndk::bm_Rows, height);
    b.w8(bitmap + ndk::bm_Depth, kDeepDepth[static_cast<u32>(fmt)]);
    b.w32(bitmap + ndk::bm_Planes, pixels);
    return b.ok();
}

u32 Graphics::alloc_deep_bitmap(u32 width, u32 height, PixFmt fmt) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::AllocBitMap)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const u32 bits = kPixFmtBits[static_cast<u32>(fmt)];
        const u32 flags = kBmfSpecialFmt | (kPixFmtSpecial[static_cast<u32>(fmt)] << 24);
        const CallResult c = exec_->call_patched(
            s, kAllocBitMap, base_, args_of<kAllocBitMap>(width, height, bits, flags, 0));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_deep_bitmap_body(width, height, fmt, false);
}

u32 Graphics::alloc_bitmap(u32 width, u32 height, u32 depth, u32 flags, u32 friend_bitmap) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::AllocBitMap)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAllocBitMap, base_,
            args_of<kAllocBitMap>(width, height, depth, flags, friend_bitmap));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_bitmap_body(width, height, depth, flags, friend_bitmap);
}

void Graphics::free_bitmap(u32 bitmap) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::FreeBitMap)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeBitMap, base_, args_of<kFreeBitMap>(bitmap)).state !=
            CallState::Refused) {
        return;
    }
    free_bitmap_body(bitmap);
}

u32 Graphics::alloc_dbuf_info(u32 vp) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::AllocDBufInfo)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kAllocDBufInfo, base_, args_of<kAllocDBufInfo>(vp));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_dbuf_info_body(vp);
}

void Graphics::free_dbuf_info(u32 dbi) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::FreeDBufInfo)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeDBufInfo, base_, args_of<kFreeDBufInfo>(dbi)).state !=
            CallState::Refused) {
        return;
    }
    free_dbuf_info_body(dbi);
}

void Graphics::change_vp_bitmap(u32 vp, u32 bitmap, u32 dbi) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::ChangeVPBitMap)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kChangeVPBitMap, base_,
                            args_of<kChangeVPBitMap>(vp, bitmap, dbi)).state !=
            CallState::Refused) {
        return;
    }
    change_vp_bitmap_body(vp, bitmap, dbi);
}

// body of: AllocDBufInfo alloc_dbuf_info
u32 Graphics::alloc_dbuf_info_body(u32) {
    return exec_ != nullptr
               ? exec_->alloc_mem(ndk::DBufInfo_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR)
               : 0;
}

// body of: FreeDBufInfo free_dbuf_info
void Graphics::free_dbuf_info_body(u32 dbi) {
    if (dbi == 0 || exec_ == nullptr) {
        return;
    }
    u32 kept = 0;
    for (u32 i = 0; i < frame_reply_count_; ++i) {
        const u32 message = frame_replies_[i].message;
        if (message < dbi || message >= dbi + ndk::DBufInfo_SIZEOF) {
            frame_replies_[kept++] = frame_replies_[i];
        }
    }
    frame_reply_count_ = kept;
    exec_->free_mem(dbi, ndk::DBufInfo_SIZEOF);
}

// body of: ChangeVPBitMap change_vp_bitmap
void Graphics::change_vp_bitmap_body(u32 vp, u32 bitmap, u32 dbi) {
    if (vp == 0 || bitmap == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 ras_info = b.r32(vp + ndk::vp_RasInfo);
    if (ras_info != 0 && b.ok()) {
        b.w32(ras_info + ndk::ri_BitMap, bitmap);
    }
    if (vp_bitmap_shown_ != nullptr) {
        (void)vp_bitmap_shown_(vp_bitmap_shown_ctx_, vp, bitmap);
    }
    if (dbi != 0) {
        reply_at_next_frame(b, dbi + ndk::dbi_SafeMessage);
        reply_at_next_frame(b, dbi + ndk::dbi_DispMessage);
    }
}

// A message already waiting is not queued twice. With the queue full the
// reply goes at once, which is late enough for a bitmap shown already.
void Graphics::reply_at_next_frame(Bus& b, u32 message) {
    if (b.r32(message + ndk::mn_ReplyPort) == 0 || !b.ok()) {
        return;
    }
    for (u32 i = 0; i < frame_reply_count_; ++i) {
        if (frame_replies_[i].message == message) {
            return;
        }
    }
    if (frame_reply_count_ == kMaxFrameReplies) {
        exec_->reply_message(message);
        return;
    }
    const u64 now = exec_->now_us();
    frame_replies_[frame_reply_count_++] =
        FrameReply{message, exec_->this_task(), g_video_timing.next_frame_us(now)};
}

// Takes the due replies out of the queue first: a reply wakes a task,
// which may queue more.
void Graphics::expire_replies(void* ctx, u64 now_us) {
    Graphics& g = *static_cast<Graphics*>(ctx);
    u32 due[kMaxFrameReplies];
    u32 due_count = 0;
    u32 kept = 0;
    for (u32 i = 0; i < g.frame_reply_count_; ++i) {
        if (g.frame_replies_[i].due_us <= now_us) {
            due[due_count++] = g.frame_replies_[i].message;
        } else {
            g.frame_replies_[kept++] = g.frame_replies_[i];
        }
    }
    g.frame_reply_count_ = kept;
    for (u32 i = 0; i < due_count; ++i) {
        g.exec_->reply_timer_message(due[i]);
    }
}

bool Graphics::has_replies(void* ctx) {
    return static_cast<const Graphics*>(ctx)->frame_reply_count_ != 0;
}

u64 Graphics::next_reply_us(void* ctx) {
    const Graphics& g = *static_cast<const Graphics*>(ctx);
    u64 next = ~u64{0};
    for (u32 i = 0; i < g.frame_reply_count_; ++i) {
        next = std::min(next, g.frame_replies_[i].due_us);
    }
    return next;
}

// A task that ends takes the messages it asked replies for with it.
void Graphics::drop_replies(void* ctx, u32 task) {
    Graphics& g = *static_cast<Graphics*>(ctx);
    u32 kept = 0;
    for (u32 i = 0; i < g.frame_reply_count_; ++i) {
        if (g.frame_replies_[i].task != task) {
            g.frame_replies_[kept++] = g.frame_replies_[i];
        }
    }
    g.frame_reply_count_ = kept;
}

// body of: AllocBitMap alloc_bitmap
u32 Graphics::alloc_bitmap_body(u32 width, u32 height, u32 depth, u32 flags, u32 friend_bitmap) {
    const u32 row_bytes = ((width + 15) / 16) * 2;
    // A deep friend, a CyberGraphX pixel format or a depth past 8 asks for a
    // deep bitmap, as on a graphics card.
    PixFmt fmt = PixFmt::Lut8;
    bool wants_deep = true;
    if (const DeepBitmap* friend_bm = deep(friend_bitmap)) {
        fmt = friend_bm->fmt;
    } else if ((flags & kBmfSpecialFmt) != 0) {
        const u32 pixfmt = flags >> 24;
        if (pixfmt != kPixFmtLut8 && pixfmt != kPixFmtRgb16 && pixfmt != kPixFmtArgb32) {
            return 0;
        }
        fmt = pixfmt == kPixFmtLut8    ? PixFmt::Lut8
              : pixfmt == kPixFmtRgb16 ? PixFmt::Rgb16
                                       : PixFmt::Argb32;
    } else if (depth > 8 && depth <= 16) {
        fmt = PixFmt::Rgb16;
    } else if (depth > 16 && depth <= 32) {
        fmt = PixFmt::Argb32;
    } else {
        wants_deep = false;
    }
    if (wants_deep) {
        const DeepBitmap* friend_bm = deep(friend_bitmap);
        const bool video = width >= 64 && height >= 64 &&
                           ((flags & kBmfDisplayable) != 0 ||
                            (friend_bm != nullptr && friend_bm->vram));
        const u32 bitmap = alloc_deep_bitmap_body(width, height, fmt, video);
        // A friend's bitmap draws in the friend's colours, as a double buffer
        // of a screen must.
        friend_bm = deep(friend_bitmap);
        if (bitmap != 0 && friend_bm != nullptr) {
            deep(bitmap)->palette = friend_bm->palette;
            deep(bitmap)->colormap = friend_bm->colormap;
        }
        return bitmap;
    }
    if (exec_ == nullptr || machine_ == nullptr || depth == 0 || depth > 8 || row_bytes == 0 ||
        height == 0 || row_bytes > 0xFFFF || height > 0xFFFF) {
        return 0;
    }
    const u32 bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (bitmap == 0) {
        return 0;
    }
    Bus b(*machine_);
    b.w16(bitmap + ndk::bm_BytesPerRow, row_bytes);
    b.w16(bitmap + ndk::bm_Rows, height);
    b.w8(bitmap + ndk::bm_Flags, flags & 0xFF);
    b.w8(bitmap + ndk::bm_Depth, depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = exec_->alloc_mem(row_bytes * height, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
        if (at == 0) {
            free_planes(b, bitmap, plane);
            return 0;
        }
        b.w32(bitmap + ndk::bm_Planes + plane * 4, at);
    }
    return b.ok() ? bitmap : 0;
}

// body of: FreeBitMap free_bitmap
void Graphics::free_bitmap_body(u32 bitmap) {
    if (bitmap == 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    if (deep(bitmap) != nullptr) {
        free_deep_bitmap_body(bitmap);
        return;
    }
    Bus b(*machine_);
    const u32 depth = b.r8(bitmap + ndk::bm_Depth);
    if (b.ok() && depth <= 8) {
        free_planes(b, bitmap, depth);
    }
}

void Graphics::free_planes(Bus& b, u32 bitmap, u32 planes) {
    const u32 bytes = b.r16(bitmap + ndk::bm_BytesPerRow) * b.r16(bitmap + ndk::bm_Rows);
    for (u32 plane = 0; plane < planes; ++plane) {
        const u32 at = b.r32(bitmap + ndk::bm_Planes + plane * 4);
        if (at != 0 && b.ok()) {
            exec_->free_mem(at, bytes);
        }
    }
    exec_->free_mem(bitmap, ndk::BitMap_SIZEOF);
}

// body of: AllocBitMap alloc_deep_bitmap alloc_bitmap alloc_bitmap_body
u32 Graphics::alloc_deep_bitmap_body(u32 width, u32 height, PixFmt fmt, bool video) {
    u32 row_bytes = 0;
    u32 pixel_bytes = 0;
    if (exec_ == nullptr || machine_ == nullptr || !deep_size(width, height, fmt, row_bytes,
                                                              pixel_bytes)) {
        return 0;
    }
    const u32 bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (bitmap == 0) {
        return 0;
    }
    u32 pixels = video ? alloc_video_memory(static_cast<u32>(pixel_bytes),
                                            gfx::VramHeap::Kind::Bitmap)
                       : 0;
    if (pixels == 0) {
        pixels = exec_->alloc_mem(static_cast<u32>(pixel_bytes),
                                  ndk::MEMF_FAST | ndk::MEMF_CLEAR);
    }
    DeepBitmap entry{bitmap, pixels, static_cast<u32>(pixel_bytes), width, height, row_bytes,
                     fmt, 0};
    entry.vram = in_video_memory(pixels);
    if (pixels == 0 || !deep_bitmaps_.add(entry)) {
        if (pixels != 0 && !free_video_memory(pixels)) {
            exec_->free_mem(pixels, static_cast<u32>(pixel_bytes));
        }
        exec_->free_mem(bitmap, ndk::BitMap_SIZEOF);
        return 0;
    }
    Bus b(*machine_);
    b.w16(bitmap + ndk::bm_BytesPerRow, row_bytes);
    b.w16(bitmap + ndk::bm_Rows, height);
    b.w8(bitmap + ndk::bm_Depth, kDeepDepth[static_cast<u32>(fmt)]);
    b.w32(bitmap + ndk::bm_Planes, pixels);
    return bitmap;
}

void Graphics::report_bitmap(u32 bitmap, const Rect& rect) {
    if (machine_ == nullptr || bitmap == 0) {
        return;
    }
    View v{};
    v.bitmap_addr = bitmap;
    report(display_, *machine_, v, rect);
}

void Graphics::free_deep_bitmap(u32 bitmap) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::FreeBitMap)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeBitMap, base_, args_of<kFreeBitMap>(bitmap)).state !=
            CallState::Refused) {
        return;
    }
    free_deep_bitmap_body(bitmap);
}

void Graphics::detach_deep(u32 bitmap) {
    drop_bitmap_lock(bitmap);
    deep_bitmaps_.remove(bitmap);
}

u32 Graphics::bitmap_lock(u32 bitmap) const {
    for (const BitmapLock& lock : bitmap_locks_) {
        if (lock.bitmap == bitmap) {
            return lock.sem;
        }
    }
    return 0;
}

u32 Graphics::make_bitmap_lock(u32 bitmap) {
    if (const u32 sem = bitmap_lock(bitmap); sem != 0 || deep(bitmap) == nullptr) {
        return sem;
    }
    // The lock is the system's, whichever program asks for it first.
    const InternalCall system(*exec_);
    const u32 sem = exec_->alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (sem != 0) {
        exec_->watch_semaphore(sem);
        bitmap_locks_.push_back(BitmapLock{bitmap, sem});
    }
    return sem;
}

// Code that cannot wait runs as the task it interrupts, whose hold counts as
// another's.
bool Graphics::bitmap_held_elsewhere(u32 bitmap) const {
    const u32 sem = bitmap_lock(bitmap);
    return sem != 0 && !exec_->semaphore_free(sem) &&
           !(exec_->may_wait() && exec_->holds_semaphore(sem));
}

// Those waiting for the lock are woken without it.
void Graphics::drop_bitmap_lock(u32 bitmap) {
    const u32 sem = bitmap_lock(bitmap);
    if (sem == 0) {
        return;
    }
    std::erase_if(bitmap_locks_,
                  [bitmap](const BitmapLock& lock) { return lock.bitmap == bitmap; });
    exec_->unwatch_semaphore(sem);
    exec_->free_mem(sem, ndk::SS_SIZE);
}

// body of: FreeBitMap free_deep_bitmap free_bitmap free_bitmap_body
void Graphics::free_deep_bitmap_body(u32 bitmap) {
    const DeepBitmap* deep = deep_bitmaps_.find(bitmap);
    if (deep == nullptr || exec_ == nullptr) {
        return;
    }
    drop_bitmap_lock(bitmap);
    if (!free_video_memory(deep->pixels)) {
        exec_->free_mem(deep->pixels, deep->pixel_bytes);
    }
    exec_->free_mem(bitmap, ndk::BitMap_SIZEOF);
    deep_bitmaps_.remove(bitmap);
}

}
