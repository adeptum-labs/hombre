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

#include "../../common/gfx/g80/g80_bus.hpp"
#include "../clock.hpp"
#include "g80_device.hpp"

// The 2D engine's bus over the card's BAR0 registers, the barrier that sends
// gathered writes on, and the kernel's clock.

namespace hombre::g80 {

inline u32 mmio_read32(void* ctx, u32 reg) {
    return static_cast<G80Device*>(ctx)->rd32(reg);
}

inline void mmio_write32(void* ctx, u32 reg, u32 value) {
    static_cast<G80Device*>(ctx)->wr32(reg, value);
}

inline void mmio_barrier(void*) {
    asm volatile("sfence" : : : "memory");
}

inline u64 mmio_now_us(void*) {
    return clock_us();
}

inline gfx::g80::G80Bus mmio_bus(G80Device& device) {
    return gfx::g80::G80Bus{&device, &mmio_read32, &mmio_write32, &mmio_barrier, &mmio_now_us};
}

}
