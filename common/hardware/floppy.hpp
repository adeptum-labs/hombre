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

#include "../types.hpp"

// The Amiga's floppy drives as the disk hardware sees them: four drives on
// the CIA-B control lines, each an ADF image, with the tracks synthesized in
// the AmigaDOS MFM format for Paula's disk DMA, and the sectors a program
// writes decoded back into an image that may be written. A disk turns
// five times a second, and each track starts where the index pulse comes.

namespace hombre {

inline constexpr u32 kFloppySectorBytes = 512;
inline constexpr u32 kFloppyEncodedSectorBytes = 1088;
inline constexpr u32 kFloppyTrackBytes = 12668;
inline constexpr u32 kFloppyHighTrackBytes = 25336;
inline constexpr u32 kFloppyMaxTrackBytes = kFloppyHighTrackBytes;
inline constexpr u32 kFloppyMaxSectors = 22;
inline constexpr u32 kFloppyTracks = 160;
inline constexpr u32 kFloppyCylinders = 80;
inline constexpr u32 kFloppyRevolutionsPerSecond = 5;
// How many times faster than a real drive a turbo one turns the disk: the
// words pass the head, the index comes round and DSKBLK follows this much
// sooner, all by the length of one revolution.
inline constexpr u32 kFloppyTurboFactor = 6;

// The E clock counts one revolution of a disk takes, at eclock_hz counts a
// second.
inline constexpr u64 floppy_revolution_clocks(u64 eclock_hz, bool turbo) {
    return eclock_hz / kFloppyRevolutionsPerSecond / (turbo ? kFloppyTurboFactor : 1);
}

// Told of the sectors disk DMA stored in a drive's image, a bit of mask each.
using FloppyWritten = void (*)(void* ctx, u32 drive, u32 track, u32 mask);

// Fills out with the MFM byte stream of track of an ADF image: the standard
// AmigaDOS sectors and the gap that follows them. Returns the bytes written,
// 0 when the image is too small or out is too short.
u32 floppy_mfm_track(const u8* image, u32 bytes, u32 track, u8* out, u32 capacity);

// Puts the AmigaDOS sectors of track in an MFM stream a program wrote into
// their places in the image, and returns the mask of the sectors stored. A
// sector whose header or data checksum fails, or that names another track,
// is left out.
u32 floppy_mfm_decode(const u8* mfm, u32 bytes, u32 track, u8* image, u32 image_bytes);

class FloppyDrives {
public:
    static constexpr u32 kDrives = 4;

    void reset();
    // The ADF image in a drive, write-protected, null for none. Taking a disk
    // out, or putting another in, latches the drive's change signal; the head
    // and the motor stay as they were.
    void set_image(u32 drive, const u8* image, u32 bytes);
    // Lets the image in a drive be written, through image, its own memory;
    // null protects it again.
    void set_writable(u32 drive, u8* image);
    void set_written_hook(FloppyWritten hook, void* ctx);
    // Stores the sectors of an MFM stream written to the selected drive, a
    // turning one that may be written, and returns their mask.
    u32 write_track(const u8* mfm, u32 bytes);
    // The image in a drive was written: a track encoded from it is made again.
    void image_written(u32 drive);
    // The control lines of CIA-B port B, as written: /STEP, /DIR, /SIDE,
    // /SEL0 to /SEL3 and /MTR. A select falling while /MTR is low latches
    // the drive's motor on; a direction bit high steps towards track 0.
    void write_prb(u8 value);
    // CIA-A port A's drive inputs, bits 2 to 5, high when inactive: /CHNG,
    // /WPRO, /TK0 and /RDY.
    u8 status() const;
    // Whether the selected drive turns a disk, which then gives its index
    // pulse once a revolution: one is in and its motor is on.
    bool spinning() const;
    // Starts a read of words words of the selected drive's track from turned
    // parts of a revolution of revolution after its index. With word_sync,
    // the words that follow the next word equal to sync are read. ends is
    // set to the count at which the last of them has passed the head, the
    // words before them included. False when no drive with an image is
    // selected, or no sync word is ahead.
    bool begin_read(bool word_sync, u16 sync, u64 turned, u64 revolution, u32 words,
                    u64& ends);
    // The next word of the read, moving the drive's rotational position on.
    bool next_word(u16& out);

private:
    struct Drive {
        const u8* image;
        u8* writable;   // image, when it may be written
        u32 bytes;
        u32 cylinder;
        bool motor;
        // The disk was changed and the head has not stepped since.
        bool changed;
        u32 word_position;
    };

    bool ensure_track(const Drive& drive);
    u16 word_at(u32 position) const;
    // An image may be replaced on another processor while disk DMA reads it:
    // every access to the drives and the track is under this lock, and the
    // replacement waits for a read in hand before the old pages are given
    // back.
    void lock() const;
    void unlock() const;

    // No initialisers: a static instance stays constant initialised, and
    // reset() sets every one before use.
    Drive drives_[kDrives];
    u8 prb_;
    u32 selected_;
    u32 side_;
    u32 reading_;
    u32 track_bytes_;
    u32 cached_track_;
    const u8* cached_image_;
    u32 cached_bytes_;
    mutable u32 lock_;
    FloppyWritten written_;
    void* written_ctx_;
    u8 track_[kFloppyMaxTrackBytes];
};

}
