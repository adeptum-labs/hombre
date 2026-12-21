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

#include "hardware/paula_mixer.hpp"
#include "check.hpp"

#include <vector>

using namespace hombre;
using Mixer = PaulaMixer;

namespace {

// The step the mixer should take per frame, worked out from the definition
// (Paula clock / period / output rate, in 16.16) rather than from its code.
u32 step_of(u32 period) {
    return static_cast<u32>((u64{3579545} << 16) / (u64{period} * 48000));
}

// The first frame, counted from 1, by which a voice has passed bytes bytes.
u32 frame_of(u64 bytes, u32 step) {
    return static_cast<u32>(((bytes << 16) + step - 1) / step);
}

struct Rig {
    Rig() { mixer.set_reader(read, this); }

    static i8 read(void* ctx, u32 address) {
        Rig& r = *static_cast<Rig*>(ctx);
        r.reads.push_back(address);
        return r.memory[address];
    }

    void fill(u32 address, u32 length, i8 value) {
        for (u32 i = 0; i < length; ++i) {
            memory[address + i] = value;
        }
    }

    Mixer mixer;
    std::vector<i8> memory = std::vector<i8>(0x10000);
    std::vector<u32> reads;
};

Mixer::Buffer wave(u32 address, u32 length, u16 period, u16 volume, u32 cycles = 1,
                   u32 tag = 0) {
    Mixer::Buffer b;
    b.address = address;
    b.length = length;
    b.period = period;
    b.volume = volume;
    b.cycles = cycles;
    b.tag = tag;
    return b;
}

struct Frame {
    i16 left;
    i16 right;
};

Frame render_one(Mixer& mixer) {
    Mixer::Events events;
    i16 out[2];
    CHECK_EQ(mixer.render(out, 1, events), 1u);
    CHECK_EQ(events.count, 0u);
    return {out[0], out[1]};
}

struct Seen {
    u32 frame;
    Mixer::Event event;
};

// Renders frames frames one at a time and lists the events with the frame
// they came in, counted from 1.
std::vector<Seen> run_frames(Mixer& mixer, u32 frames) {
    std::vector<Seen> seen;
    Mixer::Events events;
    for (u32 f = 1; f <= frames; ++f) {
        events.clear();
        i16 out[2];
        CHECK_EQ(mixer.render(out, 1, events), 1u);
        for (u32 i = 0; i < events.count; ++i) {
            seen.push_back({f, events.items[i]});
        }
    }
    return seen;
}

void source_bytes_consumed_follow_the_period() {
    for (const u32 period : {428u, 254u}) {
        Rig r;
        Mixer::Events events;
        CHECK(r.mixer.queue(0, wave(0, 20000, static_cast<u16>(period), 64)));
        std::vector<i16> out(2 * 48000);
        CHECK_EQ(r.mixer.render(out.data(), 48000, events), 48000u);
        CHECK_EQ(events.count, 0u);
        // 3579545 / period bytes a second, less what the fixed-point step drops.
        const u32 ideal = 3579545 / period;
        CHECK(r.mixer.byte_position(0) <= ideal);
        CHECK(r.mixer.byte_position(0) + 1 >= ideal);
    }
}

// A PAL machine's Paula counts periods against its own colour clock, so the
// same period plays a little lower than on an NTSC one.
void periods_count_the_colour_clock_of_the_standard() {
    static u64 now = 0;
    g_video_timing.init([](void*) -> u64 { return now; }, nullptr, VideoStandard::Ntsc);
    CHECK(g_video_timing.select(VideoStandard::Pal));
    Rig r;
    Mixer::Events events;
    CHECK(r.mixer.queue(0, wave(0, 20000, 428, 64)));
    std::vector<i16> out(2 * 48000);
    CHECK_EQ(r.mixer.render(out.data(), 48000, events), 48000u);
    // 3546895 / 428 bytes a second.
    const u32 ideal = 3546895 / 428;
    CHECK(r.mixer.byte_position(0) <= ideal);
    CHECK(r.mixer.byte_position(0) + 1 >= ideal);
    g_video_timing.init(nullptr, nullptr, VideoStandard::Ntsc);
}

void periods_below_the_minimum_are_raised() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 4000, 50, 64)));
    CHECK_EQ(r.mixer.period(0), 124u);
    r.mixer.set_period_volume(0, 1, 64);
    CHECK_EQ(r.mixer.period(0), 124u);
    run_frames(r.mixer, 1000);
    CHECK_EQ(r.mixer.byte_position(0), static_cast<u32>(u64{1000} * step_of(124) >> 16));
}

