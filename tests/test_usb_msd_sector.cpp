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
#include "usb_msd_sector.hpp"

#include <vector>

using namespace hombre;

namespace {

struct MemoryBlock {
    std::vector<u8> bytes;
    u32 block_size = 512;
    u32 reads = 0;
    u32 writes = 0;
    bool fail = false;

    bool read_blocks(u64 lba, u32 count, u8* out) {
        ++reads;
        if (fail || count != 1 || lba >= bytes.size() / block_size) {
            return false;
        }
        const usize start = static_cast<usize>(lba) * block_size;
        for (u32 i = 0; i < block_size; ++i) {
            out[i] = bytes[start + i];
        }
        return true;
    }

    bool write_blocks(u64 lba, u32 count, const u8* in) {
        ++writes;
        if (fail || count != 1 || lba >= bytes.size() / block_size) {
            return false;
        }
        const usize start = static_cast<usize>(lba) * block_size;
        for (u32 i = 0; i < block_size; ++i) {
            bytes[start + i] = in[i];
        }
        return true;
    }
};

MemoryBlock make_block(u32 blocks, u32 block_size) {
    MemoryBlock block;
    block.block_size = block_size;
    block.bytes.resize(static_cast<usize>(blocks) * block_size);
    for (usize i = 0; i < block.bytes.size(); ++i) {
        block.bytes[i] = static_cast<u8>((i / 512) * 13 + i % 512);
    }
    return block;
}

void sector_count_conversion() {
    CHECK_EQ(sectors512(0, 512), 1u);
    CHECK_EQ(sectors512(1, 512), 2u);
    CHECK_EQ(sectors512(0, 1024), 2u);
    CHECK_EQ(sectors512(3, 2048), 16u);
    CHECK_EQ(sectors512(0, 4096), 8u);
    CHECK_EQ(sectors512(255, 4096), 2048u);

    CHECK_EQ(sectors512(0, 256), 0u);
    CHECK_EQ(sectors512(0, 8192), 0u);
    CHECK_EQ(sectors512(0, 1000), 0u);
    CHECK_EQ(sectors512(~static_cast<u64>(0), 512), 0u);
    CHECK_EQ(sectors512(~static_cast<u64>(0) / 8, 4096), 0u);
}

void a_512_byte_device_is_passed_through_and_cached() {
    MemoryBlock block = make_block(9, 512);
    MsdSectorAdapter<MemoryBlock> adapter;
    CHECK(adapter.init(block, 8, 512));
    CHECK_EQ(adapter.sectors(), 9u);

    u8 out[512] = {};
    CHECK(adapter.read(3, out));
    CHECK_EQ(block.reads, 1u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(out[i], block.bytes[3 * 512 + i]);
    }
    CHECK(adapter.read(3, out));
    CHECK_EQ(block.reads, 1u);
    CHECK(adapter.read(4, out));
    CHECK_EQ(block.reads, 2u);

    u8 in[512] = {};
    for (u32 i = 0; i < 512; ++i) {
        in[i] = static_cast<u8>(0xAB + i);
    }
    CHECK(adapter.write(1, in));
    CHECK_EQ(block.writes, 1u);
    CHECK_EQ(block.reads, 2u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(block.bytes[512 + i], in[i]);
    }

    CHECK(!adapter.read(9, out));
    CHECK(!adapter.write(9, in));
    CHECK(!adapter.write(0, nullptr));
}

void a_2048_byte_device_reads_modifies_and_writes_back() {
    MemoryBlock block = make_block(4, 2048);
    MsdSectorAdapter<MemoryBlock> adapter;
    CHECK(adapter.init(block, 3, 2048));
    CHECK_EQ(adapter.sectors(), 16u);

    u8 out[512] = {};
    CHECK(adapter.read(5, out));
    CHECK_EQ(block.reads, 1u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(out[i], block.bytes[2048 + 512 + i]);
    }
    u8 sector4[512] = {};
    for (u32 i = 0; i < 512; ++i) {
        sector4[i] = block.bytes[2048 + i];
    }
    CHECK(adapter.read(4, out));
    CHECK_EQ(block.reads, 1u);

    u8 in[512] = {};
    for (u32 i = 0; i < 512; ++i) {
        in[i] = static_cast<u8>(0x5A + i);
    }
    CHECK(adapter.write(5, in));
    CHECK_EQ(block.writes, 1u);
    CHECK_EQ(block.reads, 1u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(block.bytes[2048 + i], sector4[i]);
        CHECK_EQ(block.bytes[2048 + 512 + i], in[i]);
    }

    CHECK(adapter.read(5, out));
    CHECK_EQ(block.reads, 1u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(out[i], in[i]);
    }
    CHECK(adapter.read(8, out));
    CHECK_EQ(block.reads, 2u);
}

void a_4096_byte_device_writes_only_the_changed_block() {
    MemoryBlock block = make_block(2, 4096);
    MsdSectorAdapter<MemoryBlock> adapter;
    CHECK(adapter.init(block, 1, 4096));
    CHECK_EQ(adapter.sectors(), 16u);

    u8 in[512] = {};
    for (u32 i = 0; i < 512; ++i) {
        in[i] = static_cast<u8>(i * 3);
    }
    CHECK(adapter.write(12, in));
    CHECK_EQ(block.reads, 1u);
    CHECK_EQ(block.writes, 1u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(block.bytes[4096 + 2048 + i], in[i]);
    }

    u8 out[512] = {};
    CHECK(adapter.read(0, out));
    CHECK_EQ(block.reads, 2u);
    CHECK(adapter.read(6, out));
    CHECK_EQ(block.reads, 2u);
    for (u32 i = 0; i < 512; ++i) {
        CHECK_EQ(out[i], static_cast<u8>(6 * 13 + i));
    }
}

void a_failed_block_read_fails_the_sector_read() {
    MemoryBlock block = make_block(4, 1024);
    MsdSectorAdapter<MemoryBlock> adapter;
    CHECK(adapter.init(block, 3, 1024));
    block.fail = true;
    u8 data[512] = {};
    CHECK(!adapter.read(0, data));
    CHECK(!adapter.write(0, data));
}

void an_unusable_geometry_is_refused() {
    MemoryBlock block = make_block(1, 512);
    MsdSectorAdapter<MemoryBlock> adapter;
    CHECK(!adapter.init(block, 0, 3000));
    CHECK(!adapter.init(block, ~static_cast<u64>(0), 512));
    u8 data[512] = {};
    CHECK(!adapter.read(0, data));
    CHECK(!adapter.write(0, data));
}

}

int main() {
    sector_count_conversion();
    a_512_byte_device_is_passed_through_and_cached();
    a_2048_byte_device_reads_modifies_and_writes_back();
    a_4096_byte_device_writes_only_the_changed_block();
    a_failed_block_read_fails_the_sector_read();
    an_unusable_geometry_is_refused();
    return check::finish("test_usb_msd_sector");
}
