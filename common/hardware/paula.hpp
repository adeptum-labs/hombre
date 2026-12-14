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

#include "chip_lock.hpp"
#include "paula_filter.hpp"
#include "paula_mixer.hpp"

// Paula's four sound channels as a program drives them through AUDxLC,
// AUDxLEN, AUDxPER, AUDxVOL and the audio bits of DMACON. The processor's
// writes come from any processor and are kept under a lock of the chip's
// own, each with the time it was made at; the sound card's pump has a mixer
// of its own play them at those times, a little behind the clock, and the
// card's buffer then plays the frames ahead of the beam. A program that
// turns a channel's DMA off and on again a few lines later to start a note
// is heard so, and not with the level held until the pump's next call.
// What render gives has been through the machine's output filters.
//
// A channel whose DMA goes on copies its location and length at once and
// plays that block; at the end of every block it takes the registers
// again, so a program writes the loop's location and length once the block
// is playing. The end of each block is worked out on the clock from its
// length and period, so a write lands in the block it was made in. A
// channel whose DMA goes off falls silent. A period takes effect at once
// and moves the end of the block that plays; a volume takes effect at once
// rather than at the next word.
//
// TODO: the audio interrupts, channel modulation (ADKCON) and the CPU
// feeding AUDxDAT.

namespace hombre {

class Paula {
public:
    static constexpr u32 kChannels = PaulaMixer::kVoices;
    static constexpr u32 AUD0LCH = 0x0A0;
    static constexpr u32 kChannelStride = 0x10;
    static constexpr u32 kLastRegister = 0x0DF;
    static constexpr u16 kAudioDma = 0x000F;
    static constexpr u16 kDmaEnable = 0x0200;
    static constexpr u16 kVolumeMask = 0x007F;
    // How far behind the clock render plays the changes, so that a pump
    // that comes a little late still finds every change of the frames it
    // renders made.
    static constexpr u64 kDelayUs = 2000;
    // The most changes kept for the mixer; past that the oldest are lost.
    static constexpr u32 kChanges = 512;
    static constexpr u8 kLedBit = 0x02;

    // Microseconds, from any processor.
    using ClockFn = u64 (*)(void* ctx);

    // Forgets the clock too.
    void reset();
    // The clock each change is stamped with. Without one every change is
    // stamped 0.
    void set_clock(ClockFn clock, void* ctx);
    // A word written to a register from AUD0LCH up to AUD3's last one. True
    // when the end of a channel's block moved.
    bool write(u32 reg, u16 value);
    // DMACON as it now is, after a write to it.
    void set_dmacon(u16 dmacon);
    // Whether a channel's DMA is on.
    bool playing(u32 channel);
    // CIA-A port A as a program wrote it: its LED bit, low, switches the
    // LED filter in, as it is after a reset.
    void set_port_a(u8 value) {
        __atomic_store_n(&led_filter_, (value & kLedBit) == 0, __ATOMIC_RELAXED);
    }
    // Whether a channel's DMA is on or a change waits for the mixer.
    bool sounding();
    // Brings the mixer up to the registers at once, every change made since
    // the last call in the order it was made.
    void apply(PaulaMixer& mixer);
    // Renders frames into out that follow the ones the last call rendered,
    // each change played at the frame of its time: the frames end kDelayUs
    // before now_us, give or take the pump's jitter, which render follows
    // slowly. Only one processor renders.
    void render(PaulaMixer& mixer, i16* out, u32 frames, u64 now_us);

private:
    static constexpr u32 kPeriodOffset = 0x6;
    // How long a channel that plays the same block over and over goes
    // before the mixer hears of it again, so that its voice, whose step is
    // rounded, keeps to the clock.
    static constexpr u64 kResyncNs = 20'000'000;

    struct Channel {
        u32 location;  // the registers as written
        u16 length;
        u16 period;
        u16 volume;
        bool on;
        u32 block_location;  // the block the DMA took last
        u32 block_bytes;
        u64 reload_ns;    // when the DMA takes the registers next, while on
        u64 recorded_ns;  // when the mixer last heard where the block starts
    };
    // What a change did to its channel.
    enum : u8 {
        kStarted = 1,  // DMA went on: the block it took plays
        kStopped,      // DMA went off
        kReloaded,     // the DMA took the registers at the end of a block
        kTuned,        // a new period or volume
    };
    // One change, with the block its channel plays and its settings.
    struct Change {
        u64 time_us;
        u32 location;
        u32 bytes;
        u16 period;
        u16 volume;
        u8 channel;
        u8 what;
    };

    static u32 bytes_of(u16 length);
    static u16 clamped(u16 period);
    static u64 span_ns(u32 bytes, u16 period);
    // Holding the lock.
    u64 now_ns();
    bool any_on() const;
    void take_block(Channel& c, u64 at_ns);
    void advance(u64 until_ns);
    void reload(u32 index, u64 until_ns);
    void record(u32 index, u8 what, u64 at_ns);
    // Moves the changes made up to until_us, oldest first, to taken_.
    u32 take(u64 until_us);
    void play(PaulaMixer& mixer, const Change& c);

    Channel channels_[kChannels];
    Change changes_[kChanges];
    u32 first_change_;
    u32 change_count_;
    ClockFn clock_;
    void* clock_ctx_;
    ChipLock busy_;
    bool led_filter_;
    // The renderer's own.
    Change taken_[kChanges];
    // How far advance has worked the channels out, never back.
    u64 advanced_ns_;
    // The end of the frames render rendered last, in 1/48 microseconds,
    // when timed_.
    u64 rendered_;
    bool timed_;
    PaulaFilter filter_;
};

}
