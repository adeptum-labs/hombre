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
#include "fake_ax200.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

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

void put64(u8* at, u64 value) {
    for (u32 i = 0; i < 8; ++i) {
        at[i] = static_cast<u8>(value >> (i * 8));
    }
}

bool has_error(const FakeAx200& fake, const char* token) {
    for (const std::string& error : fake.errors()) {
        if (error.find(token) != std::string::npos) {
            return true;
        }
    }
    return false;
}

struct Rig {
    FakeAx200 fake;
    std::vector<u8> file;
    FwInfo info{};
    FwLayout fw{};
    RingLayout layout{};
    DmaBlock rings{};
    DmaBlock fw_block{};
    Bus bus{};

    Rig() : file(read_firmware()) {
        CHECK(fake.load_firmware(file.data(), static_cast<u32>(file.size())) ==
              FwError::Ok);
        CHECK(parse_firmware(file.data(), static_cast<u32>(file.size()), info) ==
              FwError::Ok);
        fw = fw_layout(info);
        CHECK(fw.valid);
        layout = ring_layout();
        rings = fake.allocate(static_cast<u64>(layout.pages) * kPageBytes);
        fw_block = fake.allocate(static_cast<u64>(fw.pages) * kPageBytes);
        const u32 copied = copy_sections(file.data(), info, fw, fw_block.virt, 0,
                                         static_cast<u32>(fw_block.bytes));
        CHECK(copied > 0u);
        context_info ci{};
        fill_context_info(ci, static_cast<u16>(fake.hw_rev), rings, layout,
                          fw_block, fw, info);
        u8* const dest =
            fake.at(rings.phys + layout.context_info, sizeof(context_info));
        std::memcpy(dest, &ci, sizeof ci);
        bus = fake.bus();
    }

    u32 read(u32 reg) { return bus.read32(bus.ctx, reg); }
    void write(u32 reg, u32 value) { bus.write32(bus.ctx, reg, value); }

    void prph_write(u32 address, u32 value) {
        write(kHbusTargPrphWaddr, (address & 0x000fffffu) | (3u << 24));
        write(kHbusTargPrphWdat, value);
    }

    void enable_msi() {
        prph_write(kUregChick, kUregChickMsiEnable);
    }

    void start_load() {
        enable_msi();
        const u64 address = rings.phys + layout.context_info;
        write(kCsrCtxtInfoBa, static_cast<u32>(address));
        write(kCsrCtxtInfoBa + 4, static_cast<u32>(address >> 32));
        prph_write(kUregCpuInitRun, 1);
    }

    void fill_free_ring(const DmaBlock& buffers, u32 count) {
        u8* const ring = fake.at(
            rings.phys + layout.rx_free_ring,
            kMqRxTableSize * static_cast<u32>(sizeof(u64)));
        for (u32 i = 0; i < count; ++i) {
            put64(ring + i * sizeof(u64),
                  free_rbd(buffers.phys + static_cast<u64>(i) * kRbufSize, i));
        }
    }

    void reach_alive() {
        start_load();
        fake.advance(fake.alive_delay_us + 1);
        CHECK((read(kCsrInt) & kCsrIntBitAlive) != 0);
        const DmaBlock buffers =
            fake.allocate(static_cast<u64>(kRbufSize) * 8u);
        fill_free_ring(buffers, 8);
        write(kRfhQ0FrbdcbWidxTrg, 8);
        CHECK_EQ(fake.error_count(), 0u);
    }

    void write_command(u32 index, u32 wide, const u8* payload, u32 bytes) {
        const u64 slot_phys =
            rings.phys + layout.queue0_slots +
            static_cast<u64>(index) * sizeof(device_cmd);
        u8* const slot = fake.at(slot_phys, sizeof(device_cmd));
        bool narrow = false;
        const u32 total =
            frame_command(slot, wide, kDqaCmdQueue, static_cast<u8>(index),
                          payload, bytes, narrow);
        CHECK(total != 0);
        tfh_tfd tfd{};
        command_tbs(tfd, slot_phys, total);
        const u64 tfd_phys =
            rings.phys + layout.queue0_tfd +
            static_cast<u64>(index) * sizeof(tfh_tfd);
        std::memcpy(fake.at(tfd_phys, sizeof(tfh_tfd)), &tfd, sizeof tfd);
        write(kHbusTargWrptr, index + 1u);
    }
};

