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

#include "lzx_decoder.hpp"

namespace hombre {

namespace {

constexpr u32 kFooterBits[32] = {
    0, 0, 0, 0, 1, 1, 2, 2,
    3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10,
    11, 11, 12, 12, 13, 13, 14, 14,
};

constexpr u32 kBase[32] = {
    0, 1, 2, 3, 4, 6, 8, 12,
    16, 24, 32, 48, 64, 96, 128, 192,
    256, 384, 512, 768, 1024, 1536, 2048, 3072,
    4096, 6144, 8192, 12288, 16384, 24576, 32768, 49152,
};

}

bool LzxDecoder::Huffman::build(const u8* lengths, u32 nsym, u32 max_bits) {
    if (max_bits > kMaxBits || nsym > kMaxSymbols) {
        return false;
    }
    num_codes = 0;
    max_len = 0;
    u32 kraft = 0;
    for (u32 len = 0; len <= kMaxBits; ++len) {
        counts[len] = 0;
    }
    for (u32 sym = 0; sym < nsym; ++sym) {
        const u32 len = lengths[sym];
        if (len > max_bits) {
            return false;
        }
        if (len == 0) {
            continue;
        }
        ++counts[len];
        ++num_codes;
        kraft += 1u << (kMaxBits - len);
        if (len > static_cast<u32>(max_len)) {
            max_len = static_cast<u8>(len);
        }
    }
    if (num_codes >= 2 && kraft != (1u << kMaxBits)) {
        return false;
    }
    __builtin_memset(lookup, 0, sizeof lookup);
    u32 code = 0;
    u32 index = 0;
    for (u32 len = 0; len <= kMaxBits; ++len) {
        first_code[len] = 0;
        first_index[len] = 0;
    }
    for (u32 len = 1; len <= max_bits; ++len) {
        first_code[len] = static_cast<u16>(code);
        first_index[len] = static_cast<u16>(index);
        for (u32 sym = 0; sym < nsym; ++sym) {
            if (static_cast<u32>(lengths[sym]) != len) {
                continue;
            }
            const u32 canonical = code++;
            symbols[index++] = static_cast<u16>(sym);
            if (len <= kLookupBits) {
                u32 rev = 0;
                u32 bits = canonical;
                for (u32 i = 0; i < len; ++i) {
                    rev = (rev << 1) | (bits & 1u);
                    bits >>= 1;
                }
                const u16 entry = static_cast<u16>(sym | (len << 10));
                for (u32 at = rev; at < kLookupSize; at += 1u << len) {
                    lookup[at] = entry;
                }
            }
        }
        code <<= 1;
    }
    return true;
}

void LzxDecoder::fail(LzxStatus status) {
    if (status_ == LzxStatus::Ok) {
        status_ = status;
    }
}

bool LzxDecoder::next_byte(u8& out) {
    if (chunk_pos_ == chunk_len_) {
        const u64 remaining = packed_size_ - state_.input_pos;
        const u32 want =
            remaining < kInputChunk ? static_cast<u32>(remaining) : kInputChunk;
        const ArchiveSource::Status result =
            source_->read(data_offset_ + state_.input_pos, chunk_, want);
        if (result != ArchiveSource::Status::Ok) {
            fail(result == ArchiveSource::Status::Gone ? LzxStatus::Gone
                                                       : LzxStatus::SourceError);
            return false;
        }
        chunk_pos_ = 0;
        chunk_len_ = want;
    }
    out = chunk_[chunk_pos_++];
    ++state_.input_pos;
    return true;
}

bool LzxDecoder::fill(u32 need) {
    while (state_.bit_count < need) {
        u16 word = 0;
        if (state_.input_pos < packed_size_) {
            u8 high = 0;
            u8 low = 0;
            if (!next_byte(high)) {
                return false;
            }
            if (state_.input_pos < packed_size_ && !next_byte(low)) {
                return false;
            }
            word = static_cast<u16>((static_cast<u32>(high) << 8) | low);
        } else {
            state_.overrun_bits += 16;
        }
        state_.bit_buffer |= static_cast<u64>(word) << state_.bit_count;
        state_.bit_count += 16;
    }
    return true;
}

bool LzxDecoder::take(u32 bits, u32& out) {
    if (bits == 0) {
        out = 0;
        return true;
    }
    if (!fill(bits)) {
        return false;
    }
    if (state_.overrun_bits > state_.bit_count ||
        bits > state_.bit_count - state_.overrun_bits) {
        fail(LzxStatus::Damaged);
        return false;
    }
    out = static_cast<u32>(state_.bit_buffer & ((u64{1} << bits) - 1u));
    state_.bit_buffer >>= bits;
    state_.bit_count -= bits;
    return true;
}

bool LzxDecoder::decode(const Huffman& tree, u32& symbol) {
    if (tree.num_codes == 0) {
        fail(LzxStatus::Damaged);
        return false;
    }
    if (!fill(Huffman::kLookupBits)) {
        return false;
    }
    const u32 peek = static_cast<u32>(state_.bit_buffer & (Huffman::kLookupSize - 1u));
    const u16 entry = tree.lookup[peek];
    if (entry != 0) {
        u32 discard = 0;
        if (!take(static_cast<u32>(entry >> 10), discard)) {
            return false;
        }
        symbol = entry & 0x3FFu;
        return true;
    }
    u32 code = 0;
    for (u32 len = 1; len <= static_cast<u32>(tree.max_len); ++len) {
        u32 bit = 0;
        if (!take(1, bit)) {
            return false;
        }
        code = (code << 1) | bit;
        const u32 first = tree.first_code[len];
        if (tree.counts[len] != 0 && code >= first &&
            code - first < static_cast<u32>(tree.counts[len])) {
            symbol = tree.symbols[tree.first_index[len] + (code - first)];
            return true;
        }
    }
    fail(LzxStatus::Damaged);
    return false;
}

bool LzxDecoder::read_pretree(Huffman& tree) {
    u8 lengths[20]{};
    for (u32 i = 0; i < 20; ++i) {
        u32 len = 0;
        if (!take(4, len)) {
            return false;
        }
        lengths[i] = static_cast<u8>(len);
    }
    if (!tree.build(lengths, 20, 15)) {
        fail(LzxStatus::Damaged);
        return false;
    }
    return true;
}

bool LzxDecoder::read_trees() {
    for (u32 section = 0; section < 2; ++section) {
        if (!read_pretree(pretree_tree_)) {
            return false;
        }
        const u32 fix = section == 0 ? 1u : 0u;
        const u32 end = section == 0 ? 256u : 768u;
        u32 pos = section == 0 ? 0u : 256u;
        while (pos < end) {
            u32 sym = 0;
            if (!decode(pretree_tree_, sym)) {
                return false;
            }
            if (sym <= 16u) {
                const u32 prev = state_.main_lengths[pos];
                state_.main_lengths[pos] = static_cast<u8>((prev + 17u - sym) % 17u);
                ++pos;
                continue;
            }
            u32 count = 0;
            u32 value = 0;
            if (sym == 17u) {
                u32 extra = 0;
                if (!take(4, extra)) {
                    return false;
                }
                count = 3u + fix + extra;
            } else if (sym == 18u) {
                u32 extra = 0;
                if (!take(6u - fix, extra)) {
                    return false;
                }
                count = 19u + fix + extra;
            } else {
                u32 extra = 0;
                if (!take(1, extra)) {
                    return false;
                }
                u32 d = 0;
                if (!decode(pretree_tree_, d)) {
                    return false;
                }
                if (d > 16u) {
                    fail(LzxStatus::Damaged);
                    return false;
                }
                count = 3u + fix + extra;
                value = (static_cast<u32>(state_.main_lengths[pos]) + 17u - d) % 17u;
            }
            if (count > end - pos) {
                fail(LzxStatus::Damaged);
                return false;
            }
            for (u32 i = 0; i < count; ++i) {
                state_.main_lengths[pos + i] = static_cast<u8>(value);
            }
            pos += count;
        }
    }
    if (!main_tree_.build(state_.main_lengths, 768, 16)) {
        fail(LzxStatus::Damaged);
        return false;
    }
    return true;
}

bool LzxDecoder::read_block_header() {
    u32 type = 0;
    if (!take(3, type)) {
        return false;
    }
    if (type < 1u || type > 3u) {
        fail(LzxStatus::Damaged);
        return false;
    }
    if (type == 3u) {
        for (u32 i = 0; i < 8; ++i) {
            u32 len = 0;
            if (!take(3, len)) {
                return false;
            }
            state_.aligned_lengths[i] = static_cast<u8>(len);
        }
        if (!aligned_tree_.build(state_.aligned_lengths, 8, 7)) {
            fail(LzxStatus::Damaged);
            return false;
        }
    }
    u32 length = 0;
    for (u32 i = 0; i < 3; ++i) {
        u32 byte = 0;
        if (!take(8, byte)) {
            return false;
        }
        length = (length << 8) | byte;
    }
    if (length > total_size_ - state_.position) {
        fail(LzxStatus::Damaged);
        return false;
    }
    if (type == 2u || type == 3u) {
        if (!read_trees()) {
            return false;
        }
    }
    state_.block_type = type;
    state_.block_left = length;
    if (length == 0) {
        state_.block_type = 0;
    }
    return true;
}

void LzxDecoder::start(ArchiveSource& source, u64 data_offset, u64 packed_size,
                       u32 total_size) {
    source_ = &source;
    data_offset_ = data_offset;
    packed_size_ = packed_size;
    total_size_ = total_size;
    __builtin_memset(&state_, 0, sizeof state_);
    state_.last_distance = 1;
    status_ = LzxStatus::Ok;
    chunk_pos_ = 0;
    chunk_len_ = 0;
    (void)main_tree_.build(state_.main_lengths, 768, 16);
    (void)aligned_tree_.build(state_.aligned_lengths, 8, 7);
}

bool LzxDecoder::restore(ArchiveSource& source, u64 data_offset, u64 packed_size,
                         u32 total_size, const LzxState& state) {
    source_ = &source;
    data_offset_ = data_offset;
    packed_size_ = packed_size;
    total_size_ = total_size;
    __builtin_memcpy(&state_, &state, sizeof state_);
    status_ = LzxStatus::Ok;
    chunk_pos_ = 0;
    chunk_len_ = 0;
    if (!main_tree_.build(state_.main_lengths, 768, 16)) {
        return false;
    }
    return aligned_tree_.build(state_.aligned_lengths, 8, 7);
}

u32 LzxDecoder::read(u8* dst, u32 n) {
    if (status_ != LzxStatus::Ok) {
        return 0;
    }
    if (state_.position >= total_size_ || n == 0) {
        return 0;
    }
    const u32 remaining = total_size_ - state_.position;
    const u32 want = n < remaining ? n : remaining;
    const u32 window_mask = LzxState::kWindow - 1u;
    u32 done = 0;
    while (done < want) {
        if (state_.match_length > 0) {
            const u8 byte =
                state_.window[(state_.position - state_.match_distance) & window_mask];
            dst[done++] = byte;
            state_.window[state_.position & window_mask] = byte;
            ++state_.position;
            --state_.match_length;
            --state_.block_left;
            if (state_.block_left == 0) {
                state_.block_type = 0;
            }
            continue;
        }
        if (state_.block_type == 0 || state_.block_left == 0) {
            state_.block_type = 0;
            if (!read_block_header()) {
                break;
            }
            if (state_.block_type == 0) {
                continue;
            }
        }
        u32 sym = 0;
        if (!decode(main_tree_, sym)) {
            break;
        }
        if (sym < 256) {
            const u8 byte = static_cast<u8>(sym);
            dst[done++] = byte;
            state_.window[state_.position & window_mask] = byte;
            ++state_.position;
            --state_.block_left;
            if (state_.block_left == 0) {
                state_.block_type = 0;
            }
            continue;
        }
        const u32 s = sym - 256u;
        const u32 pos_slot = s & 31u;
        const u32 len_slot = s >> 5;
        const u32 pos_footer_bits = kFooterBits[pos_slot];
        u32 distance = 0;
        if (state_.block_type == 3 && pos_footer_bits >= 3) {
            u32 raw = 0;
            if (!take(pos_footer_bits - 3, raw)) {
                break;
            }
            u32 aligned_sym = 0;
            if (!decode(aligned_tree_, aligned_sym)) {
                break;
            }
            distance = kBase[pos_slot] + (raw << 3) + aligned_sym;
        } else if (pos_slot == 0) {
            distance = state_.last_distance;
        } else {
            u32 footer = 0;
            if (!take(pos_footer_bits, footer)) {
                break;
            }
            distance = kBase[pos_slot] + footer;
        }
        // A match may reach back before the first byte: the window starts
        // as zeros and encoders use them.
        if (distance == 0 || distance >= LzxState::kWindow) {
            fail(LzxStatus::Damaged);
            break;
        }
        if (pos_slot != 0) {
            state_.last_distance = distance;
        }
        u32 len_footer = 0;
        if (!take(kFooterBits[len_slot], len_footer)) {
            break;
        }
        const u32 length = kBase[len_slot] + len_footer + 3u;
        if (length > state_.block_left) {
            fail(LzxStatus::Damaged);
            break;
        }
        state_.match_length = length;
        state_.match_distance = distance;
    }
    return done;
}

}
