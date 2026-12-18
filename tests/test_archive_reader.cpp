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

#include "archive/archive_arena.hpp"
#include "archive/archive_cache.hpp"
#include "archive/archive_item.hpp"
#include "archive/archive_reader.hpp"
#include "archive/archive_source.hpp"
#include "archive/lha_header.hpp"
#include "archive/lha_stream.hpp"
#include "archive/lzx_header.hpp"
#include "check.hpp"
#include "dos_errors.hpp"
#include "crc32.hpp"
#include "dos_date.hpp"
#include "failing_memory.hpp"
#include "lzx_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace hombre;
using namespace lzx_test;

namespace {

std::vector<u8> load(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (f == nullptr) {
        return {};
    }
    CHECK(std::fseek(f, 0, SEEK_END) == 0);
    const long end = std::ftell(f);
    CHECK(end >= 0);
    std::rewind(f);
    const usize size = end > 0 ? static_cast<usize>(end) : 0;
    std::vector<u8> data(size);
    if (size > 0) {
        CHECK(std::fread(data.data(), 1, size, f) == size);
    }
    std::fclose(f);
    return data;
}

struct HeapBlocks {
    bool allow = true;
    u32 out = 0;
    u64 free_answer = 0;

    static u64 take(void* ctx) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        if (!blocks.allow) {
            return 0;
        }
        void* block = std::aligned_alloc(static_cast<usize>(ArchiveArena::kRunBytes),
                                         static_cast<usize>(ArchiveArena::kBlockBytes));
        if (block == nullptr) {
            return 0;
        }
        ++blocks.out;
        return static_cast<u64>(reinterpret_cast<usize>(block));
    }
    static void give(void* ctx, u64 phys) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        CHECK(phys != 0);
        std::free(reinterpret_cast<void*>(static_cast<usize>(phys)));
        --blocks.out;
    }
    static u8* at(void*, u64 phys) {
        return reinterpret_cast<u8*>(static_cast<usize>(phys));
    }
    static u64 free_bytes(void* ctx) {
        return static_cast<HeapBlocks*>(ctx)->free_answer;
    }
    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, &free_bytes};
    }
};

bool lha_method_is_stored(const char method[6]) {
    const char* const names[] = {"-lh0-", "-lz4-", "-pm0-"};
    for (const char* name : names) {
        u32 i = 0;
        while (i < 6 && method[i] == name[i]) {
            if (name[i] == '\0') {
                return true;
            }
            ++i;
        }
    }
    return false;
}

std::vector<u8> random_bytes(u32 count, u32 seed) {
    std::vector<u8> out(count);
    u32 state = seed;
    for (u32 i = 0; i < count; ++i) {
        state = state * 1664525u + 1013904223u;
        out[i] = static_cast<u8>(state >> 24);
    }
    return out;
}

std::vector<u8> compressible_bytes(u32 count, u32 seed) {
    std::vector<u8> out;
    out.reserve(count);
    u32 state = seed;
    auto next = [&state]() {
        state = state * 1664525u + 1013904223u;
        return state;
    };
    while (out.size() < count) {
        const u32 literals = 1u + next() % 60u;
        for (u32 i = 0; i < literals && out.size() < count; ++i) {
            out.push_back(static_cast<u8>(next() >> 24));
        }
        if (out.size() >= 512u && out.size() + 8u < count) {
            const u32 back = 1u + next() % 256u;
            const usize src = out.size() - 256u - back;
            u32 len = 16u + next() % 200u;
            if (out.size() + len > count) {
                len = count - static_cast<u32>(out.size());
            }
            for (u32 i = 0; i < len; ++i) {
                const u8 byte = out[src + i];
                out.push_back(byte);
            }
        }
    }
    return out;
}

Entry make_entry(const std::string& name, const std::vector<u8>& data) {
    Entry entry;
    entry.name = name;
    entry.data = data;
    return entry;
}

