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

u16 load(u16& reg) {
    return __atomic_load_n(&reg, __ATOMIC_RELAXED);
}

void store(u16& reg, u16 value) {
    __atomic_store_n(&reg, value, __ATOMIC_RELAXED);
}

// Bit 15 of a write picks between setting and clearing the bits below the
// register's mask; a set and then a clear leaves the register as it was.
void apply_set_clear(u16& reg, u16 value, u16 mask) {
    const u16 bits = value & mask;
    if ((value & 0x8000) != 0) {
        __atomic_fetch_or(&reg, bits, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_and(&reg, static_cast<u16>(~bits), __ATOMIC_RELAXED);
    }
}

}

void CustomChips::reset() {
    store(dmacon_, 0);
    store(intena_, 0);
    store(intreq_, 0);
    store(adkcon_, 0);
}

u16 CustomChips::read_word(u32 addr, u64 now_us) {
    switch (addr & 0x1FE) {
        case 0x002:
            return load(dmacon_);
        case 0x004: {
            const BeamPosition beam = beam_at(now_us);
            const u16 id = static_cast<u16>(ChipsetIdentity::kAgnusId << 8);
            return static_cast<u16>(0x8000 | id | ((beam.line >> 8) & 1u));
        }
        case 0x006: {
            const BeamPosition beam = beam_at(now_us);
            return static_cast<u16>(((beam.line & 0xFFu) << 8) | (beam.hpos & 0xFFu));
        }
        case 0x010:
            return load(adkcon_);
        case 0x01C:
            return load(intena_);
        case 0x01E:
            return load(intreq_);
        case 0x07C:
            return ChipsetIdentity::kDeniseId;
        default:
            return 0;
    }
}

void CustomChips::write_word(u32 addr, u16 value) {
    switch (addr & 0x1FE) {
        case 0x096:
            apply_set_clear(dmacon_, value, kDmaconMask);
            break;
        case 0x09A:
            apply_set_clear(intena_, value, kIntMask);
            break;
        case 0x09C:
            apply_set_clear(intreq_, value, kIntMask);
            break;
        case 0x09E:
            apply_set_clear(adkcon_, value, kIntMask);
            break;
        default:
            break;
    }
}

}
