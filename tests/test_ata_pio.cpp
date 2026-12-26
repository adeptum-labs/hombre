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
#include "ata_dma.hpp"
#include "ata_pio.hpp"

#include <cstring>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

using namespace hombre;

namespace {

constexpr u64 kForever = ~u64{0};

// What a sector of the fake disk holds until it is written.
u8 pattern(u64 lba, u32 i) {
    return static_cast<u8>(lba * 31 + i * 7 + 1);
}

struct FakeDevice {
    enum class Kind { Absent, Disk, Atapi };
    Kind kind = Kind::Absent;
    u32 sector_bytes = 512;
    u64 sectors = 0;                          // logical sectors
    std::map<u64, std::vector<u8>> written;   // the sectors written, by LBA
    u16 identify[256] = {};
    u64 busy_until = 0;
    bool drq = false;
    bool err = false;
    u8 error = 0;
    bool signature = false;  // LBA mid and high show the device's signature
    std::vector<u8> block;   // the data block offered
    u64 read_lba = 0;        // the sector the block holds
    u32 blocks_left = 0;     // a read's blocks after this one
    u64 bad_lba = ~u64{0};   // a read ends with ERR here, with no data
    bool receiving = false;  // DRQ asks for a write's data
    u64 receive_lba = 0;
    // For the next command only.
    bool fail_next = false;        // ERR and ABRT, no data
    bool hang_next = false;        // BSY for good
    bool error_with_data = false;  // a read ends with ERR and DRQ set
    bool fail_after_data = false;  // a write takes its data, then reports ERR and keeps none
    u32 flushes = 0;
    std::vector<u8> commands;
};

struct FakeChannel {
    FakeDevice dev[2];
    u8 empty_value = 0xFF;  // what a channel without devices reads: 0xFF, 0 or 0x7F
    u32 command_us = 200;
    u32 reset_us = 1500;
    u8 current[8] = {};
    u8 previous[8] = {};
    u8 device_reg = 0;
    u8 control_reg = 0;
    u64 now = 0;  // microseconds
    u64 srst_since = 0;
    u64 released_at = 0;
    bool released = false;
    std::vector<std::pair<u8, u8>> writes;
    u32 violations = 0;
    u8 absent_value = 0;
    u32 ignored_selects = 0;
    u32 resets = 0;
    u32 status_reads = 0;
    // The bus master engine, which fills `memory` as the descriptor says.
    DmaDescriptor descriptor{};
    std::vector<u8> memory;
    u8 dma_command = 0;
    u8 dma_status = 0x60;    // the drives are DMA capable, as firmware notes it
    u32 dma_table_at = 0;
    bool dma_dead = false;   // the engine never moves anything
    bool dma_fault = false;  // the engine reports an error

    u32 selected() const { return (device_reg >> 4) & 1u; }
    bool empty() const {
        return dev[0].kind == FakeDevice::Kind::Absent && dev[1].kind == FakeDevice::Kind::Absent;
    }
    bool busy(const FakeDevice& d) const { return now < d.busy_until; }

    u8 status_of(u32 n) {
        if (empty()) return empty_value;
        FakeDevice& d = dev[n];
        // 0 when the other device answers for it, as on a cable.
        if (d.kind == FakeDevice::Kind::Absent) return absent_value;
        if (released && now - released_at < 2000) ++violations;
        if (busy(d)) return kAtaStatusBsy;
        u8 s = d.kind == FakeDevice::Kind::Disk ? kAtaStatusDrdy : 0;
        if (d.drq) s |= kAtaStatusDrq;
        if (d.err) s |= kAtaStatusErr;
        return s;
    }

    u8 alt_status() { ++now; return status_of(selected()); }

    u8 read(u8 reg) {
        ++now;
        if (reg == kAtaRegStatus) { ++status_reads; return status_of(selected()); }
        if (empty()) return empty_value;
        const FakeDevice& d = dev[selected()];
        if (reg == kAtaRegError) return d.error;
        if (reg == kAtaRegDevice) return device_reg;
        if (d.signature && reg == kAtaRegLbaMid) return d.kind == FakeDevice::Kind::Atapi ? 0x14 : 0;
        if (d.signature && reg == kAtaRegLbaHigh) return d.kind == FakeDevice::Kind::Atapi ? 0xEB : 0;
        return current[reg];
    }

    void write(u8 reg, u8 value) {
        writes.emplace_back(reg, value);
        FakeDevice& d = dev[selected()];
        const bool present = d.kind != FakeDevice::Kind::Absent;
        if (reg == kAtaRegDevice) {
            if (present && (busy(d) || d.drq)) { ++ignored_selects; return; }
            device_reg = value;
            return;
        }
        if (present && (busy(d) || d.drq)) ++violations;  // written while BSY or DRQ
        if (reg == kAtaRegCommand) { command(value); return; }
        previous[reg] = current[reg];
        current[reg] = value;
        dev[0].signature = dev[1].signature = false;
    }

