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

#include "amiga_fs_write.hpp"
#include "floppy_image.hpp"
#include "check.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kSector = FloppyImage::kSectorBytes;
constexpr u32 kFloppy = 1760;
constexpr AmigaDate kDay{100, 10, 1};

// The file an image is saved to. Each write is checked to reach it before
// memory changes.
struct FakeStore {
    std::vector<u8> file;
    const u8* memory = nullptr;
    std::vector<u32> writes;
    std::vector<u32> told;
    u32 flushes = 0;
    bool refuse = false;

    explicit FakeStore(const std::vector<u8>& image) : file(image), memory(image.data()) {}

    ImageStore store() { return ImageStore{this, &write, &flush, &written}; }

    static FakeStore& of(void* ctx) { return *static_cast<FakeStore*>(ctx); }
    static bool write(void* ctx, u32 sector, const u8* data) {
        FakeStore& s = of(ctx);
        if (s.refuse) {
            return false;
        }
        const usize offset = usize{sector} * kSector;
        CHECK(std::memcmp(s.memory + offset, s.file.data() + offset, kSector) == 0);
        std::copy(data, data + kSector, s.file.begin() + static_cast<long>(offset));
        s.writes.push_back(sector);
        return true;
    }
    static bool flush(void* ctx) {
        ++of(ctx).flushes;
        return true;
    }
    static void written(void* ctx, u32 sector) {
        FakeStore& s = of(ctx);
        const usize offset = usize{sector} * kSector;
        CHECK(std::memcmp(s.memory + offset, s.file.data() + offset, kSector) == 0);
        s.told.push_back(sector);
    }
};

std::vector<u8> sector_of(u8 value) { return std::vector<u8>(kSector, value); }

void writes_reach_the_file_then_memory_in_order() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 0);
    FakeStore fake(memory);
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), fake.store());
    CHECK(image.writable());
    CHECK_EQ(image.sectors(), kFloppy);
    for (const u32 sector : {9u, 3u, 1759u}) {
        CHECK(image.write(sector, sector_of(7).data()));
    }
    CHECK(fake.writes == std::vector<u32>({9, 3, 1759}));
    CHECK(fake.told == fake.writes);
    CHECK(fake.file == memory);
    CHECK_EQ(memory[9 * kSector], 7u);
    CHECK(!image.write(kFloppy, sector_of(1).data()));
    CHECK(image.writable());
    CHECK_EQ(image.saves(), 3u);
    CHECK(image.flush());
    CHECK_EQ(fake.flushes, 1u);
}

void a_refused_write_protects_the_image() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 0);
    FakeStore fake(memory);
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), fake.store());
    fake.refuse = true;
    CHECK(!image.write(4, sector_of(5).data()));
    CHECK_EQ(memory[4 * kSector], 0u);
    CHECK(!image.writable());
    CHECK(image.failed());
    CHECK(image.block_source().write == nullptr);
    fake.refuse = false;
    CHECK(!image.write(5, sector_of(5).data()));
    CHECK(fake.writes.empty());
    CHECK(!image.flush());
}

void without_a_store_it_is_read_only() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 3);
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), ImageStore{});
    CHECK(!image.writable());
    CHECK(image.block_source().write == nullptr);
    DiskUnit unit{};
    std::strcpy(unit.product, "Floppy");
    image.fill_unit(unit);
    CHECK(unit.write == nullptr);
    CHECK(unit.flush == nullptr);
    CHECK_EQ(unit.sectors, u64{kFloppy});
    CHECK(std::strcmp(unit.product, "Floppy") == 0);
    u8 out[kSector];
    CHECK(unit.read(unit.ctx, 2, out));
    CHECK_EQ(out[0], 3u);
    CHECK(!unit.read(unit.ctx, u64{1} << 32, out));
    CHECK(image.flush());
}

void without_its_store_it_saves_no_more() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 0);
    FakeStore fake(memory);
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), fake.store());
    image.stop_saving();
    CHECK(!image.writable());
    CHECK(!image.failed());
    CHECK(!image.write(4, sector_of(5).data()));
    CHECK(fake.writes.empty());
    CHECK(image.flush());
}

void save_writes_what_memory_holds() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 0);
    FakeStore fake(memory);
    // Memory has already moved on, as after a disk DMA write.
    fake.memory = fake.file.data();
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), fake.store());
    memory[6 * kSector] = 9;
    CHECK(image.save(6));
    CHECK_EQ(fake.file[6 * kSector], 9u);
    CHECK(!image.save(kFloppy));
}

void a_volume_is_written_through_to_the_file() {
    std::vector<u8> memory(usize{kFloppy} * kSector, 0);
    BlockSource blank{&memory,
                      [](void* ctx, u32 block, u8* out) {
                          const auto& bytes = *static_cast<std::vector<u8>*>(ctx);
                          std::memcpy(out, bytes.data() + usize{block} * kSector, kSector);
                          return true;
                      },
                      [](void* ctx, u32 block, const u8* data) {
                          auto& bytes = *static_cast<std::vector<u8>*>(ctx);
                          std::memcpy(bytes.data() + usize{block} * kSector, data, kSector);
                          return true;
                      }};
    CHECK_EQ(adf_format(blank, 0, kFloppy, 2, 0, "Saved", kDay), FsError::Ok);

    FakeStore fake(memory);
    FloppyImage image;
    image.attach(memory.data(), static_cast<u32>(memory.size()), fake.store());
    AdfVolume volume{};
    CHECK_EQ(adf_mount_floppy(image.block_source(), image.sectors(), volume), FsError::Ok);
    DirEntry file{};
    CHECK_EQ(adf_create_file(volume, volume.root_block, "note", kDay, file), FsError::Ok);
    u32 written = 0;
    const u8 text[] = "hello";
    CHECK_EQ(adf_write(volume, file.header_block, 0, text, sizeof text, kDay, written),
             FsError::Ok);

    CHECK(fake.file == memory);
    AdfVolume saved{};
    CHECK_EQ(adf_mount(fake.file.data(), fake.file.size(), saved), FsError::Ok);
    DirEntry found{};
    CHECK_EQ(adf_find(saved, "note", found), FsError::Ok);
    CHECK_EQ(found.size, static_cast<u32>(sizeof text));
}

}

int main() {
    writes_reach_the_file_then_memory_in_order();
    a_refused_write_protects_the_image();
    without_a_store_it_is_read_only();
    without_its_store_it_saves_no_more();
    save_writes_what_memory_holds();
    a_volume_is_written_through_to_the_file();
    return check::finish("test_floppy_image");
}
