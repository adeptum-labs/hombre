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

#include "gfx/g80/g80_bus.hpp"
#include "gfx/g80/g80_layout.hpp"
#include "gfx/g80/g80_regs.hpp"
#include "gfx/g80/g80_scale.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

// A G84 that exists only in host memory: a register file, a block of video
// memory, the FIFO's push buffer reader and a 2D engine that draws into the
// same bytes the tests compare. Knobs make it late, stuck, noisy or wrong.

namespace hombre::gfx::g80 {

class FakeG80 {
public:
    struct Write {
        u32 reg;
        u32 value;
    };

    struct Read {
        u32 offset;
        u32 lap;
    };

    enum class Overlap {
        Safe,
        Naive,
    };

    // Where the engine samples a scaled blit: as BLIT_CONTROL bit 0 says
    // (0 = CENTER, 1 = CORNER), with the bit's meaning swapped, or always
    // at the corner whatever the bit.
    enum class Origin {
        Control,
        Swapped,
        AlwaysCorner,
    };

    explicit FakeG80(u64 page_linear = 62 * kMib, u64 vram_bytes = 64 * kMib)
        : page_linear_(page_linear), vram_(static_cast<usize>(vram_bytes), 0),
          queued_(kCapacityWords, 0) {
        regs_[kPmcBoot0] = 0x08400000u;
        regs_[0x10020c] = static_cast<u32>((vram_bytes & ~0x3ffull) | ((vram_bytes >> 32) & 1));
        regs_[0x1700] = 0;
        regs_[0x1704] = 0;
        regs_[0x1708] = 0;
        for (u32 i = 0; i < 8; ++i) {
            regs_[0x1900 + 4 * i] = 0;
        }
        regs_[0x619f04] = 0;
    }

    G80Bus bus() {
        return G80Bus{this, &FakeG80::read, &FakeG80::write, &FakeG80::barrier, &FakeG80::clock};
    }

    u8* vram() { return vram_.data(); }
    volatile u8* page_cpu() { return vram_.data() + page_linear_; }
    u64 page_linear() const { return page_linear_; }
    u64 vram_bytes() const { return vram_.size(); }

    u32 reg(u32 offset) const {
        auto it = regs_.find(offset);
        return it == regs_.end() ? 0 : it->second;
    }

    void set_reg(u32 offset, u32 value) { regs_[offset] = value; }

    const std::vector<Write>& writes() const { return writes_; }
    const std::vector<Read>& reads() const { return reads_; }
    std::vector<Write> writes_to(u32 reg) const {
        std::vector<Write> out;
        for (const Write& write : writes_) {
            if (write.reg == reg) {
                out.push_back(write);
            }
        }
        return out;
    }

    bool preconditions_checked() const { return preconditions_checked_; }
    bool preconditions_ok() const { return preconditions_ok_; }
    const char* precondition_failure() const { return precondition_failure_; }
    bool word_read_after_overwrite() const { return word_read_after_overwrite_; }
    u32 overwrite_count() const { return overwrite_count_; }
    u32 jump_count() const { return jump_count_; }
    u32 ref() const { return ref_; }
    // REF as a warm reboot or a stray write leaves it.
    void set_ref(u32 value) { ref_ = value; }
    u32 blit_control() const { return blit_control_; }
    void set_clock(u64 us) { now_ = us; }
    u32 dma_get() const { return dma_get_; }
    u32 dma_put() const { return dma_put_; }
    u32 barriers() const { return barriers_; }
    u32 fill_operations() const { return fill_ops_; }
    u32 copy_operations() const { return copy_ops_; }
    u32 upload_operations() const { return upload_ops_; }
    u32 scale_operations() const { return scale_ops_; }

    u32 busy_reads = 1;
    bool stuck_flush = false;
    u32 execute_after_reads = 0;
    bool hang = false;
    bool dead = false;
    bool search_full = false;
    bool force_precondition_failure = false;
    Overlap overlap = Overlap::Safe;
    Origin origin = Origin::Control;
    u32 precision = 20;
    // Microseconds each read of the clock adds; 0 stops the clock.
    u64 clock_step = 10;
    // Alignment the engine needs of surface pitches and addresses, a power
    // of two. It drops the low bits of a value that is not aligned, so the
    // pixels land in the wrong place. 0 needs none.
    u32 pitch_align = 0;
    u32 address_align = 0;
    u32 corrupt_fill_at = 0;
    u32 corrupt_copy_at = 0;
    u32 corrupt_upload_at = 0;
    u32 corrupt_scale_at = 0;
    u32 fault_pgraph = 0;
    u32 fault_pfifo = 0;
    u32 fault_dma_state = 0;

private:
    static constexpr u32 kCapacityWords = kPushBufferBytes / 4;

