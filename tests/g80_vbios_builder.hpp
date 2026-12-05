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

#include "g80/g80_vbios.hpp"

#include <vector>

// Builds a synthetic option ROM image with one of every table the display
// driver reads, and setters that break one thing at a time.

namespace g80_test {

using hombre::u16;
using hombre::u32;
using hombre::u8;

class VbiosBuilder {
public:
    VbiosBuilder() { build_default(); }

    std::vector<u8> bytes() {
        fix_checksum();
        return image_;
    }

    const std::vector<u8>& stored() const { return image_; }

    VbiosBuilder& bad_signature() {
        put16(0, 0x1234);
        return *this;
    }

    VbiosBuilder& no_pcir() {
        put16(0x18, 0);
        return *this;
    }

    VbiosBuilder& dcb_version(u8 version) {
        put8(kDcb, version);
        return *this;
    }

    VbiosBuilder& dcb_signature(u32 signature) {
        put32(kDcb + 6, signature);
        return *this;
    }

    VbiosBuilder& dcb_pointer_past_end() {
        put16(0x36, 0xfff0);
        return *this;
    }

    VbiosBuilder& entry_size(u8 size) {
        put8(kDcb + 3, size);
        return *this;
    }

    VbiosBuilder& dcb_entry_count(u8 count) {
        put8(kDcb + 2, count);
        return *this;
    }

    VbiosBuilder& add_entry(u32 first, u32 second) {
        const u8 count = read8(kDcb + 2);
        const u8 size = read8(kDcb + 3);
        const u8 header = read8(kDcb + 1);
        u32 end = count;
        for (u32 i = 0; i < count; ++i) {
            if ((read32(kDcb + header + i * size) & 0xf) == 0xe) {
                end = i;
                break;
            }
        }
        for (u32 i = count; i > end; --i) {
            for (u32 byte = 0; byte < size; ++byte) {
                put8(kDcb + header + i * size + byte,
                     read8(kDcb + header + (i - 1) * size + byte));
            }
        }
        put32(kDcb + header + end * size, first);
        put32(kDcb + header + end * size + 4, second);
        put8(kDcb + 2, static_cast<u8>(count + 1));
        return *this;
    }

    VbiosBuilder& remove_lvds() {
        const u32 entry = lvds_entry();
        if (entry != 0) {
            put32(entry, read32(entry) & ~0xfu);
        }
        return *this;
    }

    VbiosBuilder& second_lvds() {
        const u32 entry = kDcb + read8(kDcb + 1) + 2 * read8(kDcb + 3);
        put32(entry, 0x02000303);
        put32(entry + 4, 0x00000014);
        return *this;
    }

    VbiosBuilder& lvds_sor_mask(u8 mask) {
        const u32 entry = lvds_entry();
        if (entry != 0) {
            put32(entry, (read32(entry) & ~0x0f000000u) | (static_cast<u32>(mask) << 24));
        }
        return *this;
    }

    VbiosBuilder& ccb_method(u8 method) {
        for (u32 i = 0; i < 4; ++i) {
            put32(kCcb + kCcbHeader + i * 4, static_cast<u32>(method) << 24 | i);
        }
        return *this;
    }

    VbiosBuilder& ccb_port(u8 index, u8 port) {
        if (index < 4) {
            put32(kCcb + kCcbHeader + index * 4, 0x05000000 | port);
        }
        return *this;
    }

    VbiosBuilder& lvds_edid_port(u8 port) {
        const u32 entry = lvds_entry();
        if (entry != 0) {
            put32(entry, (read32(entry) & ~0xf0u) | (static_cast<u32>(port & 0xf) << 4));
        }
        return *this;
    }

    VbiosBuilder& bad_checksum() {
        bad_checksum_ = true;
        return *this;
    }

    VbiosBuilder& truncate(u32 bytes) {
        if (bytes <= image_.size()) {
            image_.resize(bytes);
        }
        return *this;
    }

    VbiosBuilder& no_bit() {
        put8(kBit, 0);
        return *this;
    }

    VbiosBuilder& bit_token_count(u8 count) {
        put8(kBit + 10, count);
        return *this;
    }

