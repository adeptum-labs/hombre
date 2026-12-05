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

#include "g80_accel.hpp"

#include "../cpu_accel.hpp"
#include "../../log.hpp"
#include "g80_instmem.hpp"
#include "g80_layout.hpp"
#include "g80_regs.hpp"

namespace hombre::gfx::g80 {

namespace {

constexpr u32 kSelfTestBytes = kScratchBytes;
u8 g_self_test[kSelfTestBytes];

constexpr u32 kFaultRegisters[] = {
    kPfifoIntr,        kPfifoCacheDmaState, kPfifoCacheDmaPut,  kPfifoCacheDmaGet,
    kPgraphIntr,       kPgraphTrap,        0x400110,            0x400700,
    0x400704,          0x400708,            kPfifoUserDmaGet,    kPfifoUserRef,
};

// More of the FIFO's and the graphics engine's state, each with its offset
// as the label: the cache puller and its state, the interrupt summary, and
// the graphics context and FIFO control.
struct LabelledRegister {
    const char* label;
    u32 offset;
};

constexpr LabelledRegister kFaultDetail[] = {
    {"3250", 0x003250},   {"3210", 0x003210},   {"3220", 0x003220},
    {"3270", 0x003270},   {"251c", 0x00251c},   {"100", 0x000100},
    {"400300", 0x400300}, {"40032c", 0x40032c}, {"400330", 0x400330},
    {"400500", 0x400500}, {"400804", 0x400804},
};
constexpr u32 kFaultDetailPerLine = 6;

constexpr u64 align_up(u64 value, u64 alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

constexpr u32 format_code(SurfaceFormat format) {
    switch (format) {
    case SurfaceFormat::Lut8:
        return kFormatR8Unorm;
    case SurfaceFormat::Rgb16:
        return kFormatB5g6r5Unorm;
    case SurfaceFormat::Argb32:
    case SurfaceFormat::Bgrx32:
    case SurfaceFormat::Rgbx32:
        break;
    }
    return kFormatBgra8Unorm;
}

u32 raw_value(SurfaceFormat format, u32 value) {
    u8 bytes[4] = {};
    store_pixel(format, bytes, value);
    return u32{bytes[0]} | (u32{bytes[1]} << 8) | (u32{bytes[2]} << 16) |
           (u32{bytes[3]} << 24);
}

constexpr u64 surface_extent(const Surface& surface) {
    if (surface.width == 0 || surface.height == 0) {
        return 0;
    }
    return u64{surface.height - 1} * surface.pitch +
           u64{surface.width} * bytes_per_pixel(surface.format);
}

}

bool G80Accel::init(const G80Config& config) {
    failed_ = false;
    failure_ = nullptr;
    busy_ = false;
    initialized_ = false;
    after_blit_ = false;
    seq_ = 0;
    completed_ = 0;
    caps_ = AccelCaps{true, false, 64, 64};
    features_ = kFill | kCopy | kUpload | kScaled;
    overlap_ok_ = true;
    convention_ = ScaleConvention::Center;
    bus_ = config.bus;
    page_cpu_ = config.page_cpu;
    page_linear_ = config.page_linear;
    surface_base_linear_ = config.surface_base_linear;
    surface_bytes_ = config.surface_bytes;
    vram_dma_limit_ = config.vram_dma_limit;

    if (bus_.rd32 == nullptr || bus_.wr32 == nullptr || bus_.now_us == nullptr ||
        page_cpu_ == nullptr ||
        (page_linear_ & (kPageBytes - 1)) != 0 || (page_linear_ >> 40) != 0 ||
        page_linear_ > vram_dma_limit_ ||
        vram_dma_limit_ - page_linear_ < kPageBytes - 1) {
        fail("config");
        return false;
    }
    // The window the guest draws into must lie inside what the engine may
    // reach and keep clear of the driver page, or a drawing operation could
    // overwrite the ring or the channel.
    if (surface_bytes_ != 0 &&
        (surface_base_linear_ > vram_dma_limit_ ||
         surface_bytes_ - 1 > vram_dma_limit_ - surface_base_linear_ ||
         (surface_base_linear_ < page_linear_ + kPageBytes &&
          page_linear_ < surface_base_linear_ + surface_bytes_))) {
        fail("window");
        return false;
    }
    if (!clock_runs()) {
        fail("clock");
        return false;
    }

    push_.reset(bus_, page_cpu_);
    if (!push_.ok()) {
        fail(push_.fault());
        return false;
    }

    bus_.wr32(bus_.ctx, kPmcEnable, kPmcEnableReset);
    bus_.wr32(bus_.ctx, kPmcEnable, kPmcEnableAll);
    bus_.wr32(bus_.ctx, kPfifoIntr, kPfifoIntrAckAll);
    bus_.wr32(bus_.ctx, kPfifoChswDebug1, kPfifoChswDebug1Value);
    const u32 traps[] = {kPgraphTrapDispatch, kPgraphTrapM2mf,  kPgraphTrapVfetch,
                         kPgraphTrapStrmout,  kPgraphTrapCcache, kPgraphTrapClipid};
    for (u32 reg : traps) {
        bus_.wr32(bus_.ctx, reg, kPgraphTrapValue);
    }
    bus_.wr32(bus_.ctx, kPgraphTrap, kPgraphIntrAckAll);
    bus_.wr32(bus_.ctx, kPgraphIntr, kPgraphIntrAckAll);
    bus_.wr32(bus_.ctx, kPgraphIntrEn, 0);
    bus_.wr32(bus_.ctx, kPfifoIntrEn, 0);
    bus_.wr32(bus_.ctx, kPraminWindow, static_cast<u32>(page_linear_ >> 16));

    InstanceWriter writer{bus_, page_linear_, vram_dma_limit_};
    writer.clear();
    writer.write();
    if (!writer.verify()) {
        fail("instance");
        return false;
    }

    bus_.wr32(bus_.ctx, kPfifoChanTable1,
              kPfifoChanTableEnable |
                  static_cast<u32>((page_linear_ + kRamfcOffset) >> 8));
    bus_.wr32(bus_.ctx, kPfifoCacheDmaFetch, kPfifoCacheDmaFetchValue);
    bus_.wr32(bus_.ctx, kPfifoCacheDmaInstance,
              static_cast<u32>(kPushBufferObjectOffset >> 4));
    bus_.wr32(bus_.ctx, kPfifoCacheDmaLimit, kPushBufferBytes - 1);
    bus_.wr32(bus_.ctx, kPfifoCachePull1, kPfifoCachePullEnginePgraph);
    bus_.wr32(bus_.ctx, kPfifoRamht, kPfifoRamhtValue);
    bus_.wr32(bus_.ctx, kPfifoCacheCacheInst,
              static_cast<u32>((page_linear_ + kCacheOffset) >> 10));
    bus_.wr32(bus_.ctx, kPfifoCacheChanInst, static_cast<u32>(page_linear_ >> 12));
    bus_.wr32(bus_.ctx, kPfifoCacheDmaPut, 0);
    bus_.wr32(bus_.ctx, kPfifoCacheDmaGet, 0);
    bus_.wr32(bus_.ctx, kPgraphDispatchCtxctlFlags0, kPgraphDispatchXferEnable);
    bus_.wr32(bus_.ctx, kPgraphCtxctlSwap,
              kPgraphCtxctlValid | static_cast<u32>(page_linear_ >> 12));
    bus_.wr32(bus_.ctx, kPgraphCtxctlCmd, kPgraphCtxctlNewCtxDma);
    bus_.wr32(bus_.ctx, kPgraphCtxctlCur,
              kPgraphCtxctlValid | static_cast<u32>(page_linear_ >> 12));
    bus_.wr32(bus_.ctx, kPgraphFifoControl, kPgraphFifoPull);
    bus_.wr32(bus_.ctx, kPfifoCachePull0, kPfifoCachePull0Access);
    bus_.wr32(bus_.ctx, kPfifoCachePush0, kPfifoCachePush0Access);
    bus_.wr32(bus_.ctx, kPfifoCacheDmaPush, kPfifoCacheDmaPushValue);
    bus_.wr32(bus_.ctx, kPfifoCachePush1, kPfifoCachePush1Value);

    const u32 dma[] = {kHandleNotifier, kHandleVram, kHandleVram};
    const bool queued =
        push_.method(kMethodBind, kHandle2D) &&
        push_.methods(kMethodDmaNotify, dma, 3) && push_.method(kMethodSetup260, 1) &&
        push_.method(kMethodClipEnable, 1) && push_.method(kMethodColorKeyEnable, 0) &&
        push_.method(kMethodOperation, kMethodOperationSrcCopy) &&
        push_.method(kMethodSetup58c, 0x111) && push_.method(kMethodSafeOverlap, 1) &&
        push_.method(kMethodBlitControl, 0) && push_.kick();
    if (!queued) {
        fail(push_.fault() == nullptr ? "queue" : push_.fault());
        return false;
    }

    // REF keeps its value across a warm reboot. Counting on from it means a
    // stale value is never mistaken for a fence of this boot.
    seq_ = bus_.rd32(bus_.ctx, kPfifoUserRef);
    completed_ = seq_;

    const u64 f = fence();
    if (f == 0) {
        return false;
    }
    wait(f);
    if (failed_) {
        return false;
    }
    initialized_ = true;
    return true;
}

bool G80Accel::clock_runs() {
    const u64 first = bus_.now_us(bus_.ctx);
    if (first == 0) {
        return false;
    }
    for (u32 polls = 0; polls < PushBuffer::kMaxPolls; ++polls) {
        bus_.rd32(bus_.ctx, kPmcBoot0);
        const u64 now = bus_.now_us(bus_.ctx);
        if (now != first) {
            return now > first;
        }
    }
    return false;
}

Accel2D G80Accel::accel() {
    return Accel2D{caps_,           this,          fill_entry, copy_entry,
                   scaled_copy_entry, upload_entry, fence_entry, wait_entry};
}

bool G80Accel::fill_entry(void* ctx, const Surface& surface, u32 x, u32 y, u32 w, u32 h,
                          u32 value) {
    return static_cast<G80Accel*>(ctx)->fill(surface, x, y, w, h, value);
}

bool G80Accel::copy_entry(void* ctx, const Surface& src, u32 sx, u32 sy, const Surface& dst,
                          u32 dx, u32 dy, u32 w, u32 h) {
    return static_cast<G80Accel*>(ctx)->copy(src, sx, sy, dst, dx, dy, w, h);
}

bool G80Accel::scaled_copy_entry(void* ctx, const Surface& src, const Surface& dst, const Box& box,
                                 const Rect& clip, const u32*) {
    return static_cast<G80Accel*>(ctx)->scaled_copy(src, dst, box, clip);
}

bool G80Accel::upload_entry(void* ctx, const Surface& dst, u32 x, u32 y, u32 w, u32 h,
                            const u8* src, u32 src_pitch) {
    return static_cast<G80Accel*>(ctx)->upload(dst, x, y, w, h, src, src_pitch);
}

u64 G80Accel::fence_entry(void* ctx) {
    return static_cast<G80Accel*>(ctx)->fence();
}

void G80Accel::wait_entry(void* ctx, u64 fence) {
    static_cast<G80Accel*>(ctx)->wait(fence);
}

bool G80Accel::enter() {
    if (!initialized_ || failed_ || busy_) {
        return false;
    }
    busy_ = true;
    return true;
}

void G80Accel::leave() {
    busy_ = false;
}

void G80Accel::fail(const char* reason) {
    if (failed_) {
        return;
    }
    failed_ = true;
    failure_ = reason == nullptr ? "unknown" : reason;
    caps_.hardware = false;
    LogLine line;
    line.text("g80: failed (").text(failure_).text(") ");
    for (u32 reg : kFaultRegisters) {
        line.hex(bus_.rd32 == nullptr ? 0 : bus_.rd32(bus_.ctx, reg));
    }
    line.send();
    constexpr u32 count = sizeof kFaultDetail / sizeof kFaultDetail[0];
    for (u32 first = 0; first < count; first += kFaultDetailPerLine) {
        LogLine detail;
        detail.text("g80:");
        for (u32 i = first; i < count && i < first + kFaultDetailPerLine; ++i) {
            detail.text(" ").text(kFaultDetail[i].label).text("=");
            detail.hex(bus_.rd32 == nullptr ? 0 : bus_.rd32(bus_.ctx, kFaultDetail[i].offset));
        }
        detail.send();
    }
}

bool G80Accel::check_surface(const Surface& surface) const {
    if (surface.width > kMaxSurfaceDimension || surface.height > kMaxSurfaceDimension ||
        surface.pitch > kMaxPitch) {
        return false;
    }
    // Rows that overlap are not a surface the engine draws like the CPU.
    if (u64{surface.pitch} < u64{surface.width} * bytes_per_pixel(surface.format)) {
        return false;
    }
    if (caps_.pitch_align == 0 || surface.pitch % caps_.pitch_align != 0 ||
        caps_.offset_align == 0 || surface.offset % caps_.offset_align != 0) {
        return false;
    }
    const u64 extent = surface_extent(surface);
    if (u64{surface.offset} + extent > surface_bytes_) {
        return false;
    }
    const u64 linear = surface_base_linear_ + surface.offset;
    return linear + extent < (1ull << 32);
}

bool G80Accel::check_rect(const Surface& surface, u32 x, u32 y, u32 w, u32 h) const {
    return u64{x} + w <= surface.width && u64{y} + h <= surface.height;
}

bool G80Accel::surface_overlaps(const Surface& a, const Surface& b) const {
    const u64 a_first = surface_base_linear_ + a.offset;
    const u64 b_first = surface_base_linear_ + b.offset;
    const u64 a_end = a_first + surface_extent(a);
    const u64 b_end = b_first + surface_extent(b);
    return a_first < b_end && b_first < a_end;
}

bool G80Accel::fill(const Surface& surface, u32 x, u32 y, u32 w, u32 h, u32 value) {
    if (!enter()) {
        return false;
    }
    bool ok = false;
    if ((features_ & kFill) != 0 && check_surface(surface) &&
        check_rect(surface, x, y, w, h)) {
        if (w == 0 || h == 0) {
            ok = true;
        } else {
            const Target target{surface_base_linear_ + surface.offset, surface.pitch,
                                surface.width, surface.height, surface.format};
            ok = emit_fill(target, x, y, w, h, value);
            if (!ok && !push_.ok()) {
                fail(push_.fault());
            }
        }
    }
    leave();
    return ok;
}

bool G80Accel::copy(const Surface& src, u32 sx, u32 sy, const Surface& dst, u32 dx, u32 dy,
                    u32 w, u32 h) {
    if (!enter()) {
        return false;
    }
    bool ok = false;
    if ((features_ & kCopy) != 0 && src.format == dst.format && check_surface(src) &&
        check_surface(dst) && check_rect(src, sx, sy, w, h) && check_rect(dst, dx, dy, w, h)) {
        if (w == 0 || h == 0) {
            ok = true;
        } else {
            const Target from{surface_base_linear_ + src.offset, src.pitch, src.width, src.height,
                              src.format};
            const Target to{surface_base_linear_ + dst.offset, dst.pitch, dst.width, dst.height,
                            dst.format};
            ok = emit_copy(from, sx, sy, to, dx, dy, w, h);
            if (!ok && !push_.ok()) {
                fail(push_.fault());
            }
        }
    }
    leave();
    return ok;
}

bool G80Accel::scaled_copy(const Surface& src, const Surface& dst, const Box& box,
                           const Rect& clip) {
    if (!enter()) {
        return false;
    }
    bool ok = false;
    if ((features_ & kScaled) != 0 && src.format == dst.format && check_surface(src) &&
        check_surface(dst)) {
        if (box.w == 0 || box.h == 0 || clip.x1 < clip.x0 || clip.y1 < clip.y0) {
            ok = true;
        } else {
            const i64 box_right = static_cast<i64>(box.x) + box.w - 1;
            const i64 box_bottom = static_cast<i64>(box.y) + box.h - 1;
            const i64 left = clip.x0 > box.x ? clip.x0 : box.x;
            const i64 top = clip.y0 > box.y ? clip.y0 : box.y;
            const i64 right = clip.x1 < box_right ? clip.x1 : box_right;
            const i64 bottom = clip.y1 < box_bottom ? clip.y1 : box_bottom;
            if (right < left || bottom < top) {
                ok = true;
            } else if (left < 0 || top < 0 || right >= static_cast<i64>(dst.width) ||
                       bottom >= static_cast<i64>(dst.height)) {
                ok = false;
            } else if (surface_overlaps(src, dst)) {
                ok = false;
            } else {
                const Target from{surface_base_linear_ + src.offset, src.pitch, src.width,
                                  src.height, src.format};
                const Target to{surface_base_linear_ + dst.offset, dst.pitch, dst.width,
                                dst.height, dst.format};
                if (box.w == src.width && box.h == src.height) {
                    ok = emit_copy(from, static_cast<u32>(left - box.x),
                                   static_cast<u32>(top - box.y), to, static_cast<u32>(left),
                                   static_cast<u32>(top), static_cast<u32>(right - left + 1),
                                   static_cast<u32>(bottom - top + 1));
                } else {
                    ok = emit_scaled(from, to, box, left, top, right, bottom, convention_);
                }
                if (!ok && !push_.ok()) {
                    fail(push_.fault());
                }
            }
        }
    }
    leave();
    return ok;
}

bool G80Accel::upload(const Surface& dst, u32 x, u32 y, u32 w, u32 h, const u8* src,
                      u32 src_pitch) {
    if (!enter()) {
        return false;
    }
    bool ok = false;
    if ((features_ & kUpload) != 0 && check_surface(dst) && check_rect(dst, x, y, w, h)) {
        if (w == 0 || h == 0) {
            ok = true;
        } else if (src == nullptr) {
            ok = false;
        } else {
            const Target target{surface_base_linear_ + dst.offset, dst.pitch, dst.width,
                                dst.height, dst.format};
            ok = emit_upload(target, x, y, w, h, src, src_pitch);
            if (!ok && !push_.ok()) {
                fail(push_.fault());
            }
        }
    }
    leave();
    return ok;
}

u64 G80Accel::fence() {
    if (failed_ || busy_) {
        return 0;
    }
    busy_ = true;
    ++seq_;
    const bool queued = serialize() &&
                        push_.method(kMethodRefCount, static_cast<u32>(seq_)) && push_.kick();
    if (!queued) {
        fail(push_.fault() == nullptr ? "queue" : push_.fault());
        busy_ = false;
        return 0;
    }
    after_blit_ = false;
    busy_ = false;
    return seq_;
}

void G80Accel::wait(u64 fence_value) {
    if (fence_value == 0 || failed_ || fence_value <= completed_ || busy_) {
        return;
    }
    busy_ = true;
    const char* why = g80_fault(bus_);
    if (why != nullptr) {
        fail(why);
        busy_ = false;
        return;
    }
    const u64 start = bus_.now_us == nullptr ? 0 : bus_.now_us(bus_.ctx);
    u32 polls = 0;
    for (;;) {
        if ((++polls & 63) == 0) {
            why = g80_fault(bus_);
            if (why != nullptr) {
                fail(why);
                break;
            }
        }
        const u32 low = bus_.rd32(bus_.ctx, kPfifoUserRef);
        u64 value = (completed_ & ~0xffffffffull) | low;
        if (value < completed_) {
            value += 1ull << 32;
        }
        // REF only counts up to the last fence queued. Anything past it
        // was not written by this driver.
        if (value > seq_) {
            fail("fence range");
            break;
        }
        if (value >= fence_value) {
            completed_ = value;
            break;
        }
        if (polls >= PushBuffer::kMaxPolls ||
            (bus_.now_us != nullptr && bus_.now_us(bus_.ctx) - start >= PushBuffer::kTimeoutUs)) {
            fail("fence timeout");
            break;
        }
    }
    busy_ = false;
}

bool G80Accel::serialize() {
    return push_.method(kMethodSerialize, 0);
}

bool G80Accel::set_src(const Target& target) {
    const u32 format[] = {format_code(target.format), 1};
    const u32 dims[] = {target.pitch,
                        target.width,
                        target.height,
                        static_cast<u32>(target.linear >> 32),
                        static_cast<u32>(target.linear)};
    return push_.methods(kMethodSrcFormat, format, 2) &&
           push_.methods(kMethodSrcPitch, dims, 5);
}

bool G80Accel::set_dst(const Target& target) {
    const u32 format[] = {format_code(target.format), 1};
    const u32 dims[] = {target.pitch,
                        target.width,
                        target.height,
                        static_cast<u32>(target.linear >> 32),
                        static_cast<u32>(target.linear)};
    const u32 clip[] = {0, 0, target.width, target.height};
    return push_.methods(kMethodDstFormat, format, 2) &&
           push_.methods(kMethodDstPitch, dims, 5) && push_.methods(kMethodClipX, clip, 4);
}

bool G80Accel::emit_blit_block(u32 dx, u32 dy, u32 w, u32 h, i64 src_x, i64 src_y, u64 du_x,
                               u64 du_y) {
    u32 values[12] = {};
    values[0] = dx;
    values[1] = dy;
    values[2] = w;
    values[3] = h;
    split_fixed(static_cast<i64>(du_x << 12), values[4], values[5]);
    split_fixed(static_cast<i64>(du_y << 12), values[6], values[7]);
    split_fixed(src_x * 4096, values[8], values[9]);
    split_fixed(src_y * 4096, values[10], values[11]);
    after_blit_ = true;
    return push_.methods(kMethodBlitDstX, values, 12);
}

bool G80Accel::emit_blit(const Target& src, const Target& dst, u32 dx, u32 dy, u32 w, u32 h,
                         i64 src_x, i64 src_y, u64 du_x, u64 du_y) {
    if (!serialize() || !set_src(src) || !set_dst(dst)) {
        return false;
    }
    return emit_blit_block(dx, dy, w, h, src_x, src_y, du_x, du_y);
}

bool G80Accel::emit_copy(const Target& src, u32 sx, u32 sy, const Target& dst, u32 dx, u32 dy,
                         u32 w, u32 h) {
    const u64 bpp = bytes_per_pixel(src.format);
    const u64 src_first = src.linear + u64{sy} * src.pitch + u64{sx} * bpp;
    const u64 dst_first = dst.linear + u64{dy} * dst.pitch + u64{dx} * bpp;
    const u64 src_end = src_first + u64{h - 1} * src.pitch + u64{w} * bpp;
    const u64 dst_end = dst_first + u64{h - 1} * dst.pitch + u64{w} * bpp;
    const bool overlaps = src_first < dst_end && dst_first < src_end;

    // With different pitches the CPU's row order decides what an overlapping
    // copy reads, and only the CPU reproduces it.
    if (overlaps && src.pitch != dst.pitch) {
        return false;
    }
    if (overlaps && !overlap_ok_) {
        const u64 row_bytes = u64{w} * bpp;
        if (row_bytes > kScratchBytes) {
            return false;
        }
        const u32 pitch = static_cast<u32>(align_up(row_bytes, caps_.pitch_align));
        u32 rows = static_cast<u32>(kScratchBytes / pitch);
        if (rows > h) {
            rows = h;
        }
        const bool upwards = dst_first > src_first;
        for (u32 done = 0; done < h;) {
            const u32 band = h - done < rows ? h - done : rows;
            const u32 row = upwards ? h - done - band : done;
            const Target scratch{page_linear_ + kScratchOffset, pitch, w, band, src.format};
            if (!emit_blit(src, scratch, 0, 0, w, band,
                           static_cast<i64>(sx) * (i64{1} << 20),
                           static_cast<i64>(sy + row) * (i64{1} << 20), 1u << 20, 1u << 20)) {
                return false;
            }
            if (!emit_blit(scratch, dst, dx, dy + row, w, band, 0, 0, 1u << 20, 1u << 20)) {
                return false;
            }
            done += band;
        }
        return true;
    }

    return emit_blit(src, dst, dx, dy, w, h, static_cast<i64>(sx) * (i64{1} << 20),
                     static_cast<i64>(sy) * (i64{1} << 20), 1u << 20, 1u << 20);
}

bool G80Accel::emit_fill(const Target& dst, u32 x, u32 y, u32 w, u32 h, u32 value) {
    if (after_blit_ && !serialize()) {
        return false;
    }
    if (!set_dst(dst)) {
        return false;
    }
    const u32 draw[] = {kMethodDrawShapeRectangles, format_code(dst.format),
                        raw_value(dst.format, value)};
    const u32 points[] = {x, y, x + w, y + h};
    after_blit_ = false;
    return push_.methods(kMethodDrawShape, draw, 3) &&
           push_.methods(kMethodDrawPointX0, points, 4);
}

bool G80Accel::emit_upload(const Target& dst, u32 x, u32 y, u32 w, u32 h, const u8* src,
                           u32 src_pitch) {
    if (after_blit_ && !serialize()) {
        return false;
    }
    if (!set_dst(dst)) {
        return false;
    }
    const u64 bpp = bytes_per_pixel(dst.format);
    const u64 row_bytes = u64{w} * bpp;
    const u32 line_dwords = static_cast<u32>((row_bytes + 3) / 4);
    const u32 sifc_w = static_cast<u32>(static_cast<u64>(line_dwords) * 4 / bpp);
    const u32 clip[] = {x, y, w, h};
    const u32 bitmap[] = {0, format_code(dst.format)};
    const u32 sifc[] = {sifc_w, h, 0, 1, 0, 1, 0, x, 0, y};
    if (!push_.methods(kMethodClipX, clip, 4) || !push_.methods(kMethodSifcBitmapEnable, bitmap, 2) ||
        !push_.methods(kMethodSifcWidth, sifc, 10)) {
        return false;
    }
    u32 chunk[PushBuffer::kMaxChunkWords];
    for (u32 row = 0; row < h; ++row) {
        const u8* at = src + u64{row} * src_pitch;
        for (u32 done = 0; done < line_dwords;) {
            const u32 left = line_dwords - done;
            const u32 count = left < PushBuffer::kMaxChunkWords ? left : PushBuffer::kMaxChunkWords;
            for (u32 i = 0; i < count; ++i) {
                u32 word = 0;
                for (u32 byte = 0; byte < 4; ++byte) {
                    const u64 index = (u64{done + i} * 4) + byte;
                    if (index < row_bytes) {
                        word |= u32{at[index]} << (8 * byte);
                    }
                }
                chunk[i] = word;
            }
            if (!push_.data(kMethodSifcData, chunk, count)) {
                return false;
            }
            done += count;
        }
    }
    after_blit_ = false;
    return true;
}

bool G80Accel::emit_scaled(const Target& src, const Target& dst, const Box& box, i64 left,
                           i64 top, i64 right, i64 bottom, ScaleConvention convention) {
    const u32 first_x = static_cast<u32>(left - box.x);
    const u32 first_y = static_cast<u32>(top - box.y);
    const ScalePlan x_plan = plan_scaled_blit(
        convention, src.width, box.w, first_x, static_cast<u32>(right - left + 1));
    const ScalePlan y_plan = plan_scaled_blit(
        convention, src.height, box.h, first_y, static_cast<u32>(bottom - top + 1));
    if (!x_plan.valid || !y_plan.valid) {
        return false;
    }
    if (!serialize() || !set_src(src) || !set_dst(dst) ||
        !push_.method(kMethodBlitControl,
                      convention == ScaleConvention::Corner ? kBlitControlOriginCorner : 0)) {
        return false;
    }
    for (u32 xi = 0; xi < x_plan.count; ++xi) {
        for (u32 yi = 0; yi < y_plan.count; ++yi) {
            const ScaleTile& xt = x_plan.tiles[xi];
            const ScaleTile& yt = y_plan.tiles[yi];
            const u32 tx = static_cast<u32>(box.x + static_cast<i64>(xt.first));
            const u32 ty = static_cast<u32>(box.y + static_cast<i64>(yt.first));
            if (!emit_blit_block(tx, ty, xt.count, yt.count, xt.src, yt.src, xt.du, yt.du)) {
                return false;
            }
        }
    }
    return true;
}

void G80Accel::clear_scratch(u8 value) {
    volatile u8* vram = page_cpu_ + kScratchOffset;
    for (u32 i = 0; i < kSelfTestBytes; ++i) {
        g_self_test[i] = value;
        vram[i] = value;
    }
}

void G80Accel::scratch_to_gpu() {
    volatile u8* vram = page_cpu_ + kScratchOffset;
    for (u32 i = 0; i < kSelfTestBytes; ++i) {
        vram[i] = g_self_test[i];
    }
}

bool G80Accel::submit() {
    const u64 value = fence();
    if (value == 0) {
        return false;
    }
    wait(value);
    return !failed_;
}

// Reads through the write-combined mapping are slow, so only the rows of
// the surface the operation wrote are compared, a word at a time where the
// address allows. The machine is little-endian: byte i of a word read is
// the byte at offset i.
bool G80Accel::scratch_matches(const char* feature, const Surface& written) {
    const u64 row_bytes = u64{written.width} * bytes_per_pixel(written.format);
    if (written.height != 0 &&
        u64{written.offset} + u64{written.height - 1} * written.pitch + row_bytes >
            kSelfTestBytes) {
        return false;
    }
    const volatile u8* vram = page_cpu_ + kScratchOffset;
    for (u32 y = 0; y < written.height; ++y) {
        u32 at = written.offset + y * written.pitch;
        const u32 end = at + static_cast<u32>(row_bytes);
        while (at < end) {
            if ((at & 3) == 0 && end - at >= 4) {
                const u32 actual = *reinterpret_cast<const volatile u32*>(vram + at);
                ++scratch_reads_;
                const u32 expected = u32{g_self_test[at]} | (u32{g_self_test[at + 1]} << 8) |
                                     (u32{g_self_test[at + 2]} << 16) |
                                     (u32{g_self_test[at + 3]} << 24);
                if (actual != expected) {
                    for (u32 i = 0; i < 4; ++i) {
                        const u8 want = static_cast<u8>(expected >> (8 * i));
                        const u8 got = static_cast<u8>(actual >> (8 * i));
                        if (want != got) {
                            log_mismatch(feature, at + i, want, got);
                            return false;
                        }
                    }
                }
                at += 4;
                continue;
            }
            const u8 actual = vram[at];
            ++scratch_reads_;
            if (actual != g_self_test[at]) {
                log_mismatch(feature, at, g_self_test[at], actual);
                return false;
            }
            ++at;
        }
    }
    return true;
}

void G80Accel::log_mismatch(const char* feature, u32 offset, u8 expected, u8 actual) {
    LogLine line;
    line.text("g80: ").text(feature).text(" differs at ").hex(offset);
    line.text(" expected ").hex(expected).text(" got ").hex(actual);
    line.send();
}

bool G80Accel::test_fill() {
    const SurfaceFormat formats[] = {SurfaceFormat::Lut8, SurfaceFormat::Rgb16,
                                     SurfaceFormat::Argb32, SurfaceFormat::Bgrx32,
                                     SurfaceFormat::Rgbx32};
    const u32 values[] = {0x5a, 0xa5, 0x5a5a, 0xdeadbeef, 0x5a5a5a5a};
    struct RectCase {
        u32 x, y, w, h;
    };
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();

    for (SurfaceFormat format : formats) {
        constexpr u32 kWidth = 37;
        constexpr u32 kHeight = 23;
        const u32 pitch = static_cast<u32>(
            align_up(u64{kWidth} * bytes_per_pixel(format), caps_.pitch_align));
        const Surface surface{0, pitch, kWidth, kHeight, format};
        const Target target{page_linear_ + kScratchOffset, pitch, kWidth, kHeight, format};
        const RectCase cases[] = {{0, 0, 1, 1},
                                  {1, 2, kWidth - 3, kHeight - 5},
                                  {kWidth - 1, kHeight - 1, 1, 1}};
        for (u32 value : values) {
            for (const RectCase& c : cases) {
                clear_scratch(0x5a);
                if (!reference.fill(reference.ctx, surface, c.x, c.y, c.w, c.h, value)) {
                    return false;
                }
                if (!emit_fill(target, c.x, c.y, c.w, c.h, value)) {
                    if (!push_.ok()) {
                        fail(push_.fault());
                    }
                    return false;
                }
                if (!submit() || !scratch_matches("fill", surface)) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool G80Accel::test_copy() {
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();
    auto run = [&](const Surface& src, u32 sx, u32 sy, const Surface& dst, u32 dx, u32 dy,
                   u32 w, u32 h) {
        scratch_to_gpu();
        if (!reference.copy(reference.ctx, src, sx, sy, dst, dx, dy, w, h)) {
            return false;
        }
        const Target from{page_linear_ + kScratchOffset + src.offset, src.pitch, src.width,
                          src.height, src.format};
        const Target to{page_linear_ + kScratchOffset + dst.offset, dst.pitch, dst.width,
                        dst.height, dst.format};
        if (!emit_copy(from, sx, sy, to, dx, dy, w, h)) {
            if (!push_.ok()) {
                fail(push_.fault());
            }
            return false;
        }
        return submit() && scratch_matches("copy", dst);
    };

    {
        constexpr u32 kSize = 256;
        constexpr u32 kPitch = 512;
        clear_scratch(0x5a);
        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                store_pixel(SurfaceFormat::Rgb16, g_self_test + y * kPitch + x * 2,
                            y * kSize + x);
            }
        }
        const Surface src{0, kPitch, kSize, kSize, SurfaceFormat::Rgb16};
        const Surface dst{0x20000, kPitch, kSize, kSize, SurfaceFormat::Rgb16};
        if (!run(src, 0, 0, dst, 0, 0, kSize, kSize)) {
            return false;
        }
    }
    {
        constexpr u32 kSize = 256;
        constexpr u32 kPitch = 256;
        clear_scratch(0x5a);
        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                g_self_test[y * kPitch + x] = static_cast<u8>(x);
            }
        }
        const Surface src{0, kPitch, kSize, kSize, SurfaceFormat::Lut8};
        const Surface dst{0x10000, kPitch, kSize, kSize, SurfaceFormat::Lut8};
        if (!run(src, 0, 0, dst, 0, 0, kSize, kSize)) {
            return false;
        }
    }
    {
        constexpr u32 kSize = 128;
        constexpr u32 kPitch = 512;
        u32 state = 0x12345678u;
        clear_scratch(0x5a);
        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                state = state * 1664525u + 1013904223u;
                store_pixel(SurfaceFormat::Argb32, g_self_test + y * kPitch + x * 4, state);
            }
        }
        const Surface src{0, kPitch, kSize, kSize, SurfaceFormat::Argb32};
        const Surface dst{0x10000, kPitch, kSize, kSize, SurfaceFormat::Argb32};
        if (!run(src, 0, 0, dst, 0, 0, kSize, kSize)) {
            return false;
        }
    }

