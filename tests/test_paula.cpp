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

#include "hardware/custom_chips.hpp"
#include "hardware/paula.hpp"
#include "check.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u32 AUD0LCH = 0x0A0;
constexpr u32 AUD0LCL = 0x0A2;
constexpr u32 AUD0LEN = 0x0A4;
constexpr u32 AUD0PER = 0x0A6;
constexpr u32 AUD0VOL = 0x0A8;
constexpr u32 AUD0DAT = 0x0AA;
constexpr u32 kAud1 = 0x10;
constexpr u32 kSample = 0x1000;
constexpr u32 kLoop = 0x2000;
constexpr u32 kOther = 0x3000;

// One cycle of a sine, 32 signed bytes that meet at the loop point, so a
// block that repeats has no step of its own.
constexpr i8 kSine[32] = {
    0,    23,   46,   67,   85,   100,  111,  118,  120,  118,  111,
    100,  85,   67,   46,   23,   0,    -23,  -46,  -67,  -85,  -100,
    -111, -118, -120, -118, -111, -100, -85,  -67,  -46,  -23};

// The custom chips with a mixer that records the addresses it reads.
struct Rig {
    Rig() {
        chips.reset();
        mixer.set_reader(read, this);
    }

    static u64 clock(void* ctx) { return static_cast<Rig*>(ctx)->now; }

    // Stamps changes with now from here on.
    void timed() { chips.paula().set_clock(clock, this); }

    // Renders frames that end kDelayUs before now.
    void render_timed(u32 frames) {
        std::vector<i16> out(frames * 2);
        chips.paula().render(mixer, out.data(), frames, now);
    }

    static i8 read(void* ctx, u32 address) {
        static_cast<Rig*>(ctx)->reads.push_back(address);
        return 1;
    }

    void location(u32 channel, u32 address, u16 words) {
        chips.write_word(AUD0LCH + channel * kAud1, static_cast<u16>(address >> 16));
        chips.write_word(AUD0LCL + channel * kAud1, static_cast<u16>(address));
        chips.write_word(AUD0LEN + channel * kAud1, words);
    }

    void note(u32 channel, u32 address, u16 words) {
        location(channel, address, words);
        chips.write_word(AUD0PER + channel * kAud1, 124);
        chips.write_word(AUD0VOL + channel * kAud1, 64);
    }

    void apply() { chips.paula().apply(mixer); }

    void render(u32 frames) {
        std::vector<i16> out(frames * 2);
        PaulaMixer::Events events;
        for (u32 done = 0; done < frames;) {
            events.clear();
            done += mixer.render(out.data() + done * 2, frames - done, events);
        }
    }

    // Whether every read from the index on lies in the bytes from start.
    bool all_reads_within(usize from, u32 start, u32 bytes) const {
        for (usize i = from; i < reads.size(); ++i) {
            if (reads[i] < start || reads[i] >= start + bytes) {
                return false;
            }
        }
        return true;
    }

    usize first_read_of(u32 start) const {
        for (usize i = 0; i < reads.size(); ++i) {
            if (reads[i] == start) {
                return i;
            }
        }
        return reads.size();
    }

    CustomChips chips{};
    PaulaMixer mixer;
    std::vector<u32> reads;
    u64 now = 0;
};

// The custom chips and a mixer whose reader returns the bytes kept for each
// address, so that the output follows what a channel plays.
struct SampleRig {
    SampleRig() {
        chips.reset();
        mixer.set_reader(read, this);
    }

    static u64 clock(void* ctx) { return static_cast<SampleRig*>(ctx)->now; }

    void timed() { chips.paula().set_clock(clock, this); }

    static i8 read(void* ctx, u32 address) {
        SampleRig& r = *static_cast<SampleRig*>(ctx);
        r.reads.push_back(address);
        return r.memory[address % static_cast<u32>(r.memory.size())];
    }

    void location(u32 channel, u32 address, u16 words) {
        chips.write_word(AUD0LCH + channel * kAud1, static_cast<u16>(address >> 16));
        chips.write_word(AUD0LCL + channel * kAud1, static_cast<u16>(address));
        chips.write_word(AUD0LEN + channel * kAud1, words);
    }

