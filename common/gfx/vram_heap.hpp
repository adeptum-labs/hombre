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

#include "../types.hpp"

// Video memory [reserve, total) handed out as screens and bitmaps. Blocks
// live in a fixed table in address order, so nothing allocates: a request
// takes the smallest free block it fits, the block is aligned per call, and
// freeing joins the block with both neighbours. Bitmaps together may hold at
// most 75% of the heap, which keeps room for a screen. Single threaded.

namespace hombre::gfx {

class VramHeap {
public:
    enum class Kind : u8 {
        Screen,
        Bitmap,
    };

    static constexpr u32 kFailed = 0xFFFFFFFFu;
    static constexpr u32 kMaxBlocks = 256;

    constexpr VramHeap() = default;

    constexpr VramHeap(u32 reserve, u32 total) : reserve_(reserve), total_(total) {
        if (reserve < total) {
            blocks_[0] = Block{reserve, total - reserve, Kind::Screen, false};
            count_ = 1;
        }
    }

    u32 capacity() const { return total_ > reserve_ ? total_ - reserve_ : 0; }

    // The free bytes, and the most of them in one block.
    u32 bytes_free() const {
        u32 bytes = 0;
        for (u32 i = 0; i < count_; ++i) {
            bytes += blocks_[i].used ? 0 : blocks_[i].size;
        }
        return bytes;
    }

    u32 largest_free() const {
        u32 largest = 0;
        for (u32 i = 0; i < count_; ++i) {
            if (!blocks_[i].used && blocks_[i].size > largest) {
                largest = blocks_[i].size;
            }
        }
        return largest;
    }

    // An offset aligned to align (0 means any) holding size bytes, or
    // kFailed. Bitmaps also fail once they would hold more than 75% of the
    // heap.
    u32 alloc(u32 size, u32 align, Kind kind) {
        if (size == 0) {
            return kFailed;
        }
        if (align == 0) {
            align = 1;
        }
        if (kind == Kind::Bitmap &&
            static_cast<u64>(bitmap_used_) + size > static_cast<u64>(capacity()) * 3 / 4) {
            return kFailed;
        }
        u32 best = count_;
        u64 best_start = 0;
        u32 best_size = 0;
        for (u32 i = 0; i < count_; ++i) {
            const Block& block = blocks_[i];
            if (block.used) {
                continue;
            }
            const u64 start = align_up(block.offset, align);
            const u64 end = static_cast<u64>(block.offset) + block.size;
            if (start + size > end) {
                continue;
            }
            if (best == count_ || block.size < best_size) {
                best = i;
                best_size = block.size;
                best_start = start;
            }
        }
        if (best == count_) {
            return kFailed;
        }
        const Block block = blocks_[best];
        const u32 offset = static_cast<u32>(best_start);
        const u32 prefix = offset - block.offset;
        const u32 suffix = static_cast<u32>(static_cast<u64>(block.offset) + block.size -
                                            (best_start + size));
        const u32 extra = (prefix != 0 ? 1u : 0u) + (suffix != 0 ? 1u : 0u);
        if (count_ + extra > kMaxBlocks) {
            return kFailed;
        }
        if (prefix != 0 && suffix != 0) {
            make_room(best + 1, 2);
            blocks_[best] = Block{block.offset, prefix, block.kind, false};
            blocks_[best + 1] = Block{offset, size, kind, true};
            blocks_[best + 2] = Block{offset + size, suffix, block.kind, false};
        } else if (prefix != 0) {
            make_room(best + 1, 1);
            blocks_[best] = Block{block.offset, prefix, block.kind, false};
            blocks_[best + 1] = Block{offset, size, kind, true};
        } else if (suffix != 0) {
            make_room(best + 1, 1);
            blocks_[best] = Block{offset, size, kind, true};
            blocks_[best + 1] = Block{offset + size, suffix, block.kind, false};
        } else {
            blocks_[best] = Block{offset, size, kind, true};
        }
        if (kind == Kind::Bitmap) {
            bitmap_used_ += size;
        }
        return offset;
    }

    // Accepts only an offset alloc returned and that is still allocated;
    // any other offset changes nothing.
    void free(u32 offset) {
        u32 i = 0;
        for (; i < count_; ++i) {
            if (blocks_[i].used && blocks_[i].offset == offset) {
                break;
            }
        }
        if (i == count_) {
            return;
        }
        if (blocks_[i].kind == Kind::Bitmap) {
            bitmap_used_ -= blocks_[i].size;
        }
        blocks_[i].used = false;
        if (i + 1 < count_ && !blocks_[i + 1].used) {
            blocks_[i].size += blocks_[i + 1].size;
            erase(i + 1);
        }
        if (i > 0 && !blocks_[i - 1].used) {
            blocks_[i - 1].size += blocks_[i].size;
            erase(i);
        }
    }

private:
    struct Block {
        u32 offset;
        u32 size;
        Kind kind;
        bool used;
    };

    static u64 align_up(u64 value, u32 align) {
        return (value + align - 1) / align * align;
    }

    // Opens room entries at index, which the caller fills.
    void make_room(u32 index, u32 room) {
        for (u32 i = count_; i > index; --i) {
            blocks_[i + room - 1] = blocks_[i - 1];
        }
        count_ += room;
    }

    void erase(u32 index) {
        for (u32 i = index; i + 1 < count_; ++i) {
            blocks_[i] = blocks_[i + 1];
        }
        --count_;
    }

    Block blocks_[kMaxBlocks] = {};
    u32 count_ = 0;
    u32 reserve_ = 0;
    u32 total_ = 0;
    u32 bitmap_used_ = 0;
};

}
