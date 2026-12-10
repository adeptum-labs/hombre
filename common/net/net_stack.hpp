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

#include "net_device.hpp"

namespace hombre::net {

inline constexpr u32 kFramesPerPoll = 32;
inline constexpr u32 kGatewayRetryMs = 2000;

// Every entry point below needs the network lock, port_hooks().core_locked().

// Starts lwIP in heap. Once per process. False for a null or short heap.
bool stack_init(u8* heap, u64 heap_bytes);
// Gives the interface its card and first settings. False when it has one already.
bool stack_attach(Iface iface, const NetDevice& device, const IfaceSettings& settings);
// On or off, automatic or manual; takes effect at once and logs.
void stack_configure(Iface iface, const IfaceSettings& settings);
// Per interface with a card: service, at most kFramesPerPoll frames in, then lwIP's
// timers and the gateway check. Never waits. The default route is wired while it
// is up with an address, then WiFi.
void stack_poll();
void stack_status(IfaceStatus (&out)[kIfaceCount]);
IfaceSettings stack_settings(Iface iface);

}