std::vector<u8> lha_reference(const std::vector<u8>& data, ArchiveIndex& index,
                              const ArchiveItem& item) {
    std::vector<u8> out(item.size);
    if (item.size == 0) {
        return out;
    }
    const ArchiveStream& stream = index.streams[item.stream];
    if (lha_method_is_stored(stream.method)) {
        const usize base = static_cast<usize>(stream.data_offset + item.stream_offset);
        for (u32 i = 0; i < item.size; ++i) {
            out[i] = data[base + i];
        }
        return out;
    }
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream decoder(arena);
        CHECK_EQ(decoder.open(index.streams[item.stream]), LhaStatus::Ok);
        u32 at = 0;
        while (at < item.size) {
            const u32 got = decoder.read(out.data() + at, item.size - at);
            CHECK(got > 0);
            at += got;
        }
        CHECK(decoder.finished());
        CHECK_EQ(decoder.crc(), static_cast<u16>(item.crc));
    }
    CHECK_EQ(blocks.out, 0u);
    return out;
}

void read_expect(ArchiveCache& cache, ArchiveReader& reader, u32 item, u32 pos, u32 n,
                 const std::vector<u8>& reference) {
    const u32 size = static_cast<u32>(reference.size());
    const u32 remaining = pos >= size ? 0u : size - pos;
    const u32 expect = n < remaining ? n : remaining;
    std::vector<u8> buf(n);
    u32 got = 0xFFFFFFFFu;
    const u32 error = reader.read(item, pos, buf.data(), n, got);
    CHECK_EQ(error, 0u);
    CHECK_EQ(got, expect);
    if (expect != 0) {
        CHECK(std::equal(buf.begin(),
                         buf.begin() + static_cast<std::vector<u8>::difference_type>(expect),
                         reference.begin() +
                             static_cast<std::vector<u8>::difference_type>(pos)));
    }
    CHECK_EQ(cache.pinned_count(), 0u);
    CHECK(cache.total_bytes() <= cache.current_budget());
}

void run_sequential(ArchiveCache& cache, ArchiveReader& reader, u32 item,
                    const std::vector<u8>& reference) {
    const u32 size = static_cast<u32>(reference.size());
    if (size == 0) {
        read_expect(cache, reader, item, 0, 100, reference);
        return;
    }
    u32 pos = 0;
    while (pos < size) {
        const u32 step = size - pos < 100u ? size - pos : 100u;
        read_expect(cache, reader, item, pos, step, reference);
        pos += step;
    }
}

void run_random(ArchiveCache& cache, ArchiveReader& reader, const std::vector<u32>& items,
                const std::vector<const std::vector<u8>*>& refs, u32 trials, u32 seed) {
    u32 rng = seed;
    auto next = [&rng]() {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };
    for (u32 trial = 0; trial < trials; ++trial) {
        const u32 which = next() % static_cast<u32>(items.size());
        const std::vector<u8>& reference = *refs[which];
        const u32 size = static_cast<u32>(reference.size());
        const u32 pos = size == 0 ? 0u : next() % (size + 1u);
        const u32 n = (trial & 1u) == 0
                          ? 1u + next() % 4096u
                          : (size == 0 ? 1u : 1u + next() % size);
        read_expect(cache, reader, items[which], pos, n, reference);
    }
}

enum class Pattern : u8 { Full, Sequential, Random };

void run_pattern(ArchiveSource& source, ArchiveIndex& index, u32 volume,
                 const std::vector<u32>& items,
                 const std::vector<const std::vector<u8>*>& refs,
                 const ArchiveReaderTuning& tuning, Pattern pattern, u32 trials, u32 seed) {
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, volume, source, index, tuning);
        CHECK(reader.init());
        switch (pattern) {
        case Pattern::Full:
            for (usize k = 0; k < items.size(); ++k) {
                read_expect(cache, reader, items[k], 0,
                            static_cast<u32>(refs[k]->size()), *refs[k]);
                CHECK(reader.check_state(items[k]) == ArchiveCheck::Good);
            }
            break;
        case Pattern::Sequential:
            for (usize k = 0; k < items.size(); ++k) {
                run_sequential(cache, reader, items[k], *refs[k]);
                CHECK(reader.check_state(items[k]) == ArchiveCheck::Good);
            }
            break;
        case Pattern::Random:
            run_random(cache, reader, items, refs, trials, seed);
            for (const u32 item : items) {
                CHECK(reader.check_state(item) != ArchiveCheck::Bad);
            }
            break;
        }
        CHECK(!reader.no_memory());
        CHECK(!reader.gone());
        ArchiveEventRecord record{};
        CHECK(!reader.take_event(record));
    }
    CHECK_EQ(blocks.out, 0u);
}

