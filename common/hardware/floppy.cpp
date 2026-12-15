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

#include "floppy.hpp"

namespace hombre {

namespace {

constexpr u32 kMfmMask = 0x55555555;
constexpr u16 kMfmSync = 0x4489;
constexpr u32 kFormatByte = 0xFF;

u32 be32(const u8* bytes) {
    return (u32{bytes[0]} << 24) | (u32{bytes[1]} << 16) | (u32{bytes[2]} << 8) | u32{bytes[3]};
}

// A data-only long, its bits in the odd positions, as 16 pairs of clock and
// data bits. The clock bit is set when the bit before and this one are zero.
void encode_value(u8*& at, u32& previous, u32 value) {
    u32 encoded = 0;
    for (i32 bit = 15; bit >= 0; --bit) {
        const u32 data = (value >> (2 * bit)) & 1;
        const u32 clock = previous == 0 && data == 0 ? 1 : 0;
        encoded = (encoded << 2) | (clock << 1) | data;
        previous = data;
    }
    *at++ = static_cast<u8>(encoded >> 24);
    *at++ = static_cast<u8>(encoded >> 16);
    *at++ = static_cast<u8>(encoded >> 8);
    *at++ = static_cast<u8>(encoded);
}

u32 odd_even(const u8* odd, const u8* even) {
    return ((be32(odd) & kMfmMask) << 1) | (be32(even) & kMfmMask);
}

void put_be32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value >> 24);
    at[1] = static_cast<u8>(value >> 16);
    at[2] = static_cast<u8>(value >> 8);
    at[3] = static_cast<u8>(value);
}

bool is_sync(const u8* at) {
    return at[0] == static_cast<u8>(kMfmSync >> 8) && at[1] == static_cast<u8>(kMfmSync);
}

u32 sectors_per_track(u32 image_bytes) {
    return image_bytes >= kFloppyTracks * kFloppyMaxSectors * kFloppySectorBytes
               ? kFloppyMaxSectors
               : kFloppyMaxSectors / 2;
}

void encode_odd_even(u8*& at, u32& previous, u32 value, u32* checksum) {
    const u32 odd = (value >> 1) & kMfmMask;
    encode_value(at, previous, odd);
    if (checksum != nullptr) {
        *checksum ^= odd;
    }
    const u32 even = value & kMfmMask;
    encode_value(at, previous, even);
    if (checksum != nullptr) {
        *checksum ^= even;
    }
}

}

u32 floppy_mfm_track(const u8* image, u32 bytes, u32 track, u8* out, u32 capacity) {
    if (image == nullptr || out == nullptr || track >= kFloppyTracks) {
        return 0;
    }
    const u32 sectors = sectors_per_track(bytes);
    const u32 track_bytes = sectors == kFloppyMaxSectors ? kFloppyHighTrackBytes : kFloppyTrackBytes;
    if (capacity < track_bytes ||
        bytes < kFloppyTracks * sectors * kFloppySectorBytes) {
        return 0;
    }
    u8* at = out;
    u8* const end = out + track_bytes;
    u32 previous = 0;
    for (u32 sector = 0; sector < sectors; ++sector) {
        const u32 offset = (track * sectors + sector) * kFloppySectorBytes;
        u32 header = 0;
        encode_value(at, previous, 0);
        *at++ = static_cast<u8>(kMfmSync >> 8);
        *at++ = static_cast<u8>(kMfmSync);
        *at++ = static_cast<u8>(kMfmSync >> 8);
        *at++ = static_cast<u8>(kMfmSync);
        previous = 1;
        const u32 info = (kFormatByte << 24) | (track << 16) | (sector << 8) | (sectors - sector);
        encode_odd_even(at, previous, info, &header);
        for (u32 label = 0; label < 4; ++label) {
            encode_odd_even(at, previous, 0, &header);
        }
        encode_odd_even(at, previous, header, nullptr);

        u32 data_sum = 0;
        for (u32 word = 0; word < kFloppySectorBytes / 4; ++word) {
            const u32 data = be32(image + offset + word * 4);
            data_sum ^= (data >> 1) & kMfmMask;
            data_sum ^= data & kMfmMask;
        }
        encode_odd_even(at, previous, data_sum, nullptr);
        for (u32 word = 0; word < kFloppySectorBytes / 4; ++word) {
            encode_value(at, previous, (be32(image + offset + word * 4) >> 1) & kMfmMask);
        }
        for (u32 word = 0; word < kFloppySectorBytes / 4; ++word) {
            encode_value(at, previous, be32(image + offset + word * 4) & kMfmMask);
        }
    }
    while (at + 4 <= end) {
        encode_value(at, previous, 0);
    }
    return track_bytes;
}

