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

// Host only: builds Amiga LZX archives for tests. The kernel never includes
// this file.

#include "crc32.hpp"
#include "types.hpp"

#include <algorithm>
#include <cassert>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace lzx_test {

using hombre::u32;
using hombre::u64;
using hombre::u8;
using hombre::usize;

// Bits fill each 16-bit word from its low bit upward and words are emitted
// big-endian, matching the reader's low-end-first bit buffer.
class BitWriter {
public:
    void put(u32 value, u32 bits) {
        const u64 mask = bits == 32 ? 0xFFFFFFFFull : ((1ull << bits) - 1ull);
        held_ |= (static_cast<u64>(value) & mask) << count_;
        count_ += bits;
        while (count_ >= 16) {
            emit_word(static_cast<u32>(held_ & 0xFFFFu));
            held_ >>= 16;
            count_ -= 16;
        }
    }

    // Huffman codes travel most significant bit first.
    void put_code(u32 code, u32 bits) {
        for (u32 i = bits; i-- > 0;) {
            put((code >> i) & 1u, 1);
        }
    }

    std::vector<u8> finish() {
        if (count_ != 0) {
            emit_word(static_cast<u32>(held_ & 0xFFFFu));
            held_ = 0;
            count_ = 0;
        }
        return std::move(bytes_);
    }

private:
    void emit_word(u32 word) {
        bytes_.push_back(static_cast<u8>(word >> 8));
        bytes_.push_back(static_cast<u8>(word & 0xFFu));
    }

    std::vector<u8> bytes_;
    u64 held_ = 0;
    u32 count_ = 0;
};

struct Code {
    u32 bits = 0;
    u8 length = 0;
};

// Canonical codes in (length, symbol) order, shortest length first.
inline std::vector<Code> canonical_codes(const std::vector<u8>& lengths) {
    u32 max_len = 0;
    for (const u8 len : lengths) {
        max_len = len > max_len ? len : max_len;
    }
    std::vector<u32> count(max_len + 1, 0);
    for (const u8 len : lengths) {
        if (len != 0) {
            ++count[len];
        }
    }
    std::vector<u32> next(max_len + 1, 0);
    u32 code = 0;
    for (u32 len = 1; len <= max_len; ++len) {
        code = (code + count[len - 1]) << 1;
        next[len] = code;
    }
    std::vector<Code> codes(lengths.size());
    for (usize i = 0; i < lengths.size(); ++i) {
        if (lengths[i] != 0) {
            codes[i] = Code{next[lengths[i]]++, lengths[i]};
        }
    }
    return codes;
}

inline bool kraft_complete(const std::vector<u8>& lengths) {
    u32 max_len = 0;
    for (const u8 len : lengths) {
        max_len = len > max_len ? len : max_len;
    }
    if (max_len == 0) {
        return false;
    }
    u64 total = 0;
    for (const u8 len : lengths) {
        if (len != 0) {
            total += 1ull << (max_len - len);
        }
    }
    return total == (1ull << max_len);
}

