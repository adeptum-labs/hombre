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

#include "types.hpp"

namespace hombre {

// Returns a pointer to `bytes` of physical memory at `phys`, or nullptr when
// there is none. The ACPI tables are named by physical address, so the caller
// says how it reaches them: through the direct map in the kernel, through a
// byte buffer in a test.
using AcpiRead = const u8* (*)(u64 phys, u32 bytes);

struct AcpiProcessor {
    u32 apic_id = 0;
    u32 flags = 0;
    u32 uid = 0;
};

struct AcpiProcessorList {
    static constexpr u32 kMax = 64;

    // The processors enabled or online capable, each APIC id once.
    AcpiProcessor processors[kMax]{};
    u32 count = 0;
    // Every processor entry with an APIC id, and how many of those the
    // firmware reports enabled.
    u32 total = 0;
    u32 enabled = 0;

    void add(const AcpiProcessor& processor) {
        if (count < kMax && !contains(processor.apic_id)) {
            processors[count++] = processor;
        }
    }

    bool contains(u32 apic_id) const {
        for (u32 i = 0; i < count; ++i) {
            if (processors[i].apic_id == apic_id) {
                return true;
            }
        }
        return false;
    }
};

namespace acpi_detail {

// Every table starts with the same 36 byte header: signature, length,
// revision and checksum.
inline constexpr u32 kSdtHeaderBytes = 36;
inline constexpr u32 kRsdpBytes = 20;
inline constexpr u32 kRsdpExtendedBytes = 36;
// The MADT keeps the local APIC address and its flags between its header and
// its entries.
inline constexpr u32 kMadtEntries = kSdtHeaderBytes + 8;
// Far above any real table of interest, so a malformed length cannot make a
// walk read its way far past the table.
inline constexpr u32 kMaxTableBytes = 64 * 1024;

inline constexpr u32 kEntryHeaderBytes = 2;
inline constexpr u32 kLocalApicType = 0;
inline constexpr u32 kX2ApicType = 9;
inline constexpr u32 kEnabled = 1;
inline constexpr u32 kOnlineCapable = 2;
// The APIC id a processor entry uses for a processor that has no local APIC.
inline constexpr u32 kLocalApicAbsent = 0xFF;
inline constexpr u32 kX2ApicAbsent = 0xFFFFFFFF;
// A type 0 entry holds the processor id, the APIC id and the flags; a type 9
// entry holds two reserved bytes, the x2APIC id, the flags and the processor
// uid.
inline constexpr u32 kLocalApicBytes = 8;
inline constexpr u32 kX2ApicBytes = 12;
inline constexpr u32 kX2ApicUidBytes = 16;

inline u32 load_u32(const u8* bytes) {
    return static_cast<u32>(bytes[0]) | static_cast<u32>(bytes[1]) << 8 |
           static_cast<u32>(bytes[2]) << 16 | static_cast<u32>(bytes[3]) << 24;
}

inline u64 load_u64(const u8* bytes) {
    return static_cast<u64>(load_u32(bytes)) | static_cast<u64>(load_u32(bytes + 4)) << 32;
}

inline bool signature_is(const u8* bytes, const char* signature, u32 length) {
    for (u32 i = 0; i < length; ++i) {
        if (bytes[i] != static_cast<u8>(signature[i])) {
            return false;
        }
    }
    return true;
}

inline bool checksum_holds(const u8* bytes, u32 length) {
    u8 sum = 0;
    for (u32 i = 0; i < length; ++i) {
        sum = static_cast<u8>(sum + bytes[i]);
    }
    return sum == 0;
}

// The table at `phys` when its header names it `signature` and its length
// and checksum hold, or nullptr.
inline const u8* find_table(u64 phys, AcpiRead read, const char* signature) {
    const u8* header = read(phys, kSdtHeaderBytes);
    if (header == nullptr || !signature_is(header, signature, 4)) {
        return nullptr;
    }
    const u32 length = load_u32(header + 4);
    if (length < kSdtHeaderBytes || length > kMaxTableBytes) {
        return nullptr;
    }
    const u8* table = read(phys, length);
    return table != nullptr && checksum_holds(table, length) ? table : nullptr;
}

// The root tables the RSDP names: the RSDT, and from revision 2 on the
// XSDT, 0 where there is none. An RSDP of revision 2 or later whose
// extended part fails its length or checksum still names its RSDT, which
// its first 20 bytes hold under their own checksum.
struct Root {
    u64 rsdt = 0;
    u64 xsdt = 0;
};

inline bool read_root(u64 rsdp_phys, AcpiRead read, Root& root) {
    const u8* rsdp = read(rsdp_phys, kRsdpBytes);
    if (rsdp == nullptr || !signature_is(rsdp, "RSD PTR ", 8) ||
        !checksum_holds(rsdp, kRsdpBytes)) {
        return false;
    }
    root = Root{load_u32(rsdp + 16), 0};
    if (rsdp[15] >= 2) {
        const u8* extended = read(rsdp_phys, kRsdpExtendedBytes);
        const u32 length = extended != nullptr ? load_u32(extended + 20) : 0;
        if (length >= kRsdpExtendedBytes && length <= kMaxTableBytes) {
            const u8* whole = read(rsdp_phys, length);
            if (whole != nullptr && checksum_holds(whole, length)) {
                root.xsdt = load_u64(whole + 24);
            }
        }
    }
    return root.rsdt != 0 || root.xsdt != 0;
}

// The table with `signature` that the root table at `phys` lists, or nullptr.
inline const u8* find_listed(u64 phys, bool extended, AcpiRead read, const char* signature) {
    const u32 entry_bytes = extended ? 8 : 4;
    const u8* table = find_table(phys, read, extended ? "XSDT" : "RSDT");
    if (table == nullptr) {
        return nullptr;
    }
    const u32 length = load_u32(table + 4);
    for (u32 offset = kSdtHeaderBytes; offset + entry_bytes <= length; offset += entry_bytes) {
        const u64 entry = extended ? load_u64(table + offset) : load_u32(table + offset);
        const u8* found = entry != 0 ? find_table(entry, read, signature) : nullptr;
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

// The MADT the root table at `phys` lists, or nullptr.
inline const u8* find_madt(u64 phys, bool extended, AcpiRead read) {
    return find_listed(phys, extended, read, "APIC");
}

inline void note_processor(const AcpiProcessor& processor, AcpiProcessorList& list) {
    ++list.total;
    if ((processor.flags & kEnabled) != 0) {
        ++list.enabled;
    }
    if ((processor.flags & (kEnabled | kOnlineCapable)) != 0) {
        list.add(processor);
    }
}

// The entries end where the table's length does, and at the first entry that
// cannot be read whole: what was listed before it stands.
inline void add_processors(const u8* madt, AcpiProcessorList& list) {
    const u32 length = load_u32(madt + 4);
    for (u32 offset = kMadtEntries; offset + kEntryHeaderBytes <= length;) {
        const u32 type = madt[offset];
        const u32 entry_bytes = madt[offset + 1];
        if (entry_bytes < kEntryHeaderBytes || offset + entry_bytes > length) {
            return;
        }
        if (type == kLocalApicType && entry_bytes >= kLocalApicBytes) {
            const u32 apic_id = madt[offset + 3];
            if (apic_id != kLocalApicAbsent) {
                note_processor(
                    AcpiProcessor{apic_id, load_u32(madt + offset + 4), madt[offset + 2]}, list);
            }
        } else if (type == kX2ApicType && entry_bytes >= kX2ApicBytes) {
            const u32 apic_id = load_u32(madt + offset + 4);
            if (apic_id != kX2ApicAbsent) {
                const u32 uid =
                    entry_bytes >= kX2ApicUidBytes ? load_u32(madt + offset + 12) : 0;
                note_processor(AcpiProcessor{apic_id, load_u32(madt + offset + 8), uid}, list);
            }
        }
        offset += entry_bytes;
    }
}

}

// True when the firmware has enabled the processor; one that is only online
// capable has to be enabled by the OS.
inline bool acpi_processor_enabled(const AcpiProcessor& processor) {
    return (processor.flags & acpi_detail::kEnabled) != 0;
}

// The processors the firmware's MADT lists as enabled or online capable, in
// table order and each APIC id once, read through the XSDT or, without a
// usable one, the RSDT. Empty when there is no RSDP, or the tables fail
// their lengths or checksums. The list also counts every processor
// entry with an APIC id, and the enabled ones among them.
inline AcpiProcessorList acpi_read_processors(u64 rsdp_phys, AcpiRead read) {
    AcpiProcessorList list{};
    acpi_detail::Root root{};
    if (rsdp_phys == 0 || read == nullptr || !acpi_detail::read_root(rsdp_phys, read, root)) {
        return list;
    }
    // The XSDT first; the RSDT when there is none, or it or its MADT is
    // broken, as on boards that only half fill in ACPI 2.0.
    const u8* madt = root.xsdt != 0 ? acpi_detail::find_madt(root.xsdt, true, read) : nullptr;
    if (madt == nullptr && root.rsdt != 0) {
        madt = acpi_detail::find_madt(root.rsdt, false, read);
    }
    if (madt != nullptr) {
        acpi_detail::add_processors(madt, list);
    }
    return list;
}

// The table of that signature that the RSDP leads to, null if there is none.
inline const u8* acpi_find_table(u64 rsdp_phys, AcpiRead read, const char* signature) {
    acpi_detail::Root root{};
    if (rsdp_phys == 0 || read == nullptr || !acpi_detail::read_root(rsdp_phys, read, root)) {
        return nullptr;
    }
    const u8* table = root.xsdt != 0
                          ? acpi_detail::find_listed(root.xsdt, true, read, signature)
                          : nullptr;
    if (table == nullptr && root.rsdt != 0) {
        table = acpi_detail::find_listed(root.rsdt, false, read, signature);
    }
    return table;
}

}
