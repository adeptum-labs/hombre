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
#include "log.hpp"

#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::gfx;
using namespace hombre::gfx::g80;

namespace {

constexpr u64 kWindowBase = 8 * kMib;
constexpr u64 kWindowBytes = 8 * kMib;

G80Config config(FakeG80& fake) {
    return G80Config{fake.bus(), fake.page_cpu(), fake.page_linear(), kWindowBase, kWindowBytes,
                     fake.vram_bytes() - 1};
}

Surface small() { return Surface{64, 64, 4, 4, SurfaceFormat::Argb32}; }

void hang_times_out() {
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();

    fake.hang = true;
    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    gpu.wait(gpu.ctx, fence);
    CHECK(accel.failed());
    CHECK(accel.failure() != nullptr);
    CHECK_EQ(gpu.fence(gpu.ctx), 0u);
    CHECK(!gpu.fill(gpu.ctx, small(), 0, 0, 1, 1, 0));
    gpu.wait(gpu.ctx, fence);
}

void error_bit(u32 pgraph, u32 pfifo, u32 dma) {
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    fake.fault_pgraph = pgraph;
    fake.fault_pfifo = pfifo;
    fake.fault_dma_state = dma;

    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    gpu.wait(gpu.ctx, fence);
    CHECK(accel.failed());
    CHECK_EQ(gpu.fence(gpu.ctx), 0u);
    CHECK(!gpu.fill(gpu.ctx, small(), 0, 0, 1, 1, 0));
}

void error_interrupts() {
    error_bit(kPgraphIntrIllegalMethod, 0, 0);
    error_bit(kPgraphIntrIllegalClass, 0, 0);
    error_bit(kPgraphIntrContextSwitch, 0, 0);
    error_bit(kPgraphIntrDataError, 0, 0);
    error_bit(kPgraphIntrTrap, 0, 0);
    error_bit(0, kPfifoIntrCacheError, 0);
    error_bit(0, kPfifoIntrDmaPusher, 0);
    error_bit(0, 0, 4u << 29);
}

void dead_bus_fails() {
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    fake.dead = true;
    CHECK_EQ(gpu.fence(gpu.ctx), 0u);
    CHECK(accel.failed());
}

void preconditions_stop_the_engine() {
    FakeG80 fake;
    fake.force_precondition_failure = true;
    G80Accel accel;
    CHECK(!accel.init(config(fake)));
    CHECK(accel.failed());
    CHECK(fake.preconditions_checked());
    CHECK(!fake.preconditions_ok());
    CHECK(fake.precondition_failure()[0] != '\0');
}

struct FeatureRig {
    FakeG80 fake;
    G80Accel accel;
    Accel2D gpu;

    void init() {
        CHECK(accel.init(config(fake)));
        accel.self_test();
        CHECK(!accel.failed());
        gpu = accel.accel();
    }
};

void self_test_turns_off_fill() {
    FeatureRig rig;
    rig.fake.corrupt_fill_at = 1;
    rig.init();
    CHECK(!rig.gpu.fill(rig.gpu.ctx, small(), 0, 0, 1, 1, 0));
    CHECK(rig.gpu.copy(rig.gpu.ctx, small(), 0, 0, small(), 0, 0, 1, 1));
    CHECK(!rig.accel.failed());
}

void self_test_turns_off_copy() {
    FeatureRig rig;
    // The first copy is the alignment test; the second is the copy test's.
    rig.fake.corrupt_copy_at = 2;
    rig.init();
    CHECK(!rig.gpu.copy(rig.gpu.ctx, small(), 0, 0, small(), 0, 0, 1, 1));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, small(), small(), Box{0, 0, 2, 2},
                               Rect{0, 0, 3, 3}, nullptr));
    CHECK(rig.gpu.fill(rig.gpu.ctx, small(), 0, 0, 1, 1, 0));
    CHECK(!rig.accel.failed());
}

void self_test_turns_off_upload() {
    FeatureRig rig;
    rig.fake.corrupt_upload_at = 1;
    rig.init();
    const u8 data[16] = {};
    CHECK(!rig.gpu.upload(rig.gpu.ctx, small(), 0, 0, 4, 1, data, 16));
    CHECK(rig.gpu.fill(rig.gpu.ctx, small(), 0, 0, 1, 1, 0));
    CHECK(!rig.accel.failed());
}

