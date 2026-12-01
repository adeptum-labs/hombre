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

#include "table_memory.hpp"

// While one of these lives, the tables get as many blocks of memory as it
// allows and none after them.
class FailingMemory {
public:
    explicit FailingMemory(hombre::u32 allowed) : before_(hombre::TableMemory::take) {
        left_ = allowed;
        refused_ = 0;
        hombre::TableMemory::take = &take;
    }
    ~FailingMemory() { hombre::TableMemory::take = before_; }

    FailingMemory(const FailingMemory&) = delete;
    FailingMemory& operator=(const FailingMemory&) = delete;

    // How many requests got nothing.
    static hombre::u32 refused() { return refused_; }

private:
    static void* take(hombre::usize bytes) {
        if (left_ == 0) {
            ++refused_;
            return nullptr;
        }
        --left_;
        return hombre::TableMemory::from_heap(bytes);
    }

    static inline hombre::u32 left_ = 0;
    static inline hombre::u32 refused_ = 0;
    void* (*before_)(hombre::usize bytes);
};
