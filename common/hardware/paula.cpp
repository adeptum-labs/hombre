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

#include "paula.hpp"

namespace hombre {

namespace {

constexpr u32 kLocationHigh = 0x0;
constexpr u32 kLocationLow = 0x2;
constexpr u32 kLength = 0x4;
constexpr u32 kPeriod = 0x6;
constexpr u32 kVolume = 0x8;
constexpr u32 kWordsWhenZero = 0x10000;

}

void Paula::reset() {
    busy_.free();
    busy_.lock();
    for (u32 i = 0; i < kChannels; ++i) {
        channels_[i] = Channel{};
        loops_[i] = Played{};
    }
    first_change_ = 0;
    change_count_ = 0;
    clock_ = nullptr;
    clock_ctx_ = nullptr;
    rendered_ = 0;
    timed_ = false;
    filter_ = PaulaFilter{};
    led_filter_ = true;
    busy_.unlock();
}

void Paula::set_clock(ClockFn clock, void* ctx) {
    busy_.lock();
    clock_ = clock;
    clock_ctx_ = ctx;
    busy_.unlock();
}

// A length of 0 is 65536 words.
u32 Paula::bytes_of(u16 length) {
    return (length == 0 ? kWordsWhenZero : u32{length}) * 2;
}

// The time is taken under the lock, so that the changes of all processors
// keep the order of their times.
void Paula::record(u32 index, u8 what) {
    if (change_count_ == kChanges) {
        first_change_ = (first_change_ + 1) % kChanges;
        --change_count_;
    }
    const Channel& c = channels_[index];
    changes_[(first_change_ + change_count_) % kChanges] =
        Change{clock_ == nullptr ? 0 : clock_(clock_ctx_),
               c.location,
               c.length,
               c.period,
               c.volume,
               static_cast<u8>(index),
               what,
               c.on};
    ++change_count_;
}

void Paula::write(u32 reg, u16 value) {
    if (reg < AUD0LCH || reg > kLastRegister) {
        return;
    }
    const u32 index = (reg - AUD0LCH) / kChannelStride;
    busy_.lock();
    Channel& c = channels_[index];
    u8 what = 0;
    switch ((reg - AUD0LCH) % kChannelStride) {
        case kLocationHigh:
            c.location = (c.location & 0xFFFF) | (u32{value} << 16);
            what = c.on ? kLooped : 0;
            break;
        case kLocationLow:
            c.location = (c.location & 0xFFFF0000) | (value & 0xFFFE);
            what = c.on ? kLooped : 0;
            break;
        case kLength:
            c.length = value;
            what = c.on ? kLooped : 0;
            break;
        case kPeriod:
            c.period = value;
            what = kTuned;
            break;
        case kVolume:
            c.volume = value & kVolumeMask;
            what = kTuned;
            break;
        default:
            break;
    }
    if (what != 0) {
        record(index, what);
    }
    busy_.unlock();
}

void Paula::set_dmacon(u16 dmacon) {
    const bool enabled = (dmacon & kDmaEnable) != 0;
    busy_.lock();
    for (u32 i = 0; i < kChannels; ++i) {
        Channel& c = channels_[i];
        const bool on = enabled && (dmacon & (1u << i)) != 0;
        if (on != c.on) {
            c.on = on;
            record(i, on ? kStarted : kStopped);
        }
    }
    busy_.unlock();
}

bool Paula::playing(u32 channel) {
    busy_.lock();
    const bool on = channel < kChannels && channels_[channel].on;
    busy_.unlock();
    return on;
}

bool Paula::sounding() {
    busy_.lock();
    bool any = change_count_ != 0;
    for (u32 i = 0; i < kChannels; ++i) {
        any = any || channels_[i].on;
    }
    busy_.unlock();
    return any;
}

u32 Paula::take(u64 until_us) {
    busy_.lock();
    u32 count = 0;
    while (count < change_count_ &&
           changes_[(first_change_ + count) % kChanges].time_us <= until_us) {
        taken_[count] = changes_[(first_change_ + count) % kChanges];
        ++count;
    }
    first_change_ = (first_change_ + count) % kChanges;
    change_count_ -= count;
    busy_.unlock();
    return count;
}

void Paula::apply(PaulaMixer& mixer) {
    const u32 count = take(~u64{0});
    for (u32 i = 0; i < count; ++i) {
        play(mixer, taken_[i]);
    }
}

void Paula::render(PaulaMixer& mixer, i16* out, u32 frames, u64 now_us) {
    // Time in 1/48 microseconds, in which a frame is a whole number.
    constexpr u64 kTicksPerUs = PaulaMixer::kOutputRate / 1000;
    constexpr u64 kTicksPerFrame = 1000;
    static_assert(kTicksPerUs * 1000 == PaulaMixer::kOutputRate);
    // Further from the clock than this the frames start over at it, as when
    // the sound card's stream starts again.
    constexpr u64 kResyncTicks = 50000 * kTicksPerUs;
    // The part of the distance to the clock one call makes up.
    constexpr u64 kFollow = 32;
    const u64 now = now_us * kTicksPerUs;
    const u64 target = now > kDelayUs * kTicksPerUs ? now - kDelayUs * kTicksPerUs : 0;
    const u64 span = u64{frames} * kTicksPerFrame;
    u64 end = rendered_ + span;
    if (!timed_ || end + kResyncTicks < target || end > target + kResyncTicks) {
        end = target;
        filter_ = PaulaFilter{};
    } else if (end < target) {
        end += (target - end) / kFollow;
    } else {
        end -= (end - target) / kFollow;
    }
    // A change made after now may still be on its way in.
    end = end < now ? end : now;
    const u64 start = end > span ? end - span : 0;
    rendered_ = end;
    timed_ = true;

    const u32 count = take(end / kTicksPerUs);
    PaulaMixer::Events events;
    u32 done = 0;
    for (u32 next = 0; next <= count; ++next) {
        u32 until = frames;
        if (next < count) {
            const u64 at = taken_[next].time_us * kTicksPerUs;
            const u64 from = at > start ? (at - start + kTicksPerFrame - 1) / kTicksPerFrame : 0;
            until = from < frames ? static_cast<u32>(from) : frames;
        }
        while (done < until) {
            events.clear();
            done += mixer.render(out + 2 * done, until - done, events);
        }
        if (next < count) {
            play(mixer, taken_[next]);
        }
    }
    filter_.run(out, frames, __atomic_load_n(&led_filter_, __ATOMIC_RELAXED));
}

// The mixer's voices keep the period and volume the registers gave them, so
// that a block that starts does not take them from the buffer.
void Paula::play(PaulaMixer& mixer, const Change& c) {
    const u32 index = c.channel;
    // DMA off holds the level until it goes on again.
    if ((c.what & kStarted) != 0) {
        mixer.stop(index);
    } else if ((c.what & kStopped) != 0) {
        mixer.hold(index);
    }
    if ((c.what & (kTuned | kStarted)) != 0) {
        mixer.set_period_volume(index, c.period, c.volume);
    }
    if (!c.on) {
        return;
    }
    const Played loop{c.location, bytes_of(c.length)};
    PaulaMixer::Buffer buffer{};
    buffer.keep_voice_settings = true;
    if ((c.what & kStarted) != 0) {
        buffer.address = loop.location;
        buffer.length = loop.bytes;
        buffer.cycles = 1;
        (void)mixer.queue(index, buffer);
    } else if ((c.what & kLooped) == 0 || (loop.location == loops_[index].location &&
                                           loop.bytes == loops_[index].bytes)) {
        return;
    } else if (mixer.has_queued(index)) {
        mixer.drop_queued(index);
    } else {
        // The loop plays: the new one follows the block it is in.
        mixer.finish_at_cycle_end(index);
    }
    buffer.address = loop.location;
    buffer.length = loop.bytes;
    buffer.cycles = 0;
    (void)mixer.queue(index, buffer);
    loops_[index] = loop;
}

}