void volume_scales_the_sample() {
    Rig r;
    r.fill(0, 64, 100);
    CHECK(r.mixer.queue(0, wave(0, 64, 428, 64, 0)));
    Frame f = render_one(r.mixer);
    CHECK_EQ(f.left, 100 * 64 * 2);
    CHECK_EQ(f.right, 0);
    r.mixer.set_period_volume(0, 428, 32);
    CHECK_EQ(render_one(r.mixer).left, 100 * 32 * 2);
    r.mixer.set_period_volume(0, 428, 0);
    CHECK_EQ(render_one(r.mixer).left, 0);
    r.mixer.set_period_volume(0, 428, 200);
    CHECK_EQ(r.mixer.volume(0), 64u);
    CHECK_EQ(render_one(r.mixer).left, 100 * 64 * 2);
}

// Each frame plays the bytes for the part of it they are heard in: a byte
// that begins within a frame shares it with the one before, by time. Worked
// out here from the bytes' times rather than from the mixer's code.
void a_frame_shares_the_bytes_heard_in_it() {
    for (const u32 period : {428u, 124u, 1000u}) {
        Rig r;
        constexpr u32 length = 64;
        for (u32 i = 0; i < length; ++i) {
            r.memory[i] = static_cast<i8>((i * 37) % 200 - 100);
        }
        CHECK(r.mixer.queue(0, wave(0, length, static_cast<u16>(period), 64, 0)));
        const double step = double(step_of(period)) / 65536.0;
        for (u32 k = 0; k < 400; ++k) {
            // The frame ends where the voice is at its start, plus a step.
            const double end = k * step;
            double expected = r.memory[static_cast<u32>(end) % length];
            if (k > 0 && static_cast<u32>(end) != static_cast<u32>(end - step)) {
                const double into = end - static_cast<u32>(end);
                const u32 before = (static_cast<u32>(end) + length - 1) % length;
                expected = (r.memory[before] * (step - into) +
                            r.memory[static_cast<u32>(end) % length] * into) / step;
            }
            Mixer::Events events;
            i16 out[2];
            CHECK_EQ(r.mixer.render(out, 1, events), 1u);
            const i32 got = out[0];
            const double want = expected * 64 * 2;
            CHECK(got >= want - 4 && got <= want + 4);
        }
    }
}

void two_full_voices_per_side_reach_full_scale_without_overflow() {
    Rig loud;
    loud.fill(0, 64, 127);
    CHECK(loud.mixer.queue(0, wave(0, 64, 428, 64, 0)));
    CHECK(loud.mixer.queue(3, wave(0, 64, 428, 64, 0)));
    CHECK_EQ(render_one(loud.mixer).left, 127 * 64 * 2 * 2);

    Rig low;
    low.fill(0, 64, -128);
    CHECK(low.mixer.queue(1, wave(0, 64, 428, 64, 0)));
    CHECK(low.mixer.queue(2, wave(0, 64, 428, 64, 0)));
    const Frame f = render_one(low.mixer);
    CHECK_EQ(f.right, -32768);
    CHECK_EQ(f.left, 0);
}

void voices_go_to_the_channel_they_have_on_the_amiga() {
    for (u32 voice = 0; voice < Mixer::kVoices; ++voice) {
        Rig r;
        r.fill(0, 64, 5);
        CHECK(r.mixer.queue(voice, wave(0, 64, 428, 64, 0)));
        const Frame f = render_one(r.mixer);
        const bool left = voice == 0 || voice == 3;
        CHECK_EQ(f.left, left ? 5 * 128 : 0);
        CHECK_EQ(f.right, left ? 0 : 5 * 128);
    }

    Rig r;
    r.fill(0x000, 64, 1);
    r.fill(0x100, 64, 2);
    r.fill(0x200, 64, 4);
    r.fill(0x300, 64, 8);
    for (u32 voice = 0; voice < Mixer::kVoices; ++voice) {
        CHECK(r.mixer.queue(voice, wave(voice * 0x100, 64, 428, 64, 0)));
    }
    const Frame f = render_one(r.mixer);
    CHECK_EQ(f.left, (1 + 8) * 128);
    CHECK_EQ(f.right, (2 + 4) * 128);
}