inline std::vector<u8> huffman_lengths(const std::vector<u32>& freq, u32 max_len) {
    const u32 n = static_cast<u32>(freq.size());
    std::vector<u8> lengths(n, 0);
    std::vector<u32> used;
    for (u32 i = 0; i < n; ++i) {
        if (freq[i] != 0) {
            used.push_back(i);
        }
    }
    if (used.empty()) {
        return lengths;
    }
    if (used.size() == 1) {
        lengths[used[0]] = 1;
        for (u32 i = 0; i < n; ++i) {
            if (i != used[0]) {
                lengths[i] = 1;
                break;
            }
        }
        return lengths;
    }

    std::vector<u64> weights(used.size(), 1);
    for (u32 i = 0; i < used.size(); ++i) {
        weights[i] = freq[used[i]];
    }
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        struct Node {
            u64 weight;
            u32 symbol;
            u32 left;
            u32 right;
        };
        struct Item {
            u64 weight;
            u32 node;
        };
        struct Later {
            bool operator()(const Item& a, const Item& b) const {
                return a.weight != b.weight ? a.weight > b.weight : a.node > b.node;
            }
        };
        constexpr u32 kLeaf = 0xFFFFFFFFu;
        std::vector<Node> nodes;
        std::priority_queue<Item, std::vector<Item>, Later> queue;
        for (u32 i = 0; i < used.size(); ++i) {
            nodes.push_back(Node{weights[i], used[i], kLeaf, kLeaf});
            queue.push(Item{weights[i], i});
        }
        while (queue.size() > 1) {
            const Item a = queue.top();
            queue.pop();
            const Item b = queue.top();
            queue.pop();
            const u32 id = static_cast<u32>(nodes.size());
            nodes.push_back(Node{a.weight + b.weight, kLeaf, a.node, b.node});
            queue.push(Item{a.weight + b.weight, id});
        }
        lengths.assign(n, 0);
        std::vector<std::pair<u32, u32>> stack;
        stack.push_back({queue.top().node, 0});
        u32 deepest = 0;
        while (!stack.empty()) {
            const auto [node, depth] = stack.back();
            stack.pop_back();
            if (nodes[node].symbol != kLeaf) {
                lengths[nodes[node].symbol] = static_cast<u8>(depth);
                deepest = depth > deepest ? depth : deepest;
            } else {
                stack.push_back({nodes[node].left, depth + 1});
                stack.push_back({nodes[node].right, depth + 1});
            }
        }
        if (deepest <= max_len) {
            return lengths;
        }
        std::fill(weights.begin(), weights.end(), 1);
    }

    // Equal weights with the requested maximum: balanced complete code.
    const u32 m = static_cast<u32>(used.size());
    u32 short_len = 0;
    while ((1u << short_len) < m) {
        ++short_len;
    }
    --short_len;
    const u32 long_count = 2u * m - (1u << (short_len + 1));
    const u32 short_count = m - long_count;
    for (u32 i = 0; i < m; ++i) {
        lengths[used[i]] = static_cast<u8>(i < short_count ? short_len : short_len + 1);
    }
    return lengths;
}

inline constexpr u8 kFooterBits[32] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14,
};

inline constexpr u32 kBase[32] = {
    0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192,
    256, 384, 512, 768, 1024, 1536, 2048, 3072, 4096, 6144, 8192, 12288,
    16384, 24576, 32768, 49152,
};

inline constexpr u32 kMainSymbols = 768;
inline constexpr u32 kMaxDistance = 65535;

inline u32 length_slot_for(u32 length, u32& footer) {
    for (u32 slot = 0; slot < 16; ++slot) {
        const u32 low = kBase[slot] + 3;
        if (length >= low && length - low < (1u << kFooterBits[slot])) {
            footer = length - low;
            return slot;
        }
    }
    assert(false);
    return 0;
}

inline u32 distance_slot_for(u32 distance, u32& footer) {
    for (u32 slot = 1; slot < 32; ++slot) {
        if (distance >= kBase[slot] &&
            distance - kBase[slot] < (1u << kFooterBits[slot])) {
            footer = distance - kBase[slot];
            return slot;
        }
    }
    assert(false);
    return 0;
}

struct Token {
    enum class Kind : u8 { Literal, Match, Repeat };
    Kind kind = Kind::Literal;
    u32 value = 0;
    u32 length = 0;
    u32 distance = 0;

    static Token literal(u8 byte) { return Token{Kind::Literal, byte, 0, 0}; }
    static Token match(u32 len, u32 dist) { return Token{Kind::Match, 0, len, dist}; }
    static Token repeat(u32 len) { return Token{Kind::Repeat, 0, len, 0}; }

    u32 output_size() const { return kind == Kind::Literal ? 1u : length; }
};

struct MatchCode {
    u32 main_symbol = 0;
    u32 position_slot = 0;
    u32 position_footer = 0;
    u32 position_bits = 0;
    u32 length_footer = 0;
    u32 length_bits = 0;
};

