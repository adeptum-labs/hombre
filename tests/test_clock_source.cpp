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

#include "check.hpp"
#include "clock.hpp"
#include "clock_source.hpp"

using namespace hombre;

namespace {

void intel_hpet_rate() {
    CHECK_EQ(clock_source::hpet_hz(u64{69841279} << 32), 14318180u);
}

void qemu_hpet_rate() {
    CHECK_EQ(clock_source::hpet_hz(u64{10000000} << 32), 100000000u);
}

void hpet_period_limits() {
    CHECK_EQ(clock_source::hpet_hz(0), 0u);
    CHECK_EQ(clock_source::hpet_hz(u64{100000001} << 32), 0u);
}

void hpet_counter_width() {
    CHECK(clock_source::hpet_counter_64bit(1u << 13));
    CHECK(!clock_source::hpet_counter_64bit(0));
}

void pm_timer_wraps() {
    CHECK_EQ(clock_source::pm_timer_delta(0xFFFFF0, 0x10, false), 0x20u);
    CHECK_EQ(clock_source::pm_timer_delta(0xFFFFFFF0, 0x10, true), 0x20u);
}

void reference_rate_matches_pit() {
    CHECK_EQ(clock_source::tsc_khz_from_reference(11932, kPitHz, 30000000),
             tsc_khz_from(11932, 30000000));
}

void zero_reference_ticks_give_zero() {
    CHECK_EQ(clock_source::tsc_khz_from_reference(0, 14318180, 1000), 0u);
}

void hpet_measures_the_tsc() {
    const u64 hpet = clock_source::tsc_khz_from_reference(143182, 14318180, 39000000);
    CHECK(hpet >= 3899000 && hpet <= 3901000);
}

void slow_counter_reads_keep_the_tsc_rate() {
    constexpr u64 kTscHz = 1000000000ull;
    constexpr u64 kReferenceHz = 1000000;
    constexpr u64 kReadTicks = 8000000;
    u64 now = 0;
    const auto read_tsc = [&] { return now; };
    const auto read_counter = [&] {
        const u64 start = now;
        now += kReadTicks;
        const u64 sampled = start + kReadTicks / 2;
        return sampled * kReferenceHz / kTscHz;
    };
    const auto tick_delta = [](u64 start, u64 later) { return later - start; };
    u64 khz = 0;
    CHECK(clock_source::measure_reference_tsc_khz(kReferenceHz / 1000, kReferenceHz, read_tsc,
                                                  read_counter, tick_delta, khz));
    CHECK_EQ(khz, 1000000u);
}

void kaby_lake_cpuid_rate() {
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0x9E, 0x16, 2, 325, 0, 3900), 3900000u);
}

void given_crystal_cpuid_rate() {
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0x55, 0x16, 2, 200, 25000000, 0), 2500000u);
}

void cpuid_rate_from_base_frequency() {
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0xA5, 0x16, 2, 300, 0, 3600), 3600000u);
}

void cpuid_rate_without_a_crystal() {
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0x9E, 0x14, 2, 325, 0, 0), 0u);
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0x9E, 0x16, 0, 325, 0, 3900), 0u);
    CHECK_EQ(clock_source::tsc_khz_from_cpuid(6, 0x3A, 0x15, 2, 300, 0, 0), 0u);
}

}

int main() {
    intel_hpet_rate();
    qemu_hpet_rate();
    hpet_period_limits();
    hpet_counter_width();
    pm_timer_wraps();
    reference_rate_matches_pit();
    zero_reference_ticks_give_zero();
    hpet_measures_the_tsc();
    slow_counter_reads_keep_the_tsc_rate();
    kaby_lake_cpuid_rate();
    given_crystal_cpuid_rate();
    cpuid_rate_from_base_frequency();
    cpuid_rate_without_a_crystal();
    return check::finish("test_clock_source");
}
