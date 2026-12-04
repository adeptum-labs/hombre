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

#include "../common/gfx/video_memory.hpp"
#include "../common/m68k_jit.hpp"
#include "page_alloc.hpp"

namespace hombre {

// Opens the guest's window onto the free part of the Bochs adapter's video
// memory when fw_cfg's opt/hombre/vram says force, the adapter is there and
// the guest's RAM was mapped at kGuestBase. The window follows the RAM in
// guest memory; a self-test writes through it and reads back through the
// adapter's own mapping. A window that fails is left out of the guest's
// memory size, though its pages stay mapped.
void vram_window_open(m68k::Machine& machine, m68k::Jit& jit, PhysAllocator& pages,
                      u32 ram_bytes, bool ram_at_guest_base);

// The open window as graphics.library may place bitmap pixels in it; a hook
// without functions while there is no window.
gfx::VideoMemory vram_video_memory();

}
