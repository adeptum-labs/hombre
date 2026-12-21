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
constexpr u32 kVolume = 0x8;
constexpr u32 kWordsWhenZero = 0x10000;

}

void Paula::reset() {
    busy_.free();
    busy_.lock();
    for (u32 i = 0; i < kChannels; ++i) {
        channels_[i] = Channel{};
        channels_[i].request_ns = kNever;
        channels_[i].word_ns = kNever;
    }
    first_change_ = 0;
    change_count_ = 0;
    clock_ = nullptr;
    clock_ctx_ = nullptr;
    advanced_ns_ = 0;
    requests_ = nullptr;
    rendered_ = 0;
    timed_ = false;
    resync_ = false;
    __atomic_store_n(&ringing_, false, __ATOMIC_RELAXED);
    filter_ = PaulaFilter{};
    led_filter_ = true;
    update_due();  // the times start at 0, which would read as due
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

u16 Paula::clamped(u16 period) {
    return period < PaulaMixer::kMinPeriod ? PaulaMixer::kMinPeriod : period;
}

// How long the DMA takes over bytes at period, in the colour clock the
// mixer counts. At most 131072 bytes at 65535: under 2^63 ns.
u64 Paula::span_ns(u32 bytes, u16 period) {
    const u64 hz = timing_of(g_video_timing.standard()).colour_clock_hz;
    return u64{bytes} * clamped(period) * 1'000'000'000 / hz;
}

u64 Paula::fetch_ns() {
    return kFetchClocks * 1'000'000'000 /
           timing_of(g_video_timing.standard()).colour_clock_hz;
}

// A word is two bytes.
u64 Paula::word_ns(u16 period) {
    return span_ns(2, period);
}

// When the channel's block or word ends, kNever when it plays neither.
u64 Paula::next_end(const Channel& c) {
    return c.on ? c.reload_ns : c.word_ns;
}

// The time of a change, never before the last: the clock is read under the
// lock, so that the changes of all processors keep the order of their times.
u64 Paula::now_ns() {
    const u64 now = clock_ == nullptr ? 0 : clock_(clock_ctx_) * 1000;
    return now > advanced_ns_ ? now : advanced_ns_;
}

bool Paula::any_on() const {
    for (const Channel& c : channels_) {
        if (c.on) {
            return true;
        }
    }
    return false;
}

bool Paula::request_pending(u32 index) const {
    return channels_[index].request_ns != kNever ||
           (requests_ != nullptr && (requests_->load() & (kFirstRequest << index)) != 0);
}

void Paula::take_block(Channel& c, u64 at_ns) {
    c.block_location = c.location;
    c.block_bytes = bytes_of(c.length);
    c.reload_ns = at_ns + span_ns(c.block_bytes, c.period);
}

void Paula::request(Channel& c, u64 at_ns) {
    c.request_ns = at_ns < c.request_ns ? at_ns : c.request_ns;
    c.newest_request_ns = at_ns > c.newest_request_ns ? at_ns : c.newest_request_ns;
}

// Takes every channel's blocks and words that ended by until_ns, in the
// order of their ends, so that the changes recorded keep the order of their times.
void Paula::advance(u64 until_ns) {
    if (until_ns <= advanced_ns_) {
        return;
    }
    advanced_ns_ = until_ns;
    for (;;) {
        u32 next = kChannels;
        for (u32 i = 0; i < kChannels; ++i) {
            const u64 end = next_end(channels_[i]);
            if (end <= until_ns &&
                (next == kChannels || end < next_end(channels_[next]))) {
                next = i;
            }
        }
        if (next == kChannels) {
            return;
        }
        if (channels_[next].on) {
            reload(next, until_ns);
        } else {
            end_word(next);
        }
    }
}

// The DMA takes the registers at the end of a block, and asks for the
// interrupt. The mixer hears of a new block, and of the same one now and
// then, told whether it is the same so that a voice already on it is left
// alone. Nothing was written since the last advance, so every block after
// this one up to until_ns is the same: only the last of them is taken.
void Paula::reload(u32 index, u64 until_ns) {
    Channel& c = channels_[index];
    const u64 at = c.reload_ns;
    const bool same = c.block_location == c.location && c.block_bytes == bytes_of(c.length);
    take_block(c, at);
    request(c, at);
    if (!same || at - c.recorded_ns >= kResyncNs) {
        record(index, kReloaded, at, same);
        c.recorded_ns = at;
    }
    const u64 span = c.reload_ns - at;
    if (c.reload_ns <= until_ns) {
        c.reload_ns += (until_ns - c.reload_ns) / span * span;
    }
}

// The channel goes on with what AUDxDAT holds and asks for the next word,
// unless nobody took the last request: then it stops.
void Paula::end_word(u32 index) {
    Channel& c = channels_[index];
    const u64 at = c.word_ns;
    if (request_pending(index)) {
        c.manual = false;
        c.word_ns = kNever;
        record(index, kStopped, at);
        return;
    }
    request(c, at);
    if (c.word != c.data) {
        c.word = c.data;
        record(index, kWord, at);
    }
    c.word_ns = at + word_ns(c.period);
}

void Paula::record(u32 index, u8 what, u64 at_ns, bool same) {
    if (change_count_ == kChanges) {
        first_change_ = (first_change_ + 1) % kChanges;
        --change_count_;
        bump(counters_.changes_dropped);
    }
    const Channel& c = channels_[index];
    changes_[(first_change_ + change_count_) % kChanges] =
        Change{at_ns / 1000, c.block_location, c.block_bytes, c.period, c.volume,
               static_cast<u8>(index), what, c.word, same};
    ++change_count_;
}

// After every change of the channels, for the readers without the lock.
void Paula::update_due() {
    u64 next = kNever;
    for (u32 i = 0; i < kChannels; ++i) {
        const Channel& c = channels_[i];
        const u64 due = c.request_ns < next_end(c) ? c.request_ns : next_end(c);
        const u64 us = due == kNever ? kNever : (due + 999) / 1000;
        due_us_[i].store(us);
        next = us < next ? us : next;
    }
    next_due_us_.store(next);
}

bool Paula::write(u32 reg, u16 value) {
    if (reg < AUD0LCH || reg > kLastRegister) {
        return false;
    }
    const u32 index = (reg - AUD0LCH) / kChannelStride;
    const u32 offset = (reg - AUD0LCH) % kChannelStride;
    busy_.lock();
    Channel& c = channels_[index];
    // A block that ended before the write took the registers as they were.
    u64 now = advanced_ns_;
    if (offset == kPeriodOffset || offset == kVolume || offset == kDataOffset || any_on()) {
        now = now_ns();
        advance(now);
    }
    bool moved = false;
    switch (offset) {
        case kLocationHigh:
            c.location = (c.location & 0xFFFF) | (u32{value} << 16);
            break;
        case kLocationLow:
            c.location = (c.location & 0xFFFF0000) | (value & 0xFFFE);
            break;
        case kLength:
            c.length = value;
            break;
        case kPeriodOffset: {
            const u64 from = clamped(c.period);
            const u64 to = clamped(value);
            c.period = value;
            // The rest of the block or word plays at the new period.
            if ((c.on || c.manual) && from != to) {
                u64& end = c.on ? c.reload_ns : c.word_ns;
                end = now + (end - now) * to / from;
                moved = true;
            }
            record(index, kTuned, now);
            break;
        }
        case kVolume:
            c.volume = value & kVolumeMask;
            record(index, kTuned, now);
            break;
        case kDataOffset:
            c.data = value;
            if (!c.on && !c.manual && !request_pending(index)) {
                c.manual = true;
                c.word = value;
                c.word_ns = now + word_ns(c.period);
                request(c, now);
                record(index, kWord, now);
                moved = true;
            }
            break;
        default:
            break;
    }
    update_due();
    busy_.unlock();
    return moved;
}

void Paula::set_dmacon(u16 dmacon) {
    const bool enabled = (dmacon & kDmaEnable) != 0;
    busy_.lock();
    u64 now = 0;
    bool timed = false;
    for (u32 i = 0; i < kChannels; ++i) {
        Channel& c = channels_[i];
        const bool on = enabled && (dmacon & (1u << i)) != 0;
        if (on == c.on) {
            continue;
        }
        // The clock is read once, and only for a change, and every channel
        // is brought up to it before any of them changes.
        if (!timed) {
            now = now_ns();
            advance(now);
            timed = true;
        }
        c.on = on;
        if (on) {
            c.manual = false;
            c.word_ns = kNever;
            take_block(c, now);
            request(c, now + fetch_ns());
            c.recorded_ns = now;
        } else {
            // A first fetch still to come never comes.
            if (c.request_ns > now) {
                c.request_ns = kNever;
            }
            if (c.newest_request_ns > now) {
                c.newest_request_ns = c.request_ns == kNever ? 0 : c.request_ns;
            }
        }
        record(i, on ? kStarted : kStopped, now);
    }
    if (timed) {
        update_due();
    }
    busy_.unlock();
}

void Paula::catch_up() {
    busy_.lock();
    for (const Channel& c : channels_) {
        if (c.manual) {
            advance(now_ns());
            update_due();
            break;
        }
    }
    busy_.unlock();
}

void Paula::raise_requests(Relaxed<u16>& intreq, u64 until_us) {
    if (until_us < next_due_us_.load()) {
        return;
    }
    const u64 until = until_us * 1000;
    busy_.lock();
    advance(until);
    for (u32 i = 0; i < kChannels; ++i) {
        Channel& c = channels_[i];
        if (c.request_ns <= until) {
            intreq.fetch_or(static_cast<u16>(kFirstRequest << i));
            // Another processor may have taken a block after until already.
            c.request_ns = c.newest_request_ns > until ? c.newest_request_ns : kNever;
        }
    }
    update_due();
    busy_.unlock();
}

u16 Paula::requests_due(u64 now_us) {
    if (now_us < next_due_us_.load()) {
        return 0;
    }
    u16 due = 0;
    for (u32 i = 0; i < kChannels; ++i) {
        if (due_us_[i].load() <= now_us) {
            due |= static_cast<u16>(kFirstRequest << i);
        }
    }
    return due;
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
        any = any || channels_[i].on || channels_[i].manual;
    }
    busy_.unlock();
    return any;
}

