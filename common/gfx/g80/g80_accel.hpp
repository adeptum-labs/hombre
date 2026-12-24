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

#include "../../libs/accel2d.hpp"
#include "g80_bus.hpp"
#include "g80_pushbuf.hpp"
#include "g80_scale.hpp"

// The 2D engine of a G84 over the bus it was given. init brings the channel
// up, self_test compares each operation with the CPU over a scratch area and
// turns off what differs, and accel hands the operations to the rest of the
// graphics code. A wait that times out or an error register that shows an
// error turns the whole engine off until the machine is booted again.

namespace hombre::gfx::g80 {

class G80Accel {
public:
    G80Accel() = default;

    bool init(const G80Config& config);
    void self_test();
    Accel2D accel();

    bool failed() const { return failed_; }
    const char* failure() const { return failure_; }
    u64 completed() const { return completed_; }
    bool overlap_ok() const { return overlap_ok_; }
    ScaleConvention convention() const { return convention_; }
    // Reads of video memory the self-test made to compare results.
    u64 scratch_reads() const { return scratch_reads_; }

private:
    enum Feature : u32 {
        kFill = 1u << 0,
        kCopy = 1u << 1,
        kUpload = 1u << 2,
        kScaled = 1u << 3,
    };

    struct Target {
        u64 linear;
        u32 pitch;
        u32 width;
        u32 height;
        SurfaceFormat format;
    };

    static bool fill_entry(void* ctx, const Surface& surface, u32 x, u32 y, u32 w, u32 h,
                           u32 value);
    static bool copy_entry(void* ctx, const Surface& src, u32 sx, u32 sy, const Surface& dst,
                           u32 dx, u32 dy, u32 w, u32 h);
    static bool scaled_copy_entry(void* ctx, const Surface& src, const Surface& dst, const Box& box,
                                  const Rect& clip, const u32* lut_xrgb);
    static bool upload_entry(void* ctx, const Surface& dst, u32 x, u32 y, u32 w, u32 h,
                             const u8* src, u32 src_pitch);
    static u64 fence_entry(void* ctx);
    static void wait_entry(void* ctx, u64 fence);

    bool fill(const Surface& surface, u32 x, u32 y, u32 w, u32 h, u32 value);
    bool copy(const Surface& src, u32 sx, u32 sy, const Surface& dst, u32 dx, u32 dy, u32 w,
              u32 h);
    bool scaled_copy(const Surface& src, const Surface& dst, const Box& box, const Rect& clip);
    bool upload(const Surface& dst, u32 x, u32 y, u32 w, u32 h, const u8* src, u32 src_pitch);
    u64 fence();
    void wait(u64 fence);

    bool enter();
    void leave();
    void fail(const char* reason);
    bool check_surface(const Surface& surface) const;
    bool check_rect(const Surface& surface, u32 x, u32 y, u32 w, u32 h) const;
    bool surface_overlaps(const Surface& a, const Surface& b) const;

    bool serialize();
    bool set_src(const Target& target);
    bool set_dst(const Target& target);
    bool emit_blit_block(u32 dx, u32 dy, u32 w, u32 h, i64 src_x, i64 src_y, u64 du_x, u64 du_y);
    bool emit_blit(const Target& src, const Target& dst, u32 dx, u32 dy, u32 w, u32 h, i64 src_x,
                   i64 src_y, u64 du_x, u64 du_y);
    bool emit_copy(const Target& src, u32 sx, u32 sy, const Target& dst, u32 dx, u32 dy, u32 w,
                   u32 h);
    bool emit_fill(const Target& dst, u32 x, u32 y, u32 w, u32 h, u32 value);
    bool emit_upload(const Target& dst, u32 x, u32 y, u32 w, u32 h, const u8* src, u32 src_pitch);
    bool emit_scaled(const Target& src, const Target& dst, const Box& box, i64 left, i64 top,
                     i64 right, i64 bottom, ScaleConvention convention);

    bool test_fill();
    bool test_copy();
    bool test_overlap();
    bool test_upload();
    bool test_alignment(u32 align);
    bool test_scaled(ScaleConvention convention);
    bool test_wrap();
    bool set_convention(ScaleConvention convention);
    bool clock_runs();
    bool submit();
    void clear_scratch(u8 value);
    void scratch_to_gpu();
    bool scratch_matches(const char* feature, const Surface& written);
    void log_mismatch(const char* feature, u32 offset, u8 expected, u8 actual);

    G80Bus bus_{};
    volatile u8* page_cpu_ = nullptr;
    u64 page_linear_ = 0;
    u64 surface_base_linear_ = 0;
    u64 surface_bytes_ = 0;
    u64 vram_dma_limit_ = 0;
    PushBuffer push_{};
    AccelCaps caps_{false, false, 64, 64};
    u32 features_ = 0xffffffffu;
    bool overlap_ok_ = true;
    ScaleConvention convention_ = ScaleConvention::Center;
    bool initialized_ = false;
    bool busy_ = false;
    bool failed_ = false;
    const char* failure_ = nullptr;
    bool after_blit_ = false;
    u64 seq_ = 0;
    u64 completed_ = 0;
    u64 scratch_reads_ = 0;
};

}