void nic_lock_grants_after_clock_delay() {
    FakeAx200 fake;
    fake.clock_delay_us = 100;
    fake.nic_ready_delay_us = 50;
    Bus bus = fake.bus();
    CHECK_EQ(bus.read32(bus.ctx, kCsrHwRev), fake.hw_rev);
    CHECK_EQ(bus.read32(bus.ctx, 0x0030u), 0u);
    CHECK_EQ(fake.unknown_reads(), 1u);

    bus.write32(bus.ctx, kCsrGpCntrl, kCsrGpCntrlRegFlagInitDone);
    u32 gp = bus.read32(bus.ctx, kCsrGpCntrl);
    CHECK((gp & kCsrGpCntrlRegFlagMacClockReady) == 0);
    fake.advance(99);
    bus.write32(bus.ctx, kCsrGpCntrl,
                bus.read32(bus.ctx, kCsrGpCntrl) |
                    kCsrGpCntrlRegFlagMacAccessReq);
    gp = bus.read32(bus.ctx, kCsrGpCntrl);
    CHECK((gp & kCsrGpCntrlRegFlagMacClockReady) == 0);
    fake.advance(1);
    gp = bus.read32(bus.ctx, kCsrGpCntrl);
    CHECK((gp & kCsrGpCntrlRegFlagMacClockReady) != 0);
    CHECK((gp & kCsrGpCntrlRegFlagGoingToSleep) == 0);
    CHECK((gp & kCsrGpCntrlRegFlagMacAccessReq) != 0);

    u32 config = bus.read32(bus.ctx, kCsrHwIfConfigReg);
    bus.write32(bus.ctx, kCsrHwIfConfigReg,
                config | kCsrHwIfConfigRegBitNicReady);
    config = bus.read32(bus.ctx, kCsrHwIfConfigReg);
    CHECK((config & kCsrHwIfConfigRegBitNicReady) == 0);
    bus.write32(bus.ctx, kCsrHwIfConfigReg,
                config | kCsrHwIfConfigRegPrepare);
    fake.advance(49);
    config = bus.read32(bus.ctx, kCsrHwIfConfigReg);
    CHECK((config & kCsrHwIfConfigRegBitNicReady) == 0);
    fake.advance(1);
    config = bus.read32(bus.ctx, kCsrHwIfConfigReg);
    CHECK((config & kCsrHwIfConfigRegBitNicReady) != 0);
}

void wrong_context_section_byte_is_reported() {
    Rig rig;
    rig.fw_block.virt[rig.fw.lmac[0]] ^= 0x5au;
    rig.start_load();
    CHECK(rig.fake.error_count() > 0u);
    CHECK(has_error(rig.fake, "section bytes"));
    rig.fake.advance(rig.fake.alive_delay_us + 1);
    CHECK((rig.read(kCsrInt) & kCsrIntBitAlive) == 0);
}

void short_command_payload_is_reported() {
    Rig rig;
    rig.reach_alive();
    const u8 payload[31]{};
    rig.write_command(0, wide_id(kLegacyGroup, kPhyContextCmd), payload,
                      sizeof payload);
    CHECK(rig.fake.error_count() > 0u);
    CHECK(has_error(rig.fake, "payload size"));
}

void frame_before_queue_config_is_reported() {
    Rig rig;
    rig.reach_alive();
    rig.write(kHbusTargWrptr,
              (static_cast<u32>(kDqaMgmtQueue) << kHbusTargWrptrQShift) | 1u);
    CHECK(rig.fake.error_count() > 0u);
    CHECK(has_error(rig.fake, "SCD_QUEUE_CONFIG"));
}

void alive_after_free_ring_filled() {
    Rig rig;
    rig.start_load();
    CHECK_EQ(rig.fake.error_count(), 0u);
    CHECK((rig.read(kCsrInt) & kCsrIntBitAlive) == 0);
    rig.fake.advance(rig.fake.alive_delay_us);
    CHECK((rig.read(kCsrInt) & kCsrIntBitAlive) != 0);
    const u64 status_addr =
        rig.rings.phys + rig.layout.rx_used_ring + kRxStatusOffset;
    const auto closed = [&rig, status_addr]() -> u16 {
        const u8* const p = rig.fake.at(status_addr, sizeof(u16));
        return static_cast<u16>(p[0] | (p[1] << 8));
    };
    CHECK_EQ(closed(), static_cast<u16>(0));

    const u32 errors_before = rig.fake.error_count();
    rig.write(kRfhQ0FrbdcbWidxTrg, 8);
    CHECK(rig.fake.error_count() > errors_before);
    CHECK(has_error(rig.fake, "free ring"));
    CHECK_EQ(closed(), static_cast<u16>(0));

    const DmaBlock buffers = rig.fake.allocate(static_cast<u64>(kRbufSize) * 8u);
    rig.fill_free_ring(buffers, 8);
    const u32 errors_filled = rig.fake.error_count();
    rig.write(kRfhQ0FrbdcbWidxTrg, 8);
    CHECK_EQ(rig.fake.error_count(), errors_filled);
    CHECK_EQ(closed(), static_cast<u16>(1));

    const u8* const buffer0 = rig.fake.at(buffers.phys, kRbufSize);
    AliveInfo alive{};
    bool parsed = false;
    u32 visits = 0;
    CHECK_EQ(walk_buffer(buffer0, nullptr, [&](const Packet& packet) {
                 ++visits;
                 if (packet.code == kAlive &&
                     packet.group == kLegacyGroup) {
                     parsed = parse_alive(packet.payload, packet.bytes, alive);
                 }
             }),
             1u);
    CHECK_EQ(visits, 1u);
    CHECK(parsed);
    CHECK_EQ(alive.status, static_cast<u16>(kAliveStatusOk));
    CHECK_EQ(alive.lmac_error_table[0], kFakeLmacErrorPtr);
    CHECK_EQ(alive.umac_error_table, kFakeUmacErrorPtr);
}

}

int main() {
    nic_lock_grants_after_clock_delay();
    wrong_context_section_byte_is_reported();
    short_command_payload_is_reported();
    frame_before_queue_config_is_reported();
    alive_after_free_ring_filled();
    return check::finish("test_iwx_model");
}
