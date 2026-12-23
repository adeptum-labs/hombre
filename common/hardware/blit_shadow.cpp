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

#include "blit_shadow.hpp"

#include "../address_map.hpp"

namespace hombre {

namespace {

// The colour clocks of a line the memory refresh takes.
constexpr u32 kRefreshClocks = 4;

u64 words_of(const BlitWrites& writes) {
    return u64{writes.words} * writes.rows;
}

// A word of chip memory, which another processor may be writing: one load.
// Outside it, or in the hardware's addresses, it reads 0, as the fetch does.
u16 read_chip_word(const u8* base, u32 size, u32 addr) {
    if ((addr & 1) != 0 || u64{addr} + 2 > size ||
        (addr >= kHardwareStart && addr < kHardwareEnd)) {
        return 0;
    }
    using HostWord = u16 __attribute__((may_alias));
    return __builtin_bswap16(
        __atomic_load_n(reinterpret_cast<const HostWord*>(base + addr), __ATOMIC_RELAXED));
}

}

void BlitShadow::set_buffer(u16* words, u32 capacity, Blit* blits, u32 most) {
    const bool usable = words != nullptr && blits != nullptr;
    buffer_ = words;
    capacity_ = usable ? capacity : 0;
    blits_ = blits;
    most_ = usable ? most : 0;
    clear();
}

void BlitShadow::clear() {
    first_ = 0;
    count_ = 0;
    used_ = 0;
}

void BlitShadow::drop_first() {
    used_ -= static_cast<u32>(words_of(blits_[first_].writes));
    first_ = (first_ + 1) % most_;
    --count_;
}

void BlitShadow::record(const u8* base, u32 size, const BlitWrites& writes, u64 start) {
    const u64 words = words_of(writes);
    if (words == 0) {
        return;
    }
    const u64 span = u64{writes.rows - 1} * static_cast<u64>(writes.step) + (writes.words - 1) * 2;
    if (words > capacity_ || most_ == 0 || writes.step < static_cast<i32>(writes.words * 2) ||
        (writes.descending ? span > writes.first : writes.first + span > 0xFFFFFFFFull)) {
        return;
    }
    while (count_ != 0 && (count_ == most_ || used_ + words > capacity_)) {
        drop_first();
    }
    u32 at = 0;
    if (count_ != 0) {
        const Blit& last = blits_[(first_ + count_ - 1) % most_];
        at = static_cast<u32>((last.at + words_of(last.writes)) % capacity_);
    }
    const u32 step = static_cast<u32>(writes.step);
    u32 k = 0;
    for (u32 row = 0; row < writes.rows; ++row) {
        for (u32 word = 0; word < writes.words; ++word, ++k) {
            const u32 offset = row * step + word * 2;
            const u32 addr = writes.descending ? writes.first - offset : writes.first + offset;
            buffer_[(at + k) % capacity_] = read_chip_word(base, size, addr);
        }
    }
    const u32 far = writes.descending ? writes.first - static_cast<u32>(span)
                                      : writes.first + static_cast<u32>(span);
    blits_[(first_ + count_) % most_] =
        Blit{writes, start, at, 0, writes.descending ? far : writes.first,
             writes.descending ? writes.first : far};
    ++count_;
    used_ += static_cast<u32>(words);
}

void BlitShadow::run_to(u64 clock, u32 busy) {
    const u32 taken = busy + kRefreshClocks;
    const u64 free = taken < kBeamLineClocks ? kBeamLineClocks - taken : 1;
    while (count_ != 0 && clock_ < clock) {
        Blit& blit = blits_[first_];
        if (clock_ < blit.start) {
            clock_ = blit.start < clock ? blit.start : clock;
            continue;
        }
        const u64 need = words_of(blit.writes) * blit.writes.cycles - blit.cycles;
        const u64 given = (clock - clock_) * free / kBeamLineClocks;
        if (given < need) {
            blit.cycles += given;
            clock_ = clock;
            break;
        }
        clock_ += (need * kBeamLineClocks + free - 1) / free;
        drop_first();
    }
    if (count_ == 0 && clock_ < clock) {
        clock_ = clock;
    }
}

bool BlitShadow::index_of(const Blit& blit, u32 addr, u32& out) {
    if (addr < blit.low || addr > blit.high) {
        return false;
    }
    const BlitWrites& writes = blit.writes;
    const u32 offset = writes.descending ? writes.first - addr : addr - writes.first;
    const u32 step = static_cast<u32>(writes.step);
    const u32 row = offset / step;
    const u32 rest = offset % step;
    if ((rest & 1) != 0 || rest / 2 >= writes.words || row >= writes.rows) {
        return false;
    }
    out = row * writes.words + rest / 2;
    return true;
}

bool BlitShadow::touches(u32 low, u32 high) const {
    for (u32 i = 0; i < count_; ++i) {
        const Blit& blit = blits_[(first_ + i) % most_];
        if (blit.low <= high && low <= blit.high) {
            return true;
        }
    }
    return false;
}

bool BlitShadow::unwritten(u32 addr, u16& out) const {
    for (u32 i = 0; i < count_; ++i) {
        const Blit& blit = blits_[(first_ + i) % most_];
        u32 k = 0;
        if (!index_of(blit, addr, k)) {
            continue;
        }
        if (i == 0 && clock_ >= blit.start && k < blit.cycles / blit.writes.cycles) {
            continue;
        }
        out = buffer_[(blit.at + k) % capacity_];
        return true;
    }
    return false;
}

}
