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

#include "types.hpp"

// A USB mass storage device names its medium in native blocks, which may be
// larger than the 512 byte sectors a file system asks for. The adapter here
// presents 512 byte sectors over such a device, keeping one native block in
// its cache and reading a block back before a partial write changes it.

namespace hombre {

inline constexpr u32 kMsdSectorBytes = 512;
inline constexpr u32 kMsdMaxBlockBytes = 4096;

// The number of 512 byte sectors of a device whose last native block is
// last_lba. A block size that is not 512, 1024, 2048 or 4096, and a count
// that does not fit, give 0.
constexpr u64 sectors512(u64 last_lba, u32 block_size) {
    if (block_size < kMsdSectorBytes || block_size > kMsdMaxBlockBytes ||
        (block_size & (block_size - 1)) != 0) {
        return 0;
    }
    const u64 blocks = last_lba + 1;
    if (blocks == 0) {
        return 0;
    }
    const u64 factor = block_size / kMsdSectorBytes;
    if (blocks > ~static_cast<u64>(0) / factor) {
        return 0;
    }
    return blocks * factor;
}

template <class Block>
class MsdSectorAdapter {
public:
    static constexpr u32 kSectorBytes = kMsdSectorBytes;
    static constexpr u32 kMaxBlockBytes = kMsdMaxBlockBytes;

    // block must offer read_blocks(lba, count, u8*) and
    // write_blocks(lba, count, const u8*).
    bool init(Block& block, u64 last_lba, u32 block_size) {
        block_ = &block;
        sectors_per_block_ = block_size / kSectorBytes;
        sectors_ = sectors512(last_lba, block_size);
        cache_valid_ = false;
        cache_block_ = 0;
        return sectors_ != 0;
    }

    u64 sectors() const { return sectors_; }

    bool read(u64 sector, u8* out) {
        if (block_ == nullptr || out == nullptr || sector >= sectors_) {
            return false;
        }
        const u64 block = sector / sectors_per_block_;
        const u32 offset = static_cast<u32>((sector % sectors_per_block_) * kSectorBytes);
        if (!load(block)) {
            return false;
        }
        copy(out, cache_ + offset, kSectorBytes);
        return true;
    }

    bool write(u64 sector, const u8* in) {
        if (block_ == nullptr || in == nullptr || sector >= sectors_) {
            return false;
        }
        const u64 block = sector / sectors_per_block_;
        const u32 offset = static_cast<u32>((sector % sectors_per_block_) * kSectorBytes);
        if (sectors_per_block_ == 1) {
            if (cache_valid_ && cache_block_ == block) {
                copy(cache_, in, kSectorBytes);
            }
            if (!block_->write_blocks(block, 1, in)) {
                cache_valid_ = false;
                return false;
            }
            return true;
        }
        if (!load(block)) {
            return false;
        }
        copy(cache_ + offset, in, kSectorBytes);
        if (!block_->write_blocks(block, 1, cache_)) {
            cache_valid_ = false;
            return false;
        }
        return true;
    }

private:
    bool load(u64 block) {
        if (cache_valid_ && cache_block_ == block) {
            return true;
        }
        cache_valid_ = false;
        if (!block_->read_blocks(block, 1, cache_)) {
            return false;
        }
        cache_block_ = block;
        cache_valid_ = true;
        return true;
    }

    static void copy(u8* to, const u8* from, u32 bytes) {
        for (u32 i = 0; i < bytes; ++i) {
            to[i] = from[i];
        }
    }

    Block* block_ = nullptr;
    u64 sectors_ = 0;
    u32 sectors_per_block_ = 0;
    u64 cache_block_ = 0;
    bool cache_valid_ = false;
    u8 cache_[kMaxBlockBytes] = {};
};

}
