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

#include "types.hpp"

namespace hombre {

// How long each nap of a wait for a device may last: first_us, doubling
// up to most_us, never past what is left of the wait.
class WakeBackoff {
public:
    constexpr WakeBackoff(u64 first_us, u64 most_us) : step_(first_us), most_(most_us) {}

    constexpr u64 next(u64 left_us) {
        const u64 nap = step_ < left_us ? step_ : left_us;
        step_ = step_ * 2 < most_ ? step_ * 2 : most_;
        return nap;
    }

private:
    u64 step_;
    u64 most_;
};

inline constexpr u64 kIoFirstNapUs = 20;
inline constexpr u64 kIoMostNapUs = 1000;

}
