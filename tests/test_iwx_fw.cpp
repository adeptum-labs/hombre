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
#include "net/iwx_fw.hpp"

#include <cstdio>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

constexpr u32 kHeaderBytes = 88;

constexpr u8 u8v(u32 value) {
    return static_cast<u8>(value);
}

std::vector<u8> read_firmware() {
    FILE* f = std::fopen("firmware/intel/iwlwifi-cc-a0-77.ucode", "rb");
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

u32 get_le32(const std::vector<u8>& data, usize at) {
    return static_cast<u32>(data[at]) | (static_cast<u32>(data[at + 1]) << 8) |
           (static_cast<u32>(data[at + 2]) << 16) |
           (static_cast<u32>(data[at + 3]) << 24);
}

void put_le32(std::vector<u8>& data, usize at, u32 value) {
    data[at] = static_cast<u8>(value);
    data[at + 1] = static_cast<u8>(value >> 8);
    data[at + 2] = static_cast<u8>(value >> 16);
    data[at + 3] = static_cast<u8>(value >> 24);
}

struct TlvLocation {
    usize header = 0;
    usize data = 0;
    u32 length = 0;
    bool found = false;
};

TlvLocation find_tlv(const std::vector<u8>& file, u32 type) {
    usize at = kHeaderBytes;
    while (at + 8 <= file.size()) {
        const u32 actual_type = get_le32(file, at);
        const u32 length = get_le32(file, at + 4);
        if (length > file.size() - at - 8) {
            break;
        }
        if (actual_type == type) {
            return TlvLocation{at, at + 8, length, true};
        }
        const usize advance = 8 + ((static_cast<usize>(length) + 3) & ~usize{3});
        if (advance > file.size() - at) {
            break;
        }
        at += advance;
    }
    return TlvLocation{};
}

usize find_section_data(const std::vector<u8>& file, u32 dev_offset) {
    usize at = kHeaderBytes;
    while (at + 8 <= file.size()) {
        const u32 type = get_le32(file, at);
        const u32 length = get_le32(file, at + 4);
        if (length > file.size() - at - 8) {
            break;
        }
        if (type == kUcodeTlvSecRt && length >= 4 &&
            get_le32(file, at + 8) == dev_offset) {
            return at + 8;
        }
        const usize advance = 8 + ((static_cast<usize>(length) + 3) & ~usize{3});
        if (advance > file.size() - at) {
            break;
        }
        at += advance;
    }
    return 0;
}

void reads_the_shipped_file() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);

    CHECK_EQ(info.lmac_count, 14u);
    CHECK_EQ(info.umac_count, 15u);
    CHECK_EQ(info.paging_count, 19u);
    CHECK_EQ(info.lmac[0].dev_offset, 0x00433000u);
    CHECK_EQ(info.lmac[0].bytes, 1656u);
    CHECK_EQ(info.umac[0].dev_offset, 0x80433000u);
    CHECK_EQ(info.umac[0].bytes, 1656u);
    CHECK_EQ(info.paging[0].dev_offset, 0u);
    CHECK_EQ(info.paging[0].bytes, 1656u);

    u64 lmac_bytes = 0;
    for (u32 i = 0; i < info.lmac_count; ++i) {
        CHECK(info.lmac[i].file_offset + info.lmac[i].bytes <= file.size());
        lmac_bytes += info.lmac[i].bytes;
    }
    u64 umac_bytes = 0;
    for (u32 i = 0; i < info.umac_count; ++i) {
        CHECK(info.umac[i].file_offset + info.umac[i].bytes <= file.size());
        umac_bytes += info.umac[i].bytes;
    }
    u64 paging_bytes = 0;
    for (u32 i = 0; i < info.paging_count; ++i) {
        CHECK(info.paging[i].file_offset + info.paging[i].bytes <= file.size());
        paging_bytes += info.paging[i].bytes;
    }
    CHECK_EQ(lmac_bytes, 373644ull);
    CHECK_EQ(umac_bytes, 389308ull);
    CHECK_EQ(paging_bytes, 587384ull);

    CHECK_EQ(info.paging_mem_size, 585728u);
    CHECK_EQ(info.n_scan_channels, 67u);
    CHECK_EQ(info.phy_sku, 0x00330018u);
    CHECK_EQ(info.num_cpus, 2u);
    CHECK_EQ(info.version_major, 77u);
    CHECK_EQ(info.version_minor, 0x30b1cbd8u);

    CHECK_EQ(info.api[0], 0xfd9bfffb);
    CHECK_EQ(info.api[1], 0xfff7ffffu);
    CHECK_EQ(info.api[2], 0x00000003u);
    CHECK_EQ(info.capa[0], 0x9def037fu);
    CHECK_EQ(info.capa[1], 0xbf7ffaeeu);
    CHECK_EQ(info.capa[2], 0xdb91eedbu);
    CHECK_EQ(info.capa[3], 0x002052aeu);
}

