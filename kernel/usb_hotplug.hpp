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

#include "page_alloc.hpp"

namespace hombre {

// Hot plug of USB mass storage devices on the root ports of the xHCI and
// EHCI controllers, and of keyboards, mice and USB 2 hubs on the xHCI ones,
// with the devices on those hubs' ports. EHCI does not reach behind hubs.
//
// Every call looks at the ports at most every 100 ms: a connection that
// stays for the debounce time is brought up as the boot's scan brings a
// stick up, then opened as a disk and its FAT volumes offered to the
// monitor's browser (see usb_volumes.hpp), each step on a call of its own.
// A device that fails or is no stick is logged and left until its port sees
// a disconnect. A stick pulled out is let go of: its disk fails every read
// from then on, its volumes leave the browser, and the controller's slot
// and memory are given back once the controller confirmed it let go.
//
// Only from the main loop's disk poll, where the browser and the inserts
// read the sticks, never from an interrupt. `pages` gives the memory of the
// new devices.
void usb_hotplug_poll(PhysAllocator& pages);

}
