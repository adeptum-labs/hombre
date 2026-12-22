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

#include "../common/devlink/wire.hpp"
#include "../common/types.hpp"

namespace hombre {

struct UsbFilter;

// One list of INPUT events at a time, from the dev link's tick to the input
// pump: the tick posts it, the pump plays it through the keyboard's filter
// into the report queues and says when it is over.

// From devlink_tick (boot CPU interrupt, network lock held): the buffer to
// parse the next request's events into; null while an INPUT is still being
// played or its answer is not yet taken.
devlink::InputEvent* devlink_input_begin();

// From devlink_tick, after devlink_input_begin returned a buffer and it was
// filled with `count` (1..kMaxInputEvents) events: posts them for the pump.
// `conn` is the connection that asked.
void devlink_input_commit(usize count, u32 conn);

// From devlink_tick: true once when the posted INPUT is over (played, or
// dropped by a cancel); gives the connection that posted it and the number of
// events played; the mailbox is free again afterwards.
bool devlink_input_done(u32& conn, u32& played);

// From devlink_tick when a connection ends or the link stops: the pump drops
// what is left and lets go of whatever the link holds. Cheap when the link
// never sent input.
void devlink_input_cancel();

// The link's current key report (8 bytes), as the pump last published it, for
// InputPlayer::refusal.
void devlink_input_held_report(u8 (&out)[8]);

// The end of usb_pump_from_interrupt: plays what is due through the filter
// into the report queues.
void devlink_input_pump(const UsbFilter* filter, u64 now_us);

// From the failsafe's keys round on whichever processor runs it: the same,
// but the reports go only to the filter (nothing is queued).
void devlink_input_failsafe_pump(const UsbFilter* filter, u64 now_us);

// kStick* bits (common/stick_bits.hpp) of the link's stick in port 1 or 2 as
// last published; 0 for other ports. Safe from any context.
u8 devlink_input_stick(u32 port);

}
