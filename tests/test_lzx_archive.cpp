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

#include "archive/archive_item.hpp"
#include "archive/archive_sniff.hpp"
#include "archive/archive_source.hpp"
#include "archive/lzx_decoder.hpp"
#include "archive/lzx_header.hpp"
#include "check.hpp"
#include "crc32.hpp"
#include "dos_date.hpp"
#include "lzx_writer.hpp"

#include <algorithm>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace hombre;
using namespace lzx_test;

namespace {

std::string path_text(const ArchiveIndex& index, const ArchiveItem& item) {
    return std::string(path_of(index, item), item.path_length);
}

std::string note_text(const ArchiveIndex& index, const ArchiveItem& item) {
    return std::string(note_of(index, item), item.note_length);
}

ArchiveError parse_data(const std::vector<u8>& data, ArchiveIndex& index,
                        const DosStamp& fallback = DosStamp{0u, 0u, 0u}) {
    SpanSource source(data.data(), data.size());
    return lzx_parse(source, fallback, index);
}

std::vector<u8> decode_exact(const std::vector<u8>& archive, const ArchiveStream& stream,
                             u32 total_size, u32 chunk) {
    SpanSource source(archive.data(), archive.size());
    LzxDecoder decoder;
    decoder.start(source, stream.data_offset, stream.packed_size, total_size);
    std::vector<u8> out(total_size);
    u32 at = 0;
    while (at < total_size) {
        const u32 want = std::min(chunk, total_size - at);
        const u32 got = decoder.read(out.data() + at, want);
        CHECK_EQ(got, want);
        at += got;
    }
    CHECK(decoder.finished());
    CHECK_EQ(decoder.status(), LzxStatus::Ok);
    CHECK_EQ(decoder.position(), total_size);
    return out;
}

Entry make_entry(const std::string& name, const std::vector<u8>& data, u8 attribute = 0x0F,
                 u32 packed_date = 0, const std::string& comment = std::string()) {
    Entry entry;
    entry.name = name;
    entry.comment = comment;
    entry.data = data;
    entry.attribute = attribute;
    entry.packed_date = packed_date;
    return entry;
}

u32 next_random(u32& state) {
    state = state * 1664525u + 1013904223u;
    return state;
}

std::vector<u8> seeded_bytes(u32 count, u32 seed) {
    std::vector<u8> out;
    out.reserve(count);
    u32 state = seed;
    for (u32 i = 0; i < count; ++i) {
        out.push_back(static_cast<u8>(next_random(state) >> 24));
    }
    return out;
}

std::vector<Token> token_slice(const std::vector<Token>& tokens, usize from, usize to) {
    return std::vector<Token>(tokens.begin() + static_cast<long>(from),
                              tokens.begin() + static_cast<long>(to));
}

std::vector<Token> token_slice(const std::vector<Token>& tokens, usize from) {
    return token_slice(tokens, from, tokens.size());
}

// Builds tokens and the bytes they produce together, wrapping copy behaviour.
struct TokenBuilder {
    std::vector<u8> data;
    std::vector<Token> tokens;
    u32 last_distance = 1;

    usize mark() const { return tokens.size(); }

    void literal(u8 value) {
        tokens.push_back(Token::literal(value));
        data.push_back(value);
    }

    void match(u32 length, u32 distance) {
        tokens.push_back(Token::match(length, distance));
        for (u32 i = 0; i < length; ++i) {
            data.push_back(data[data.size() - distance]);
        }
        last_distance = distance;
    }

    void repeat(u32 length) {
        tokens.push_back(Token::repeat(length));
        for (u32 i = 0; i < length; ++i) {
            data.push_back(data[data.size() - last_distance]);
        }
    }
};

Block block_from_tokens(u8 type, const std::vector<Token>& tokens) {
    Block block;
    block.type = type;
    block.tokens = tokens;
    return block;
}

void check_single_entry(const Entry& entry, const std::vector<Block>& blocks,
                        u32 chunk = 4096) {
    std::vector<u8> archive = info_header();
    append_stream(archive, entry, encode_blocks(blocks));
    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index), ArchiveError::None);
    CHECK_EQ(index.format, ArchiveFormat::Lzx);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK_EQ(item.size, entry.data.size());
    CHECK_EQ(item.crc, crc32(entry.data.data(), entry.data.size()));
    CHECK(item.stream != kNoStream);
    const ArchiveStream& stream = index.streams[item.stream];
    const std::vector<u8> out = decode_exact(archive, stream, item.size, chunk);
    CHECK(out == entry.data);
    CHECK_EQ(crc32(out.data(), out.size()), item.crc);
}

void check_single_plan(const TokenBuilder& builder, u8 type, u32 chunk = 4096) {
    Block block = block_from_tokens(type, builder.tokens);
    check_single_entry(make_entry("plan.bin", builder.data), {block}, chunk);
}

void sniff_and_info_header() {
    const std::vector<u8> header = info_header();
    CHECK_EQ(header.size(), 10u);
    CHECK_EQ(header[0], static_cast<u8>('L'));
    CHECK_EQ(header[1], static_cast<u8>('Z'));
    CHECK_EQ(header[2], static_cast<u8>('X'));
    CHECK_EQ(header[3], 0u);
    CHECK_EQ(header[5], 0u);
    CHECK_EQ(header[6], 0x0Au);
    CHECK_EQ(header[7], 0x04u);
    CHECK_EQ(header[8], 0u);
    CHECK_EQ(header[9], 0u);
    u8 sum = 0;
    for (usize i = 0; i < header.size(); ++i) {
        if (i != 4) {
            sum = static_cast<u8>(sum + header[i]);
        }
    }
    CHECK_EQ(header[4], sum);

    TokenBuilder builder;
    builder.literal(0x41);
    builder.literal(0x42);
    std::vector<u8> archive = header;
    append_stream(archive, make_entry("sniff.txt", builder.data),
                  encode_blocks({block_from_tokens(2, builder.tokens)}));
    CHECK_EQ(archive_sniff(archive.data(), static_cast<u32>(archive.size())),
             ArchiveFormat::Lzx);
    std::vector<u8> cut9(archive.begin(), archive.begin() + 9);
    CHECK_EQ(archive_sniff(cut9.data(), static_cast<u32>(cut9.size())), ArchiveFormat::None);
    CHECK_EQ(archive_sniff(archive.data(), 0), ArchiveFormat::None);
    const u8 other[16] = {'L', 'Z', 'X', 1, 0, 0, 0x0A, 0x04, 0, 0};
    CHECK_EQ(archive_sniff(other, 16), ArchiveFormat::None);
    const u8 zeroes[32]{};
    CHECK_EQ(archive_sniff(zeroes, 32), ArchiveFormat::None);
}

