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

#include "../../m68k/cpu.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "potgo_resource_lvo.hpp"

// potgo.resource written in C++: the four pot lines of the Paula's POTGO
// register, which a program takes before it reads a second button. Programs
// and lowlevel.library ask it for the DAT lines they mean to drive, and it
// gives back the ones that are free, so that two of them never drive the
// same line. WritePotgo sets the bits a program owns.

namespace hombre {

class PotgoResource {
public:
    // Takes the value WritePotgo settled on.
    using WriteFn = void (*)(void* ctx, u16 value);

    // Makes potgo.resource and adds it to exec's resource list. exec must be
    // initialised. False if exec runs out of memory or native ids.
    // helper: makes the resource itself, no resource function
    bool init(m68k::Machine& m, Exec& exec, WriteFn write, void* ctx);

    // helper: gives the base
    u32 base() const { return base_; }

private:
    friend struct PotgoNatives;
    static constexpr u32 kVectors = potgo_lvo::Last / 6;

    // The lines asked for in bits that are free, and what they give back.
    u32 allocate(u32 bits);
    void free(u32 bits);
    void write(u32 word, u32 mask);

    WriteFn write_ = nullptr;
    void* write_ctx_ = nullptr;
    u32 base_ = 0;
    u32 allocated_ = 0;  // the DAT and START lines taken now
    u32 output_ = 0;     // of those, the ones asked for as outputs
    u32 value_ = 0;      // what POTGO holds of the bits written so far
    NativeVector vectors_[kVectors]{};
};

}
