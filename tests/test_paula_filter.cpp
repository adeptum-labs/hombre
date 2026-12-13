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

// The fixed filter takes 3 dB off at about 4.9 kHz and passes the bass; the
// LED filter takes another 3 dB off at about 3.3 kHz and falls twice as
// steeply. Up to a few kHz the digital filters follow the circuits closely.
void the_filters_follow_the_circuits() {
    for (const double hz : {100.0, 1000.0, 2000.0, 3275.0, 4900.0}) {
        CHECK(near(gain_at(hz, false), first_order(hz, 4900), 0.08));
        CHECK(near(gain_at(hz, true), first_order(hz, 4900) * butterworth(hz, 3275), 0.08));
    }
    // Far above, both take at least what the circuits do.
    for (const double hz : {10000.0, 15000.0, 20000.0}) {
        CHECK(gain_at(hz, false) <= first_order(hz, 4900) * 1.05);
        CHECK(gain_at(hz, true) <= first_order(hz, 4900) * butterworth(hz, 3275) * 1.05);
    }
}

// A level that holds comes out as itself, also when the LED filter is
// switched in on it, and full scale does not wrap.
void a_held_level_passes_unchanged() {
    for (const i16 level : {i16{0}, i16{1}, i16{-1}, i16{12345}, i16{32767}, i16{-32768}}) {
        PaulaFilter filter{};
        std::vector<i16> out(2 * 4800, level);
        filter.run(out.data(), 2400, false);
        filter.run(out.data() + 4800, 2400, true);
        CHECK_EQ(out[4799], level);
        CHECK_EQ(out[4800], level);
        CHECK_EQ(out[9599], level);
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
    a_held_level_passes_unchanged();
    the_led_bit_switches_the_filter();
    return check::finish("test_paula_filter");
}