    struct Dma {
        u64 base = 0;
        u64 limit = 0;
        bool valid = false;
    };

    static u32 read(void* ctx, u32 reg) { return static_cast<FakeG80*>(ctx)->read_reg(reg); }
    static void write(void* ctx, u32 reg, u32 value) {
        static_cast<FakeG80*>(ctx)->write_reg(reg, value);
    }
    static void barrier(void* ctx) { ++static_cast<FakeG80*>(ctx)->barriers_; }
    static u64 clock(void* ctx) {
        FakeG80& fake = *static_cast<FakeG80*>(ctx);
        fake.now_ += fake.clock_step;
        return fake.now_;
    }

    u32 read_reg(u32 reg) {
        if (dead) {
            return 0xffffffffu;
        }
        if (reg >= kPraminBase && reg < kPraminBase + kPraminBytes) {
            const u64 address = pramin_base() + (reg - kPraminBase);
            return vram_read32(address);
        }
        if (reg == kPfifoUserDmaGet) {
            deferred_read();
            return dma_get_;
        }
        if (reg == kPfifoUserRef) {
            deferred_read();
            return ref_;
        }
        if (reg == kPfifoFlush) {
            if (stuck_flush) {
                return kPfifoFlushBusy;
            }
            if (flush_busy_ > 0) {
                --flush_busy_;
                return kPfifoFlushBusy;
            }
            return 0;
        }
        if (reg == kPgraphIntr) {
            return reg_(reg) | fault_pgraph;
        }
        if (reg == kPfifoIntr) {
            return reg_(reg) | fault_pfifo;
        }
        if (reg == kPfifoCacheDmaState) {
            return reg_(reg) | fault_dma_state;
        }
        return reg_(reg);
    }

    void write_reg(u32 reg, u32 value) {
        writes_.push_back(Write{reg, value});
        if (dead) {
            return;
        }
        if (reg >= kPraminBase && reg < kPraminBase + kPraminBytes) {
            const u64 address = pramin_base() + (reg - kPraminBase);
            vram_write32(address, value);
            return;
        }
        if (reg == kPfifoFlush && value == kPfifoFlushTrigger) {
            flush_busy_ = busy_reads;
            return;
        }
        if (reg == kPgraphIntr || reg == kPfifoIntr || reg == kPgraphTrap) {
            regs_[reg] &= ~value;
            return;
        }
        if (reg == kPmcEnable) {
            if (value == kPmcEnableReset) {
                pmc_reset_ = true;
            } else if (pmc_reset_ &&
                       (value & ((1u << 8) | (1u << 12))) == ((1u << 8) | (1u << 12))) {
                pmc_ok_ = true;
            }
            regs_[reg] = value;
            return;
        }
        if (reg == kPfifoUserDmaPut) {
            if (!preconditions_checked_) {
                check_preconditions();
            }
            const u32 previous = dma_put_;
            dma_put_ = value;
            regs_[reg] = value;
            update_snapshot(previous / 4, value / 4);
            pending_ = true;
            reads_since_put_ = 0;
            if (execute_after_reads == 0) {
                execute();
            }
            return;
        }
        regs_[reg] = value;
    }

    u32 reg_(u32 offset) const {
        auto it = regs_.find(offset);
        return it == regs_.end() ? 0 : it->second;
    }

    u64 pramin_base() const { return u64{regs_.at(kPraminWindow) & 0xffffff} << 16; }

    u64 chan_base() const { return pramin_base(); }

    u32 vram_read32(u64 address) const {
        if (address + 4 > vram_.size()) {
            return 0xffffffffu;
        }
        u32 value = 0;
        std::memcpy(&value, vram_.data() + address, sizeof value);
        return value;
    }

    void vram_write32(u64 address, u32 value) {
        if (address + 4 > vram_.size()) {
            return;
        }
        std::memcpy(vram_.data() + address, &value, sizeof value);
    }

    u32 object_word(u32 object, u32 index) const {
        return vram_read32(chan_base() + object + index * 4);
    }

    u32 push_word(u32 index) const {
        return vram_read32(push_base_ + u64{index} * 4);
    }

