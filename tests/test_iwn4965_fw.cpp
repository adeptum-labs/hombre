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
#include "net/iwn4965_fw.hpp"
#include "net/iwn4965_regs.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwn;

namespace {

constexpr u32 kFileBytes = 187972;

static_assert(sizeof(FwSection) == 8);
static_assert(sizeof(FwImage) == 48);
static_assert(sizeof(TxDesc) == 128);
static_assert(sizeof(RxDesc) == 8);
static_assert(sizeof(TxCmd) == 140);
static_assert(sizeof(Rxon) == 50);
static_assert(sizeof(NodeInfo4965) == 68);
static_assert(sizeof(CmdData) == 56);
static_assert(sizeof(LinkQuality) == 88);
static_assert(sizeof(TxPower4965) == 136);
static_assert(sizeof(UcodeInfo) == 108);
static_assert(sizeof(RxStat) == 60);
static_assert(sizeof(RxStats) == 284);
static_assert(sizeof(Stats) == 480);
static_assert(sizeof(FwDump) == 52);
static_assert(sizeof(Eeprom4965Band) == 52);
static_assert(sizeof(iwn4965_regulatory_bands) == 8 * sizeof(u32));
static_assert(sizeof(iwn_bands) == 7 * sizeof(ChanBand));
static_assert(sizeof(iwn_rates) == 33 * sizeof(Rate));
static_assert(sizeof(iwn4965_rf_gain_2ghz) == 108);
static_assert(sizeof(iwn4965_dsp_gain_5ghz) == 108);

std::vector<u8> read_firmware() {
    FILE* f = std::fopen("firmware/intel/iwlwifi-4965-2.ucode", "rb");
    CHECK(f != nullptr);
    CHECK(std::fseek(f, 0, SEEK_END) == 0);
    const long bytes = std::ftell(f);
    CHECK(bytes > 0);
    CHECK(std::fseek(f, 0, SEEK_SET) == 0);
    std::vector<u8> data(static_cast<usize>(bytes));
    CHECK_EQ(std::fread(data.data(), 1, data.size(), f), data.size());
    std::fclose(f);
    return data;
}

void put_le32(std::vector<u8>& data, usize at, u32 value) {
    data[at] = static_cast<u8>(value);
    data[at + 1] = static_cast<u8>(value >> 8);
    data[at + 2] = static_cast<u8>(value >> 16);
    data[at + 3] = static_cast<u8>(value >> 24);
}

void reads_the_shipped_file() {
    const std::vector<u8> file = read_firmware();
    CHECK_EQ(file.size(), static_cast<usize>(kFileBytes));

    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) == FwError::None);
    CHECK_EQ(image.version, 0xE43D0218u);
    CHECK_EQ(image.api, 2u);
    CHECK_EQ(image.main_text.offset, 24u);
    CHECK_EQ(image.main_text.bytes, 94928u);
    CHECK_EQ(image.main_data.offset, 94952u);
    CHECK_EQ(image.main_data.bytes, 40960u);
    CHECK_EQ(image.init_text.offset, 135912u);
    CHECK_EQ(image.init_text.bytes, 10312u);
    CHECK_EQ(image.init_data.offset, 146224u);
    CHECK_EQ(image.init_data.bytes, 40960u);
    CHECK_EQ(image.boot.offset, 187184u);
    CHECK_EQ(image.boot.bytes, 788u);

    char version[24];
    format_fw_version(image.version, version);
    CHECK(std::strcmp(version, "228.61.2.24") == 0);
}

void refuses_truncated_files() {
    const std::vector<u8> file = read_firmware();
    const u32 ends[] = {24, 94952, 135912, 146224, 187184, 187972};
    for (const u32 end : ends) {
        FwImage image;
        CHECK(parse_firmware(file.data(), end - 1, image) == FwError::TooShort);
    }
    FwImage image;
    CHECK(parse_firmware(file.data(), 0, image) == FwError::TooShort);
    CHECK(parse_firmware(file.data(), 4, image) == FwError::TooShort);
    CHECK(parse_firmware(file.data(), 23, image) == FwError::TooShort);
}

void refuses_api_1() {
    std::vector<u8> file = read_firmware();
    file[1] = 1;
    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) == FwError::OldApi);
}

void reads_an_api_3_header() {
    std::vector<u8> file(28 + 20, 0);
    put_le32(file, 0, 0xE43D0318u);
    put_le32(file, 4, 7);
    for (u32 i = 0; i < 5; ++i) {
        put_le32(file, 8 + i * 4, 4);
    }

    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) == FwError::None);
    CHECK_EQ(image.api, 3u);
    CHECK_EQ(image.main_text.offset, 28u);
    CHECK_EQ(image.main_text.bytes, 4u);
    CHECK_EQ(image.main_data.offset, 32u);
    CHECK_EQ(image.init_text.offset, 36u);
    CHECK_EQ(image.init_data.offset, 40u);
    CHECK_EQ(image.boot.offset, 44u);
    CHECK_EQ(image.boot.bytes, 4u);
}

void refuses_a_boot_section_that_is_not_words() {
    std::vector<u8> file = read_firmware();
    put_le32(file, 20, 790);
    file.resize(24 + 94928 + 40960 + 10312 + 40960 + 790);
    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) ==
          FwError::BootNotWords);
}

void refuses_an_oversized_main_text() {
    std::vector<u8> file = read_firmware();
    put_le32(file, 4, 98305);
    file.resize(24 + 98305 + 40960 + 10312 + 40960 + 788);
    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) == FwError::TooLarge);
}

void refuses_a_tlv_file() {
    std::vector<u8> file(64, 0);
    FwImage image;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), image) ==
          FwError::TlvFormat);
}

void names_the_errors() {
    CHECK(std::strcmp(fw_error_text(FwError::None), "none") == 0);
    CHECK(std::strcmp(fw_error_text(FwError::TooShort), "too short") == 0);
    CHECK(std::strcmp(fw_error_text(FwError::TlvFormat), "TLV format") == 0);
    CHECK(std::strcmp(fw_error_text(FwError::OldApi), "API 1 or older") == 0);
    CHECK(std::strcmp(fw_error_text(FwError::TooLarge), "sections too large") == 0);
    CHECK(std::strcmp(fw_error_text(FwError::BootNotWords),
                      "boot section not a whole number of words") == 0);
}

}

int main() {
    reads_the_shipped_file();
    refuses_truncated_files();
    refuses_api_1();
    reads_an_api_3_header();
    refuses_a_boot_section_that_is_not_words();
    refuses_an_oversized_main_text();
    refuses_a_tlv_file();
    names_the_errors();
    return check::finish("test_iwn4965_fw");
}