    const SurfaceFormat formats[] = {SurfaceFormat::Lut8, SurfaceFormat::Rgb16,
                                     SurfaceFormat::Argb32, SurfaceFormat::Bgrx32,
                                     SurfaceFormat::Rgbx32};
    for (SurfaceFormat format : formats) {
        constexpr u32 kWidth = 37;
        constexpr u32 kHeight = 19;
        const u32 pitch = static_cast<u32>(
            align_up(u64{kWidth} * bytes_per_pixel(format), caps_.pitch_align));
        clear_scratch(0x5a);
        for (u32 y = 0; y < kHeight; ++y) {
            for (u32 x = 0; x < kWidth; ++x) {
                store_pixel(format, g_self_test + y * pitch + x * bytes_per_pixel(format),
                            0x30000u + x * 31 + y * 17);
            }
        }
        const Surface src{0, pitch, kWidth, kHeight, format};
        const Surface dst{0x40000, pitch, kWidth, kHeight, format};
        if (!run(src, 1, 2, dst, 3, 1, kWidth - 5, kHeight - 4)) {
            return false;
        }
    }
    return true;
}

bool G80Accel::test_overlap() {
    struct Shift {
        u32 sx, sy, dx, dy, w, h;
    };
    const Shift shifts[] = {
        {0, 0, 1, 0, 63, 48},   {1, 0, 0, 0, 63, 48},   {0, 0, 0, 1, 64, 47},
        {0, 1, 0, 0, 64, 47},   {0, 0, 1, 1, 63, 47},   {1, 1, 0, 0, 63, 47},
        {0, 1, 1, 0, 63, 47},   {1, 0, 0, 1, 63, 47},   {0, 0, 3, 2, 61, 46},
        {5, 1, 0, 0, 59, 47},
    };
    constexpr u32 kOffset = 0x40000;
    constexpr u32 kPitch = 256;
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 48;
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();
    const Surface surface{kOffset, kPitch, kWidth, kHeight, SurfaceFormat::Argb32};
    const Target target{page_linear_ + kScratchOffset + kOffset, kPitch, kWidth, kHeight,
                        SurfaceFormat::Argb32};

    for (const Shift& shift : shifts) {
        clear_scratch(0x5a);
        for (u32 y = 0; y < kHeight; ++y) {
            for (u32 x = 0; x < kWidth; ++x) {
                store_pixel(SurfaceFormat::Argb32,
                            g_self_test + kOffset + y * kPitch + x * 4,
                            0x11000000u + y * kWidth + x);
            }
        }
        scratch_to_gpu();
        if (!reference.copy(reference.ctx, surface, shift.sx, shift.sy, surface, shift.dx,
                            shift.dy, shift.w, shift.h)) {
            return false;
        }
        if (!emit_blit(target, target, shift.dx, shift.dy, shift.w, shift.h,
                       static_cast<i64>(shift.sx) * (i64{1} << 20),
                       static_cast<i64>(shift.sy) * (i64{1} << 20), 1u << 20, 1u << 20)) {
            if (!push_.ok()) {
                fail(push_.fault());
            }
            return false;
        }
        if (!submit()) {
            return false;
        }
        if (!scratch_matches("copy overlap", surface)) {
            return false;
        }
    }
    return true;
}

