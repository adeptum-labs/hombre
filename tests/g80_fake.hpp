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

#include "boot_info.hpp"
#include "g80/g80_bus.hpp"
#include "g80/g80_snapshot.hpp"
#include "g80_vbios_builder.hpp"

#include <map>
#include <utility>
#include <vector>

// A fake G84 with the firmware's VESA state in place, enough of the core and
// cursor channel state machines to run the driver, and knobs that make each
// wait time out or return the wrong value. Every register write outside the
// driver's allowed set is recorded and can be checked.

namespace g80_test {

using hombre::FramebufferInfo;
using hombre::g80::DisplaySnapshot;
using hombre::g80::G80Bus;
using hombre::u32;
using hombre::u64;
using hombre::u8;

struct FakeMethod {
    u32 method;
    u32 reg;
};

inline constexpr FakeMethod kFakeGlobals[] = {
    {0x0084, 0x610bb8},
    {0x0088, 0x610b9c},
};

inline constexpr FakeMethod kFakeDac[] = {
    {0x0400, 0x610b58},
    {0x0404, 0x610bdc},
    {0x0420, 0x610bc4},
};

inline constexpr FakeMethod kFakeSor[] = {
    {0x0600, 0x610b70},
};

inline constexpr FakeMethod kFakePior[] = {
    {0x0700, 0x610b80},
};

// Head 0, typed from the hardware documentation rather than from the
// driver's own table.
inline constexpr FakeMethod kFakeHead[] = {
    {0x0800, 0x610ad8}, {0x0804, 0x610ad0}, {0x0808, 0x610a48},
    {0x080c, 0x610a78}, {0x0810, 0x610ac0}, {0x0814, 0x610af8},
    {0x0818, 0x610b00}, {0x081c, 0x610ae8}, {0x0820, 0x610af0},
    {0x0824, 0x610b08}, {0x0828, 0x610b10}, {0x082c, 0x610a68},
    {0x0830, 0x610a60}, {0x0838, 0x610a40}, {0x0840, 0x610a24},
    {0x0844, 0x610a2c}, {0x0848, 0x610aa8}, {0x084c, 0x610ab0},
    {0x085c, 0x610c5c}, {0x0860, 0x610a84}, {0x0864, 0x610a90},
    {0x0868, 0x610b18}, {0x086c, 0x610b20}, {0x0870, 0x610ac8},
    {0x0874, 0x610a38}, {0x0878, 0x610c50}, {0x0880, 0x610a58},
    {0x0884, 0x610a9c}, {0x089c, 0x610c68}, {0x08a0, 0x610a70},
    {0x08a4, 0x610a50}, {0x08a8, 0x610ae0}, {0x08c0, 0x610b28},
    {0x08c4, 0x610b30}, {0x08c8, 0x610b40}, {0x08d4, 0x610b38},
    {0x08d8, 0x610b48}, {0x08dc, 0x610b50}, {0x0900, 0x610a18},
    {0x0904, 0x610ab8}, {0x0910, 0x610c70}, {0x0914, 0x610c78},
};

class FakeG84 : public G80Bus {
public:
    FakeG84() { preset(); }

    // The bus.
    u32 rd32(u32 offset) override {
        ++now_;
        tick_arm_delay();
        if (offset == 0x610200) {
            return read_core_control();
        }
        if (offset == 0x610300) {
            return read_method_port();
        }
        if (offset == 0x6194e8) {
            return read_handover();
        }
        return peek(offset);
    }