u32 Paula::take(u64 until_us) {
    busy_.lock();
    const u64 now = now_ns();
    advance(until_us < now / 1000 ? until_us * 1000 : now);
    update_due();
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

void Paula::resync() {
    __atomic_store_n(&resync_, true, __ATOMIC_RELAXED);
}

void Paula::render(PaulaMixer& mixer, i16* out, u32 frames, u64 now_us) {
    // Time in 1/48 microseconds, in which a frame is a whole number.
    constexpr u64 kTicksPerUs = PaulaMixer::kOutputRate / 1000;
    constexpr u64 kTicksPerFrame = 1000;
    static_assert(kTicksPerUs * 1000 == PaulaMixer::kOutputRate);
    // Further from the clock than this the frames start over at it, as they
    // do on the pump's resync.
    constexpr u64 kResyncTicks = 50000 * kTicksPerUs;
    // The part of the distance to the clock one call makes up, and the most
    // it moves in one call, so that the frames catch up without a jump.
    constexpr u64 kFollow = 32;
    constexpr u64 kFollowMove = 4 * kTicksPerFrame;
    const u64 now = now_us * kTicksPerUs;
    const u64 target = now > kDelayUs * kTicksPerUs ? now - kDelayUs * kTicksPerUs : 0;
    const u64 span = u64{frames} * kTicksPerFrame;
    u64 end = rendered_ + span;
    // The pump's resync is used up even by a render that starts the frames
    // over for another reason.
    const bool taken = __atomic_exchange_n(&resync_, false, __ATOMIC_RELAXED);
    const bool far = end + kResyncTicks < target || end > target + kResyncTicks;
    if (!timed_ || taken || far) {
        if (timed_) {
            bump(counters_.resyncs);
        }
        end = target;
    } else if (end < target) {
        const u64 move = (target - end) / kFollow;
        end += move < kFollowMove ? move : kFollowMove;
    } else {
        const u64 move = (end - target) / kFollow;
        end -= move < kFollowMove ? move : kFollowMove;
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
    __atomic_store_n(&ringing_, mixer.active() || !filter_.settled(), __ATOMIC_RELAXED);
}

// The mixer's voices keep the period and volume the registers gave them, so
// that a block that starts does not take them from the buffer.
void Paula::play(PaulaMixer& mixer, const Change& c) {
    const u32 index = c.channel;
    if (c.what == kStopped) {
        mixer.hold(index);  // DMA off holds the level until it goes on again
        return;
    }
    if (c.what != kReloaded) {
        mixer.set_period_volume(index, c.period, c.volume);
    }
    PaulaMixer::Buffer block{};
    block.address = c.location;
    block.length = c.bytes;
    block.cycles = 0;
    block.keep_voice_settings = true;
    if (c.what == kWord) {
        block.length = 2;
        block.from_word = true;
        block.word = c.word;
    }
    if (c.what == kStarted) {
        mixer.stop(index);
        (void)mixer.queue(index, block);
    } else if (c.what == kReloaded) {
        mixer.follow(index, block, c.same);
    } else if (c.what != kTuned) {
        mixer.follow(index, block);
    }
}

}
