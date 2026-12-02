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

#include "hardware/video_timing.hpp"
#include "check.hpp"

#include <atomic>
#include <thread>

using namespace hombre;

namespace {

struct FakeClock {
    u64 now = 0;

    static u64 read(void* ctx) { return static_cast<FakeClock*>(ctx)->now; }
};

void facts_are_the_documented_ones() {
    CHECK_EQ(kPalTiming.colour_clock_hz, 3546895u);
    CHECK_EQ(kNtscTiming.colour_clock_hz, 3579545u);
    CHECK_EQ(kPalTiming.lines_per_frame, 313u);
    CHECK_EQ(kNtscTiming.lines_per_frame, 263u);
    CHECK_EQ(static_cast<u32>(kPalTiming.agnus_id), 0x20u);
    CHECK_EQ(static_cast<u32>(kNtscTiming.agnus_id), 0x30u);
    CHECK_EQ(eclock_hz(VideoStandard::Pal), 709379u);
    CHECK_EQ(eclock_hz(VideoStandard::Ntsc), 715909u);
}

void pal_beam_follows_the_colour_clock() {
    FakeClock clock;
    VideoTiming t{};
    t.init(FakeClock::read, &clock, VideoStandard::Pal);
    VideoNow v = t.at(0);
    CHECK_EQ(v.line, 0u);
    CHECK_EQ(v.hpos, 0u);
    // 32 us are 113.5 colour clocks.
    v = t.at(32);
    CHECK_EQ(v.line, 0u);
    CHECK_EQ(v.hpos, 113u);
    // A line of 227 colour clocks ends just before 64 us.
    v = t.at(64);
    CHECK_EQ(v.line, 1u);
    CHECK_EQ(v.hpos, 0u);
    v = t.at(20031);
    CHECK_EQ(v.line, 312u);
    CHECK_EQ(v.frames, 0u);
    v = t.at(20032);
    CHECK_EQ(v.line, 0u);
    CHECK_EQ(v.frames, 1u);
    CHECK_EQ(v.lines, 313u);
    // Every position stays inside its line.
    for (u64 us = 0; us < 20032; ++us) {
        CHECK(t.at(us).hpos < 227u);
    }
    v = t.at(1000000);
    CHECK_EQ(v.eclocks, 709379u);
    CHECK_EQ(v.lines, 15625u);
    CHECK_EQ(v.frames, 49u);
}

void ntsc_lines_alternate_in_length() {
    FakeClock clock;
    VideoTiming t{};
    t.init(FakeClock::read, &clock, VideoStandard::Ntsc);
    // The first line of a pair is 228 colour clocks, the second 227.
    VideoNow v = t.at(63);
    CHECK_EQ(v.line, 0u);
    CHECK_EQ(v.hpos, 225u);
    v = t.at(64);
    CHECK_EQ(v.line, 1u);
    CHECK_EQ(v.hpos, 1u);
    v = t.at(127);
    CHECK_EQ(v.line, 1u);
    CHECK_EQ(v.hpos, 226u);
    v = t.at(128);
    CHECK_EQ(v.line, 2u);
    CHECK_EQ(v.hpos, 3u);
    // 263 lines are 59833 colour clocks, 16715.4 us.
    v = t.at(16715);
    CHECK_EQ(v.line, 262u);
    v = t.at(16716);
    CHECK_EQ(v.line, 0u);
    CHECK_EQ(v.frames, 1u);
    for (u64 us = 0; us < 40000; ++us) {
        CHECK(t.at(us).hpos < 228u);
    }
    v = t.at(1000000);
    CHECK_EQ(v.eclocks, 715909u);
    CHECK_EQ(v.lines, 15734u);
}

void a_change_keeps_every_count() {
    FakeClock clock;
    VideoTiming t{};
    t.init(FakeClock::read, &clock, VideoStandard::Pal);
    CHECK_EQ(t.standard(), VideoStandard::Pal);
    clock.now = 1000010;
    const VideoNow before = t.at(clock.now);
    CHECK(t.select(VideoStandard::Ntsc));
    CHECK(!t.select(VideoStandard::Ntsc));
    CHECK_EQ(t.standard(), VideoStandard::Ntsc);
    const VideoNow after = t.at(clock.now);
    CHECK_EQ(after.standard, VideoStandard::Ntsc);
    CHECK_EQ(after.frames, before.frames);
    CHECK_EQ(after.lines, before.lines);
    CHECK_EQ(after.eclocks, before.eclocks);
    // A new frame starts with the change.
    CHECK_EQ(after.line, 0u);
    CHECK_EQ(after.hpos, 0u);
    // A time taken before the change reads the counts it began with.
    const VideoNow early = t.at(clock.now - 5);
    CHECK_EQ(early.lines, before.lines);
    // The counts go on at the NTSC rate.
    VideoNow v = t.at(clock.now + 16716);
    CHECK_EQ(v.frames, before.frames + 1);
    CHECK_EQ(v.lines, before.lines + 263);
    v = t.at(clock.now + 1000000);
    CHECK_EQ(v.eclocks, before.eclocks + 715909);

    // And back, with nothing going back on the way.
    u64 last_frames = v.frames;
    u64 last_lines = v.lines;
    u64 last_eclocks = v.eclocks;
    clock.now += 1000000;
    for (u32 step = 0; step < 4000; ++step) {
        clock.now += 997;
        if (step % 37 == 0) {
            t.select(step % 74 == 0 ? VideoStandard::Pal : VideoStandard::Ntsc);
        }
        const VideoNow s = t.at(clock.now);
        CHECK(s.frames >= last_frames);
        CHECK(s.lines >= last_lines);
        CHECK(s.eclocks >= last_eclocks);
        CHECK(s.lines - last_lines <= 17);
        last_frames = s.frames;
        last_lines = s.lines;
        last_eclocks = s.eclocks;
    }
}

void frame_starts_and_eclock_moments() {
    FakeClock clock;
    VideoTiming t{};
    t.init(FakeClock::read, &clock, VideoStandard::Pal);
    CHECK_EQ(t.next_frame_us(0), 20032u);
    CHECK_EQ(t.next_frame_us(20031), 20032u);
    CHECK_EQ(t.next_frame_us(20032), 40064u);
    CHECK_EQ(t.us_at_eclock(709379), 1000000u);
    CHECK_EQ(t.us_at_eclock(0), 0u);
    clock.now = 500000;
    t.select(VideoStandard::Ntsc);
    // The new frame began at the change.
    CHECK_EQ(t.next_frame_us(500000), 516716u);
    const u64 base = t.at(500000).eclocks;
    CHECK_EQ(t.us_at_eclock(base + 715909), 1500000u);
    CHECK_EQ(t.us_at_eclock(base - 1), 500000u);
}

// Readers on other processors never see a count go back while the
// standard keeps changing under them.
void readers_on_other_cores_stay_monotonic() {
    static std::atomic<u64> now{1};
    VideoTiming t{};
    t.init([](void*) -> u64 { return now.fetch_add(1); }, nullptr, VideoStandard::Pal);
    std::atomic<bool> stop{false};
    std::atomic<u32> errors{0};
    auto reader = [&] {
        u64 frames = 0;
        u64 lines = 0;
        u64 eclocks = 0;
        while (!stop.load()) {
            const VideoNow v = t.at(now.fetch_add(1));
            if (v.frames < frames || v.lines < lines || v.eclocks < eclocks) {
                errors.fetch_add(1);
            }
            frames = v.frames;
            lines = v.lines;
            eclocks = v.eclocks;
        }
    };
    std::thread a(reader);
    std::thread b(reader);
    for (u32 i = 0; i < 20000; ++i) {
        t.select((i & 1) != 0 ? VideoStandard::Pal : VideoStandard::Ntsc);
    }
    stop.store(true);
    a.join();
    b.join();
    CHECK_EQ(errors.load(), 0u);
}

// An interrupt that came while its own processor changes the standard
// cannot wait for the change: try_at says so instead.
struct ChangeClock {
    VideoTiming* timing = nullptr;
    u64 now = 0;
    bool tried = false;
    bool got = true;