bool G80Accel::test_upload() {
    const SurfaceFormat formats[] = {SurfaceFormat::Lut8, SurfaceFormat::Rgb16,
                                     SurfaceFormat::Argb32, SurfaceFormat::Bgrx32,
                                     SurfaceFormat::Rgbx32};
    constexpr u32 kWidth = 47;
    constexpr u32 kHeight = 13;
    constexpr u32 kSourcePitch = 41;
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();

    for (SurfaceFormat format : formats) {
        const u32 pitch = static_cast<u32>(
            align_up(u64{kWidth} * bytes_per_pixel(format), caps_.pitch_align));
        const Surface surface{0x40000, pitch, kWidth, kHeight, format};
        const Target target{page_linear_ + kScratchOffset + 0x40000, pitch, kWidth, kHeight,
                            format};
        u8 source[kSourcePitch * 3] = {};
        for (u32 i = 0; i < sizeof source; ++i) {
            source[i] = static_cast<u8>(i * 7 + 3);
        }
        for (u32 w = 1; w <= 9; ++w) {
            clear_scratch(0x5a);
            if (!reference.upload(reference.ctx, surface, 2, 1, w, 3, source, kSourcePitch)) {
                return false;
            }
            if (!emit_upload(target, 2, 1, w, 3, source, kSourcePitch)) {
                if (!push_.ok()) {
                    fail(push_.fault());
                }
                return false;
            }
            if (!submit() || !scratch_matches("upload", surface)) {
                return false;
            }
        }
    }
    return true;
}

