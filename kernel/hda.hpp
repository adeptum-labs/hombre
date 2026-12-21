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

#include "../common/audio_stats.hpp"
#include "../common/types.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"

// A polled Intel High Definition Audio output driver. This header holds the
// parts that touch no hardware: verb encoding, connection list parsing, ring
// sizes, amplifier settings and the arithmetic that keeps the stream fed.
// The parts that talk to the controller are in hda.cpp and are kernel only.

namespace hombre {

// The stream plays 48 kHz 16-bit stereo frames from a ring of four buffers.
inline constexpr u32 kHdaChannels = 2;
inline constexpr u32 kHdaFrameBytes = kHdaChannels * sizeof(i16);
inline constexpr u32 kHdaBufferFrames = 1024;
inline constexpr u32 kHdaBuffers = 4;
inline constexpr u32 kHdaRingFrames = kHdaBuffers * kHdaBufferFrames;
// Frames kept written ahead of the play position, about 43 ms.
inline constexpr u32 kHdaLeadFrames = 2048;
// Frames just past the play position that the controller may already have
// fetched, twice the stream's FIFO, kept within bounds.
inline constexpr u32 kHdaGuardMinFrames = 64;
inline constexpr u32 kHdaGuardMaxFrames = 128;
constexpr u32 hda_guard_frames(u32 fifo_bytes) {
    const u32 twice = 2 * (fifo_bytes / kHdaFrameBytes);
    const u32 at_least = twice > kHdaGuardMinFrames ? twice : kHdaGuardMinFrames;
    return at_least < kHdaGuardMaxFrames ? at_least : kHdaGuardMaxFrames;
}
// 48 kHz base rate without multiplier or divisor, 16 bits, two channels.
inline constexpr u16 kHdaStreamFormat = 0x0011;
inline constexpr u8 kHdaStreamTag = 1;
inline constexpr u32 kHdaMaxConnections = 32;

static_assert(kHdaGuardMaxFrames < kHdaLeadFrames && kHdaLeadFrames < kHdaRingFrames);

// How long the written frames ahead last: a ring not pumped for longer
// plays what it held before, round and round, so the stream stops instead.
inline constexpr u64 kHdaStallUs = u64{kHdaLeadFrames} * 1000000 / 48000;
// One lap of the ring, about 85 ms, and the fade at the edges of a restarted
// fill, 2 ms.
inline constexpr u64 kHdaRingUs = u64{kHdaRingFrames} * 1000000 / 48000;
inline constexpr u32 kHdaFadeFrames = 96;

// How late a pump is before any processor's tick makes it. A pump is normally
// made at core 0's 4 ms slice end; one 2 ms late makes it on any processor
// whose tick comes first. The delay stays well inside the ring's lead.
inline constexpr u64 kHdaTickPumpUs = 6000;
static_assert(kHdaTickPumpUs + 2000 < u64{kHdaLeadFrames - kHdaGuardMaxFrames} * 1000000 / 48000);

// A clock reading behind the last pump is not late.
constexpr bool hda_pump_late(u64 now_us, u64 pumped_us) {
    return now_us > pumped_us && now_us - pumped_us > kHdaTickPumpUs;
}

// True when now is more than kHdaStallUs past the last pump; a clock behind
// is not due.
constexpr bool hda_watch_due(u64 now_us, u64 pumped_us) {
    return now_us > pumped_us && now_us - pumped_us > kHdaStallUs;
}

// A command for node `node` (0 to 127) of the codec at address `codec` (0 to
// 15) with a 12-bit verb and an 8-bit payload.
constexpr u32 hda_verb(u32 codec, u32 node, u32 verb, u32 payload) {
    return ((codec & 0xFu) << 28) | ((node & 0x7Fu) << 20) | ((verb & 0xFFFu) << 8) |
           (payload & 0xFFu);
}

// A command with a 4-bit verb and a 16-bit payload, the form of
// SET_CONVERTER_FORMAT and SET_AMP_GAIN_MUTE.
constexpr u32 hda_verb16(u32 codec, u32 node, u32 verb, u32 payload) {
    return ((codec & 0xFu) << 28) | ((node & 0x7Fu) << 20) | ((verb & 0xFu) << 16) |
           (payload & 0xFFFFu);
}

struct HdaConnections {
    u16 nodes[kHdaMaxConnections];
    u32 count;
};

// Appends `entries` connection list entries packed into one
// GET_CONNECTION_LIST_ENTRY response, the first in the low bits: up to four
// 8-bit entries in the short form, up to two 16-bit entries in the long
// form. An entry flagged as a range stands for every node after the
// previous entry up to its own. Nodes past kHdaMaxConnections are dropped.
constexpr void hda_add_connections(HdaConnections& list, u32 response, u32 entries,
                                   bool long_form) {
    const u32 width = long_form ? 16 : 8;
    const u32 range_flag = 1u << (width - 1);
    for (u32 i = 0; i < entries && i * width < 32; ++i) {
        const u32 entry = (response >> (i * width)) & ((1u << width) - 1);
        const u32 node = entry & (range_flag - 1);
        const bool range = (entry & range_flag) != 0 && list.count != 0;
        for (u32 next = range ? list.nodes[list.count - 1] + 1u : node;
             next <= node && list.count < kHdaMaxConnections; ++next) {
            list.nodes[list.count++] = static_cast<u16>(next);
        }
    }
}

// The SET_AMP_GAIN_MUTE payload that unmutes both channels of the output
// amplifier, or of input amplifier `index`, at 0 dB: the step that the
// amplifier capabilities name as their offset, capped at the last step.
constexpr u32 hda_amp_unmute(u32 amp_caps, bool output, u32 index) {
    const u32 offset = amp_caps & 0x7Fu;
    const u32 last_step = (amp_caps >> 8) & 0x7Fu;
    const u32 gain = offset < last_step ? offset : last_step;
    return (output ? 1u << 15 : 1u << 14) | (3u << 12) | ((index & 0xFu) << 8) | gain;
}

struct HdaRingSize {
    u8 code;
    u32 entries;
};

// The size to select for the CORB or the RIRB from CORBSIZE or RIRBSIZE,
// whose bits 4 to 6 offer 2, 16 and 256 entries and whose bits 1:0 select
// one. The largest offer wins; a register that offers none keeps its
// selection.
constexpr HdaRingSize hda_ring_size(u8 size_register) {
    constexpr u32 entries[] = {2, 16, 256};
    const u8 selected = size_register & 3u;
    u8 code = selected < 3 ? selected : 0;
    for (u8 offer = 0; offer < 3; ++offer) {
        if ((size_register & (0x10u << offer)) != 0) {
            code = offer;
        }
    }
    return HdaRingSize{code, entries[code]};
}

struct HdaSpan {
    u32 start;
    u32 frames;
    bool restarted;
};

// What to write next, from the ring frame the controller plays (`play`) and
// the ring frame the last write ended before (`write`). Writing runs up to
// kHdaLeadFrames past `play`. When fewer than `guard` written frames are
// left ahead of `play`, or `play` has overtaken `write`, writing restarts
// `guard` frames past `play`: the frames in between are not rewritten and
// play whatever the ring holds there, which is silence when hda_clear_played
// has run.
constexpr HdaSpan hda_fill_span(u32 play, u32 write, u32 guard) {
    const u32 ahead = (write + kHdaRingFrames - play) % kHdaRingFrames;
    if (ahead >= guard && ahead <= kHdaLeadFrames) {
        return HdaSpan{write, kHdaLeadFrames - ahead, false};
    }
    return HdaSpan{(play + guard) % kHdaRingFrames, kHdaLeadFrames - guard, true};
}

// Zeroes the frames from `from` up to but not including `to`, going forward
// and wrapping at the ring end. from == to zeroes nothing; `whole` zeroes
// the entire ring, for a pump so late that the play position went round.
inline void hda_clear_played(i16* ring, u32 from, u32 to, bool whole) {
    if (whole) {
        for (u32 i = 0; i < kHdaRingFrames * kHdaChannels; ++i) {
            ring[i] = 0;
        }
        return;
    }
    for (u32 at = from; at != to; at = (at + 1) % kHdaRingFrames) {
        i16* frame = ring + at * kHdaChannels;
        frame[0] = 0;
        frame[1] = 0;
    }
}

// Scales the first min(frames, fade) frames from `start`, wrapping, by
// i / fade for the i-th, so the first is silent.
inline void hda_fade_in(i16* ring, u32 start, u32 frames, u32 fade) {
    const u32 count = frames < fade ? frames : fade;
    for (u32 i = 0; i < count; ++i) {
        i16* frame = ring + ((start + i) % kHdaRingFrames) * kHdaChannels;
        const i32 scale = static_cast<i32>(i);
        const i32 divisor = static_cast<i32>(fade);
        frame[0] = static_cast<i16>(static_cast<i32>(frame[0]) * scale / divisor);
        frame[1] = static_cast<i16>(static_cast<i32>(frame[1]) * scale / divisor);
    }
}

// Takes the frame just before `at`, wrapping, as the last frame and writes
// `fade` frames from `at` on, wrapping, each scaled by (fade - 1 - k) / fade
// so the tail ends at silence. A later pump that writes from `at` overwrites
// it.
inline void hda_fade_tail(i16* ring, u32 at, u32 fade) {
    const i16* last = ring + ((at + kHdaRingFrames - 1) % kHdaRingFrames) * kHdaChannels;
    const i32 left = last[0];
    const i32 right = last[1];
    for (u32 k = 0; k < fade; ++k) {
        i16* frame = ring + ((at + k) % kHdaRingFrames) * kHdaChannels;
        const i32 scale = static_cast<i32>(fade - 1 - k);
        const i32 divisor = static_cast<i32>(fade);
        frame[0] = static_cast<i16>(left * scale / divisor);
        frame[1] = static_cast<i16>(right * scale / divisor);
    }
}

// The output stream runs while there is sound, and for kHdaStopAfterUs of
// silence after it, so that the ring, which then holds silence only, stops
// without a click; the first sound starts it again.
inline constexpr u64 kHdaStopAfterUs = 1000000;

class HdaRunGate {
public:
    enum class Action : u8 { Keep, Stop, Start };

