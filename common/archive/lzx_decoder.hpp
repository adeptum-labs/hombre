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
#include "archive_source.hpp"

namespace hombre {

enum class LzxStatus : u8 { Ok, Damaged, Gone, SourceError };

// Everything needed to continue a stream at any output byte. Plain data
// without pointers, so a copy is a checkpoint.
struct LzxState {
    static constexpr u32 kWindow = 65536;
    u8 window[kWindow];
    u64 input_pos;            // bytes of the packed range already taken into bit_buffer
    u64 bit_buffer;           // held bits, next bit at the low end
    u32 bit_count;
    u32 overrun_bits;         // zero bits supplied after the packed range ended
    u32 position;             // output bytes produced so far in the stream
    u32 block_type;           // 0 = no block open, else 1, 2 or 3
    u32 block_left;           // output bytes left in the open block
    u32 match_length;         // bytes of a match still to copy
    u32 match_distance;
    u32 last_distance;
    u8 main_lengths[768];
    u8 aligned_lengths[8];
};

// Decodes one LZX stream (an entry, or a merged group) to its output bytes.
// Not thread safe; the caller holds the library lock.
class LzxDecoder {
public:
    static constexpr u32 kInputChunk = 4096;

    // Reads the packed range [data_offset, data_offset + packed_size) of
    // `source` and produces `total_size` output bytes. Output position 0.
    void start(ArchiveSource& source, u64 data_offset, u64 packed_size, u32 total_size);
    // Continues from a saved state of the same stream.
    // False when the state does not describe valid trees.
    bool restore(ArchiveSource& source, u64 data_offset, u64 packed_size, u32 total_size,
                 const LzxState& state);
    void save(LzxState& out) const { out = state_; }

    // Up to n bytes; fewer only at the end of the stream or on failure.
    // Every call sets status().
    u32 read(u8* dst, u32 n);
    LzxStatus status() const { return status_; }
    u32 position() const { return state_.position; }
    bool finished() const { return state_.position == total_size_; }

    static constexpr u32 state_bytes() { return sizeof(LzxState); }

private:
    struct Huffman {
        static constexpr u32 kLookupBits = 10;
        static constexpr u32 kLookupSize = 1u << kLookupBits;
        static constexpr u32 kMaxSymbols = 768;
        static constexpr u32 kMaxBits = 16;
        u16 lookup[kLookupSize];
        u16 symbols[kMaxSymbols];
        u16 first_code[kMaxBits + 1];
        u16 first_index[kMaxBits + 1];
        u16 counts[kMaxBits + 1];
        u8 max_len = 0;
        u16 num_codes = 0;
        bool build(const u8* lengths, u32 nsym, u32 max_bits);
    };

    void fail(LzxStatus status);
    bool next_byte(u8& out);
    bool fill(u32 need);
    bool take(u32 bits, u32& out);
    bool decode(const Huffman& tree, u32& symbol);
    bool read_pretree(Huffman& tree);
    bool read_trees();
    bool read_block_header();

    ArchiveSource* source_ = nullptr;
    u64 data_offset_ = 0, packed_size_ = 0;
    u32 total_size_ = 0;
    LzxState state_{};
    LzxStatus status_ = LzxStatus::Ok;
    // Derived from the state lengths; rebuilt rather than checkpointed.
    Huffman main_tree_{};
    Huffman aligned_tree_{};
    Huffman pretree_tree_{};
    u8 chunk_[kInputChunk];
    u32 chunk_pos_ = 0, chunk_len_ = 0;
};

}
