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

#include "hardware/amiga_hardware.hpp"
#include "hardware/floppy.hpp"
#include "check.hpp"

#include <algorithm>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kDiskBytes = 901120;
constexpr u32 kSectors = 11;
constexpr u32 kMfmMask = 0x55555555;
constexpr u32 kMfmSync = 0x4489;
constexpr u32 kSectorValues = 256;
constexpr u32 kHeaderValues = 10;
constexpr u32 kDecodedBytes = (kHeaderValues + 2 + 2 + kSectorValues) * 4;

u16 get16(const u8* p) {
    return static_cast<u16>((u32{p[0]} << 8) | u32{p[1]});
}

u32 get32(const u8* p) {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
}

u32 value_at(const u8* p) {
    return get32(p) & kMfmMask;
}

u32 joined(u32 odd, u32 even) {
    return (odd << 1) | even;
}

std::vector<u8> make_image() {
    std::vector<u8> image(kDiskBytes);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>((i * 31 + (i >> 9) * 17) & 0xFF);
    }
    return image;
}

struct DecodedSector {
    u32 track;
    u32 sector;
    u32 offset;
    std::vector<u8> data;
};

bool decode_at(const u8* at, usize left, DecodedSector& out) {
    if (left < kDecodedBytes) {
        return false;
    }
    u32 header_sum = 0;
    for (u32 i = 0; i < kHeaderValues; ++i) {
        header_sum ^= value_at(at + i * 4);
    }
    const u32 info = joined(value_at(at), value_at(at + 4));
    if (header_sum != joined(value_at(at + 40), value_at(at + 44))) {
        return false;
    }
    u32 data_sum = 0;
    for (u32 i = 0; i < kSectorValues; ++i) {
        data_sum ^= value_at(at + 56 + i * 4);
    }
    if (data_sum != joined(value_at(at + 48), value_at(at + 52))) {
        return false;
    }
    if ((info >> 24) != 0xFF) {
        return false;
    }
    out.track = (info >> 16) & 0xFF;
    out.sector = (info >> 8) & 0xFF;
    out.offset = info & 0xFF;
    out.data.resize(512);
    for (u32 i = 0; i < 128; ++i) {
        const u32 data = joined(value_at(at + 56 + i * 4), value_at(at + 56 + (128 + i) * 4));
        out.data[4 * i] = static_cast<u8>(data >> 24);
        out.data[4 * i + 1] = static_cast<u8>(data >> 16);
        out.data[4 * i + 2] = static_cast<u8>(data >> 8);
        out.data[4 * i + 3] = static_cast<u8>(data);
    }
    return true;
}

std::vector<DecodedSector> decode_stream(const u8* bytes, usize size) {
    std::vector<DecodedSector> out;
    usize at = 0;
    while (at + 2 <= size) {
        if (get16(bytes + at) != kMfmSync) {
            at += 2;
            continue;
        }
        usize after = at + 2;
        DecodedSector sector;
        if (decode_at(bytes + after, size - after, sector)) {
            out.push_back(sector);
            at = after + kDecodedBytes;
            continue;
        }
        if (after + 2 <= size && get16(bytes + after) == kMfmSync) {
            after += 2;
            if (decode_at(bytes + after, size - after, sector)) {
                out.push_back(sector);
                at = after + kDecodedBytes;
                continue;
            }
        }
        at += 2;
    }
    return out;
}

void mfm_track_decodes_to_the_adf_sectors() {
    const std::vector<u8> image = make_image();
    std::vector<u8> track(kFloppyTrackBytes);
    CHECK_EQ(floppy_mfm_track(image.data(), static_cast<u32>(image.size()), 125, track.data(),
                              static_cast<u32>(track.size())),
             kFloppyTrackBytes);
    const std::vector<DecodedSector> sectors =
        decode_stream(track.data(), track.size());
    CHECK_EQ(sectors.size(), kSectors);
    for (const DecodedSector& sector : sectors) {
        CHECK_EQ(sector.track, 125u);
        CHECK(sector.sector < kSectors);
        CHECK_EQ(sector.offset, kSectors - sector.sector);
        const u32 base = (125 * kSectors + sector.sector) * kFloppySectorBytes;
        CHECK(std::equal(sector.data.begin(), sector.data.end(), image.begin() + base));
    }
}

