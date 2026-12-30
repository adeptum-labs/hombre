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

#include "../version.hpp"
#include "potgo_resource.hpp"

namespace hombre {

using m68k::Machine;

namespace {

constexpr char kName[] = "potgo.resource";

// POTGO bit 0 is START; the DAT lines are 8, 10, 12 and 14, each with its
// OUT bit one above.
constexpr u32 kStart = 0x0001;
constexpr u32 kDat = 0x5500;
constexpr u32 kSaved = 0xFF00;

}

struct PotgoNatives {
    static PotgoResource& of(void* ctx) { return *static_cast<PotgoResource*>(ctx); }

    // AllocPotBits(bits D0): the lines given, in D0.
    static void alloc(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).allocate(m.cpu.d[0] & 0xFFFF));
    }

    // FreePotBits(bits D0): the lines given up again.
    static void free(void* ctx, Machine& m) { of(ctx).free(m.cpu.d[0] & 0xFFFF); }

    // WritePotgo(word D0, mask D1): the masked bits of word to POTGO.
    static void write(void* ctx, Machine& m) {
        of(ctx).write(m.cpu.d[0] & 0xFFFF, m.cpu.d[1] & 0xFFFF);
    }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {potgo_lvo::AllocPotBits, PotgoNatives::alloc, "AllocPotBits"},
    {potgo_lvo::FreePotBits, PotgoNatives::free, "FreePotBits"},
    {potgo_lvo::WritePotgo, PotgoNatives::write, "WritePotgo"},
};

}

bool PotgoResource::init(Machine&, Exec& exec, WriteFn write, void* ctx) {
    base_ = 0;
    write_ = write;
    write_ctx_ = ctx;
    allocated_ = 0;
    output_ = 0;
    value_ = 0;
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    base_ = exec.make_native_resource(kName, kHombreLibVersion, vectors_, kVectors, this);
    return base_ != 0;
}

u32 PotgoResource::allocate(u32 bits) {
    const u32 outputs = (bits >> 1) & kDat;
    u32 granted = bits & kDat & ~allocated_;
    if ((allocated_ & kStart) != 0) {
        granted &= outputs;
    }
    allocated_ |= granted;
    output_ = (output_ & ~granted) | (granted & outputs);
    u32 result = granted | (granted & outputs) << 1;
    const bool inputs_used = (allocated_ & kDat & ~output_) != 0;
    if ((bits & kStart) != 0 && (allocated_ & kStart) == 0 && !inputs_used) {
        allocated_ |= kStart;
        result |= kStart;
    }
    return result;
}

void PotgoResource::free(u32 bits) {
    const u32 given = bits & (kDat | kStart);
    allocated_ &= ~given;
    output_ &= ~given;
}

void PotgoResource::write(u32 word, u32 mask) {
    const u32 now = (value_ & ~mask) | (word & mask);
    value_ = now & kSaved;
    if (write_ != nullptr) {
        write_(write_ctx_, static_cast<u16>(value_ | (word & mask & kStart)));
    }
}

}