void stored_entry() {
    const std::vector<u8> data = seeded_bytes(1000, 12345u);
    const Entry entry = make_entry("stored.bin", data, 0x0F, pack_date(1999, 6, 24, 20, 30, 30),
                                   "stored note");
    std::vector<u8> archive = info_header();
    append_stored(archive, entry);
    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index), ArchiveError::None);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.streams.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK(path_text(index, item) == "stored.bin");
    CHECK(note_text(index, item) == "stored note");
    CHECK_EQ(item.size, 1000u);
    CHECK_EQ(item.crc, crc32(data.data(), data.size()));
    CHECK(!item.directory);
    CHECK(item.stream != kNoStream);
    CHECK_EQ(item.stream_offset, 0u);
    const ArchiveStream& stream = index.streams[item.stream];
    CHECK_EQ(stream.pack_mode, 0u);
    CHECK_EQ(stream.packed_size, 1000u);
    CHECK_EQ(stream.size, 1000u);
    SpanSource source(archive.data(), archive.size());
    std::vector<u8> out(item.size);
    CHECK_EQ(source.read(stream.data_offset, out.data(), item.size),
             ArchiveSource::Status::Ok);
    CHECK(out == data);
}

void literals_only() {
    const std::vector<u8> data = seeded_bytes(2000, 777u);
    Strategy strategy;
    strategy.matches = false;
    const std::vector<u8> packed = compress(data, strategy);
    CHECK(!packed.empty());
    std::vector<u8> archive = info_header();
    append_stream(archive, make_entry("literal.bin", data), packed);
    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    const ArchiveStream& stream = index.streams[item.stream];
    CHECK_EQ(stream.pack_mode, 2u);
    CHECK_EQ(stream.size, 2000u);
    const std::vector<u8> out = decode_exact(archive, stream, item.size, 13);
    CHECK(out == data);
    CHECK_EQ(crc32(out.data(), out.size()), item.crc);
}

// 256 codes of one length must not wrap a count: all literals at length 12
// and fifteen codes of length 4 make a complete tree.
void many_codes_of_one_length() {
    TokenBuilder builder;
    for (u32 i = 0; i < 256; ++i) {
        builder.literal(static_cast<u8>(i));
    }
    Block block = block_from_tokens(2, builder.tokens);
    block.main_lengths.assign(kMainSymbols, 0);
    for (u32 i = 0; i < 256; ++i) {
        block.main_lengths[i] = 12;
    }
    for (u32 i = 256; i < 271; ++i) {
        block.main_lengths[i] = 4;
    }
    check_single_entry(make_entry("wide.bin", builder.data), {block});
}

void every_position_slot() {
    TokenBuilder builder;
    u32 seed = 0x1234567u;
    for (u32 i = 0; i < 256; ++i) {
        builder.literal(static_cast<u8>(next_random(seed) >> 24));
    }
    builder.repeat(4);
    while (builder.data.size() <= 65535u + 300u) {
        builder.match(258, 256);
        builder.literal(static_cast<u8>(next_random(seed) >> 24));
    }
    builder.match(5, 1000);
    builder.repeat(7);
    for (u32 slot = 1; slot < 32; ++slot) {
        builder.match(3, kBase[slot]);
        const u32 max_footer = (1u << kFooterBits[slot]) - 1u;
        if (max_footer != 0) {
            builder.match(4, kBase[slot] + max_footer);
        }
    }
    check_single_plan(builder, 2);
}

void every_length_slot() {
    TokenBuilder builder;
    for (u32 i = 0; i < 16; ++i) {
        builder.literal(static_cast<u8>('A' + i));
    }
    for (u32 slot = 0; slot < 16; ++slot) {
        const u32 min_len = kBase[slot] + 3u;
        const u32 max_len = kBase[slot] + (1u << kFooterBits[slot]) - 1u + 3u;
        builder.match(min_len, 8);
        builder.match(max_len, 8);
    }
    CHECK_EQ(kBase[15] + (1u << kFooterBits[15]) - 1u + 3u, 258u);
    check_single_plan(builder, 2);
}

void aligned_block() {
    TokenBuilder builder;
    u32 seed = 42u;
    for (u32 i = 0; i < 256; ++i) {
        builder.literal(static_cast<u8>(next_random(seed) >> 24));
    }
    for (u32 a = 0; a < 8; ++a) {
        builder.match(3u + a, 16u + a);
    }
    builder.match(17, 32u + (1u << 3) + 3u);
    builder.match(258, 256u + (2u << 3) + 5u);
    builder.match(9, 5);
    const auto aligned = aligned_lengths_for_tokens(builder.tokens);
    CHECK_EQ(aligned.size(), 8u);
    CHECK(kraft_complete(aligned));
    for (const u8 len : aligned) {
        CHECK(len > 0);
    }
    check_single_plan(builder, 3);
}

void type1_reuses_tree() {
    TokenBuilder builder;
    for (u32 i = 0; i < 8; ++i) {
        builder.literal(static_cast<u8>('A' + i));
    }
    const usize mark = builder.mark();
    for (u32 i = 0; i < 4; ++i) {
        builder.literal(static_cast<u8>('A' + i));
    }
    const Block first = block_from_tokens(2, token_slice(builder.tokens, 0, mark));
    const Block second = block_from_tokens(1, token_slice(builder.tokens, mark));
    check_single_entry(make_entry("reuse.bin", builder.data), {first, second});
}

void repeat_carries_across_blocks() {
    TokenBuilder builder;
    for (u32 i = 0; i < 6; ++i) {
        builder.literal(static_cast<u8>('A' + i));
    }
    builder.match(3, 5);
    builder.repeat(5);
    const usize mark = builder.mark();
    builder.repeat(5);
    builder.literal('A');
    const Block first = block_from_tokens(2, token_slice(builder.tokens, 0, mark));
    const Block second = block_from_tokens(1, token_slice(builder.tokens, mark));
    check_single_entry(make_entry("carry.bin", builder.data), {first, second});
}

void type2_and_type1_after_aligned() {
    {
        TokenBuilder builder;
        u32 seed = 99u;
        for (u32 i = 0; i < 64; ++i) {
            builder.literal(static_cast<u8>(next_random(seed) >> 24));
        }
        builder.match(3, 18);
        const usize first_end = builder.mark();
        builder.literal('p');
        builder.literal('q');
        builder.literal('r');
        builder.literal('s');
        builder.match(5, 22);
        const usize second_end = builder.mark();
        builder.literal('p');
        builder.literal('q');
        builder.match(5, 21);
        Block first = block_from_tokens(3, token_slice(builder.tokens, 0, first_end));
        const Block second = block_from_tokens(2, token_slice(builder.tokens, first_end,
                                                              second_end));
        const Block third = block_from_tokens(1, token_slice(builder.tokens, second_end));
        check_single_entry(make_entry("after3.bin", builder.data), {first, second, third});
    }
    {
        TokenBuilder builder;
        for (u32 i = 0; i < 32; ++i) {
            builder.literal(static_cast<u8>('a' + (i % 26)));
        }
        builder.match(3, 17);
        const usize mark = builder.mark();
        builder.literal('a');
        builder.match(3, 22);
        const Block first = block_from_tokens(3, token_slice(builder.tokens, 0, mark));
        const Block second = block_from_tokens(1, token_slice(builder.tokens, mark));
        check_single_entry(make_entry("reuse3.bin", builder.data), {first, second});
    }
}