void two_cycles_play_the_buffer_twice() {
    Rig r;
    constexpr u32 length = 1000;
    const u32 step = step_of(428);
    CHECK(r.mixer.queue(0, wave(0, length, 428, 64, 2, 7)));
    const u32 cycle_frame = frame_of(length, step);
    const u32 finish_frame = frame_of(2 * length, step);
    const std::vector<Seen> seen = run_frames(r.mixer, finish_frame + 10);

    CHECK_EQ(seen.size(), 2u);
    CHECK(seen[0].event.kind == Mixer::EventKind::Cycle);
    CHECK_EQ(seen[0].frame, cycle_frame);
    CHECK_EQ(seen[0].event.tag, 7u);
    CHECK(seen[1].event.kind == Mixer::EventKind::Finished);
    CHECK_EQ(seen[1].frame, finish_frame);
    CHECK_EQ(seen[1].event.tag, 7u);
    CHECK(!r.mixer.playing(0));

    // The second cycle starts again at the first byte, carrying the part
    // of the step that went past the end.
    CHECK_EQ(r.reads.size(), static_cast<usize>(finish_frame));
    for (u32 k = 0; k < finish_frame; ++k) {
        CHECK_EQ(r.reads[k], static_cast<u32>((u64{k} * step >> 16) % length));
    }
}

void a_queued_buffer_follows_without_a_gap() {
    Rig r;
    constexpr u32 length = 500;
    const u32 step = step_of(428);
    CHECK(r.mixer.queue(0, wave(0, length, 428, 64, 1, 1)));
    CHECK(r.mixer.queue(0, wave(0x1000, length, 428, 64, 1, 2)));
    CHECK(r.mixer.has_queued(0));
    CHECK(!r.mixer.queue(0, wave(0x2000, length, 428, 64, 1, 3)));

    const u32 first_end = frame_of(length, step);
    const u32 second_end = frame_of(2 * length, step);
    const std::vector<Seen> seen = run_frames(r.mixer, second_end + 10);

    CHECK_EQ(seen.size(), 3u);
    CHECK(seen[0].event.kind == Mixer::EventKind::Finished);
    CHECK_EQ(seen[0].event.tag, 1u);
    CHECK_EQ(seen[0].frame, first_end);
    CHECK(seen[1].event.kind == Mixer::EventKind::Started);
    CHECK_EQ(seen[1].event.tag, 2u);
    CHECK_EQ(seen[1].frame, first_end);
    CHECK(seen[2].event.kind == Mixer::EventKind::Finished);
    CHECK_EQ(seen[2].event.tag, 2u);
    CHECK_EQ(seen[2].frame, second_end);

    CHECK_EQ(r.reads.size(), static_cast<usize>(second_end));
    for (u32 k = 0; k < second_end; ++k) {
        const u32 passed = static_cast<u32>(u64{k} * step >> 16);
        CHECK_EQ(r.reads[k], k < first_end ? passed : 0x1000 + passed - length);
    }
    CHECK(!r.mixer.has_queued(0));
}

void events_come_in_the_order_they_happen() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 100, 428, 64, 1, 10)));
    CHECK(r.mixer.queue(1, wave(0, 100, 428, 64, 1, 30)));
    CHECK(r.mixer.queue(2, wave(0, 50, 428, 64, 1, 20)));
    Mixer::Events events;
    std::vector<i16> out(2 * 2000);
    CHECK_EQ(r.mixer.render(out.data(), 2000, events), 2000u);
    CHECK_EQ(events.count, 3u);
    // The shortest buffer ends first, and two that end in the same frame
    // are reported in voice order.
    CHECK_EQ(events.items[0].tag, 20u);
    CHECK_EQ(events.items[0].voice, 2u);
    CHECK_EQ(events.items[1].tag, 10u);
    CHECK_EQ(events.items[1].voice, 0u);
    CHECK_EQ(events.items[2].tag, 30u);
    CHECK_EQ(events.items[2].voice, 1u);
}

void render_stops_before_events_could_be_lost() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 2, 124, 64, 0)));
    Mixer::Events events;
    std::vector<i16> out(2 * 1000);
    const u32 done = r.mixer.render(out.data(), 1000, events);
    CHECK(done < 1000);
    CHECK_EQ(events.count, 25u);
    events.clear();
    CHECK(r.mixer.render(out.data(), 1000 - done, events) > 0);
}

