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

#include "custom_chips.hpp"

#include "chipset.hpp"

namespace hombre {

namespace {

// Bit 15 of a write picks between setting and clearing the bits below the
// register's mask; a set and then a clear leaves the register as it was.
void apply_set_clear(Relaxed<u16>& reg, u16 value, u16 mask) {
    const u16 bits = value & mask;
    if ((value & CustomChips::kSetClear) != 0) {
        reg.fetch_or(bits);
    } else {
        reg.fetch_and(static_cast<u16>(~bits));
    }
}

}

void CustomChips::reset() {
    dmacon_.store(0);
    intena_.store(0);
    intreq_.store(0);
    adkcon_.store(0);
}

u16 CustomChips::read_word(u32 reg, u64 now_us) {
    switch (reg) {
        case DMACONR:
            return dmacon_.load();
        case VPOSR: {
            const BeamPosition beam = beam_at(now_us);
            const u16 id = static_cast<u16>(ChipsetIdentity::kAgnusId << 8);
            return static_cast<u16>(kLongFrame | id | ((beam.line >> 8) & 1u));
        }
        case VHPOSR: {
            const BeamPosition beam = beam_at(now_us);
            return static_cast<u16>(((beam.line & 0xFFu) << 8) | (beam.hpos & 0xFFu));
        }
        case ADKCONR:
            return adkcon_.load();
        case POTGOR:
            return 0xFF00;
        case SERDATR:
            return 0x3800;
        case INTENAR:
            return intena_.load();
        case INTREQR:
            return intreq_.load();
        case DENISEID:
            return ChipsetIdentity::kDeniseId;
        default:
            return 0;
    }
}

void CustomChips::write_word(u32 reg, u16 value) {
    switch (reg) {
        case DMACON:
            apply_set_clear(dmacon_, value, kDmaconMask);
            break;
        case INTENA:
            apply_set_clear(intena_, value, kIntMask);
            break;
        case INTREQ:
            apply_set_clear(intreq_, value, kIntMask);
            break;
        case ADKCON:
            apply_set_clear(adkcon_, value, kAdkconMask);
            break;
        default:
            break;
    }
}

}
