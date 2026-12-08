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
constexpr u32 kAud1 = 0x10;
constexpr u32 kSample = 0x1000;
constexpr u32 kLoop = 0x2000;
constexpr u32 kOther = 0x3000;

// The custom chips with a mixer that records the addresses it reads.
struct Rig {
    Rig() {
        chips.reset();
        mixer.set_reader(read, this);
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

    CustomChips chips;
    PaulaMixer mixer;
    std::vector<u32> reads;
};

// DMA on copies the location and length: the block plays once, and then
// the location and length written after it, over and over.
void the_block_plays_once_then_the_loop_written_after_it() {
    for (const bool applied_between : {false, true}) {
        Rig r;
        r.note(0, kSample, 4);
        r.chips.write_word(CustomChips::DMACON, 0x8201);
        if (applied_between) {
            r.apply();
        }
        r.location(0, kLoop, 1);
        r.apply();
        CHECK(r.mixer.playing(0));
        r.render(100);
        CHECK(!r.reads.empty());
        CHECK_EQ(r.reads.front(), kSample);
        const usize loop = r.first_read_of(kLoop);
        CHECK(loop < r.reads.size());
        CHECK_EQ(r.reads[loop - 1], kSample + 7);
        CHECK(r.all_reads_within(loop, kLoop, 2));
    }
}

// A loop written while the last one plays takes over once its block is
// through, not in the middle of it.
void a_new_loop_follows_the_block_that_plays() {
    Rig r;
    r.note(0, kSample, 2);
    r.chips.write_word(CustomChips::DMACON, 0x8201);
    r.apply();
    r.location(0, kLoop, 8);
    r.apply();
    r.render(40);
    r.location(0, kOther, 1);
    r.apply();
    r.reads.clear();
    r.render(100);
    const usize other = r.first_read_of(kOther);
    CHECK(other > 0 && other < r.reads.size());
    CHECK_EQ(r.reads[other - 1], kLoop + 15);
    CHECK(r.all_reads_within(other, kOther, 2));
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

}  // namespace

int main() {
    the_block_plays_once_then_the_loop_written_after_it();
    a_new_loop_follows_the_block_that_plays();
    dma_off_stops_and_writes_tune_the_voice();
    a_restart_plays_the_new_block_and_length_zero_is_long();
    return check::finish("test_paula");
}