    void update_snapshot(u32 old_put, u32 new_put) {
        if (push_base_ == 0) {
            return;
        }
        if (new_put >= old_put) {
            for (u32 word = old_put; word < new_put && word < kCapacityWords; ++word) {
                queued_[word] = push_word(word);
            }
        } else {
            for (u32 word = 0; word < new_put && word < kCapacityWords; ++word) {
                queued_[word] = push_word(word);
            }
            const u32 jump_word = old_put < kCapacityWords ? old_put : kCapacityWords - 1;
            queued_[jump_word] = push_word(jump_word);
        }
    }

    void deferred_read() {
        if (execute_after_reads == 0 || hang || !pending_) {
            return;
        }
        if (++reads_since_put_ >= execute_after_reads) {
            reads_since_put_ = 0;
            execute();
        }
    }

    void check_preconditions() {
        if (preconditions_checked_) {
            return;
        }
        preconditions_checked_ = true;
        const auto fail = [this](const char* reason) {
            precondition_failure_ = reason;
            preconditions_ok_ = false;
            return false;
        };
        if (force_precondition_failure) {
            fail("forced");
            return;
        }
        if (!pmc_ok_) {
            fail("pmc");
            return;
        }
        if (reg_(kPfifoCachePush0) != kPfifoCachePush0Access ||
            reg_(kPfifoCachePull0) != kPfifoCachePull0Access ||
            (reg_(kPfifoCacheDmaPush) & 1u) == 0 ||
            reg_(kPfifoCachePush1) != kPfifoCachePush1Value ||
            reg_(kPfifoCachePull1) != kPfifoCachePullEnginePgraph) {
            fail("cache");
            return;
        }
        const u32 chan_inst = reg_(kPfifoCacheChanInst);
        const u32 ctxctl_cur = reg_(kPgraphCtxctlCur);
        if ((ctxctl_cur & kPgraphCtxctlValid) == 0 || (ctxctl_cur & 0x7fffffffu) != chan_inst) {
            raise_pgraph(kPgraphIntrContextSwitch);
            fail("ctxctl");
            return;
        }
        if ((reg_(kPgraphFifoControl) & 1u) == 0) {
            fail("fifo");
            return;
        }
        const u32 ramht = reg_(kPfifoRamht);
        if ((ramht & 0x03fffff0u) != 0x800 || ((ramht >> 27) & 0x1f) != 3 ||
            (ramht & (1u << 26)) == 0) {
            fail("ramht");
            return;
        }
        const u32 object = reg_(kPfifoCacheDmaInstance) << 4;
        const u32 word0 = object_word(object, 0);
        const u32 object_class = word0 & 0xffff;
        if ((object_class != kDmaClassReadWrite && object_class != kDmaClassReadOnly) ||
            ((word0 >> 16) & 3) != kDmaTargetVram) {
            fail("push object");
            return;
        }
        push_base_ = object_word(object, 2) | (u64{object_word(object, 3) & 0xff} << 32);
        const u64 object_limit = object_word(object, 1) |
                                 (u64{(object_word(object, 3) >> 24) & 0xff} << 32);
        push_limit_ = reg_(kPfifoCacheDmaLimit);
        if (push_base_ + push_limit_ > object_limit) {
            fail("push limit");
            return;
        }
        preconditions_ok_ = true;
    }

    void execute() {
        if (dead || hang) {
            return;
        }
        if (!preconditions_checked_) {
            check_preconditions();
        }
        if (!preconditions_ok_ || !pending_) {
            return;
        }
        pending_ = false;
        stop_ = false;
        while (dma_get_ != dma_put_ && !stop_) {
            if (dma_get_ >= push_limit_) {
                pusher_error();
                return;
            }
            const u32 header = vram_read32(push_base_ + dma_get_);
            record_read();
            const u32 top = header & 0xe0000000u;
            if (top == 0x20000000u) {
                if ((header & 3u) != 0) {
                    pusher_error();
                    return;
                }
                const u32 target = header & 0x1ffffffcu;
                if (target >= kPushBufferBytes) {
                    pusher_error();
                    return;
                }
                dma_get_ = target;
                ++lap_;
                ++jump_count_;
                continue;
            }
            const bool repeating = top == 0x40000000u;
            if (!repeating && top != 0) {
                pusher_error();
                return;
            }
            const u32 count = (header >> 18) & 0x7ff;
            const u32 method = header & 0x1fff;
            if (count == 0) {
                pusher_error();
                return;
            }
            dma_get_ += 4;
            for (u32 i = 0; i < count && !stop_; ++i) {
                if (dma_get_ >= push_limit_) {
                    pusher_error();
                    return;
                }
                const u32 data = vram_read32(push_base_ + dma_get_);
                record_read();
                dma_get_ += 4;
                apply(repeating ? method : method + 4 * i, data);
            }
        }
    }