bool G80Accel::test_alignment(u32 align) {
    constexpr u32 kWidth = 32;
    constexpr u32 kHeight = 16;
    const u32 pitch = align * 3;
    const u32 src_offset = align;
    const u32 dst_offset = 0x40000 + align;
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();
    const Surface src{src_offset, pitch, kWidth, kHeight, SurfaceFormat::Argb32};
    const Surface dst{dst_offset, pitch, kWidth, kHeight, SurfaceFormat::Argb32};

    clear_scratch(0x5a);
    for (u32 y = 0; y < kHeight; ++y) {
        for (u32 x = 0; x < kWidth; ++x) {
            store_pixel(SurfaceFormat::Argb32,
                        g_self_test + src_offset + y * pitch + x * 4,
                        0x44000000u + y * kWidth + x);
        }
    }
    scratch_to_gpu();
    if (!reference.copy(reference.ctx, src, 1, 2, dst, 3, 1, 27, 12)) {
        return false;
    }
    const Target from{page_linear_ + kScratchOffset + src_offset, pitch, kWidth, kHeight,
                      SurfaceFormat::Argb32};
    const Target to{page_linear_ + kScratchOffset + dst_offset, pitch, kWidth, kHeight,
                    SurfaceFormat::Argb32};
    if (!emit_copy(from, 1, 2, to, 3, 1, 27, 12)) {
        if (!push_.ok()) {
            fail(push_.fault());
        }
        return false;
    }
    return submit() && scratch_matches("alignment", dst);
}

