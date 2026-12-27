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

#include "gfx/vram_heap.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::gfx;

namespace {

using Kind = VramHeap::Kind;

void reserve_and_alignment() {
    VramHeap heap(16, 1000);
    CHECK_EQ(heap.capacity(), 984u);
    const u32 a = heap.alloc(100, 64, Kind::Screen);
    CHECK_EQ(a, 64u);
    // 48 bytes before the block and 836 after it.
    CHECK_EQ(heap.bytes_free(), 884u);
    CHECK_EQ(heap.largest_free(), 836u);
    heap.free(a);
    CHECK_EQ(heap.largest_free(), 984u);
    CHECK_EQ(heap.alloc(10, 0, Kind::Screen), 16u);

    VramHeap odd(3, 1000);
    const u32 b = odd.alloc(10, 8, Kind::Screen);
    CHECK_EQ(b, 8u);
    odd.free(b);
    CHECK_EQ(odd.alloc(5, 1, Kind::Screen), 3u);

    VramHeap small(5, 100);
    CHECK_EQ(small.alloc(40, 64, Kind::Screen), VramHeap::kFailed);
}

void best_fit_and_coalescing() {
    VramHeap heap(0, 1000);
    const u32 a = heap.alloc(100, 1, Kind::Screen);
    const u32 b = heap.alloc(200, 1, Kind::Screen);
    const u32 c = heap.alloc(150, 1, Kind::Screen);
    CHECK_EQ(a, 0u);
    CHECK_EQ(b, 100u);
    CHECK_EQ(c, 300u);

    heap.free(b);
    const u32 d = heap.alloc(150, 1, Kind::Screen);
    CHECK_EQ(d, 100u);

    heap.free(a);
    heap.free(d);
    heap.free(c);
    CHECK_EQ(heap.alloc(1000, 1, Kind::Screen), 0u);
    CHECK_EQ(heap.alloc(1, 1, Kind::Screen), VramHeap::kFailed);
}

void exhaustion() {
    VramHeap heap(0, 100);
    CHECK_EQ(heap.alloc(0, 1, Kind::Screen), VramHeap::kFailed);
    CHECK_EQ(heap.alloc(101, 1, Kind::Screen), VramHeap::kFailed);
    CHECK_EQ(heap.alloc(60, 1, Kind::Screen), 0u);
    CHECK_EQ(heap.alloc(41, 1, Kind::Screen), VramHeap::kFailed);
    CHECK_EQ(heap.alloc(40, 1, Kind::Screen), 60u);
    CHECK_EQ(heap.alloc(1, 1, Kind::Screen), VramHeap::kFailed);
    heap.free(0);
    heap.free(60);
    CHECK_EQ(heap.alloc(100, 1, Kind::Screen), 0u);
}

void bitmap_quota() {
    VramHeap heap(0, 1000);
    CHECK_EQ(heap.alloc(751, 1, Kind::Bitmap), VramHeap::kFailed);
    CHECK_EQ(heap.alloc(750, 1, Kind::Bitmap), 0u);
    CHECK_EQ(heap.alloc(1, 1, Kind::Bitmap), VramHeap::kFailed);
    CHECK_EQ(heap.alloc(250, 1, Kind::Screen), 750u);
    CHECK_EQ(heap.alloc(1, 1, Kind::Screen), VramHeap::kFailed);
    heap.free(0);
    CHECK_EQ(heap.alloc(750, 1, Kind::Bitmap), 0u);

    VramHeap split(0, 1000);
    CHECK_EQ(split.alloc(200, 1, Kind::Bitmap), 0u);
    CHECK_EQ(split.alloc(200, 1, Kind::Bitmap), 200u);
    CHECK_EQ(split.alloc(200, 1, Kind::Bitmap), 400u);
    CHECK_EQ(split.alloc(150, 1, Kind::Bitmap), 600u);
    CHECK_EQ(split.alloc(1, 1, Kind::Bitmap), VramHeap::kFailed);
    CHECK_EQ(split.alloc(250, 1, Kind::Screen), 750u);
    split.free(200);
    CHECK_EQ(split.alloc(150, 1, Kind::Bitmap), 200u);
}

void table_full() {
    constexpr u32 kTotal = 1u << 20;
    constexpr u32 kFill = VramHeap::kMaxBlocks / 2;
    VramHeap heap(0, kTotal);
    u32 offsets[kFill] = {};
    for (u32 i = 0; i < kFill; ++i) {
        offsets[i] = heap.alloc(1, 2, Kind::Screen);
        CHECK_EQ(offsets[i], i * 2);
    }
    CHECK_EQ(heap.alloc(1, 2, Kind::Screen), VramHeap::kFailed);
    const u32 exact = heap.alloc(1, 1, Kind::Screen);
    CHECK(exact != VramHeap::kFailed);
    heap.free(exact);
    for (const u32 offset : offsets) {
        heap.free(offset);
    }
    CHECK_EQ(heap.alloc(kTotal, 1, Kind::Screen), 0u);
}

void unknown_free_is_ignored() {
    VramHeap heap(0, 100);
    heap.free(0);
    heap.free(VramHeap::kFailed);
    heap.free(60);
    CHECK_EQ(heap.alloc(100, 1, Kind::Screen), 0u);
    heap.free(50);
    CHECK_EQ(heap.alloc(1, 1, Kind::Screen), VramHeap::kFailed);
    heap.free(0);
    heap.free(0);
    CHECK_EQ(heap.alloc(100, 1, Kind::Screen), 0u);
}

}

int main() {
    reserve_and_alignment();
    best_fit_and_coalescing();
    exhaustion();
    bitmap_quota();
    table_full();
    unknown_free_is_ignored();
    return check::finish("test_vram_heap");
}
