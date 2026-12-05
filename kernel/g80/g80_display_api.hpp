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

#include "../../common/boot_info.hpp"
#include "g80_display.hpp"

// What the kernel calls of the display driver: probe the firmware's mode
// once, take the scan-out over when the driver can hand back a framebuffer,
// and switch modes on the panel afterwards. The cursor entry points drive
// the hardware pointer alone; nothing calls them yet.

namespace hombre::g80 {

bool g80_display_probe(const BootInfo& info);
bool g80_display_take_over(Framebuffer& out);
bool g80_display_set_mode(u32 width, u32 height, Framebuffer& out);
bool g80_cursor_available();
void g80_cursor_shape(const u32* argb64x64, i32 hot_x, i32 hot_y);
void g80_cursor_move(i32 x, i32 y);
void g80_cursor_show(bool visible);
G80DisplayVram g80_display_vram();

// Whether the LUT or the cursor image the firmware scans out lies in video
// memory [start, start + bytes). False before a successful probe.
bool g80_display_firmware_buffer_inside(u64 start, u64 bytes);

}