    void wr32(u32 offset, u32 value) override {
        ++now_;
        writes_.push_back({offset, value});
        if (write_hook != nullptr && offset == write_hook_offset) {
            write_hook(write_hook_context, offset);
        }
        if (!allowed(offset)) {
            ++illegal_writes_;
            if (illegal_write_ == 0) {
                illegal_write_ = offset;
            }
            return;
        }
        if (offset == 0x610024) {
            regs_[offset] &= ~(value & 0x70);
            if (value == 0x100) {
                regs_[offset] &= ~0x100u;
            }
            supervisor_intr_ack_ |= value & 0x70;
            advance_supervisor();
            return;
        }
        if (offset == 0x610030) {
            if (value == 0x80000000) {
                supervisor_mask_ack_ = true;
                advance_supervisor();
                return;
            }
            regs_[offset] = value;
            return;
        }
        if (offset == 0x610300) {
            if ((value & 0x80000000u) != 0) {
                send_method(value & 0xffc, regs_[0x610304]);
            } else {
                regs_[offset] = value;
            }
            return;
        }
        if (offset == 0x610200) {
            write_core_control(value);
            return;
        }
        if (offset == 0x6194e8) {
            regs_[offset] = value;
            if ((value & 1) == 0 && !handover_never) {
                handover_polls_ = handover_polls;
            }
            return;
        }
        if (offset == 0x610270 || offset == 0x610280) {
            if (value == 0x2000) {
                regs_[offset] = 0x2000;
            } else if (value == 1) {
                regs_[offset] = cursor_never ? 0x2000 : 0x10000;
            } else {
                regs_[offset] = value;
            }
            return;
        }
        if (offset == 0x647080 || offset == 0x648080) {
            const u32 head = offset == 0x647080 ? 0 : 1;
            latched_cursor_[head] = peek(0x647084 + head * 0x1000);
            cursor_positions.push_back(latched_cursor_[head]);
            regs_[offset] = 0;
            return;
        }
        if (offset == 0x610080 && value == 0x90000000) {
            regs_[offset] = value;
            regs_[0x610300] &= ~0x80000000u;
            return;
        }
        regs_[offset] = value;
    }

    u64 now_us() override { return no_clock ? 0 : now_; }
    void delay_us(u32 us) override { now_ += us; }

    // The mapping shows what video memory already holds.
    bool map_vram(u64 offset, u64 bytes) override {
        if (map_fail || bytes == 0 || offset > kVramBytes || bytes > kVramBytes - offset) {
            return false;
        }
        map_base_ = offset;
        map_bytes_ = bytes;
        bar1_.assign(bytes, 0);
        for (const auto& [index, data] : pages_) {
            const u64 start = index * kPageBytes;
            if (data.empty() || start + kPageBytes <= offset || start >= offset + bytes) {
                continue;
            }
            const u64 from = start > offset ? start : offset;
            const u64 end = start + kPageBytes < offset + bytes ? start + kPageBytes : offset + bytes;
            for (u64 at = from; at < end; ++at) {
                bar1_[at - offset] = data[at - start];
            }
        }
        return true;
    }

    u8* vram_cpu(u64 offset) override {
        if (offset < map_base_ || offset >= map_base_ + map_bytes_ ||
            offset + bar1_offset_shift >= kVramBytes) {
            return nullptr;
        }
        return bar1_.data() + (offset - map_base_);
    }

    void vram_flush() override { ++flushes_; }

    u32 pramin_rd32(u64 offset) override {
        if (offset + 4 > vram_bytes_) {
            ++pramin_past_vram_;
        }
        const u32 saved = peek(0x1700);
        wr32(0x1700, static_cast<u32>(offset >> 16));
        const u32 value = read_vram(offset);
        wr32(0x1700, saved);
        return value;
    }

    void pramin_wr32(u64 offset, u32 value) override {
        if (offset + 4 > vram_bytes_) {
            ++pramin_past_vram_;
        }
        const u32 saved = peek(0x1700);
        wr32(0x1700, static_cast<u32>(offset >> 16));
        write_vram(offset, value);
        wr32(0x1700, saved);
    }

    u32 legacy_rom(u8* out, u32 bytes) override {
        if (legacy_rom_.empty() || out == nullptr) {
            return 0;
        }
        const u32 count = bytes < legacy_rom_.size() ? bytes : static_cast<u32>(legacy_rom_.size());
        for (u32 i = 0; i < count; ++i) {
            out[i] = legacy_rom_[i];
        }
        return count;
    }

    u64 vram_bytes() override { return vram_bytes_; }
    u64 bar1_bytes() override { return bar1_bytes_; }
    u64 bar1_phys() override { return bar1_phys_; }

    // Test controls.
    static constexpr u64 kVramBytes = 512ull << 20;
    static constexpr u64 kPageBytes = 64ull << 10;
    static constexpr u64 kVbiosAddress = 0x03000000;
    static constexpr u64 kBar1Phys = 0xE0000000;
    // Where the firmware keeps its LUT and its (hidden) cursor image, well
    // past the VESA surface.
    static constexpr u64 kFirmwareLut = 0x01000000;
    static constexpr u64 kFirmwareCursor = 0x01010000;

    u32 peek(u32 offset) const {
        const auto it = regs_.find(offset);
        return it == regs_.end() ? 0 : it->second;
    }

