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

// The low-pass filters between Paula and the audio sockets of an A500 class
// machine, for 48000 Hz stereo frames. One is always there: a resistor and
// a capacitor, 6 dB an octave from about 4.9 kHz, in series with the AC
// coupling, a high-pass at about 5 Hz, so that a held level decays with a
// time constant of 31.8 ms. The other, a 12 dB an octave Butterworth filter
// from about 3.3 kHz, is switched by the bit of CIA-A port A that dims the
// power LED: bright, the bit low, filters.
//
// In integer arithmetic only. The coefficients, in 1/2^28, come from those
// cut-offs at 48000 Hz by the bilinear transform, the second order filter's
// with Q = 1/sqrt(2).

namespace hombre {

class PaulaFilter {
public:
    // Filters frames stereo frames in place, through the LED filter too
    // when led is set.
    void run(i16* out, u32 frames, bool led) {
        for (u32 i = 0; i < frames * 2; ++i) {
            Side& s = sides_[i & 1];
            const i64 in = i64{out[i]} << kFraction;
            s.rc = (kRcB0 * (in + s.rc_in) - kRcA1 * s.rc) >> 28;
            s.rc_in = in;
            const i64 hp_in = s.rc << kHpShift;
            const i64 hp = hp_in - s.hp_x1 + s.hp_y - ((s.hp_y * kHpDecay) >> 28);
            s.hp_x1 = hp_in;
            s.hp_y = hp;
            i64 level = (hp + (i64{1} << (kHpShift - 1))) >> kHpShift;
            if (led) {
                if (!s.led) {
                    // Switched in: as if it had always passed this level.
                    s.x1 = s.x2 = s.y1 = s.y2 = level;
                }
                const i64 y =
                    (kB0 * level + kB1 * s.x1 + kB0 * s.x2 - kA1 * s.y1 - kA2 * s.y2) >> 28;
                s.x2 = s.x1;
                s.x1 = level;
                s.y2 = s.y1;
                s.y1 = y;
                level = y;
            }
            s.led = led;
            const i64 sample = (level + (i64{1} << (kFraction - 1))) >> kFraction;
            out[i] = static_cast<i16>(sample > 32767 ? 32767 : (sample < -32768 ? -32768 : sample));
        }
    }

    // True when silent input would give silence from here on: used to keep
    // a silent Paula rendering until its tail has decayed.
    bool settled() const {
        for (const Side& s : sides_) {
            if (!quiet(s.rc) || !quiet(s.rc_in) || !quiet(s.hp_x1 >> kHpShift) ||
                !quiet(s.hp_y >> kHpShift)) {
                return false;
            }
            if (s.led && (!quiet(s.x1) || !quiet(s.x2) || !quiet(s.y1) || !quiet(s.y2))) {
                return false;
            }
        }
        return true;
    }

private:
    // Bits below a sample's that the filters keep, so that small steps are
    // not lost to rounding.
    static constexpr u32 kFraction = 16;
    // The coupling's 5 Hz high-pass, a first order filter with a 31.8 ms time
    // constant: the decay per sample is 6.5e-4 of the level, so 16 bits
    // below a sample's would lose the tail to rounding. Its state keeps
    // 24 bits below a sample's, and the decay in 1/2^28 keeps the product
    // below 2^59. The output of a held DC level decays to 0.
    static constexpr u32 kHpFraction = 24;
    static constexpr u32 kHpShift = kHpFraction - kFraction;
    static constexpr i64 kHpDecay = 175691;
    // 4900 Hz: b0 = b1, and a1.
    static constexpr i64 kRcB0 = 66933231;
    static constexpr i64 kRcA1 = -134568994;
    // 3275 Hz: b0 = b2, b1 = 2 b0, and a1, a2.
    static constexpr i64 kB0 = 9386553;
    static constexpr i64 kB1 = 18773106;
    static constexpr i64 kA1 = -377367428;
    static constexpr i64 kA2 = 146478183;

    // Whether a filter state, in kFraction units, is below half a sample: it
    // then rounds to silence, and only decays further.
    static bool quiet(i64 value) {
        constexpr i64 kHalf = i64{1} << (kFraction - 1);
        return value >= -kHalf && value < kHalf;
    }

    // Zero, as a filter that has passed silence only, also for one that is
    // constant initialised.
    struct Side {
        i64 rc;
        i64 rc_in;
        i64 hp_x1;
        i64 hp_y;
        i64 x1;
        i64 x2;
        i64 y1;
        i64 y2;
        bool led;
    };

    Side sides_[2];
};

}