std::vector<u8> zero_lengths() {
    return std::vector<u8>(kMainSymbols, 0);
}

bool has_op(const std::vector<PretreeOp>& ops, u8 symbol, u8 count) {
    for (const PretreeOp& op : ops) {
        if (op.symbol == symbol && op.count == count) {
            return true;
        }
    }
    return false;
}

void pretree_zero_runs_first_section() {
    const auto prev = zero_lengths();
    struct Case {
        u32 zeros;
        u8 symbol;
    };
    const Case cases[] = {{4, 17}, {19, 17}, {20, 18}, {51, 18}};
    for (const Case& c : cases) {
        std::vector<u8> tree = zero_lengths();
        const u32 a = 10;
        const u32 b = a + c.zeros + 1;
        tree[a] = 1;
        tree[b] = 1;
        CHECK(kraft_complete(tree));
        const auto ops = pretree_ops(prev, tree, 0, 256, RunPolicy::Runs);
        CHECK(has_op(ops, c.symbol, static_cast<u8>(c.zeros)));
        TokenBuilder builder;
        builder.literal(static_cast<u8>(b));
        Block block = block_from_tokens(2, builder.tokens);
        block.main_lengths = tree;
        block.runs = RunPolicy::Runs;
        check_single_entry(make_entry("runs1.bin", builder.data), {block});
    }
}

void pretree_zero_runs_second_section() {
    struct Case {
        u32 zeros;
        u8 symbol;
        u32 match_length;
        u32 match_distance;
    };
    const Case cases[] = {
        {3, 17, 3, 3}, {18, 17, 3, 512}, {19, 18, 3, 768}, {82, 18, 5, 512},
    };
    for (const Case& c : cases) {
        std::vector<u8> tree = zero_lengths();
        const u32 match_symbol = 256u + c.zeros;
        CHECK_EQ(encode_match(Token::match(c.match_length, c.match_distance)).main_symbol,
                 match_symbol);
        tree[65] = 1;
        tree[match_symbol] = 1;
        CHECK(kraft_complete(tree));
        TokenBuilder builder;
        for (u32 i = 0; i < 1024; ++i) {
            builder.literal(65);
        }
        const usize mark = builder.mark();
        builder.match(c.match_length, c.match_distance);
        const Block first = block_from_tokens(2, token_slice(builder.tokens, 0, mark));
        Block second = block_from_tokens(2, token_slice(builder.tokens, mark));
        second.main_lengths = tree;
        second.runs = RunPolicy::Runs;
        const auto prev = main_lengths_for_tokens(first.tokens);
        const auto ops = pretree_ops(prev, tree, 256, 512, RunPolicy::Runs);
        CHECK(has_op(ops, c.symbol, static_cast<u8>(c.zeros)));
        check_single_entry(make_entry("runs2.bin", builder.data), {first, second});
    }
}

void pretree_run_19_first_section() {
    const auto prev = zero_lengths();
    for (const u32 r : {4u, 5u}) {
        std::vector<u8> tree = zero_lengths();
        for (u32 i = 0; i < r; ++i) {
            tree[20 + i] = 3;
        }
        const u32 rest[] = {97, 50, 52, 54, 56};
        for (u32 i = 0; i < 8 - r; ++i) {
            tree[rest[i]] = 3;
        }
        CHECK(kraft_complete(tree));
        const auto ops = pretree_ops(prev, tree, 0, 256, RunPolicy::Runs);
        CHECK(has_op(ops, 19, static_cast<u8>(r)));
        TokenBuilder builder;
        builder.literal(97);
        Block block = block_from_tokens(2, builder.tokens);
        block.main_lengths = tree;
        block.runs = RunPolicy::Runs;
        check_single_entry(make_entry("run19a.bin", builder.data), {block});
    }
}

void pretree_run_19_second_section() {
    for (const u32 r : {3u, 4u}) {
        std::vector<u8> tree = zero_lengths();
        for (u32 i = 0; i < r; ++i) {
            tree[300 + i] = 3;
        }
        const u32 rest[] = {257, 400, 402, 404, 406};
        for (u32 i = 0; i < 8 - r; ++i) {
            tree[rest[i]] = 3;
        }
        CHECK(kraft_complete(tree));
        CHECK_EQ(encode_match(Token::match(7, 256)).main_symbol, 400u);
        TokenBuilder builder;
        for (u32 i = 0; i < 260; ++i) {
            builder.literal(static_cast<u8>(97 + (i % 4)));
        }
        const usize mark = builder.mark();
        builder.match(7, 256);
        const Block first = block_from_tokens(2, token_slice(builder.tokens, 0, mark));
        Block second = block_from_tokens(2, token_slice(builder.tokens, mark));
        second.main_lengths = tree;
        second.runs = RunPolicy::Runs;
        const auto prev = main_lengths_for_tokens(first.tokens);
        const auto ops = pretree_ops(prev, tree, 256, 512, RunPolicy::Runs);
        CHECK(has_op(ops, 19, static_cast<u8>(r)));
        check_single_entry(make_entry("run19b.bin", builder.data), {first, second});
    }
}

void pretree_max_run_caps() {
    const auto zeros = zero_lengths();
    const auto capped = pretree_ops(zeros, zeros, 256, 512, RunPolicy::Runs, 10);
    u32 positions = 0;
    for (const PretreeOp& op : capped) {
        CHECK(op.count <= 10);
        positions += op.count;
    }
    CHECK_EQ(positions, 512u);
    const auto plain = pretree_ops(zeros, zeros, 256, 512, RunPolicy::None);
    CHECK_EQ(plain.size(), 512u);
}