    void poke(u32 offset, u32 value) { regs_[offset] = value; }

    u32 method_register(u32 method) const {
        for (const FakeMethod& entry : kFakeGlobals) {
            if (entry.method == method) {
                return entry.reg;
            }
        }
        if (method >= 0x0400 && method < 0x0580) {
            const u32 index = (method - 0x0400) / 0x80;
            for (const FakeMethod& entry : kFakeDac) {
                if (method == entry.method + index * 0x80) {
                    return entry.reg + index * 8;
                }
            }
            return 0;
        }
        if (method >= 0x0600 && method < 0x0680) {
            const u32 index = (method - 0x0600) / 0x40;
            return method == 0x0600 + index * 0x40 ? 0x610b70 + index * 8 : 0;
        }
        if (method >= 0x0700 && method < 0x0800) {
            const u32 index = (method - 0x0700) / 0x40;
            return method == 0x0700 + index * 0x40 ? 0x610b80 + index * 8 : 0;
        }
        if (method < 0x0800 || method >= 0x1000) {
            return 0;
        }
        const u32 head = method >= 0x0c00 ? 1 : 0;
        const u32 relative = method - head * 0x400;
        for (const FakeMethod& entry : kFakeHead) {
            if (entry.method == relative) {
                return entry.reg + head * 0x540;
            }
        }
        return 0;
    }

    u32 method_armed(u32 method) const { return peek(method_register(method) + 4); }
    u32 method_assembly(u32 method) const { return peek(method_register(method)); }

    void set_method(u32 method, u32 value) {
        const u32 reg = method_register(method);
        regs_[reg] = value;
        regs_[reg + 4] = value;
    }

    void set_armed(u32 method, u32 value) { regs_[method_register(method) + 4] = value; }
    void set_assembly(u32 method, u32 value) { regs_[method_register(method)] = value; }

    FramebufferInfo framebuffer() const {
        const u32 size = method_armed(0x0868);
        const u32 storage = method_armed(0x086c);
        return FramebufferInfo{bar1_phys_ + (static_cast<u64>(method_armed(0x0860)) << 8),
                               size & 0x7fff, (size >> 16) & 0x7fff, storage & 0x3ff00,
                               hombre::kFramebufferBgrx8};
    }

    DisplaySnapshot snapshot() {
        DisplaySnapshot state{};
        hombre::g80::capture_snapshot(*this, state);
        return state;
    }

    void install_vbios(const std::vector<u8>& image) {
        write_vram_bytes(kVbiosAddress, image.data(), static_cast<u32>(image.size()));
        regs_[0x619f04] =
            static_cast<u32>(((kVbiosAddress & 0xffffff00) >> 8)) | 0x9;
    }

    void set_legacy_rom(const std::vector<u8>& image) { legacy_rom_ = image; }

    void set_vram_bytes(u64 bytes) { vram_bytes_ = bytes; }
    void set_bar1_bytes(u64 bytes) { bar1_bytes_ = bytes; }

    const std::vector<std::pair<u32, u32>>& writes() const { return writes_; }
    void clear_writes() { writes_.clear(); }
    u32 illegal_write() const { return illegal_write_; }
    u32 illegal_writes() const { return illegal_writes_; }
    u32 flushes() const { return flushes_; }
    u32 pramin_past_vram() const { return pramin_past_vram_; }

    // The firmware's LUT: a ramp of 257 entries with the same value in each
    // 16-bit channel, as a VBIOS loads it.
    void write_firmware_lut(u64 offset) {
        for (u32 i = 0; i < 257; ++i) {
            const u32 level = (i < 256 ? i : 255) * 0x101 >> 2;
            write_vram(offset + i * 8, level | level << 16);
            write_vram(offset + i * 8 + 4, level);
        }
    }

    bool firmware_lut_intact(u64 offset) const {
        for (u32 i = 0; i < 257; ++i) {
            const u32 level = (i < 256 ? i : 255) * 0x101 >> 2;
            if (read_vram32(offset + i * 8) != (level | level << 16) ||
                read_vram32(offset + i * 8 + 4) != level) {
                return false;
            }
        }
        return true;
    }
    bool modeset_happened() const { return modeset_happened_; }

    bool panel_ok() const {
        static constexpr u32 frozen[] = {0x0804, 0x0814, 0x0818, 0x081c,
                                         0x0820, 0x0824, 0x0600};
        for (const u32 method : frozen) {
            if (method_armed(method) != initial_armed(method)) {
                return false;
            }
        }
        return (peek(0x61c004) & 1) != 0;
    }