void run_lha_fixture(const char* path) {
    const std::vector<u8> data = load(path);
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.streams.size(), 1u);
    const ArchiveItem& item = index.items[0];
    const std::vector<u8> reference = lha_reference(data, index, item);
    const std::vector<u32> items = {0u};
    const std::vector<const std::vector<u8>*> refs = {&reference};
    const ArchiveReaderTuning tunings[2] = {ArchiveReaderTuning{512u, 512u},
                                            ArchiveReaderTuning{}};
    u32 seed = 0x51u + static_cast<u32>(data.size());
    for (const ArchiveReaderTuning& tuning : tunings) {
        run_pattern(source, index, 7u, items, refs, tuning, Pattern::Full, 0, 0);
        run_pattern(source, index, 7u, items, refs, tuning, Pattern::Sequential, 0, 0);
        run_pattern(source, index, 7u, items, refs, tuning, Pattern::Random, 30, seed);
        seed ^= 0x9E3779B9u;
    }
}

void decoder_bytes_reports_live_block() {
    {
        const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        SpanSource source(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        HeapBlocks blocks;
        {
            ArchiveArena arena(blocks.source());
            LhaStream stream(arena);
            CHECK_EQ(stream.decoder_bytes(), 0u);
            CHECK_EQ(stream.open(index.streams[index.items[0].stream]), LhaStatus::Ok);
            CHECK(stream.decoder_bytes() > 0u);
            stream.close();
            CHECK_EQ(stream.decoder_bytes(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh0.lzh");
        SpanSource source(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        HeapBlocks blocks;
        {
            ArchiveArena arena(blocks.source());
            LhaStream stream(arena);
            CHECK_EQ(stream.open(index.streams[index.items[0].stream]), LhaStatus::Ok);
            CHECK_EQ(stream.decoder_bytes(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
}

void lha_fixtures_read() {
    const char* const paths[] = {
        "tests/fixtures/lha/lha_amiga_122/lh0.lzh",
        "tests/fixtures/lha/lha_amiga_122/lh4.lzh",
        "tests/fixtures/lha/lha_amiga_122/lh5.lzh",
        "tests/fixtures/lha/lha_amiga_212/lh1.lzh",
        "tests/fixtures/lha/lha_amiga_212/lh6.lzh",
        "tests/fixtures/lha/explzh_723/h2_lh7.lzh",
        "tests/fixtures/lha/larc333/lz5.lzs",
        "tests/fixtures/lha/larc333/lz4.lzs",
        "tests/fixtures/lha/larc333/initial.lzs",
    };
    for (const char* path : paths) {
        run_lha_fixture(path);
    }
}

void lzx_fixtures_read() {
    const std::vector<u8> stored = random_bytes(5000, 11u);
    const std::vector<u8> big = compressible_bytes(300u * 1024u, 1234u);
    const std::vector<u8> group_a = compressible_bytes(80000u, 44u);
    const std::vector<u8> group_b;
    const std::vector<u8> group_c = compressible_bytes(124800u, 55u);
    const std::vector<Entry> group = {make_entry("g0.bin", group_a),
                                      make_entry("empty.bin", group_b),
                                      make_entry("g2.bin", group_c)};
    std::vector<u8> archive = info_header();
    append_stored(archive, make_entry("stored.bin", stored));
    append_stream(archive, make_entry("big.bin", big), compress(big));
    append_merged_group(archive, group, compress(group_data(group)));

    SpanSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 5u);
    CHECK_EQ(index.streams.size(), 3u);
    CHECK_EQ(index.items[2].stream, index.items[3].stream);
    CHECK_EQ(index.items[3].stream, index.items[4].stream);
    CHECK_EQ(index.items[2].stream_offset, 0u);
    CHECK_EQ(index.items[3].stream_offset, 80000u);
    CHECK_EQ(index.items[4].stream_offset, 80000u);

    const std::vector<u32> all_items = {0u, 1u, 2u, 3u, 4u};
    const std::vector<const std::vector<u8>*> all_refs = {&stored, &big, &group_a,
                                                          &group_b, &group_c};
    const std::vector<u32> group_items = {2u, 3u, 4u};
    const std::vector<const std::vector<u8>*> group_refs = {&group_a, &group_b, &group_c};
    const ArchiveReaderTuning tunings[2] = {ArchiveReaderTuning{4096u, 8192u},
                                            ArchiveReaderTuning{}};
    u32 seed = 0xC0FFEEu;
    for (const ArchiveReaderTuning& tuning : tunings) {
        run_pattern(source, index, 9u, all_items, all_refs, tuning, Pattern::Full, 0, 0);
        run_pattern(source, index, 9u, all_items, all_refs, tuning, Pattern::Sequential, 0,
                    0);
        run_pattern(source, index, 9u, all_items, all_refs, tuning, Pattern::Random, 25,
                    seed);
        run_pattern(source, index, 9u, group_items, group_refs, tuning, Pattern::Random, 20,
                    seed + 1u);
        seed ^= 0x9E3779B9u;
    }
}

struct EventTally {
    u32 crc_errors = 0;
    u32 damaged = 0;
    u32 other = 0;
};

EventTally take_events(ArchiveReader& reader, u32 item) {
    EventTally tally{};
    ArchiveEventRecord record{};
    while (reader.take_event(record)) {
        if (record.item != item) {
            ++tally.other;
        } else if (record.kind == ArchiveEvent::CrcError) {
            ++tally.crc_errors;
        } else if (record.kind == ArchiveEvent::DamagedData) {
            ++tally.damaged;
        } else {
            ++tally.other;
        }
    }
    return tally;
}

void check_corrupt_reads(ArchiveCache& cache, ArchiveReader& reader, u32 item, u32 size,
                         bool expect_bad) {
    std::vector<u8> buf(size);
    u32 got = 5;
    CHECK_EQ(reader.read(item, 0, buf.data(), size, got), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(got, 0u);
    const ArchiveCheck state = reader.check_state(item);
    CHECK(state == ArchiveCheck::Bad || (!expect_bad && state == ArchiveCheck::Unchecked));
    EventTally tally = take_events(reader, item);
    if (state == ArchiveCheck::Bad) {
        CHECK_EQ(tally.crc_errors, 1u);
        CHECK_EQ(tally.damaged, 0u);
    } else {
        CHECK_EQ(tally.crc_errors, 0u);
        CHECK_EQ(tally.damaged, 1u);
    }
    CHECK_EQ(tally.other, 0u);
    CHECK_EQ(cache.pinned_count(), 0u);
    CHECK(cache.total_bytes() <= cache.current_budget());

    got = 5;
    CHECK_EQ(reader.read(item, 0, buf.data(), size, got), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(got, 0u);
    tally = take_events(reader, item);
    CHECK_EQ(tally.crc_errors, 0u);
    CHECK_EQ(tally.damaged, 0u);
    CHECK_EQ(tally.other, 0u);
    CHECK_EQ(cache.pinned_count(), 0u);
    CHECK(cache.total_bytes() <= cache.current_budget());
    if (state == ArchiveCheck::Bad) {
        got = 5;
        CHECK_EQ(reader.read(item, size, buf.data(), 0, got), ERROR_NOT_A_DOS_DISK);
        CHECK_EQ(got, 0u);
    }
}

void stored_lha_corruption() {
    std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh0.lzh");
    SpanSource probe(data.data(), data.size());
    ArchiveIndex original;
    CHECK_EQ(lha_parse(probe, DosStamp{0u, 0u, 0u}, original), ArchiveError::None);
    CHECK_EQ(original.items.size(), 1u);
    const ArchiveStream& stream = original.streams[original.items[0].stream];
    data[static_cast<usize>(stream.data_offset) + 100u] ^= 0x01;
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 5u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        check_corrupt_reads(cache, reader, 0u, index.items[0].size, true);
    }
    CHECK_EQ(blocks.out, 0u);
}

void compressed_lha_corruption() {
    std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource probe(data.data(), data.size());
    ArchiveIndex original;
    CHECK_EQ(lha_parse(probe, DosStamp{0u, 0u, 0u}, original), ArchiveError::None);
    CHECK_EQ(original.items.size(), 1u);
    const ArchiveStream& stream = original.streams[original.items[0].stream];
    const usize middle =
        static_cast<usize>(stream.data_offset + stream.packed_size / 2u);
    data[middle] ^= 0x5A;
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 6u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        check_corrupt_reads(cache, reader, 0u, index.items[0].size, false);
    }
    CHECK_EQ(blocks.out, 0u);
}

void build_two_entry_lzx(std::vector<u8>& stored, std::vector<u8>& packed_data,
                         std::vector<u8>& archive) {
    stored = random_bytes(1500, 71u);
    packed_data = compressible_bytes(4000, 72u);
    archive = info_header();
    append_stored(archive, make_entry("raw.bin", stored));
    append_stream(archive, make_entry("packed.bin", packed_data), compress(packed_data));
}

void stored_lzx_corruption() {
    std::vector<u8> stored;
    std::vector<u8> packed_data;
    std::vector<u8> archive;
    build_two_entry_lzx(stored, packed_data, archive);
    SpanSource probe(archive.data(), archive.size());
    ArchiveIndex original;
    CHECK_EQ(lzx_parse(probe, DosStamp{0u, 0u, 0u}, original), ArchiveError::None);
    const ArchiveStream& stream = original.streams[original.items[0].stream];
    archive[static_cast<usize>(stream.data_offset) + 10u] ^= 0x01;
    SpanSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 10u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        check_corrupt_reads(cache, reader, 0u, index.items[0].size, true);
        read_expect(cache, reader, 1u, 0, static_cast<u32>(packed_data.size()), packed_data);
        CHECK(reader.check_state(1u) == ArchiveCheck::Good);
    }
    CHECK_EQ(blocks.out, 0u);
}

void compressed_lzx_corruption() {
    std::vector<u8> stored;
    std::vector<u8> packed_data;
    std::vector<u8> archive;
    build_two_entry_lzx(stored, packed_data, archive);
    SpanSource probe(archive.data(), archive.size());
    ArchiveIndex original;
    CHECK_EQ(lzx_parse(probe, DosStamp{0u, 0u, 0u}, original), ArchiveError::None);
    const ArchiveStream& stream = original.streams[original.items[1].stream];
    const usize middle =
        static_cast<usize>(stream.data_offset + stream.packed_size / 2u);
    archive[middle] ^= 0x5A;
    SpanSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 11u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        check_corrupt_reads(cache, reader, 1u, index.items[1].size, false);
        read_expect(cache, reader, 0u, 0, static_cast<u32>(stored.size()), stored);
        CHECK(reader.check_state(0u) == ArchiveCheck::Good);
    }
    CHECK_EQ(blocks.out, 0u);
}

usize lzx_header_size(const Entry& entry) {
    return 31u + entry.name.size() + entry.comment.size();
}

void lzx_group_crc_keeps_neighbours() {
    const std::vector<u8> a = compressible_bytes(1000, 91u);
    const std::vector<u8> empty;
    const std::vector<u8> c = compressible_bytes(700, 92u);
    const std::vector<Entry> group = {make_entry("one.bin", a), make_entry("zero.bin", empty),
                                      make_entry("three.bin", c)};
    std::vector<u8> archive = info_header();
    append_merged_group(archive, group, compress(group_data(group)));
    const usize first_header = 10u;
    archive[first_header + 22u] ^= 0x01;
    set_header_crc_at(archive, first_header);
    CHECK_EQ(lzx_header_size(group[0]), 38u);
    SpanSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 3u);
    CHECK(index.items[0].crc != crc32(a.data(), a.size()));
    CHECK_EQ(index.items[2].crc, crc32(c.data(), c.size()));
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 12u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        check_corrupt_reads(cache, reader, 0u, index.items[0].size, true);
        read_expect(cache, reader, 2u, 0, static_cast<u32>(c.size()), c);
        CHECK(reader.check_state(2u) == ArchiveCheck::Good);
        read_expect(cache, reader, 1u, 0, 10, empty);
        CHECK(reader.check_state(1u) == ArchiveCheck::Good);
        CHECK(reader.check_state(0u) == ArchiveCheck::Bad);
        std::vector<u8> buf(16);
        u32 got = 0;
        CHECK_EQ(reader.read(0u, 0, buf.data(), 1, got), ERROR_NOT_A_DOS_DISK);
        CHECK_EQ(got, 0u);
        EventTally tally = take_events(reader, 0u);
        CHECK_EQ(tally.crc_errors, 0u);
        CHECK_EQ(tally.damaged, 0u);
        CHECK_EQ(tally.other, 0u);
    }
    CHECK_EQ(blocks.out, 0u);
}

// A directory entry between the members of an open group does not hide the
// members after it from the check.
void lzx_group_with_entry_between() {
    const std::vector<u8> a = compressible_bytes(1000, 93u);
    const std::vector<u8> c = compressible_bytes(700, 94u);
    Entry first = make_entry("one.bin", a);
    first.merged = true;
    Entry last = make_entry("three.bin", c);
    last.merged = true;
    const Entry dir = make_entry("between/", {});
    const std::vector<u8> packed = compress(group_data({first, last}));
    std::vector<u8> archive = info_header();
    append_entry_header(archive, first, 0u, 2, 1);
    append_directory(archive, dir);
    append_entry_header(archive, last, static_cast<u32>(packed.size()), 2, 1);
    archive.insert(archive.end(), packed.begin(), packed.end());
    SpanSource source(archive.data(), archive.size());
    ArchiveIndex index;
    CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 3u);
    CHECK(index.items[1].stream == kNoStream);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 14u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        read_expect(cache, reader, 0u, 0, static_cast<u32>(a.size()), a);
        CHECK(reader.check_state(0u) == ArchiveCheck::Good);
        read_expect(cache, reader, 2u, 0, static_cast<u32>(c.size()), c);
        CHECK(reader.check_state(2u) == ArchiveCheck::Good);
    }
    CHECK_EQ(blocks.out, 0u);
}

void gone_source() {
    const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    const std::vector<u8> reference = lha_reference(data, index, item);
    {
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 13u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            source.set_present(false);
            std::vector<u8> buf(item.size);
            u32 got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), item.size, got), ERROR_NO_DISK);
            CHECK_EQ(got, 0u);
            CHECK(reader.gone());
            CHECK_EQ(cache.pinned_count(), 0u);
            source.set_present(true);
            got = 0;
            CHECK_EQ(reader.read(0u, 0, buf.data(), item.size, got), 0u);
            CHECK_EQ(got, item.size);
            CHECK(std::equal(buf.begin(), buf.end(), reference.begin()));
            CHECK(reader.gone());
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        SpanSource second(data.data(), data.size());
        ArchiveIndex second_index;
        CHECK_EQ(lha_parse(second, DosStamp{0u, 0u, 0u}, second_index), ArchiveError::None);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 14u, second, second_index,
                                 ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            std::vector<u8> buf(64);
            u32 got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), 64, got), 0u);
            CHECK_EQ(got, 64u);
            second.set_present(false);
            got = 9;
            CHECK_EQ(reader.read(0u, second_index.items[0].size - 1u, buf.data(), 64, got),
                     ERROR_NO_DISK);
            CHECK_EQ(got, 0u);
            CHECK(reader.gone());
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
}