inline MatchCode encode_match(const Token& token) {
    MatchCode code;
    u32 length_slot = 0;
    code.length_footer = 0;
    length_slot = length_slot_for(token.length, code.length_footer);
    code.length_bits = kFooterBits[length_slot];
    if (token.kind == Token::Kind::Repeat) {
        code.position_slot = 0;
    } else {
        code.position_bits = 0;
        code.position_footer = 0;
        code.position_slot = distance_slot_for(token.distance, code.position_footer);
        code.position_bits = kFooterBits[code.position_slot];
    }
    code.main_symbol = 256u + (length_slot << 5) + code.position_slot;
    return code;
}

enum class RunPolicy : u8 { None, Runs };

struct PretreeOp {
    u8 symbol = 0;
    u8 count = 1;
    u8 d = 0;
};

inline std::vector<PretreeOp> pretree_ops(const std::vector<u8>& prev,
                                          const std::vector<u8>& next, u32 start, u32 count,
                                          RunPolicy policy, u32 max_run = 0) {
    const u32 fix = start == 0 ? 1u : 0u;
    const u32 min17 = 3u + fix;
    const u32 max17 = 18u + fix;
    const u32 min18 = 19u + fix;
    const u32 max18 = min18 + (1u << (6u - fix)) - 1u;
    const u32 min19 = 3u + fix;
    const u32 max19 = 4u + fix;
    const u32 cap = max_run == 0 ? 0xFFFFFFFFu : max_run;

    std::vector<u8> cur(prev.begin() + static_cast<long>(start),
                        prev.begin() + static_cast<long>(start + count));
    std::vector<u8> target(next.begin() + static_cast<long>(start),
                           next.begin() + static_cast<long>(start + count));
    std::vector<PretreeOp> ops;
    auto single = [&](u32 at) {
        const u8 symbol = static_cast<u8>((cur[at] + 17u - target[at]) % 17u);
        ops.push_back(PretreeOp{symbol, 1, 0});
        cur[at] = target[at];
    };

    u32 at = 0;
    bool last19 = false;
    while (at < count) {
        if (policy == RunPolicy::None || last19) {
            single(at);
            ++at;
            last19 = false;
            continue;
        }
        if (target[at] == 0) {
            u32 zeros = 0;
            while (at + zeros < count && target[at + zeros] == 0) {
                ++zeros;
            }
            if (zeros >= min18 && cap >= min18) {
                const u32 run = std::min({zeros, max18, cap});
                ops.push_back(PretreeOp{18, static_cast<u8>(run), 0});
                for (u32 j = 0; j < run; ++j) {
                    cur[at + j] = 0;
                }
                at += run;
            } else if (zeros >= min17 && cap >= min17) {
                const u32 run = std::min({zeros, max17, cap});
                ops.push_back(PretreeOp{17, static_cast<u8>(run), 0});
                for (u32 j = 0; j < run; ++j) {
                    cur[at + j] = 0;
                }
                at += run;
            } else {
                single(at);
                ++at;
            }
            continue;
        }
        const u8 value = target[at];
        u32 same = 0;
        while (at + same < count && target[at + same] == value) {
            ++same;
        }
        if (same >= min19 && cap >= min19) {
            const u32 run = std::min({same, max19, cap});
            const u8 d = static_cast<u8>((cur[at] + 17u - value) % 17u);
            ops.push_back(PretreeOp{19, static_cast<u8>(run), d});
            for (u32 j = 0; j < run; ++j) {
                cur[at + j] = value;
            }
            at += run;
            last19 = true;
        } else {
            single(at);
            ++at;
            last19 = false;
        }
    }
    return ops;
}