void checks_command_versions() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);
    CHECK_EQ(info.cmd_version_count, 192u);

    CHECK_EQ(notif_version(info, kLegacyGroup, kAlive), u8v(6));
    CHECK_EQ(cmd_version(info, kLegacyGroup, kAlive), kCmdVerUnknown);
    CHECK_EQ(cmd_version(info, kLongGroup, kTxCmd), u8v(9));
    CHECK_EQ(notif_version(info, kLongGroup, kTxCmd), u8v(7));
    CHECK_EQ(cmd_version(info, kLongGroup, kScanCfgCmd), u8v(5));
    CHECK_EQ(cmd_version(info, kLongGroup, kScanReqUmac), u8v(15));
    CHECK_EQ(cmd_version(info, kLongGroup, kPhyContextCmd), u8v(4));
    CHECK_EQ(cmd_version(info, kLongGroup, kAddSta), u8v(12));
    CHECK_EQ(cmd_version(info, kLongGroup, kMacContextCmd), u8v(5));
    CHECK_EQ(cmd_version(info, kLongGroup, kBindingContextCmd), u8v(2));
    CHECK_EQ(cmd_version(info, kLongGroup, kMccUpdateCmd), u8v(1));
    CHECK_EQ(notif_version(info, kLongGroup, kMccUpdateCmd), u8v(5));
    CHECK_EQ(cmd_version(info, kDataPathGroup, kRlcConfigCmd), u8v(2));
    CHECK_EQ(cmd_version(info, kDataPathGroup, kTlcMngConfigCmd), u8v(4));
    CHECK_EQ(cmd_version(info, kDataPathGroup, kScdQueueConfigCmd), u8v(3));
    CHECK_EQ(cmd_version(info, kRegulatoryAndNvmGroup, kNvmGetInfo), u8v(1));
    CHECK_EQ(notif_version(info, kRegulatoryAndNvmGroup, kNvmGetInfo), u8v(4));
    CHECK_EQ(cmd_version(info, 0xfe, 0xfd), kCmdVerUnknown);
}

void checks_capabilities_and_apis() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);

    CHECK(has_capa(info, 1));    // LAR_SUPPORT
    CHECK(has_capa(info, 110));  // MLD_API_SUPPORT
    CHECK(!has_capa(info, 12));  // DQA_SUPPORT
    CHECK(!has_capa(info, 29));  // LAR_MULTI_MCC
    CHECK(!has_capa(info, 40));  // CDB_SUPPORT
    CHECK(has_capa(info, 9));    // DS_PARAM_SET_IE_SUPPORT
    CHECK(has_api(info, 9));     // WIFI_MCC_UPDATE
    CHECK(has_api(info, 48));    // REGULATORY_NVM_INFO
    CHECK(has_api(info, 56));    // REDUCED_SCAN_CONFIG
    CHECK(has_api(info, 58));    // SCAN_EXT_CHAN_VER
    CHECK(!has_api(info, 68));   // SMART_FIFO_OFFLOAD
}

