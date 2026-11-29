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

#include "patch_registry.hpp"

namespace hombre {

u32 PatchRegistry::reversed(u32 vector, u32 function, u32 current) const {
    for (u32 i = size_; i > 0; --i) {
        const PatchRecord& r = records_[i - 1];
        if (r.vector == vector && r.function == current && r.replaced == function) {
            return i - 1;
        }
    }
    return size_;
}

bool PatchRegistry::undoes(u32 vector, u32 function, u32 current) const {
    return reversed(vector, function, current) != size_;
}

void PatchRegistry::note(u32 vector, u32 function, u32 current, u32 program, u32 task) {
    const u32 i = reversed(vector, function, current);
    if (i != size_) {
        erase(&records_[i]);
    } else if (!full()) {
        records_[size_++] = {vector, function, current, program, task};
    }
}

bool PatchRegistry::references(u32 lo, u32 hi) const {
    const auto inside = [lo, hi](u32 at) { return at >= lo && at < hi; };
    for (u32 i = 0; i < size_; ++i) {
        if (inside(records_[i].function) || inside(records_[i].replaced)) {
            return true;
        }
    }
    return false;
}

void PatchRegistry::drop_vectors(u32 lo, u32 hi) {
    u32 kept = 0;
    for (u32 i = 0; i < size_; ++i) {
        if (records_[i].vector < lo || records_[i].vector >= hi) {
            records_[kept++] = records_[i];
        }
    }
    size_ = kept;
}

const PatchRecord* PatchRegistry::top(u32 vector, u32 current, u32 program) const {
    for (u32 i = size_; i > 0; --i) {
        const PatchRecord& r = records_[i - 1];
        if (r.vector == vector && r.function == current && r.program == program) {
            return &r;
        }
    }
    return nullptr;
}

void PatchRegistry::erase(const PatchRecord* record) {
    for (u32 i = static_cast<u32>(record - records_) + 1; i < size_; ++i) {
        records_[i - 1] = records_[i];
    }
    --size_;
}

}  // namespace hombre