// The sectors of a written stream land at their places; a damaged one, one
// of another track and one cut short are left out.
void a_written_track_decodes_into_the_image() {
    const std::vector<u8> image = make_image();
    std::vector<u8> track(kFloppyTrackBytes);
    floppy_mfm_track(image.data(), kDiskBytes, 5, track.data(), kFloppyTrackBytes);
    constexpr u32 kTrackStart = 5 * kSectors * kFloppySectorBytes;
    constexpr u32 kTrackData = kSectors * kFloppySectorBytes;
    const auto decode = [&](u32 number, u32 bytes, std::vector<u8>& out) {
        out.assign(kDiskBytes, 0);
        return floppy_mfm_decode(track.data(), bytes, number, out.data(), kDiskBytes);
    };
    std::vector<u8> out;
    CHECK_EQ(decode(5, kFloppyTrackBytes, out), 0x7FFu);
    CHECK(std::equal(image.begin() + kTrackStart, image.begin() + kTrackStart + kTrackData,
                     out.begin() + kTrackStart));
    CHECK_EQ(decode(6, kFloppyTrackBytes, out), 0u);
    CHECK_EQ(decode(5, 3 * kFloppyEncodedSectorBytes + 100, out), 0x7u);
    // A data bit of the first sector.
    track[100] = static_cast<u8>(track[100] ^ 0x01);
    CHECK_EQ(decode(5, kFloppyTrackBytes, out), 0x7FEu);

    const std::vector<u8> high(2 * kDiskBytes, 0x5A);
    std::vector<u8> high_track(kFloppyHighTrackBytes);
    floppy_mfm_track(high.data(), 2 * kDiskBytes, 9, high_track.data(), kFloppyHighTrackBytes);
    out.assign(2 * kDiskBytes, 0);
    CHECK_EQ(floppy_mfm_decode(high_track.data(), kFloppyHighTrackBytes, 9, out.data(),
                               2 * kDiskBytes),
             0x3FFFFFu);
}

void a_drive_steps_and_reports_its_state() {
    const std::vector<u8> image = make_image();
    FloppyDrives drives;
    drives.reset();
    drives.set_image(0, image.data(), static_cast<u32>(image.size()));

    drives.write_prb(0x7F);  // every select high, motor off
    drives.write_prb(0x73);  // DF0, motor on, side 1, outwards
    CHECK_EQ(drives.status() & 0x20u, 0u);  // /RDY low
    CHECK_EQ(drives.status() & 0x10u, 0u);  // /TK0 low
    CHECK_EQ(drives.status() & 0x08u, 0u);  // /WPRO low

    drives.write_prb(0x71);  // inwards
    for (u32 step = 0; step < 62; ++step) {
        drives.write_prb(0x70);
        drives.write_prb(0x71);
    }
    CHECK_EQ(drives.status() & 0x10u, 0x10u);

    drives.write_prb(0x73);  // outwards again
    for (u32 step = 0; step < 62; ++step) {
        drives.write_prb(0x72);
        drives.write_prb(0x73);
    }
    CHECK_EQ(drives.status() & 0x10u, 0u);

    drives.write_prb(0xFD);  // motor off, all drives deselected
    drives.write_prb(0xF5);  // pulse /SEL0 while /MTR is high
    drives.write_prb(0xFD);
    CHECK_EQ(drives.status() & 0x20u, 0x20u);
}

// A disk taken out or replaced shows on /CHNG until the head steps with a
// disk in, and the head stays where it was.
void a_changed_disk_shows_until_a_step() {
    const std::vector<u8> first = make_image();
    const std::vector<u8> second = make_image();
    FloppyDrives drives;
    drives.reset();
    drives.set_image(0, first.data(), static_cast<u32>(first.size()));

    drives.write_prb(0x7F);
    drives.write_prb(0x71);  // DF0, motor on, inwards
    drives.write_prb(0x70);
    drives.write_prb(0x71);
    CHECK_EQ(drives.status() & 0x04u, 0x04u);

    drives.set_image(0, nullptr, 0);
    CHECK_EQ(drives.status() & 0x04u, 0u);
    drives.write_prb(0x70);
    drives.write_prb(0x71);
    CHECK_EQ(drives.status() & 0x04u, 0u);  // still no disk

    drives.set_image(0, second.data(), static_cast<u32>(second.size()));
    CHECK_EQ(drives.status() & 0x04u, 0u);
    CHECK_EQ(drives.status() & 0x10u, 0x10u);  // off track 0 as before
    CHECK_EQ(drives.status() & 0x20u, 0u);     // the motor still turns
    drives.write_prb(0x70);
    drives.write_prb(0x71);
    CHECK_EQ(drives.status() & 0x04u, 0x04u);
}