    void command(u8 value) {
        FakeDevice& d = dev[selected()];
        if (d.kind == FakeDevice::Kind::Absent) return;  // a missing device runs nothing
        d.commands.push_back(value);
        d.err = d.drq = d.receiving = false;
        d.error = 0;
        d.block.clear();
        d.busy_until = now + command_us;
        if (d.hang_next) { d.hang_next = false; d.busy_until = kForever; return; }
        if (d.fail_next || d.kind == FakeDevice::Kind::Atapi) {
            d.fail_next = false;
            d.err = true;
            d.error = 0x04;
            d.signature = d.kind == FakeDevice::Kind::Atapi;
            return;
        }
        const bool ext = value == kAtaCmdReadSectorsExt || value == kAtaCmdWriteSectorsExt;
        u64 lba = 0;
        switch (value) {
        case kAtaCmdIdentify: {
            const u8* bytes = reinterpret_cast<const u8*>(d.identify);
            d.block.assign(bytes, bytes + sizeof d.identify);
            d.drq = true;
            return;
        }
        case kAtaCmdReadSectors:
        case kAtaCmdReadSectorsExt:
            if (!address(d, ext, lba)) return;
            offer(d, lba);
            if (d.error_with_data) { d.error_with_data = false; d.err = true; d.error = 0x40; }
            return;
        case kAtaCmdReadDma:
        case kAtaCmdReadDmaExt:
            if (!address(d, value == kAtaCmdReadDmaExt, lba)) return;
            d.read_lba = lba;
            d.drq = true;  // until the engine has taken it all
            return;
        case kAtaCmdWriteSectors:
        case kAtaCmdWriteSectorsExt:
            if (!address(d, ext, lba)) return;
            d.receiving = true;
            d.receive_lba = lba;
            d.drq = true;
            return;
        case kAtaCmdFlushCache:
        case kAtaCmdFlushCacheExt: ++d.flushes; return;
        default: d.err = true; d.error = 0x04;
        }
    }

    // Puts up a sector a read asked for, or the error it ends with.
    void offer(FakeDevice& d, u64 lba) {
        d.read_lba = lba;
        if (lba == d.bad_lba || lba >= d.sectors) { d.err = true; d.error = 0x40; return; }
        d.block = sector(d, lba);
        d.drq = true;
    }

    // The LBA the registers name; a write of other than one sector, no LBA
    // bit, or an address past the disk is refused.
    bool address(FakeDevice& d, bool ext, u64& lba) {
        const u32 count = ext ? (u32{previous[2]} << 8 | current[2]) : current[2];
        lba = u64{current[3]} | u64{current[4]} << 8 | u64{current[5]} << 16;
        lba |= ext ? (u64{previous[3]} << 24 | u64{previous[4]} << 32 | u64{previous[5]} << 40)
                   : u64{device_reg & 0x0Fu} << 24;
        d.blocks_left = count - 1;
        const u8 cmd = d.commands.back();
        const bool reads = cmd == kAtaCmdReadSectors || cmd == kAtaCmdReadSectorsExt ||
                           cmd == kAtaCmdReadDma || cmd == kAtaCmdReadDmaExt;
        if (count == 0 || (!reads && count != 1) || (device_reg & kAtaDeviceLba) == 0) ++violations;
        if (lba >= d.sectors) { d.err = true; d.error = 0x10; return false; }
        return true;
    }

    std::vector<u8> sector(const FakeDevice& d, u64 lba) const {
        const auto found = d.written.find(lba);
        if (found != d.written.end()) return found->second;
        std::vector<u8> block(d.sector_bytes);
        for (u32 i = 0; i < d.sector_bytes; ++i) block[i] = pattern(lba, i);
        return block;
    }

    void read_data(void* to, u32 words) {
        FakeDevice& d = dev[selected()];
        if (busy(d) || !d.drq || d.receiving || usize{words} * 2 != d.block.size()) {
            ++violations;
            return;
        }
        std::memcpy(to, d.block.data(), d.block.size());
        d.drq = false;
        if (d.commands.back() != kAtaCmdIdentify && d.blocks_left != 0) {
            --d.blocks_left;
            d.busy_until = now + command_us;
            offer(d, d.read_lba + 1);
        }
    }

    void write_data(const void* from, u32 words) {
        FakeDevice& d = dev[selected()];
        if (busy(d) || !d.drq || !d.receiving || usize{words} * 2 != d.sector_bytes) {
            ++violations;
            return;
        }
        d.drq = d.receiving = false;
        d.busy_until = now + command_us;
        if (d.fail_after_data) { d.fail_after_data = false; d.err = true; d.error = 0x40; return; }
        const u8* bytes = static_cast<const u8*>(from);
        d.written[d.receive_lba].assign(bytes, bytes + d.sector_bytes);
    }

    u8 dma_read(u8 reg) { return reg == kDmaRegStatus ? dma_status : dma_command; }

    void dma_table(u32 phys) {
        if ((dma_command & kDmaStart) != 0) ++violations;
        dma_table_at = phys;
    }

