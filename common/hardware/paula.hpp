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

#include "../spin_lock.hpp"
#include "paula_mixer.hpp"

// Paula's four sound channels as a program drives them through AUDxLC,
// AUDxLEN, AUDxPER, AUDxVOL and the audio bits of DMACON. The processor's
// writes come from any processor and are kept under a lock of the chip's
// own; the sound card's pump hands what changed since its last call to a
// mixer of its own, which plays ahead of the beam by the card's buffer.
//
// A channel whose DMA goes on copies its location and length at once and
// plays that block; at the end of every block it takes the registers again,
// so a program writes the loop's location and length once the block is
// playing. A channel whose DMA goes off falls silent. A period takes effect
// at once rather than at the next sample, a volume at once rather than at
// the next word.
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

    void reset();
    // A word written to a register from AUD0LCH up to AUD3's last one.
    void write(u32 reg, u16 value);
    // DMACON as it now is, after a write to it.
    void set_dmacon(u16 dmacon);
    // Whether a channel's DMA is on.
    bool playing(u32 channel);
    // Brings the mixer up to the registers: channels started, stopped or
    // given a new period, volume or loop since the last call.
    void apply(PaulaMixer& mixer);

private:
    struct Channel {
        u32 location;
        u16 length;
        u16 period;
        u16 volume;
        bool on;
        // Since the last apply: started from the block the DMA copied,
        // stopped, or given a new location or length while on.
        bool started;
        bool stopped;
        bool looped;
        bool tuned;
        u32 start_location;
        u16 start_length;
    };
    struct Played {
        u32 location;
        u32 bytes;
    };

    static u32 bytes_of(u16 length);
    void play(PaulaMixer& mixer, u32 index, const Channel& c);

    Channel channels_[kChannels]{};
    // The loop each mixer voice has queued or plays, which apply alone uses.
    Played loops_[kChannels]{};
    SpinLock busy_;
};

}
