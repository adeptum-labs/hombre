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
        channels_[i].stopped = true;
        loops_[i] = Played{};
    }
    busy_.unlock();
}

// A length of 0 is 65536 words.
u32 Paula::bytes_of(u16 length) {
    return (length == 0 ? kWordsWhenZero : u32{length}) * 2;
}

void Paula::write(u32 reg, u16 value) {
    if (reg < AUD0LCH || reg > kLastRegister) {
        return;
    }
    const u32 index = (reg - AUD0LCH) / kChannelStride;
    busy_.lock();
    Channel& c = channels_[index];
    switch ((reg - AUD0LCH) % kChannelStride) {
        case kLocationHigh:
            c.location = (c.location & 0xFFFF) | (u32{value} << 16);
            c.looped = c.on;
            break;
        case kLocationLow:
            c.location = (c.location & 0xFFFF0000) | (value & 0xFFFE);
            c.looped = c.on;
            break;
        case kLength:
            c.length = value;
            c.looped = c.on;
            break;
        case kPeriod:
            c.period = value;
            c.tuned = true;
            break;
        case kVolume:
            c.volume = value & kVolumeMask;
            c.tuned = true;
            break;
        default:
            break;
    }
    busy_.unlock();
}

void Paula::set_dmacon(u16 dmacon) {
    const bool enabled = (dmacon & kDmaEnable) != 0;
    busy_.lock();
    for (u32 i = 0; i < kChannels; ++i) {
        Channel& c = channels_[i];
        const bool on = enabled && (dmacon & (1u << i)) != 0;
        if (on && !c.on) {
            c.started = true;
            c.looped = false;
            c.start_location = c.location;
            c.start_length = c.length;
        } else if (!on && c.on) {
            c.started = false;
            c.stopped = true;
        }
        c.on = on;
    }
    busy_.unlock();
}

bool Paula::playing(u32 channel) {
    busy_.lock();
    const bool on = channel < kChannels && channels_[channel].on;
    busy_.unlock();
    return on;
}

void Paula::apply(PaulaMixer& mixer) {
    Channel taken[kChannels];
    busy_.lock();
    for (u32 i = 0; i < kChannels; ++i) {
        taken[i] = channels_[i];
        channels_[i].started = false;
        channels_[i].stopped = false;
        channels_[i].looped = false;
        channels_[i].tuned = false;
    }
    busy_.unlock();
    for (u32 i = 0; i < kChannels; ++i) {
        play(mixer, i, taken[i]);
    }
}

// The mixer's voices keep the period and volume the registers gave them, so
// that a block that starts does not take them from the buffer.
void Paula::play(PaulaMixer& mixer, u32 index, const Channel& c) {
    // A program starts a note by turning DMA off and on again a few lines
    // later, and the two may be seen apart: the level holds between them.
    if (c.started) {
        mixer.stop(index);
    } else if (c.stopped && !c.on) {
        mixer.hold(index);
    }
    if (c.tuned || c.started) {
        mixer.set_period_volume(index, c.period, c.volume);
    }
    if (!c.on) {
        return;
    }
    const Played loop{c.location, bytes_of(c.length)};
    PaulaMixer::Buffer buffer{};
    buffer.keep_voice_settings = true;
    if (c.started) {
        buffer.address = c.start_location;
        buffer.length = bytes_of(c.start_length);
        buffer.cycles = 1;
        (void)mixer.queue(index, buffer);
    } else if (!c.looped || (loop.location == loops_[index].location &&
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
