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

// Who may use a device entry that is let go of and taken again while a pipe
// handed out for it still exists. A call is counted in before it looks at
// the entry, and is current only while the pipe's generation is the entry's.
class PipeGate {
public:
    class Use {
    public:
        Use(PipeGate& gate, u32 generation) : gate_(gate) {
            __atomic_add_fetch(&gate_.users_, 1, __ATOMIC_SEQ_CST);
            current_ = generation == gate_.generation();
        }
        ~Use() { __atomic_sub_fetch(&gate_.users_, 1, __ATOMIC_SEQ_CST); }
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;
        bool current() const { return current_; }

    private:
        PipeGate& gate_;
        bool current_ = false;
    };

    u32 generation() const { return __atomic_load_n(&generation_, __ATOMIC_SEQ_CST); }
    // No pipe handed out so far is current any more.
    void revoke() { __atomic_add_fetch(&generation_, 1, __ATOMIC_SEQ_CST); }
    // No call is on the entry.
    bool idle() const { return __atomic_load_n(&users_, __ATOMIC_SEQ_CST) == 0; }

private:
    u32 users_ = 0;
    u32 generation_ = 0;
};

}
