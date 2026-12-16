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

// A value that only changes through atomic operations, relaxed unless named
// otherwise. Reads and writes arrive on any processor with no lock held. There is no constructor,
// so a device whose state is held this way stays constant initialised.

namespace hombre {

template <typename T>
class Relaxed {
public:
    T load() { return __atomic_load_n(&value_, __ATOMIC_RELAXED); }

    void store(T written) { __atomic_store_n(&value_, written, __ATOMIC_RELAXED); }

    // For a value that tells of others: a processor that acquires what was
    // released sees everything written before the release.
    T load_acquire() { return __atomic_load_n(&value_, __ATOMIC_ACQUIRE); }

    void store_release(T written) { __atomic_store_n(&value_, written, __ATOMIC_RELEASE); }

    T exchange(T written) { return __atomic_exchange_n(&value_, written, __ATOMIC_RELAXED); }

    // Writes written if the value still is expected and says so; otherwise
    // expected receives the value as it is.
    bool compare_exchange(T& expected, T written) {
        return __atomic_compare_exchange_n(&value_, &expected, written, false, __ATOMIC_RELAXED,
                                           __ATOMIC_RELAXED);
    }

    void fetch_or(T bits) { static_cast<void>(__atomic_fetch_or(&value_, bits, __ATOMIC_RELAXED)); }

    void fetch_and(T bits) {
        static_cast<void>(__atomic_fetch_and(&value_, bits, __ATOMIC_RELAXED));
    }

private:
    T value_;
};

}
