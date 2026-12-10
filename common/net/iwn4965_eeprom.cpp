/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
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

/*
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264.
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "iwn4965_eeprom.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;

// EEPROM word addresses.
constexpr u32 kEepromMac = 0x015;
constexpr u32 kEepromSkuCap = 0x045;
constexpr u32 kEepromRfcfg = 0x048;
constexpr u32 k4965EepromDomain = 0x060;
constexpr u32 k4965EepromMaxpow = 0x0E8;
constexpr u32 k4965EepromVoltage = 0x0E9;
constexpr u32 k4965EepromBands = 0x0EA;

constexpr u16 kMaxPwrMin = 20;
constexpr u16 kMaxPwrMax = 50;
constexpr u8 kMaxPwrDefault = 38;
constexpr u32 kDomainBytes = 4;

// The 20 MHz channel groups; groups 5 and 6 are the 40 MHz ones.
constexpr u32 kChannelGroups = 5;

u8 byte_at(const u16* words, u32 offset) {
    const u16 word = words[offset / 2];
    return (offset & 1) == 0 ? static_cast<u8>(word) : static_cast<u8>(word >> 8);
}

void copy_bytes(const u16* words, u32 address, u8* out, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        out[i] = byte_at(words, address * 2 + i);
    }
}

u8 maxpwr_value(u16 eeprom) {
    return eeprom < kMaxPwrMin || eeprom > kMaxPwrMax ? kMaxPwrDefault
                                                      : static_cast<u8>(eeprom);
}

void read_eeprom_channels(const u16* words, u32 band, u32 address, Eeprom& out) {
    const ChanBand& group = iwn_bands[band];
    const u32 entries = group.nchan;
    for (u32 i = 0; i < entries; ++i) {
        EepromChan entry{};
        copy_bytes(words, address + i, reinterpret_cast<u8*>(&entry), sizeof entry);
        if ((entry.flags & kEepromChanValid) == 0) {
            continue;
        }
        const u8 number = group.chan[i];
        // The 4.9 GHz groups repeat channels 7 to 16, which the 2.4 GHz group
        // already holds.
        if (band != 0 && number <= 14) {
            continue;
        }
        out.maxpwr[number] = entry.maxpwr;
        if (out.channel_count >= wifi::kMaxChannels) {
            continue;
        }
        wifi::RadioChannel& channel = out.channels[out.channel_count++];
        channel.number = number;
        channel.five_ghz = band != 0;
        channel.radar = (entry.flags & kEepromChanRadar) != 0;
        channel.active = (entry.flags & kEepromChanActive) != 0 && !channel.radar;
        channel.max_dbm = entry.maxpwr;
    }
}

}

namespace hombre::net::iwn {

bool parse_eeprom(const u16* words, u32 count, bool five_ghz, Eeprom& out) {
    out = Eeprom{};
    if (words == nullptr || count < kEepromWords) {
        return false;
    }

    out.sku_cap = words[kEepromSkuCap];
    out.rfcfg = words[kEepromRfcfg];
    copy_bytes(words, kEepromMac, out.mac, sizeof out.mac);
    copy_bytes(words, k4965EepromDomain, reinterpret_cast<u8*>(out.domain), kDomainBytes);

    const u32 groups = five_ghz ? kChannelGroups : 1;
    for (u32 band = 0; band < groups; ++band) {
        read_eeprom_channels(words, band, iwn4965_regulatory_bands[band], out);
    }

    const u16 maxpow = words[k4965EepromMaxpow];
    out.maxpwr_2ghz = maxpwr_value(static_cast<u16>(maxpow & 0xFFu));
    out.maxpwr_5ghz = maxpwr_value(static_cast<u16>(maxpow >> 8));

    copy_bytes(words, k4965EepromBands, reinterpret_cast<u8*>(out.bands), sizeof out.bands);
    out.voltage = static_cast<i16>(words[k4965EepromVoltage]);
    return true;
}

}