void stop_drops_both_buffers() {
    Rig r;
    r.fill(0, 64, 100);
    CHECK(r.mixer.queue(0, wave(0, 64, 428, 64, 0, 1)));
    CHECK(r.mixer.queue(0, wave(0, 64, 428, 64, 1, 2)));
    r.mixer.stop(0);
    CHECK(!r.mixer.playing(0));
    CHECK(!r.mixer.has_queued(0));
    const Frame f = render_one(r.mixer);
    CHECK_EQ(f.left, 0);
    CHECK_EQ(f.right, 0);
    CHECK(run_frames(r.mixer, 10).empty());
    CHECK(r.mixer.queue(0, wave(0, 64, 428, 64, 0, 3)));
    CHECK_EQ(render_one(r.mixer).left, 100 * 64 * 2);
}

void drop_queued_leaves_the_current_buffer_playing() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 100, 428, 64, 1, 1)));
    CHECK(r.mixer.queue(0, wave(0, 100, 428, 64, 1, 2)));
    r.mixer.drop_queued(0);
    CHECK(!r.mixer.has_queued(0));
    const std::vector<Seen> seen = run_frames(r.mixer, 2000);
    CHECK_EQ(seen.size(), 1u);
    CHECK_EQ(seen[0].event.tag, 1u);
    CHECK(!r.mixer.playing(0));
}

void a_paused_voice_keeps_its_place() {
    Rig r;
    r.fill(0, 4000, 100);
    CHECK(r.mixer.queue(0, wave(0, 4000, 428, 64, 0)));
    run_frames(r.mixer, 100);
    const u32 place = r.mixer.byte_position(0);
    CHECK(place > 0);

    r.mixer.pause(1);
    CHECK(r.mixer.paused(0));
    CHECK_EQ(render_one(r.mixer).left, 0);
    run_frames(r.mixer, 100);
    CHECK_EQ(r.mixer.byte_position(0), place);

    r.mixer.resume(1);
    CHECK(!r.mixer.paused(0));
    CHECK_EQ(render_one(r.mixer).left, 100 * 64 * 2);
    CHECK(r.mixer.playing(0));
}

void finish_ends_the_current_buffer_at_once() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 1000, 428, 64, 1, 1)));
    CHECK(r.mixer.queue(0, wave(0, 1000, 428, 64, 1, 2)));
    run_frames(r.mixer, 50);

    Mixer::Events events;
    r.mixer.finish(0, events);
    CHECK_EQ(events.count, 2u);
    CHECK(events.items[0].kind == Mixer::EventKind::Finished);
    CHECK_EQ(events.items[0].tag, 1u);
    CHECK(events.items[1].kind == Mixer::EventKind::Started);
    CHECK_EQ(events.items[1].tag, 2u);
    CHECK_EQ(r.mixer.byte_position(0), 0u);

    events.clear();
    r.mixer.finish(0, events);
    CHECK_EQ(events.count, 1u);
    CHECK_EQ(events.items[0].tag, 2u);
    CHECK(!r.mixer.playing(0));

    events.clear();
    r.mixer.finish(0, events);
    CHECK_EQ(events.count, 0u);
}

void finish_at_cycle_end_lets_the_cycle_run_out() {
    Rig r;
    const u32 step = step_of(428);
    CHECK(r.mixer.queue(0, wave(0, 100, 428, 64, 0, 4)));
    run_frames(r.mixer, 10);
    r.mixer.finish_at_cycle_end(0);
    const std::vector<Seen> seen = run_frames(r.mixer, 2000);
    CHECK_EQ(seen.size(), 1u);
    CHECK(seen[0].event.kind == Mixer::EventKind::Finished);
    CHECK_EQ(seen[0].frame + 10, frame_of(100, step));
    CHECK(!r.mixer.playing(0));
}

void period_and_volume_can_wait_for_the_end_of_the_cycle() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 100, 428, 64, 3, 5)));
    r.mixer.set_period_volume(0, 254, 10, true);
    CHECK_EQ(r.mixer.period(0), 428u);
    CHECK_EQ(r.mixer.volume(0), 64u);
    const std::vector<Seen> seen = run_frames(r.mixer, frame_of(100, step_of(428)));
    CHECK_EQ(seen.size(), 1u);
    CHECK(seen[0].event.kind == Mixer::EventKind::Cycle);
    CHECK_EQ(r.mixer.period(0), 254u);
    CHECK_EQ(r.mixer.volume(0), 10u);
}

