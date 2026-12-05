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

#include "../../types.hpp"

// The bus the engine sits on: 32-bit reads and writes of BAR0 registers,
// the barrier that flushes write-combined memory to it, and a monotonic
// clock. Each is a plain function and a context, so a host test can stand
// a fake GPU behind them.

namespace hombre::gfx::g80 {

struct G80Bus {
    void* ctx = nullptr;
    u32 (*rd32)(void* ctx, u32 reg) = nullptr;
    void (*wr32)(void* ctx, u32 reg, u32 value) = nullptr;
    void (*wc_barrier)(void* ctx) = nullptr;
    u64 (*now_us)(void* ctx) = nullptr;
};

struct G80Config {
    G80Bus bus;
    volatile u8* page_cpu = nullptr;  // CPU mapping of the two MiB driver page
    u64 page_linear = 0;              // VRAM address of the driver page
    u64 surface_base_linear = 0;      // VRAM address of Surface::offset 0
    u64 surface_bytes = 0;            // bytes the accelerator may touch
    u64 vram_dma_limit = 0;           // last VRAM byte the engine may reach
};

}
