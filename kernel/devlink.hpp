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

#include "../common/boot_info.hpp"
#include "../common/devlink/link_settings.hpp"
#include "../common/devlink/link_status.hpp"
#include "../common/monitor_request.hpp"
#include "../common/settings_store.hpp"
#include "page_alloc.hpp"

// The dev link: a PC that was paired once sends programs and kernels to this
// machine over TCP port 6510, encrypted and authenticated with Noise XX. It
// runs on lwIP's raw API inside the network tick, under the stack's lock;
// its slow work (keys, the boot stick) runs where net_poll_save runs.

namespace hombre {

// From net_start, after the settings were read and before the stack runs.
// Keeps the settings and, when the link is on and a key exists, listens
// from the next tick on.
void devlink_start(const BootInfo& info, PhysAllocator& pages, const devlink::LinkSettings& s);

// From net_tick, under the network lock, after the stack's poll.
void devlink_tick(u64 now_us);

// From net_poll_save, in normal context: makes the key, saves changed
// settings to the boot stick through stored_text, and works out the running
// kernel's CRC a slice at a time.
void devlink_poll_normal(settings::Text& stored_text);

// From net_request, in the boot CPU's interrupt: only records the request,
// which the next tick applies.
void devlink_request(const MonitorRequest& request);

// From net_snapshot, in the boot CPU's interrupt: what the tick last
// published.
void devlink_snapshot(devlink::DevLinkStatus& out);

// From net_quiesce, with the stack stopped: drops the connection without a
// word on the wire and wipes the keys.
void devlink_quiesce();

}