void a_buffer_loads_period_and_volume_unless_told_to_keep_them() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0, 100, 254, 30, 1, 1)));
    CHECK_EQ(r.mixer.period(0), 254u);
    CHECK_EQ(r.mixer.volume(0), 30u);

    Mixer::Buffer keeper = wave(0, 100, 428, 64, 1, 2);
    keeper.keep_voice_settings = true;
    CHECK(r.mixer.queue(0, keeper));
    run_frames(r.mixer, frame_of(100, step_of(254)));
    CHECK_EQ(r.mixer.period(0), 254u);
    CHECK_EQ(r.mixer.volume(0), 30u);
}

void unusable_buffers_and_voices_are_refused() {
    Rig r;
    CHECK(!r.mixer.queue(0, wave(0, 0, 428, 64)));
    CHECK(!r.mixer.queue(0, wave(0, 1, 428, 64)));
    CHECK(!r.mixer.queue(Mixer::kVoices, wave(0, 64, 428, 64)));
    CHECK(!r.mixer.playing(0));
    CHECK(r.mixer.queue(0, wave(0, 101, 428, 64)));
    CHECK(r.mixer.playing(0));
    r.mixer.follow(0, wave(0x200, 1, 428, 64));
    r.mixer.follow(Mixer::kVoices, wave(0x200, 64, 428, 64));
    render_one(r.mixer);
    CHECK_EQ(r.reads.back(), 0u);
}

// A voice on the first of two 8-byte blocks, rendered for frames frames.
void play_block(Rig& r, u32 frames) {
    CHECK(r.mixer.queue(0, wave(0x100, 8, 124, 64, 0)));
    run_frames(r.mixer, frames);
    r.reads.clear();
}

void follow_goes_on_from_a_cycle_just_begun() {
    Rig r;
    play_block(r, frame_of(8, step_of(124)));
    r.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    run_frames(r.mixer, 1);
    CHECK_EQ(r.reads.front(), 0x200u);
}

void follow_lets_a_cycle_near_its_end_play_out() {
    Rig r;
    play_block(r, frame_of(8, step_of(124)) - 2);
    r.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    run_frames(r.mixer, 4);
    usize i = 0;
    while (i < r.reads.size() && r.reads[i] != 0x200) {
        ++i;
    }
    CHECK(i > 0 && i < r.reads.size());
    CHECK_EQ(r.reads[i - 1], 0x107u);
}

void follow_cuts_a_buffer_in_its_middle() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0x100, 64, 124, 64, 0)));
    run_frames(r.mixer, 20);
    r.reads.clear();
    r.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    run_frames(r.mixer, 1);
    CHECK_EQ(r.reads.front(), 0x200u);
}

void same_block_follow_keeps_the_voice_alone() {
    Rig r;
    constexpr u32 length = 100;
    const u32 step = step_of(428);
    CHECK(r.mixer.queue(0, wave(0x100, length, 428, 64, 0)));
    run_frames(r.mixer, 1234);
    r.mixer.follow(0, wave(0x100, length, 428, 64, 0), true);
    CHECK_EQ(r.mixer.counters().follow_restarts, 0u);
    const u32 last = r.reads.back();
    r.reads.clear();
    run_frames(r.mixer, 8);
    usize i = 0;
    while (i < r.reads.size() && r.reads[i] == last) {
        ++i;
    }
    CHECK(i < r.reads.size());
    CHECK_EQ(r.reads[i], 0x100u + ((last - 0x100u + 1) % length));
    for (u32 k = 0; k < 8; ++k) {
        const u32 want = 0x100u + static_cast<u32>(u64{1234 + k} * step >> 16) % length;
        CHECK_EQ(r.reads[k], want);
    }
}

void same_block_follows_keep_the_phase() {
    Rig looped;
    Rig plain;
    for (u32 i = 0; i < 100; ++i) {
        const i8 value = static_cast<i8>(static_cast<i32>((i * 37) % 100) - 50);
        looped.memory[0x100 + i] = value;
        plain.memory[0x100 + i] = value;
    }
    const Mixer::Buffer buffer = wave(0x100, 100, 428, 64, 0);
    CHECK(looped.mixer.queue(0, buffer));
    CHECK(plain.mixer.queue(0, buffer));
    std::vector<i16> looped_out(2 * 960);
    std::vector<i16> plain_out(2 * 960);
    for (u32 piece = 0; piece < 10; ++piece) {
        looped.mixer.follow(0, buffer, true);
        Mixer::Events looped_events;
        Mixer::Events plain_events;
        CHECK_EQ(looped.mixer.render(looped_out.data(), 960, looped_events), 960u);
        CHECK_EQ(plain.mixer.render(plain_out.data(), 960, plain_events), 960u);
        CHECK(looped_out == plain_out);
    }
    CHECK_EQ(looped.mixer.counters().follow_restarts, 0u);
}

