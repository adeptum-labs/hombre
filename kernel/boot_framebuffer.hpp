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
#include "framebuffer.hpp"

namespace hombre {

namespace boot_framebuffer_detail {

inline constinit Framebuffer scanout{};
inline constinit bool scanout_set = false;
inline constinit u32 scanout_seq = 0;

}

// A display driver that took the scan-out over from the loader's mode
// hands its framebuffer here, and again after each mode change, so that the
// kernel's own screens (the boot log a panic shows, the sad disk) draw in
// what the panel shows. Its callers (boot, and the display's mode switch
// under its lock) are serialised, so setters never run at once.
inline void set_scanout_framebuffer(const Framebuffer& fb) {
    const u32 seq = __atomic_load_n(&boot_framebuffer_detail::scanout_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&boot_framebuffer_detail::scanout_seq, seq + 1, __ATOMIC_RELEASE);
    // The copy below must not move above the odd count a reader looks for.
    __atomic_thread_fence(__ATOMIC_RELEASE);
    boot_framebuffer_detail::scanout = fb;
    __atomic_store_n(&boot_framebuffer_detail::scanout_set, true, __ATOMIC_RELEASE);
    __atomic_store_n(&boot_framebuffer_detail::scanout_seq, seq + 2, __ATOMIC_RELEASE);
}

// The framebuffer the loader handed over, seen through the direct map, or
// the one a display driver took the scan-out over with. Only meaningful
// when info.fb.phys is not 0.
inline Framebuffer make_framebuffer(const BootInfo& info) {
    if (__atomic_load_n(&boot_framebuffer_detail::scanout_set, __ATOMIC_ACQUIRE)) {
        return boot_framebuffer_detail::scanout;
    }
    return Framebuffer(reinterpret_cast<u8*>(info.direct_map_base + info.fb.phys), info.fb.width,
                       info.fb.height, info.fb.pitch_bytes, info.fb.format);
}

// Copies the current scan-out framebuffer, or the loader's when no driver
// took it over (seq is then 0), into out, without waiting or spinning. False
// when a mode change is in progress or happened during the copy, so the
// caller can try again later. A copy taken before a mode change stays
// readable: the drivers map the memory they draw in for the rest of the boot
// and never unmap it; a mode change only rewrites the adapter and redraws in
// it.
inline bool read_scanout(const BootInfo& info, Framebuffer& out, u32& seq) {
    const u32 before = __atomic_load_n(&boot_framebuffer_detail::scanout_seq, __ATOMIC_ACQUIRE);
    if ((before & 1) != 0) {
        return false;
    }
    out = make_framebuffer(info);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const u32 after = __atomic_load_n(&boot_framebuffer_detail::scanout_seq, __ATOMIC_RELAXED);
    if (after != before) {
        return false;
    }
    seq = before;
    return true;
}

}
