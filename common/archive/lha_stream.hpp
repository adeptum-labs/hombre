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
#include "archive_arena.hpp"
#include "archive_item.hpp"
#include "lhasa_api.hpp"

namespace hombre {

enum class LhaStatus : u8 { Ok, Unsupported, NoMemory, Damaged, Gone, SourceError };

struct LhaCheckpoint {
    u64 consumed = 0;
    u32 position = 0;
    u16 crc = 0;
};

class LhaStream {
public:
    static constexpr u32 kInputChunk = 4096;

    explicit LhaStream(ArchiveArena& arena);
    ~LhaStream();
    LhaStream(const LhaStream&) = delete;
    LhaStream& operator=(const LhaStream&) = delete;

    // Starts at output position 0. Unsupported: method unknown to lhasa.
    // NoMemory: arena refused the decoder block or the input chunk.
    LhaStatus open(ArchiveStream& stream);
    // Continues from a saved state. Closes any decoder this object holds.
    LhaStatus open_at(ArchiveStream& stream, const LhaCheckpoint& at, const void* image);
    void close();
    // Every read sets status(). Fewer than n bytes only at the stream end or on failure.
    u32 read(u8* dst, u32 n);
    LhaStatus status() const;
    u32 position() const;
    u16 crc() const;
    bool finished() const;
    u32 decoder_bytes() const;
    // 0 for stored methods: there is no image to save.
    u32 checkpoint_bytes() const;
    LhaCheckpoint checkpoint() const;
    void save_image(void* dst) const;
    static bool supported(const char method[6]);

private:
    void reset(ArchiveStream& stream);
    _LHADecoder* new_decoder(ArchiveStream& stream, const _LHADecoderType* dtype);
    u32 read_stored(u8* dst, u32 n);

    ArchiveArena& arena_;
    ArchiveStream* stream_ = nullptr;
    LhaCursor cursor_;  // the decoder's input; this object's own, never the stream's
    _LHADecoder* decoder_ = nullptr;
    u32 position_ = 0;
    u16 crc_ = 0;
    LhaStatus status_ = LhaStatus::Ok;
    bool stored_ = false;
};

}
