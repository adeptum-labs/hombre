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

#include "../audio_stats.hpp"
#include "../types.hpp"

#include "chip_lock.hpp"
#include "paula_filter.hpp"
#include "paula_mixer.hpp"
#include "relaxed.hpp"

// Paula's four sound channels as a program drives them through AUDxLC,
// AUDxLEN, AUDxPER, AUDxVOL, AUDxDAT and the audio bits of DMACON. The
// processor's writes come from any processor and are kept under a lock of
// the chip's own, each with the time it was made at; the sound card's pump
// has a mixer of its own play them at those times, a little behind the
// clock, and the card's buffer then plays the frames ahead of the beam. The
// frames follow the clock slowly and start over at it when the pump says
// its fill restarted or its stream started again. A program that turns a
// channel's DMA off and on again a few lines later to start a note is heard
// so, and not with the level held until the pump's next call.
// What render gives has been through the machine's output filters.
//
// A channel whose DMA goes on copies its location and length at once and
// plays that block; at the end of every block it takes the registers
// again, so a program writes the loop's location and length once the block
// is playing. The end of each block is worked out on the clock from its
// length and period, so a write lands in the block it was made in. The
// first word's fetch, and every later copy of the registers, asks for the
// channel's interrupt, AUD0 to AUD3 in INTREQ: the request is due from its
// time on and set in INTREQ when a register is read or the interrupt is
// delivered, as the blitter's is. A channel whose DMA goes off falls
// silent. A period takes effect at once and moves the end of the block
// that plays; a volume takes effect at once rather than at the next word.
//
// With its DMA off, a word written to AUDxDAT of an idle channel whose
// request is not pending plays and asks for the next one at once. At the
// end of each word the channel plays the newest word written if the last
// request was acknowledged, and stops if it was not.
//
// TODO: channel modulation (ADKCON).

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
    // AUD0's bit in INTREQ; AUD1 to AUD3 follow it.
    static constexpr u16 kFirstRequest = 0x0080;

    // Microseconds, from any processor.
    using ClockFn = u64 (*)(void* ctx);

    // Forgets the clock too.
    void reset();
    // The clock each change is stamped with. Without one every change is
    // stamped 0.
    void set_clock(ClockFn clock, void* ctx);
    // A word written to a register from AUD0LCH up to AUD3's last one. True
    // when a channel's next request moved.
    bool write(u32 reg, u16 value);
    // Whether a write to reg can move a channel's next request.
    static constexpr bool moves_requests(u32 reg) {
        const u32 offset = (reg - AUD0LCH) % kChannelStride;
        return reg >= AUD0LCH && reg <= kLastRegister &&
               (offset == kPeriodOffset || offset == kDataOffset);
    }
    // INTREQ, which tells whether a word's request still waits.
    void set_requests(Relaxed<u16>* intreq) { requests_ = intreq; }
    // Ends the words whose time has passed, before a write to INTREQ
    // acknowledges their requests.
    void catch_up();
    // Sets in intreq the requests of the blocks that started by until_us,
    // as a register read or the interrupt that delivers them does. From any
    // processor.
    void raise_requests(Relaxed<u16>& intreq, u64 until_us);
    // The requests that have come by now_us and are not raised yet. Without
    // the lock, from any processor.
    u16 requests_due(u64 now_us);
    // When the channel's next request comes, in whole microseconds rounded
    // up; one that came and is not raised yet is due at the time it came.
    // ~0 for none. Without the lock.
    u64 request_due_us(u32 channel) { return due_us_[channel % kChannels].load(); }
    // DMACON as it now is, after a write to it.
    void set_dmacon(u16 dmacon);
    // Whether a channel's DMA is on.
    bool playing(u32 channel);
    // CIA-A port A as a program wrote it: its LED bit, low, switches the
    // LED filter in, as it is after a reset.
    void set_port_a(u8 value) {
        __atomic_store_n(&led_filter_, (value & kLedBit) == 0, __ATOMIC_RELAXED);
    }
    // The counts of resyncs and dropped changes, from any processor.
    PaulaCounters counters() const {
        PaulaCounters out{};
        out.follow_restarts = __atomic_load_n(&counters_.follow_restarts, __ATOMIC_RELAXED);
        out.hold_expiries = __atomic_load_n(&counters_.hold_expiries, __ATOMIC_RELAXED);
        out.resyncs = __atomic_load_n(&counters_.resyncs, __ATOMIC_RELAXED);
        out.changes_dropped = __atomic_load_n(&counters_.changes_dropped, __ATOMIC_RELAXED);
        return out;
    }
    // Whether a channel's DMA is on or a word plays, or a change waits for
    // the mixer.
    bool sounding();
    // Whether the last render may still give sound: the mixer is active or
    // the output filter has not settled. Used so that the sound path goes on
    // rendering while a held level ramps out and the filter decays, instead
    // of cutting the tail. From any processor.
    bool ringing() const { return __atomic_load_n(&ringing_, __ATOMIC_RELAXED); }
    // Brings the mixer up to the registers at once, every change made since
    // the last call in the order it was made.
    void apply(PaulaMixer& mixer);
    // For the sound card's pump, called when its fill restarted or its stream
    // started again: the next render jumps the mapping to the clock at once
    // instead of following it slowly. Safe from any processor.
    void resync();
    // Renders frames into out that follow the ones the last call rendered,
    // each change played at the frame of its time: the frames end kDelayUs
    // before now_us, give or take the pump's jitter, which render follows
    // slowly, by at most four frames a call, and which it jumps to at once
    // after resync() or when further than 50 ms off. The output filter keeps
    // its state across a jump. Only one processor renders.
    void render(PaulaMixer& mixer, i16* out, u32 frames, u64 now_us);