void a_written_image_is_encoded_again() {
    std::vector<u8> image = make_image();
    FloppyDrives drives;
    drives.reset();
    drives.set_image(0, image.data(), static_cast<u32>(image.size()));
    drives.write_prb(0x7F);
    drives.write_prb(0x75);  // DF0, motor on, side 0, track 0

    const auto first_data = [&drives] {
        std::vector<u8> stream(kFloppyTrackBytes);
        u64 ends = 0;
        CHECK(drives.begin_read(false, 0, 0, 1, kFloppyTrackBytes / 2, ends));
        for (usize i = 0; i < stream.size(); i += 2) {
            u16 word = 0;
            CHECK(drives.next_word(word));
            stream[i] = static_cast<u8>(word >> 8);
            stream[i + 1] = static_cast<u8>(word);
        }
        return decode_stream(stream.data(), stream.size()).at(0).data;
    };
    const std::vector<u8> before = first_data();
    image[0] = static_cast<u8>(image[0] + 1);
    CHECK(first_data() == before);  // the track is kept until told otherwise
    drives.image_written(0);
    CHECK_EQ(first_data()[0], image[0]);
}

struct FakeClock {
    u64 now = 0;

    static u64 read(void* ctx) { return static_cast<FakeClock*>(ctx)->now; }
};

struct DmaRig {
    FakeClock clock;
    VideoTiming timing{};
    AmigaHardware hardware{};
    std::vector<u8> memory = std::vector<u8>(0x10000);

    explicit DmaRig(const std::vector<u8>& image) {
        timing.init(FakeClock::read, &clock, VideoStandard::Pal);
        hardware.init(timing, FakeClock::read, &clock);
        hardware.set_chip_memory(memory.data(), static_cast<u32>(memory.size()));
        hardware.set_floppy_image(0, image.data(), static_cast<u32>(image.size()));
    }

    void prb(u8 value) { hardware.write(0xBFD100, 1, value); }
    u32 pra() { return hardware.read(0xBFE001, 1); }
    void word(u32 reg, u16 value) { hardware.write(0xDFF000 + reg, 2, value); }
    u16 read(u32 reg) { return static_cast<u16>(hardware.read(0xDFF000 + reg, 2)); }
};

// The E clock counts of a revolution at PAL, five a second.
constexpr u64 kRevolutionClocks = 709379 / 5;

// The first microsecond at which the E clock count reaches eclocks.
u64 us_at(u64 eclocks) {
    return (eclocks * 5 * 1000000 + 3546895 - 1) / 3546895;
}

// A track's words pass the head evenly through a revolution.
constexpr u64 kTrackWords = kFloppyTrackBytes / 2;

// The first microsecond at which words words from the index have passed the
// head.
u64 us_after_words(u64 words, u64 revolution = kRevolutionClocks) {
    return us_at((words * revolution + kTrackWords - 1) / kTrackWords);
}

void disk_dma_reads_a_track_and_raises_dskblk_late() {
    const std::vector<u8> image = make_image();
    DmaRig rig(image);

    rig.prb(0x7F);
    rig.prb(0x73);  // DF0, motor on, side 1, outwards
    rig.prb(0x71);  // inwards
    for (u32 step = 0; step < 62; ++step) {
        rig.prb(0x70);
        rig.prb(0x71);
    }
    CHECK_EQ(rig.pra() & 0x20, 0u);  // /RDY low
    CHECK_EQ(rig.pra() & 0x10, 0x10u);

    rig.word(CustomChips::DMACON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                              CustomChips::kDiskDma));
    rig.word(CustomChips::ADKCON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kWordSync | 0x1100));
    rig.word(CustomChips::DSKPTH, 0);
    rig.word(CustomChips::DSKPTL, 0x1000);
    rig.word(CustomChips::DSKSYNC, static_cast<u16>(kMfmSync));
    rig.word(CustomChips::DSKLEN, 0x9980);
    rig.word(CustomChips::DSKLEN, 0x9980);

    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) == 0);
    CHECK((rig.read(CustomChips::DSKBYTR) & 0x4000) != 0);
    // From the index two gap words and the sync word pass before the 6528
    // words read.
    rig.clock.now = us_after_words(3 + 6528) - 1;
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) == 0);
    rig.clock.now = us_after_words(3 + 6528);
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) != 0);
    CHECK((rig.read(CustomChips::DSKBYTR) & 0x4000) == 0);

    const std::vector<DecodedSector> sectors = decode_stream(rig.memory.data() + 0x1000, 6528 * 2);
    CHECK_EQ(sectors.size(), kSectors);
    for (const DecodedSector& sector : sectors) {
        CHECK_EQ(sector.track, 125u);
        CHECK(sector.sector < kSectors);
        const u32 base = (125 * kSectors + sector.sector) * kFloppySectorBytes;
        CHECK(std::equal(sector.data.begin(), sector.data.end(), image.begin() + base));
    }
}

