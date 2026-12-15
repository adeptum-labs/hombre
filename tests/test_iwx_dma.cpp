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
#include "net/iwx_dma.hpp"
#include "net/iwx_fw.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

constexpr u8 u8v(u32 value) {
    return static_cast<u8>(value);
}

constexpr u16 u16v(u32 value) {
    return static_cast<u16>(value);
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

u32 total_section_bytes(const FwInfo& info) {
    u32 total = 0;
    for (u32 i = 0; i < info.lmac_count; ++i) total += info.lmac[i].bytes;
    for (u32 i = 0; i < info.umac_count; ++i) total += info.umac[i].bytes;
    for (u32 i = 0; i < info.paging_count; ++i) total += info.paging[i].bytes;
    return total;
}

void checks_ring_layout() {
    const RingLayout layout = ring_layout();
    CHECK_EQ(layout.pages, 760u);
    const u32 offsets[] = {
        layout.context_info,    layout.rx_free_ring, layout.rx_used_ring,
        layout.rx_buffers,      layout.queue0_tfd,   layout.queue0_slots,
        layout.large_command,   layout.queue1_tfd,   layout.queue1_bc,
        layout.queue1_slots,    layout.queue1_payload, layout.frame_queue,
    };
    const u32 pages[] = {1, 1, 1, 512, 16, 21, 1, 16, 1, 21, 150, 19};
    const u32 count = sizeof offsets / sizeof offsets[0];
    const u64 total = static_cast<u64>(layout.pages) * kPageBytes;
    u32 expected = 0;
    for (u32 i = 0; i < count; ++i) {
        CHECK_EQ(offsets[i], expected * kPageBytes);
        CHECK_EQ(offsets[i] % kPageBytes, 0u);
        CHECK(offsets[i] < total);
        const u64 end = static_cast<u64>(offsets[i]) + static_cast<u64>(pages[i]) * kPageBytes;
        CHECK(end <= total);
        expected += pages[i];
        if (i + 1 < count) {
            CHECK(end <= offsets[i + 1]);
        }
    }
    CHECK_EQ(expected, layout.pages);
}

void checks_firmware_layout() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);
    const FwLayout layout = fw_layout(info);
    CHECK(layout.valid);
    CHECK_EQ(layout.pages, 335u);
    CHECK_EQ(info.lmac_count + info.umac_count + info.paging_count, 48u);

    const u64 total = static_cast<u64>(layout.pages) * kPageBytes;
    u32 previous_end = 0;
    for (u32 i = 0; i < info.lmac_count; ++i) {
        CHECK_EQ(layout.lmac[i] % kPageBytes, 0u);
        CHECK(layout.lmac[i] >= previous_end && layout.lmac[i] < total);
        previous_end = layout.lmac[i] + pages_for(info.lmac[i].bytes) * kPageBytes;
    }
    for (u32 i = 0; i < info.umac_count; ++i) {
        CHECK_EQ(layout.umac[i] % kPageBytes, 0u);
        CHECK(layout.umac[i] >= previous_end && layout.umac[i] < total);
        previous_end = layout.umac[i] + pages_for(info.umac[i].bytes) * kPageBytes;
    }
    for (u32 i = 0; i < info.paging_count; ++i) {
        CHECK_EQ(layout.paging[i] % kPageBytes, 0u);
        CHECK(layout.paging[i] >= previous_end && layout.paging[i] < total);
        previous_end = layout.paging[i] + pages_for(info.paging[i].bytes) * kPageBytes;
    }
    CHECK_EQ(previous_end, layout.pages * kPageBytes);
}

void fills_context_information() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);
    const FwLayout firmware = fw_layout(info);
    CHECK(firmware.valid);

    const RingLayout rings_layout = ring_layout();
    const DmaBlock rings{nullptr, 0x10000000ull, static_cast<u64>(rings_layout.pages) * kPageBytes};
    const DmaBlock fw{nullptr, 0x20000000ull, static_cast<u64>(firmware.pages) * kPageBytes};
    context_info out{};
    fill_context_info(out, 0x0340u, rings, rings_layout, fw, firmware, info);

    CHECK_EQ(out.version.version, u16v(0));
    CHECK_EQ(out.version.mac_id, u16v(0x0340));
    CHECK_EQ(out.version.size, u16v(448));
    CHECK_EQ(out.control.control_flags, 0x100u | (9u << 4) | (4u << 9));
    CHECK_EQ(out.rbd_cfg.free_rbd_addr, 0x10000000ull + rings_layout.rx_free_ring);
    CHECK_EQ(out.rbd_cfg.used_rbd_addr, 0x10000000ull + rings_layout.rx_used_ring);
    CHECK_EQ(out.rbd_cfg.status_wr_ptr,
             0x10000000ull + rings_layout.rx_used_ring + 2048);
    CHECK_EQ(out.hcmd_cfg.cmd_queue_addr, 0x10000000ull + rings_layout.queue0_tfd);
    CHECK_EQ(out.hcmd_cfg.cmd_queue_size, u8v(5));
    CHECK_EQ(out.dram.lmac_img[0], 0x20000000ull + firmware.lmac[0]);
    CHECK_EQ(out.dram.lmac_img[13], 0x20000000ull + firmware.lmac[13]);
    CHECK_EQ(out.dram.lmac_img[14], 0ull);
    CHECK_EQ(out.dram.umac_img[0], 0x20000000ull + firmware.umac[0]);
    CHECK_EQ(out.dram.umac_img[14], 0x20000000ull + firmware.umac[14]);
    CHECK_EQ(out.dram.umac_img[15], 0ull);
    CHECK_EQ(out.dram.virtual_img[0], 0x20000000ull + firmware.paging[0]);
    CHECK_EQ(out.dram.virtual_img[18], 0x20000000ull + firmware.paging[18]);
    CHECK_EQ(out.dram.virtual_img[19], 0ull);
}

