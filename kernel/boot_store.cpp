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

#include "boot_store.hpp"

#include <new>

#include "../common/block_cache.hpp"
#include "../common/crypto/wipe.hpp"
#include "../common/devlink/link_settings.hpp"
#include "../common/fat_volumes.hpp"
#include "../common/fat_writer.hpp"
#include "../common/kernel_slot_writer.hpp"
#include "../common/serial.hpp"
#include "boot_log.hpp"
#include "hard_disks.hpp"
#include "rtc.hpp"
#include "usb_volumes.hpp"

namespace hombre {

namespace {

constexpr u64 kPageBytes = 4096;
constexpr char kLogName[] = "HOMBRE.LOG";
constexpr u32 kLogBytes = 65536;
constexpr char kLogEnd[] = "\n-- end --\n";
// Settings whose old value no slot may keep once a save drops it. The dev
// link's come from the code that writes them.
constexpr u32 kSecretKeyCount = 1 + devlink::kSensitiveSettingCount;
struct SecretKeys {
    const char* names[kSecretKeyCount];
};
constexpr SecretKeys kSecretKeys = [] {
    SecretKeys keys{};
    keys.names[0] = "wifi.psk";
    for (u32 i = 0; i < devlink::kSensitiveSettingCount; ++i) {
        keys.names[1 + i] = devlink::kSensitiveSettings[i];
    }
    return keys;
}();

// What a save works with, in pages of its own: too big for a stack and of no
// use on a machine without a boot volume.
struct Buffers {
    u8 file[settings::kFileBytes];
    u8 slot[settings::kSlotBytes];
    settings::Text stored;
    FatWriter writer;
    char log[kLogBytes];
    kernel_slot::SlotWriter kernel_slot;
};

constinit BootVolume boot_volume{};
// What the log lines call the boot volume's disk.
constinit const char* medium = "the boot stick";
constinit bool on_hard_disk = false;
constinit Fat32Reader reader{};
constinit Buffers* buffers = nullptr;
// The boot volume was found, whether or not it can be written.
constinit bool volume_found = false;
constinit BootStoreState state = BootStoreState::Memory;
constinit u32 failures = 0;
// HOMBRE.KRN was written or cleared since this kernel started.
constinit bool slot_changed = false;
// The serial of the volume booted from: the one HOMBRE.KRN is written to.
constinit u32 boot_serial = 0;

void memory_only(const char* reason, const char* more = "") {
    serial::write("settings: kept in memory only: ");
    serial::write(reason);
    serial::write(more);
    serial::write("\n");
}

void log_sequence(const char* text, u32 sequence) {
    serial::write(text);
    serial::write(medium);
    serial::write(", sequence ");
    serial::write_dec(sequence);
    serial::write("\n");
}

bool save_failed(const char* reason, const char* more = "") {
    __atomic_store_n(&failures, failures + 1, __ATOMIC_RELAXED);
    serial::write("settings: saving failed: ");
    serial::write(reason);
    serial::write(more);
    serial::write("\n");
    return false;
}

bool unreadable() {
    return save_failed(medium, " cannot be read");
}

bool log_failed() {
    serial::write("log: saving to ");
    serial::write(medium);
    serial::write(" failed\n");
    return false;
}

// The buffers that held settings text, the keys among it, are wiped once
// a read or a save is done with them.
class WipeSettingsBuffers {
public:
    WipeSettingsBuffers() = default;
    WipeSettingsBuffers(const WipeSettingsBuffers&) = delete;
    WipeSettingsBuffers& operator=(const WipeSettingsBuffers&) = delete;
    ~WipeSettingsBuffers() {
        if (buffers == nullptr) {
            return;
        }
        crypto::secure_zero(buffers->file, sizeof buffers->file);
        crypto::secure_zero(buffers->slot, sizeof buffers->slot);
        crypto::secure_zero(&buffers->stored, sizeof buffers->stored);
    }
};

bool mount() {
    return fat_volume_mount(reader, boot_volume.window, boot_volume.volume) == Fat32Error::Ok;
}

// The directory entry's date and time; both 0 without a clock.
void fat_now(u16& date, u16& time) {
    date = 0;
    time = 0;
    CivilTime now{};
    if (!rtc_read(now) || now.year < 1980) {
        return;
    }
    date = static_cast<u16>((now.year - 1980) << 9 | now.month << 5 | now.day);
    time = static_cast<u16>(now.hour << 11 | now.minute << 5 | now.second / 2);
}

}

BootStoreState boot_store_open(const BootInfo& info, PhysAllocator& pages, settings::Text& text) {
    if ((info.boot_volume_flags & kBootVolumeSerialKnown) == 0) {
        memory_only("the loader did not name the boot volume");
        return state;
    }
    // Every stick and hard disk is looked at, so that a stick Hombre was
    // installed from, still plugged in beside the hard disk it went to,
    // makes two and neither is written.
    BootVolume stick{};
    HardBootVolume hard{};
    const u32 on_sticks = usb_volumes_with_serial(info.boot_volume_serial, stick);
    const u32 on_hard_disks = hard_disks_with_serial(info.boot_volume_serial, hard);
    const u32 matches = on_sticks + on_hard_disks;
    if (matches == 0) {
        memory_only("no disk holds the boot volume");
        return state;
    }
    if (matches > 1) {
        memory_only("two volumes carry the boot volume's serial");
        return state;
    }
    volume_found = true;
    boot_serial = info.boot_volume_serial;
    if (on_sticks == 1) {
        boot_volume = stick;
    } else {
        boot_volume = hard.boot;
        medium = "the boot disk";
        on_hard_disk = true;
        serial::write("settings: the boot volume is on hd");
        serial::write_dec(hard.disk);
        serial::write("\n");
        if (!hard.read_only && hard.fit != FatVolumeFit::Ok) {
            memory_only("the boot disk is not safe to write: ", to_string(hard.fit));
            return state;
        }
    }
    if (boot_volume.window.write == nullptr) {
        memory_only(medium, " cannot be written");
        return state;
    }
    const u64 phys = pages.alloc_pages((sizeof(Buffers) + kPageBytes - 1) / kPageBytes);
    if (phys == 0) {
        memory_only("no memory");
        return state;
    }
    // Zeroed where it lies, then built without an initializer: GCC gave
    // `Buffers{}` a stack slot as large as the object, 100 KiB, which took
    // the boot stack below its 64 KiB and into the firmware's memory.
    auto* const place = pages.to_ptr(phys);
    __builtin_memset(place, 0, sizeof(Buffers));
    buffers = new (place) Buffers;
    const WipeSettingsBuffers wipe;

    Fat32File file;
    const Fat32Error found =
        mount() ? reader.find_in_root(settings::kFileName, file) : Fat32Error::ReadFailed;
    if (found != Fat32Error::Ok && found != Fat32Error::NotFound) {
        memory_only(medium, " cannot be read");
        return state;
    }
    if (found == Fat32Error::Ok) {
        if (!settings::file_size_ok(file.size)) {
            memory_only("HOMBRE.CFG is not 16384 bytes");
            return state;
        }
        if (reader.read_file(file, buffers->file, settings::kFileBytes) != Fat32Error::Ok) {
            memory_only(medium, " cannot be read");
            return state;
        }
        const settings::Choice choice = settings::choose(buffers->file, buffers->stored);
        if (choice.found) {
            text = buffers->stored;
            log_sequence("settings: read from ", choice.sequence);
            __atomic_store_n(&state, BootStoreState::Volume, __ATOMIC_RELAXED);
            return state;
        }
    }
    serial::write("settings: none on ");
    serial::write(medium);
    serial::write(" yet\n");
    __atomic_store_n(&state, BootStoreState::Volume, __ATOMIC_RELAXED);
    return state;
}

bool boot_store_save(const settings::Text& text) {
    if (state != BootStoreState::Volume) {
        return false;
    }
    if (!mount()) {
        return unreadable();
    }
    const WipeSettingsBuffers wipe;
    Fat32File file;
    const Fat32Error found = reader.find_in_root(settings::kFileName, file);
    if (found == Fat32Error::NotFound) {
        u16 date = 0;
        u16 time = 0;
        fat_now(date, time);
        const FatWriteError error = buffers->writer.create_file(
            reader, settings::kFileName, settings::kFileBytes, date, time, file);
        if (error != FatWriteError::Ok) {
            return save_failed(to_string(error));
        }
    } else if (found != Fat32Error::Ok) {
        return unreadable();
    }
    if (!settings::file_size_ok(file.size)) {
        return save_failed("HOMBRE.CFG is not 16384 bytes");
    }
    if (reader.read_file(file, buffers->file, settings::kFileBytes) != Fat32Error::Ok) {
        return unreadable();
    }
    const settings::Choice choice = settings::choose(buffers->file, buffers->stored);
    const settings::SavePlan plan =
        settings::plan_save(choice, buffers->stored, text, kSecretKeys.names, kSecretKeyCount);
    for (u32 i = 0; i < plan.count; ++i) {
        if (!settings::encode_slot(text, plan.sequence[i], buffers->slot)) {
            return save_failed("the settings are too long");
        }
        const FatWriteError error =
            buffers->writer.write(reader, file, plan.slot[i] * settings::kSlotBytes,
                                  buffers->slot, settings::kSlotBytes);
        if (error != FatWriteError::Ok) {
            return save_failed(to_string(error));
        }
        if (!boot_volume.cache->flush()) {
            return save_failed("disk flush failed");
        }
    }
    log_sequence("settings: saved to ", plan.sequence[plan.count - 1]);
    return true;
}

bool boot_store_read_file(const char* path, PhysAllocator& pages, u64 max_bytes, u64& phys,
                          u32& bytes) {
    constexpr u64 kFourGiB = 1ull << 32;
    if (!volume_found || !mount()) {
        return false;
    }
    Fat32File file;
    if (reader.find_path(path, file) != Fat32Error::Ok || (file.attributes & 0x10) != 0 ||
        file.size == 0 || file.size > max_bytes) {
        return false;
    }
    const u64 count = (static_cast<u64>(file.size) + kPageBytes - 1) / kPageBytes;
    const u64 at = pages.alloc_pages(count);
    if (at == 0) {
        return false;
    }
    if (at + count * kPageBytes > kFourGiB ||
        reader.read_file(file, pages.to_ptr(at), static_cast<u32>(count * kPageBytes)) !=
            Fat32Error::Ok) {
        pages.free_pages(at, count);
        return false;
    }
    phys = at;
    bytes = file.size;
    return true;
}

bool boot_store_save_log() {
    if (state != BootStoreState::Volume || !mount()) {
        return log_failed();
    }
    Fat32File file;
    const Fat32Error found = reader.find_in_root(kLogName, file);
    if (found == Fat32Error::NotFound) {
        u16 date = 0;
        u16 time = 0;
        fat_now(date, time);
        if (buffers->writer.create_file(reader, kLogName, kLogBytes, date, time, file) !=
            FatWriteError::Ok) {
            return log_failed();
        }
    } else if (found != Fat32Error::Ok) {
        return log_failed();
    }
    if (file.size != kLogBytes) {
        return log_failed();
    }
    constexpr u32 kEndBytes = sizeof kLogEnd - 1;
    constexpr u32 kTextBytes = kLogBytes - kEndBytes;
    char* const text = buffers->log;
    const u32 length = boot_log::copy_newest(text, kTextBytes);
    for (u32 i = length; i < kTextBytes; ++i) {
        text[i] = ' ';
    }
    for (u32 i = 0; i < kEndBytes; ++i) {
        text[kTextBytes + i] = kLogEnd[i];
    }
    if (buffers->writer.write(reader, file, 0, reinterpret_cast<const u8*>(text), kLogBytes) !=
            FatWriteError::Ok ||
        !boot_volume.cache->flush()) {
        return log_failed();
    }
    serial::write("log: saved to ");
    serial::write(medium);
    serial::write(", ");
    serial::write_dec(length);
    serial::write(" bytes\n");
    return true;
}

namespace {

const char* mount_for_slot(void*) {
    if (state != BootStoreState::Volume) {
        return "the boot volume cannot be written";
    }
    u32 serial = 0;
    if (!mount() || !reader.volume_serial(serial)) {
        return "the boot volume cannot be read";
    }
    if (serial != boot_serial) {
        return "the boot volume is not the one booted from";
    }
    return nullptr;
}

bool flush_for_slot(void*) {
    return boot_volume.cache->flush();
}

void forget_for_slot(void*) {
    boot_volume.cache->forget();
}

kernel_slot::SlotVolume slot_volume() {
    kernel_slot::SlotVolume volume;
    volume.mount = &mount_for_slot;
    volume.flush = &flush_for_slot;
    volume.forget = &forget_for_slot;
    fat_now(volume.date, volume.time);
    volume.no_room = on_hard_disk ? "no room on the boot disk for HOMBRE.KRN (12.5 MiB)"
                                  : "no room on the stick for HOMBRE.KRN (12.5 MiB)";
    return volume;
}

}

SlotWrite boot_store_write_slot(const u8* elf, u32 bytes, u32 crc, const char*& error) {
    if (buffers == nullptr || state != BootStoreState::Volume) {
        error = "the boot volume cannot be written";
        return SlotWrite::Failed;
    }
    const SlotWrite result =
        buffers->kernel_slot.write(reader, buffers->writer, slot_volume(), elf, bytes, crc, error);
    if (result == SlotWrite::Done) {
        __atomic_store_n(&slot_changed, true, __ATOMIC_RELAXED);
    }
    return result;
}

bool boot_store_clear_slot(const char*& error) {
    if (buffers == nullptr || state != BootStoreState::Volume) {
        error = "the boot volume cannot be written";
        return false;
    }
    const bool cleared =
        buffers->kernel_slot.clear(reader, buffers->writer, slot_volume(), error);
    if (cleared) {
        __atomic_store_n(&slot_changed, true, __ATOMIC_RELAXED);
    }
    return cleared;
}

bool boot_store_slot_changed() {
    return __atomic_load_n(&slot_changed, __ATOMIC_RELAXED);
}

BootStoreState boot_store_state() {
    return __atomic_load_n(&state, __ATOMIC_RELAXED);
}

u32 boot_store_failures() {
    return __atomic_load_n(&failures, __ATOMIC_RELAXED);
}

}