void unsupported_methods() {
    {
        const std::vector<u8> data = load("tests/fixtures/lha/unlha32/lh3.lzh");
        SpanSource source(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        CHECK_EQ(index.items.size(), 1u);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 15u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            std::vector<u8> buf(index.items[0].size);
            u32 got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), static_cast<u32>(buf.size()), got),
                     ERROR_NOT_IMPLEMENTED);
            CHECK_EQ(got, 0u);
            ArchiveEventRecord record{};
            CHECK(reader.take_event(record));
            CHECK_EQ(record.kind, ArchiveEvent::Unsupported);
            CHECK_EQ(record.item, 0u);
            CHECK(!reader.take_event(record));
            got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), static_cast<u32>(buf.size()), got),
                     ERROR_NOT_IMPLEMENTED);
            CHECK_EQ(got, 0u);
            CHECK(!reader.take_event(record));
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const std::vector<u8> payload = compressible_bytes(2000, 101u);
        std::vector<u8> archive = info_header();
        append_stream(archive, make_entry("mode1.bin", payload), compress(payload));
        archive[10u + 11u] = 1u;
        set_header_crc_at(archive, 10u);
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        CHECK_EQ(index.streams.size(), 1u);
        CHECK_EQ(index.streams[0].pack_mode, 1u);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 16u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            std::vector<u8> buf(index.items[0].size);
            u32 got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), static_cast<u32>(buf.size()), got),
                     ERROR_NOT_IMPLEMENTED);
            CHECK_EQ(got, 0u);
            ArchiveEventRecord record{};
            CHECK(reader.take_event(record));
            CHECK_EQ(record.kind, ArchiveEvent::Unsupported);
            CHECK_EQ(record.item, 0u);
            CHECK(!reader.take_event(record));
            got = 9;
            CHECK_EQ(reader.read(0u, 0, buf.data(), static_cast<u32>(buf.size()), got),
                     ERROR_NOT_IMPLEMENTED);
            CHECK(!reader.take_event(record));
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
}