    void record_read() {
        const u32 word = dma_get_ / 4;
        reads_.push_back(Read{dma_get_, lap_});
        if (word < queued_.size() && push_word(word) != queued_[word]) {
            word_read_after_overwrite_ = true;
            ++overwrite_count_;
        }
    }

    void pusher_error() {
        regs_[kPfifoIntr] |= kPfifoIntrDmaPusher;
        regs_[kPfifoCacheDmaState] |= 4u << 29;
        stop_ = true;
    }

    void raise_pgraph(u32 bit) {
        regs_[kPgraphIntr] |= bit;
        stop_ = true;
    }

    void data_error() { raise_pgraph(kPgraphIntrDataError); }

    bool lookup(u32 handle, u32& object, u32& context) const {
        const u32 ramht = (reg_(kPfifoRamht) & 0x03fffff0u) << 4;
        const u64 base = chan_base() + ramht;
        const u32 first = ramht_slot(handle);
        const u32 tries = search_full ? kRamhtEntries : 1;
        for (u32 i = 0; i < tries; ++i) {
            const u32 slot = (first + i) & (kRamhtEntries - 1);
            const u32 word = vram_read32(base + u64{slot} * 8);
            if (word != handle) {
                continue;
            }
            context = vram_read32(base + u64{slot} * 8 + 4);
            object = (context & 0xfffff) << 4;
            return true;
        }
        return false;
    }

    void bind(u32 handle) {
        u32 object = 0;
        u32 context = 0;
        if (!lookup(handle, object, context)) {
            raise_pgraph(kPgraphIntrIllegalMethod);
            return;
        }
        const u32 engine = context >> 20;
        const u32 word0 = object_word(object, 0);
        if (engine != 1 || (word0 & 0xffff) != kClass2D) {
            raise_pgraph(kPgraphIntrIllegalClass);
            return;
        }
        bound_ = object;
    }

    void bind_dma(u32 slot, u32 handle) {
        u32 object = 0;
        u32 context = 0;
        if (slot >= 4 || !lookup(handle, object, context)) {
            raise_pgraph(kPgraphIntrIllegalClass);
            return;
        }
        const u32 word0 = object_word(object, 0);
        const u32 object_class = word0 & 0xffff;
        if ((object_class != kDmaClassReadWrite && object_class != kDmaClassReadOnly) ||
            ((word0 >> 16) & 3) != kDmaTargetVram) {
            raise_pgraph(kPgraphIntrIllegalClass);
            return;
        }
        Dma& dma = dma_[slot];
        dma.base = object_word(object, 2) | (u64{object_word(object, 3) & 0xff} << 32);
        dma.limit = object_word(object, 1) |
                    (u64{(object_word(object, 3) >> 24) & 0xff} << 32);
        dma.valid = true;
    }

    static u64 aligned(u64 value, u32 align) {
        return align > 1 ? value & ~u64{align - 1} : value;
    }

    u64 src_address() const {
        return aligned((u64{src_address_high_} << 32) | src_address_low_, address_align);
    }
    u64 dst_address() const {
        return aligned((u64{dst_address_high_} << 32) | dst_address_low_, address_align);
    }
    u64 src_pitch() const { return aligned(src_pitch_, pitch_align); }
    u64 dst_pitch() const { return aligned(dst_pitch_, pitch_align); }

    static u32 format_bytes(u32 format) {
        switch (format) {
        case kFormatR8Unorm:
            return 1;
        case kFormatB5g6r5Unorm:
            return 2;
        case kFormatBgra8Unorm:
        case 0xe6:
        case 0xf9:
            return 4;
        default:
            return 0;
        }
    }

    bool write_pixel(u64 address, u32 value, u32 bytes) {
        if (address + bytes > vram_.size()) {
            data_error();
            return false;
        }
        for (u32 i = 0; i < bytes; ++i) {
            vram_[address + i] = static_cast<u8>(value >> (8 * i));
        }
        return true;
    }

    u32 read_pixel(u64 address, u32 bytes) const {
        u32 value = 0;
        if (address + bytes > vram_.size()) {
            return 0;
        }
        for (u32 i = 0; i < bytes; ++i) {
            value |= u32{vram_[address + i]} << (8 * i);
        }
        return value;
    }