u32 floppy_mfm_decode(const u8* mfm, u32 bytes, u32 track, u8* image, u32 image_bytes) {
    const u32 sectors = sectors_per_track(image_bytes);
    if (image == nullptr || track >= kFloppyTracks ||
        image_bytes < kFloppyTracks * sectors * kFloppySectorBytes) {
        return 0;
    }
    // After the sync words: info, label, the two sums, the data's odd bits
    // and then its even ones.
    constexpr u32 kBody = 8 + 32 + 8 + 8 + 2 * kFloppySectorBytes;
    u32 mask = 0;
    u32 at = 0;
    while (at + 2 <= bytes) {
        if (!is_sync(mfm + at)) {
            at += 2;
            continue;
        }
        while (at + 2 <= bytes && is_sync(mfm + at)) {
            at += 2;
        }
        if (at + kBody > bytes) {
            break;
        }
        const u8* s = mfm + at;
        u32 header_sum = 0;
        for (u32 i = 0; i < 40; i += 4) {
            header_sum ^= be32(s + i) & kMfmMask;
        }
        u32 data_sum = 0;
        for (u32 i = 56; i < kBody; i += 4) {
            data_sum ^= be32(s + i) & kMfmMask;
        }
        const u32 info = odd_even(s, s + 4);
        const u32 sector = (info >> 8) & 0xFF;
        if (info >> 24 != kFormatByte || ((info >> 16) & 0xFF) != track || sector >= sectors ||
            header_sum != odd_even(s + 40, s + 44) || data_sum != odd_even(s + 48, s + 52)) {
            continue;  // the next sync is looked for from here
        }
        u8* out = image + (track * sectors + sector) * kFloppySectorBytes;
        for (u32 word = 0; word < kFloppySectorBytes / 4; ++word) {
            put_be32(out + 4 * word, odd_even(s + 56 + 4 * word,
                                              s + 56 + kFloppySectorBytes + 4 * word));
        }
        mask |= 1u << sector;
        at += kBody;
    }
    return mask;
}