void self_test_turns_off_scaled() {
    FeatureRig rig;
    rig.fake.corrupt_scale_at = 1;
    rig.init();
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, small(), small(), Box{0, 0, 2, 2},
                               Rect{0, 0, 3, 3}, nullptr));
    CHECK(rig.gpu.fill(rig.gpu.ctx, small(), 0, 0, 1, 1, 0));
    CHECK(rig.gpu.copy(rig.gpu.ctx, small(), 0, 0, small(), 0, 0, 1, 1));
    CHECK(!rig.accel.failed());
}

void refusals() {
    FeatureRig rig;
    rig.init();
    const Surface surface = small();
    const Surface other{256, 64, 4, 4, SurfaceFormat::Rgb16};
    CHECK(!rig.gpu.copy(rig.gpu.ctx, surface, 0, 0, Surface{256, 64, 4, 4,
                                                            SurfaceFormat::Rgb16},
                        0, 0, 4, 4));
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, surface, other, Box{0, 0, 2, 2},
                               Rect{0, 0, 3, 3}, nullptr));
    const Surface same{64, 256, 16, 16, SurfaceFormat::Argb32};
    CHECK(!rig.gpu.scaled_copy(rig.gpu.ctx, same, same, Box{0, 0, 8, 8},
                               Rect{0, 0, 15, 15}, nullptr));
    CHECK(!rig.gpu.upload(rig.gpu.ctx, surface, 0, 0, 4, 1, nullptr, 16));
    const Surface wide{0, 64, 8193, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, wide, 0, 0, 1, 1, 0));
    const Surface long_pitch{0, 0x40040, 4, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, long_pitch, 0, 0, 1, 1, 0));
    const Surface bad_pitch{0, 65, 4, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, bad_pitch, 0, 0, 1, 1, 0));
    const Surface bad_offset{65, 64, 4, 1, SurfaceFormat::Lut8};
    CHECK(!rig.gpu.fill(rig.gpu.ctx, bad_offset, 0, 0, 1, 1, 0));
}

void refused_init(const G80Config& settings, const char* reason) {
    G80Accel accel;
    CHECK(!accel.init(settings));
    CHECK(accel.failed());
    CHECK(accel.failure() != nullptr && std::string(accel.failure()) == reason);
}

void clock_must_run() {
    {
        FakeG80 fake;
        fake.clock_step = 0;
        refused_init(config(fake), "clock");
    }
    {
        FakeG80 fake;
        fake.set_clock(5000);
        fake.clock_step = 0;
        refused_init(config(fake), "clock");
    }
}

void stopped_clock_waits_end() {
    {
        FakeG80 fake;
        G80Accel accel;
        CHECK(accel.init(config(fake)));
        Accel2D gpu = accel.accel();
        fake.clock_step = 0;
        fake.hang = true;
        const u64 fence = gpu.fence(gpu.ctx);
        CHECK(fence != 0);
        gpu.wait(gpu.ctx, fence);
        CHECK(accel.failed());
        CHECK(accel.failure() != nullptr && std::string(accel.failure()) == "fence timeout");
    }
}

std::vector<std::string> g_lines;

void capture(const char* line) {
    g_lines.emplace_back(line);
}

// A BAR flush that stays busy is logged once and left off; the engine goes
// on without it.
void stuck_flush_stops_flushing() {
    g_lines.clear();
    g_log = capture;
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    fake.clock_step = 0;
    fake.stuck_flush = true;
    const u64 first = gpu.fence(gpu.ctx);
    CHECK(first != 0);
    gpu.wait(gpu.ctx, first);
    const usize flushes = fake.writes().size();
    u32 flush_writes = 0;
    for (u32 i = 0; i < 3; ++i) {
        const Surface surface{0, 64, 4, 4, SurfaceFormat::Argb32};
        CHECK(gpu.fill(gpu.ctx, surface, 0, 0, 1, 1, 0x11223344));
        const u64 fence = gpu.fence(gpu.ctx);
        CHECK(fence != 0);
        gpu.wait(gpu.ctx, fence);
    }
    for (usize i = flushes; i < fake.writes().size(); ++i) {
        if (fake.writes()[i].reg == kPfifoFlush) {
            ++flush_writes;
        }
    }
    g_log = nullptr;
    CHECK(!accel.failed());
    CHECK_EQ(flush_writes, 0u);
    u32 lines = 0;
    for (const std::string& line : g_lines) {
        if (line.find("g80: bar flush stays busy") == 0) {
            ++lines;
        }
    }
    CHECK_EQ(lines, 1u);
}