void same_block_follow_with_another_address_follows_the_new_block() {
    Rig r;
    CHECK(r.mixer.queue(0, wave(0x100, 64, 124, 64, 0)));
    run_frames(r.mixer, 20);
    r.reads.clear();
    r.mixer.follow(0, wave(0x200, 8, 124, 64, 0), true);
    CHECK_EQ(r.mixer.counters().follow_restarts, 1u);
    run_frames(r.mixer, 1);
    CHECK_EQ(r.reads.front(), 0x200u);
}

void follow_goes_on_queues_or_restarts_midway() {
    constexpr u32 length = 64;
    const u32 step = step_of(124);

    Rig behind;
    CHECK(behind.mixer.queue(0, wave(0x100, length, 124, 64, 0)));
    run_frames(behind.mixer, 20);
    behind.reads.clear();
    behind.mixer.follow(0, wave(0x200, length, 124, 64, 0));
    CHECK_EQ(behind.mixer.counters().follow_restarts, 0u);
    run_frames(behind.mixer, 1);
    CHECK_EQ(behind.reads.front(), 0x200u + static_cast<u32>(u64{20} * step >> 16));

    Rig ahead;
    CHECK(ahead.mixer.queue(0, wave(0x100, length, 124, 64, 0)));
    run_frames(ahead.mixer, 80);
    ahead.reads.clear();
    ahead.mixer.follow(0, wave(0x200, length, 124, 64, 0));
    CHECK_EQ(ahead.mixer.counters().follow_restarts, 0u);
    run_frames(ahead.mixer, 2 * frame_of(length, step));
    CHECK_EQ(ahead.reads.front(), 0x100u + static_cast<u32>(u64{80} * step >> 16));
    usize new_at = 0;
    while (new_at < ahead.reads.size() && ahead.reads[new_at] != 0x200) {
        ++new_at;
    }
    CHECK(new_at > 0 && new_at < ahead.reads.size());
    CHECK_EQ(ahead.reads[new_at - 1], 0x100u + length - 1);
    for (usize j = new_at; j < ahead.reads.size(); ++j) {
        CHECK(ahead.reads[j] >= 0x200u && ahead.reads[j] < 0x200u + length);
    }

    Rig far;
    CHECK(far.mixer.queue(0, wave(0x100, length, 124, 64, 0)));
    run_frames(far.mixer, 20);
    far.reads.clear();
    far.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    CHECK_EQ(far.mixer.counters().follow_restarts, 1u);
    run_frames(far.mixer, 1);
    CHECK_EQ(far.reads.front(), 0x200u);
}

void follow_starts_an_idle_or_held_voice() {
    Rig r;
    r.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    CHECK(r.mixer.playing(0));
    run_frames(r.mixer, 1);
    CHECK_EQ(r.reads.front(), 0x200u);
    r.mixer.hold(0);
    r.reads.clear();
    r.mixer.follow(0, wave(0x300, 8, 124, 64, 0));
    CHECK(!r.mixer.held(0));
    run_frames(r.mixer, 1);
    CHECK_EQ(r.reads.front(), 0x300u);
}

void counters_report_follow_restarts_and_hold_expiries() {
    Rig mid;
    CHECK(mid.mixer.queue(0, wave(0x100, 64, 124, 64, 0)));
    run_frames(mid.mixer, 20);
    mid.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    CHECK_EQ(mid.mixer.counters().follow_restarts, 1u);

    Rig edge;
    play_block(edge, frame_of(8, step_of(124)) - 2);
    edge.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    CHECK_EQ(edge.mixer.counters().follow_restarts, 0u);

    Rig idle;
    idle.mixer.follow(0, wave(0x200, 8, 124, 64, 0));
    CHECK_EQ(idle.mixer.counters().follow_restarts, 0u);

    Rig held;
    CHECK(held.mixer.queue(0, wave(0, 64, 428, 64, 0)));
    held.mixer.hold(0);
    const u32 hold = Mixer::kOutputRate / 10;
    std::vector<i16> out(2 * hold);
    Mixer::Events events;
    CHECK_EQ(held.mixer.render(out.data(), hold - 1, events), hold - 1);
    CHECK_EQ(held.mixer.counters().hold_expiries, 0u);
    CHECK(held.mixer.held(0));
    CHECK_EQ(held.mixer.render(out.data(), 1, events), 1u);
    CHECK_EQ(held.mixer.counters().hold_expiries, 1u);
    CHECK(!held.mixer.playing(0));
}

