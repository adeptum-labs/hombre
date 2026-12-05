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

#include "check.hpp"
#include "fake_g80.hpp"
#include "gfx/g80/g80_accel.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::gfx;
using namespace hombre::gfx::g80;

namespace {

constexpr u64 kPage = 30 * kMib;
constexpr u64 kVram = 32 * kMib;
constexpr u64 kSurfaceBase = 8 * kMib;
constexpr u64 kSurfaceBytes = 8 * kMib;

struct Rig {
    FakeG80 fake{kPage, kVram};
    G80Accel accel;

    Rig() {
        const G80Config config{fake.bus(), fake.page_cpu(), kPage, kSurfaceBase, kSurfaceBytes,
                               kVram - 1};
        CHECK(accel.init(config));
    }

    Surface surface() { return Surface{0, 64, 4, 4, SurfaceFormat::Argb32}; }
};

void headers() {
    CHECK_EQ(g80_header(0x0214, 5), (5u << 18) | 0x0214);
    CHECK_EQ(g80_header(0x0000, 1), 0x00040000u);
    CHECK_EQ(g80_noninc_header(0x0860, 1792), 0x40000000u | (1792u << 18) | 0x0860);
    CHECK_EQ(g80_jump(0), 0x20000000u);
    CHECK_EQ(g80_jump(0x1234), 0x20000000u | 0x1234);
    CHECK_EQ(g80_jump(0x1237), 0x20000000u | 0x1234);
}

void wrap_keeps_unread_words() {
    Rig rig;
    rig.fake.execute_after_reads = 3;
    Accel2D gpu = rig.accel.accel();
    const Surface surface = rig.surface();

    u32 fills = 0;
    while (rig.fake.jump_count() == 0 && fills < 20000) {
        CHECK(gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344));
        ++fills;
    }
    CHECK(rig.fake.jump_count() >= 1);
    for (u32 i = 0; i < 64; ++i) {
        CHECK(gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344));
    }
    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    gpu.wait(gpu.ctx, fence);

    CHECK(!rig.accel.failed());
    CHECK(!rig.fake.word_read_after_overwrite());
    CHECK_EQ(rig.fake.overwrite_count(), 0u);
    const u8* at = rig.fake.vram() + kSurfaceBase;
    CHECK_EQ(at[0], 0x11u);
    CHECK_EQ(at[1], 0x22u);
    CHECK_EQ(at[2], 0x33u);
    CHECK_EQ(at[3], 0x44u);
}

// The last two words of the ring are never written, wraps or not.
void ring_end_stays_unwritten() {
    Rig rig;
    volatile u8* end = rig.fake.page_cpu() + kPushBufferOffset + kPushBufferBytes - 8;
    for (u32 i = 0; i < 8; ++i) {
        end[i] = 0xA5;
    }
    Accel2D gpu = rig.accel.accel();
    const Surface surface = rig.surface();
    u32 fills = 0;
    while (rig.fake.jump_count() < 3 && fills < 100000) {
        CHECK(gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344));
        ++fills;
    }
    CHECK(rig.fake.jump_count() >= 3);
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(end[i], 0xA5u);
    }
    CHECK(!rig.accel.failed());
}

// The self-test makes the ring wrap before it trusts any operation.
void self_test_wraps_the_ring() {
    Rig rig;
    CHECK_EQ(rig.fake.jump_count(), 0u);
    rig.accel.self_test();
    CHECK(!rig.accel.failed());
    CHECK(rig.fake.jump_count() >= 1);
    CHECK(!rig.fake.word_read_after_overwrite());
}

// A ring that cannot get past its jump fails the engine in the self-test.
void self_test_wrap_hang_fails() {
    Rig rig;
    rig.fake.hang = true;
    rig.accel.self_test();
    CHECK(rig.accel.failed());
}

void space_wait_timeout_fails_the_driver() {
    Rig rig;
    rig.fake.hang = true;
    Accel2D gpu = rig.accel.accel();
    const Surface surface = rig.surface();

    u32 fills = 0;
    while (!rig.accel.failed() && fills < 20000) {
        gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344);
        ++fills;
    }
    CHECK(rig.accel.failed());
    CHECK(!gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344));
    CHECK_EQ(gpu.fence(gpu.ctx), 0u);
}

// A 1024 x 1024 Argb32 upload is four MiB of data words with no fence in
// between, so the ring wraps eight times inside one operation.
void large_upload_wraps(u32 execute_after_reads) {
    Rig rig;
    rig.fake.execute_after_reads = execute_after_reads;
    Accel2D gpu = rig.accel.accel();
    constexpr u32 kSide = 1024;
    const Surface dst{0, kSide * 4, kSide, kSide, SurfaceFormat::Argb32};
    std::vector<u8> data(static_cast<usize>(kSide) * kSide * 4);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 131 + (i >> 12));
    }

    CHECK(gpu.upload(gpu.ctx, dst, 0, 0, kSide, kSide, data.data(), kSide * 4));
    CHECK(!rig.accel.failed());
    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    gpu.wait(gpu.ctx, fence);
    CHECK(!rig.accel.failed());
    CHECK(rig.fake.jump_count() >= 7);
    CHECK(!rig.fake.word_read_after_overwrite());
    CHECK(std::memcmp(rig.fake.vram() + kSurfaceBase, data.data(), data.size()) == 0);
}

void stopped_clock_ring_wait_ends() {
    Rig rig;
    rig.fake.hang = true;
    rig.fake.clock_step = 0;
    Accel2D gpu = rig.accel.accel();
    const Surface surface = rig.surface();

    u32 fills = 0;
    while (!rig.accel.failed() && fills < 20000) {
        gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344);
        ++fills;
    }
    CHECK(rig.accel.failed());
}

void sifc_chunks_words() {
    Rig rig;
    Accel2D gpu = rig.accel.accel();
    const Surface dst{0, 8000, 8000, 1, SurfaceFormat::Lut8};
    std::vector<u8> data(8000, 0x11);

    CHECK(gpu.upload(gpu.ctx, dst, 0, 0, 8000, 1, data.data(), 8000));
    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    gpu.wait(gpu.ctx, fence);
    CHECK(!rig.accel.failed());
    CHECK(std::memcmp(rig.fake.vram() + kSurfaceBase, data.data(), data.size()) == 0);

    std::vector<u32> chunks;
    const u32 put = rig.fake.dma_put() / 4;
    const volatile u8* ring = rig.fake.page_cpu() + kPushBufferOffset;
    for (u32 i = 0; i < put; ++i) {
        const volatile u8* at = ring + i * 4;
        const u32 word = u32{at[0]} | (u32{at[1]} << 8) | (u32{at[2]} << 16) |
                         (u32{at[3]} << 24);
        if ((word & 0xe0000000u) == 0x40000000u && (word & 0x1fffu) == 0x0860u) {
            chunks.push_back((word >> 18) & 0x7ff);
        }
    }
    CHECK_EQ(chunks.size(), 2u);
    if (chunks.size() == 2) {
        CHECK_EQ(chunks[0], 1792u);
        CHECK_EQ(chunks[1], 208u);
    }
}

}

int main() {
    headers();
    wrap_keeps_unread_words();
    ring_end_stays_unwritten();
    self_test_wraps_the_ring();
    self_test_wrap_hang_fails();
    space_wait_timeout_fails_the_driver();
    large_upload_wraps(0);
    large_upload_wraps(3);
    stopped_clock_ring_wait_ends();
    sifc_chunks_words();
    return check::finish("test_g80_pushbuf");
}
