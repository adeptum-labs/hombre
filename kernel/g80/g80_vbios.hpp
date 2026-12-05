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

#include "../../common/types.hpp"
#include "g80_bus.hpp"
#include "g80_regs.hpp"

// Reading the adapter's option ROM. The tables are used only to cross-check
// what the firmware set up: which output drives the panel, which heads may
// drive it, its DDC port and the strap-selected panel mode. Nothing read
// here is ever written back to the adapter.

namespace hombre::g80 {

inline constexpr u32 kG80VbiosMaxBytes = 128u << 10;
inline constexpr u32 kG80VbiosImageLimit = 1u << 20;
inline constexpr u32 kG80VbiosHeaderBytes = 0x1000;
inline constexpr u32 kG80DcbEnd = 0xe;
inline constexpr u32 kG80DcbSkip = 0xf;

// Bounds-checked little-endian reads. A read that would end past the image
// fails and leaves the output alone.
struct VbiosView {
    const u8* data = nullptr;
    u32 size = 0;

    bool contains(u32 offset, u32 bytes) const {
        return data != nullptr && offset <= size && bytes <= size - offset;
    }

    bool read8(u32 offset, u8& out) const {
        if (!contains(offset, 1)) {
            return false;
        }
        out = data[offset];
        return true;
    }

    bool read16(u32 offset, u16& out) const {
        if (!contains(offset, 2)) {
            return false;
        }
        out = static_cast<u16>(data[offset] | data[offset + 1] << 8);
        return true;
    }

    bool read32(u32 offset, u32& out) const {
        if (!contains(offset, 4)) {
            return false;
        }
        out = static_cast<u32>(data[offset]) | static_cast<u32>(data[offset + 1]) << 8 |
              static_cast<u32>(data[offset + 2]) << 16 |
              static_cast<u32>(data[offset + 3]) << 24;
        return true;
    }

    bool find(const u8* needle, u32 length, u32& offset) const {
        if (data == nullptr || length == 0 || length > size) {
            return false;
        }
        for (u32 i = 0; i + length <= size; ++i) {
            u32 k = 0;
            while (k < length && data[i + k] == needle[k]) {
                ++k;
            }
            if (k == length) {
                offset = i;
                return true;
            }
        }
        return false;
    }
};

struct VbiosMode {
    u32 clock_khz = 0;
    u32 hdisplay = 0;
    u32 hsync_start = 0;
    u32 hsync_end = 0;
    u32 htotal = 0;
    u32 vdisplay = 0;
    u32 vsync_start = 0;
    u32 vsync_end = 0;
    u32 vtotal = 0;
    bool hsync_positive = false;
    bool vsync_positive = false;
};

struct VbiosInfo {
    u32 image_bytes = 0;
    u16 device_id = 0;
    bool checksum_ok = false;
    bool has_bit = false;
    bool mobile = false;

    bool has_pll_limits = false;
    u32 pll_limits = 0;
    u32 pll_version = 0;
    u32 pll_ref_khz = 0;
    u32 vpll0_ref_khz = 0;
    u32 vpll1_ref_khz = 0;

    bool has_fp_table = false;
    u32 fp_table = 0;
    bool has_lvds_table = false;
    u32 lvds_table = 0;

    bool has_lvds = false;
    u32 lvds_head_mask = 0;
    u32 lvds_sor = 0;
    u32 lvds_edid_port = 0xff;
    u32 lvds_bus = 0;
    u32 lvds_edid_source = 0;
    u32 lvds_sub_link_mask = 0;

    bool has_ddc = false;
    u32 ddc_port = 0xff;
    u32 ddc_pad = 0;