bool G80Accel::test_scaled(ScaleConvention convention) {
    struct Ratio {
        u32 source;
        u32 box;
    };
    const Ratio ratios[] = {{3, 7}, {7, 3}, {5, 13}, {13, 5}, {1, 9}, {640, 1913}};
    CpuAccel cpu{g_self_test, kSelfTestBytes};
    Accel2D reference = cpu.accel();

    for (const Ratio& ratio : ratios) {
        {
            const u32 src_pitch =
                static_cast<u32>(align_up(u64{ratio.source} * 4, caps_.pitch_align));
            const u32 dst_pitch = static_cast<u32>(align_up(u64{ratio.box} * 4, caps_.pitch_align));
            const Surface src{0, src_pitch, ratio.source, 1, SurfaceFormat::Argb32};
            const Surface dst{0x40000, dst_pitch, ratio.box, 1, SurfaceFormat::Argb32};
            clear_scratch(0x5a);
            for (u32 x = 0; x < ratio.source; ++x) {
                store_pixel(SurfaceFormat::Argb32, g_self_test + x * 4,
                            0x22000000u + x * 37 + ratio.source);
            }
            scratch_to_gpu();
            const Box box{0, 0, ratio.box, 1};
            const Rect clip{0, 0, static_cast<i32>(ratio.box) - 1, 0};
            if (!reference.scaled_copy(reference.ctx, src, dst, box, clip, nullptr)) {
                return false;
            }
            const Target from{page_linear_ + kScratchOffset, src_pitch, ratio.source, 1,
                              SurfaceFormat::Argb32};
            const Target to{page_linear_ + kScratchOffset + 0x40000, dst_pitch, ratio.box, 1,
                            SurfaceFormat::Argb32};
            if (!emit_scaled(from, to, box, 0, 0, static_cast<i64>(ratio.box) - 1, 0,
                             convention)) {
                if (!push_.ok()) {
                    fail(push_.fault());
                }
                return false;
            }
            if (!submit() || !scratch_matches("scaled", dst)) {
                return false;
            }
        }
        {
            // A tall box may not fit the scratch at a wide pitch. The clip
            // then keeps the rows that fit, which still span several tiles.
            const u32 pitch = caps_.pitch_align;
            const u32 room = (kSelfTestBytes - 0x40000) / pitch;
            const u32 rows = ratio.box < room ? ratio.box : room;
            const Surface src{0, pitch, 1, ratio.source, SurfaceFormat::Argb32};
            const Surface dst{0x40000, pitch, 1, rows, SurfaceFormat::Argb32};
            clear_scratch(0x5a);
            for (u32 y = 0; y < ratio.source; ++y) {
                store_pixel(SurfaceFormat::Argb32, g_self_test + y * pitch,
                            0x33000000u + y * 53 + ratio.source);
            }
            scratch_to_gpu();
            const Box box{0, 0, 1, ratio.box};
            const Rect clip{0, 0, 0, static_cast<i32>(rows) - 1};
            if (!reference.scaled_copy(reference.ctx, src, dst, box, clip, nullptr)) {
                return false;
            }
            const Target from{page_linear_ + kScratchOffset, pitch, 1, ratio.source,
                              SurfaceFormat::Argb32};
            const Target to{page_linear_ + kScratchOffset + 0x40000, pitch, 1, rows,
                            SurfaceFormat::Argb32};
            if (!emit_scaled(from, to, box, 0, 0, 0, static_cast<i64>(rows) - 1, convention)) {
                if (!push_.ok()) {
                    fail(push_.fault());
                }
                return false;
            }
            if (!submit() || !scratch_matches("scaled", dst)) {
                return false;
            }
        }
    }
    return true;
}

