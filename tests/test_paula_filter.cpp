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
#include "hardware/paula_filter.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace hombre;

namespace {

constexpr double kRate = 48000;
constexpr double kPi = 3.14159265358979323846;

// The gain of the filters for a sine of hz on the left side, the right one
// kept silent, measured over its second half second.
double gain_at(double hz, bool led) {
    PaulaFilter filter{};
    constexpr u32 frames = 48000;
    std::vector<i16> out(frames * 2);
    for (u32 i = 0; i < frames; ++i) {
        out[2 * i] = static_cast<i16>(std::lround(16000 * std::sin(2 * kPi * hz * i / kRate)));
        out[2 * i + 1] = 0;
    }
    filter.run(out.data(), frames, led);
    double in = 0;
    double got = 0;
    for (u32 i = frames / 2; i < frames; ++i) {
        const double x = 16000 * std::sin(2 * kPi * hz * i / kRate);
        in += x * x;
        got += double(out[2 * i]) * out[2 * i];
        CHECK_EQ(out[2 * i + 1], 0);
    }
    return std::sqrt(got / in);
}

// The magnitude of a first order low-pass from fc, and of a second order
// Butterworth one, as the analogue circuits have them.
double first_order(double hz, double fc) { return 1 / std::sqrt(1 + (hz / fc) * (hz / fc)); }
double butterworth(double hz, double fc) { return 1 / std::sqrt(1 + std::pow(hz / fc, 4)); }

bool near(double got, double want, double tolerance) {
    return got >= want * (1 - tolerance) && got <= want * (1 + tolerance);
}

int magnitude(int value) { return value < 0 ? -value : value; }

// The always-on chain in double precision: the RC low-pass by the bilinear
// transform, then the coupling's high-pass.
std::vector<double> reference_output(const std::vector<i16>& in) {
    const double t = std::tan(kPi * 4900 / kRate);
    const double b0 = t / (1 + t);
    const double a1 = (t - 1) / (t + 1);
    const double a = 1 - 2 * kPi * 5 / kRate;
    std::vector<double> out(in.size());
    double rc_in = 0;
    double rc_out = 0;
    double hp_in = 0;
    double hp_out = 0;
    for (usize i = 0; i < in.size(); ++i) {
        const double x = in[i];
        rc_out = b0 * (x + rc_in) - a1 * rc_out;
        rc_in = x;
        hp_out = rc_out - hp_in + a * hp_out;
        hp_in = rc_out;
        out[i] = hp_out;
    }
    return out;
}

// The fixed filter takes 3 dB off at about 4.9 kHz and passes the bass; the
// LED filter takes another 3 dB off at about 3.3 kHz and falls twice as
// steeply. Up to a few kHz the digital filters follow the circuits closely.
void the_filters_follow_the_circuits() {
    for (const double hz : {100.0, 1000.0, 2000.0, 3275.0, 4900.0}) {
        CHECK(near(gain_at(hz, false), first_order(hz, 4900), 0.08));
        CHECK(near(gain_at(hz, true), first_order(hz, 4900) * butterworth(hz, 3275), 0.08));
    }
    // The coupling's high-pass is there at 20 Hz, where the low-pass is not.
    CHECK(near(gain_at(20, false), first_order(20, 4900) / std::sqrt(1 + (5.0 / 20) * (5.0 / 20)),
               0.04));
    // Far above, both take at least what the circuits do.
    for (const double hz : {10000.0, 15000.0, 20000.0}) {
        CHECK(gain_at(hz, false) <= first_order(hz, 4900) * 1.05);
        CHECK(gain_at(hz, true) <= first_order(hz, 4900) * butterworth(hz, 3275) * 1.05);
    }
}

// A level that stops decays through the coupling's 5 Hz high-pass with its
// 31.8 ms time constant, without wrapping or growing, and the LED filter
// switched in on the decay does not step the output.
void a_held_level_decays_with_the_coupling_time_constant() {
    for (const i16 level : {i16{12345}, i16{-12345}, i16{32767}, i16{-32768}}) {
        PaulaFilter filter{};
        std::vector<i16> out(2 * 48000, level);
        filter.run(out.data(), 48000, false);
        for (u32 ch = 0; ch < 2; ++ch) {
            CHECK(std::abs(double(out[2 * 1527 + ch]) -
                           double(level) * std::exp(-1527 / 1527.0)) <=
                  0.03 * double(magnitude(level)) + 2);
            CHECK(std::abs(double(out[2 * 3054 + ch]) - double(level) * std::exp(-2.0)) <=
                  0.03 * double(magnitude(level)) + 2);
            CHECK(magnitude(out[2 * 47000 + ch]) <= 1);
            for (u32 i = 0; i < 48000; ++i) {
                const i16 y = out[2 * i + ch];
                CHECK(level > 0 ? y >= 0 : y <= 0);
                if (i >= 100) {
                    CHECK(magnitude(y) <= magnitude(out[2 * (i - 1) + ch]) + 1);
                }
            }
        }
    }
    PaulaFilter filter{};
    std::vector<i16> out(2 * 4800, i16{12345});
    filter.run(out.data(), 2400, false);
    filter.run(out.data() + 2 * 2400, 2400, true);
    CHECK(magnitude(int(out[2 * 2400]) - int(out[2 * 2399])) <= 2);
    CHECK(magnitude(int(out[2 * 2400 + 1]) - int(out[2 * 2399 + 1])) <= 2);
}

// After a level stops, the filter settles to silence within ln(10000) time
// constants, 14000 frames, and then zero input gives only zeros.
void the_filter_settles_on_silence() {
    PaulaFilter fresh{};
    CHECK(fresh.settled());
    PaulaFilter filter{};
    std::vector<i16> step(2 * 4800, i16{10000});
    filter.run(step.data(), 4800, false);
    CHECK(!filter.settled());
    constexpr u32 kBlock = 480;
    constexpr u32 kStillDecaying = 17;  // 8160 frames, the first block past 8000
    constexpr u32 kMaxBlocks = 35;      // 16800 frames, under the 17000 allowed
    std::vector<i16> zeros(2 * kBlock);
    for (u32 block = 0; !filter.settled() && block < kMaxBlocks; ++block) {
        // The filter works in place, so the input is silence again each time.
        std::fill(zeros.begin(), zeros.end(), i16{0});
        filter.run(zeros.data(), kBlock, false);
        if (block < kStillDecaying) {
            CHECK(!filter.settled());
        }
    }
    CHECK(filter.settled());
    std::vector<i16> tail(2 * kBlock, i16{0});
    filter.run(tail.data(), kBlock, false);
    for (const i16 sample : tail) {
        CHECK_EQ(sample, 0);
    }
}

// Full-scale input, the pulse train of unequal duty and a full-scale step
// from the bottom to the top of the range: the fixed point filter matches the
// same chain in double precision, saturated at full scale, without a wrap.
void no_overflow_at_full_scale() {
    constexpr u32 kPulse = 4800;
    constexpr u32 kFrames = kPulse + 2400;
    std::vector<i16> left(kFrames);
    for (u32 i = 0; i < kPulse; ++i) {
        left[i] = i % 100u < 30u ? i16{32512} : i16{-32512};
    }
    for (u32 i = kPulse; i < kFrames; ++i) {
        left[i] = i < kPulse + 1200 ? i16{-32768} : i16{32767};
    }
    std::vector<i16> out(2 * kFrames, i16{0});
    for (u32 i = 0; i < kFrames; ++i) {
        out[2 * i] = left[i];
    }
    PaulaFilter filter{};
    filter.run(out.data(), kFrames, false);
    const std::vector<double> want = reference_output(left);
    for (u32 i = 0; i < kFrames; ++i) {
        const double clamped = std::fmin(std::fmax(want[i], -32768.0), 32767.0);
        CHECK(std::abs(double(out[2 * i]) - clamped) <= 4);
        CHECK_EQ(out[2 * i + 1], 0);
    }
}

// Four voices at full volume on the largest square Paula can play, on both
// sides: in the middle of each half the output keeps its sign at more than
// 20000 and no two samples jump, where a wrap would be a jump of 65536.
void four_voices_at_full_volume_do_not_overflow() {
    CustomChips chips{};
    chips.reset();
    Paula& paula = chips.paula();
    PaulaMixer mixer;
    mixer.set_reader(
        [](void*, u32 address) -> i8 { return (address / 48) % 2 == 0 ? 127 : -127; }, nullptr);
    for (u32 channel = 0; channel < Paula::kChannels; ++channel) {
        const u32 base = 0x0A0 + channel * 0x10;
        chips.write_word(base, 0);
        chips.write_word(base + 2, 0);
        chips.write_word(base + 4, 48);
        chips.write_word(base + 6, 124);
        chips.write_word(base + 8, 64);
    }
    chips.write_word(CustomChips::DMACON, 0x820F);
    paula.set_port_a(0x02);
    paula.apply(mixer);
    std::vector<i16> out(2 * 9600);
    for (u32 block = 0; block < 20; ++block) {
        paula.render(mixer, out.data() + 2 * 480 * block, 480, 1000000 + block * 10000);
    }
    auto positive = [&](u32 frame) { return out[2 * frame] > 0; };
    std::vector<u32> edges;
    for (u32 i = 9600 - 4800 + 1; i < 9600; ++i) {
        if (positive(i) != positive(i - 1)) {
            edges.push_back(i);
        }
    }
    CHECK(edges.size() > 20u);
    for (usize e = 0; e + 1 < edges.size(); ++e) {
        const u32 from = edges[e] + 10;
        const u32 to = edges[e + 1] - 10;
        CHECK(to > from + 1);
        const bool high = positive(from);
        for (u32 i = from; i < to; ++i) {
            for (u32 ch = 0; ch < 2; ++ch) {
                const i16 y = out[2 * i + ch];
                CHECK(high ? y > 20000 : y < -20000);
                if (i > from) {
                    CHECK(magnitude(int(y) - int(out[2 * (i - 1) + ch])) <= 2000);
                }
            }
        }
    }
}

// The LED bit of CIA-A port A, low, switches the filter in, as after a
// reset; high, out.
void the_led_bit_switches_the_filter() {
    CustomChips chips{};
    chips.reset();
    Paula& paula = chips.paula();
    PaulaMixer mixer;
    mixer.set_reader([](void*, u32 address) -> i8 { return (address & 1) != 0 ? 100 : -100; },
                     nullptr);
    chips.write_word(0x0A0, 0);
    chips.write_word(0x0A2, 0);
    chips.write_word(0x0A4, 1);
    chips.write_word(0x0A6, 124);
    chips.write_word(0x0A8, 64);
    chips.write_word(CustomChips::DMACON, 0x8201);
    paula.apply(mixer);
    // A square of about 14 kHz: the LED filter takes far more of it off.
    auto loudness = [&](u8 port_a) {
        paula.set_port_a(port_a);
        std::vector<i16> out(2 * 4800);
        paula.render(mixer, out.data(), 4800, 1000000);
        double sum = 0;
        for (u32 i = 2400; i < 4800; ++i) {
            sum += double(out[2 * i]) * out[2 * i];
        }
        return std::sqrt(sum / 2400);
    };
    const double filtered = loudness(0x00);
    const double open = loudness(0x02);
    CHECK(open > 4 * filtered);
    CHECK(filtered > 0);
}

}  // namespace

int main() {
    the_filters_follow_the_circuits();
    a_held_level_decays_with_the_coupling_time_constant();
    the_filter_settles_on_silence();
    no_overflow_at_full_scale();
    four_voices_at_full_volume_do_not_overflow();
    the_led_bit_switches_the_filter();
    return check::finish("test_paula_filter");
}