inline void write_tree_section(BitWriter& bits, const std::vector<u8>& prev,
                               const std::vector<u8>& next, u32 start, u32 count, bool first,
                               RunPolicy policy, u32 max_run) {
    const u32 fix = first ? 1u : 0u;
    const auto ops = pretree_ops(prev, next, start, count, policy, max_run);
    std::vector<u32> freq(20, 0);
    for (const PretreeOp& op : ops) {
        ++freq[op.symbol];
        if (op.symbol == 19) {
            ++freq[op.d];
        }
    }
    u32 used = 0;
    for (const u32 f : freq) {
        used += f != 0 ? 1u : 0u;
    }
    if (used < 2) {
        for (u32 s = 0; s < 20; ++s) {
            if (freq[s] == 0) {
                freq[s] = 1;
                break;
            }
        }
    }
    const auto lengths = huffman_lengths(freq, 15);
    assert(kraft_complete(lengths));
    for (const u8 len : lengths) {
        bits.put(len, 4);
    }
    const auto codes = canonical_codes(lengths);
    for (const PretreeOp& op : ops) {
        bits.put_code(codes[op.symbol].bits, codes[op.symbol].length);
        if (op.symbol == 17) {
            bits.put(op.count - 3u - fix, 4);
        } else if (op.symbol == 18) {
            bits.put(op.count - 19u - fix, 6u - fix);
        } else if (op.symbol == 19) {
            bits.put(op.count - 3u - fix, 1);
            bits.put_code(codes[op.d].bits, codes[op.d].length);
        }
    }
}

struct StreamState {
    std::vector<u8> main_lengths = std::vector<u8>(kMainSymbols, 0);
    u32 last_distance = 1;
};

inline void write_tree(BitWriter& bits, StreamState& state, const std::vector<u8>& next,
                       RunPolicy policy = RunPolicy::None, u32 max_run = 0) {
    assert(next.size() == kMainSymbols);
    write_tree_section(bits, state.main_lengths, next, 0, 256, true, policy, max_run);
    write_tree_section(bits, state.main_lengths, next, 256, 512, false, policy, max_run);
    state.main_lengths = next;
}

struct Block {
    u8 type = 2;
    std::vector<Token> tokens;
    std::vector<u8> main_lengths;
    std::vector<u8> aligned_lengths;
    bool explicit_size = false;
    u32 size = 0;
    RunPolicy runs = RunPolicy::None;
    u32 max_run = 0;
};

inline std::vector<u8> main_lengths_for_tokens(const std::vector<Token>& tokens) {
    if (tokens.empty()) {
        std::vector<u8> lengths(kMainSymbols, 0);
        lengths[0] = 1;
        lengths[1] = 1;
        return lengths;
    }
    std::vector<u32> freq(kMainSymbols, 0);
    for (const Token& token : tokens) {
        if (token.kind == Token::Kind::Literal) {
            ++freq[token.value & 0xFFu];
        } else {
            ++freq[encode_match(token).main_symbol];
        }
    }
    const auto lengths = huffman_lengths(freq, 16);
    assert(kraft_complete(lengths));
    return lengths;
}

inline std::vector<u8> aligned_lengths_for_tokens(const std::vector<Token>& tokens) {
    std::vector<u32> freq(8, 0);
    for (const Token& token : tokens) {
        if (token.kind == Token::Kind::Literal) {
            continue;
        }
        const MatchCode code = encode_match(token);
        if (code.position_bits >= 3) {
            ++freq[code.position_footer & 7u];
        }
    }
    if (std::all_of(freq.begin(), freq.end(), [](u32 f) { return f == 0; })) {
        freq[0] = 1;
        freq[1] = 1;
    }
    const auto lengths = huffman_lengths(freq, 7);
    assert(kraft_complete(lengths));
    return lengths;
}