    VbiosBuilder& pll_version(u8 version) {
        put8(kPll, version);
        if (version == 0x40) {
            put16(kPll + kPllHeader + 9, 27);
        }
        return *this;
    }

private:
    static constexpr u32 kSize = 64 * 1024;
    static constexpr u32 kPcir = 0x0040;
    static constexpr u32 kBit = 0x0100;
    static constexpr u32 kBitHeader = 12;
    static constexpr u32 kI = 0x0200;
    static constexpr u32 kPllLimits = 0x0210;
    static constexpr u32 kD = 0x0220;
    static constexpr u32 kL = 0x0230;
    static constexpr u32 kPll = 0x0300;
    static constexpr u32 kPllHeader = 4;
    static constexpr u32 kPllEntry = 7;
    static constexpr u32 kPllRecord0 = 0x0320;
    static constexpr u32 kPllRecord1 = 0x0340;
    static constexpr u32 kDcb = 0x0400;
    static constexpr u32 kDcbHeader = 27;
    static constexpr u32 kDcbEntry = 8;
    static constexpr u32 kCcb = 0x0500;
    static constexpr u32 kCcbHeader = 5;
    static constexpr u32 kFp = 0x0600;
    static constexpr u32 kFpHeader = 8;
    static constexpr u32 kFpRecord = 48;
    static constexpr u32 kLvds = 0x0700;
    static constexpr u32 kLvdsHeader = 7;
    static constexpr u32 kLvdsRecord = 1;

    void build_default() {
        image_.assign(kSize, 0);
        put8(0, 0x55);
        put8(1, 0xaa);
        put8(2, 0x80);
        put16(0x18, kPcir);
        put16(0x36, kDcb);
        build_pcir();
        build_bit();
        build_pll();
        build_dcb();
        build_ccb();
        build_fp();
        build_lvds();
    }

    void build_pcir() {
        put32(kPcir, 0x52494350);
        put16(kPcir + 4, 0x10de);
        put16(kPcir + 6, 0x0407);
        put16(kPcir + 0x0a, 0x0018);
        put8(kPcir + 0x0d, 0x03);
        put16(kPcir + 0x10, 0x0080);
        put8(kPcir + 0x14, 0);
        put8(kPcir + 0x15, 0x80);
    }

    void build_bit() {
        put8(kBit, 0xff);
        put8(kBit + 1, 0xb8);
        put8(kBit + 2, 'B');
        put8(kBit + 3, 'I');
        put8(kBit + 4, 'T');
        put16(kBit + 6, 0x0100);
        put8(kBit + 8, kBitHeader);
        put8(kBit + 9, 6);
        put8(kBit + 10, 4);
        put8(kBit + 11, 0);
        put8(kBit + kBitHeader, 'i');
        put8(kBit + kBitHeader + 1, 1);
        put16(kBit + kBitHeader + 2, 6);
        put16(kBit + kBitHeader + 4, kI);
        put8(kBit + 18, 'C');
        put8(kBit + 19, 1);
        put16(kBit + 20, 10);
        put16(kBit + 22, kPllLimits);
        put8(kBit + 24, 'D');
        put8(kBit + 25, 1);
        put16(kBit + 26, 4);
        put16(kBit + 28, kD);
        put8(kBit + 30, 'L');
        put8(kBit + 31, 1);
        put16(kBit + 32, 2);
        put16(kBit + 34, kL);
        put8(kI + 5, 0x10);
        put16(kPllLimits + 8, kPll);
        put16(kD + 2, kFp);
        put16(kL, kLvds);
    }

    void build_pll() {
        put8(kPll, 0x30);
        put8(kPll + 1, kPllHeader);
        put8(kPll + 2, kPllEntry);
        put8(kPll + 3, 2);
        put8(kPll + kPllHeader, 0x80);
        put16(kPll + kPllHeader + 1, kPllRecord0);
        put32(kPll + kPllHeader + 3, 0x614100);
        put8(kPll + kPllHeader + kPllEntry, 0x81);
        put16(kPll + kPllHeader + kPllEntry + 1, kPllRecord1);
        put32(kPll + kPllHeader + kPllEntry + 3, 0x614900);
        put32(kPllRecord0 + 28, 27000);
        put32(kPllRecord1 + 28, 27000);
    }