// Disk DMA writes the sectors into the image of a drive that may be
// written, and reports them; a protected disk keeps its own.
void disk_dma_writes_a_track_of_a_writable_disk() {
    std::vector<u8> image = make_image();
    std::vector<u8> changed = make_image();
    for (u32 i = 0; i < kSectors * kFloppySectorBytes; ++i) {
        changed[i] = static_cast<u8>(changed[i] + 1);
    }
    DmaRig rig(image);
    struct Written {
        u32 calls = 0, drive = 9, track = 9, mask = 0;
    } written;
    rig.hardware.set_floppy_written_hook(
        [](void* ctx, u32 drive, u32 track, u32 mask) {
            Written& w = *static_cast<Written*>(ctx);
            w = Written{w.calls + 1, drive, track, mask};
        },
        &written);
    floppy_mfm_track(changed.data(), kDiskBytes, 0, rig.memory.data() + 0x1000,
                     kFloppyTrackBytes);
    rig.prb(0x7F);
    rig.prb(0x75);  // DF0, motor on, side 0, track 0
    rig.word(CustomChips::DMACON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                              CustomChips::kDiskDma));
    rig.word(CustomChips::DSKPTH, 0);
    rig.word(CustomChips::DSKPTL, 0x1000);
    const u16 write = static_cast<u16>(0xC000 | kFloppyTrackBytes / 2);
    const auto start = [&] {
        rig.word(CustomChips::DSKLEN, write);
        rig.word(CustomChips::DSKLEN, write);
    };

    CHECK_EQ(rig.pra() & 0x08, 0u);  // /WPRO low
    start();
    CHECK(image == make_image());
    CHECK_EQ(written.calls, 0u);

    rig.hardware.set_floppy_writable(0, image.data());
    CHECK_EQ(rig.pra() & 0x08, 0x08u);
    start();
    CHECK(image == changed);
    CHECK_EQ(written.calls, 1u);
    CHECK_EQ(written.drive, 0u);
    CHECK_EQ(written.track, 0u);
    CHECK_EQ(written.mask, 0x7FFu);
}

// The selected drive's index reaches CIA-B's FLAG input once a revolution
// while it turns a disk, and not while its motor is off.
void the_index_sets_cia_b_flag_each_revolution() {
    const std::vector<u8> image = make_image();
    DmaRig rig(image);
    const auto icr = [&rig] { return rig.hardware.read(0xBFDD00, 1); };

    rig.prb(0x7F);
    rig.prb(0x75);  // DF0, motor on, side 0
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);
    rig.clock.now = us_at(kRevolutionClocks) - 1;
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);
    rig.clock.now = us_at(kRevolutionClocks);
    CHECK_EQ(icr() & Cia::kIcrFlag, Cia::kIcrFlag);
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);  // the read cleared it
    // Three revolutions later it shows once.
    rig.clock.now = us_at(4 * kRevolutionClocks);
    CHECK_EQ(icr() & Cia::kIcrFlag, Cia::kIcrFlag);

    // Enabled, it asks for the level 6 interrupt at the next index.
    rig.hardware.write(0xBFDD00, 1, Cia::kSetClear | Cia::kIcrFlag);
    rig.word(CustomChips::INTENA,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                              CustomChips::kExternalInterrupt));
    rig.clock.now = us_at(5 * kRevolutionClocks) - 1;
    CHECK_EQ(rig.hardware.interrupt_requests(rig.timing.at(rig.clock.now)) &
                 CustomChips::kExternalInterrupt,
             0);
    rig.clock.now = us_at(5 * kRevolutionClocks);
    CHECK(rig.hardware.interrupt_requests(rig.timing.at(rig.clock.now)) &
          CustomChips::kExternalInterrupt);
    CHECK_EQ(icr() & (Cia::kIcrIr | Cia::kIcrFlag), u32{Cia::kIcrIr | Cia::kIcrFlag});

    // A loop that waits for it halts until it comes.
    const auto flag_clear = [](u32 v) { return (v & Cia::kIcrFlag) == 0; };
    CHECK_EQ(rig.hardware.steady_while(0xBFDD00, 1, flag_clear), us_at(6 * kRevolutionClocks));

    // The motor off, or no drive selected, gives none.
    rig.prb(0xFD);
    rig.prb(0xF5);  // DF0 selected with the motor off
    rig.clock.now = us_at(8 * kRevolutionClocks);
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);
    CHECK_EQ(rig.hardware.steady_while(0xBFDD00, 1, flag_clear), ~0ull);
    rig.prb(0x7D);
    rig.prb(0x75);  // the motor on again
    rig.prb(0x7D);  // and the drive deselected
    rig.clock.now = us_at(10 * kRevolutionClocks);
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);
}