    // Renders frames that end kDelayUs before now, appending them.
    void render_into(u32 frames, std::vector<i16>& out) {
        const usize at = out.size();
        out.resize(at + frames * 2);
        chips.paula().render(mixer, out.data() + at, frames, now);
    }

    CustomChips chips{};
    PaulaMixer mixer;
    std::vector<i8> memory = std::vector<i8>(0x10000);
    std::vector<u32> reads;
    u64 now = 0;
};

// A channel turned off and on again 300 microseconds later holds its level
// for the 15 frames between, and plays the new block from the frame of the
// start: the changes play at their times, not when the mixer looks.
void a_quick_restart_is_heard_at_its_time() {
    Rig r;
    r.timed();
    r.now = 1000;
    r.note(0, kSample, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    r.now = 5000;
    r.chips.write_word(CustomChips::DMACON, 0x0001);
    r.now = 5300;
    r.location(0, kOther, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8001);
    // The first call renders the 10 milliseconds up to kDelayUs before now.
    r.now = 10000 + Paula::kDelayUs;
    r.render_timed(480);
    // Frames 48 to 239 of the first block, none while held, then the new
    // one from frame 255.
    CHECK_EQ(r.reads.front(), kSample);
    CHECK_EQ(r.first_read_of(kOther), 192u);
    CHECK_EQ(r.reads.size(), 192u + (480u - 255u));
    CHECK(r.all_reads_within(192, kOther, 8));
}

// Calls that follow each other render frames that follow each other: a
// change waits for the call whose frames hold its time. After a long pause,
// as when the stream starts again, the frames start over at the clock.
void the_frames_follow_the_clock() {
    Rig r;
    r.timed();
    r.now = 102000;
    r.render_timed(48);
    r.now = 102500;
    r.note(0, kSample, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    for (const u64 now : {103000, 104000}) {
        r.now = now;
        r.render_timed(48);
        CHECK(!r.mixer.playing(0));
        CHECK(r.chips.paula().sounding());
    }
    // The frames from 102000 to 103000: the note from 500 microseconds in.
    r.now = 105000;
    r.render_timed(48);
    CHECK(r.mixer.playing(0));
    CHECK_EQ(r.reads.size(), 24u);
    r.now += 1000000;
    r.chips.write_word(CustomChips::DMACON, 0x0001);
    r.now += 3000;
    r.render_timed(48);
    CHECK(r.mixer.held(0));
    CHECK(!r.chips.paula().sounding());
}

void counters_report_resyncs_and_dropped_changes() {
    Rig r;
    r.timed();
    r.now = 102000;
    r.render_timed(48);
    CHECK_EQ(r.chips.paula().counters().resyncs, 0u);
    r.now = 102500;
    r.render_timed(48);
    CHECK_EQ(r.chips.paula().counters().resyncs, 0u);
    r.now += 200000;
    r.render_timed(48);
    CHECK_EQ(r.chips.paula().counters().resyncs, 1u);

    Rig dropped;
    for (u32 i = 0; i < Paula::kChanges; ++i) {
        dropped.chips.write_word(AUD0VOL, static_cast<u16>(i % 60));
    }
    CHECK_EQ(dropped.chips.paula().counters().changes_dropped, 0u);
    dropped.chips.write_word(AUD0VOL, 0);
    CHECK_EQ(dropped.chips.paula().counters().changes_dropped, 1u);
}

// Changes not taken by a mixer are kept up to a limit, past which the
// oldest go; the newest are still played.
void the_newest_changes_are_kept() {
    Rig r;
    r.note(0, kSample, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    for (u32 i = 0; i < Paula::kChanges * 2; ++i) {
        r.chips.write_word(AUD0VOL, static_cast<u16>(i % 60));
    }
    r.apply();
    CHECK_EQ(r.mixer.volume(0), (Paula::kChanges * 2 - 1) % 60);
    CHECK(r.chips.paula().sounding());
    r.chips.write_word(CustomChips::DMACON, 0x0001);
    r.apply();
    CHECK(!r.chips.paula().sounding());
}

// DMA on copies the location and length: the block plays once, and then
// the location and length written after it, over and over, from the frame
// the block ends at on the clock.
void the_block_plays_once_then_the_loop_written_after_it() {
    Rig r;
    r.timed();
    r.now = 1000;
    r.note(0, kSample, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    r.location(0, kLoop, 1);
    r.now = 2000 + Paula::kDelayUs;
    r.render_timed(48);  // 1000 to 2000 microseconds
    CHECK_EQ(r.reads.front(), kSample);
    const usize loop = r.first_read_of(kLoop);
    CHECK(loop < r.reads.size());
    CHECK_EQ(r.reads[loop - 1], kSample + 7);
    CHECK(r.all_reads_within(loop, kLoop, 2));
}

// A loop written while the last one plays takes over once its block is
// through, not in the middle of it.
void a_new_loop_follows_the_block_that_plays() {
    Rig r;
    r.timed();
    r.now = 1000;
    r.note(0, kSample, 2);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    r.location(0, kLoop, 8);
    r.now = 1400;  // kLoop plays from about 1139
    r.location(0, kOther, 1);
    r.now = 2000 + Paula::kDelayUs;
    r.render_timed(48);
    const usize other = r.first_read_of(kOther);
    CHECK(other > 0 && other < r.reads.size());
    CHECK_EQ(r.reads[other - 1], kLoop + 15);
    CHECK(r.all_reads_within(other, kOther, 2));
}

VideoNow at(u64 us) {
    VideoNow video{};
    video.now_us = us;
    return video;
}

u64 ns_of(u64 clocks) {
    return clocks * 1'000'000'000 / timing_of(g_video_timing.standard()).colour_clock_hz;
}

u64 us_up(u64 ns) { return (ns + 999) / 1000; }

u16 audio_requests(Rig& r) {
    return r.chips.read_word(CustomChips::INTREQR, at(r.now)) & CustomChips::kAudioInterrupts;
}

// The length in nanoseconds of 100 words at period 124, as block_of_100 has.
u64 span_of_100() { return ns_of(200 * 124); }

// Channel 0 started at 1000 microseconds on a block of 100 words.
void block_of_100(Rig& r) {
    r.timed();
    r.now = 1000;
    r.note(0, kSample, 100);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
}

// Reads the first request and acknowledges it.
void take_first_request(Rig& r) {
    r.now = us_up(1'000'000 + ns_of(227));
    CHECK_EQ(audio_requests(r), 0x0080);
    r.chips.write_word(CustomChips::INTREQ, 0x0080);
}

// The first word's fetch asks for the interrupt within a line of DMA on,
// and every block after it as it starts: the end of the one before.
void a_channel_asks_as_each_block_starts() {
    Rig r;
    block_of_100(r);
    const u64 first = us_up(1'000'000 + ns_of(227));
    const u64 second = us_up(1'000'000 + span_of_100());
    CHECK_EQ(r.chips.paula().request_due_us(0), first);
    r.now = first - 1;
    CHECK_EQ(audio_requests(r), 0);
    take_first_request(r);
    CHECK_EQ(audio_requests(r), 0);
    CHECK_EQ(r.chips.paula().request_due_us(0), second);
    r.now = second;
    CHECK_EQ(audio_requests(r), 0x0080);
}

void requests_nobody_saw_are_one() {
    Rig r;
    block_of_100(r);
    take_first_request(r);
    r.now = 1000 + us_up(span_of_100() * 11 / 2);
    CHECK_EQ(audio_requests(r), 0x0080);
    r.chips.write_word(CustomChips::INTREQ, 0x0080);
    CHECK_EQ(audio_requests(r), 0);
    CHECK_EQ(r.chips.paula().request_due_us(0), us_up(1'000'000 + 6 * span_of_100()));
}

// What is left of the block plays at the new period.
void a_period_moves_the_next_request() {
    Rig r;
    block_of_100(r);
    take_first_request(r);
    r.now = 4000;
    r.chips.write_word(AUD0PER, 248);
    CHECK_EQ(r.chips.paula().request_due_us(0),
             us_up(4'000'000 + (1'000'000 + span_of_100() - 4'000'000) * 248 / 124));
}

void dma_off_ends_the_requests() {
    for (const bool first_taken : {false, true}) {
        Rig r;
        block_of_100(r);
        if (first_taken) {
            take_first_request(r);
        }
        r.chips.write_word(CustomChips::DMACON, 0x0001);
        CHECK_EQ(r.chips.paula().request_due_us(0), ~0ull);
        r.now = 100000;
        CHECK_EQ(audio_requests(r), 0);
    }
}

void other_channels_ask_with_their_own_bits() {
    Rig r;
    r.timed();
    r.note(2, kSample, 100);
    r.chips.write_word(CustomChips::DMACON, 0x8204);
    r.now = us_up(ns_of(227));
    CHECK_EQ(audio_requests(r), 0x0200);
}

void a_word_written_with_dma_off_plays_and_asks_for_the_next() {
    Rig r;
    r.timed();
    r.now = 1000;
    r.chips.write_word(AUD0PER, 400);
    r.chips.write_word(AUD0VOL, 64);
    r.chips.write_word(AUD0DAT, 0x7F80);
    r.apply();
    i16 frame[2];
    PaulaMixer::Events events;
    CHECK_EQ(r.mixer.render(frame, 1, events), 1u);
    CHECK_EQ(frame[0], 127 * 64 * 2);
    CHECK_EQ(audio_requests(r), 0x0080);
    r.chips.write_word(CustomChips::INTREQ, 0x0080);
    r.chips.write_word(AUD0DAT, 0x1020);
    CHECK_EQ(audio_requests(r), 0);
    r.now = 1000 + us_up(ns_of(800)) + 1;
    CHECK_EQ(audio_requests(r), 0x0080);
    // Nobody acknowledges the second word's request: the channel stops.
    r.now = 2000 + Paula::kDelayUs;
    r.render_timed(48);
    CHECK(r.mixer.held(0));
    CHECK(!r.chips.paula().sounding());
}

// An acknowledge after a word ended finds its request still pending.
void a_late_acknowledge_does_not_keep_a_word_playing() {
    Rig r;
    r.timed();
    r.now = 1000;
    r.chips.write_word(AUD0PER, 400);
    r.chips.write_word(AUD0DAT, 0x7F80);
    CHECK_EQ(audio_requests(r), 0x0080);
    r.now = 2000;
    r.chips.write_word(CustomChips::INTREQ, 0x0080);
    CHECK_EQ(audio_requests(r), 0);
    CHECK_EQ(r.chips.paula().request_due_us(0), ~0ull);
}

void a_word_written_while_dma_plays_starts_nothing() {
    Rig r;
    block_of_100(r);
    take_first_request(r);
    r.chips.write_word(AUD0DAT, 0x7F80);
    CHECK_EQ(audio_requests(r), 0);
    CHECK_EQ(r.chips.paula().request_due_us(0), us_up(1'000'000 + span_of_100()));
}

// Clearing the channel's bit, or DMAEN, silences it; the period and volume
// written while it plays go to the voice, a volume above 64 as 64.
void dma_off_stops_and_writes_tune_the_voice() {
    Rig r;
    r.note(0, kSample, 4);
    r.note(1, kLoop, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8203);
    r.apply();
    CHECK(r.mixer.playing(0));
    CHECK(r.mixer.playing(1));
    CHECK(r.chips.paula().playing(1));
    r.chips.write_word(AUD0PER, 428);
    r.chips.write_word(AUD0VOL, 32);
    r.apply();
    CHECK_EQ(r.mixer.period(0), 428u);
    CHECK_EQ(r.mixer.volume(0), 32u);
    r.chips.write_word(AUD0VOL, 0x47);
    r.apply();
    CHECK_EQ(r.mixer.volume(0), 64u);

    r.chips.write_word(CustomChips::DMACON, 0x0001);
    r.apply();
    CHECK(r.mixer.held(0));
    CHECK(r.mixer.playing(1) && !r.mixer.held(1));
    r.chips.write_word(CustomChips::DMACON, 0x0200);
    r.apply();
    CHECK(r.mixer.held(1));
    CHECK(!r.chips.paula().playing(1));
    // The channel bit alone does nothing without DMAEN.
    r.chips.write_word(CustomChips::DMACON, 0x8001);
    r.apply();
    CHECK(r.mixer.held(0));
    // A hold ends by itself.
    static i16 out[2 * (PaulaMixer::kOutputRate / 10)];
    PaulaMixer::Events events;
    CHECK_EQ(r.mixer.render(out, PaulaMixer::kOutputRate / 10, events),
             PaulaMixer::kOutputRate / 10);
    CHECK(!r.mixer.playing(0));
    CHECK(!r.mixer.playing(1));
    r.chips.write_word(CustomChips::DMACON, 0x8200);
    r.apply();
    CHECK(r.mixer.playing(0));
}

// A stop and a start before the mixer looks start the block again from the
// location written meanwhile; a length of 0 plays 65536 words.
void a_restart_plays_the_new_block_and_length_zero_is_long() {
    Rig r;
    r.note(0, kSample, 4);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    r.apply();
    r.render(10);
    r.chips.write_word(CustomChips::DMACON, 0x0001);
    r.note(0, kOther, 0);
    r.chips.write_word(CustomChips::DMACON, 0x8001);
    r.apply();
    r.reads.clear();
    r.render(2000);
    CHECK_EQ(r.reads.front(), kOther);
    CHECK(r.all_reads_within(0, kOther, 2000));
    CHECK(r.reads.back() > kOther + 1000);
}

// The largest step between two frames of the same channel.
u32 largest_step(const std::vector<i16>& samples) {
    u32 largest = 0;
    for (usize i = 2; i < samples.size(); ++i) {
        const i32 diff = static_cast<i32>(samples[i]) - static_cast<i32>(samples[i - 2]);
        const u32 step = static_cast<u32>(diff < 0 ? -diff : diff);
        largest = step > largest ? step : largest;
    }
    return largest;
}

// A shift of the mapping makes the frames catch up with the clock while
// Paula's 20 ms resyncs of a looping block leave its voice where it is.
void a_mapping_shift_keeps_a_looping_block_smooth() {
    const auto run = [](bool shifted) {
        SampleRig r;
        r.timed();
        for (u32 i = 0; i < 32; ++i) {
            r.memory[kLoop + i] = kSine[i];
        }
        r.now = 1000;
        r.location(0, kLoop, 16);
        r.chips.write_word(AUD0PER, 428);
        r.chips.write_word(AUD0VOL, 64);
        r.chips.write_word(CustomChips::DMACON, 0x8201);
        std::vector<i16> samples;
        r.now = 99000;
        for (u32 call = 0; call < 200; ++call) {
            r.now += 1000;
            if (shifted && call == 60) {
                r.now += 417;
            }
            r.render_into(48, samples);
        }
        const PaulaCounters counters = r.chips.paula().counters() + r.mixer.counters();
        CHECK_EQ(counters.follow_restarts, 0u);
        return samples;
    };
    const std::vector<i16> reference = run(false);
    const std::vector<i16> shifted = run(true);
    const u32 reference_step = largest_step(reference);
    CHECK(reference_step > 0);
    CHECK(largest_step(shifted) <= reference_step);
}

// A resync jumps the frames to the clock without clearing the output
// filter, whose steady level would otherwise climb from silence.
void resync_jumps_to_the_clock_keeping_the_filter() {
    SampleRig r;
    r.timed();
    for (u32 i = 0; i < 32; ++i) {
        r.memory[kLoop + i] = 100;
    }
    r.now = 1000;
    r.location(0, kLoop, 16);
    r.chips.write_word(AUD0PER, 428);
    r.chips.write_word(AUD0VOL, 64);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    std::vector<i16> samples;
    r.now = 99000;
    for (u32 call = 0; call < 20; ++call) {
        r.now += 1000;
        r.render_into(48, samples);
    }
    // Voice 0 plays on the left channel, where the level is heard.
    const i16 level = samples[samples.size() - 2];
    CHECK(level > 0);
    const i32 tolerance = level / 10;

    r.chips.paula().resync();
    const u32 before = r.chips.paula().counters().resyncs;
    r.now += 30000;
    std::vector<i16> after;
    r.render_into(48, after);
    CHECK(after[0] >= level - tolerance && after[0] <= level + tolerance);
    CHECK_EQ(r.chips.paula().counters().resyncs, before + 1u);

    const u32 before_far = r.chips.paula().counters().resyncs;
    r.now += 200000;
    std::vector<i16> far;
    r.render_into(48, far);
    CHECK(far[0] >= level - tolerance && far[0] <= level + tolerance);
    CHECK_EQ(r.chips.paula().counters().resyncs, before_far + 1u);
}

// ringing stays true through a held level's ramp out and the output
// filter's decay, so the sound path renders the tail instead of cutting it.
void ringing_follows_the_tail() {
    Paula fresh{};
    CHECK(!fresh.ringing());
    fresh.reset();
    CHECK(!fresh.ringing());

    SampleRig r;
    r.timed();
    for (u32 i = 0; i < 32; ++i) {
        r.memory[kLoop + i] = 100;
    }
    r.now = 1000;
    r.location(0, kLoop, 16);
    r.chips.write_word(AUD0PER, 428);
    r.chips.write_word(AUD0VOL, 64);
    r.chips.write_word(CustomChips::DMACON, 0x8201);

    std::vector<i16> samples;
    r.now = 99000;
    for (u32 call = 0; call < 10; ++call) {
        r.now += 10000;
        r.render_into(480, samples);
        CHECK(r.chips.paula().ringing());
    }

    const u64 off_us = r.now;
    r.chips.write_word(CustomChips::DMACON, 0x0001);
    const i16 before_off = samples[samples.size() - 2];
    samples.clear();
    u64 off_at = 0;
    for (u32 call = 0; call < 200; ++call) {
        r.now += 10000;
        r.render_into(480, samples);
        if (!r.chips.paula().ringing()) {
            off_at = r.now - off_us;
            break;
        }
    }
    CHECK(off_at >= 150000 && off_at <= 1000000);

    u32 worst_step = 0;
    i32 previous = before_off;
    for (usize i = 0; i < samples.size(); i += 2) {
        const i32 current = samples[i];
        const i32 diff = current > previous ? current - previous : previous - current;
        worst_step = static_cast<u32>(diff) > worst_step ? static_cast<u32>(diff) : worst_step;
        previous = current;
    }
    CHECK(worst_step <= 200);
    CHECK(samples.size() >= 4);
    for (usize i = samples.size() - 4; i < samples.size(); ++i) {
        CHECK_EQ(samples[i], 0);
    }
}

}  // namespace

int main() {
    the_block_plays_once_then_the_loop_written_after_it();
    a_new_loop_follows_the_block_that_plays();
    dma_off_stops_and_writes_tune_the_voice();
    a_restart_plays_the_new_block_and_length_zero_is_long();
    a_quick_restart_is_heard_at_its_time();
    the_frames_follow_the_clock();
    counters_report_resyncs_and_dropped_changes();
    a_mapping_shift_keeps_a_looping_block_smooth();
    resync_jumps_to_the_clock_keeping_the_filter();
    the_newest_changes_are_kept();
    a_channel_asks_as_each_block_starts();
    requests_nobody_saw_are_one();
    a_period_moves_the_next_request();
    dma_off_ends_the_requests();
    other_channels_ask_with_their_own_bits();
    a_word_written_with_dma_off_plays_and_asks_for_the_next();
    a_late_acknowledge_does_not_keep_a_word_playing();
    a_word_written_while_dma_plays_starts_nothing();
    ringing_follows_the_tail();
    return check::finish("test_paula");
}
