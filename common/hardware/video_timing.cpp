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

#include "video_timing.hpp"

namespace hombre {

namespace {

constexpr u64 kMicroPerSec = 1000000;

// Colour clocks in us microseconds at hz, without overflow for any time.
u64 clocks_in(u64 us, u32 hz) {
    return (us / kMicroPerSec) * hz + (us % kMicroPerSec) * hz / kMicroPerSec;
}

// The microseconds until clocks colour clocks have passed, rounded up.
u64 us_for(u64 clocks, u32 hz) {
    return (clocks / hz) * kMicroPerSec + ((clocks % hz) * kMicroPerSec + hz - 1) / hz;
}

template <typename T>
T load(const T& v) {
    return __atomic_load_n(&v, __ATOMIC_RELAXED);
}

template <typename T>
void store(T& v, T value) {
    __atomic_store_n(&v, value, __ATOMIC_RELAXED);
}

}

void VideoTiming::init(ClockFn clock, void* ctx, VideoStandard standard) {
    clock_ = clock;
    clock_ctx_ = ctx;
    seq_ = 0;
    start_us_ = 0;
    frames_ = 0;
    lines_ = 0;
    eclocks_ = 0;
    standard_ = static_cast<u8>(standard);
}

VideoTiming::Epoch VideoTiming::epoch() const {
    Epoch e{};
    while (!try_epoch(e)) {
        __builtin_ia32_pause();
    }
    return e;
}

bool VideoTiming::try_epoch(Epoch& out) const {
    const u32 before = __atomic_load_n(&seq_, __ATOMIC_ACQUIRE);
    if ((before & 1) != 0) {
        return false;
    }
    out = Epoch{load(start_us_), load(frames_), load(lines_), load(eclocks_),
                static_cast<VideoStandard>(load(standard_))};
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return __atomic_load_n(&seq_, __ATOMIC_RELAXED) == before;
}

VideoNow VideoTiming::derive(const Epoch& e, u64 now_us) {
    const StandardTiming& t = timing_of(e.standard);
    const u64 elapsed = now_us > e.start_us ? now_us - e.start_us : 0;
    const u64 clocks = clocks_in(elapsed, t.colour_clock_hz);
    const LineCount count = lines_after(t, clocks);
    VideoNow v{};
    v.now_us = now_us;
    v.standard = e.standard;
    v.line = static_cast<u32>(count.lines % t.lines_per_frame);
    v.hpos = count.hpos;
    v.frames = e.frames + count.lines / t.lines_per_frame;
    v.lines = e.lines + count.lines;
    v.eclocks = e.eclocks + clocks / 5;
    return v;
}

VideoNow VideoTiming::at(u64 now_us) const {
    return derive(epoch(), now_us);
}

bool VideoTiming::try_at(u64 now_us, VideoNow& out) const {
    Epoch e{};
    if (!try_epoch(e)) {
        return false;
    }
    out = derive(e, now_us);
    return true;
}

VideoStandard VideoTiming::standard() const {
    return static_cast<VideoStandard>(load(standard_));
}

bool VideoTiming::select(VideoStandard standard) {
    if (load(standard_) == static_cast<u8>(standard)) {
        return false;
    }
    u32 seq = __atomic_load_n(&seq_, __ATOMIC_RELAXED);
    for (;;) {
        if ((seq & 1) == 0 &&
            __atomic_compare_exchange_n(&seq_, &seq, seq + 1, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            break;
        }
        __builtin_ia32_pause();
        seq = __atomic_load_n(&seq_, __ATOMIC_RELAXED);
    }
    return change_held(standard, seq);
}

bool VideoTiming::try_select(VideoStandard standard) {
    u32 seq = __atomic_load_n(&seq_, __ATOMIC_ACQUIRE);
    if ((seq & 1) != 0) {
        return false;
    }
    if (load(standard_) == static_cast<u8>(standard)) {
        return true;
    }
    if (!__atomic_compare_exchange_n(&seq_, &seq, seq + 1, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED)) {
        return false;
    }
    change_held(standard, seq);
    return true;
}

bool VideoTiming::change_held(VideoStandard standard, u32 seq) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
    const bool changes = load(standard_) != static_cast<u8>(standard);
    if (changes) {
        const Epoch old{load(start_us_), load(frames_), load(lines_), load(eclocks_),
                        static_cast<VideoStandard>(load(standard_))};
        const u64 now = clock_ != nullptr ? clock_(clock_ctx_) : 0;
        const VideoNow v = derive(old, now);
        store(start_us_, now > old.start_us ? now : old.start_us);
        store(frames_, v.frames);
        store(lines_, v.lines);
        store(eclocks_, v.eclocks);
        store(standard_, static_cast<u8>(standard));
    }
    __atomic_store_n(&seq_, seq + 2, __ATOMIC_RELEASE);
    return changes;
}

u64 VideoTiming::next_frame_us(u64 now_us) const {
    const Epoch e = epoch();
    const StandardTiming& t = timing_of(e.standard);
    const u64 elapsed = now_us > e.start_us ? now_us - e.start_us : 0;
    const LineCount count = lines_after(t, clocks_in(elapsed, t.colour_clock_hz));
    u64 next = (count.lines / t.lines_per_frame + 1) * t.lines_per_frame;
    u64 at = e.start_us + us_for(line_start(t, next), t.colour_clock_hz);
    if (at <= now_us) {
        next += t.lines_per_frame;
        at = e.start_us + us_for(line_start(t, next), t.colour_clock_hz);
    }
    return at;
}

u64 VideoTiming::us_at_eclock(u64 eclocks) const {
    const Epoch e = epoch();
    if (eclocks <= e.eclocks) {
        return e.start_us;
    }
    return e.start_us + us_for((eclocks - e.eclocks) * 5, timing_of(e.standard).colour_clock_hz);
}

u64 us_until_line_not_kept(const VideoNow& now, const u32* keeps) {
    const StandardTiming& t = timing_of(now.standard);
    const auto kept = [keeps](u32 line) {
        const u32 value = line & 0xFF;
        return (keeps[value / 32] >> (value % 32) & 1) != 0;
    };
    if (!kept(now.line)) {
        return 0;
    }
    for (u32 k = 1; k <= 2 * t.lines_per_frame; ++k) {
        if (!kept((now.line + k) % t.lines_per_frame)) {
            // Half a pair to a line is never more than the lines take,
            // whichever of the two comes first: early is the safe side.
            const u64 ahead = u64{k} * t.line_pair_clocks / 2;
            const u64 clocks = ahead > now.hpos ? ahead - now.hpos : 0;
            return clocks * kMicroPerSec / t.colour_clock_hz;
        }
    }
    return ~0ull;
}

}