// Fills the ring with NOPs until writing goes back to its start, then
// waits for a fence behind the jump, so a ring that cannot wrap fails here
// and not in the middle of drawing.
bool G80Accel::test_wrap() {
    static constexpr u32 kZeros[PushBuffer::kMaxChunkWords] = {};
    const u32 before = push_.wraps();
    const u32 limit = PushBuffer::kCapacity / PushBuffer::kMaxChunkWords + 2;
    for (u32 blocks = 0; push_.wraps() == before; ++blocks) {
        if (blocks > limit || !push_.data(kMethodNop, kZeros, PushBuffer::kMaxChunkWords)) {
            fail(push_.fault() == nullptr ? "ring wrap" : push_.fault());
            return false;
        }
    }
    return submit();
}

bool G80Accel::set_convention(ScaleConvention convention) {
    if (!push_.method(kMethodBlitControl,
                      convention == ScaleConvention::Corner ? kBlitControlOriginCorner : 0)) {
        fail(push_.fault() == nullptr ? "queue" : push_.fault());
        return false;
    }
    return submit();
}

void G80Accel::self_test() {
    if (!initialized_ || failed_) {
        return;
    }
    caps_ = AccelCaps{true, false, 64, 64};
    features_ = kFill | kCopy | kUpload | kScaled;
    overlap_ok_ = true;
    convention_ = ScaleConvention::Center;
    after_blit_ = false;
    scratch_reads_ = 0;

    if (!test_wrap()) {
        return;
    }
    // The alignment comes first: every other test lays its surfaces out with
    // it, and on hardware that needs 256 they would fail at 64.
    if (!test_alignment(caps_.offset_align)) {
        if (failed_) {
            return;
        }
        caps_.pitch_align = 256;
        caps_.offset_align = 256;
        if (!test_alignment(caps_.offset_align)) {
            features_ &= ~kCopy;
        }
    }
    if (failed_) {
        return;
    }
    if (!test_fill()) {
        features_ &= ~kFill;
    }
    if (failed_) {
        return;
    }
    if ((features_ & kCopy) != 0 && !test_copy()) {
        features_ &= ~kCopy;
    }
    if (failed_) {
        return;
    }
    overlap_ok_ = (features_ & kCopy) != 0 && test_overlap();
    if (failed_) {
        return;
    }
    if (!test_upload()) {
        features_ &= ~kUpload;
    }
    if (failed_) {
        return;
    }
    if ((features_ & kCopy) == 0) {
        features_ &= ~kScaled;
    } else if (!test_scaled(ScaleConvention::Center)) {
        if (failed_) {
            return;
        }
        if (test_scaled(ScaleConvention::Corner)) {
            convention_ = ScaleConvention::Corner;
        } else {
            features_ &= ~kScaled;
        }
    }
    if (failed_) {
        return;
    }
    // A failed CORNER test leaves BLIT_CONTROL at CORNER. Every blit after
    // the self-test runs with the convention kept.
    set_convention(convention_);
}

}
