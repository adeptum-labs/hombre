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

#include "chipset.hpp"

// The video standard the machine runs at, and the beam, the frames and
// lines counted and the E clock that follow from it. The standard changes
// when the front screen does, so Hombre is a PAL or an NTSC machine by
// turns.
//
// What has run under each standard is kept as an epoch: when it began and
// the frames, lines and E clock ticks counted until then. A change of
// standard starts a new epoch at that moment with a new frame, so no count
// ever jumps or goes back: each goes on from where it was at the new rate.
//
// Any processor reads the epoch without a lock, through a sequence count
// that is odd while it changes; a reader that saw it change reads again.
// The one that changes it reads the clock while the count is odd, so a
// reader that took the time before it read the epoch never mixes a time
// after the change with the epoch before it.

namespace hombre {

// The video state at one moment, worked out from one epoch.
struct VideoNow {
    u64 now_us;
    VideoStandard standard;
    u32 line;
    u32 hpos;
    u64 frames;
    u64 lines;
    u64 eclocks;
};

class VideoTiming {
public:
    using ClockFn = u64 (*)(void* ctx);

    // Starts the first epoch at time 0 of the clock. Called once, before any
    // other processor looks.
    void init(ClockFn clock, void* ctx, VideoStandard standard);

    VideoNow at(u64 now_us) const;
    // As at, for an interrupt, which must not wait for a change of standard
    // the processor it interrupted may be making: false while one is under
    // way.
    bool try_at(u64 now_us, VideoNow& out) const;
    VideoStandard standard() const;

    // Changes the standard from this moment on. False when it already was
    // that standard.
    bool select(VideoStandard standard);
    // As select, for an interrupt, which must not wait for a change the
    // processor it interrupted may be making: false while one is under way,
    // and then nothing changes; true once the standard is the one asked for.
    bool try_select(VideoStandard standard);

    // The first frame start later than now_us.
    u64 next_frame_us(u64 now_us) const;

    // The moment the E clock count reaches eclocks at the present rate, or
    // the start of the present epoch if it had by then.
    u64 us_at_eclock(u64 eclocks) const;

private:
    struct Epoch {
        u64 start_us;
        u64 frames;
        u64 lines;
        u64 eclocks;
        VideoStandard standard;
    };

    Epoch epoch() const;
    bool try_epoch(Epoch& out) const;
    static VideoNow derive(const Epoch& e, u64 now_us);
    // Starts the epoch of standard, with the sequence count, which was seq,
    // held odd; true when the standard changed.
    bool change_held(VideoStandard standard, u32 seq);

    u32 seq_;
    u64 start_us_;
    u64 frames_;
    u64 lines_;
    u64 eclocks_;
    u8 standard_;
    ClockFn clock_;
    void* clock_ctx_;
};

// For a loop that reads the low 8 bits of the beam's line and goes on waiting
// while bit v % 32 of keeps[v / 32] is set for the value v read: 0 when the
// line the beam is on at now ends the wait; otherwise the microseconds until
// the first later line that does starts, rounded down; ~0 when no line of the
// next two frames does.
u64 us_until_line_not_kept(const VideoNow& now, const u32* keeps);

// For a loop that reads the beam and goes on waiting while keep(value)
// holds for value_of(line, hpos): 0 when now's value ends the wait;
// otherwise the microseconds until the first later position whose value
// does, rounded down, looked for over the next lines lines; past them, the
// start of the first line not looked at. Positions that do not occur only
// make the answer earlier.
template <typename ValueOf, typename Keep>
u64 us_until_beam_not_kept(const VideoNow& now, u32 lines, bool by_hpos,
                           ValueOf value_of, Keep keep) {
    const StandardTiming& t = timing_of(now.standard);
    const auto clocks_to = [&](u32 k, u32 h) {
        const u64 ahead = u64{k} * t.line_pair_clocks / 2 + h;
        return ahead > now.hpos ? ahead - now.hpos : 0;
    };
    for (u32 k = 0; k < lines; ++k) {
        const u32 line = (now.line + k) % t.lines_per_frame;
        const u32 from = k == 0 ? now.hpos : 0;
        const u32 end = by_hpos ? 228 : from + 1;
        for (u32 h = from; h < end; ++h) {
            if (!keep(value_of(line, h))) {
                return k == 0 && h == now.hpos
                           ? 0
                           : clocks_to(k, h) * 1000000 / t.colour_clock_hz;
            }
        }
    }
    return clocks_to(lines, 0) * 1000000 / t.colour_clock_hz;
}

// The machine's video timing, shared by the hardware model and the
// libraries.
inline constinit VideoTiming g_video_timing{};

}