inline void write_block(BitWriter& bits, StreamState& state, const Block& block) {
    if (block.type != 1 && block.type != 2 && block.type != 3) {
        bits.put(block.type, 3);
        return;
    }
    u32 out_size = 0;
    for (const Token& token : block.tokens) {
        out_size += token.output_size();
    }
    if (block.explicit_size) {
        out_size = block.size;
    }
    std::vector<u8> main;
    if (block.type == 1) {
        main = state.main_lengths;
    } else if (!block.main_lengths.empty()) {
        assert(block.main_lengths.size() == kMainSymbols);
        main = block.main_lengths;
    } else {
        main = main_lengths_for_tokens(block.tokens);
    }
    std::vector<u8> aligned;
    if (block.type == 3) {
        aligned = !block.aligned_lengths.empty() ? block.aligned_lengths
                                                 : aligned_lengths_for_tokens(block.tokens);
        assert(aligned.size() == 8);
    }

    bits.put(block.type, 3);
    if (block.type == 3) {
        for (const u8 len : aligned) {
            bits.put(len, 3);
        }
    }
    bits.put(out_size >> 16, 8);
    bits.put((out_size >> 8) & 0xFFu, 8);
    bits.put(out_size & 0xFFu, 8);
    if (block.type == 2 || block.type == 3) {
        write_tree(bits, state, main, block.runs, block.max_run);
    }

    const auto main_codes = canonical_codes(main);
    const auto aligned_codes = block.type == 3 ? canonical_codes(aligned) : std::vector<Code>{};
    for (const Token& token : block.tokens) {
        if (token.kind == Token::Kind::Literal) {
            const u32 symbol = token.value;
            assert(symbol < 256 && main[symbol] != 0);
            bits.put_code(main_codes[symbol].bits, main_codes[symbol].length);
            continue;
        }
        const MatchCode code = encode_match(token);
        assert(main[code.main_symbol] != 0);
        bits.put_code(main_codes[code.main_symbol].bits, main_codes[code.main_symbol].length);
        if (block.type == 3 && code.position_bits >= 3) {
            const u32 a = code.position_footer & 7u;
            const u32 r = code.position_footer >> 3;
            bits.put(r, code.position_bits - 3);
            assert(aligned[a] != 0);
            bits.put_code(aligned_codes[a].bits, aligned_codes[a].length);
        } else {
            bits.put(code.position_footer, code.position_bits);
        }
        bits.put(code.length_footer, code.length_bits);
        if (token.kind == Token::Kind::Match) {
            state.last_distance = token.distance;
        }
    }
}

inline std::vector<u8> encode_blocks(const std::vector<Block>& blocks) {
    StreamState state;
    BitWriter bits;
    for (const Block& block : blocks) {
        write_block(bits, state, block);
    }
    return bits.finish();
}

struct Strategy {
    u32 block_size = 65535;
    u8 block_type = 2;
    bool matches = true;
    bool repeats = true;
    RunPolicy runs = RunPolicy::None;
    u32 max_run = 0;
    std::vector<Block> plan;
};

inline u32 hash3(const u8* p) {
    return ((static_cast<u32>(p[0]) * 257u + p[1]) * 257u + p[2]) & 0xFFFFu;
}