private:
    static constexpr u32 kPeriodOffset = 0x6;
    static constexpr u32 kDataOffset = 0xA;
    static constexpr u64 kNever = ~0ull;
    // The first word's fetch after DMA goes on raises the first request,
    // within a line.
    static constexpr u64 kFetchClocks = 227;
    // How long a channel that plays the same block over and over goes
    // before the mixer hears of it again, so that a voice that has left the
    // block is followed back to it.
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
        u64 request_ns;   // the oldest request not raised, kNever for none
        u64 newest_request_ns;
        u64 recorded_ns;  // when the mixer last heard where the block starts
        bool manual;      // a word written to data plays
        u16 data;         // AUDxDAT as written
        u16 word;         // the word that plays
        u64 word_ns;      // when it ends, kNever while none plays
    };
    // What a change did to its channel.
    enum : u8 {
        kStarted = 1,  // DMA went on: the block it took plays
        kStopped,      // DMA went off
        kReloaded,     // the DMA took the registers at the end of a block
        kTuned,        // a new period or volume
        kWord,         // a word written to AUDxDAT starts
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
        u16 word;
        bool same;
    };

    static u32 bytes_of(u16 length);
    static u16 clamped(u16 period);
    static u64 span_ns(u32 bytes, u16 period);
    static u64 fetch_ns();
    static u64 word_ns(u16 period);
    static u64 next_end(const Channel& c);
    // Holding the lock.
    u64 now_ns();
    bool any_on() const;
    bool request_pending(u32 index) const;
    void end_word(u32 index);
    void take_block(Channel& c, u64 at_ns);
    static void request(Channel& c, u64 at_ns);
    void advance(u64 until_ns);
    void reload(u32 index, u64 until_ns);
    void record(u32 index, u8 what, u64 at_ns, bool same = false);
    void update_due();
    // Moves the changes made up to until_us, oldest first, to taken_.
    u32 take(u64 until_us);
    void play(PaulaMixer& mixer, const Change& c);
    static void bump(u32& counter) {
        __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED);
    }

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
    Relaxed<u64> due_us_[kChannels];
    Relaxed<u64> next_due_us_;
    Relaxed<u16>* requests_;
    // The end of the frames render rendered last, in 1/48 microseconds,
    // when timed_.
    u64 rendered_;
    bool timed_;
    bool resync_;
    bool ringing_;
    PaulaFilter filter_;
    PaulaCounters counters_;
};

}