void refused_blocks_then_recovers() {
    const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    const std::vector<u8> reference = lha_reference(data, index, item);
    HeapBlocks blocks;
    blocks.allow = false;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 17u, source, index, ArchiveReaderTuning{512u, 512u});
        CHECK(reader.init());
        std::vector<u8> buf(item.size);
        u32 got = 9;
        CHECK_EQ(reader.read(0u, 0, buf.data(), item.size, got), ERROR_NO_FREE_STORE);
        CHECK_EQ(got, 0u);
        CHECK(reader.no_memory());
        CHECK(!reader.gone());
        CHECK_EQ(cache.pinned_count(), 0u);
        CHECK_EQ(cache.count(), 0u);
        ArchiveEventRecord record{};
        CHECK(reader.take_event(record));
        CHECK_EQ(record.kind, ArchiveEvent::NoMemory);
        CHECK_EQ(record.item, 0u);
        CHECK(!reader.take_event(record));
        CHECK_EQ(blocks.out, 0u);
        blocks.allow = true;
        got = 0;
        CHECK_EQ(reader.read(0u, 0, buf.data(), item.size, got), 0u);
        CHECK_EQ(got, item.size);
        CHECK(std::equal(buf.begin(), buf.end(), reference.begin()));
        CHECK(!reader.no_memory());
        CHECK_EQ(reader.check_state(0u), ArchiveCheck::Good);
        CHECK_EQ(cache.pinned_count(), 0u);
        CHECK(cache.total_bytes() <= cache.current_budget());
        CHECK(!reader.take_event(record));
    }
    CHECK_EQ(blocks.out, 0u);
}

