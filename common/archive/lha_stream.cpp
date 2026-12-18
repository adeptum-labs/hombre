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

#include "lha_stream.hpp"

// lhasa's bit reader calls back for 1 to 4 bytes at a time, so the cursor
// serves it from a chunk of its own.
extern "C" hombre::usize lha_stream_input(void* buf, hombre::usize len, void* user) {
    hombre::LhaCursor& cursor = *static_cast<hombre::LhaCursor*>(user);
    if (cursor.source == nullptr || cursor.buffer == nullptr ||
        cursor.failure != hombre::ArchiveSource::Status::Ok) {
        return 0;
    }
    hombre::u8* out = static_cast<hombre::u8*>(buf);
    hombre::usize done = 0;
    while (done < len) {
        if (cursor.buffer_pos == cursor.buffer_len) {
            if (cursor.consumed >= cursor.end) {
                break;
            }
            const hombre::u64 remaining = cursor.end - cursor.consumed;
            const hombre::u32 want = remaining < hombre::LhaStream::kInputChunk
                                         ? static_cast<hombre::u32>(remaining)
                                         : hombre::LhaStream::kInputChunk;
            const hombre::ArchiveSource::Status status =
                cursor.source->read(cursor.consumed, cursor.buffer, want);
            if (status != hombre::ArchiveSource::Status::Ok) {
                cursor.failure = status;
                break;
            }
            cursor.buffer_pos = 0;
            cursor.buffer_len = want;
        }
        const hombre::usize available = cursor.buffer_len - cursor.buffer_pos;
        const hombre::usize room = len - done;
        const hombre::usize take = room < available ? room : available;
        __builtin_memcpy(out + done, cursor.buffer + cursor.buffer_pos, take);
        cursor.buffer_pos += static_cast<hombre::u32>(take);
        cursor.consumed += take;
        done += take;
    }
    return done;
}