void FloppyDrives::lock() const {
    u32 expected = 0;
    while (!__atomic_compare_exchange_n(&lock_, &expected, 1, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
        expected = 0;
    }
}

void FloppyDrives::unlock() const {
    __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
}

void FloppyDrives::reset() {
    for (Drive& drive : drives_) {
        drive = Drive{};
    }
    prb_ = 0xFF;
    selected_ = kDrives;
    side_ = 0;
    reading_ = kDrives;
    track_bytes_ = 0;
    cached_track_ = 0;
    cached_image_ = nullptr;
    cached_bytes_ = 0;
    lock_ = 0;
    written_ = nullptr;
    written_ctx_ = nullptr;
}

void FloppyDrives::set_image(u32 drive, const u8* image, u32 bytes) {
    lock();
    if (drive < kDrives) {
        Drive& d = drives_[drive];
        d.changed = d.changed || d.image != nullptr;
        d.image = image;
        d.writable = nullptr;
        d.bytes = bytes;
        d.word_position = 0;
        track_bytes_ = 0;
        cached_track_ = 0;
        cached_image_ = nullptr;
        cached_bytes_ = 0;
    }
    unlock();
}

void FloppyDrives::image_written(u32 drive) {
    lock();
    if (drive < kDrives && cached_image_ == drives_[drive].image) {
        cached_image_ = nullptr;
    }
    unlock();
}

void FloppyDrives::set_writable(u32 drive, u8* image) {
    lock();
    if (drive < kDrives) {
        drives_[drive].writable = image == drives_[drive].image ? image : nullptr;
    }
    unlock();
}

void FloppyDrives::set_written_hook(FloppyWritten hook, void* ctx) {
    written_ = hook;
    written_ctx_ = ctx;
}

u32 FloppyDrives::write_track(const u8* mfm, u32 bytes) {
    lock();
    const u32 drive = selected_;
    u32 track = 0;
    u32 mask = 0;
    if (drive < kDrives && drives_[drive].writable != nullptr && drives_[drive].motor) {
        const Drive& d = drives_[drive];
        track = d.cylinder * 2 + side_;
        mask = floppy_mfm_decode(mfm, bytes, track, d.writable, d.bytes);
        if (mask != 0) {
            cached_image_ = nullptr;
        }
    }
    unlock();
    if (mask != 0 && written_ != nullptr) {
        written_(written_ctx_, drive, track, mask);
    }
    return mask;
}

void FloppyDrives::write_prb(u8 value) {
    lock();
    const u8 old = prb_;
    prb_ = value;
    side_ = (value & 0x04) == 0 ? 1 : 0;
    for (u32 drive = 0; drive < kDrives; ++drive) {
        const u8 select = static_cast<u8>(0x08u << drive);
        if ((old & select) != 0 && (value & select) == 0) {
            drives_[drive].motor = (value & 0x80) == 0;
        }
    }
    selected_ = kDrives;
    for (u32 drive = 0; drive < kDrives; ++drive) {
        if ((value & (0x08u << drive)) == 0) {
            selected_ = drive;
            break;
        }
    }
    if ((old & 0x01) != 0 && (value & 0x01) == 0 && selected_ < kDrives) {
        Drive& drive = drives_[selected_];
        // A step with a disk in answers the change.
        if (drive.image != nullptr) {
            drive.changed = false;
        }
        if ((value & 0x02) != 0) {
            if (drive.cylinder > 0) {
                --drive.cylinder;
            }
        } else {
            if (drive.cylinder + 1 < kFloppyCylinders) {
                ++drive.cylinder;
            }
        }
    }
    unlock();
}

u8 FloppyDrives::status() const {
    lock();
    u8 levels = 0x3C;
    if (selected_ < kDrives && drives_[selected_].image != nullptr &&
        drives_[selected_].bytes != 0) {
        const Drive& drive = drives_[selected_];
        if (drive.writable == nullptr) {
            levels &= static_cast<u8>(~0x08);  // /WPRO low
        }
        if (drive.cylinder == 0) {
            levels &= static_cast<u8>(~0x10);  // /TK0 low
        }
        if (drive.motor) {
            levels &= static_cast<u8>(~0x20);  // /RDY low
        }
    }
    if (selected_ < kDrives && drives_[selected_].changed) {
        levels &= static_cast<u8>(~0x04);  // /CHNG low
    }
    unlock();
    return levels;
}

bool FloppyDrives::spinning() const {
    lock();
    const bool turns = selected_ < kDrives && drives_[selected_].image != nullptr &&
                       drives_[selected_].bytes != 0 && drives_[selected_].motor;
    unlock();
    return turns;
}

bool FloppyDrives::ensure_track(const Drive& drive) {
    const u32 track = drive.cylinder * 2 + side_;
    if (drive.image == nullptr || drive.bytes == 0 || track >= kFloppyTracks) {
        return false;
    }
    if (cached_image_ == drive.image && cached_bytes_ == drive.bytes &&
        cached_track_ == track && track_bytes_ != 0) {
        return true;
    }
    track_bytes_ =
        floppy_mfm_track(drive.image, drive.bytes, track, track_, static_cast<u32>(sizeof track_));
    cached_image_ = drive.image;
    cached_bytes_ = drive.bytes;
    cached_track_ = track;
    return track_bytes_ != 0;
}

bool FloppyDrives::begin_read(bool word_sync, u16 sync, u64 turned, u64 revolution, u32 words,
                               u64& ends) {
    lock();
    reading_ = kDrives;
    bool ok = selected_ < kDrives && ensure_track(drives_[selected_]);
    if (ok) {
        const u32 track_words = track_bytes_ / 2;
        const u64 into = revolution == 0 ? 0 : turned % revolution;
        const u32 position =
            revolution == 0 ? 0 : static_cast<u32>(into * track_words / revolution);
        // The words that pass the head before the first one read.
        u32 skipped = 0;
        if (word_sync) {
            while (skipped < track_words &&
                   word_at((position + skipped) % track_words) != sync) {
                ++skipped;
            }
            ok = skipped != track_words;
            ++skipped;
        }
        if (ok) {
            // Rounded up: a read started then begins at the word after the
            // last one this one takes.
            const u64 passed = u64{position} + skipped + words;
            ends = turned - into + (passed * revolution + track_words - 1) / track_words;
            drives_[selected_].word_position = (position + skipped) % track_words;
            reading_ = selected_;
        }
    }
    unlock();
    return ok;
}

bool FloppyDrives::next_word(u16& out) {
    lock();
    bool ok = reading_ < kDrives && track_bytes_ != 0;
    if (ok) {
        Drive& drive = drives_[reading_];
        const u32 words = track_bytes_ / 2;
        drive.word_position %= words;
        out = word_at(drive.word_position);
        drive.word_position = (drive.word_position + 1) % words;
    }
    unlock();
    return ok;
}

u16 FloppyDrives::word_at(u32 position) const {
    const u32 at = position * 2;
    return static_cast<u16>((u32{track_[at]} << 8) | u32{track_[at + 1]});
}

}
