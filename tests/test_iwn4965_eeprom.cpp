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

#include "check.hpp"
#include "iwn4965_laptop_eeprom.hpp"
#include "net/iwn4965_eeprom.hpp"
#include "net/iwn4965_regs.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;
using namespace hombre::net::wifi;

namespace {

constexpr u32 kImageWords = 512;
constexpr u8 kMac[6] = {0x00, 0x21, 0x5D, 0x10, 0x20, 0x30};
constexpr char kDomain[4] = {'E', 'U', ' ', ' '};

// A 1 KiB EEPROM image with byte access, addressed like the card: word
// addresses double into byte offsets.
struct TestImage {
    u16 words[kImageWords]{};

    void set_byte(u32 offset, u8 value) {
        const u32 shift = (offset & 1) * 8;
        const u16 mask = static_cast<u16>(0xFFu << shift);
        words[offset / 2] = static_cast<u16>((words[offset / 2] & static_cast<u16>(~mask)) |
                                             (static_cast<u16>(value) << shift));
    }

    void set_bytes(u32 address, const u8* data, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            set_byte(address * 2 + i, data[i]);
        }
    }

    void set_word(u32 address, u16 value) {
        words[address] = value;
    }

    void set_chan(u32 address, u32 index, u8 flags, i8 maxpwr) {
        const u8 entry[2] = {flags, static_cast<u8>(maxpwr)};
        set_bytes(address + index, entry, static_cast<u32>(sizeof entry));
    }
};

TestImage base_image() {
    TestImage image;
    image.set_bytes(0x015, kMac, static_cast<u32>(sizeof kMac));
    image.set_bytes(0x060, reinterpret_cast<const u8*>(kDomain),
                    static_cast<u32>(sizeof kDomain));
    image.set_word(0x045, 0x0044);
    image.set_word(0x048, 0x3132);

    for (u32 channel = 1; channel <= 13; ++channel) {
        const u8 flags = channel <= 11 ? kEepromChanValid | kEepromChanActive : kEepromChanValid;
        image.set_chan(0x063, channel - 1, flags, 16);
    }

    image.set_word(0x0E8, 0x2A22);
    image.set_word(0x0E9, 0xFFFD);

    Eeprom4965Band samples[8]{};
    samples[0].lo = 1;
    samples[0].hi = 14;
    samples[0].chans[0].num = 2;
    samples[0].chans[0].samples[0][0].temp = 25;
    samples[0].chans[0].samples[0][0].gain = 40;
    samples[0].chans[0].samples[0][0].power = 41;
    samples[0].chans[0].samples[0][0].pa_det = -6;
    samples[0].chans[1].num = 3;
    samples[0].chans[1].samples[1][2].temp = 30;
    samples[0].chans[1].samples[1][2].gain = 50;
    samples[0].chans[1].samples[1][2].power = 51;
    samples[0].chans[1].samples[1][2].pa_det = -7;
    samples[7].lo = 200;
    samples[7].hi = 201;
    samples[7].chans[1].num = 9;
    samples[7].chans[1].samples[1][2].temp = 60;
    samples[7].chans[1].samples[1][2].gain = 70;
    samples[7].chans[1].samples[1][2].power = 71;
    samples[7].chans[1].samples[1][2].pa_det = -8;
    image.set_bytes(0x0EA, reinterpret_cast<const u8*>(samples),
                    static_cast<u32>(sizeof samples));
    return image;
}

