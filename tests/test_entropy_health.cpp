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
#include "crypto/jitter.hpp"
#include "crypto/sha256.hpp"

#include <vector>

using namespace hombre;

namespace {

void takes_logarithms() {
    CHECK_EQ(crypto::neg_log2_64ths(u64{1} << 32), 0u);
    CHECK_EQ(crypto::neg_log2_64ths(0), 2048u);
    const u32 half = crypto::neg_log2_64ths(u64{1} << 31);
    CHECK(half == 63 || half == 64);
    const u32 eighth = crypto::neg_log2_64ths(u64{1} << 29);
    CHECK(eighth == 191 || eighth == 192);
    // log2(3) = 1.58496: 101.4 64ths.
    const u32 third = crypto::neg_log2_64ths((u64{1} << 32) / 3);
    CHECK(third == 100 || third == 101);
}

u64 xorshift_state = 88172645463325252ull;
u64 xorshift() {
    xorshift_state ^= xorshift_state << 13;
    xorshift_state ^= xorshift_state >> 7;
    xorshift_state ^= xorshift_state << 17;
    return xorshift_state;
}

void estimates_min_entropy() {
    std::vector<u16> values(crypto::kJitterBatch);
    for (u16& value : values) {
        value = static_cast<u16>(xorshift());
    }
    // Ten random bits a sample, with 512 samples: the bounds leave about 6.
    const u32 spread = crypto::min_entropy_64ths(values.data(), crypto::kJitterBatch);
    CHECK(spread > 4 * 64 && spread < 10 * 64);

    for (u16& value : values) {
        value = 77;
    }
    CHECK_EQ(crypto::min_entropy_64ths(values.data(), crypto::kJitterBatch), 0u);

    // Two values in turn: each is as common as the other, but the lag 2
    // predictor is always right.
    for (u32 i = 0; i < values.size(); ++i) {
        values[i] = (i & 1) != 0 ? 300 : 301;
    }
    CHECK_EQ(crypto::min_entropy_64ths(values.data(), crypto::kJitterBatch), 0u);

    // A cycle of 12 values: lag 12 sees it.
    for (u32 i = 0; i < values.size(); ++i) {
        values[i] = static_cast<u16>(500 + (i % 12) * 7);
    }
    CHECK_EQ(crypto::min_entropy_64ths(values.data(), crypto::kJitterBatch), 0u);
}

void runs_the_health_tests() {
    crypto::HealthTests health;
    health.reset();
    for (u32 i = 0; i < crypto::kRepetitionCutoff - 1; ++i) {
        CHECK(health.feed(5));
    }
    CHECK(!health.feed(5));
    CHECK(health.failed_repetition);

    // The first value of a window, every other sample: 256 of 512 passes.
    health.reset();
    for (u32 i = 0; i < crypto::kJitterBatch; ++i) {
        CHECK(health.feed((i & 1) == 0 ? 9 : 1000 + i));
    }
    // Five in eight: 320 of 512 passes; seven in eight fails.
    health.reset();
    for (u32 i = 0; i < crypto::kJitterBatch; ++i) {
        health.feed((i % 8) < 5 && (i % 8) != 1 ? 9 : 1000 + i);
    }
    CHECK(!health.failed());
    health.reset();
    for (u32 i = 0; i < crypto::kJitterBatch; ++i) {
        health.feed((i % 8) != 1 ? 9 : 1000 + i);
    }
    CHECK(health.failed_proportion);
    CHECK(!health.failed_repetition);
}

u64 steady_clock = 0;
u64 steady_stamp() {
    return steady_clock += 100;
}

u64 jumpy_clock = 0;
u64 jumpy_stamp() {
    return jumpy_clock += 200 + (xorshift() & 0x3ff);
}

u64 coarse_clock = 0;
u64 coarse_stamp() {
    // A counter that moves in steps of 64, two steps to a sample.
    coarse_clock += 61 + (xorshift() & 7);
    return coarse_clock & ~u64{63};
}

void judges_jitter_batches() {
    std::vector<u8> memory(65536);
    crypto::Sha256 sink;
    sink.init();
    crypto::JitterSampler sampler;

    sampler.init(steady_stamp, nullptr, memory.data(), static_cast<u32>(memory.size()));
    crypto::JitterBatch batch = sampler.run(sink);
    CHECK_EQ(batch.samples, crypto::kJitterBatch);
    CHECK(batch.too_stuck);
    CHECK(batch.failed_repetition);
    CHECK_EQ(batch.credit, 0u);

    sampler.init(jumpy_stamp, nullptr, memory.data(), static_cast<u32>(memory.size()));
    batch = sampler.run(sink);
    CHECK(!batch.failed_repetition && !batch.failed_proportion && !batch.too_stuck);
    CHECK(batch.entropy_64ths > 64);
    // A quarter bit for each sample that moved.
    CHECK_EQ(batch.credit, u64{batch.samples - batch.stuck} * crypto::kJitterMaxCredit);
    CHECK(batch.stuck < 10);

    sampler.init(coarse_stamp, nullptr, memory.data(), static_cast<u32>(memory.size()));
    batch = sampler.run(sink);
    CHECK(batch.credit == 0 || batch.entropy_64ths < 64);
    CHECK(batch.credit < u64{batch.samples} * crypto::kJitterMaxCredit / 2);
}

}

int main() {
    takes_logarithms();
    estimates_min_entropy();
    runs_the_health_tests();
    judges_jitter_batches();
    return check::finish("test_entropy_health");
}