inline std::vector<u8> compress(const std::vector<u8>& data, const Strategy& strategy = {}) {
    if (!strategy.plan.empty()) {
        return encode_blocks(strategy.plan);
    }
    const u32 block_size = strategy.block_size == 0 ? 65535u : strategy.block_size;
    assert(block_size <= 0xFFFFFFu);
    assert(strategy.block_type == 2 || strategy.block_type == 3);
    constexpr u32 kNone = 0xFFFFFFFFu;
    std::vector<u32> last(65536, kNone);
    std::vector<Block> blocks;
    u32 last_distance = 1;

    for (usize block_start = 0; block_start < data.size(); block_start += block_size) {
        const usize block_end = std::min(data.size(), block_start + block_size);
        Block block;
        block.type = strategy.block_type;
        block.runs = strategy.runs;
        block.max_run = strategy.max_run;
        usize pos = block_start;
        while (pos < block_end) {
            u32 length = 0;
            u32 distance = 0;
            if (strategy.matches && pos + 3 <= block_end) {
                const u32 candidate = last[hash3(data.data() + pos)];
                if (candidate != kNone && candidate < pos && pos - candidate <= kMaxDistance &&
                    data[candidate] == data[pos] && data[candidate + 1] == data[pos + 1] &&
                    data[candidate + 2] == data[pos + 2]) {
                    const usize limit = std::min<usize>(258, block_end - pos);
                    length = 3;
                    while (length < limit &&
                           data[static_cast<usize>(candidate) + length] == data[pos + length]) {
                        ++length;
                    }
                    distance = static_cast<u32>(pos - candidate);
                }
            }
            if (length >= 3) {
                if (strategy.repeats && distance == last_distance) {
                    block.tokens.push_back(Token::repeat(length));
                } else {
                    block.tokens.push_back(Token::match(length, distance));
                }
                last_distance = distance;
                for (usize j = pos; j < pos + length; ++j) {
                    if (j + 2 < data.size()) {
                        last[hash3(data.data() + j)] = static_cast<u32>(j);
                    }
                }
                pos += length;
            } else {
                block.tokens.push_back(Token::literal(data[pos]));
                if (pos + 2 < data.size()) {
                    last[hash3(data.data() + pos)] = static_cast<u32>(pos);
                }
                ++pos;
            }
        }
        blocks.push_back(std::move(block));
    }
    if (blocks.empty()) {
        Block empty;
        empty.type = strategy.block_type;
        blocks.push_back(empty);
    }
    return encode_blocks(blocks);
}

inline u32 pack_date(u32 year, u32 month, u32 day, u32 hour, u32 minute, u32 second) {
    u32 code = 0;
    if (year >= 1978u && year <= 1999u) {
        code = year - 1970u;
    } else if (year >= 2000u && year <= 2005u) {
        code = year - 1942u;
    } else if (year >= 2006u && year <= 2033u) {
        code = year - 1976u;
    } else {
        code = year - 2034u;
    }
    return (day << 27) | ((month - 1u) << 23) | (code << 17) | (hour << 12) |
           (minute << 6) | second;
}

inline std::vector<u8> info_header() {
    std::vector<u8> header = {'L', 'Z', 'X', 0, 0, 0, 0x0A, 0x04, 0, 0};
    u8 sum = 0;
    for (const u8 byte : header) {
        sum = static_cast<u8>(sum + byte);
    }
    header[4] = sum;
    return header;
}

// The CRC-32 covers the fixed part with its CRC field zeroed, then the name
// and the comment.
inline u32 header_crc(const std::vector<u8>& bytes) {
    std::vector<u8> copy = bytes;
    for (u32 i = 26; i < 30; ++i) {
        copy[i] = 0;
    }
    return hombre::crc32(copy.data(), copy.size());
}

inline void set_header_crc(std::vector<u8>& bytes) {
    const u32 crc = header_crc(bytes);
    for (u32 i = 0; i < 4; ++i) {
        bytes[26 + i] = static_cast<u8>(crc >> (i * 8));
    }
}

// Refreshes the CRC of the header that starts at `offset` in a whole archive.
inline void set_header_crc_at(std::vector<u8>& archive, usize offset) {
    const usize total = 31u + archive[offset + 30] + archive[offset + 14];
    std::vector<u8> bytes(archive.begin() + static_cast<std::ptrdiff_t>(offset),
                          archive.begin() + static_cast<std::ptrdiff_t>(offset + total));
    set_header_crc(bytes);
    std::copy(bytes.begin(), bytes.end(), archive.begin() + static_cast<std::ptrdiff_t>(offset));
}

struct Header {
    u8 attribute = 0x0F;
    u32 original_size = 0;
    u32 packed_size = 0;
    u8 pack_mode = 2;
    u8 flags = 0;
    std::string name;
    std::string comment;
    u32 packed_date = 0;
    u32 data_crc = 0;
};