    bool armed_unchanged() const {
        for (const auto& entry : initial_armed_) {
            if (peek(entry.first + 4) != entry.second) {
                return false;
            }
        }
        return true;
    }

    u32 read_vram32(u64 offset) const {
        if (bar1_offset_shift == 0 && offset >= map_base_ && offset + 4 <= map_base_ + map_bytes_) {
            const u64 index = offset - map_base_;
            return static_cast<u32>(bar1_[index]) | static_cast<u32>(bar1_[index + 1]) << 8 |
                   static_cast<u32>(bar1_[index + 2]) << 16 |
                   static_cast<u32>(bar1_[index + 3]) << 24;
        }
        const auto it = pages_.find(offset / kPageBytes);
        if (it == pages_.end()) {
            return 0;
        }
        const u32 base = static_cast<u32>(offset % kPageBytes);
        if (base + 4 > kPageBytes) {
            return 0;
        }
        return static_cast<u32>(it->second[base]) |
               static_cast<u32>(it->second[base + 1]) << 8 |
               static_cast<u32>(it->second[base + 2]) << 16 |
               static_cast<u32>(it->second[base + 3]) << 24;
    }

    u8 read_vram8(u64 offset) const {
        if (bar1_offset_shift == 0 && offset >= map_base_ && offset < map_base_ + map_bytes_) {
            return bar1_[offset - map_base_];
        }
        const auto it = pages_.find(offset / kPageBytes);
        if (it == pages_.end()) {
            return 0;
        }
        return it->second[offset % kPageBytes];
    }

    // Knobs.
    u32 handover_polls = 2;
    bool handover_never = false;
    u32 acquire_delay = 2;
    bool acquire_stuck = false;
    u32 acquire_first_state = 0x1e0000;
    u32 owned_delay = 2;
    bool owned_never = false;
    u32 method_delay = 1;
    bool method_never = false;
    u32 error_on_method = 0;
    bool error_once = false;  // the error on error_on_method happens once
    bool reset_assembly_on_acquire = false;
    bool dirty_unreplayable = false;
    bool supervisors_always = false;
    u32 arm_delay = 0;
    bool never_complete = false;
    bool cursor_never = false;
    u32 bar1_offset_shift = 0;
    bool map_fail = false;
    bool no_clock = false;
    bool allow_ddc_pad = false;
    std::vector<u32> cursor_positions;
    void (*write_hook)(void* context, u32 offset) = nullptr;
    void* write_hook_context = nullptr;
    u32 write_hook_offset = 0;

private:
    void preset() {
        regs_[0x000000] = 0x084A00A2;
        regs_[0x001700] = 0;
        regs_[0x10020c] = 0x20000000;
        regs_[0x101000] = 0x00400000;
        regs_[0x610000] = 0x827D0110;
        regs_[0x610024] = 0x100;
        regs_[0x610050] = 0x00000002;
        regs_[0x6194e8] = 0x3;
        regs_[0x619f04] =
            static_cast<u32>(((kVbiosAddress & 0xffffff00) >> 8)) | 0x9;
        regs_[0x614100] = 0;
        regs_[0x614104] = 0x001B0047;
        regs_[0x614108] = 0x00040005;
        regs_[0x61c004] = 0x00000001;
        regs_[0x61c030] = 0;
        regs_[0x610184] = 0x0000827d;
        regs_[0x614004] = 0x0000827d;
        // The memory description the firmware's PIO mode uses.
        regs_[0x610380] = 0;
        regs_[0x610384] = 0x0FFFFFFF;
        regs_[0x610388] = 0x00150000;
        regs_[0x61038c] = 0;

        set_method(0x0600, 0x00000001);
        set_method(0x0804, 0x00815AAE);
        set_method(0x0814, 0x039E0640);
        set_method(0x0818, 0x0005001F);
        set_method(0x081c, 0x0016006F);
        set_method(0x0820, 0x039A060F);
        set_method(0x0824, 0x00000001);
        set_method(0x0840, 0xC0000000);
        set_method(0x0844, static_cast<u32>(kFirmwareLut >> 8));
        set_method(0x085c, 0x00000001);
        set_method(0x0860, 0x00000000);
        set_method(0x0864, 0x00000000);
        set_method(0x0868, 0x038405A0);
        set_method(0x086c, 0x00101700);
        set_method(0x0870, 0x0000CF00);
        set_method(0x0874, 0x00000001);
        set_method(0x0880, 0x05000000);
        set_method(0x0884, static_cast<u32>(kFirmwareCursor >> 8));
        set_method(0x089c, 0x00000001);
        set_method(0x08a4, 0x00000000);
        set_method(0x08c0, 0x00000000);
        set_method(0x08c8, 0x038405A0);
        set_method(0x08d8, 0x038405A0);
        set_method(0x08dc, 0x038405A0);

        write_firmware_lut(kFirmwareLut);
        VbiosBuilder builder;
        install_vbios(builder.bytes());
        remember_initial_armed();
    }

