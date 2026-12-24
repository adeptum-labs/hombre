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

#include "../../abi/hombre_patch.h"
#include "../../types.hpp"

// The x86-64 patches: what exec keeps of each one installed through
// abi/hombre_patch.h. The function on the vector is a stub in guest memory
// that calls the one native all of them share.
namespace hombre {

struct NativePatch {
    static constexpr u32 kName = 32;

    HombrePatchFn fn = nullptr;
    void* user = nullptr;
    u32 library = 0;
    u32 vector = 0;
    u32 stub = 0;
    u32 replaced = 0;  // what the patch was put over
    bool removed = false;  // its stub only forwards to replaced
    char name[kName]{};
};

inline constexpr u32 kMaxNativePatches = 256;

}  // namespace hombre