void merged_group_and_directory() {
    Entry first = make_entry("one.txt", seeded_bytes(500, 5u), 0x47,
                             pack_date(1999, 6, 24, 20, 30, 30), "first");
    Entry empty = make_entry("empty.bin", {}, 0x0F, pack_date(2001, 2, 3, 4, 5, 6), "empty");
    Entry third = make_entry("three.txt", seeded_bytes(300, 6u), 0xE7,
                             pack_date(2010, 8, 9, 10, 11, 12), "third");
    const std::vector<Entry> group = {first, empty, third};
    const std::vector<u8> packed = compress(group_data(group));
    std::vector<u8> archive = info_header();
    append_merged_group(archive, group, packed);
    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index), ArchiveError::None);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 3u);
    CHECK_EQ(index.streams.size(), 1u);
    const ArchiveStream& stream = index.streams[0];
    CHECK_EQ(stream.pack_mode, 2u);
    CHECK_EQ(stream.size, 800u);
    CHECK_EQ(stream.packed_size, packed.size());
    SpanSource source(archive.data(), archive.size());
    std::vector<u8> at_stream(packed.size());
    CHECK_EQ(source.read(stream.data_offset, at_stream.data(), static_cast<u32>(packed.size())),
             ArchiveSource::Status::Ok);
    CHECK(at_stream == packed);
    const u32 offsets[] = {0, 500, 500};
    for (u32 i = 0; i < 3; ++i) {
        const ArchiveItem& item = index.items[i];
        CHECK_EQ(item.stream, 0u);
        CHECK_EQ(item.stream_offset, offsets[i]);
        CHECK(!item.directory);
        CHECK_EQ(item.crc, crc32(group[i].data.data(), group[i].data.size()));
    }
    const std::vector<u8> out = decode_exact(archive, stream, stream.size, 37);
    for (u32 i = 0; i < 3; ++i) {
        const ArchiveItem& item = index.items[i];
        const u8* part = out.data() + item.stream_offset;
        CHECK(std::equal(group[i].data.begin(), group[i].data.end(), part));
        CHECK_EQ(crc32(part, item.size), item.crc);
    }

    std::vector<u8> with_dir = info_header();
    const Entry stored = make_entry("raw.bin", seeded_bytes(40, 9u), 0x01,
                                    pack_date(1999, 1, 2, 3, 4, 5), "raw");
    append_stored(with_dir, stored);
    const Entry directory = make_entry("sub/", {}, 0x0F, pack_date(2000, 1, 1, 0, 0, 0), "dir");
    append_directory(with_dir, directory);
    const Entry compressed = make_entry("comp.bin", seeded_bytes(200, 10u), 0x8F,
                                        pack_date(2020, 12, 31, 23, 59, 59), "comp");
    const std::vector<u8> comp_packed = compress(compressed.data);
    append_stream(with_dir, compressed, comp_packed);
    ArchiveIndex dir_index;
    CHECK_EQ(parse_data(with_dir, dir_index), ArchiveError::None);
    CHECK_EQ(dir_index.items.size(), 3u);
    CHECK_EQ(dir_index.streams.size(), 2u);
    CHECK_EQ(dir_index.items[0].stream, 0u);
    CHECK_EQ(dir_index.streams[0].pack_mode, 0u);
    CHECK_EQ(dir_index.items[1].stream, kNoStream);
    CHECK(dir_index.items[1].directory);
    CHECK_EQ(dir_index.items[1].size, 0u);
    CHECK(path_text(dir_index, dir_index.items[1]) == "sub/");
    CHECK(note_text(dir_index, dir_index.items[1]) == "dir");
    CHECK_EQ(dir_index.items[2].stream, 1u);
    CHECK_EQ(dir_index.streams[1].pack_mode, 2u);
    CHECK_EQ(dir_index.items[2].stream_offset, 0u);
    const std::vector<u8> comp_out =
        decode_exact(with_dir, dir_index.streams[1], dir_index.items[2].size, 11);
    CHECK(comp_out == compressed.data);

    const Entry open_member = make_entry("open.bin", {5, 6, 7});
    std::vector<u8> open_after = info_header();
    append_stored(open_after, stored);
    append_entry_header(open_after, open_member, 0, 2, 1);
    ArchiveIndex open_index;
    CHECK_EQ(parse_data(open_after, open_index), ArchiveError::None);
    CHECK(open_index.damaged);
    CHECK_EQ(open_index.damaged_after, 1u);
    CHECK_EQ(open_index.items.size(), 1u);
    CHECK(path_text(open_index, open_index.items[0]) == "raw.bin");

    std::vector<u8> open_first = info_header();
    append_entry_header(open_first, open_member, 0, 2, 1);
    ArchiveIndex first_index;
    CHECK_EQ(parse_data(open_first, first_index), ArchiveError::Damaged);
    CHECK_EQ(first_index.damaged_after, 0u);
    CHECK(first_index.items.empty());
}

void merged_flag_03() {
    const std::vector<Entry> group = {make_entry("a", seeded_bytes(50, 21u)),
                                      make_entry("b", seeded_bytes(50, 22u))};
    const std::vector<u8> packed = compress(group_data(group));
    std::vector<u8> archive = info_header();
    append_merged_group(archive, group, packed);
    ArchiveIndex baseline;
    CHECK_EQ(parse_data(archive, baseline), ArchiveError::None);
    CHECK(!baseline.damaged);
    CHECK_EQ(baseline.items.size(), 2u);
    CHECK_EQ(baseline.streams.size(), 1u);
    CHECK_EQ(baseline.items[0].stream, baseline.items[1].stream);
    CHECK_EQ(baseline.streams[0].size, 100u);

    const usize first_header = 10;
    const usize second_header = first_header + 31 + 1;
    std::vector<u8> patched = archive;
    patched[first_header + 12] = 0x03;
    set_header_crc_at(patched, first_header);
    patched[second_header + 12] = 0x03;
    set_header_crc_at(patched, second_header);
    ArchiveIndex index;
    CHECK_EQ(parse_data(patched, index), ArchiveError::None);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 2u);
    CHECK_EQ(index.streams.size(), 1u);
    CHECK_EQ(index.items[0].stream, index.items[1].stream);
    CHECK_EQ(index.streams[0].packed_size, packed.size());
    CHECK_EQ(index.streams[0].size, 100u);
    CHECK_EQ(index.streams[0].data_offset, baseline.streams[0].data_offset);
}

void window_wrap_and_max_distance() {
    {
        TokenBuilder builder;
        u32 seed = 0xABCDEF01u;
        for (u32 i = 0; i < 256; ++i) {
            builder.literal(static_cast<u8>(next_random(seed) >> 24));
        }
        while (builder.data.size() <= 65535u) {
            builder.match(258, 256);
        }
        builder.match(258, 65535);
        const usize target = 200u * 1024u;
        while (builder.data.size() < target) {
            const u32 remaining = static_cast<u32>(target - builder.data.size());
            if (remaining < 3) {
                builder.literal(static_cast<u8>(next_random(seed) >> 24));
                continue;
            }
            builder.match(std::min<u32>(258u, remaining), 65535);
        }
        CHECK_EQ(builder.data.size(), target);
        check_single_plan(builder, 2);
    }
    {
        TokenBuilder builder;
        u32 seed = 0x13579BDFu;
        for (u32 i = 0; i < 256; ++i) {
            builder.literal(static_cast<u8>(next_random(seed) >> 24));
        }
        while (builder.data.size() + 258u <= 65535u) {
            builder.match(258, 256);
        }
        const u32 remaining = 65535u - static_cast<u32>(builder.data.size());
        CHECK(remaining >= 3u);
        builder.match(remaining, 256);
        CHECK_EQ(builder.data.size(), 65535u);
        builder.match(3, 65535);
        check_single_plan(builder, 2);
    }
}

