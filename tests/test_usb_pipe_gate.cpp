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

#include "check.hpp"
#include "usb_pipe_gate.hpp"

using namespace hombre;

namespace {

void a_call_keeps_the_entry_busy_until_it_returns() {
    PipeGate gate;
    CHECK(gate.idle());
    {
        const PipeGate::Use use(gate, gate.generation());
        CHECK(use.current());
        gate.revoke();
        CHECK(!gate.idle());
    }
    CHECK(gate.idle());
}

void an_old_pipe_never_reaches_a_later_device() {
    PipeGate gate;
    const u32 first = gate.generation();
    gate.revoke();
    const PipeGate::Use late(gate, first);
    CHECK(!late.current());
    const PipeGate::Use next(gate, gate.generation());
    CHECK(next.current());
}

}

int main() {
    a_call_keeps_the_entry_busy_until_it_returns();
    an_old_pipe_never_reaches_a_later_device();
    return check::finish("test_usb_pipe_gate");
}