    void dma_write(u8 reg, u8 value) {
        if (reg == kDmaRegStatus) {
            dma_status = static_cast<u8>((dma_status & ~(value & 0x06u) & ~0x60u) | (value & 0x60u));
            return;
        }
        const bool starts = (value & kDmaStart) != 0 && (dma_command & kDmaStart) == 0;
        dma_command = value;
        if ((value & kDmaStart) == 0) dma_status &= static_cast<u8>(~kDmaActive);
        if (!starts) return;
        dma_status |= kDmaActive;
        FakeDevice& d = dev[selected()];
        if (dma_dead || !d.drq || (value & kDmaToMemory) == 0) return;
        const u32 room = descriptor.bytes == 0 ? 65536u : descriptor.bytes;
        const u32 sectors = d.blocks_left + 1;
        if (descriptor.flags != kDmaLast || room != sectors * d.sector_bytes) ++violations;
        d.drq = false;
        d.busy_until = now + command_us;
        for (u32 i = 0; i < sectors; ++i) {
            if (d.read_lba + i == d.bad_lba) { d.err = true; d.error = 0x40; return; }
            const std::vector<u8> data = sector(d, d.read_lba + i);
            memory.insert(memory.end(), data.begin(), data.end());
        }
        if (dma_fault) dma_status |= kDmaError;
        dma_status &= static_cast<u8>(~kDmaActive);
    }

    void control(u8 value) {
        if ((value & kAtaControlNien) == 0) ++violations;  // interrupts stay off
        const bool srst = (value & kAtaControlSrst) != 0;
        const bool was = (control_reg & kAtaControlSrst) != 0;
        control_reg = value;
        if (srst && !was) srst_since = now;
        if (!srst && was) {
            if (now - srst_since < 5) ++violations;
            ++resets;
            released = true;
            released_at = now;
            device_reg = 0;
            for (FakeDevice& d : dev) {
                if (d.kind == FakeDevice::Kind::Absent) continue;
                d.drq = d.err = d.receiving = false;
                d.error = 0x01;
                d.block.clear();
                d.busy_until = now + reset_us;
                d.signature = true;
            }
        }
    }

    template <typename Done>
    bool wait(Done done, u32 ms) {
        const u64 end = now + u64{ms} * 1000;
        for (;;) {
            if (done()) return true;
            if (now >= end) return false;
            now += 50;
        }
    }