void copies_sections_in_slices() {
    const std::vector<u8> file = read_firmware();
    FwInfo info;
    CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) == FwError::Ok);
    const FwLayout layout = fw_layout(info);
    CHECK(layout.valid);
    const u32 total = total_section_bytes(info);
    const usize buffer_bytes = static_cast<usize>(layout.pages) * kPageBytes;

    std::vector<u8> one(buffer_bytes, 0);
    CHECK_EQ(copy_sections(file.data(), info, layout, one.data(), 0, total), total);

    std::vector<u8> sliced(buffer_bytes, 0);
    u32 offset = 0;
    while (offset < total) {
        const u32 copied =
            copy_sections(file.data(), info, layout, sliced.data(), offset, 131072);
        CHECK(copied != 0);
        offset += copied;
    }
    CHECK_EQ(offset, total);
    CHECK(std::memcmp(one.data(), sliced.data(), buffer_bytes) == 0);

    for (u32 i = 0; i < info.lmac_count; ++i) {
        CHECK(std::memcmp(one.data() + layout.lmac[i], file.data() + info.lmac[i].file_offset,
                          info.lmac[i].bytes) == 0);
    }
    for (u32 i = 0; i < info.umac_count; ++i) {
        CHECK(std::memcmp(one.data() + layout.umac[i], file.data() + info.umac[i].file_offset,
                          info.umac[i].bytes) == 0);
    }
    for (u32 i = 0; i < info.paging_count; ++i) {
        CHECK(std::memcmp(one.data() + layout.paging[i],
                          file.data() + info.paging[i].file_offset,
                          info.paging[i].bytes) == 0);
    }
}

void builds_transmit_descriptor_entries() {
    CHECK_EQ(free_rbd(0x12345000ull, 513), 0x12345201ull);
    CHECK_EQ(bc_entry(1500, 3), u16v(375u | (0u << 12)));
    CHECK_EQ(bc_entry(4000, 25), u16v(1000u | (3u << 12)));

    tfh_tfd tfd{};
    set_tb(tfd, 0, 0x1000ull, 20);
    CHECK_EQ(tfd.tbs[0].tb_len, u16v(20));
    CHECK_EQ(tfd.tbs[0].addr, 0x1000ull);
    set_tb(tfd, 24, 0x2000ull, 64);
    CHECK_EQ(tfd.tbs[24].tb_len, u16v(64));
    CHECK_EQ(tfd.tbs[24].addr, 0x2000ull);
    set_tb(tfd, 25, 0x3000ull, 1);
    CHECK_EQ(tfd.tbs[24].addr, 0x2000ull);
}

void maps_block_addresses() {
    u8 buffer[64]{};
    const DmaBlock block{buffer, 0x80000000ull, sizeof buffer};
    CHECK_EQ(block.phys_of(buffer), 0x80000000ull);
    CHECK_EQ(block.phys_of(buffer + 10), 0x8000000aull);
    CHECK_EQ(block.phys_of(buffer + sizeof buffer), 0x80000040ull);
    u8 outside[4]{};
    CHECK_EQ(block.phys_of(outside), 0ull);
    CHECK(block.contains(0x80000000ull, 0));
    CHECK(block.contains(0x80000000ull, 64));
    CHECK(block.contains(0x80000040ull, 0));
    CHECK(!block.contains(0x80000000ull, 65));
    CHECK(!block.contains(0x7fffffffull, 1));
}

}

int main() {
    checks_ring_layout();
    checks_firmware_layout();
    fills_context_information();
    copies_sections_in_slices();
    builds_transmit_descriptor_entries();
    maps_block_addresses();
    return check::finish("test_iwx_dma");
}