    static u64 read(void* ctx) {
        ChangeClock& c = *static_cast<ChangeClock*>(ctx);
        if (c.timing != nullptr && !c.tried) {
            c.tried = true;
            VideoNow v{};
            c.got = c.timing->try_at(c.now, v);
        }
        return c.now;
    }
};

void try_at_gives_up_during_a_change() {
    ChangeClock clock;
    VideoTiming t{};
    t.init(ChangeClock::read, &clock, VideoStandard::Pal);
    clock.now = 20032 + 64;
    VideoNow v{};
    CHECK(t.try_at(clock.now, v));
    CHECK_EQ(v.line, 1u);
    CHECK_EQ(v.frames, 1u);
    clock.timing = &t;
    CHECK(t.select(VideoStandard::Ntsc));
    CHECK(clock.tried);
    CHECK(!clock.got);
    CHECK(t.try_at(clock.now, v));
    CHECK(v.standard == VideoStandard::Ntsc);
}

// The same for an interrupt that wants a standard of its own: try_select
// gives up while the change is under way and changes nothing; after it, it
// selects, and says so for the standard already in effect too.
struct SelectClock {
    VideoTiming* timing = nullptr;
    u64 now = 0;
    bool tried = false;
    bool got = true;

    static u64 read(void* ctx) {
        SelectClock& c = *static_cast<SelectClock*>(ctx);
        if (c.timing != nullptr && !c.tried) {
            c.tried = true;
            c.got = c.timing->try_select(VideoStandard::Pal);
        }
        return c.now;
    }
};

void try_select_gives_up_during_a_change() {
    SelectClock clock;
    VideoTiming t{};
    t.init(SelectClock::read, &clock, VideoStandard::Pal);
    clock.now = 20032 + 64;
    clock.timing = &t;
    CHECK(t.select(VideoStandard::Ntsc));
    CHECK(clock.tried);
    CHECK(!clock.got);
    CHECK(t.standard() == VideoStandard::Ntsc);
    clock.now += 1000;
    CHECK(t.try_select(VideoStandard::Pal));
    CHECK(t.standard() == VideoStandard::Pal);
    const VideoNow v = t.at(clock.now);
    CHECK(v.standard == VideoStandard::Pal);
    CHECK_EQ(v.line, 0u);
    CHECK(t.try_select(VideoStandard::Pal));
}

}  // namespace

int main() {
    facts_are_the_documented_ones();
    pal_beam_follows_the_colour_clock();
    ntsc_lines_alternate_in_length();
    a_change_keeps_every_count();
    frame_starts_and_eclock_moments();
    readers_on_other_cores_stay_monotonic();
    try_at_gives_up_during_a_change();
    try_select_gives_up_during_a_change();
    return check::finish("test_video_timing");
}
