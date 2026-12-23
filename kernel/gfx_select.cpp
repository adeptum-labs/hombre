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

#include "gfx_select.hpp"

#include "../common/gfx/g80/g80_accel.hpp"
#include "../common/gfx/g80/g80_layout.hpp"
#include "../common/gfx/vram_window.hpp"
#include "../common/libs/raster.hpp"
#include "../common/m68k/cpu.hpp"
#include "../common/serial.hpp"
#include "boot_log.hpp"
#include "g80/g80_device.hpp"
#include "g80/g80_display_api.hpp"
#include "g80/g80_mmio_bus.hpp"
#include "mmio.hpp"

namespace hombre::gfx_select {

namespace {

using gfx::g80::G80Layout;
using gfx::g80::G80Probe;
using gfx::g80::G80Refusal;

constexpr u64 kWindowCap = 64ull << 20;
static_assert(kWindowCap <= m68k::kVideoWindowRoom);
// How long a careful boot shows the native mode before it puts the
// firmware's back.
constexpr u64 kKeepModeUs = 10'000'000;

struct State {
    bool started = false;
    bool selected = false;
    bool device = false;
    bool display = false;
    bool two_d = false;
    bool attempted = false;
    bool engine = false;
    bool careful = false;
    bool taken = false;
    MmioMapper* mmio = nullptr;
    G80Probe probe{};
    u64 page_linear = 0;
    u64 vram_dma_limit = 0;
    volatile u8* page_cpu = nullptr;
    G84Window window{};
};

constinit State state{};
constinit gfx::g80::G80Accel g80_accel{};
constinit gfx::Accel2D accel2d{};

const char* layout_refusal_text(G80Refusal refusal) {
    switch (refusal) {
    case G80Refusal::Chipset:
        return "chipset";
    case G80Refusal::Bar1:
        return "bar1";
    case G80Refusal::Remap:
        return "remap";
    case G80Refusal::Memory:
        return "memory";
    case G80Refusal::Framebuffer:
        return "framebuffer";
    case G80Refusal::None:
        break;
    }
    return "none";
}

bool aperture(const G80Probe& probe, u64 linear, u64& out) {
    if (probe.bar1_direct) {
        out = linear;
        return true;
    }
    if (linear < probe.bar1_object_base) {
        return false;
    }
    out = linear - probe.bar1_object_base;
    return true;
}

// The engine is used only beside a display this kernel drives: with the
// firmware's mode kept, where the firmware's own buffers lie in video memory
// is unknown, and drawing could overwrite them.
void choose_2d(bool display_native) {
    if (!state.device || !kEnable2d || !display_native) {
        return;
    }
    if (state.careful) {
        serial::write("2d: off for a careful boot\n");
        return;
    }
    G80Probe probe = state.probe;
    const g80::G80DisplayVram vram = g80::g80_display_vram();
    const u64 reserve = vram.base + vram.reserve;
    probe.screen_reserve = hombre::g80::g80_align_u64(reserve, gfx::g80::kPageBytes);

    const G80Layout layout = gfx::g80::g80_layout(probe);
    if (!layout.usable) {
        serial::write("2d: refused: ");
        serial::write(layout_refusal_text(layout.refusal));
        serial::write("\n");
        return;
    }
    const u64 start = layout.window_start;
    const u64 bytes = gfx::window_span(start, layout.window_end, kWindowCap);
    if (bytes < gfx::g80::kPageBytes || start + bytes > 0xFFFFFFFFu) {
        serial::write("2d: no window\n");
        return;
    }

    u64 window_at = 0;
    if (!aperture(probe, start, window_at) || window_at > probe.bar1_bytes ||
        bytes > probe.bar1_bytes - window_at) {
        return;
    }
    const u64 window_phys = g80::g80_device().bar1_phys() + window_at;
    if ((window_phys & (gfx::g80::kPageBytes - 1)) != 0) {
        return;
    }

    u64 page_at = 0;
    if (!aperture(probe, layout.page, page_at) || page_at > probe.bar1_bytes ||
        gfx::g80::kPageBytes > probe.bar1_bytes - page_at) {
        return;
    }
    // The window and the page are written before the takeover, and after a
    // failed one the firmware's LUT and cursor stay on screen: neither may
    // lie in them.
    if (g80::g80_display_firmware_buffer_inside(start, bytes) ||
        g80::g80_display_firmware_buffer_inside(layout.page, gfx::g80::kPageBytes)) {
        serial::write("2d: refused: firmware buffer\n");
        return;
    }
    volatile void* const page = state.mmio->map_write_combining(
        g80::g80_device().bar1_phys() + page_at, gfx::g80::kPageBytes);
    if (page == nullptr) {
        return;
    }

    state.page_cpu = static_cast<volatile u8*>(page);
    state.page_linear = layout.page;
    state.vram_dma_limit = layout.vram_dma_limit;
    state.window = G84Window{start, bytes, window_phys};
    state.two_d = true;
}

}

void start(const BootInfo& info, MmioMapper& mmio) {
    if (state.started) {
        return;
    }
    state.started = true;
    state.careful = (info.flags & kBootFlagCareful) != 0;
    if ((info.flags & kBootFlagForceVesa) != 0) {
        return;
    }
    state.mmio = &mmio;
    state.device = g80::g80_device().probe(info, mmio);
    if (state.device) {
        state.probe = g80::g80_device().facts();
    }
}

void select(bool display_native) {
    if (state.selected) {
        return;
    }
    state.selected = true;
    state.display = display_native;
    choose_2d(display_native);
    serial::write(state.two_d ? "2d: g84\n" : "2d: cpu\n");
    serial::write(display_native ? "display: g84\n" : "display: vesa\n");
}

bool display_native() {
    return state.display;
}

namespace {

// Shows the boot log on the screen and, when wait is set, holds the boot
// until a key goes down, so the screen can be read or photographed. The log
// stops drawing again before the boot goes on.
void show_log(const Framebuffer& screen, bool wait) {
    boot_log::set_screen(screen);
    boot_log::show();
    if (wait && !boot_log::wait_key(0)) {
        serial::write("display: no keyboard to wait for\n");
    }
    boot_log::stop_drawing();
}

}

bool take_over_display(const Framebuffer& firmware, Framebuffer& fb) {
    fb = firmware;
    if (!state.display) {
        return false;
    }
    // Asked once: the caller already draws in the native mode.
    if (state.taken) {
        return true;
    }
    if (state.careful) {
        g80::g80_display_log_probe();
        serial::write("display: careful boot, press a key to take the panel over\n");
        boot_log::set_screen(firmware);
        boot_log::show();
        const bool pressed = boot_log::wait_key(0);
        boot_log::stop_drawing();
        if (!pressed) {
            serial::write("display: no keyboard, firmware mode kept\n");
            state.display = false;
            state.attempted = true;
            return false;
        }
    }
    Framebuffer native = firmware;
    if (!g80::g80_display_take_over(native)) {
        state.display = false;
        // The engine draws only beside a display this kernel drives.
        raster::set_accel(nullptr, nullptr);
        state.engine = false;
        state.attempted = true;
        const bool kept = g80::g80_display_firmware_mode_kept();
        serial::write(kept ? "display: g84 failed, firmware mode kept; press a key\n"
                           : "display: g84 failed and its rollback too\n");
        show_log(firmware, kept);
        return false;
    }
    if (state.careful) {
        serial::write("display: press a key within 10 seconds to keep this mode\n");
        boot_log::set_screen(native);
        boot_log::show();
        const bool kept = boot_log::wait_key(kKeepModeUs);
        boot_log::stop_drawing();
        if (!kept) {
            state.display = false;
            state.attempted = true;
            const bool restored = g80::g80_display_restore_vesa();
            serial::write(restored ? "display: no key, firmware mode restored; press a key\n"
                                   : "display: no key, and the firmware mode did not return\n");
            show_log(firmware, restored);
            return false;
        }
        serial::write("display: g84 mode kept\n");
    }
    fb = native;
    state.taken = true;
    return true;
}

bool give_back_display() {
    if (!state.taken) {
        return true;
    }
    state.taken = false;
    state.display = false;
    return g80::g80_display_restore_vesa();
}

G84Window window() {
    return state.window;
}

bool start_2d() {
    if (!state.two_d || state.attempted) {
        return state.engine;
    }
    state.attempted = true;
    gfx::g80::G80Config config{};
    config.bus = g80::mmio_bus(g80::g80_device());
    config.page_cpu = state.page_cpu;
    config.page_linear = state.page_linear;
    config.surface_base_linear = state.window.start;
    config.surface_bytes = state.window.bytes;
    config.vram_dma_limit = state.vram_dma_limit;
    if (!g80_accel.init(config)) {
        serial::write("2d: engine failed\n");
        return false;
    }
    g80_accel.self_test();
    if (g80_accel.failed()) {
        serial::write("2d: engine failed\n");
        return false;
    }
    accel2d = g80_accel.accel();
    state.engine = true;
    return true;
}

const gfx::Accel2D* accel() {
    return state.engine ? &accel2d : nullptr;
}

}