    void remember_initial_armed() {
        initial_armed_.clear();
        all_methods_.clear();
        auto add = [this](u32 method) {
            all_methods_.push_back(method);
            initial_armed_.emplace_back(method_register(method), method_armed(method));
        };
        for (const FakeMethod& entry : kFakeGlobals) {
            add(entry.method);
        }
        for (u32 dac = 0; dac < 3; ++dac) {
            for (const FakeMethod& entry : kFakeDac) {
                add(entry.method + dac * 0x80);
            }
        }
        for (u32 sor = 0; sor < 2; ++sor) {
            for (const FakeMethod& entry : kFakeSor) {
                add(entry.method + sor * 0x40);
            }
        }
        for (u32 pior = 0; pior < 3; ++pior) {
            for (const FakeMethod& entry : kFakePior) {
                add(entry.method + pior * 0x40);
            }
        }
        for (u32 head = 0; head < 2; ++head) {
            for (const FakeMethod& entry : kFakeHead) {
                add(entry.method + head * 0x400);
            }
        }
    }

    u32 initial_armed(u32 method) const {
        const u32 reg = method_register(method);
        for (const auto& entry : initial_armed_) {
            if (entry.first == reg) {
                return entry.second;
            }
        }
        return 0;
    }

    bool allowed(u32 offset) const {
        if (offset == 0x001700 || offset == 0x610020 || offset == 0x610024 ||
            offset == 0x610030 || offset == 0x610080 || offset == 0x610184 ||
            offset == 0x610200 || offset == 0x610270 || offset == 0x610280 ||
            offset == 0x610300 || offset == 0x610304 || offset == 0x6194e8 ||
            offset == 0x647080 || offset == 0x647084 || offset == 0x648080 ||
            offset == 0x648084) {
            return true;
        }
        if (offset >= 0x610190 && offset <= 0x6101ac) {
            return true;
        }
        if (offset >= 0x6101d0 && offset <= 0x6101d8) {
            return true;
        }
        if (offset >= 0x6101e0 && offset <= 0x6101e4) {
            return true;
        }
        if (offset >= 0x610380 && offset <= 0x61038c && (offset & 3) == 0) {
            return true;
        }
        if (allow_ddc_pad) {
            static constexpr u32 pads[] = {0x00e138, 0x00e150, 0x00e168, 0x00e180,
                                           0x00e254, 0x00e274, 0x00e764, 0x00e780,
                                           0x00e79c, 0x00e7b8};
            for (const u32 pad : pads) {
                if (offset == pad) {
                    return true;
                }
            }
        }
        return false;
    }

    u32 read_core_control() {
        if (core_acquiring_) {
            if (core_first_read_) {
                core_first_read_ = false;
                return core_first_state_;
            }
            if (acquire_stuck) {
                return 0x1e0000;
            }
            if (core_acquire_polls_ > 0) {
                --core_acquire_polls_;
                return 0x1e0000;
            }
            core_acquiring_ = false;
            regs_[0x610200] = 0;
            return 0;
        }
        if (core_owned_active_) {
            if (!owned_never && owned_polls_ > 0) {
                --owned_polls_;
                if (owned_polls_ == 0) {
                    regs_[0x610200] |= 0x40000000;
                    core_owned_active_ = false;
                }
            }
        }
        return peek(0x610200);
    }

