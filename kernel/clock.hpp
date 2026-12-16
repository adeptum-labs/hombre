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

#include "../common/clock_source.hpp"
#include "../common/types.hpp"

namespace hombre {

class MmioMapper;

// The PIT input clock, in Hz. One count lasts 1/1193182 s.
inline constexpr u64 kPitHz = 1193182;

// The TSC rate in kHz for `tsc_delta` cycles measured over `pit_ticks` counts
// of the PIT, 0 when no count was taken. The rate is rounded to the nearest
// kHz, so measurement noise of a few cycles does not move it.
constexpr u64 tsc_khz_from(u64 pit_ticks, u64 tsc_delta) {
    if (pit_ticks == 0) {
        return 0;
    }
    return (tsc_delta * kPitHz + pit_ticks * 500) / (pit_ticks * 1000);
}

struct Deadline {
    u64 end_us;
};

constexpr bool expired_at(Deadline d, u64 now_us) {
    return now_us >= d.end_us;
}

// A deadline counted in ticks of one processor's counter, which the readings
// other processors take cannot move. For a short wait that stays on the
// processor it began on, so one that switches no task.
struct LocalDeadline {
    u64 start;
    u64 ticks;
};

// The deadline `us` microseconds after the counter read `start`, at a rate of
// `khz`. With no rate known it does not expire.
constexpr LocalDeadline local_deadline_from(u64 start, u64 us, u64 khz) {
    return LocalDeadline{start, khz == 0 ? ~u64{0} : us * khz / 1000};
}

// now is a later reading of the same counter, which may have wrapped.
constexpr bool expired_at(LocalDeadline d, u64 now) {
    return now - d.start >= d.ticks;
}

// A deadline `us` microseconds from now on the calling processor's counter.
LocalDeadline local_deadline_in_us(u64 us);

bool expired(LocalDeadline d);

// The microseconds left of a LocalDeadline, 0 once it has expired.
u64 left_us(LocalDeadline d);

// Microseconds since the successful calibration, 0 while there is none.
u64 clock_us();

// So many counter ticks in microseconds, 0 while no rate is known.
u64 clock_ticks_to_us(u64 ticks);

// The counter's ticks a millisecond, 0 while no rate is known.
u64 clock_ticks_per_ms();

// From now on no call of clock_us, on any processor, returns less than an
// earlier one did. For processors whose counters differ.
void clock_keep_monotonic();

// Waits at least `us` microseconds. Returns at once when no rate is known.
void delay_us(u64 us);

// Measures the TSC against the PIT, the HPET, the ACPI PM timer or CPUID,
// in that order, and logs the source. Returns false, leaving the clock unset,
// when no source gives a rate between 100 MHz and 10 GHz.
bool clock_start(MmioMapper& mmio);

// The source clock_start measured the TSC with, or None.
clock_source::Source clock_source_used();

// Measures the TSC against a 10 ms one-shot of PIT channel 2 when clock_start
// has not run. Returns true when a rate is known; a PIT that failed is not
// polled again.
bool clock_init();

inline Deadline deadline_in_us(u64 us) {
    return Deadline{clock_us() + us};
}

inline bool expired(Deadline d) {
    return expired_at(d, clock_us());
}

}