void init_failure() {
    const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    HeapBlocks blocks;
    blocks.free_answer = 0;
    {
        ArchiveCache cache(blocks.source());
        ArchiveReader reader(cache, 18u, source, index, ArchiveReaderTuning{512u, 512u});
        {
            FailingMemory memory(0);
            CHECK(!reader.init());
            CHECK(FailingMemory::refused() > 0u);
        }
        CHECK(reader.init());
        std::vector<u8> buf(index.items[0].size);
        u32 got = 0;
        CHECK_EQ(reader.read(0u, 0, buf.data(), static_cast<u32>(buf.size()), got), 0u);
        CHECK_EQ(got, static_cast<u32>(buf.size()));
    }
    CHECK_EQ(blocks.out, 0u);
}

void zero_size_items() {
    {
        const Entry empty = make_entry("empty.bin", {});
        std::vector<u8> archive = info_header();
        append_stored(archive, empty);
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        CHECK_EQ(index.items.size(), 1u);
        CHECK_EQ(index.items[0].size, 0u);
        CHECK_EQ(index.items[0].crc, 0u);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 19u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            CHECK(reader.check_state(0u) == ArchiveCheck::Good);
            u8 byte = 0xAA;
            u32 got = 5;
            CHECK_EQ(reader.read(0u, 0, &byte, 1, got), 0u);
            CHECK_EQ(got, 0u);
            got = 5;
            CHECK_EQ(reader.read(0u, 0, &byte, 0, got), 0u);
            CHECK_EQ(got, 0u);
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const Entry empty = make_entry("empty.bin", {});
        std::vector<u8> archive = info_header();
        append_stored(archive, empty);
        archive[10u + 22u] ^= 0x01;
        set_header_crc_at(archive, 10u);
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        CHECK_EQ(index.items.size(), 1u);
        CHECK_EQ(index.items[0].size, 0u);
        CHECK(index.items[0].crc != 0u);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 20u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            CHECK(reader.check_state(0u) == ArchiveCheck::Bad);
            u8 byte = 0xAA;
            u32 got = 5;
            CHECK_EQ(reader.read(0u, 0, &byte, 1, got), ERROR_NOT_A_DOS_DISK);
            CHECK_EQ(got, 0u);
            got = 5;
            CHECK_EQ(reader.read(0u, 0, &byte, 0, got), ERROR_NOT_A_DOS_DISK);
            CHECK_EQ(got, 0u);
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const Entry directory = make_entry("dir/", {});
        std::vector<u8> archive = info_header();
        append_directory(archive, directory);
        SpanSource source(archive.data(), archive.size());
        ArchiveIndex index;
        CHECK_EQ(lzx_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        CHECK_EQ(index.items.size(), 1u);
        CHECK(index.items[0].directory);
        HeapBlocks blocks;
        blocks.free_answer = 0;
        {
            ArchiveCache cache(blocks.source());
            ArchiveReader reader(cache, 21u, source, index, ArchiveReaderTuning{512u, 512u});
            CHECK(reader.init());
            u8 byte = 0;
            u32 got = 5;
            CHECK_EQ(reader.read(0u, 0, &byte, 1, got), ERROR_OBJECT_WRONG_TYPE);
            CHECK_EQ(got, 0u);
            CHECK_EQ(cache.pinned_count(), 0u);
        }
        CHECK_EQ(blocks.out, 0u);
    }
}

}

int main() {
    decoder_bytes_reports_live_block();
    lha_fixtures_read();
    lzx_fixtures_read();
    stored_lha_corruption();
    compressed_lha_corruption();
    stored_lzx_corruption();
    compressed_lzx_corruption();
    lzx_group_crc_keeps_neighbours();
    lzx_group_with_entry_between();
    gone_source();
    unsupported_methods();
    refused_blocks_then_recovers();
    init_failure();
    zero_size_items();
    return check::finish("test_archive_reader");
}