    void write_core_control(u32 value) {
        if (value == 0x00002b00) {
            core_acquiring_ = true;
            core_first_read_ = true;
            core_first_state_ = acquire_first_state;
            core_acquire_polls_ = acquire_delay;
            regs_[0x610200] = value;
            if (reset_assembly_on_acquire) {
                for (const auto& entry : initial_armed_) {
                    regs_[entry.first] = 0;
                }
            }
            if (dirty_unreplayable) {
                regs_[method_register(0x0830)] = 0xdeadbeef;
            }
            return;
        }
        if (value == 0x01000b03) {
            regs_[0x610200] = value;
            if ((peek(0x610300) & 1) != 0) {
                core_owned_active_ = true;
                owned_polls_ = owned_delay;
                if (owned_never) {
                    regs_[0x610200] &= ~0x40000000u;
                }
            }
            return;
        }
        if (core_acquiring_ && (value & 0x800000) != 0) {
            if (core_first_state_ == 0x020000) {
                core_first_state_ = 0x1e0000;
                core_first_read_ = false;
                core_acquire_polls_ = acquire_delay;
            }
            return;
        }
        if (core_acquiring_ && (value & 0x200000) != 0) {
            if (core_first_state_ == 0x030000) {
                core_first_state_ = 0x1e0000;
                core_first_read_ = false;
                core_acquire_polls_ = acquire_delay;
            }
            return;
        }
        regs_[0x610200] = value;
    }

    u32 read_method_port() {
        if (method_pending_reads_ > 0) {
            --method_pending_reads_;
            if (method_pending_reads_ == 0 && !update_active_) {
                regs_[0x610300] &= ~0x80000000u;
            }
        }
        return peek(0x610300);
    }

    u32 read_handover() {
        if ((peek(0x6194e8) & 2) != 0 && !handover_never && handover_polls_ > 0) {
            --handover_polls_;
            if (handover_polls_ == 0) {
                regs_[0x6194e8] &= ~2u;
            }
        }
        return peek(0x6194e8);
    }

    void send_method(u32 method, u32 data) {
        if (method == 0x0080) {
            start_update();
            return;
        }
        if (method == error_on_method) {
            if (error_once) {
                error_on_method = 0;
            }
            channel_error(method, data);
            return;
        }
        const u32 reg = method_register(method);
        if (reg == 0) {
            channel_error(method, data);
            return;
        }
        regs_[reg] = data;
        regs_[0x610300] |= 0x80000000;
        method_pending_reads_ = method_never ? 0 : method_delay;
        if (method_never) {
            regs_[0x610300] |= 0x80000000;
        }
        if (method_pending_reads_ == 0 && !method_never) {
            regs_[0x610300] &= ~0x80000000u;
        }
    }

    void channel_error(u32 method, u32 data) {
        regs_[0x610020] |= 1u << 16;
        regs_[0x610080] = (method & 0x3ff) << 2;
        regs_[0x610084] = data;
        regs_[0x610300] |= 0x80000000;
        method_pending_reads_ = 0;
    }

    void start_update() {
        if (never_complete) {
            update_active_ = true;
            regs_[0x610300] |= 0x80000000;
            return;
        }
        frozen_changed_ = false;
        bool frozen_differs = false;
        for (const u32 method : all_methods_) {
            const u32 reg = method_register(method);
            if (frozen_method(method) && peek(reg) != peek(reg + 4)) {
                frozen_differs = true;
                frozen_changed_ = true;
            }
        }
        if (frozen_differs || supervisors_always) {
            update_active_ = true;
            regs_[0x610300] |= 0x80000000;
            start_stage(1);
            return;
        }
        finish_update();
    }

    bool frozen_method(u32 method) const {
        if (method == 0x0084 || method == 0x0088) {
            return true;
        }
        if ((method >= 0x0400 && method < 0x0580) || (method >= 0x0600 && method < 0x0680) ||
            (method >= 0x0700 && method < 0x0800)) {
            return true;
        }
        if (method < 0x0800 || method >= 0x1000) {
            return false;
        }
        switch (method >= 0x0c00 ? method - 0x400 : method) {
        case 0x0800:
        case 0x0804:
        case 0x0808:
        case 0x080c:
        case 0x0810:
        case 0x0814:
        case 0x0818:
        case 0x081c:
        case 0x0820:
        case 0x0824:
        case 0x0828:
        case 0x082c:
        case 0x0830:
        case 0x0838:
        case 0x0848:
        case 0x084c:
        case 0x0878:
        case 0x08a0:
        case 0x08a8:
        case 0x08c4:
        case 0x08d4:
        case 0x0900:
        case 0x0904:
        case 0x0910:
        case 0x0914:
            return true;
        default:
            return false;
        }
    }