    void corrupt(u64 address) {
        if (address < vram_.size()) {
            vram_[address] ^= 0xff;
        }
    }

    void fill() {
        if (!dma_[1].valid) {
            data_error();
            return;
        }
        const u32 bytes = format_bytes(dst_format_);
        if (bytes == 0 || draw_color_format_ != dst_format_ ||
            draw_shape_ != kMethodDrawShapeRectangles) {
            data_error();
            return;
        }
        const u32 x0 = point_[0];
        const u32 y0 = point_[1];
        const u32 x1 = point_[2];
        const u32 y1 = point_[3];
        if (x1 > dst_width_ || y1 > dst_height_ || x0 > x1 || y0 > y1) {
            data_error();
            return;
        }
        u32 left = x0;
        u32 top = y0;
        u32 right = x1;
        u32 bottom = y1;
        if (clip_enable_) {
            left = std::max(left, clip_x_);
            top = std::max(top, clip_y_);
            right = static_cast<u32>(std::min<u64>(right, u64{clip_x_} + clip_w_));
            bottom = static_cast<u32>(std::min<u64>(bottom, u64{clip_y_} + clip_h_));
        }
        u64 first = 0;
        bool wrote = false;
        for (u32 y = top; y < bottom; ++y) {
            for (u32 x = left; x < right; ++x) {
                const u64 address = dma_[1].base + dst_address() + u64{y} * dst_pitch() +
                                    u64{x} * bytes;
                if (address + bytes - 1 > dma_[1].limit) {
                    data_error();
                    return;
                }
                if (!write_pixel(address, draw_color_, bytes)) {
                    return;
                }
                if (!wrote) {
                    first = address;
                    wrote = true;
                }
            }
        }
        ++fill_ops_;
        if (wrote && corrupt_fill_at != 0 && fill_ops_ == corrupt_fill_at) {
            corrupt(first);
        }
    }

    struct Sample {
        i64 x;
        i64 y;
    };

    Sample sample(u32 x, u32 y) const {
        const i64 du_x = (u64{du_x_int_} << 32) | du_x_fract_;
        const i64 du_y = (u64{du_y_int_} << 32) | du_y_fract_;
        const i64 start_x =
            (static_cast<i64>(static_cast<i32>(src_x_int_)) * (i64{1} << 32)) | src_x_fract_;
        const i64 start_y =
            (static_cast<i64>(static_cast<i32>(src_y_int_)) * (i64{1} << 32)) | src_y_fract_;
        const i64 step_x = truncate(du_x);
        const i64 step_y = truncate(du_y);
        const i64 kx = static_cast<i64>(x - dst_x_);
        const i64 ky = static_cast<i64>(y - dst_y_);
        bool corner = (blit_control_ & kBlitControlOriginCorner) != 0;
        if (origin == Origin::Swapped) {
            corner = !corner;
        } else if (origin == Origin::AlwaysCorner) {
            corner = true;
        }
        const i64 half_x = corner ? 0 : step_x / 2;
        const i64 half_y = corner ? 0 : step_y / 2;
        const i64 sx = truncate(start_x) + kx * step_x + half_x;
        const i64 sy = truncate(start_y) + ky * step_y + half_y;
        return Sample{sx >> 32, sy >> 32};
    }

    i64 truncate(i64 value) const {
        if (precision >= 32) {
            return value;
        }
        const u32 shift = 32 - precision;
        const i64 mask = (i64{1} << shift) - 1;
        return value & ~mask;
    }