void damage_cases() {
    {
        std::vector<u8> base = info_header();
        append_stored(base, make_entry("one", {1, 2, 3, 4}));
        append_stored(base, make_entry("two", {5, 6, 7, 8}));
        ArchiveIndex ok;
        CHECK_EQ(parse_data(base, ok), ArchiveError::None);
        CHECK_EQ(ok.items.size(), 2u);

        std::vector<u8> bad_first = base;
        bad_first[10] ^= 0x01;
        ArchiveIndex first_index;
        const ArchiveError first_error = parse_data(bad_first, first_index);
        CHECK(first_error == ArchiveError::Damaged || first_error == ArchiveError::NotArchive);
        CHECK_EQ(first_index.items.size(), 0u);

        const usize second_header = 10 + 31 + 3 + 4;
        std::vector<u8> bad_second = base;
        bad_second[second_header] ^= 0x01;
        ArchiveIndex second_index;
        CHECK_EQ(parse_data(bad_second, second_index), ArchiveError::None);
        CHECK(second_index.damaged);
        CHECK_EQ(second_index.damaged_after, 1u);
        CHECK_EQ(second_index.items.size(), 1u);
        CHECK(path_text(second_index, second_index.items[0]) == "one");
    }
    {
        const Entry entry = make_entry("data.bin", {10, 20, 30, 40});
        std::vector<u8> archive = info_header();
        append_stored(archive, entry);
        ArchiveIndex index;
        CHECK_EQ(parse_data(archive, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        CHECK_EQ(item.crc, crc32(entry.data.data(), entry.data.size()));
        std::vector<u8> flipped = archive;
        flipped[stream.data_offset] ^= 0x01;
        ArchiveIndex flipped_index;
        CHECK_EQ(parse_data(flipped, flipped_index), ArchiveError::None);
        SpanSource source(flipped.data(), flipped.size());
        std::vector<u8> bytes(item.size);
        CHECK_EQ(source.read(stream.data_offset, bytes.data(), item.size),
                 ArchiveSource::Status::Ok);
        CHECK(crc32(bytes.data(), bytes.size()) != flipped_index.items[0].crc);
    }
    {
        // A match before the first byte reads the zeroed window.
        const std::vector<Token> tokens = {Token::literal('a'), Token::match(3, 2)};
        Block block = block_from_tokens(2, tokens);
        const std::vector<u8> expected = {'a', 0, 'a', 0};
        std::vector<u8> archive = info_header();
        append_stream(archive, make_entry("zero-window.bin", expected), encode_blocks({block}));
        ArchiveIndex index;
        CHECK_EQ(parse_data(archive, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        SpanSource source(archive.data(), archive.size());
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        CHECK_EQ(decoder.read(out.data(), item.size), item.size);
        CHECK_EQ(decoder.status(), LzxStatus::Ok);
        CHECK(out == expected);
    }
    {
        const std::vector<Token> tokens = {Token::literal('b'), Token::match(3, 65535)};
        Block block = block_from_tokens(2, tokens);
        const std::vector<u8> expected = {'b', 0, 0, 0};
        std::vector<u8> archive = info_header();
        append_stream(archive, make_entry("far-dist.bin", expected),
                      encode_blocks({block}));
        ArchiveIndex index;
        CHECK_EQ(parse_data(archive, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        SpanSource source(archive.data(), archive.size());
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        CHECK_EQ(decoder.read(out.data(), item.size), item.size);
        CHECK_EQ(decoder.status(), LzxStatus::Ok);
        CHECK(out == expected);
    }
    {
        std::vector<Token> tokens(10, Token::literal('z'));
        Block block = block_from_tokens(2, tokens);
        std::vector<u8> archive = info_header();
        append_stream(archive, make_entry("long-block.bin", {'z', 'z', 'z'}),
                      encode_blocks({block}));
        ArchiveIndex index;
        CHECK_EQ(parse_data(archive, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        SpanSource source(archive.data(), archive.size());
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        u32 got = 0;
        while (got < item.size) {
            const u32 n = decoder.read(out.data() + got, item.size - got);
            if (n == 0) {
                break;
            }
            got += n;
        }
        CHECK_EQ(decoder.status(), LzxStatus::Damaged);
    }
    for (const u8 type : {static_cast<u8>(0), static_cast<u8>(5)}) {
        Block block;
        block.type = type;
        block.tokens = {Token::literal('q')};
        std::vector<u8> archive = info_header();
        append_stream(archive, make_entry("bad-type.bin", {'q'}), encode_blocks({block}));
        ArchiveIndex index;
        CHECK_EQ(parse_data(archive, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        SpanSource source(archive.data(), archive.size());
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        u32 got = 0;
        while (got < item.size) {
            const u32 n = decoder.read(out.data() + got, item.size - got);
            if (n == 0) {
                break;
            }
            got += n;
        }
        CHECK_EQ(decoder.status(), LzxStatus::Damaged);
        CHECK(!decoder.finished());
    }
    {
        TokenBuilder builder;
        for (u32 i = 0; i < 24; ++i) {
            builder.literal(static_cast<u8>('a' + (i % 26)));
        }
        std::vector<u8> full = info_header();
        append_stream(full, make_entry("small.bin", builder.data),
                      encode_blocks({block_from_tokens(2, builder.tokens)}));
        for (usize cut = 0; cut <= full.size(); ++cut) {
            std::vector<u8> part(full.begin(), full.begin() + static_cast<long>(cut));
            SpanSource source(part.data(), part.size());
            ArchiveIndex index;
            const ArchiveError error = lzx_parse(source, DosStamp{0u, 0u, 0u}, index);
            CHECK(error == ArchiveError::None || error == ArchiveError::Damaged ||
                  error == ArchiveError::NotArchive || error == ArchiveError::Source);
            if (error != ArchiveError::None) {
                continue;
            }
            for (u32 i = 0; i < index.items.size(); ++i) {
                const ArchiveItem& item = index.items[i];
                if (item.stream == kNoStream) {
                    continue;
                }
                const ArchiveStream& stream = index.streams[item.stream];
                CHECK_EQ(stream.pack_mode, 2u);
                SpanSource decode_source(part.data(), part.size());
                LzxDecoder decoder;
                decoder.start(decode_source, stream.data_offset, stream.packed_size, item.size);
                std::vector<u8> out(item.size);
                u32 got = 0;
                while (got < item.size) {
                    const u32 n = decoder.read(out.data() + got, item.size - got);
                    if (n == 0) {
                        break;
                    }
                    got += n;
                }
                if (decoder.status() == LzxStatus::Ok) {
                    CHECK_EQ(got, item.size);
                    CHECK(decoder.finished());
                    CHECK_EQ(crc32(out.data(), got), item.crc);
                    CHECK(std::equal(out.begin(), out.begin() + static_cast<long>(got),
                                     builder.data.begin()));
                } else {
                    CHECK_EQ(decoder.status(), LzxStatus::Damaged);
                }
            }
        }
    }
}

class CountingSource final : public ArchiveSource {
public:
    CountingSource(const u8* data, u64 size) : inner_(data, size) {}

    u64 size() const override { return inner_.size(); }
    Status read(u64 pos, u8* dst, u32 n) override {
        ++reads;
        max_read = n > max_read ? n : max_read;
        return inner_.read(pos, dst, n);
    }
    bool present() const override { return inner_.present(); }
    void describe(char* out, u32 cap) const override { inner_.describe(out, cap); }
    bool date(DosStamp& out) const override { return inner_.date(out); }
    void set_present(bool present) { inner_.set_present(present); }

    u32 reads = 0;
    u32 max_read = 0;

private:
    SpanSource inner_;
};

class ErrorSource final : public ArchiveSource {
public:
    explicit ErrorSource(u64 size) : size_(size) {}

    u64 size() const override { return size_; }
    Status read(u64, u8*, u32) override { return Status::Error; }
    bool present() const override { return true; }
    void describe(char* out, u32 cap) const override {
        if (out == nullptr || cap == 0) {
            return;
        }
        out[0] = 'e';
        if (cap > 1) {
            out[1] = '\0';
        }
    }
    bool date(DosStamp&) const override { return false; }

private:
    u64 size_;
};

void source_failures() {
    TokenBuilder builder;
    builder.literal('x');
    builder.literal('y');
    builder.literal('z');
    std::vector<u8> archive = info_header();
    append_stream(archive, make_entry("s.bin", builder.data),
                  encode_blocks({block_from_tokens(2, builder.tokens)}));
    {
        SpanSource absent(archive.data(), archive.size());
        absent.set_present(false);
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(absent, DosStamp{0u, 0u, 0u}, index), ArchiveError::Source);
    }
    {
        ErrorSource error(archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(error, DosStamp{0u, 0u, 0u}, index), ArchiveError::Source);
    }
    {
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        source.set_present(false);
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        const u32 got = decoder.read(out.data(), item.size);
        CHECK_EQ(got, 0u);
        CHECK_EQ(decoder.status(), LzxStatus::Gone);
    }
    {
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        const ArchiveStream& stream = index.streams[item.stream];
        ErrorSource error(archive.size());
        LzxDecoder decoder;
        decoder.start(error, stream.data_offset, stream.packed_size, item.size);
        std::vector<u8> out(item.size);
        const u32 got = decoder.read(out.data(), item.size);
        CHECK_EQ(got, 0u);
        CHECK_EQ(decoder.status(), LzxStatus::SourceError);
    }
}

u32 date_word(u32 day, u32 month, u32 code, u32 hour, u32 minute, u32 second) {
    return (day << 27) | ((month - 1u) << 23) | (code << 17) | (hour << 12) |
           (minute << 6) | second;
}

u32 year_for_code(u32 code) {
    if (code <= 7u) {
        return code + 2034u;
    }
    if (code <= 29u) {
        return code + 1970u;
    }
    if (code <= 57u) {
        return code + 1976u;
    }
    return code + 1942u;
}

bool same_stamp(const DosStamp& a, const DosStamp& b) {
    return a.days == b.days && a.minutes == b.minutes && a.ticks == b.ticks;
}

void dates_and_protection() {
    const DosStamp fallback{111u, 222u, 333u};
    const u32 codes[] = {8, 29, 30, 57, 58, 63, 0, 7};
    for (const u32 code : codes) {
        const u32 year = year_for_code(code);
        {
            const DosStamp got = lzx_date(date_word(1, 1, code, 0, 0, 0), fallback);
            const DosStamp expected =
                dos_stamp_from_civil(CivilTime{year, 1, 1, 0, 0, 0});
            CHECK(same_stamp(got, expected));
        }
        {
            const DosStamp got = lzx_date(date_word(31, 12, code, 23, 59, 59), fallback);
            const DosStamp expected =
                dos_stamp_from_civil(CivilTime{year, 12, 31, 23, 59, 59});
            CHECK(same_stamp(got, expected));
        }
    }
    const u32 invalid[] = {
        date_word(1, 13, 8, 0, 0, 0),
        date_word(0, 1, 8, 0, 0, 0),
        date_word(1, 1, 8, 24, 0, 0),
        date_word(1, 1, 8, 0, 60, 0),
        date_word(1, 1, 8, 0, 0, 60),
    };
    for (const u32 packed : invalid) {
        CHECK(same_stamp(lzx_date(packed, fallback), fallback));
    }

    struct ProtectionCase {
        u8 attribute;
        u32 protection;
    };
    const ProtectionCase protection[] = {
        {0x01, 0x07}, {0x05, 0x06}, {0x07, 0x02}, {0x09, 0x05}, {0x0B, 0x01},
        {0x0F, 0x00}, {0x17, 0x12}, {0x1F, 0x10}, {0x47, 0x42}, {0x4F, 0x40},
        {0x8F, 0x20}, {0xCF, 0x60}, {0xE7, 0xE2},
    };
    for (const ProtectionCase& c : protection) {
        CHECK_EQ(lzx_protection(c.attribute), c.protection);
    }
}

void header_fields() {
    const DosStamp fallback{900u, 800u, 700u};
    std::vector<u8> archive = info_header();
    const Entry notes = make_entry("notes.txt", seeded_bytes(120, 31u), 0x47,
                                   pack_date(1999, 6, 24, 20, 30, 30), "comment one");
    const std::vector<u8> notes_packed = compress(notes.data);
    append_stream(archive, notes, notes_packed);
    const Entry raw = make_entry("raw.dat", seeded_bytes(64, 32u), 0x8F,
                                 pack_date(2006, 1, 1, 0, 0, 0));
    append_stored(archive, raw);
    const Entry m1 = make_entry("m1", seeded_bytes(80, 33u), 0x01,
                                pack_date(2010, 8, 9, 10, 11, 12), "m1 note");
    const Entry m2 = make_entry("m2", seeded_bytes(40, 34u), 0xE7,
                                pack_date(2020, 2, 29, 23, 59, 59), "m2 note");
    const std::vector<Entry> members = {m1, m2};
    const std::vector<u8> group_packed = compress(group_data(members));
    append_merged_group(archive, members, group_packed);
    const Entry folder = make_entry("folder/", {}, 0x0F, pack_date(2034, 1, 1, 0, 0, 0),
                                    "dir note");
    append_directory(archive, folder);
    const Entry bad_date = make_entry("baddate.bin", {9, 8, 7, 6}, 0x0F,
                                      date_word(0, 1, 8, 0, 0, 0));
    append_stored(archive, bad_date);

    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index, fallback), ArchiveError::None);
    CHECK(!index.damaged);
    CHECK_EQ(index.format, ArchiveFormat::Lzx);
    CHECK_EQ(index.items.size(), 6u);
    CHECK_EQ(index.streams.size(), 4u);

    const ArchiveItem& notes_item = index.items[0];
    CHECK(path_text(index, notes_item) == "notes.txt");
    CHECK(note_text(index, notes_item) == "comment one");
    CHECK_EQ(notes_item.size, 120u);
    CHECK_EQ(notes_item.protection, lzx_protection(0x47));
    CHECK_EQ(notes_item.protection, 0x42u);
    CHECK(same_stamp(notes_item.date,
                     dos_stamp_from_civil(CivilTime{1999, 6, 24, 20, 30, 30})));
    CHECK_EQ(notes_item.crc, crc32(notes.data.data(), notes.data.size()));
    CHECK_EQ(notes_item.stream, 0u);
    CHECK_EQ(notes_item.stream_offset, 0u);
    CHECK(!notes_item.directory);

    const ArchiveItem& raw_item = index.items[1];
    CHECK(path_text(index, raw_item) == "raw.dat");
    CHECK(note_text(index, raw_item).empty());
    CHECK_EQ(raw_item.size, 64u);
    CHECK_EQ(raw_item.protection, lzx_protection(0x8F));
    CHECK_EQ(raw_item.protection, 0x20u);
    CHECK(same_stamp(raw_item.date, dos_stamp_from_civil(CivilTime{2006, 1, 1, 0, 0, 0})));
    CHECK_EQ(raw_item.crc, crc32(raw.data.data(), raw.data.size()));
    CHECK_EQ(raw_item.stream, 1u);
    CHECK_EQ(raw_item.stream_offset, 0u);

    const ArchiveItem& m1_item = index.items[2];
    const ArchiveItem& m2_item = index.items[3];
    CHECK(path_text(index, m1_item) == "m1");
    CHECK(note_text(index, m1_item) == "m1 note");
    CHECK(path_text(index, m2_item) == "m2");
    CHECK(note_text(index, m2_item) == "m2 note");
    CHECK_EQ(m1_item.stream, 2u);
    CHECK_EQ(m2_item.stream, 2u);
    CHECK_EQ(m1_item.stream_offset, 0u);
    CHECK_EQ(m2_item.stream_offset, 80u);
    CHECK_EQ(m1_item.size, 80u);
    CHECK_EQ(m2_item.size, 40u);
    CHECK_EQ(m1_item.protection, lzx_protection(0x01));
    CHECK_EQ(m2_item.protection, lzx_protection(0xE7));
    CHECK(same_stamp(m1_item.date, dos_stamp_from_civil(CivilTime{2010, 8, 9, 10, 11, 12})));
    CHECK(same_stamp(m2_item.date, dos_stamp_from_civil(CivilTime{2020, 2, 29, 23, 59, 59})));
    CHECK_EQ(m1_item.crc, crc32(m1.data.data(), m1.data.size()));
    CHECK_EQ(m2_item.crc, crc32(m2.data.data(), m2.data.size()));

    const ArchiveItem& folder_item = index.items[4];
    CHECK(path_text(index, folder_item) == "folder/");
    CHECK(note_text(index, folder_item) == "dir note");
    CHECK(folder_item.directory);
    CHECK_EQ(folder_item.size, 0u);
    CHECK_EQ(folder_item.stream, kNoStream);
    CHECK(same_stamp(folder_item.date, dos_stamp_from_civil(CivilTime{2034, 1, 1, 0, 0, 0})));

    const ArchiveItem& bad_item = index.items[5];
    CHECK(path_text(index, bad_item) == "baddate.bin");
    CHECK(same_stamp(bad_item.date, fallback));
    CHECK_EQ(bad_item.stream, 3u);
    CHECK_EQ(bad_item.stream_offset, 0u);

    CHECK_EQ(index.streams[0].pack_mode, 2u);
    CHECK_EQ(index.streams[0].size, 120u);
    CHECK_EQ(index.streams[0].packed_size, notes_packed.size());
    CHECK_EQ(index.streams[1].pack_mode, 0u);
    CHECK_EQ(index.streams[1].size, 64u);
    CHECK_EQ(index.streams[1].packed_size, 64u);
    CHECK_EQ(index.streams[2].pack_mode, 2u);
    CHECK_EQ(index.streams[2].size, 120u);
    CHECK_EQ(index.streams[2].packed_size, group_packed.size());
    CHECK_EQ(index.streams[3].pack_mode, 0u);
    CHECK_EQ(index.streams[3].size, 4u);

    SpanSource source(archive.data(), archive.size());
    auto stream_bytes = [&](const ArchiveStream& stream, u32 len) {
        std::vector<u8> bytes(len);
        CHECK_EQ(source.read(stream.data_offset, bytes.data(), len), ArchiveSource::Status::Ok);
        return bytes;
    };
    CHECK(stream_bytes(index.streams[0], static_cast<u32>(notes_packed.size())) == notes_packed);
    CHECK(stream_bytes(index.streams[1], 64) == raw.data);
    CHECK(stream_bytes(index.streams[2], static_cast<u32>(group_packed.size())) == group_packed);
    CHECK(stream_bytes(index.streams[3], 4) == bad_date.data);

    const std::vector<u8> notes_out = decode_exact(archive, index.streams[0], 120, 29);
    CHECK(notes_out == notes.data);
    const std::vector<u8> group_out = decode_exact(archive, index.streams[2], 120, 23);
    CHECK(std::equal(m1.data.begin(), m1.data.end(), group_out.begin()));
    CHECK(std::equal(m2.data.begin(), m2.data.end(), group_out.begin() + 80));
}

void checkpoint_restore() {
    const u32 total = 300u * 1024u;
    TokenBuilder builder;
    u32 seed = 0xC0FFEEu;
    for (u32 i = 0; i < 256; ++i) {
        builder.literal(static_cast<u8>(next_random(seed) >> 24));
    }
    while (builder.data.size() < total) {
        const u32 remaining = total - static_cast<u32>(builder.data.size());
        if (remaining < 3) {
            builder.literal(static_cast<u8>(next_random(seed) >> 24));
            continue;
        }
        builder.match(std::min<u32>(258u, remaining), 256);
    }
    CHECK_EQ(builder.data.size(), total);
    std::vector<u8> archive = info_header();
    append_stream(archive, make_entry("big.bin", builder.data),
                  encode_blocks({block_from_tokens(2, builder.tokens)}));
    ArchiveIndex index;
    CHECK_EQ(parse_data(archive, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    const ArchiveStream& stream = index.streams[item.stream];
    CHECK_EQ(item.size, total);
    CHECK_EQ(LzxDecoder::state_bytes(), sizeof(LzxState));

    SpanSource source(archive.data(), archive.size());
    std::map<u32, LzxState> checkpoints;
    std::vector<u8> full(total);
    {
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, total);
        auto save = [&](u32 pos) {
            LzxState state;
            decoder.save(state);
            checkpoints[pos] = state;
        };
        save(0);
        u32 at = 0;
        u32 next_save = 4099;
        while (at < total) {
            u32 step = std::min<u32>(4096u, total - at);
            if (next_save > at && next_save - at < step) {
                step = next_save - at;
            }
            const u32 got = decoder.read(full.data() + at, step);
            CHECK_EQ(got, step);
            at += got;
            if (at == next_save) {
                save(at);
                next_save += 4099;
            }
        }
        CHECK(decoder.finished());
        CHECK_EQ(decoder.status(), LzxStatus::Ok);
    }
    CHECK(full == builder.data);
    {
        LzxDecoder decoder;
        decoder.start(source, stream.data_offset, stream.packed_size, total);
        const u32 before = 236;
        std::vector<u8> prefix(before);
        CHECK_EQ(decoder.read(prefix.data(), before), before);
        bool inside_match = false;
        for (u32 i = 0; i < 300; ++i) {
            u8 byte = 0;
            CHECK_EQ(decoder.read(&byte, 1), 1u);
            CHECK_EQ(byte, full[before + i]);
            LzxState state;
            decoder.save(state);
            checkpoints[decoder.position()] = state;
            if (state.match_length > 0) {
                inside_match = true;
            }
        }
        CHECK(inside_match);
    }
    for (const auto& entry : checkpoints) {
        const u32 pos = entry.first;
        const LzxState& state = entry.second;
        LzxDecoder decoder;
        CHECK(decoder.restore(source, stream.data_offset, stream.packed_size, total, state));
        CHECK_EQ(decoder.position(), pos);
        const u32 want = std::min<u32>(5000u, total - pos);
        std::vector<u8> chunk(want);
        u32 got = 0;
        while (got < want) {
            const u32 step = std::min<u32>(137u, want - got);
            const u32 n = decoder.read(chunk.data() + got, step);
            CHECK(n > 0);
            got += n;
        }
        CHECK(std::equal(chunk.begin(), chunk.end(), full.begin() + static_cast<long>(pos)));
        CHECK_EQ(decoder.status(), LzxStatus::Ok);
        if (pos + want == total) {
            CHECK(decoder.finished());
        }
    }
    std::mt19937 rng(0x5EED1234u);
    for (u32 i = 0; i < 200; ++i) {
        const u32 target = static_cast<u32>(rng() % total);
        auto it = checkpoints.upper_bound(target);
        CHECK(it != checkpoints.begin());
        --it;
        const u32 from = it->first;
        const LzxState& state = it->second;
        const u32 extra = 1u + static_cast<u32>(rng() % 4096u);
        const u32 end = std::min<u32>(total, target + extra);
        LzxDecoder decoder;
        CHECK(decoder.restore(source, stream.data_offset, stream.packed_size, total, state));
        CHECK_EQ(decoder.position(), from);
        std::vector<u8> part(end - from);
        u32 at = from;
        while (at < end) {
            const u32 cap = std::min<u32>(4096u, end - at);
            const u32 step = 1u + static_cast<u32>(rng() % cap);
            const u32 n = decoder.read(part.data() + (at - from), step);
            CHECK_EQ(n, step);
            at += n;
        }
        CHECK(std::equal(part.begin(), part.end(), full.begin() + static_cast<long>(from)));
        if (end == total) {
            CHECK(decoder.finished());
            CHECK_EQ(decoder.status(), LzxStatus::Ok);
        }
    }
    {
        const auto it = checkpoints.find(4099);
        CHECK(it != checkpoints.end());
        LzxState bad = it->second;
        std::fill(bad.main_lengths, bad.main_lengths + kMainSymbols, static_cast<u8>(0));
        bad.main_lengths[0] = 1;
        bad.main_lengths[1] = 1;
        bad.main_lengths[2] = 1;
        LzxDecoder decoder;
        CHECK(!decoder.restore(source, stream.data_offset, stream.packed_size, total, bad));
    }
}

void input_chunking() {
    const std::vector<u8> data = seeded_bytes(65536, 0x2222u);
    Strategy strategy;
    strategy.matches = false;
    const std::vector<u8> packed = compress(data, strategy);
    std::vector<u8> archive = info_header();
    append_stream(archive, make_entry("chunk.bin", data), packed);
    CountingSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    source.reads = 0;
    source.max_read = 0;
    const ArchiveItem& item = index.items[0];
    const ArchiveStream& stream = index.streams[item.stream];
    LzxDecoder decoder;
    decoder.start(source, stream.data_offset, stream.packed_size, item.size);
    std::vector<u8> out(item.size);
    u32 at = 0;
    while (at < item.size) {
        const u32 want = std::min<u32>(8192u, item.size - at);
        const u32 got = decoder.read(out.data() + at, want);
        CHECK_EQ(got, want);
        at += got;
    }
    CHECK(decoder.finished());
    CHECK_EQ(decoder.status(), LzxStatus::Ok);
    CHECK(out == data);
    CHECK(source.max_read <= LzxDecoder::kInputChunk);
    CHECK(source.reads > 0u);
    CHECK(source.reads <= static_cast<u32>(stream.packed_size / LzxDecoder::kInputChunk) + 3u);
    CHECK(source.reads < item.size / 16u);
}

}

int main() {
    sniff_and_info_header();
    stored_entry();
    literals_only();
    many_codes_of_one_length();
    every_position_slot();
    every_length_slot();
    aligned_block();
    type1_reuses_tree();
    repeat_carries_across_blocks();
    type2_and_type1_after_aligned();
    pretree_zero_runs_first_section();
    pretree_zero_runs_second_section();
    pretree_run_19_first_section();
    pretree_run_19_second_section();
    pretree_max_run_caps();
    merged_group_and_directory();
    merged_flag_03();
    window_wrap_and_max_distance();
    damage_cases();
    source_failures();
    dates_and_protection();
    header_fields();
    checkpoint_restore();
    input_chunking();
    return check::finish("test_lzx_archive");
}