// A held level ramps linearly to nothing over kFadeFrames when the hold
// ends, instead of stepping to silence in one frame.
void hold_expiry_ramps_to_silence() {
    for (const i8 value : {i8{127}, i8{-127}}) {
        Rig r;
        r.fill(0, 2000, value);
        CHECK(r.mixer.queue(0, wave(0, 2000, 428, 64, 0)));
        run_frames(r.mixer, 1);  // a held voice keeps the sample it played last
        r.mixer.hold(0);
        const u32 hold = Mixer::kOutputRate / 10;
        const i32 level = value * 64 * 2;
        for (u32 f = 0; f < hold; ++f) {
            CHECK(r.mixer.active());
            const Frame frame = render_one(r.mixer);
            CHECK_EQ(frame.left, level);
            CHECK_EQ(frame.right, 0);
        }
        CHECK_EQ(r.mixer.counters().hold_expiries, 1u);

        const i32 magnitude = level < 0 ? -level : level;
        const u32 step_bound =
            (static_cast<u32>(magnitude) + Mixer::kFadeFrames - 1) / Mixer::kFadeFrames + 1;
        i32 previous = level;
        for (u32 f = 0; f < Mixer::kFadeFrames; ++f) {
            CHECK(r.mixer.active());
            const Frame frame = render_one(r.mixer);
            CHECK_EQ(frame.right, 0);
            if (f == 0) {
                const i32 want = static_cast<i32>(i64{level} * 191 / Mixer::kFadeFrames);
                CHECK(frame.left >= want - 1 && frame.left <= want + 1);
            }
            if (level > 0) {
                CHECK(frame.left <= previous);
            } else {
                CHECK(frame.left >= previous);
            }
            const i32 step = frame.left > previous ? frame.left - previous : previous - frame.left;
            CHECK(static_cast<u32>(step) <= step_bound);
            previous = frame.left;
        }
        CHECK_EQ(previous, 0);
        CHECK(!r.mixer.active());
        for (u32 f = 0; f < 300 - Mixer::kFadeFrames; ++f) {
            CHECK(!r.mixer.active());
            const Frame frame = render_one(r.mixer);
            CHECK_EQ(frame.left, 0);
            CHECK_EQ(frame.right, 0);
        }
    }
}

void a_zero_level_ramps_nothing() {
    Rig r;
    r.fill(0, 2000, 0);
    CHECK(r.mixer.queue(0, wave(0, 2000, 428, 64, 0)));
    r.mixer.hold(0);
    const u32 hold = Mixer::kOutputRate / 10;
    std::vector<i16> out(2 * hold);
    Mixer::Events events;
    CHECK_EQ(r.mixer.render(out.data(), hold, events), hold);
    CHECK_EQ(r.mixer.counters().hold_expiries, 1u);
    CHECK(!r.mixer.playing(0));
    CHECK(!r.mixer.active());
    const Frame frame = render_one(r.mixer);
    CHECK_EQ(frame.left, 0);
    CHECK_EQ(frame.right, 0);
    CHECK(!r.mixer.active());
}

void a_new_note_ends_the_ramp() {
    Rig r;
    r.fill(0, 2000, 127);
    r.fill(0x100, 2, -50);
    CHECK(r.mixer.queue(0, wave(0, 2000, 428, 64, 0)));
    run_frames(r.mixer, 1);
    r.mixer.hold(0);
    const u32 hold = Mixer::kOutputRate / 10;
    std::vector<i16> out(2 * hold);
    Mixer::Events events;
    CHECK_EQ(r.mixer.render(out.data(), hold, events), hold);
    for (u32 f = 0; f < Mixer::kFadeFrames / 2; ++f) {
        CHECK(render_one(r.mixer).left > 0);
    }
    CHECK(r.mixer.active());

    r.reads.clear();
    CHECK(r.mixer.queue(0, wave(0x100, 2, 124, 64, 1, 7)));
    CHECK(r.mixer.playing(0));
    CHECK(r.mixer.active());
    const Frame first = render_one(r.mixer);
    CHECK_EQ(first.left, -50 * 64 * 2);
    CHECK_EQ(first.right, 0);
    CHECK(!r.reads.empty());
    CHECK_EQ(r.reads.front(), 0x100u);
    // The old ramp is gone: the short new buffer plays out and then the
    // voice is silent at once, with nothing left to fade.
    run_frames(r.mixer, 10);
    CHECK(!r.mixer.playing(0));
    CHECK(!r.mixer.active());
    const Frame after = render_one(r.mixer);
    CHECK_EQ(after.left, 0);
    CHECK_EQ(after.right, 0);
}