// A read that starts as the index passes finds the first sector of the
// track first, and one started half a revolution later a sector half way
// round.
void a_read_after_the_index_starts_at_the_first_sector() {
    const std::vector<u8> image = make_image();
    DmaRig rig(image);
    rig.prb(0x7F);
    rig.prb(0x75);  // DF0, motor on, side 0, track 0
    rig.word(CustomChips::DMACON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                              CustomChips::kDiskDma));
    rig.word(CustomChips::ADKCON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kWordSync | 0x1100));
    rig.word(CustomChips::DSKSYNC, static_cast<u16>(kMfmSync));
    const auto first_sector = [&rig](u64 at_us) {
        rig.clock.now = at_us;
        rig.word(CustomChips::DSKPTH, 0);
        rig.word(CustomChips::DSKPTL, 0x1000);
        rig.word(CustomChips::DSKLEN, 0x8000 | 600);
        rig.word(CustomChips::DSKLEN, 0x8000 | 600);
        rig.word(CustomChips::DSKLEN, 0);
        // The word after the sync the read began at is the second one.
        const std::vector<DecodedSector> sectors =
            decode_stream(rig.memory.data() + 0x1000, 1200);
        return sectors.empty() ? ~0u : sectors[0].sector;
    };
    CHECK_EQ(first_sector(us_at(3 * kRevolutionClocks) + 1), 0u);
    CHECK_EQ(first_sector(us_at(3 * kRevolutionClocks + kRevolutionClocks / 2)), 6u);
}

// A track loader reads the header of the sector under the head, and once
// DSKBLK comes reads the sectors after it: the disk has turned past every
// word the first read took, so the second finds the next sector, not the
// same one again.
void a_read_after_dskblk_goes_on_past_the_words_read() {
    constexpr u16 kHeaderWords = 32;
    const std::vector<u8> image = make_image();
    DmaRig rig(image);
    rig.prb(0x7F);
    rig.prb(0x75);  // DF0, motor on, side 0, track 0
    rig.word(CustomChips::DMACON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                              CustomChips::kDiskDma));
    rig.word(CustomChips::ADKCON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kWordSync | 0x1100));
    rig.word(CustomChips::DSKSYNC, static_cast<u16>(kMfmSync));
    const auto read = [&rig](u16 pointer, u16 words) {
        rig.word(CustomChips::DSKPTH, 0);
        rig.word(CustomChips::DSKPTL, pointer);
        rig.word(CustomChips::DSKLEN, static_cast<u16>(0x8000 | words));
        rig.word(CustomChips::DSKLEN, static_cast<u16>(0x8000 | words));
    };
    const u64 start = us_at(3 * kRevolutionClocks + kRevolutionClocks / 4);
    rig.clock.now = start;
    read(0x1000, kHeaderWords);
    // The second sync word, then the sector's info.
    const u8* header = rig.memory.data() + 0x1000;
    CHECK_EQ(get16(header), kMfmSync);
    const u32 sector = (joined(value_at(header + 2), value_at(header + 6)) >> 8) & 0xFF;

    // Not before the sync word and the header have passed the head.
    const u64 end = rig.hardware.custom().disk_dma_end_us();
    CHECK(end >= start + us_after_words(kHeaderWords + 1));
    rig.clock.now = end - 1;
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) == 0);
    rig.clock.now = end;
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) != 0);

    read(0x2000, kFloppyEncodedSectorBytes / 2);
    const std::vector<DecodedSector> next =
        decode_stream(rig.memory.data() + 0x2000, kFloppyEncodedSectorBytes);
    CHECK_EQ(next.size(), 1u);
    CHECK_EQ(next.empty() ? ~0u : next[0].sector, (sector + 1) % kSectors);
}

