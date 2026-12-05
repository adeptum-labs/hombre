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
    space_wait_timeout_fails_the_driver();
    sifc_chunks_words();
    return check::finish("test_g80_pushbuf");
}