namespace hombre {

namespace {

bool same_method(const char method[6], const char* name) {
    for (u32 i = 0; i < 6; ++i) {
        if (method[i] != name[i]) {
            return false;
        }
        if (name[i] == '\0') {
            return true;
        }
    }
    return true;
}

bool is_stored(const char method[6]) {
    return same_method(method, "-lh0-") || same_method(method, "-lz4-") ||
           same_method(method, "-pm0-");
}

LhaStatus failure_status(const LhaCursor& cursor) {
    if (cursor.failure == ArchiveSource::Status::Gone ||
        (cursor.source != nullptr && !cursor.source->present())) {
        return LhaStatus::Gone;
    }
    if (cursor.failure == ArchiveSource::Status::Error) {
        return LhaStatus::SourceError;
    }
    return LhaStatus::Damaged;
}

}  // namespace

LhaStream::LhaStream(ArchiveArena& arena) : arena_(arena) {}

LhaStream::~LhaStream() {
    close();
}

void LhaStream::reset(ArchiveStream& stream) {
    stream_ = &stream;
    stored_ = false;
    position_ = 0;
    crc_ = 0;
    status_ = LhaStatus::Ok;
    stream.cursor.buffer = nullptr;
    stream.cursor.buffer_pos = 0;
    stream.cursor.buffer_len = 0;
    stream.cursor.consumed = stream.data_offset;
    stream.cursor.failure = ArchiveSource::Status::Ok;
}

_LHADecoder* LhaStream::new_decoder(ArchiveStream& stream, const _LHADecoderType* dtype) {
    stream.cursor.buffer = static_cast<u8*>(arena_.take(kInputChunk));
    if (stream.cursor.buffer == nullptr) {
        return nullptr;
    }
    ArchiveArena* previous = archive_arena_set_current(&arena_);
    _LHADecoder* decoder =
        lha_decoder_new64(dtype, &lha_stream_input, &stream.cursor, stream.size);
    archive_arena_set_current(previous);
    if (decoder == nullptr) {
        arena_.give(stream.cursor.buffer);
        stream.cursor.buffer = nullptr;
    }
    return decoder;
}

LhaStatus LhaStream::open(ArchiveStream& stream) {
    close();
    reset(stream);
    if (is_stored(stream.method)) {
        stored_ = true;
        return status_;
    }
    const _LHADecoderType* dtype = lha_decoder_for_name(stream.method);
    if (dtype == nullptr) {
        status_ = LhaStatus::Unsupported;
        return status_;
    }
    if (stream.size != 0) {
        decoder_ = new_decoder(stream, dtype);
        if (decoder_ == nullptr) {
            status_ = LhaStatus::NoMemory;
        }
    }
    return status_;
}

LhaStatus LhaStream::open_at(ArchiveStream& stream, const LhaCheckpoint& at, const void* image) {
    close();
    reset(stream);
    if (is_stored(stream.method)) {
        stored_ = true;
        position_ = at.position;
        crc_ = at.crc;
        stream.cursor.consumed = stream.data_offset + at.position;
        return status_;
    }
    const _LHADecoderType* dtype = lha_decoder_for_name(stream.method);
    if (dtype == nullptr) {
        status_ = LhaStatus::Unsupported;
        return status_;
    }
    stream.cursor.consumed = at.consumed;
    if (stream.size != 0) {
        decoder_ = new_decoder(stream, dtype);
        if (decoder_ == nullptr) {
            status_ = LhaStatus::NoMemory;
            return status_;
        }
        archive_lhasa_restore(decoder_, image, archive_lhasa_block_bytes(decoder_));
    }
    position_ = at.position;
    crc_ = decoder_ != nullptr ? lha_decoder_get_crc(decoder_) : at.crc;
    return status_;
}

void LhaStream::close() {
    if (decoder_ != nullptr) {
        crc_ = lha_decoder_get_crc(decoder_);
        ArchiveArena* previous = archive_arena_set_current(&arena_);
        lha_decoder_free(decoder_);
        archive_arena_set_current(previous);
        decoder_ = nullptr;
    }
    if (stream_ != nullptr && stream_->cursor.buffer != nullptr) {
        arena_.give(stream_->cursor.buffer);
        stream_->cursor.buffer = nullptr;
        stream_->cursor.buffer_pos = 0;
        stream_->cursor.buffer_len = 0;
    }
}

u32 LhaStream::read_stored(u8* dst, u32 n) {
    LhaCursor& cursor = stream_->cursor;
    if (cursor.source == nullptr) {
        status_ = LhaStatus::SourceError;
        return 0;
    }
    const ArchiveSource::Status result =
        cursor.source->read(stream_->data_offset + position_, dst, n);
    if (result != ArchiveSource::Status::Ok) {
        status_ = result == ArchiveSource::Status::Gone || !cursor.source->present()
                      ? LhaStatus::Gone
                      : LhaStatus::SourceError;
        return 0;
    }
    lha_crc16_buf(&crc_, dst, n);
    position_ += n;
    cursor.consumed = stream_->data_offset + position_;
    return n;
}

u32 LhaStream::read(u8* dst, u32 n) {
    status_ = LhaStatus::Ok;
    if (stream_ == nullptr || position_ >= stream_->size || n == 0) {
        return 0;
    }
    const u32 remaining = stream_->size - position_;
    if (n > remaining) {
        n = remaining;
    }
    if (stored_) {
        return read_stored(dst, n);
    }
    if (decoder_ == nullptr) {
        status_ = LhaStatus::Damaged;
        return 0;
    }
    u32 done = 0;
    while (done < n) {
        const u32 ask = n - done;
        const usize got = lha_decoder_read(decoder_, dst + done, ask);
        done += static_cast<u32>(got);
        position_ += static_cast<u32>(got);
        if (got < static_cast<usize>(ask)) {
            break;
        }
    }
    crc_ = lha_decoder_get_crc(decoder_);
    if (done < n) {
        status_ = failure_status(stream_->cursor);
    }
    return done;
}

LhaStatus LhaStream::status() const {
    return status_;
}

u32 LhaStream::position() const {
    return position_;
}

u16 LhaStream::crc() const {
    return decoder_ != nullptr ? lha_decoder_get_crc(decoder_) : crc_;
}

bool LhaStream::finished() const {
    return stream_ == nullptr || position_ >= stream_->size;
}

u32 LhaStream::decoder_bytes() const {
    return decoder_ != nullptr ? static_cast<u32>(archive_lhasa_block_bytes(decoder_)) : 0;
}

// -pm1- keeps a pointer into its own block, which a copy would leave stale; a
// read that needs one of its positions decodes from the start instead.
u32 LhaStream::checkpoint_bytes() const {
    if (decoder_ == nullptr || same_method(stream_->method, "-pm1-")) {
        return 0;
    }
    return static_cast<u32>(archive_lhasa_block_bytes(decoder_));
}

LhaCheckpoint LhaStream::checkpoint() const {
    if (stream_ == nullptr) {
        return LhaCheckpoint{};
    }
    return LhaCheckpoint{stream_->cursor.consumed, position_, crc()};
}

void LhaStream::save_image(void* dst) const {
    const u32 bytes = checkpoint_bytes();
    if (bytes != 0 && dst != nullptr) {
        __builtin_memcpy(dst, decoder_, bytes);
    }
}

bool LhaStream::supported(const char method[6]) {
    return lha_decoder_for_name(method) != nullptr;
}

}
