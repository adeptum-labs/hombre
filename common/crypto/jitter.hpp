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
#include "sha256.hpp"

namespace hombre::crypto {

// Timing jitter as an entropy source, after the design of S. Mueller's
// jitterentropy: the time some memory work takes, read on a fast counter,
// varies with caches, buses and clock domain crossings. Each sample passes
// the health tests of NIST SP 800-90B, 4.4, and a stuck test; a batch that
// fails any of them is credited nothing. What a passing batch is credited
// comes from estimates of its min-entropy (SP 800-90B, 6.3.1 and a lag
// predictor in the spirit of 6.3.8), and is a quarter of at most one bit a
// sample.

// The samples of one batch: the window of the adaptive proportion test.
inline constexpr u32 kJitterBatch = 512;
// SP 800-90B, 4.4.1 and 4.4.2, for a false alarm rate of 2^-30 and a claimed
// one bit a sample: C = 1 + ceil(30 / 1), and 1 + CRITBINOM(512, 2^-1,
// 1 - 2^-30).
inline constexpr u32 kRepetitionCutoff = 31;
inline constexpr u32 kProportionCutoff = 325;
inline constexpr u32 kJitterCheckSamples = 64;
inline constexpr u32 kJitterMinSamples = 128;
// The most a sample is credited, in 64ths of a bit: a quarter bit, for an
// estimate of a bit or more.
inline constexpr u32 kJitterMaxCredit = 16;

// -log2(p) in 64ths of a bit, rounded down, for p = p_q32 / 2^32; 0 for p of
// 1 or more, 2048 for p of 0.
u32 neg_log2_64ths(u64 p_q32);

// A conservative min-entropy a sample for `count` values, in 64ths of a bit:
// the lower of the most common value estimate and the best of the lag
// predictors at lags 1 to 16, each at its 99% upper confidence bound.
u32 min_entropy_64ths(const u16* values, u32 count);

// The continuous health tests over a stream of samples.
struct HealthTests {
    u64 last = 0;
    u32 repeats = 0;
    u64 window_first = 0;
    u32 window_seen = 0;
    u32 window_matches = 0;
    bool failed_repetition = false;
    bool failed_proportion = false;

    void reset();
    // Feeds one sample; false once a test has failed.
    bool feed(u64 sample);
    bool failed() const { return failed_repetition || failed_proportion; }
};

struct JitterBatch {
    u32 samples = 0;
    u32 stuck = 0;
    u32 entropy_64ths = 0;   // estimated, a sample
    u64 credit = 0;          // 64ths of a bit for the whole batch
    bool failed_repetition = false;
    bool failed_proportion = false;
    bool too_stuck = false;  // more than half of the samples were stuck
};

class JitterSampler {
public:
    // `stamp` reads the counter; `work`, when given, runs inside every
    // sample beside the memory work (a port read, say). `memory` is the
    // scratch the samples write to: a power of two in size, larger than the
    // first level cache.
    void init(u64 (*stamp)(), void (*work)(), u8* memory, u32 memory_bytes);

    // Takes one batch of kJitterBatch samples, hashes every reading into
    // `sink` and judges the batch. `keep_going`, when given, is asked every
    // kJitterCheckSamples samples, and a false ends the batch early: one
    // ended before kJitterMinSamples is credited nothing.
    JitterBatch run(Sha256& sink, bool (*keep_going)() = nullptr);

private:
    u64 sample();

    u64 (*stamp_)() = nullptr;
    void (*work_)() = nullptr;
    volatile u8* memory_ = nullptr;
    u32 mask_ = 0;
    u32 index_ = 0;
    u64 last_delta_ = 0;
    u64 last_delta2_ = 0;
    HealthTests health_{};
    u16 values_[kJitterBatch]{};
};

}