    void build_dcb() {
        put8(kDcb, 0x40);
        put8(kDcb + 1, kDcbHeader);
        put8(kDcb + 2, 4);
        put8(kDcb + 3, kDcbEntry);
        put16(kDcb + 4, kCcb);
        put32(kDcb + 6, 0x4EDCBDCB);
        put32(kDcb + kDcbHeader, 0x01000300);
        put32(kDcb + kDcbHeader + 4, 0);
        put32(kDcb + kDcbHeader + kDcbEntry, 0x01000303 | 1u << 4);
        put32(kDcb + kDcbHeader + kDcbEntry + 4, 0x00000014);
        put32(kDcb + kDcbHeader + 2 * kDcbEntry, 0x02000302);
        put32(kDcb + kDcbHeader + 2 * kDcbEntry + 4, 0);
        put32(kDcb + kDcbHeader + 3 * kDcbEntry, 0x0000000e);
        put32(kDcb + kDcbHeader + 3 * kDcbEntry + 4, 0);
    }

    void build_ccb() {
        put8(kCcb, 0x40);
        put8(kCcb + 1, kCcbHeader);
        put8(kCcb + 2, 4);
        put8(kCcb + 3, 4);
        for (u32 i = 0; i < 4; ++i) {
            put32(kCcb + kCcbHeader + i * 4, 0x05000000 | i);
        }
    }

    void build_fp() {
        put8(kFp, 0x20);
        put8(kFp + 1, kFpHeader);
        put8(kFp + 2, kFpRecord);
        put8(kFp + 3, 1);
        const u32 start = kFp + kFpHeader;
        put16(start, 8875);
        put16(start + 4, 1439);
        put16(start + 10, 1487);
        put16(start + 12, 1519);
        put16(start + 14, 1599);
        put16(start + 18, 899);
        put16(start + 24, 902);
        put16(start + 26, 908);
        put16(start + 28, 925);
        put8(start + 30, 0x10);
    }

    void build_lvds() {
        put8(kLvds, 0x40);
        put8(kLvds + 1, kLvdsHeader);
        put8(kLvds + 2, kLvdsRecord);
        for (u32 i = 0; i < 16; ++i) {
            put8(kLvds + kLvdsHeader + 1 + i, 0x0f);
        }
        put8(kLvds + kLvdsHeader + 1, 0);
        put8(kLvds + kLvdsHeader + 1 + kLvdsRecord, 0);
    }

    u32 lvds_entry() const {
        const u8 count = read8(kDcb + 2);
        const u8 size = read8(kDcb + 3);
        const u8 header = read8(kDcb + 1);
        for (u32 i = 0; i < count; ++i) {
            const u32 entry = kDcb + header + i * size;
            const u32 first = read32(entry);
            if ((first & 0xf) == 3 && ((first >> 20) & 0xf) == 0) {
                return entry;
            }
        }
        return 0;
    }

    void fix_checksum() {
        if (image_.empty()) {
            return;
        }
        u8 sum = 0;
        for (u32 i = 0; i + 1 < image_.size(); ++i) {
            sum = static_cast<u8>(sum + image_[i]);
        }
        image_.back() = static_cast<u8>(0x100 - sum);
        if (bad_checksum_) {
            image_.back() = static_cast<u8>(image_.back() + 1);
        }
    }

    u8 read8(u32 offset) const {
        return offset < image_.size() ? image_[offset] : 0;
    }

    u32 read16(u32 offset) const {
        return static_cast<u32>(read8(offset)) | static_cast<u32>(read8(offset + 1)) << 8;
    }

    u32 read32(u32 offset) const {
        return static_cast<u32>(read8(offset)) | static_cast<u32>(read8(offset + 1)) << 8 |
               static_cast<u32>(read8(offset + 2)) << 16 |
               static_cast<u32>(read8(offset + 3)) << 24;
    }

    void put8(u32 offset, u8 value) {
        if (offset < image_.size()) {
            image_[offset] = value;
        }
    }

    void put16(u32 offset, u32 value) {
        put8(offset, static_cast<u8>(value));
        put8(offset + 1, static_cast<u8>(value >> 8));
    }

    void put32(u32 offset, u32 value) {
        put16(offset, value & 0xffff);
        put16(offset + 2, value >> 16);
    }

    std::vector<u8> image_;
    bool bad_checksum_ = false;
};

}