    void blit() {
        if (!dma_[1].valid || !dma_[2].valid) {
            data_error();
            return;
        }
        const u32 src_bytes = format_bytes(src_format_);
        const u32 dst_bytes = format_bytes(dst_format_);
        if (src_bytes == 0 || dst_bytes == 0 || src_format_ != dst_format_) {
            data_error();
            return;
        }
        if (u64{dst_x_} + dst_w_ > dst_width_ || u64{dst_y_} + dst_h_ > dst_height_) {
            data_error();
            return;
        }
        u32 left = dst_x_;
        u32 top = dst_y_;
        u64 right = u64{dst_x_} + dst_w_;
        u64 bottom = u64{dst_y_} + dst_h_;
        if (clip_enable_) {
            left = std::max(left, clip_x_);
            top = std::max(top, clip_y_);
            right = std::min<u64>(right, u64{clip_x_} + clip_w_);
            bottom = std::min<u64>(bottom, u64{clip_y_} + clip_h_);
        }
        const bool safe = overlap == Overlap::Safe && safe_overlap_ != 0;
        const bool identity = du_x_fract_ == 0 && du_x_int_ == 1 && du_y_fract_ == 0 &&
                              du_y_int_ == 1;
        std::vector<u32> pixels;
        if (safe) {
            pixels.resize(static_cast<usize>(dst_w_) * dst_h_);
        }
        u64 first = 0;
        bool wrote = false;
        for (u64 y = top; y < bottom; ++y) {
            for (u64 x = left; x < right; ++x) {
                const Sample at = sample(static_cast<u32>(x), static_cast<u32>(y));
                i64 sx = at.x;
                i64 sy = at.y;
                if (sx < 0) {
                    sx = 0;
                }
                if (sy < 0) {
                    sy = 0;
                }
                if (src_width_ == 0 || src_height_ == 0) {
                    data_error();
                    return;
                }
                if (sx >= src_width_) {
                    sx = src_width_ - 1;
                }
                if (sy >= src_height_) {
                    sy = src_height_ - 1;
                }
                const u64 src_at = dma_[2].base + src_address() + static_cast<u64>(sy) * src_pitch() +
                                   static_cast<u64>(sx) * src_bytes;
                if (src_at + src_bytes - 1 > dma_[2].limit) {
                    data_error();
                    return;
                }
                const u32 value = read_pixel(src_at, src_bytes);
                const u64 dst_at = dma_[1].base + dst_address() +
                                   y * dst_pitch() + x * dst_bytes;
                if (dst_at + dst_bytes - 1 > dma_[1].limit) {
                    data_error();
                    return;
                }
                if (safe) {
                    pixels[static_cast<usize>((y - dst_y_) * dst_w_ + (x - dst_x_))] = value;
                } else {
                    if (!write_pixel(dst_at, value, dst_bytes)) {
                        return;
                    }
                    if (!wrote) {
                        first = dst_at;
                        wrote = true;
                    }
                }
            }
        }
        if (safe) {
            for (u64 y = top; y < bottom; ++y) {
                for (u64 x = left; x < right; ++x) {
                    const u32 value =
                        pixels[static_cast<usize>((y - dst_y_) * dst_w_ + (x - dst_x_))];
                    const u64 dst_at = dma_[1].base + dst_address() +
                                       y * dst_pitch() + x * dst_bytes;
                    if (!write_pixel(dst_at, value, dst_bytes)) {
                        return;
                    }
                    if (!wrote) {
                        first = dst_at;
                        wrote = true;
                    }
                }
            }
        }
        if (identity) {
            ++copy_ops_;
            if (wrote && corrupt_copy_at != 0 && copy_ops_ == corrupt_copy_at) {
                corrupt(first);
            }
        } else {
            ++scale_ops_;
            if (wrote && corrupt_scale_at != 0 && scale_ops_ == corrupt_scale_at) {
                corrupt(first);
            }
        }
    }

    void sifc_begin() {
        const u32 bytes = format_bytes(sifc_format_);
        if (bytes == 0 || sifc_bitmap_enable_ != 0 || sifc_dx_du_fract_ != 0 ||
            sifc_dx_du_int_ != 1 || sifc_dy_dv_fract_ != 0 || sifc_dy_dv_int_ != 1) {
            data_error();
            return;
        }
        sifc_active_ = true;
        sifc_word_ = 0;
        ++upload_ops_;
        sifc_corrupt_pending_ = corrupt_upload_at != 0 && upload_ops_ == corrupt_upload_at;
    }

    void sifc_data(u32 value) {
        if (!sifc_active_ || !dma_[1].valid) {
            data_error();
            return;
        }
        const u32 bytes = format_bytes(sifc_format_);
        const u64 line_bytes = u64{sifc_width_} * bytes;
        const u32 line_dwords = static_cast<u32>((line_bytes + 3) / 4);
        if (line_dwords == 0) {
            data_error();
            return;
        }
        const u32 row = sifc_word_ / line_dwords;
        const u32 column = sifc_word_ % line_dwords;
        if (row >= sifc_height_) {
            data_error();
            return;
        }
        const u32 per_word = 4 / bytes;
        for (u32 i = 0; i < per_word; ++i) {
            const u32 x = sifc_dst_x_ + column * per_word + i;
            const u32 y = sifc_dst_y_ + row;
            if (clip_enable_) {
                if (x < clip_x_ || x >= clip_x_ + clip_w_ || y < clip_y_ ||
                    y >= clip_y_ + clip_h_) {
                    continue;
                }
            }
            if (x >= dst_width_ || y >= dst_height_) {
                data_error();
                return;
            }
            const u64 address = dma_[1].base + dst_address() + u64{y} * dst_pitch() +
                                u64{x} * bytes;
            if (address + bytes - 1 > dma_[1].limit) {
                data_error();
                return;
            }
            if (!write_pixel(address, value >> (8 * bytes * i), bytes)) {
                return;
            }
            if (sifc_corrupt_pending_) {
                corrupt(address);
                sifc_corrupt_pending_ = false;
            }
        }
        ++sifc_word_;
    }