void reads_the_2ghz_image() {
    TestImage image = base_image();
    Eeprom out;
    CHECK(parse_eeprom(image.words, kImageWords, false, out));

    for (u32 i = 0; i < static_cast<u32>(sizeof kMac); ++i) {
        CHECK_EQ(out.mac[i], kMac[i]);
    }
    CHECK(std::strcmp(out.domain, "EU  ") == 0);
    CHECK_EQ(out.sku_cap, 0x0044);
    CHECK_EQ(out.rfcfg, 0x3132);
    CHECK_EQ(out.channel_count, 13u);
    CHECK_EQ(out.maxpwr_2ghz, 0x22);
    CHECK_EQ(out.maxpwr_5ghz, 0x2A);
    CHECK_EQ(out.voltage, -3);

    for (u32 i = 0; i < out.channel_count; ++i) {
        const RadioChannel& channel = out.channels[i];
        CHECK_EQ(channel.number, static_cast<u8>(i + 1));
        CHECK(!channel.five_ghz);
        CHECK_EQ(channel.active, i < 11);
        CHECK(!channel.radar);
        CHECK_EQ(channel.max_dbm, 16);
    }
    for (u32 number = 1; number <= 13; ++number) {
        CHECK_EQ(out.maxpwr[number], 16);
    }
    CHECK_EQ(out.maxpwr[14], 0);

    CHECK_EQ(out.bands[0].lo, 1);
    CHECK_EQ(out.bands[0].hi, 14);
    CHECK_EQ(out.bands[0].chans[0].num, 2);
    CHECK_EQ(out.bands[0].chans[0].samples[0][0].temp, 25);
    CHECK_EQ(out.bands[0].chans[0].samples[0][0].gain, 40);
    CHECK_EQ(out.bands[0].chans[0].samples[0][0].power, 41);
    CHECK_EQ(out.bands[0].chans[0].samples[0][0].pa_det, -6);
    CHECK_EQ(out.bands[0].chans[1].num, 3);
    CHECK_EQ(out.bands[0].chans[1].samples[1][2].pa_det, -7);
    CHECK_EQ(out.bands[7].lo, 200);
    CHECK_EQ(out.bands[7].hi, 201);
    CHECK_EQ(out.bands[7].chans[1].num, 9);
    CHECK_EQ(out.bands[7].chans[1].samples[1][2].temp, 60);
    CHECK_EQ(out.bands[7].chans[1].samples[1][2].pa_det, -8);
}

void reads_the_5ghz_groups() {
    TestImage image = base_image();
    image.set_chan(0x072, 0, kEepromChanValid | kEepromChanActive, 20);
    image.set_chan(0x072, 1, kEepromChanValid | kEepromChanActive | kEepromChanRadar, 21);
    image.set_chan(0x072, 8, kEepromChanValid | kEepromChanActive, 22);

    Eeprom out;
    CHECK(parse_eeprom(image.words, kImageWords, true, out));
    CHECK_EQ(out.channel_count, 15u);

    const RadioChannel& first = out.channels[13];
    CHECK_EQ(first.number, 183);
    CHECK(first.five_ghz);
    CHECK(first.active);
    CHECK(!first.radar);
    CHECK_EQ(first.max_dbm, 20);

    const RadioChannel& radar = out.channels[14];
    CHECK_EQ(radar.number, 184);
    CHECK(radar.five_ghz);
    CHECK(!radar.active);
    CHECK(radar.radar);
    CHECK_EQ(radar.max_dbm, 21);

    CHECK_EQ(out.maxpwr[183], 20);
    CHECK_EQ(out.maxpwr[184], 21);
    CHECK_EQ(out.maxpwr[7], 16);

    Eeprom kept;
    CHECK(parse_eeprom(image.words, kImageWords, false, kept));
    CHECK_EQ(kept.channel_count, 13u);
    CHECK_EQ(kept.maxpwr[183], 0);
    CHECK_EQ(kept.maxpwr[7], 16);
}

void skips_the_40mhz_groups() {
    TestImage image = base_image();
    image.set_chan(0x0A0, 0, kEepromChanValid | kEepromChanActive, 60);

    Eeprom out;
    CHECK(parse_eeprom(image.words, kImageWords, true, out));
    CHECK_EQ(out.channel_count, 13u);
    CHECK_EQ(out.maxpwr[1], 16);
    CHECK_EQ(out.channels[0].max_dbm, 16);
}

void defaults_an_out_of_range_maxpow() {
    TestImage image = base_image();
    image.set_word(0x0E8, 0x0F22);

    Eeprom out;
    CHECK(parse_eeprom(image.words, kImageWords, false, out));
    CHECK_EQ(out.maxpwr_2ghz, 0x22);
    CHECK_EQ(out.maxpwr_5ghz, 38);

    image.set_word(0x0E8, 0x3F3F);
    CHECK(parse_eeprom(image.words, kImageWords, false, out));
    CHECK_EQ(out.maxpwr_2ghz, 38);
    CHECK_EQ(out.maxpwr_5ghz, 38);
}

