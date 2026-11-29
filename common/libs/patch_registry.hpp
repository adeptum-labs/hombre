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

// What SetFunction put on library vectors: pure bookkeeping, no access to
// the guest. The vector bytes alone say what runs; the records keep patch
// code loaded and say what to put back when a program is ended.
namespace hombre {

// A function put on a vector and the one it replaced there.
struct PatchRecord {
    u32 vector = 0;
    u32 function = 0;
    u32 replaced = 0;
    u32 program = 0;  // the owner; 0 for a library or the kernel
    u32 task = 0;
};

class PatchRegistry {
public:
    static constexpr u32 kMaxPatches = 1024;

    void clear() { size_ = 0; }
    u32 size() const { return size_; }
    bool full() const { return size_ == kMaxPatches; }

    // Whether writing function over current undoes a record of vector.
    bool undoes(u32 vector, u32 function, u32 current) const;

    // Function was written on vector, which held current: undoes the record
    // that this reverses, else adds one. A full registry adds none.
    void note(u32 vector, u32 function, u32 current, u32 program, u32 task);

    // Whether a function or replaced function of a record lies in [lo, hi).
    bool references(u32 lo, u32 hi) const;

    // Forgets the records of the vectors in [lo, hi).
    void drop_vectors(u32 lo, u32 hi);

    // The latest record of program that put current on vector, else null.
    const PatchRecord* top(u32 vector, u32 current, u32 program) const;

    // Record i, 0 the oldest, i < size().
    const PatchRecord& at(u32 i) const { return records_[i]; }

    void erase(const PatchRecord* record);

private:
    // The index of the latest record this write reverses, else size_.
    u32 reversed(u32 vector, u32 function, u32 current) const;

    PatchRecord records_[kMaxPatches]{};
    u32 size_ = 0;
};

}  // namespace hombre