    void apply(u32 method, u32 value) {
        if (method == kMethodBind) {
            bind(value);
            return;
        }
        if (method >= kMethodDmaNotify && method <= kMethodDmaSrc + 4) {
            bind_dma((method - kMethodDmaNotify) / 4, value);
            return;
        }
        if (method == kMethodRefCount) {
            ref_ = value;
            return;
        }
        if (method == 0x100 || method == 0x104 || method == kMethodSerialize) {
            return;
        }
        if (bound_ == 0) {
            raise_pgraph(kPgraphIntrIllegalMethod);
            return;
        }
        switch (method) {
        case kMethodSetup260:
        case kMethodSetup58c:
            break;
        case kMethodDstFormat:
            dst_format_ = value;
            break;
        case kMethodDstLinear:
            break;
        case kMethodDstPitch:
            dst_pitch_ = value;
            break;
        case kMethodDstWidth:
            dst_width_ = value;
            break;
        case kMethodDstHeight:
            dst_height_ = value;
            break;
        case kMethodDstAddressHigh:
            dst_address_high_ = value;
            break;
        case kMethodDstAddressLow:
            dst_address_low_ = value;
            break;
        case kMethodSrcFormat:
            src_format_ = value;
            break;
        case kMethodSrcLinear:
            break;
        case kMethodSrcPitch:
            src_pitch_ = value;
            break;
        case kMethodSrcWidth:
            src_width_ = value;
            break;
        case kMethodSrcHeight:
            src_height_ = value;
            break;
        case kMethodSrcAddressHigh:
            src_address_high_ = value;
            break;
        case kMethodSrcAddressLow:
            src_address_low_ = value;
            break;
        case kMethodClipX:
            clip_x_ = value;
            break;
        case kMethodClipY:
            clip_y_ = value;
            break;
        case kMethodClipW:
            clip_w_ = value;
            break;
        case kMethodClipH:
            clip_h_ = value;
            break;
        case kMethodClipEnable:
            clip_enable_ = value != 0;
            break;
        case kMethodColorKeyEnable:
            color_key_enable_ = value;
            break;
        case kMethodOperation:
            operation_ = value;
            break;
        case kMethodDrawShape:
            draw_shape_ = value;
            break;
        case kMethodDrawColorFormat:
            draw_color_format_ = value;
            break;
        case kMethodDrawColor:
            draw_color_ = value;
            break;
        case kMethodDrawPointX0:
            point_[0] = value;
            break;
        case kMethodDrawPointY0:
            point_[1] = value;
            break;
        case kMethodDrawPointX1:
            point_[2] = value;
            break;
        case kMethodDrawPointY1:
            point_[3] = value;
            fill();
            break;
        case kMethodSifcBitmapEnable:
            sifc_bitmap_enable_ = value;
            break;
        case kMethodSifcFormat:
            sifc_format_ = value;
            break;
        case kMethodSifcWidth:
            sifc_width_ = value;
            break;
        case kMethodSifcHeight:
            sifc_height_ = value;
            break;
        case kMethodSifcDxDuFract:
            sifc_dx_du_fract_ = value;
            break;
        case kMethodSifcDxDuInt:
            sifc_dx_du_int_ = value;
            break;
        case kMethodSifcDyDvFract:
            sifc_dy_dv_fract_ = value;
            break;
        case kMethodSifcDyDvInt:
            sifc_dy_dv_int_ = value;
            break;
        case kMethodSifcDstXFract:
            break;
        case kMethodSifcDstXInt:
            sifc_dst_x_ = value;
            break;
        case kMethodSifcDstYFract:
            break;
        case kMethodSifcDstYInt:
            sifc_dst_y_ = value;
            sifc_begin();
            break;
        case kMethodSifcData:
            sifc_data(value);
            break;
        case kMethodSafeOverlap:
            safe_overlap_ = value;
            break;
        case kMethodBlitControl:
            blit_control_ = value;
            break;
        case kMethodBlitDstX:
            dst_x_ = value;
            break;
        case kMethodBlitDstY:
            dst_y_ = value;
            break;
        case kMethodBlitDstW:
            dst_w_ = value;
            break;
        case kMethodBlitDstH:
            dst_h_ = value;
            break;
        case kMethodBlitDuDxFract:
            du_x_fract_ = value;
            break;
        case kMethodBlitDuDxInt:
            du_x_int_ = value;
            break;
        case kMethodBlitDvDyFract:
            du_y_fract_ = value;
            break;
        case kMethodBlitDvDyInt:
            du_y_int_ = value;
            break;
        case kMethodBlitSrcXFract:
            src_x_fract_ = value;
            break;
        case kMethodBlitSrcXInt:
            src_x_int_ = value;
            break;
        case kMethodBlitSrcYFract:
            src_y_fract_ = value;
            break;
        case kMethodBlitSrcYInt:
            src_y_int_ = value;
            blit();
            break;
        default:
            raise_pgraph(kPgraphIntrIllegalMethod);
            break;
        }
    }

