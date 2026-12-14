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


#pragma once

#include "fat_volumes.hpp"
#include "types.hpp"

// The table behind the USB0:, USB1: ... volumes of the monitor's browser,
// and the guard that keeps a reader off a stick that went away. Pure logic,
// so that the numbering and the guard can be tested on the host.

namespace hombre {

inline constexpr u32 kMaxUsbSticks = 4;
inline constexpr u32 kMaxUsbVolumes = 8;

// A stick as its readers see it. The generation changes whenever the stick
// slot is taken or let go, so a reader that mounted a volume of one stick
// never reads the next stick that takes the same slot.
struct UsbStickState {
    bool present = false;
    u32 generation = 0;
};

// The volumes, each with the number of its USBn: name. A volume added takes
// the lowest number no other volume holds, so the volumes found at boot are
// USB0:, USB1: and on in the order they are added, and a number that an
// unplugged stick gave up is taken again by the next volume added.
class UsbVolumeTable {
public:
    struct Entry {
        bool used = false;
        u32 stick = 0;
        u32 number = 0;
        FatVolume volume{};
    };

    // Adds a volume of the stick; false when the table is full.
    bool add(u32 stick, const FatVolume& volume, u32& number) {
        Entry* free = nullptr;
        for (Entry& entry : entries_) {
            if (!entry.used) {
                free = &entry;
                break;
            }
        }
        if (free == nullptr) {
            return false;
        }
        number = lowest_free_number();
        *free = Entry{true, stick, number, volume};
        return true;
    }

    // Drops every volume of the stick and stores their numbers in `numbers`,
    // which has room for kMaxUsbVolumes, in ascending order. Returns how many
    // were dropped.
    u32 remove_stick(u32 stick, u32* numbers) {
        u32 count = 0;
        for (u32 n = 0; n < kMaxUsbVolumes; ++n) {
            Entry* entry = find_number(n);
            if (entry != nullptr && entry->stick == stick) {
                numbers[count++] = n;
                *entry = Entry{};
            }
        }
        return count;
    }

    u32 count() const {
        u32 count = 0;
        for (const Entry& entry : entries_) {
            count += entry.used ? 1u : 0u;
        }
        return count;
    }

    // The i-th volume in the order of the numbers, or null past the last.
    const Entry* nth(u32 i) const {
        for (u32 n = 0; n < kMaxUsbVolumes; ++n) {
            const Entry* entry = find(n);
            if (entry != nullptr) {
                if (i == 0) {
                    return entry;
                }
                --i;
            }
        }
        return nullptr;
    }

    const Entry* find(u32 number) const {
        for (const Entry& entry : entries_) {
            if (entry.used && entry.number == number) {
                return &entry;
            }
        }
        return nullptr;
    }

    void clear() {
        for (Entry& entry : entries_) {
            entry = Entry{};
        }
    }

private:
    Entry* find_number(u32 number) {
        return const_cast<Entry*>(static_cast<const UsbVolumeTable*>(this)->find(number));
    }

    // At most kMaxUsbVolumes - 1 numbers are in use when this is asked, so
    // one below kMaxUsbVolumes is free.
    u32 lowest_free_number() const {
        u32 number = 0;
        while (number < kMaxUsbVolumes && find(number) != nullptr) {
            ++number;
        }
        return number;
    }

    Entry entries_[kMaxUsbVolumes]{};
};

// A volume mounted for one reader: the stick's window as it was at the
// mount, behind a check that the stick is still the one mounted. Once it is
// gone, or its slot holds another stick, every read fails, which the reader
// reports as an I/O error. It must outlive the reader's use of the volume.
struct UsbVolumeMount {
    FatDiskWindow guarded{};
    FatDiskWindow stick{};
    const UsbStickState* state = nullptr;
    u32 generation = 0;

    bool valid() const {
        return state != nullptr && state->present && state->generation == generation;
    }
};

inline bool usb_volume_mount_read(void* ctx, u64 sector, u8* out) {
    const UsbVolumeMount& mount = *static_cast<const UsbVolumeMount*>(ctx);
    if (!mount.valid() || mount.stick.read == nullptr) {
        return false;
    }
    return mount.stick.read(mount.stick.ctx, sector, out);
}

// Writes a 512-byte sector of the stick the mount was made on; false once
// that stick is gone, or another took its slot.
inline bool usb_volume_mount_write(const UsbVolumeMount& mount, u64 sector, const u8* data) {
    return mount.valid() && mount.stick.write != nullptr &&
           mount.stick.write(mount.stick.ctx, sector, data);
}

// Points the mount at a stick's window and mounts the volume with reader.
inline Fat32Error usb_volume_mount_on(UsbVolumeMount& mount, const FatDiskWindow& stick,
                                      const UsbStickState& state, const FatVolume& volume,
                                      Fat32Reader& reader) {
    mount.stick = stick;
    mount.state = &state;
    mount.generation = state.generation;
    mount.guarded = FatDiskWindow{&usb_volume_mount_read, &mount, stick.sectors, stick.lba_bytes};
    if (!mount.valid()) {
        return Fat32Error::NotFound;
    }
    return fat_volume_mount(reader, mount.guarded, volume);
}

}