void refuses_short_files() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(nullptr, 0, info) == FwError::TooShort);
    CHECK(parse_firmware(file.data(), 0, info) == FwError::TooShort);
    CHECK(parse_firmware(file.data(), 4, info) == FwError::TooShort);
    CHECK(parse_firmware(file.data(), kHeaderBytes - 1, info) == FwError::TooShort);
}

void refuses_a_bad_magic() {
    std::vector<u8> file = read_firmware();
    file[4] ^= 0x01;
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) ==
          FwError::BadMagic);
}

void refuses_a_tlv_past_the_end() {
    std::vector<u8> file = read_firmware();
    const u32 remaining = static_cast<u32>(file.size() - kHeaderBytes - 8);
    put_le32(file, kHeaderBytes + 4, remaining + 1);
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) ==
          FwError::BadTlv);
}

void refuses_a_short_sec_rt() {
    std::vector<u8> file = read_firmware();
    put_le32(file, kHeaderBytes, kUcodeTlvSecRt);
    put_le32(file, kHeaderBytes + 4, 3);
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) ==
          FwError::BadTlv);
}

void refuses_a_missing_separator() {
    std::vector<u8> file = read_firmware();
    const usize at = find_section_data(file, kCpu1Cpu2SeparatorSection);
    CHECK(at != 0);
    put_le32(file, at, 0x11111111u);
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) ==
          FwError::BadLayout);
}

void refuses_seventeen_lmac_sections() {
    const std::vector<u8> file = read_firmware();
    const TlvLocation section = find_tlv(file, kUcodeTlvSecRt);
    CHECK(section.found);
    const usize section_bytes =
        8 + ((static_cast<usize>(section.length) + 3) & ~usize{3});
    const usize separator = find_section_data(file, kCpu1Cpu2SeparatorSection);
    CHECK(separator != 0);
    const usize separator_header = separator - 8;

    std::vector<u8> damaged;
    damaged.reserve(file.size() + 3 * section_bytes);
    damaged.insert(damaged.end(), file.begin(), file.begin() + separator_header);
    for (u32 i = 0; i < 3; ++i) {
        damaged.insert(damaged.end(), file.begin() + section.header,
                       file.begin() + section.header + section_bytes);
    }
    damaged.insert(damaged.end(), file.begin() + separator_header, file.end());
    FwInfo info;
    CHECK(parse_firmware(damaged.data(), static_cast<u32>(damaged.size()), info) ==
          FwError::TooManySections);
}

void accepts_cmd_versions_with_a_tail() {
    const std::vector<u8> file = read_firmware();
    const TlvLocation versions = find_tlv(file, kUcodeTlvCmdVersions);
    CHECK(versions.found);
    CHECK_EQ(versions.length, 768u);

    std::vector<u8> damaged;
    damaged.reserve(file.size() + 4);
    damaged.insert(damaged.end(), file.begin(), file.begin() + versions.header);
    damaged.insert(damaged.end(), file.begin() + versions.header,
                   file.begin() + versions.data);
    put_le32(damaged, versions.header + 4, 770);
    damaged.insert(damaged.end(), file.begin() + versions.data,
                   file.begin() + versions.data + versions.length);
    damaged.push_back(0xaa);
    damaged.push_back(0xbb);
    damaged.push_back(0);
    damaged.push_back(0);
    damaged.insert(damaged.end(), file.begin() + versions.data + versions.length,
                   file.end());

    FwInfo info;
    CHECK(parse_firmware(damaged.data(), static_cast<u32>(damaged.size()), info) ==
          FwError::Ok);
    CHECK_EQ(info.cmd_version_count, 192u);
}

}

int main() {
    reads_the_shipped_file();
    checks_command_versions();
    checks_capabilities_and_apis();
    refuses_short_files();
    refuses_a_bad_magic();
    refuses_a_tlv_past_the_end();
    refuses_a_short_sec_rt();
    refuses_a_missing_separator();
    refuses_seventeen_lmac_sections();
    accepts_cmd_versions_with_a_tail();
    return check::finish("test_iwx_fw");
}