    void hold_us(u32 us) { now += us; }
};

void fill_identify(u16* w, u64 sectors, u32 sector_bytes, bool lba48, const char* model) {
    std::memset(w, 0, sizeof(u16) * kAtaIdentifyWords);
    w[0] = 0x0040;
    w[49] = 1u << 9;
    const u64 sectors28 = sectors < 0x0FFFFFFFull ? sectors : 0x0FFFFFFFull;
    w[60] = static_cast<u16>(sectors28);
    w[61] = static_cast<u16>(sectors28 >> 16);
    w[83] = static_cast<u16>(0x4000u | (1u << 12) | (lba48 ? (1u << 10) | (1u << 13) : 0));
    if (lba48) {
        w[100] = static_cast<u16>(sectors);
        w[101] = static_cast<u16>(sectors >> 16);
        w[102] = static_cast<u16>(sectors >> 32);
        w[103] = static_cast<u16>(sectors >> 48);
    }
    w[106] = static_cast<u16>(sector_bytes == kAtaSectorBytes ? 0x4000 : 0x5000);
    if (sector_bytes != kAtaSectorBytes) {
        const u32 words = sector_bytes / 2;
        w[117] = static_cast<u16>(words);
        w[118] = static_cast<u16>(words >> 16);
    }
    char text[40];
    std::memset(text, ' ', sizeof(text));
    const usize length = std::strlen(model);
    std::memcpy(text, model, length < sizeof(text) ? length : sizeof(text));
    for (u32 i = 0; i < 20; ++i) {
        w[27 + i] = static_cast<u16>((static_cast<u8>(text[i * 2]) << 8) |
                                     static_cast<u8>(text[i * 2 + 1]));
    }
}

FakeChannel with_disk(u32 position, u64 sectors, u32 sector_bytes = 512, bool lba48 = true) {
    FakeChannel ch;
    FakeDevice& d = ch.dev[position];
    d.kind = FakeDevice::Kind::Disk;
    d.sector_bytes = sector_bytes;
    d.sectors = sectors;
    fill_identify(d.identify, sectors, sector_bytes, lba48, "FAKE DISK");
    return ch;
}

AtaTarget target_of(const FakeChannel& ch, u8 device) {
    return AtaTarget{device, (ch.dev[device].identify[83] & (1u << 10)) != 0,
                     ch.dev[device].sector_bytes / 2};
}

AtaIdentify parse_ok(const u16* words) {
    AtaIdentify info{};
    CHECK(ata_parse_identify(words, info) == AtaIdentifyError::Ok);
    return info;
}

void expect_parse(const u16* words, AtaIdentifyError error) {
    AtaIdentify info{};
    CHECK(ata_parse_identify(words, info) == error);
}

void expect_write(const AtaRegWrite& write, u8 reg, u8 value) {
    CHECK_EQ(write.reg, reg);
    CHECK_EQ(write.value, value);
}

void expect_writes(const FakeChannel& ch, std::initializer_list<std::pair<u8, u8>> expected) {
    const std::vector<std::pair<u8, u8>> want(expected);
    CHECK(ch.writes == want);
}

std::vector<u8> bytes_of(const void* data, usize size) {
    const u8* bytes = static_cast<const u8*>(data);
    return std::vector<u8>(bytes, bytes + size);
}

std::vector<u8> pattern_block(u64 lba, u32 size) {
    std::vector<u8> block(size);
    for (u32 i = 0; i < size; ++i) {
        block[i] = pattern(lba, i);
    }
    return block;
}

void identify_parsing() {
    u16 words[kAtaIdentifyWords];

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    AtaIdentify info = parse_ok(words);
    CHECK_EQ(info.sectors, 1000u);
    CHECK(!info.lba48);
    CHECK_EQ(info.flush_command, kAtaCmdFlushCache);
    CHECK(std::strcmp(info.model, "FAKE DISK") == 0);
    CHECK_EQ(info.sector_bytes, 512u);

    fill_identify(words, 0x123456789ull, 512, true, "FAKE DISK");
    info = parse_ok(words);
    CHECK_EQ(info.sectors, 0x123456789ull);
    CHECK(info.lba48);

    fill_identify(words, 1000, 512, true, "FAKE DISK");
    words[83] = static_cast<u16>(0x4000u | (1u << 10) | (1u << 13));
    info = parse_ok(words);
    CHECK_EQ(info.flush_command, kAtaCmdFlushCacheExt);

    fill_identify(words, 1000, 512, true, "FAKE DISK");
    words[83] = static_cast<u16>(0x4000u | (1u << 10));
    info = parse_ok(words);
    CHECK_EQ(info.flush_command, 0);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    words[83] = static_cast<u16>(0x4000u | (1u << 13));
    info = parse_ok(words);
    CHECK_EQ(info.flush_command, 0);

    fill_identify(words, 1000, 512, true, "FAKE DISK");
    words[83] = 0xFFFF;
    info = parse_ok(words);
    CHECK(!info.lba48);
    CHECK_EQ(info.flush_command, 0);
    CHECK_EQ(info.sectors, 1000u);

    fill_identify(words, 0x123456789ull, 512, true, "FAKE DISK");
    words[100] = words[101] = words[102] = words[103] = 0;
    info = parse_ok(words);
    CHECK_EQ(info.sectors, 0x0FFFFFFFull);

    fill_identify(words, 1000, 4096, true, "FAKE DISK");
    info = parse_ok(words);
    CHECK_EQ(info.sector_bytes, 4096u);

    fill_identify(words, 1000, 4096, true, "FAKE DISK");
    words[117] = 4096;
    words[118] = 0;
    expect_parse(words, AtaIdentifyError::SectorSize);

    fill_identify(words, 1000, 4096, true, "FAKE DISK");
    words[106] = 0x9000;
    info = parse_ok(words);
    CHECK_EQ(info.sector_bytes, 512u);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    words[0] = 0x8000;
    expect_parse(words, AtaIdentifyError::NotAta);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    words[0] = kAtaCompactFlash;
    (void)parse_ok(words);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    words[49] = 0;
    expect_parse(words, AtaIdentifyError::NoLba);

    fill_identify(words, 0, 512, false, "FAKE DISK");
    expect_parse(words, AtaIdentifyError::NoSectors);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    u32 sum = 0;
    for (u32 i = 0; i < 255; ++i) {
        sum += (words[i] & 0xFFu) + (words[i] >> 8);
    }
    words[255] = static_cast<u16>(0xA5u | (((0x100u - ((sum + 0xA5u) & 0xFFu)) & 0xFFu) << 8));
    (void)parse_ok(words);
    words[10] ^= 0xFFu;
    expect_parse(words, AtaIdentifyError::Checksum);

    fill_identify(words, 1000, 512, false, "FAKE DISK");
    words[255] = 0x00A4;
    words[10] = 0xFFFF;
    (void)parse_ok(words);

    const AtaSectorPlace place = ata_sector_place(9, 4096);
    CHECK_EQ(place.logical, 1u);
    CHECK_EQ(place.offset, 512u);
    CHECK_EQ(ata_disk_sectors(100, 4096), 800u);
}

void task_files() {
    const AtaTaskFile file = ata_task_file(1, 0x0ABCDEF1, false);
    CHECK_EQ(file.device, 0xFA);
    CHECK_EQ(file.command, kAtaCmdReadSectors);
    CHECK_EQ(file.count, 4u);
    expect_write(file.writes[0], kAtaRegSectorCount, 1);
    expect_write(file.writes[1], kAtaRegLbaLow, 0xF1);
    expect_write(file.writes[2], kAtaRegLbaMid, 0xDE);
    expect_write(file.writes[3], kAtaRegLbaHigh, 0xBC);

    CHECK_EQ(ata_task_file(1, 0x0ABCDEF1, true).command, kAtaCmdWriteSectors);

    const AtaTaskFile last28 = ata_task_file(0, 0x0FFFFFFE, false);
    CHECK_EQ(last28.command, kAtaCmdReadSectors);
    CHECK_EQ(last28.device, 0xEF);

    const AtaTaskFile first48 = ata_task_file(0, 0x0FFFFFFF, false);
    CHECK_EQ(first48.command, kAtaCmdReadSectorsExt);
    CHECK_EQ(first48.device, 0xE0);
    CHECK_EQ(first48.count, 8u);
    expect_write(first48.writes[0], kAtaRegSectorCount, 0);
    expect_write(first48.writes[1], kAtaRegLbaLow, 0x0F);
    expect_write(first48.writes[2], kAtaRegLbaMid, 0);
    expect_write(first48.writes[3], kAtaRegLbaHigh, 0);
    expect_write(first48.writes[4], kAtaRegSectorCount, 1);
    expect_write(first48.writes[5], kAtaRegLbaLow, 0xFF);
    expect_write(first48.writes[6], kAtaRegLbaMid, 0xFF);
    expect_write(first48.writes[7], kAtaRegLbaHigh, 0xFF);

    const AtaTaskFile long48 = ata_task_file(0, 0x0123456789AB, true);
    CHECK_EQ(long48.command, kAtaCmdWriteSectorsExt);
    CHECK_EQ(long48.device, 0xE0);
    CHECK_EQ(long48.count, 8u);
    expect_write(long48.writes[0], kAtaRegSectorCount, 0);
    expect_write(long48.writes[1], kAtaRegLbaLow, 0x45);
    expect_write(long48.writes[2], kAtaRegLbaMid, 0x23);
    expect_write(long48.writes[3], kAtaRegLbaHigh, 0x01);
    expect_write(long48.writes[4], kAtaRegSectorCount, 1);
    expect_write(long48.writes[5], kAtaRegLbaLow, 0xAB);
    expect_write(long48.writes[6], kAtaRegLbaMid, 0x89);
    expect_write(long48.writes[7], kAtaRegLbaHigh, 0x67);

    CHECK(ata_classify_signature(0x14, 0xEB) == AtaSignature::Atapi);
    CHECK(ata_classify_signature(0, 0) == AtaSignature::Ata);
    CHECK(ata_classify_signature(0x69, 0x96) == AtaSignature::Other);
}

void empty_channel() {
    for (const u8 value : {u8{0xFF}, u8{0x00}, u8{0x7F}}) {
        FakeChannel ch;
        ch.empty_value = value;
        const AtaProbe probe = ata_probe_channel(ch);
        CHECK(probe.device[0] == AtaPresence::Absent);
        CHECK(probe.device[1] == AtaPresence::Absent);
        CHECK(!probe.reset);
        CHECK(ch.dev[0].commands.empty());
        CHECK(ch.dev[1].commands.empty());
        CHECK(ch.now < 1000);
        CHECK_EQ(ch.violations, 0u);
    }
}

void disk_positions() {
    FakeChannel ch = with_disk(0, 1000);
    const AtaProbe probe = ata_probe_channel(ch);
    CHECK(probe.device[0] == AtaPresence::Present);
    CHECK(probe.device[1] == AtaPresence::Present);

    u16 words[kAtaIdentifyWords] = {};
    CHECK(ata_identify(ch, 0, words) == AtaFound::Ata);
    CHECK(std::memcmp(words, ch.dev[0].identify, sizeof(words)) == 0);
    std::memset(words, 0, sizeof(words));
    CHECK(ata_identify(ch, 1, words) == AtaFound::Absent);
    CHECK(ch.status_reads >= 1);
    CHECK_EQ(ch.violations, 0u);

    FakeChannel atapi = with_disk(1, 1000);
    atapi.dev[0].kind = FakeDevice::Kind::Atapi;
    CHECK(ata_identify(atapi, 0, words) == AtaFound::Atapi);
    CHECK(ata_identify(atapi, 1, words) == AtaFound::Ata);
    CHECK_EQ(atapi.violations, 0u);
}

void stuck_channel() {
    for (const u32 reset_us : {1500u, 5000u}) {
        FakeChannel ch = with_disk(0, 1000);
        ch.reset_us = reset_us;
        ch.dev[0].drq = true;
        ch.dev[0].block.assign(512, 0x5A);
        const AtaProbe probe = ata_probe_channel(ch);
        CHECK(probe.reset);
        CHECK_EQ(ch.resets, 1u);
        CHECK(probe.device[0] == AtaPresence::Present);
        CHECK(probe.device[1] == AtaPresence::Present);
        CHECK_EQ(ch.violations, 0u);
    }
}

void busy_position() {
    FakeChannel ch = with_disk(0, 1000);
    ch.dev[0].busy_until = kForever;
    const AtaProbe probe = ata_probe_channel(ch);
    CHECK(probe.device[0] == AtaPresence::Busy);
    CHECK_EQ(ch.resets, 0u);
    CHECK(ch.now >= u64{kAtaProbeBusyMs} * 1000);
    CHECK(ch.now <= u64{2 * kAtaProbeBusyMs} * 1000 + 10000);
    CHECK_EQ(ch.violations, 0u);
}

void identify_failure() {
    FakeChannel ch = with_disk(0, 1000);
    ch.dev[0].fail_next = true;
    u16 words[kAtaIdentifyWords] = {};
    CHECK(ata_identify(ch, 0, words) == AtaFound::Failed);
    CHECK(ata_identify(ch, 0, words) == AtaFound::Ata);
    CHECK_EQ(ch.violations, 0u);
}

FakeChannel probed_disk(u32 position = 0, u64 sectors = 1000, u32 sector_bytes = 512,
                        bool lba48 = true) {
    FakeChannel ch = with_disk(position, sectors, sector_bytes, lba48);
    (void)ata_probe_channel(ch);
    ch.writes.clear();
    return ch;
}

void read_sector() {
    FakeChannel ch = probed_disk();
    u8 buffer[kAtaSectorBytes];
    const u32 statuses = ch.status_reads;
    CHECK(ata_read_sector(ch, target_of(ch, 0), 5, buffer) == AtaResult::Ok);
    CHECK(bytes_of(buffer, sizeof(buffer)) == pattern_block(5, kAtaSectorBytes));
    expect_writes(ch, {{kAtaRegDevice, 0xE0},
                       {kAtaRegSectorCount, 1},
                       {kAtaRegLbaLow, 5},
                       {kAtaRegLbaMid, 0},
                       {kAtaRegLbaHigh, 0},
                       {kAtaRegCommand, kAtaCmdReadSectors}});
    CHECK(ch.status_reads > statuses);
    CHECK_EQ(ch.violations, 0u);
    CHECK_EQ(ch.ignored_selects, 0u);

    FakeChannel slave = probed_disk(1);
    CHECK(ata_read_sector(slave, target_of(slave, 1), 5, buffer) == AtaResult::Ok);
    CHECK_EQ(slave.writes[0].first, kAtaRegDevice);
    CHECK_EQ(slave.writes[0].second, 0xF0);
    CHECK_EQ(slave.violations, 0u);
    CHECK_EQ(slave.ignored_selects, 0u);
}

void write_sector() {
    FakeChannel ch = probed_disk();
    u8 block[kAtaSectorBytes];
    std::memset(block, 0x5A, sizeof(block));
    CHECK(ata_write_sector(ch, target_of(ch, 0), 7, block) == AtaResult::Ok);
    CHECK_EQ(ch.dev[0].written.size(), 1u);
    CHECK_EQ(ch.dev[0].written.count(7), 1u);
    CHECK(ch.dev[0].written.at(7) == bytes_of(block, sizeof(block)));

    u8 read[kAtaSectorBytes];
    CHECK(ata_read_sector(ch, target_of(ch, 0), 6, read) == AtaResult::Ok);
    CHECK(bytes_of(read, sizeof(read)) == pattern_block(6, kAtaSectorBytes));
    CHECK(ata_read_sector(ch, target_of(ch, 0), 8, read) == AtaResult::Ok);
    CHECK(bytes_of(read, sizeof(read)) == pattern_block(8, kAtaSectorBytes));
    CHECK(ata_read_sector(ch, target_of(ch, 0), 7, read) == AtaResult::Ok);
    CHECK(bytes_of(read, sizeof(read)) == bytes_of(block, sizeof(block)));
    CHECK_EQ(ch.violations, 0u);
    CHECK_EQ(ch.ignored_selects, 0u);
}

void lba48_sectors() {
    FakeChannel ch = probed_disk(0, 0x200000000ull);
    u8 block[kAtaSectorBytes];
    for (u32 i = 0; i < kAtaSectorBytes; ++i) {
        block[i] = pattern(0x123456789ull, i);
    }
    CHECK(ata_write_sector(ch, target_of(ch, 0), 0x123456789ull, block) == AtaResult::Ok);
    u8 read[kAtaSectorBytes];
    CHECK(ata_read_sector(ch, target_of(ch, 0), 0x123456789ull, read) == AtaResult::Ok);
    CHECK(bytes_of(read, sizeof(read)) == bytes_of(block, sizeof(block)));
    CHECK_EQ(ch.dev[0].written.count(0x123456789ull), 1u);
    const std::vector<u8> commands = {kAtaCmdWriteSectorsExt, kAtaCmdReadSectorsExt};
    CHECK(ch.dev[0].commands == commands);
    CHECK_EQ(ch.violations, 0u);
}

void beyond_lba28() {
    FakeChannel ch = probed_disk(0, 1000, 512, false);
    u8 buffer[kAtaSectorBytes];
    CHECK(ata_read_sector(ch, target_of(ch, 0), 0x10000000, buffer) == AtaResult::Error);
    CHECK(ch.writes.empty());
    CHECK_EQ(ch.violations, 0u);
}

void command_failures() {
    FakeChannel failed = probed_disk();
    u8 buffer[kAtaSectorBytes];
    failed.dev[0].fail_next = true;
    CHECK(ata_read_sector(failed, target_of(failed, 0), 5, buffer) == AtaResult::Error);
    CHECK_EQ(failed.resets, 0u);
    CHECK(ata_read_sector(failed, target_of(failed, 0), 5, buffer) == AtaResult::Ok);
    CHECK_EQ(failed.violations, 0u);

    FakeChannel with_data = probed_disk();
    with_data.dev[0].error_with_data = true;
    CHECK(ata_read_sector(with_data, target_of(with_data, 0), 5, buffer) == AtaResult::Error);
    CHECK_EQ(with_data.resets, 1u);
    CHECK(ata_read_sector(with_data, target_of(with_data, 0), 5, buffer) == AtaResult::Ok);
    CHECK_EQ(with_data.violations, 0u);

    FakeChannel write_failed = probed_disk();
    u8 block[kAtaSectorBytes] = {};
    write_failed.dev[0].fail_after_data = true;
    CHECK(ata_write_sector(write_failed, target_of(write_failed, 0), 7, block) ==
          AtaResult::Error);
    CHECK(write_failed.dev[0].written.empty());
    CHECK_EQ(write_failed.violations, 0u);

    FakeChannel hung = probed_disk();
    hung.dev[0].hang_next = true;
    const u64 before = hung.now;
    CHECK(ata_read_sector(hung, target_of(hung, 0), 5, buffer) == AtaResult::Timeout);
    CHECK(hung.now - before >= u64{kAtaCommandMs} * 1000);
    CHECK(hung.now - before < u64{kAtaCommandMs} * 1000 + 1'000'000);
    CHECK_EQ(hung.violations, 0u);

    FakeChannel past_end = probed_disk();
    CHECK(ata_read_sector(past_end, target_of(past_end, 0), 1000, buffer) == AtaResult::Error);
    CHECK_EQ(past_end.violations, 0u);
}

void large_sectors() {
    FakeChannel ch = probed_disk(0, 100, 4096);
    u8 buffer[4096];
    CHECK(ata_read_sector(ch, target_of(ch, 0), 2, buffer) == AtaResult::Ok);
    CHECK(bytes_of(buffer, sizeof(buffer)) == pattern_block(2, 4096));
    CHECK_EQ(ch.violations, 0u);
}

void flushing() {
    FakeChannel ch = probed_disk();
    CHECK(ata_flush(ch, 0, kAtaCmdFlushCache) == AtaResult::Ok);
    CHECK_EQ(ch.dev[0].flushes, 1u);
    ch.writes.clear();
    CHECK(ata_flush(ch, 0, 0) == AtaResult::Ok);
    CHECK(ch.writes.empty());
    ch.dev[0].fail_next = true;
    CHECK(ata_flush(ch, 0, kAtaCmdFlushCache) == AtaResult::Error);
    CHECK_EQ(ch.violations, 0u);
}

// A controller that gives each SATA port a position of its own reads an
// empty one as a bus without a device, DRQ and all.
void empty_port_beside_a_disk() {
    for (const u8 value : {kAtaStatusPulledDown, kAtaStatusFloating}) {
        FakeChannel ch = with_disk(0, 1000);
        ch.absent_value = value;
        const AtaProbe probe = ata_probe_channel(ch);
        CHECK(probe.device[0] == AtaPresence::Present);
        CHECK(probe.device[1] == AtaPresence::Absent);
        u16 words[kAtaIdentifyWords] = {};
        CHECK(ata_identify(ch, 0, words) == AtaFound::Ata);

        CHECK(ata_reset_channel(ch));
        u8 buffer[kAtaSectorBytes];
        CHECK(ata_read_sector(ch, target_of(ch, 0), 1, buffer) == AtaResult::Ok);
        CHECK_EQ(ch.violations, 0u);
    }
}

void selection_waits() {
    FakeChannel ch = with_disk(0, 1000);
    ch.dev[1] = FakeDevice{};
    fill_identify(ch.dev[1].identify, 1000, 512, true, "FAKE DISK");
    ch.dev[1].kind = FakeDevice::Kind::Disk;
    ch.dev[1].sectors = 1000;
    (void)ata_probe_channel(ch);
    ch.writes.clear();

    u8 buffer[kAtaSectorBytes];
    CHECK(ata_read_sector(ch, target_of(ch, 0), 1, buffer) == AtaResult::Ok);
    ch.dev[0].busy_until = ch.now + 5000;
    const u64 before = ch.now;
    CHECK(ata_read_sector(ch, target_of(ch, 1), 2, buffer) == AtaResult::Ok);
    CHECK_EQ(ch.ignored_selects, 0u);
    CHECK(ch.now - before >= 5000);
    CHECK_EQ(ch.violations, 0u);
}

void sectors_in_a_row() {
    for (const u32 size : {512u, 4096u}) {
        FakeChannel ch = with_disk(1, 0x20000000, size);
        for (const u64 lba : {u64{5}, u64{0x0FFFFFF0}}) {
            std::vector<u8> read(size * 40);
            CHECK(ata_read_sectors(ch, target_of(ch, 1), lba, 40, read.data()) == AtaResult::Ok);
            for (u32 i = 0; i < 40; ++i) {
                CHECK(bytes_of(read.data() + i * size, size) == pattern_block(lba + i, size));
            }
        }
        // The second reaches past what 28 bits address.
        CHECK(ch.dev[1].commands ==
              std::vector<u8>({kAtaCmdReadSectors, kAtaCmdReadSectorsExt}));
        CHECK_EQ(ch.violations, 0u);
    }
    // A bad sector on the way ends the command, and the next one works.
    FakeChannel ch = with_disk(0, 1000);
    ch.dev[0].bad_lba = 14;
    std::vector<u8> read(512 * 8);
    CHECK(ata_read_sectors(ch, target_of(ch, 0), 10, 8, read.data()) == AtaResult::Error);
    CHECK(ata_read_sectors(ch, target_of(ch, 0), 20, 8, read.data()) == AtaResult::Ok);
    CHECK(bytes_of(read.data() + 512 * 7, 512) == pattern_block(27, 512));
    CHECK_EQ(ch.violations, 0u);
}

AtaDmaResult read_dma(FakeChannel& ch, u8 device, u64 lba, u8 sectors) {
    ch.memory.clear();
    ch.descriptor = dma_descriptor(0x10000, sectors * ch.dev[device].sector_bytes);
    return ata_read_dma(ch, target_of(ch, device), lba, sectors, 0x5000);
}

void reads_by_dma() {
    for (const u32 size : {512u, 4096u}) {
        const u8 most = static_cast<u8>(size == 512 ? 128 : 16);  // 64 KiB
        FakeChannel ch = with_disk(1, 0x20000000, size);
        for (const u64 lba : {u64{5}, u64{0x0FFFFFF8}}) {
            CHECK(read_dma(ch, 1, lba, most) == AtaDmaResult::Ok);
            CHECK_EQ(ch.memory.size(), usize{65536});
            for (u32 i = 0; i < most; ++i) {
                CHECK(bytes_of(ch.memory.data() + i * size, size) == pattern_block(lba + i, size));
            }
        }
        CHECK(ch.dev[1].commands == std::vector<u8>({kAtaCmdReadDma, kAtaCmdReadDmaExt}));
        CHECK_EQ(ch.dma_table_at, 0x5000u);
        CHECK_EQ(ch.dma_command & kDmaStart, 0);
        CHECK_EQ(ch.dma_status, 0x60);  // the firmware's bits are kept
        CHECK_EQ(ch.violations, 0u);
    }
}

void dma_that_goes_wrong() {
    u8 buffer[512];
    FakeChannel bad = with_disk(0, 1000);
    bad.dev[0].bad_lba = 14;
    CHECK(read_dma(bad, 0, 10, 8) == AtaDmaResult::DiskError);
    CHECK_EQ(bad.dma_command & kDmaStart, 0);
    CHECK(read_dma(bad, 0, 20, 8) == AtaDmaResult::Ok);

    FakeChannel fault = with_disk(0, 1000);
    fault.dma_fault = true;
    CHECK(read_dma(fault, 0, 10, 8) == AtaDmaResult::Broken);

    // An engine that moves nothing: the channel is reset and still takes
    // programmed I/O.
    FakeChannel dead = with_disk(0, 1000);
    dead.dma_dead = true;
    CHECK(read_dma(dead, 0, 10, 8) == AtaDmaResult::Broken);
    CHECK_EQ(dead.resets, 1u);
    CHECK(ata_read_sector(dead, target_of(dead, 0), 5, buffer) == AtaResult::Ok);

    FakeChannel hung = with_disk(0, 1000);
    hung.dev[0].hang_next = true;
    CHECK(read_dma(hung, 0, 10, 8) == AtaDmaResult::Broken);
    CHECK_EQ(hung.resets, 1u);

    FakeChannel small = with_disk(0, 1000, 512, false);
    CHECK(read_dma(small, 0, 0x10000000, 8) == AtaDmaResult::DiskError);
    CHECK_EQ(bad.violations + fault.violations + dead.violations + small.violations, 0u);
}

void dma_modes_of_identify() {
    u16 words[kAtaIdentifyWords];
    fill_identify(words, 1000, 512, true, "FAKE DISK");
    CHECK(!parse_ok(words).dma);
    words[49] |= 1u << 8;
    CHECK(!parse_ok(words).dma);
    words[88] = 0x203F;  // Ultra DMA 5 selected, but not said to be valid
    CHECK(!parse_ok(words).dma);
    words[53] = 1u << 2;
    CHECK(parse_ok(words).dma);
    words[88] = 0x003F;  // supported, none selected
    CHECK(!parse_ok(words).dma);
    words[63] = 0x0407;
    CHECK(parse_ok(words).dma);
}

}

int main() {
    identify_parsing();
    task_files();
    empty_channel();
    disk_positions();
    stuck_channel();
    busy_position();
    identify_failure();
    read_sector();
    write_sector();
    lba48_sectors();
    beyond_lba28();
    command_failures();
    large_sectors();
    flushing();
    selection_waits();
    empty_port_beside_a_disk();
    sectors_in_a_row();
    reads_by_dma();
    dma_that_goes_wrong();
    dma_modes_of_identify();
    return check::finish("test_ata_pio");
}