void window_must_clear_the_page() {
    FakeG80 fake;
    const u64 page = fake.page_linear();
    const u64 limit = fake.vram_bytes() - 1;
    const G80Config over_page{fake.bus(), fake.page_cpu(), page, page - 2 * kMib, 4 * kMib,
                              limit};
    refused_init(over_page, "window");
    const G80Config inside_page{fake.bus(), fake.page_cpu(), page, page + kMib, kMib, limit};
    refused_init(inside_page, "window");
    const G80Config past_limit{fake.bus(), fake.page_cpu(), page, 8 * kMib, 64 * kMib, limit};
    refused_init(past_limit, "window");

    G80Accel accel;
    const G80Config below_page{fake.bus(), fake.page_cpu(), page, page - 2 * kMib, 2 * kMib,
                               limit};
    CHECK(accel.init(below_page));
}

void stale_ref_is_not_a_fence() {
    const u32 stale[] = {5000u, 0xffffffffu};
    for (u32 value : stale) {
        FakeG80 fake;
        fake.set_ref(value);
        fake.hang = true;
        G80Accel accel;
        CHECK(!accel.init(config(fake)));
        CHECK(accel.failed());
    }

    FakeG80 fake;
    fake.set_ref(0xfffffffeu);
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    u64 fence = 0;
    for (u32 i = 0; i < 3; ++i) {
        fence = gpu.fence(gpu.ctx);
        gpu.wait(gpu.ctx, fence);
    }
    CHECK(!accel.failed());
    CHECK_EQ(fence, 0x100000002ull);
    CHECK_EQ(accel.completed(), 0x100000002ull);
    CHECK_EQ(fake.ref(), 2u);
}

void ref_past_the_last_fence_fails() {
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    fake.hang = true;
    const u64 fence = gpu.fence(gpu.ctx);
    CHECK(fence != 0);
    fake.set_ref(static_cast<u32>(fence + 100));
    gpu.wait(gpu.ctx, fence);
    CHECK(accel.failed());
    CHECK(accel.failure() != nullptr && std::string(accel.failure()) == "fence range");
}

void failure_is_logged_once() {
    g_lines.clear();
    g_log = capture;
    FakeG80 fake;
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    Accel2D gpu = accel.accel();
    fake.hang = true;
    const u64 fence = gpu.fence(gpu.ctx);
    gpu.wait(gpu.ctx, fence);
    g_log = nullptr;

    u32 failures = 0;
    for (const std::string& line : g_lines) {
        if (line.find("g80: failed") == 0) {
            ++failures;
        }
    }
    CHECK_EQ(failures, 1u);
    // The fault dump carries the labelled registers on lines of their own.
    bool cache = false;
    bool graph = false;
    for (const std::string& line : g_lines) {
        if (line.find("g80: 3250=$") == 0 && line.find(" 100=$") != std::string::npos) {
            cache = true;
        }
        if (line.find("g80: 400300=$") == 0 && line.find(" 400804=$") != std::string::npos) {
            graph = true;
        }
    }
    CHECK(cache);
    CHECK(graph);
}

}

int main() {
    hang_times_out();
    error_interrupts();
    dead_bus_fails();
    preconditions_stop_the_engine();
    self_test_turns_off_fill();
    self_test_turns_off_copy();
    self_test_turns_off_upload();
    self_test_turns_off_scaled();
    refusals();
    clock_must_run();
    stopped_clock_waits_end();
    window_must_clear_the_page();
    stale_ref_is_not_a_fence();
    ref_past_the_last_fence_fails();
    failure_is_logged_once();
    stuck_flush_stops_flushing();
    return check::finish("test_g80_failures");
}