// Two voices on a side ramp together without their summed step passing
// what the side's level over the ramp allows.
void four_voices_ramp_without_overflow() {
    Rig r;
    r.fill(0, 2000, 127);
    for (u32 voice = 0; voice < Mixer::kVoices; ++voice) {
        CHECK(r.mixer.queue(voice, wave(0, 2000, 428, 64, 0)));
    }
    run_frames(r.mixer, 1);
    for (u32 voice = 0; voice < Mixer::kVoices; ++voice) {
        r.mixer.hold(voice);
    }
    const u32 hold = Mixer::kOutputRate / 10;
    const u32 frames = hold + 300;
    std::vector<i16> out(2 * frames);
    Mixer::Events events;
    CHECK_EQ(r.mixer.render(out.data(), frames, events), frames);
    const i32 level = 127 * 64 * 2 * 2;
    // Each voice rounds its level down before the sum and the gain, so two
    // voices on a side can step one past the single-voice bound.
    const u32 step_bound =
        (static_cast<u32>(level) + Mixer::kFadeFrames - 1) / Mixer::kFadeFrames + 2;
    for (u32 f = 0; f < frames; ++f) {
        const i32 left = out[2 * f];
        const i32 right = out[2 * f + 1];
        if (f < hold) {
            CHECK_EQ(left, level);
            CHECK_EQ(right, level);
            continue;
        }
        CHECK(left >= 0 && right >= 0);
        const i32 prev_left = out[2 * (f - 1)];
        const i32 prev_right = out[2 * (f - 1) + 1];
        const i32 step_left = prev_left - left;
        const i32 step_right = prev_right - right;
        CHECK(step_left >= 0 && step_left <= static_cast<i32>(step_bound));
        CHECK(step_right >= 0 && step_right <= static_cast<i32>(step_bound));
    }
    CHECK_EQ(out[2 * (hold + Mixer::kFadeFrames - 1)], 0);
    CHECK_EQ(out[2 * (hold + Mixer::kFadeFrames - 1) + 1], 0);
    CHECK_EQ(out[2 * (frames - 1)], 0);
    CHECK_EQ(out[2 * (frames - 1) + 1], 0);
}

}  // namespace

int main() {
    source_bytes_consumed_follow_the_period();
    periods_count_the_colour_clock_of_the_standard();
    periods_below_the_minimum_are_raised();
    volume_scales_the_sample();
    a_frame_shares_the_bytes_heard_in_it();
    two_full_voices_per_side_reach_full_scale_without_overflow();
    voices_go_to_the_channel_they_have_on_the_amiga();
    two_cycles_play_the_buffer_twice();
    a_queued_buffer_follows_without_a_gap();
    events_come_in_the_order_they_happen();
    render_stops_before_events_could_be_lost();
    stop_drops_both_buffers();
    drop_queued_leaves_the_current_buffer_playing();
    a_paused_voice_keeps_its_place();
    finish_ends_the_current_buffer_at_once();
    finish_at_cycle_end_lets_the_cycle_run_out();
    period_and_volume_can_wait_for_the_end_of_the_cycle();
    a_buffer_loads_period_and_volume_unless_told_to_keep_them();
    unusable_buffers_and_voices_are_refused();
    follow_goes_on_from_a_cycle_just_begun();
    follow_lets_a_cycle_near_its_end_play_out();
    follow_cuts_a_buffer_in_its_middle();
    same_block_follow_keeps_the_voice_alone();
    same_block_follows_keep_the_phase();
    same_block_follow_with_another_address_follows_the_new_block();
    follow_goes_on_queues_or_restarts_midway();
    follow_starts_an_idle_or_held_voice();
    counters_report_follow_restarts_and_hold_expiries();
    hold_expiry_ramps_to_silence();
    a_zero_level_ramps_nothing();
    a_new_note_ends_the_ramp();
    four_voices_ramp_without_overflow();
    return check::finish("test_paula_mixer");
}