    // Told at each pump: the time and whether there is sound.
    constexpr Action pump(u64 now_us, bool sound) {
        if (sound) {
            quiet_since_us_ = now_us;
            if (!running_) {
                running_ = true;
                return Action::Start;
            }
            return Action::Keep;
        }
        if (running_ && now_us - quiet_since_us_ >= kHdaStopAfterUs) {
            running_ = false;
            return Action::Stop;
        }
        return Action::Keep;
    }

    constexpr bool running() const { return running_; }

    // The stream was just started; silence counts from now.
    constexpr void started(u64 now_us) {
        running_ = true;
        quiet_since_us_ = now_us;
    }

private:
    bool running_ = false;
    u64 quiet_since_us_ = 0;
};

// One pump renders at a time: the tick can interrupt a pump on the same
// processor, and another processor can pump while it runs. The turn keeps
// when it was taken in the same word, which tells one turn from the next.
class HdaPumpTurn {
public:
    bool enter(u64 now_us = 1) {
        u64 free = 0;
        return __atomic_compare_exchange_n(&since_, &free, now_us == 0 ? 1 : now_us, false,
                                           __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }
    void leave() { __atomic_store_n(&since_, u64{0}, __ATOMIC_RELEASE); }

    // When the turn under way was taken, 0 while it is free.
    u64 since() const { return __atomic_load_n(&since_, __ATOMIC_RELAXED); }

private:
    u64 since_ = 0;
};

// True when a turn the watch has seen since `seen_us` is still under way
// kHdaStallUs later. The turn's own age would not do: a stall of the whole
// machine ages a pump that goes on as soon as it runs again.
constexpr bool hda_pump_stuck(u64 now_us, u64 seen_us) {
    return seen_us != 0 && now_us > seen_us && now_us - seen_us > kHdaStallUs;
}

// Brings up the first High Definition Audio controller (PCI class 0x04,
// subclass 0x03) for polling, finds the first codec with an audio function
// group, drives a speaker or line out pin and a headphone pin through it and
// starts the output stream on the ring, silent at first. Returns false,
// logging why on the serial line, when there is no controller, codec or path
// or a step fails; the controller is then left in reset and its pages are
// given back.
bool hda_init(MmioMapper& mmio, PhysAllocator& pages);

// True once hda_init has started the stream.
bool hda_ready();

// True while the output stream runs: playing, or the silence that stops it.
bool hda_stream_running();

// Stops the stream and the command rings and leaves the controller in
// reset, so it reads and writes no memory from then on, for a warm restart:
// the next kernel's hda_init resets it again. Does nothing without one.
// False when the controller did not enter reset.
bool hda_quiesce();

// When hda_pump last read the play position to fill from, or began while
// the stream is quiet; 0 before the first.
u64 hda_last_pump_us();

// The counts since boot and the largest gap between two pumps since the last
// call, which a call resets; safe from any processor.
HdaCounters hda_take_counters();

// For any processor's timer interrupt: stops a running stream that nobody
// pumped for kHdaStallUs, a task holding the processors or the whole machine
// stuck, so that the last sound does not repeat; the next pump starts it
// again. Safe with interrupts off, and one watcher stops it at a time.
void hda_watch(u64 now_us);

// Stops the stream at once, for a machine that halts or panics: one
// register write, safe anywhere. Does nothing without one.
void hda_silence();

// Writes the hardware report's codec lines: for every codec its vendor,
// device and subsystem ids, and for every function group its type and pins,
// each pin's node id and default configuration, several pins per line. What
// the codecs answered during hda_init is kept even when the setup after it
// failed, so this works without the stream.
void hda_log_codecs();

// Keeps the ring written kHdaLeadFrames ahead of the play position. `fill`
// writes up to `frames` interleaved stereo frames to `out` and returns how
// many it wrote; the rest is written as silence. `resync`, when given, is
// called with ctx before the fill when the fill restarted past the play
// position or the stream started again, so that what fill renders from the
// clock jumps with it. `sound` says whether there is anything to be heard:
// after kHdaStopAfterUs of silence the stream stops, and the first sound
// starts it again. It also follows the headphone jack about ten times a
// second. Call it every few milliseconds: a pump later than the lead less
// the guard, about 40 ms, restarts the fill past the play position and
// plays silence for the missing frames, and after 43 ms the watch stops the
// stream. Does nothing unless hda_ready(), and a call that finds another
// pump under way returns without doing anything.
void hda_pump(u32 (*fill)(void* ctx, i16* out, u32 frames), void* ctx, bool sound,
              void (*resync)(void* ctx) = nullptr);

}