    void start_stage(u32 stage) {
        update_stage_ = stage;
        supervisor_intr_ack_ = 0;
        supervisor_mask_ack_ = false;
        regs_[0x610024] |= 0x10u << (stage - 1);
        regs_[0x610030] = stage_mask(stage);
    }

    u32 stage_mask(u32 stage) const {
        u32 mask = 0x80;  // head 0 being modeset
        if (stage == 1) {
            mask |= 0x20;  // head 0 being disabled
        } else if (stage == 2 && peek(0x610ad0) != peek(0x610ad4)) {
            mask |= 0x200;  // head 0 clock change
        }
        return mask;
    }

    void advance_supervisor() {
        if (!update_active_ || never_complete) {
            return;
        }
        const u32 ack_bit = 0x10u << (update_stage_ - 1);
        if ((supervisor_intr_ack_ & ack_bit) == 0 || !supervisor_mask_ack_) {
            return;
        }
        if (update_stage_ < 3) {
            start_stage(update_stage_ + 1);
            return;
        }
        update_active_ = false;
        finish_update();
    }

    void finish_update() {
        update_active_ = false;
        if (arm_delay != 0) {
            arm_pending_ = arm_delay;
            arm_delay = 0;
            regs_[0x610300] &= ~0x80000000u;
            return;
        }
        copy_assembly_to_armed();
        regs_[0x610300] &= ~0x80000000u;
        method_pending_reads_ = 0;
    }

    void tick_arm_delay() {
        if (arm_pending_ > 0) {
            --arm_pending_;
            if (arm_pending_ == 0) {
                copy_assembly_to_armed();
            }
        }
    }

    void copy_assembly_to_armed() {
        for (const u32 method : all_methods_) {
            const u32 reg = method_register(method);
            regs_[reg + 4] = peek(reg);
        }
        modeset_happened_ = modeset_happened_ || frozen_changed_;
    }

    u8* page(u64 offset, bool create) {
        std::vector<u8>& data = pages_[offset / kPageBytes];
        if (create && data.empty()) {
            data.assign(kPageBytes, 0);
        }
        return data.data();
    }

    u32 read_vram(u64 offset) const { return read_vram32(offset); }

    void write_vram(u64 offset, u32 value) {
        if (bar1_offset_shift == 0 && offset >= map_base_ && offset + 4 <= map_base_ + map_bytes_) {
            const u64 index = offset - map_base_;
            for (u32 i = 0; i < 4; ++i) {
                bar1_[index + i] = static_cast<u8>(value >> (8 * i));
            }
            return;
        }
        if (offset % kPageBytes + 4 > kPageBytes) {
            return;
        }
        u8* target = page(offset, true) + offset % kPageBytes;
        for (u32 i = 0; i < 4; ++i) {
            target[i] = static_cast<u8>(value >> (8 * i));
        }
    }

    void write_vram_bytes(u64 offset, const u8* data, u32 bytes) {
        for (u32 i = 0; i < bytes; ++i) {
            page(offset + i, true)[(offset + i) % kPageBytes] = data[i];
        }
    }

    std::map<u32, u32> regs_;
    std::map<u64, std::vector<u8>> pages_;
    std::vector<u8> bar1_;
    std::vector<std::pair<u32, u32>> writes_;
    std::vector<std::pair<u32, u32>> initial_armed_;
    std::vector<u32> all_methods_;
    std::vector<u8> legacy_rom_;
    u32 illegal_write_ = 0;
    u32 illegal_writes_ = 0;
    u32 flushes_ = 0;
    u32 pramin_past_vram_ = 0;
    u64 now_ = 1;
    u32 map_base_ = 0;
    u64 map_bytes_ = 0;
    u64 vram_bytes_ = kVramBytes;
    u64 bar1_bytes_ = kVramBytes;
    u64 bar1_phys_ = kBar1Phys;

    bool core_acquiring_ = false;
    bool core_first_read_ = false;
    u32 core_first_state_ = 0x1e0000;
    u32 core_acquire_polls_ = 0;
    bool core_owned_active_ = false;
    u32 owned_polls_ = 0;
    u32 method_pending_reads_ = 0;
    u32 handover_polls_ = 0;

    bool update_active_ = false;
    u32 update_stage_ = 0;
    u32 supervisor_intr_ack_ = 0;
    bool supervisor_mask_ack_ = false;
    bool frozen_changed_ = false;
    bool modeset_happened_ = false;
    u32 arm_pending_ = 0;
    u32 latched_cursor_[2] = {};
};

}
