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

#include "g80_display_api.hpp"

#include "../../common/serial.hpp"
#include "../clock.hpp"
#include "g80_device.hpp"

#include <new>

namespace hombre::g80 {

static_assert(kBootInfoEdidBytes == kEdidBytes);

namespace {

class DeviceBus final : public G80Bus {
public:
    u32 rd32(u32 offset) override { return g80_device().rd32(offset); }
    void wr32(u32 offset, u32 value) override { g80_device().wr32(offset, value); }
    u64 now_us() override { return clock_us(); }
    void delay_us(u32 us) override { ::hombre::delay_us(us); }

    bool map_vram(u64 offset, u64 bytes) override {
        return g80_device().map_vram(offset, bytes);
    }
    u8* vram_cpu(u64 offset) override { return g80_device().vram_cpu(offset); }
    void vram_flush() override { g80_device().vram_flush(); }

    u32 pramin_rd32(u64 offset) override { return g80_device().pramin_rd32(offset); }
    void pramin_wr32(u64 offset, u32 value) override {
        g80_device().pramin_wr32(offset, value);
    }

    u32 legacy_rom(u8* out, u32 bytes) override {
        return g80_device().legacy_rom(out, bytes);
    }

    u64 vram_bytes() override { return g80_device().vram_bytes(); }
    u64 bar1_bytes() override { return g80_device().bar1_bytes(); }
    u64 bar1_phys() override { return g80_device().bar1_phys(); }
};

alignas(DeviceBus) u8 bus_storage[sizeof(DeviceBus)];
DeviceBus* bus = nullptr;

void serial_line(void*, const char* text) {
    serial::write(text);
    serial::write("\n");
}

alignas(G80Display) u8 display_storage[sizeof(G80Display)];
G80Display* display = nullptr;
constinit bool probed = false;
constinit bool probe_result = false;
constinit bool taken = false;
// One takeover per boot: after a failure or a restore the firmware's mode
// stays.
constinit bool attempted = false;
constinit Framebuffer taken_framebuffer{};

DeviceBus& bus_instance() {
    if (bus == nullptr) {
        bus = new (bus_storage) DeviceBus;
    }
    return *bus;
}

G80Display& instance() {
    if (display == nullptr) {
        display = new (display_storage) G80Display(bus_instance());
        display->set_log(G80Log{nullptr, &serial_line});
    }
    return *display;
}

}

bool g80_display_probe(const BootInfo& info) {
    if (probed) {
        return probe_result;
    }
    probed = true;
    DisplayBoot boot{};
    boot.fb = info.fb;
    boot.force_vesa = (info.flags & kBootFlagForceVesa) != 0;
    if (info.edid_bytes == kEdidBytes) {
        boot.edid_bytes = kEdidBytes;
        __builtin_memcpy(boot.edid, info.edid, kEdidBytes);
    }
    if (!boot.force_vesa && !g80_device().present()) {
        serial::write("g80: no device\n");
        return false;
    }
    probe_result = instance().probe(boot) == Refusal::None;
    return probe_result;
}

bool g80_display_take_over(Framebuffer& out) {
    if (display == nullptr) {
        return false;
    }
    if (taken) {
        out = taken_framebuffer;
        return true;
    }
    if (attempted) {
        return false;
    }
    attempted = true;
    Framebuffer framebuffer;
    if (display->take_over(framebuffer) != Refusal::None) {
        return false;
    }
    taken_framebuffer = framebuffer;
    taken = true;
    out = framebuffer;
    return true;
}

void g80_display_log_probe() {
    if (probe_result && !taken) {
        display->log_probe();
    }
}

bool g80_display_restore_vesa() {
    if (display == nullptr || !taken) {
        return false;
    }
    taken = false;
    return display->restore_vesa() == Refusal::None;
}

bool g80_display_firmware_mode_kept() {
    return display != nullptr && display->state() == DisplayState::Vesa;
}

bool g80_display_set_mode(u32 width, u32 height, Framebuffer& out) {
    return display != nullptr && display->set_mode(width, height, out);
}

bool g80_cursor_available() {
    return display != nullptr && display->cursor_available();
}

void g80_cursor_shape(const u32* argb64x64, i32, i32) {
    if (display != nullptr) {
        display->cursor_shape(argb64x64);
    }
}

void g80_cursor_move(i32 x, i32 y) {
    if (display != nullptr) {
        display->cursor_move(x, y);
    }
}

void g80_cursor_show(bool visible) {
    if (display != nullptr) {
        display->cursor_show(visible);
    }
}

G80DisplayVram g80_display_vram() {
    return display != nullptr ? display->vram() : G80DisplayVram{};
}

bool g80_display_firmware_buffer_inside(u64 start, u64 bytes) {
    if (!probe_result) {
        return false;
    }
    const FirmwareBuffers buffers = firmware_buffers(display->snapshot(), display->chosen().head);
    return firmware_buffer_inside(buffers, start, bytes);
}

}
