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
#include "cpu.hpp"

// Pacing code to a processor's clock: the cycles charged for work done
// against the time that has passed, in microseconds. A positive lead means
// the charged work is ahead of the clock. Whole seconds are folded into the
// epoch so a clock keeps an exact lead over any length of run.

namespace hombre::m68k {

inline constexpr u64 kPaceCheckCycles = 2048;   // a chain looks this often
inline constexpr u64 kPaceAheadUs     = 500;    // a chain halts beyond this lead
inline constexpr u64 kPaceAccessUs    = 8;      // a hardware access waits beyond this lead
inline constexpr u64 kPaceSpinUs      = 100;    // and spins for the last of it, to the microsecond
inline constexpr u32 kPaceSpinReads   = 4096;   // looks at the clock at most this often while it spins
inline constexpr u64 kPaceBehindUs    = 2000;   // credit kept at most
inline constexpr u64 kPaceDebtUs      = 20000;  // lead kept at most

struct PaceClock {
    u64 epoch_us = 0;
    u64 cycles = 0;
    u32 hz = 0;
};

// Guest microseconds of cycles at hz.
constexpr u64 pace_us(u64 cycles, u32 hz) {
    return cycles * 1000000 / hz;
}

// Lead of the charged cycles over the clock, signed: positive when ahead.
constexpr i64 pace_lead_us(const PaceClock& c, u64 now) {
    if (c.hz == 0) {
        return 0;
    }
    const u64 elapsed_us = now > c.epoch_us ? now - c.epoch_us : 0;
    return static_cast<i64>(pace_us(c.cycles, c.hz)) - static_cast<i64>(elapsed_us);
}

// Begins counting at now for hz: fresh when c has none (epoch 0 or hz 0);
// for a different hz, keeps the lead (cycles = lead_us * hz / 1e6 from now).
constexpr void pace_start(PaceClock& c, u32 hz, u64 now) {
    if (c.epoch_us == 0 || c.hz == 0 || hz == 0) {
        c = PaceClock{now, 0, hz};
        return;
    }
    if (c.hz == hz) {
        return;
    }
    const i64 lead_us = pace_lead_us(c, now);
    const u64 cycles = lead_us > 0 ? static_cast<u64>(lead_us) * hz / 1000000 : 0;
    c = PaceClock{now, cycles, hz};
}

// One look: behind by more than kPaceBehindUs, rebase (epoch = now,
// cycles = 0); ahead by more than kPaceDebtUs, cut cycles to a lead of
// kPaceDebtUs; then fold whole seconds (while cycles >= hz: epoch += 1e6,
// cycles -= hz, which keeps the lead exactly). Returns the moment the
// charged cycles are due (epoch + pace_us(cycles)) when the lead is more
// than limit_us, else 0.
constexpr u64 pace_look(PaceClock& c, u64 now, u64 limit_us) {
    if (c.hz == 0) {
        return 0;
    }
    const i64 lead = pace_lead_us(c, now);
    if (lead < -static_cast<i64>(kPaceBehindUs)) {
        c.epoch_us = now;
        c.cycles = 0;
    } else if (lead > static_cast<i64>(kPaceDebtUs)) {
        const u64 elapsed_us = now > c.epoch_us ? now - c.epoch_us : 0;
        const u64 due_us = elapsed_us + kPaceDebtUs;
        c.cycles = due_us * c.hz / 1000000;
        // The truncating conversion can land a microsecond under the cap.
        if (pace_us(c.cycles + 1, c.hz) <= due_us) {
            ++c.cycles;
        }
    }
    // A second is only folded once it has passed, so the epoch never moves
    // ahead of the clock and the lead stays exact.
    while (c.cycles >= c.hz && c.epoch_us + 1000000 <= now) {
        c.epoch_us += 1000000;
        c.cycles -= c.hz;
    }
    const i64 due_lead = pace_lead_us(c, now);
    if (due_lead > 0 && static_cast<u64>(due_lead) > limit_us) {
        return c.epoch_us + pace_us(c.cycles, c.hz);
    }
    return 0;
}

// After a wait for something outside the program (an idle halt, STOP):
// a lead is kept, credit is dropped (behind at all: epoch = now, cycles = 0).
constexpr void pace_settle(PaceClock& c, u64 now) {
    if (pace_lead_us(c, now) <= 0) {
        c.epoch_us = now;
        c.cycles = 0;
    }
}

// A block's clock cycles and chip bus accesses, packed for one add a block:
// plain clock cycles in bits 0-23, stretched clock cycles in bits 24-47,
// chip accesses in bits 48-63. Each lane saturates at its field.
inline constexpr u64 kLanePlain   = 0x0000'0000'00FF'FFFFull;
inline constexpr u64 kLaneStretch = 0x0000'FFFF'FF00'0000ull;
inline constexpr u64 kLaneChip    = 0xFFFF'0000'0000'0000ull;

constexpr u64 lanes(u32 plain, u32 stretch, u32 chip) {
    const u64 plain_fit = plain > kLanePlain ? kLanePlain : plain;
    const u64 stretch_fit = stretch > (kLaneStretch >> 24) ? (kLaneStretch >> 24) : stretch;
    const u64 chip_fit = chip > (kLaneChip >> 48) ? (kLaneChip >> 48) : chip;
    return plain_fit | (stretch_fit << 24) | (chip_fit << 48);
}

inline constexpr u32 kBusFreeOne = 1024;   // the processor's whole share, in 1/1024
inline constexpr u32 kBusFreeLeast = 16;   // the least share a fold uses (1/64)
inline constexpr u32 kBusLookChip = 256;   // a chain looks after this many chip accesses

// Clock cycles of one free chip slot (2 colour clocks): 4 on the 68000, 8 on the 68020 and,
// at the 68040's clock of its own, 14.
constexpr u32 bus_cycles(CpuModel model) {
    switch (model) {
    case CpuModel::M68000: return 4;
    case CpuModel::M68040: return 14;
    default: return 8;
    }
}

// The clock of a processor on a board that times itself, or 0 for one that runs at a
// multiple of the colour clock.
constexpr u32 own_clock(CpuModel model) {
    return model == CpuModel::M68040 ? 25000000 : 0;
}

namespace detail {

constexpr u32 clamp_free(u32 free) {
    if (free > kBusFreeOne) {
        return kBusFreeOne;
    }
    return free < kBusFreeLeast ? kBusFreeLeast : free;
}

constexpr u64 bus_numerator(u64 raw, CpuModel model) {
    const u64 stretch = (raw & kLaneStretch) >> 24;
    const u64 chip = (raw & kLaneChip) >> 48;
    return (stretch + chip * bus_cycles(model)) * kBusFreeOne;
}

}

// The clock cycles raw lanes take with the processor's share free of the chip bus,
// in 1/1024: plain + ceil((stretch + chip * B) * 1024 / free), B = bus_cycles(model).
// free is clamped to [kBusFreeLeast, kBusFreeOne] (0 acts as 16). With the plain and
// stretch lanes masked off this is the bus time alone.
constexpr u64 fold_cycles(u64 raw, CpuModel model, u32 free) {
    const u64 f = detail::clamp_free(free);
    const u64 plain = raw & kLanePlain;
    return plain + (detail::bus_numerator(raw, model) + f - 1) / f;
}

// The same time times free, exact (no rounding): plain * free + (stretch + chip * B) * 1024
// with free clamped as above. n turns of a loop take exactly
// n * fold_numerator(one turn) / free cycles.
constexpr u64 fold_numerator(u64 raw, CpuModel model, u32 free) {
    const u64 f = detail::clamp_free(free);
    return (raw & kLanePlain) * f + detail::bus_numerator(raw, model);
}

// a * b / c, exact, for an a * b that may not fit in 64 bits as long as the quotient does;
// 0 < c < 2^63. The remainder's product is built one bit of b at a time.
constexpr u64 mul_div(u64 a, u64 b, u64 c) {
    const u64 r = a % c;
    u64 whole = 0;
    u64 rest = 0;
    for (u32 bit = 64; bit-- > 0;) {
        whole = whole * 2 + (rest * 2) / c;
        rest = (rest * 2) % c;
        if (((b >> bit) & 1) != 0) {
            rest += r;
            if (rest >= c) {
                rest -= c;
                ++whole;
            }
        }
    }
    return (a / c) * b + whole;
}

}
