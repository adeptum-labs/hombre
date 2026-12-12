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

#include "jitter.hpp"

namespace hombre::crypto {

namespace {

constexpr u64 kOne = u64{1} << 32;
// Memory touched a sample, and the stride between touches, an odd number of
// bytes larger than a cache line.
constexpr u32 kAccesses = 128;
constexpr u32 kStride = 97;
constexpr u32 kMaxLag = 16;
// Values are cut to their low bits before the estimates. Cutting only ever
// merges values, which raises the estimated probabilities, so the cut keeps
// the estimate conservative.
constexpr u32 kValueBits = 10;

u64 isqrt(u64 value) {
    u64 root = 0;
    u64 bit = u64{1} << 62;
    while (bit > value) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

// The 99% upper bound of a proportion seen `hits` times in `trials`, as
// SP 800-90B, 6.3.1 takes it: p + 2.576 sqrt(p (1 - p) / (n - 1)), in Q32.
u64 upper_bound_q32(u32 hits, u32 trials) {
    if (trials < 2) {
        return kOne;
    }
    const u64 p = (u64{hits} << 32) / trials;
    const u64 variance_q64 = p * (kOne - p) / (trials - 1);
    const u64 bound = p + isqrt(variance_q64) * 2576 / 1000;
    return bound > kOne ? kOne : bound;
}

}

u32 neg_log2_64ths(u64 p_q32) {
    if (p_q32 >= kOne) {
        return 0;
    }
    if (p_q32 == 0) {
        return 32 * 64;
    }
    const u32 msb = 63 - static_cast<u32>(__builtin_clzll(p_q32));
    // p = 2^(msb - 32) * m, m in [1, 2), held in Q31.
    u64 m = msb >= 31 ? p_q32 >> (msb - 31) : p_q32 << (31 - msb);
    u32 fraction = 0;
    for (u32 bit = 0; bit < 6; ++bit) {
        m = (m * m) >> 31;
        fraction <<= 1;
        if (m >= (u64{2} << 31)) {
            fraction |= 1;
            m >>= 1;
        }
    }
    // log2 p lies in [msb - 32 + fraction / 64, msb - 32 + (fraction + 1) / 64),
    // so -log2 p is at least (32 - msb) * 64 - fraction - 1.
    const u32 whole = (32 - msb) * 64;
    return whole > fraction + 1 ? whole - fraction - 1 : 0;
}

u32 min_entropy_64ths(const u16* values, u32 count) {
    if (count < 2) {
        return 0;
    }
    u16 counts[1u << kValueBits]{};
    u32 most = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 slot = values[i] & ((1u << kValueBits) - 1);
        if (++counts[slot] > most) {
            most = counts[slot];
        }
    }
    u64 worst = upper_bound_q32(most, count);

    for (u32 lag = 1; lag <= kMaxLag && lag < count; ++lag) {
        u32 hits = 0;
        for (u32 i = lag; i < count; ++i) {
            const u32 mask = (1u << kValueBits) - 1;
            hits += (values[i] & mask) == (values[i - lag] & mask) ? 1 : 0;
        }
        const u64 bound = upper_bound_q32(hits, count - lag);
        worst = bound > worst ? bound : worst;
    }
    return neg_log2_64ths(worst);
}

void HealthTests::reset() {
    *this = HealthTests{};
}

bool HealthTests::feed(u64 sample) {
    // Repetition count: the same value again and again.
    if (repeats != 0 && sample == last) {
        if (++repeats >= kRepetitionCutoff) {
            failed_repetition = true;
        }
    } else {
        last = sample;
        repeats = 1;
    }
    // Adaptive proportion: the first value of a window, too often in it.
    if (window_seen == 0) {
        window_first = sample;
        window_matches = 1;
    } else if (sample == window_first) {
        if (++window_matches >= kProportionCutoff) {
            failed_proportion = true;
        }
    }
    if (++window_seen == kJitterBatch) {
        window_seen = 0;
    }
    return !failed();
}

void JitterSampler::init(u64 (*stamp)(), void (*work)(), u8* memory, u32 memory_bytes) {
    stamp_ = stamp;
    work_ = work;
    memory_ = memory;
    mask_ = memory_bytes - 1;
    index_ = 0;
    last_delta_ = 0;
    last_delta2_ = 0;
    health_.reset();
}

u64 JitterSampler::sample() {
    const u64 from = stamp_();
    // The walk's start hangs on the last time taken, so the addresses, and
    // with them the cache misses, are not the same from sample to sample.
    u32 index = (index_ + static_cast<u32>(last_delta_)) & mask_;
    for (u32 i = 0; i < kAccesses; ++i) {
        index = (index + kStride) & mask_;
        memory_[index] = static_cast<u8>(memory_[index] + 1);
    }
    index_ = index;
    if (work_ != nullptr) {
        work_();
    }
    return stamp_() - from;
}

JitterBatch JitterSampler::run(Sha256& sink, bool (*keep_going)()) {
    JitterBatch batch{};
    health_.reset();
    for (u32 i = 0; i < kJitterBatch; ++i) {
        if (keep_going != nullptr && i != 0 && i % kJitterCheckSamples == 0 && !keep_going()) {
            break;
        }
        const u64 delta = sample();
        sink.update(&delta, sizeof delta);
        // Stuck: the time, or its first or second difference, did not move.
        const u64 delta2 = delta - last_delta_;
        const u64 delta3 = delta2 - last_delta2_;
        if (delta == 0 || delta2 == 0 || delta3 == 0) {
            ++batch.stuck;
        }
        last_delta_ = delta;
        last_delta2_ = delta2;
        health_.feed(delta);
        values_[i] = static_cast<u16>(delta);
        ++batch.samples;
    }
    batch.failed_repetition = health_.failed_repetition;
    batch.failed_proportion = health_.failed_proportion;
    batch.too_stuck = batch.stuck * 2 > batch.samples;
    batch.entropy_64ths = min_entropy_64ths(values_, batch.samples);
    if (!health_.failed() && !batch.too_stuck && batch.samples >= kJitterMinSamples) {
        const u32 limited = batch.entropy_64ths < 64 ? batch.entropy_64ths : 64;
        batch.credit = u64{batch.samples - batch.stuck} * limited * kJitterMaxCredit / 64;
    }
    return batch;
}

}