inline std::vector<u8> header_bytes(const Header& header) {
    assert(header.name.size() <= 255u && header.comment.size() <= 255u);
    std::vector<u8> out(31, 0);
    out[0] = header.attribute;
    for (u32 i = 0; i < 4; ++i) {
        out[2 + i] = static_cast<u8>(header.original_size >> (i * 8));
        out[6 + i] = static_cast<u8>(header.packed_size >> (i * 8));
        out[22 + i] = static_cast<u8>(header.data_crc >> (i * 8));
    }
    out[10] = 0x0A;
    out[11] = header.pack_mode;
    out[12] = header.flags;
    out[14] = static_cast<u8>(header.comment.size());
    out[15] = 0x0A;
    for (u32 i = 0; i < 4; ++i) {
        out[18 + i] = static_cast<u8>(header.packed_date >> ((3 - i) * 8));
    }
    out[30] = static_cast<u8>(header.name.size());
    out.insert(out.end(), header.name.begin(), header.name.end());
    out.insert(out.end(), header.comment.begin(), header.comment.end());
    set_header_crc(out);
    return out;
}

struct Entry {
    std::string name;
    std::string comment;
    std::vector<u8> data;
    u8 attribute = 0x0F;
    u32 packed_date = 0;
    bool merged = false;
};

inline Header entry_fields(const Entry& entry, u32 packed_size, u8 pack_mode, u8 flags) {
    Header header;
    header.attribute = entry.attribute;
    header.original_size = static_cast<u32>(entry.data.size());
    header.packed_size = packed_size;
    header.pack_mode = pack_mode;
    header.flags = static_cast<u8>(flags | (entry.merged ? 1u : 0u));
    header.name = entry.name;
    header.comment = entry.comment;
    header.packed_date = entry.packed_date;
    header.data_crc = hombre::crc32(entry.data.data(), entry.data.size());
    return header;
}

inline void append_entry_header(std::vector<u8>& archive, const Entry& entry, u32 packed_size,
                                u8 pack_mode, u8 flags) {
    const auto bytes = header_bytes(entry_fields(entry, packed_size, pack_mode, flags));
    archive.insert(archive.end(), bytes.begin(), bytes.end());
}

inline void append_stream(std::vector<u8>& archive, const Entry& entry,
                          const std::vector<u8>& packed, u8 flags = 0) {
    append_entry_header(archive, entry, static_cast<u32>(packed.size()), 2, flags);
    archive.insert(archive.end(), packed.begin(), packed.end());
}

inline void append_stored(std::vector<u8>& archive, const Entry& entry) {
    append_entry_header(archive, entry, static_cast<u32>(entry.data.size()), 0, 0);
    archive.insert(archive.end(), entry.data.begin(), entry.data.end());
}

inline void append_directory(std::vector<u8>& archive, const Entry& entry) {
    assert(entry.data.empty());
    Header header = entry_fields(entry, 0, 0, 0);
    header.original_size = 0;
    header.packed_size = 0;
    header.pack_mode = 0;
    header.flags = 0;
    header.data_crc = 0;
    const auto bytes = header_bytes(header);
    archive.insert(archive.end(), bytes.begin(), bytes.end());
}

inline std::vector<u8> group_data(const std::vector<Entry>& entries) {
    std::vector<u8> data;
    for (const Entry& entry : entries) {
        data.insert(data.end(), entry.data.begin(), entry.data.end());
    }
    return data;
}

inline void append_merged_group(std::vector<u8>& archive, const std::vector<Entry>& entries,
                                const std::vector<u8>& packed) {
    assert(!entries.empty());
    for (usize i = 0; i < entries.size(); ++i) {
        const u32 packed_size = i + 1 == entries.size() ? static_cast<u32>(packed.size()) : 0u;
        append_entry_header(archive, entries[i], packed_size, 2, 1);
    }
    archive.insert(archive.end(), packed.begin(), packed.end());
}

inline void append_merged_group(std::vector<u8>& archive, const std::vector<Entry>& entries,
                                const Strategy& strategy = {}) {
    append_merged_group(archive, entries, compress(group_data(entries), strategy));
}

}