    bool has_strap_mode = false;
    VbiosMode strap_mode;
};

// A valid image starts with one of the signatures the VBIOS shares with the
// option ROM, has the PCI data structure the card id in it and a PC image
// length of at least one sector. The checksum is reported but a failure does
// not reject the image: the copy in video memory is a run-time shadow the
// VBIOS may have changed.
inline Refusal vbios_image_view(const u8* image, u32 size, VbiosView& view, VbiosInfo& info) {
    if (image == nullptr || size < 0x20) {
        return Refusal::VbiosInvalid;
    }
    u16 signature = 0;
    VbiosView probe{image, size};
    if (!probe.read16(0, signature)) {
        return Refusal::VbiosInvalid;
    }
    if (signature != 0xAA55 && signature != 0xBB77 && signature != 0x4E56) {
        return Refusal::VbiosInvalid;
    }
    u16 pcir = 0;
    if (!probe.read16(0x18, pcir)) {
        return Refusal::VbiosInvalid;
    }
    u32 pcir_signature = 0;
    if (!probe.read32(pcir, pcir_signature)) {
        return Refusal::VbiosInvalid;
    }
    if (pcir_signature != 0x52494350 && pcir_signature != 0x53494752 &&
        pcir_signature != 0x5344504E) {
        return Refusal::VbiosInvalid;
    }
    u16 vendor = 0;
    u16 device = 0;
    u16 sectors = 0;
    u8 code_type = 0;
    if (!probe.read16(pcir + 4, vendor) || !probe.read16(pcir + 6, device) ||
        !probe.read16(pcir + 0x10, sectors) || !probe.read8(pcir + 0x14, code_type)) {
        return Refusal::VbiosInvalid;
    }
    if (vendor != kG80VendorNvidia || sectors == 0 || code_type != 0) {
        return Refusal::VbiosInvalid;
    }
    u64 length = static_cast<u64>(sectors) * 512;
    if (length > size) {
        length = size;
    }
    view = VbiosView{image, static_cast<u32>(length)};
    info.image_bytes = static_cast<u32>(length);
    info.device_id = device;

    u8 sum = 0;
    for (u32 i = 0; i < info.image_bytes; ++i) {
        sum = static_cast<u8>(sum + image[i]);
    }
    info.checksum_ok = sum == 0;
    return Refusal::None;
}

inline void vbios_parse_pll_limits(const VbiosView& view, VbiosInfo& info);

// The pointer to the flat-panel mode table in the 'D' token and to the LVDS
// table in the 'L' token.
inline void vbios_parse_bit(const VbiosView& view, VbiosInfo& info) {
    static constexpr u8 marker[5] = {0xFF, 0xB8, 0x42, 0x49, 0x54};
    u32 b = 0;
    if (!view.find(marker, sizeof marker, b)) {
        return;
    }
    u16 signature = 0;
    u32 tag = 0;
    u16 version = 0;
    u8 header = 0;
    u8 token_size = 0;
    u8 token_count = 0;
    if (!view.read16(b, signature) || !view.read32(b + 2, tag) ||
        !view.read16(b + 6, version) || !view.read8(b + 8, header) ||
        !view.read8(b + 9, token_size) || !view.read8(b + 10, token_count)) {
        return;
    }
    if (signature != 0xB8FF || tag != 0x00544942 || version != 0x0100 || header != 12 ||
        token_size < 6 || token_count > 64 || !view.contains(b + header, token_size * token_count)) {
        return;
    }
    info.has_bit = true;
    for (u32 i = 0; i < token_count; ++i) {
        const u32 token = b + header + i * token_size;
        u8 id = 0;
        u8 token_version = 0;
        u16 data_size = 0;
        u16 data = 0;
        if (!view.read8(token, id) || !view.read8(token + 1, token_version) ||
            !view.read16(token + 2, data_size) || !view.read16(token + 4, data) || data == 0) {
            continue;
        }
        if (id == 'i' && data_size >= 6) {
            u8 features = 0;
            if (view.read8(data + 5, features)) {
                info.mobile = (features & 0x10) != 0;
            }
        } else if (id == 'C' && data_size >= 4) {
            u32 limits = 0;
            if (token_version == 1 && data_size >= 10) {
                u16 pointer = 0;
                if (view.read16(data + 8, pointer)) {
                    limits = pointer;
                }
            } else if (token_version == 2) {
                view.read32(data, limits);
            }
            if (limits != 0) {
                info.pll_limits = limits;
            }
        } else if (id == 'D' && token_version == 1 && data_size == 4) {
            u16 table = 0;
            if (view.read16(data + 2, table) && table != 0) {
                info.has_fp_table = true;
                info.fp_table = table;
            }
        } else if (id == 'L' && data_size >= 2) {
            u16 table = 0;
            if (view.read16(data, table) && table != 0) {
                info.has_lvds_table = true;
                info.lvds_table = table;
            }
        }
    }
    vbios_parse_pll_limits(view, info);
}

// The PLL limits table: diagnostics only. In a version 0x30 table each entry
// names a record whose reference clock sits at +28; 0 there means the
// crystal. A version 0x40 table carries the clock itself.
inline void vbios_parse_pll_limits(const VbiosView& view, VbiosInfo& info) {
    if (info.pll_limits == 0) {
        return;
    }
    u8 version = 0;
    u8 header = 0;
    u8 entry_size = 0;
    u8 count = 0;
    if (!view.read8(info.pll_limits, version) || !view.read8(info.pll_limits + 1, header) ||
        !view.read8(info.pll_limits + 2, entry_size) || !view.read8(info.pll_limits + 3, count)) {
        return;
    }
    if (version == 0x30) {
        info.has_pll_limits = true;
        info.pll_version = version;
        for (u32 i = 0; i < count; ++i) {
            const u32 entry = info.pll_limits + header + i * entry_size;
            u8 type = 0;
            u16 pointer = 0;
            u32 reg = 0;
            if (!view.read8(entry, type) || !view.read16(entry + 1, pointer) ||
                !view.read32(entry + 3, reg)) {
                break;
            }
            u32 reference = 0;
            view.read32(static_cast<u32>(pointer) + 28, reference);
            if (type == 0x80) {
                info.vpll0_ref_khz = reference;
            } else if (type == 0x81) {
                info.vpll1_ref_khz = reference;
            }
        }
    } else if (version == 0x40) {
        u16 reference = 0;
        if (view.read16(info.pll_limits + header + 9, reference)) {
            info.has_pll_limits = true;
            info.pll_version = version;
            info.pll_ref_khz = static_cast<u32>(reference) * 1000;
        }
    }
}

// Reads the tables the DCB names. A DCB that is absent or not version 4.0,
// or whose single LVDS entry has no unique output, refuses: the driver does
// not understand a board without them.
inline Refusal vbios_parse_dcb(const VbiosView& view, VbiosInfo& info) {
    u16 d = 0;
    if (!view.read16(0x36, d) || d == 0) {
        return Refusal::VbiosInvalid;
    }
    u8 version = 0;
    u8 header = 0;
    u8 count = 0;
    u8 entry_size = 0;
    u32 signature = 0;
    if (!view.read8(d, version) || !view.read8(d + 1, header) || !view.read8(d + 2, count) ||
        !view.read8(d + 3, entry_size) || !view.read32(d + 6, signature)) {
        return Refusal::VbiosInvalid;
    }
    if (version != 0x40 || header < 23 || entry_size < 8 || signature != 0x4EDCBDCB) {
        return Refusal::VbiosInvalid;
    }
    u16 ccb = 0;
    view.read16(d + 4, ccb);

    u32 lvds_count = 0;
    u32 lvds_entry[2] = {};
    u32 lvds_specific[2] = {};
    for (u32 i = 0; i < count; ++i) {
        const u32 entry = d + header + i * entry_size;
        u32 first = 0;
        if (!view.read32(entry, first) || first == 0 || first == 0xFFFFFFFF) {
            break;
        }
        const u32 type = first & 0xf;
        if (type == kG80DcbEnd) {
            break;
        }
        if (type == kG80DcbSkip || type == 1 || type == 2 || type == 6) {
            continue;
        }
        if (type != 3 || ((first >> 20) & 0xf) != 0) {
            continue;
        }
        u32 second = 0;
        if (!view.read32(entry + 4, second)) {
            break;
        }
        if (lvds_count < 2) {
            lvds_entry[lvds_count] = first;
            lvds_specific[lvds_count] = second;
        }
        ++lvds_count;
    }
    if (lvds_count == 0) {
        return Refusal::NoLvdsInDcb;
    }
    if (lvds_count > 1) {
        return Refusal::AmbiguousLvds;
    }
    const u32 first = lvds_entry[0];
    const u32 specific = lvds_specific[0];
    const u32 resources = (first >> 24) & 0xf;
    if (resources != 1 && resources != 2) {
        return Refusal::VbiosInvalid;
    }
    info.has_lvds = true;
    info.lvds_head_mask = (first >> 8) & 0xf;
    info.lvds_edid_port = (first >> 4) & 0xf;
    info.lvds_bus = (first >> 16) & 0xf;
    info.lvds_sor = resources == 1 ? 0 : 1;
    info.lvds_edid_source = specific & 0x3;
    info.lvds_sub_link_mask = (specific >> 4) & 0x3;

    if (ccb != 0 && info.lvds_edid_port != 0xf) {
        u8 ccb_version = 0;
        u8 ccb_header = 0;
        u8 ccb_count = 0;
        u8 ccb_entry_size = 0;
        if (view.read8(ccb, ccb_version) && view.read8(ccb + 1, ccb_header) &&
            view.read8(ccb + 2, ccb_count) && view.read8(ccb + 3, ccb_entry_size) &&
            ccb_version == 0x40 && ccb_entry_size >= 4 && info.lvds_edid_port < ccb_count) {
            u32 entry = 0;
            if (view.read32(ccb + ccb_header + info.lvds_edid_port * ccb_entry_size, entry) &&
                (entry >> 24) == 5) {
                const u32 port = entry & 0xf;
                if (port < 10) {
                    info.has_ddc = true;
                    info.ddc_port = port;
                    info.ddc_pad = kG80I2cPads[port];
                }
            }
        }
    }
    return Refusal::None;
}

// The panel mode the strap selects from the flat-panel table and the LVDS
// translate table. A missing or malformed table, strap 0xF or index 0xF
// leaves no mode, which is not a refusal.
inline bool vbios_strap_mode(const VbiosView& view, const VbiosInfo& info, u32 strap,
                             VbiosMode& out) {
    if (!info.has_fp_table || !info.has_lvds_table) {
        return false;
    }
    u8 fp_version = 0;
    u8 fp_header = 0;
    u8 fp_record = 0;
    u8 fp_entries = 0;
    if (!view.read8(info.fp_table, fp_version) || fp_version != 0x20 ||
        !view.read8(info.fp_table + 1, fp_header) || !view.read8(info.fp_table + 2, fp_record) ||
        !view.read8(info.fp_table + 3, fp_entries)) {
        return false;
    }
    u8 lvds_version = 0;
    u8 lvds_header = 0;
    u8 lvds_record = 0;
    if (!view.read8(info.lvds_table, lvds_version) || lvds_version != 0x40 ||
        !view.read8(info.lvds_table + 1, lvds_header) || lvds_header < 7 ||
        !view.read8(info.lvds_table + 2, lvds_record) || lvds_record == 0) {
        return false;
    }
    if (strap == 0xf) {
        return false;
    }
    const u32 translate = info.lvds_table + lvds_header + 1;
    u8 index = 0;
    if (!view.read8(translate + strap * lvds_record, index) || index == 0xf || index >= fp_entries) {
        return false;
    }
    const u32 entry = info.fp_table + fp_header + static_cast<u32>(fp_record) * index;
    if (entry < 7) {
        return false;
    }
    const u32 mode = entry - 7;
    u16 clock = 0;
    u16 hdisplay = 0;
    u16 hsync_start = 0;
    u16 hsync_end = 0;
    u16 htotal = 0;
    u16 vdisplay = 0;
    u16 vsync_start = 0;
    u16 vsync_end = 0;
    u16 vtotal = 0;
    u8 flags = 0;
    if (!view.read16(mode + 7, clock) || !view.read16(mode + 11, hdisplay) ||
        !view.read16(mode + 17, hsync_start) || !view.read16(mode + 19, hsync_end) ||
        !view.read16(mode + 21, htotal) || !view.read16(mode + 25, vdisplay) ||
        !view.read16(mode + 31, vsync_start) || !view.read16(mode + 33, vsync_end) ||
        !view.read16(mode + 35, vtotal) || !view.read8(mode + 37, flags)) {
        return false;
    }
    VbiosMode parsed{};
    parsed.clock_khz = static_cast<u32>(clock) * 10;
    parsed.hdisplay = hdisplay + 1;
    parsed.hsync_start = hsync_start + 1;
    parsed.hsync_end = hsync_end + 1;
    parsed.htotal = htotal + 1;
    parsed.vdisplay = vdisplay + 1;
    parsed.vsync_start = vsync_start + 1;
    parsed.vsync_end = vsync_end + 1;
    parsed.vtotal = vtotal + 1;
    parsed.hsync_positive = (flags & 0x10) != 0;
    parsed.vsync_positive = (flags & 0x01) != 0;
    out = parsed;
    return true;
}

// Reads the tables' diagnostics but not the DCB.
inline Refusal parse_vbios(const u8* image, u32 size, VbiosInfo& out) {
    VbiosInfo info{};
    VbiosView view{};
    const Refusal refusal = vbios_image_view(image, size, view, info);
    if (refusal != Refusal::None) {
        return refusal;
    }
    vbios_parse_bit(view, info);
    const Refusal dcb = vbios_parse_dcb(view, info);
    if (dcb != Refusal::None) {
        return dcb;
    }
    out = info;
    return Refusal::None;
}

inline u32 pramin_read_window(G80Bus& bus, u64 offset) {
    return bus.pramin_rd32(offset);
}

inline void pramin_read_bytes(G80Bus& bus, u64 offset, u8* out, u32 bytes) {
    for (u32 i = 0; i < bytes; i += 4) {
        const u32 word = bus.pramin_rd32(offset + i);
        const u32 count = bytes - i < 4 ? bytes - i : 4;
        for (u32 k = 0; k < count; ++k) {
            out[i + k] = static_cast<u8>(word >> (8 * k));
        }
    }
}

// The image length in bytes from the PCI data structure, 0 when the header
// does not name one inside the buffer.
inline u32 vbios_length_from_header(const u8* image, u32 size) {
    VbiosView view{image, size};
    u16 signature = 0;
    u16 pcir = 0;
    if (!view.read16(0, signature)) {
        return 0;
    }
    if (signature != 0xAA55 && signature != 0xBB77 && signature != 0x4E56) {
        return 0;
    }
    u32 pcir_signature = 0;
    if (!view.read16(0x18, pcir) || !view.read32(pcir, pcir_signature)) {
        return 0;
    }
    if (pcir_signature != 0x52494350 && pcir_signature != 0x53494752 &&
        pcir_signature != 0x5344504E) {
        return 0;
    }
    u16 sectors = 0;
    if (!view.read16(pcir + 0x10, sectors) || sectors == 0) {
        return 0;
    }
    // The length the image states, which may reach past the size bytes seen.
    return static_cast<u32>(sectors) * 512u;
}

// Reads the run-time VBIOS copy out of video memory through the PRAMIN
// window. The window register is restored by the bus implementation.
inline Refusal read_vbios_pramin(G80Bus& bus, u8* out, u32 capacity, u32& bytes) {
    if (out == nullptr || capacity < 0x20) {
        return Refusal::VbiosInvalid;
    }
    const u32 window = bus.rd32(kG80RomWindow);
    if ((window & 0x8) == 0 || (window & 0x3) != 1) {
        return Refusal::VbiosMissing;
    }
    const u64 address = static_cast<u64>(window & 0xffffff00) << 8;
    const u64 vram = bus.vram_bytes();
    if (address == 0 || address >= vram) {
        return Refusal::VbiosMissing;
    }
    // No read may reach past the end of video memory, whatever length the
    // image claims.
    const u64 room = (vram - address) & ~u64{3};
    if (room < 0x20) {
        return Refusal::VbiosInvalid;
    }
    if (capacity > room) {
        capacity = static_cast<u32>(room);
    }
    const u32 first = capacity < kG80VbiosHeaderBytes ? capacity : kG80VbiosHeaderBytes;
    pramin_read_bytes(bus, address, out, first);
    u32 length = vbios_length_from_header(out, first);
    if (length == 0) {
        return Refusal::VbiosInvalid;
    }
    if (length > capacity) {
        length = capacity;
    }
    if (length > kG80VbiosImageLimit) {
        length = kG80VbiosImageLimit;
    }
    if (length > first) {
        pramin_read_bytes(bus, address, out, length);
    }
    bytes = length;
    return Refusal::None;
}

// The first of the video memory copy and the legacy shadow whose header
// validates.
inline Refusal read_vbios(G80Bus& bus, u8* out, u32 capacity, u32& bytes) {
    if (out == nullptr) {
        return Refusal::VbiosInvalid;
    }
    u32 length = 0;
    const Refusal pramin = read_vbios_pramin(bus, out, capacity, length);
    VbiosView view{out, length};
    VbiosInfo info{};
    if (pramin == Refusal::None && vbios_image_view(out, length, view, info) == Refusal::None) {
        bytes = length;
        return Refusal::None;
    }
    const u32 copy = capacity < kG80VbiosMaxBytes ? capacity : kG80VbiosMaxBytes;
    const u32 legacy = bus.legacy_rom(out, copy);
    if (legacy >= 0x20) {
        length = vbios_length_from_header(out, legacy);
        length = length > legacy ? legacy : length;
        if (length != 0 && vbios_image_view(out, length, view, info) == Refusal::None) {
            bytes = length;
            return Refusal::None;
        }
        return Refusal::VbiosInvalid;
    }
    return pramin == Refusal::VbiosMissing ? Refusal::VbiosMissing : Refusal::VbiosInvalid;
}

}