// The laptop card's image reads as its attach logged it: domain "MoW2",
// channels 1 to 13 at 15 dBm with 12 and 13 passive, max power 44/40 and
// voltage 2. The 5 GHz channels and the TX power groups are the ones
// OpenBSD's iwn4965_read_eeprom() reads from the same image.
void reads_the_laptop_image() {
    u16 words[kEepromWords];
    laptop::fill_words(words);
    Eeprom out;
    CHECK(parse_eeprom(words, kEepromWords, false, out));

    for (u32 i = 0; i < static_cast<u32>(sizeof laptop::kMac); ++i) {
        CHECK_EQ(out.mac[i], laptop::kMac[i]);
    }
    CHECK(std::strcmp(out.domain, "MoW2") == 0);
    CHECK_EQ(out.sku_cap, laptop::kSkuCap);
    CHECK_EQ(out.rfcfg, laptop::kRfcfg);
    CHECK_EQ(out.maxpwr_2ghz, 44);
    CHECK_EQ(out.maxpwr_5ghz, 40);
    CHECK_EQ(out.voltage, 2);
    CHECK_EQ(out.channel_count, 13u);
    for (u32 i = 0; i < out.channel_count; ++i) {
        const RadioChannel& channel = out.channels[i];
        CHECK_EQ(channel.number, static_cast<u8>(i + 1));
        CHECK(!channel.five_ghz);
        CHECK_EQ(channel.active, i < 11);
        CHECK(!channel.radar);
        CHECK_EQ(channel.max_dbm, 15);
    }
    for (u32 number = 1; number <= 13; ++number) {
        CHECK_EQ(out.maxpwr[number], 15);
    }
    CHECK_EQ(out.maxpwr[14], 0);
    CHECK_EQ(out.maxpwr[36], 0);

    const u8 lo[4] = {1, 34, 100, 134};
    const u8 hi[4] = {13, 64, 132, 165};
    const u8 first[4] = {2, 36, 104, 140};
    const u8 second[4] = {12, 60, 128, 161};
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(out.bands[i].lo, lo[i]);
        CHECK_EQ(out.bands[i].hi, hi[i]);
        CHECK_EQ(out.bands[i].chans[0].num, first[i]);
        CHECK_EQ(out.bands[i].chans[1].num, second[i]);
    }
    for (u32 i = 4; i < 8; ++i) {
        CHECK_EQ(out.bands[i].lo, 0);
    }
    const auto& sample_a = out.bands[0].chans[0].samples[0][1];
    CHECK_EQ(sample_a.temp, 0x21);
    CHECK_EQ(sample_a.gain, 0x1E);
    CHECK_EQ(sample_a.power, 0x1A);
    CHECK_EQ(sample_a.pa_det, 7);
    const auto& sample_b = out.bands[0].chans[0].samples[1][1];
    CHECK_EQ(sample_b.gain, 0x21);
    CHECK_EQ(sample_b.pa_det, 6);
    CHECK_EQ(out.bands[0].chans[0].samples[0][0].pa_det, -24);

    // 36 to 48 active, 52 to 64 and 100 to 140 radar, all at 15 dBm.
    Eeprom five;
    CHECK(parse_eeprom(words, kEepromWords, true, five));
    CHECK_EQ(five.channel_count, 32u);
    u32 seen = 13;
    for (u32 number = 15; number <= 200; ++number) {
        const bool low = number >= 36 && number <= 64 && number % 4 == 0;
        const bool high = number >= 100 && number <= 140 && number % 4 == 0;
        CHECK_EQ(five.maxpwr[number], low || high ? 15 : 0);
        if (!low && !high) {
            continue;
        }
        const RadioChannel& channel = five.channels[seen++];
        CHECK_EQ(channel.number, static_cast<u8>(number));
        CHECK(channel.five_ghz);
        CHECK_EQ(channel.radar, number >= 52);
        CHECK_EQ(channel.active, number < 52);
        CHECK_EQ(channel.max_dbm, 15);
    }
    CHECK_EQ(seen, 32u);
}

void refuses_a_short_image() {
    TestImage image = base_image();
    Eeprom out;
    CHECK(!parse_eeprom(image.words, kImageWords - 1, false, out));
    CHECK(!parse_eeprom(image.words, 0, false, out));
    CHECK(!parse_eeprom(nullptr, kImageWords, false, out));
}

}

int main() {
    reads_the_2ghz_image();
    reads_the_5ghz_groups();
    skips_the_40mhz_groups();
    defaults_an_out_of_range_maxpow();
    reads_the_laptop_image();
    refuses_a_short_image();
    return check::finish("test_iwn4965_eeprom");
}
