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

#include "g80_bus.hpp"
#include "g80_layout.hpp"

// Writes the channel structure the engine reads at boot: the channel words,
// the DMA objects, the 2D object and the handle table. All of it goes
// through the one MiB window BAR0 has into instance memory, which must
// already point at the driver page.

namespace hombre::gfx::g80 {

class InstanceWriter {
public:
    constexpr InstanceWriter(const G80Bus& bus = {}, u64 page = 0, u64 vram_dma_limit = 0)
        : bus_(bus), page_(page), vram_dma_limit_(vram_dma_limit) {}

    // Zeroes the half MiB that holds the channel structure and the engine's
    // private context area.
    void clear() const;

    // Writes every word the engine needs before it can fetch a command.
    void write() const;

    // Reads back one word of the context object, the 2D object and the
    // handle table, to show that the window reaches the page.
    bool verify() const;

private:
    u32 get(u32 offset) const;
    void put(u32 offset, u32 value) const;
    void put_object(u32 offset, const G80DmaObject& object) const;
    void put_handle(u32 slot, u32 handle, u32 context) const;

    G80Bus bus_;
    u64 page_;
    u64 vram_dma_limit_;
};

}