    u64 page_linear_;
    std::vector<u8> vram_;
    std::map<u32, u32> regs_;
    std::vector<Write> writes_;
    std::vector<Read> reads_;
    std::vector<u32> queued_;
    u64 now_ = 0;
    u32 barriers_ = 0;

    u32 flush_busy_ = 0;
    bool pmc_reset_ = false;
    bool pmc_ok_ = false;
    bool preconditions_checked_ = false;
    bool preconditions_ok_ = false;
    const char* precondition_failure_ = "";
    bool pending_ = false;
    bool stop_ = false;
    u32 reads_since_put_ = 0;
    u32 dma_get_ = 0;
    u32 dma_put_ = 0;
    u32 ref_ = 0;
    u64 push_base_ = 0;
    u64 push_limit_ = 0;
    u32 lap_ = 0;
    bool word_read_after_overwrite_ = false;
    u32 overwrite_count_ = 0;
    u32 jump_count_ = 0;

    u32 bound_ = 0;
    Dma dma_[4];
    u32 dst_format_ = 0;
    u32 dst_pitch_ = 0;
    u32 dst_width_ = 0;
    u32 dst_height_ = 0;
    u32 dst_address_high_ = 0;
    u32 dst_address_low_ = 0;
    u32 src_format_ = 0;
    u32 src_pitch_ = 0;
    u32 src_width_ = 0;
    u32 src_height_ = 0;
    u32 src_address_high_ = 0;
    u32 src_address_low_ = 0;
    u32 clip_x_ = 0;
    u32 clip_y_ = 0;
    u32 clip_w_ = 0;
    u32 clip_h_ = 0;
    bool clip_enable_ = false;
    u32 color_key_enable_ = 0;
    u32 operation_ = 0;
    u32 draw_shape_ = 0;
    u32 draw_color_format_ = 0;
    u32 draw_color_ = 0;
    u32 point_[4] = {};
    u32 dst_x_ = 0;
    u32 dst_y_ = 0;
    u32 dst_w_ = 0;
    u32 dst_h_ = 0;
    u32 du_x_fract_ = 0;
    u32 du_x_int_ = 0;
    u32 du_y_fract_ = 0;
    u32 du_y_int_ = 0;
    u32 src_x_fract_ = 0;
    u32 src_x_int_ = 0;
    u32 src_y_fract_ = 0;
    u32 src_y_int_ = 0;
    u32 safe_overlap_ = 0;
    u32 blit_control_ = 0;
    u32 sifc_bitmap_enable_ = 0;
    u32 sifc_format_ = 0;
    u32 sifc_width_ = 0;
    u32 sifc_height_ = 0;
    u32 sifc_dx_du_fract_ = 0;
    u32 sifc_dx_du_int_ = 0;
    u32 sifc_dy_dv_fract_ = 0;
    u32 sifc_dy_dv_int_ = 0;
    u32 sifc_dst_x_ = 0;
    u32 sifc_dst_y_ = 0;
    bool sifc_active_ = false;
    u32 sifc_word_ = 0;
    bool sifc_corrupt_pending_ = false;
    u32 fill_ops_ = 0;
    u32 copy_ops_ = 0;
    u32 upload_ops_ = 0;
    u32 scale_ops_ = 0;
};

}