// A turbo drive turns the disk several times faster: the revolution, with
// the index pulse and the sync search, the words passing the head and DSKBLK
// all shorten by the same factor, and a real drive's speed is as before.
void a_turbo_drive_scales_the_revolution_the_words_and_dskblk_together() {
    constexpr u64 kTurboRevolution = kRevolutionClocks / kFloppyTurboFactor;
    CHECK_EQ(floppy_revolution_clocks(709379, false), kRevolutionClocks);
    CHECK_EQ(floppy_revolution_clocks(709379, true), kTurboRevolution);
    const std::vector<u8> image = make_image();
    DmaRig rig(image);
    CHECK_EQ(rig.hardware.custom().floppy_revolution(VideoStandard::Pal), kRevolutionClocks);
    rig.hardware.set_floppy_turbo(true);
    CHECK_EQ(rig.hardware.custom().floppy_revolution(VideoStandard::Pal), kTurboRevolution);

    // The index comes at every turbo revolution.
    rig.prb(0x7F);
    rig.prb(0x75);  // DF0, motor on, side 0, track 0
    const auto icr = [&rig] { return rig.hardware.read(0xBFDD00, 1); };
    rig.clock.now = us_at(kTurboRevolution) - 1;
    CHECK_EQ(icr() & Cia::kIcrFlag, 0u);
    rig.clock.now = us_at(kTurboRevolution);
    CHECK_EQ(icr() & Cia::kIcrFlag, Cia::kIcrFlag);

    // A track read from the index: DSKBLK once its words have passed, by the
    // turbo revolution, and the same words as at a real drive's speed.
    rig.word(CustomChips::DMACON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                              CustomChips::kDiskDma));
    rig.word(CustomChips::ADKCON,
             static_cast<u16>(CustomChips::kSetClear | CustomChips::kWordSync | 0x1100));
    rig.word(CustomChips::DSKPTH, 0);
    rig.word(CustomChips::DSKPTL, 0x1000);
    rig.word(CustomChips::DSKSYNC, static_cast<u16>(kMfmSync));
    rig.clock.now = us_at(3 * kTurboRevolution);
    const u64 start = rig.clock.now;
    rig.word(CustomChips::DSKLEN, 0x9980);
    rig.word(CustomChips::DSKLEN, 0x9980);
    const u64 end = rig.hardware.custom().disk_dma_end_us();
    const u64 words_pass = us_after_words(3 + 6528, kTurboRevolution) -
                           us_after_words(0, kTurboRevolution);
    CHECK_EQ(end - start, words_pass);
    CHECK(words_pass < us_after_words(3 + 6528) / kFloppyTurboFactor + 2);
    rig.clock.now = end - 1;
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) == 0);
    rig.clock.now = end;
    CHECK((rig.read(CustomChips::INTREQR) & CustomChips::kDiskBlockInterrupt) != 0);
    const std::vector<DecodedSector> sectors = decode_stream(rig.memory.data() + 0x1000, 6528 * 2);
    CHECK_EQ(sectors.size(), kSectors);

    // Back at a real drive's speed the revolution is the old one.
    rig.hardware.set_floppy_turbo(false);
    CHECK_EQ(rig.hardware.custom().floppy_revolution(VideoStandard::Pal), kRevolutionClocks);
}

}

int main() {
    mfm_track_decodes_to_the_adf_sectors();
    a_written_track_decodes_into_the_image();
    a_drive_steps_and_reports_its_state();
    a_changed_disk_shows_until_a_step();
    a_written_image_is_encoded_again();
    disk_dma_reads_a_track_and_raises_dskblk_late();
    disk_dma_writes_a_track_of_a_writable_disk();
    the_index_sets_cia_b_flag_each_revolution();
    a_read_after_the_index_starts_at_the_first_sector();
    a_read_after_dskblk_goes_on_past_the_words_read();
    a_turbo_drive_scales_the_revolution_the_words_and_dskblk_together();
    return check::finish("test_floppy");
}
