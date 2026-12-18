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

// Host front end for the archive readers.
//
//   archive_check list <file>
//   archive_check verify <file> [seed]
//   archive_check cat <file> <path>

#include "archive/archive_arena.hpp"
#include "archive/archive_item.hpp"
#include "archive/archive_sniff.hpp"
#include "archive/archive_source.hpp"
#include "archive/lha_header.hpp"
#include "archive/lha_stream.hpp"
#include "archive/lzx_decoder.hpp"
#include "archive/lzx_header.hpp"
#include "crc32.hpp"
#include "dos_date.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kChunk = 65536;
constexpr u32 kSliceLimit = 64u * 1024u * 1024u;
constexpr u32 kSliceTrials = 8;
constexpr u32 kCheckpointStep = 576u * 1024u;

class FileSource final : public ArchiveSource {
public:
    FileSource(std::FILE* file, const char* path)
        : file_(file), fd_(fileno(file)), path_(path) {
        struct stat info {};
        if (fstat(fd_, &info) == 0 && info.st_size > 0) {
            size_ = static_cast<u64>(info.st_size);
        }
    }
    ~FileSource() override { std::fclose(file_); }

    u64 size() const override { return size_; }
    bool present() const override { return true; }

    Status read(u64 pos, u8* dst, u32 n) override {
        if (pos > size_ || static_cast<u64>(n) > size_ - pos ||
            (n != 0 && dst == nullptr)) {
            return Status::Error;
        }
        u32 done = 0;
        while (done < n) {
            const ssize_t got = pread(fd_, dst + done, n - done,
                                      static_cast<off_t>(pos + done));
            if (got < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return Status::Error;
            }
            if (got == 0) {
                return Status::Error;
            }
            done += static_cast<u32>(got);
        }
        return Status::Ok;
    }

    void describe(char* out, u32 cap) const override {
        if (out == nullptr || cap == 0) {
            return;
        }
        const usize count = std::min<usize>(path_.size(), static_cast<usize>(cap) - 1);
        std::memcpy(out, path_.data(), count);
        out[count] = '\0';
    }

    bool date(DosStamp&) const override { return false; }

private:
    std::FILE* file_;
    int fd_;
    std::string path_;
    u64 size_ = 0;
};

struct HeapBlocks {
    u32 out = 0;

    static u64 take(void* ctx) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        void* block = std::aligned_alloc(ArchiveArena::kRunBytes,
                                         ArchiveArena::kBlockBytes);
        if (block == nullptr) {
            return 0;
        }
        ++blocks.out;
        return static_cast<u64>(reinterpret_cast<usize>(block));
    }

    static void give(void* ctx, u64 phys) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        std::free(reinterpret_cast<void*>(static_cast<usize>(phys)));
        --blocks.out;
    }

    static u8* at(void*, u64 phys) {
        return reinterpret_cast<u8*>(static_cast<usize>(phys));
    }

    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, nullptr};
    }
};

void append_json_string(std::string& out, const char* data, usize length) {
    out.push_back('"');
    for (usize i = 0; i < length; ++i) {
        const u8 c = static_cast<u8>(data[i]);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20 || c >= 0x7f) {
                char escaped[7];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x",
                              static_cast<unsigned>(c));
                out += escaped;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void write_stdout(const std::string& out) {
    if (std::fwrite(out.data(), 1, out.size(), stdout) != out.size()) {
        std::fprintf(stderr, "archive_check: write error\n");
    }
}

void emit_error(const char* message) {
    std::string out = "{\"error\":";
    append_json_string(out, message, std::strlen(message));
    out += "}\n";
    write_stdout(out);
}

const char* error_text(ArchiveError error) {
    switch (error) {
    case ArchiveError::NotArchive: return "not an archive";
    case ArchiveError::Damaged: return "damaged";
    case ArchiveError::NoMemory: return "no memory";
    case ArchiveError::Source: return "source error";
    case ArchiveError::None: break;
    }
    return "ok";
}

int parse_archive(const char* path, std::unique_ptr<FileSource>& source, ArchiveIndex& index) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        std::fprintf(stderr, "%s: %s\n", path, std::strerror(errno));
        emit_error("cannot open file");
        return 2;
    }
    source = std::make_unique<FileSource>(file, path);
    u8 head[512]{};
    const u64 total = source->size();
    const u32 head_bytes = static_cast<u32>(
        total < static_cast<u64>(sizeof(head)) ? total : static_cast<u64>(sizeof(head)));
    if (head_bytes != 0 && source->read(0, head, head_bytes) != ArchiveSource::Status::Ok) {
        emit_error("source error");
        return 2;
    }
    const ArchiveFormat format = archive_sniff(head, head_bytes);
    ArchiveError error = ArchiveError::None;
    switch (format) {
    case ArchiveFormat::Lha:
        error = lha_parse(*source, DosStamp{0u, 0u, 0u}, index);
        break;
    case ArchiveFormat::Lzx:
        error = lzx_parse(*source, DosStamp{0u, 0u, 0u}, index);
        if (error == ArchiveError::None) {
            index.format = ArchiveFormat::Lzx;
        }
        break;
    case ArchiveFormat::None:
        emit_error("not an archive");
        return 3;
    }
    if (error != ArchiveError::None) {
        emit_error(error_text(error));
        return 2;
    }
    return 0;
}

std::string method_text(const ArchiveIndex& index, const ArchiveItem& item) {
    if (item.stream == kNoStream) {
        return {};
    }
    const ArchiveStream& stream = index.streams[item.stream];
    if (index.format == ArchiveFormat::Lzx) {
        if (stream.pack_mode == 0) {
            return "stored";
        }
        if (stream.pack_mode == 2) {
            return "lzx";
        }
        return "lzx-mode-" + std::to_string(stream.pack_mode);
    }
    const char* method = stream.method;
    u32 length = 0;
    while (length < 5 && method[length] != '\0') {
        ++length;
    }
    return std::string(method, length);
}

std::string date_text(const DosStamp& stamp) {
    const CivilTime c = dos_civil_from_stamp(stamp);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u",
                  c.year, c.month, c.day, c.hour, c.minute, c.second);
    return buffer;
}

void print_list(const ArchiveIndex& index) {
    const bool lzx = index.format == ArchiveFormat::Lzx;
    std::string out = lzx ? "{\"format\":\"lzx\",\"damaged\":"
                          : "{\"format\":\"lha\",\"damaged\":";
    out += index.damaged ? "true" : "false";
    out += ",\"damaged_after\":" + std::to_string(index.damaged_after);
    out += ",\"too_large\":" + std::to_string(index.too_large);
    out += ",\"entries\":[";
    std::vector<u32> stream_users;
    if (lzx) {
        stream_users.assign(index.streams.size(), 0);
        for (u32 i = 0; i < index.items.size(); ++i) {
            if (index.items[i].stream != kNoStream) {
                ++stream_users[index.items[i].stream];
            }
        }
    }
    for (u32 i = 0; i < index.items.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        const ArchiveItem& item = index.items[i];
        out += "{\"path\":";
        append_json_string(out, path_of(index, item), item.path_length);
        out += ",\"size\":" + std::to_string(item.size);
        out += ",\"directory\":";
        out += item.directory ? "true" : "false";
        out += ",\"method\":";
        const std::string method = method_text(index, item);
        append_json_string(out, method.data(), method.size());
        out += ",\"protection\":" + std::to_string(item.protection);
        out += ",\"date\":";
        const std::string date = date_text(item.date);
        append_json_string(out, date.data(), date.size());
        out += ",\"note\":";
        append_json_string(out, note_of(index, item), item.note_length);
        if (lzx) {
            out += ",\"crc\":" + std::to_string(item.crc);
            const bool merged = item.stream != kNoStream &&
                                stream_users[item.stream] > 1;
            out += ",\"merged\":";
            out += merged ? "true" : "false";
        }
        out.push_back('}');
    }
    out += "]}\n";
    write_stdout(out);
}

int list_archive(const char* path) {
    std::unique_ptr<FileSource> source;
    ArchiveIndex index;
    const int result = parse_archive(path, source, index);
    if (result != 0) {
        return result;
    }
    print_list(index);
    return 0;
}

struct SavedState {
    LhaCheckpoint checkpoint;
    std::vector<u8> image;
};

struct VerifyTotals {
    struct UnsupportedEntry {
        std::string path;
        std::string method;
    };
    u32 entries = 0;
    u32 decoded = 0;
    std::vector<UnsupportedEntry> unsupported;
    std::vector<std::string> crc_bad;
    std::vector<std::string> damaged;
    std::vector<std::string> slice_mismatch;
    std::vector<std::string> no_memory;
};

bool is_stored_method(const std::string& method) {
    return method == "-lh0-" || method == "-lz4-" || method == "-pm0-";
}

void verify_entry(ArchiveArena& arena, ArchiveIndex& index, const ArchiveItem& item,
                  std::mt19937& rng, VerifyTotals& totals) {
    const std::string path_text(path_of(index, item), item.path_length);
    const std::string method = method_text(index, item);
    ArchiveStream& record = index.streams[item.stream];
    ++totals.entries;

    std::vector<u8> full;
    std::vector<SavedState> saved;
    {
        LhaStream stream(arena);
        const LhaStatus opened = stream.open(record);
        if (opened == LhaStatus::Unsupported) {
            totals.unsupported.push_back({path_text, method});
            return;
        }
        if (opened == LhaStatus::NoMemory) {
            totals.no_memory.push_back(path_text);
            return;
        }
        if (opened != LhaStatus::Ok) {
            totals.damaged.push_back(path_text);
            return;
        }
        // open_at restores a decoder image unless the stream is stored, so an
        // empty image (as for -pm1-) leaves no state to slice from.
        const bool sliceable = item.size > 0 && item.size <= kSliceLimit &&
                               (stream.checkpoint_bytes() != 0 || is_stored_method(method));
        if (sliceable) {
            full.reserve(item.size);
        }
        auto save = [&]() {
            SavedState state;
            state.checkpoint = stream.checkpoint();
            const u32 bytes = stream.checkpoint_bytes();
            state.image.resize(bytes);
            if (bytes != 0) {
                stream.save_image(state.image.data());
            }
            saved.push_back(std::move(state));
        };
        if (sliceable) {
            save();
        }
        u8 chunk[kChunk];
        u32 pos = 0;
        bool failed = false;
        while (pos < item.size) {
            const u32 got = stream.read(chunk, kChunk);
            if (got == 0) {
                failed = true;
                break;
            }
            if (sliceable) {
                full.insert(full.end(), chunk, chunk + got);
            }
            pos += got;
            if (stream.status() != LhaStatus::Ok) {
                failed = true;
                break;
            }
            if (sliceable && pos % kChunk == 0) {
                save();
            }
        }
        if (failed || pos != item.size || !stream.finished()) {
            totals.damaged.push_back(path_text);
            return;
        }
        ++totals.decoded;
        if (stream.crc() != static_cast<u16>(item.crc)) {
            totals.crc_bad.push_back(path_text);
        }
    }
    if (saved.empty()) {
        return;
    }

    std::uniform_int_distribution<u32> pick_target(0, item.size - 1);
    std::uniform_int_distribution<u32> pick_length(1, 200000);
    for (u32 trial = 0; trial < kSliceTrials; ++trial) {
        const u32 target = pick_target(rng);
        const SavedState* from = nullptr;
        for (const SavedState& state : saved) {
            if (state.checkpoint.position <= target) {
                from = &state;
            }
        }
        if (from == nullptr) {
            totals.slice_mismatch.push_back(path_text);
            break;
        }
        const u32 length = std::min<u32>(pick_length(rng), item.size - target);
        LhaStream stream(arena);
        const LhaStatus opened = stream.open_at(
            record, from->checkpoint, from->image.empty() ? nullptr : from->image.data());
        if (opened == LhaStatus::NoMemory) {
            totals.no_memory.push_back(path_text);
            break;
        }
        if (opened != LhaStatus::Ok) {
            totals.slice_mismatch.push_back(path_text);
            break;
        }
        u8 part[kChunk];
        u32 skip = target - from->checkpoint.position;
        bool mismatch = false;
        while (skip > 0 && !mismatch) {
            const u32 want = std::min<u32>(skip, kChunk);
            if (stream.read(part, want) != want || stream.status() != LhaStatus::Ok) {
                mismatch = true;
            } else {
                skip -= want;
            }
        }
        u32 at = target;
        u32 left = length;
        while (left > 0 && !mismatch) {
            const u32 want = std::min<u32>(left, kChunk);
            if (stream.read(part, want) != want || stream.status() != LhaStatus::Ok ||
                std::memcmp(part, full.data() + at, want) != 0) {
                mismatch = true;
            } else {
                at += want;
                left -= want;
            }
        }
        if (mismatch) {
            totals.slice_mismatch.push_back(path_text);
            break;
        }
    }
}

struct LzxSlice {
    u32 item = 0;
    u64 start = 0;
    u64 end = 0;
    u32 crc = 0xFFFFFFFFu;
    bool done = false;
};

void record_path(std::vector<std::string>& list, const ArchiveIndex& index, u32 item_index) {
    const ArchiveItem& item = index.items[item_index];
    list.emplace_back(path_of(index, item), item.path_length);
}

void verify_lzx_stream(ArchiveSource& source, const ArchiveIndex& index, u32 stream_index,
                       const std::vector<u32>& items, std::mt19937& rng,
                       VerifyTotals& totals) {
    const ArchiveStream& record = index.streams[stream_index];
    totals.entries += static_cast<u32>(items.size());
    if (record.pack_mode != 0 && record.pack_mode != 2) {
        const std::string method = method_text(index, index.items[items.front()]);
        for (u32 item_index : items) {
            const ArchiveItem& item = index.items[item_index];
            totals.unsupported.push_back(
                {std::string(path_of(index, item), item.path_length), method});
        }
        return;
    }
    std::vector<LzxSlice> slices;
    slices.reserve(items.size());
    for (u32 item_index : items) {
        const ArchiveItem& item = index.items[item_index];
        LzxSlice slice;
        slice.item = item_index;
        slice.start = item.stream_offset;
        slice.end = static_cast<u64>(item.stream_offset) + item.size;
        slices.push_back(slice);
    }
    std::stable_sort(slices.begin(), slices.end(),
                     [](const LzxSlice& a, const LzxSlice& b) { return a.start < b.start; });

    if (record.pack_mode == 0) {
        bool failed = false;
        u8 chunk[kChunk];
        for (const LzxSlice& slice : slices) {
            if (failed || slice.end > record.size) {
                failed = true;
                record_path(totals.damaged, index, slice.item);
                continue;
            }
            u32 crc = 0xFFFFFFFFu;
            u64 pos = record.data_offset + slice.start;
            u32 left = static_cast<u32>(slice.end - slice.start);
            while (left > 0) {
                const u32 want = std::min<u32>(kChunk, left);
                if (source.read(pos, chunk, want) != ArchiveSource::Status::Ok) {
                    failed = true;
                    break;
                }
                crc = crc32_update(crc, chunk, want);
                pos += want;
                left -= want;
            }
            if (failed) {
                record_path(totals.damaged, index, slice.item);
                continue;
            }
            ++totals.decoded;
            if ((crc ^ 0xFFFFFFFFu) != index.items[slice.item].crc) {
                record_path(totals.crc_bad, index, slice.item);
            }
        }
        return;
    }

    const bool keep_full = record.size <= kSliceLimit;
    std::vector<u8> full;
    if (keep_full) {
        full.reserve(record.size);
    }
    auto decoder = std::make_unique<LzxDecoder>();
    decoder->start(source, record.data_offset, record.packed_size, record.size);
    std::map<u32, LzxState> checkpoints;
    usize next = 0;
    auto finish = [&](LzxSlice& slice) {
        slice.done = true;
        ++totals.decoded;
        if ((slice.crc ^ 0xFFFFFFFFu) != index.items[slice.item].crc) {
            record_path(totals.crc_bad, index, slice.item);
        }
    };
    auto complete = [&](u32 pos) {
        while (next < slices.size() && slices[next].end <= pos) {
            finish(slices[next]);
            ++next;
        }
    };
    complete(0);
    u8 chunk[kChunk];
    u32 pos = 0;
    bool failed = false;
    while (pos < record.size) {
        const u32 want = std::min<u32>(kChunk, record.size - pos);
        const u32 got = decoder->read(chunk, want);
        if (got == 0) {
            failed = true;
            break;
        }
        const u32 base = pos;
        pos += got;
        if (keep_full) {
            full.insert(full.end(), chunk, chunk + got);
        }
        for (usize k = next; k < slices.size() && slices[k].start < pos; ++k) {
            const u64 lo = std::max<u64>(base, slices[k].start);
            const u64 hi = std::min<u64>(pos, slices[k].end);
            if (hi > lo) {
                slices[k].crc = crc32_update(slices[k].crc, chunk + (lo - base),
                                             static_cast<usize>(hi - lo));
            }
        }
        complete(pos);
        if (decoder->status() != LzxStatus::Ok) {
            failed = true;
            break;
        }
        if (keep_full && pos < record.size && pos % kCheckpointStep == 0) {
            LzxState state;
            decoder->save(state);
            checkpoints[pos] = state;
        }
    }
    if (!failed && pos != record.size) {
        failed = true;
    }
    for (usize k = next; k < slices.size(); ++k) {
        if (!slices[k].done) {
            record_path(totals.damaged, index, slices[k].item);
        }
    }
    if (failed) {
        return;
    }

    if (!keep_full || record.size == 0) {
        return;
    }
    std::uniform_int_distribution<u32> pick_target(0, record.size - 1);
    std::uniform_int_distribution<u32> pick_length(1, 200000);
    u8 part[kChunk];
    for (u32 trial = 0; trial < kSliceTrials; ++trial) {
        const u32 target = pick_target(rng);
        auto fresh = std::make_unique<LzxDecoder>();
        const LzxState* from = nullptr;
        u32 from_position = 0;
        auto it = checkpoints.upper_bound(target);
        if (it != checkpoints.begin()) {
            --it;
            from = &it->second;
            from_position = it->first;
        }
        bool mismatch = false;
        if (from != nullptr) {
            if (!fresh->restore(source, record.data_offset, record.packed_size,
                                record.size, *from)) {
                mismatch = true;
            }
        } else {
            fresh->start(source, record.data_offset, record.packed_size, record.size);
        }
        u32 skip = target - from_position;
        while (skip > 0 && !mismatch) {
            const u32 want = std::min<u32>(skip, kChunk);
            if (fresh->read(part, want) != want ||
                fresh->status() != LzxStatus::Ok) {
                mismatch = true;
            } else {
                skip -= want;
            }
        }
        const u32 length = std::min<u32>(pick_length(rng), record.size - target);
        u32 at = target;
        u32 left = length;
        while (left > 0 && !mismatch) {
            const u32 want = std::min<u32>(left, kChunk);
            if (fresh->read(part, want) != want ||
                fresh->status() != LzxStatus::Ok ||
                std::memcmp(part, full.data() + at, want) != 0) {
                mismatch = true;
            } else {
                at += want;
                left -= want;
            }
        }
        if (mismatch) {
            record_path(totals.slice_mismatch, index, items.front());
            break;
        }
    }
}

void verify_lzx(ArchiveSource& source, const ArchiveIndex& index, std::mt19937& rng,
                VerifyTotals& totals) {
    std::vector<std::vector<u32>> groups(index.streams.size());
    std::vector<u32> order;
    for (u32 i = 0; i < index.items.size(); ++i) {
        const u32 stream = index.items[i].stream;
        if (stream == kNoStream) {
            continue;
        }
        if (groups[stream].empty()) {
            order.push_back(stream);
        }
        groups[stream].push_back(i);
    }
    for (u32 stream : order) {
        verify_lzx_stream(source, index, stream, groups[stream], rng, totals);
    }
}

void append_string_list(std::string& out, const std::vector<std::string>& list) {
    out.push_back('[');
    for (usize i = 0; i < list.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        append_json_string(out, list[i].data(), list[i].size());
    }
    out.push_back(']');
}

void print_verify(const VerifyTotals& totals) {
    std::string out = "{\"entries\":" + std::to_string(totals.entries) +
                      ",\"decoded\":" + std::to_string(totals.decoded) + ",\"unsupported\":[";
    for (usize i = 0; i < totals.unsupported.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        const auto& entry = totals.unsupported[i];
        out += "{\"path\":";
        append_json_string(out, entry.path.data(), entry.path.size());
        out += ",\"method\":";
        append_json_string(out, entry.method.data(), entry.method.size());
        out.push_back('}');
    }
    out += "],\"crc_bad\":";
    append_string_list(out, totals.crc_bad);
    out += ",\"damaged\":";
    append_string_list(out, totals.damaged);
    out += ",\"slice_mismatch\":";
    append_string_list(out, totals.slice_mismatch);
    out += ",\"no_memory\":";
    append_string_list(out, totals.no_memory);
    out += "}\n";
    write_stdout(out);
}

bool parse_seed(const char* text, u32& out) {
    if (text[0] < '0' || text[0] > '9') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (errno != 0 || end == nullptr || *end != '\0' || value > 0xFFFFFFFFull) {
        return false;
    }
    out = static_cast<u32>(value);
    return true;
}

int verify_archive(const char* path, u32 seed) {
    std::unique_ptr<FileSource> source;
    ArchiveIndex index;
    const int result = parse_archive(path, source, index);
    if (result != 0) {
        return result;
    }
    HeapBlocks blocks;
    VerifyTotals totals;
    std::mt19937 rng(seed);
    if (index.format == ArchiveFormat::Lzx) {
        verify_lzx(*source, index, rng, totals);
    } else {
        ArchiveArena arena(blocks.source());
        for (u32 i = 0; i < index.items.size(); ++i) {
            const ArchiveItem& item = index.items[i];
            if (item.stream == kNoStream) {
                continue;
            }
            verify_entry(arena, index, item, rng, totals);
        }
    }
    print_verify(totals);
    const bool clean = totals.crc_bad.empty() && totals.damaged.empty() &&
                       totals.slice_mismatch.empty() && totals.no_memory.empty();
    return clean ? 0 : 1;
}

bool utf8_to_latin1(const char* text, std::string& out) {
    out.clear();
    const u8* p = reinterpret_cast<const u8*>(text);
    while (*p != 0) {
        u32 code = 0;
        u32 extra = 0;
        if (*p < 0x80) {
            code = *p;
        } else if ((*p & 0xe0) == 0xc0) {
            code = *p & 0x1f;
            extra = 1;
        } else if ((*p & 0xf0) == 0xe0) {
            code = *p & 0x0f;
            extra = 2;
        } else {
            return false;
        }
        ++p;
        for (u32 i = 0; i < extra; ++i) {
            if ((p[i] & 0xc0) != 0x80) {
                return false;
            }
            code = (code << 6) | (p[i] & 0x3f);
        }
        p += extra;
        if (code > 0xff) {
            return false;
        }
        out.push_back(static_cast<char>(code));
    }
    return true;
}

bool path_matches(const std::string& raw, const char* argument) {
    if (raw == argument) {
        return true;
    }
    std::string decoded;
    return utf8_to_latin1(argument, decoded) && decoded == raw;
}

int cat_lzx(ArchiveSource& source, const ArchiveIndex& index, const ArchiveItem& item,
            const char* path) {
    const ArchiveStream& record = index.streams[item.stream];
    if (record.pack_mode != 0 && record.pack_mode != 2) {
        emit_error("unsupported method");
        return 1;
    }
    const u64 start = item.stream_offset;
    const u64 end = start + item.size;
    if (end > record.size) {
        std::fprintf(stderr, "%s: decode failed\n", path);
        return 1;
    }
    u32 crc = 0xFFFFFFFFu;
    int outcome = 0;
    u8 chunk[kChunk];
    auto put_bytes = [&](const u8* data, u32 n) {
        if (std::fwrite(data, 1, n, stdout) != n) {
            std::fprintf(stderr, "%s: write error\n", path);
            outcome = 1;
            return false;
        }
        return true;
    };
    if (record.pack_mode == 0) {
        u64 pos = record.data_offset + start;
        u32 left = item.size;
        while (left > 0 && outcome == 0) {
            const u32 want = std::min<u32>(kChunk, left);
            if (source.read(pos, chunk, want) != ArchiveSource::Status::Ok) {
                std::fprintf(stderr, "%s: decode failed\n", path);
                outcome = 1;
                break;
            }
            crc = crc32_update(crc, chunk, want);
            if (!put_bytes(chunk, want)) {
                break;
            }
            pos += want;
            left -= want;
        }
    } else {
        auto decoder = std::make_unique<LzxDecoder>();
        decoder->start(source, record.data_offset, record.packed_size, record.size);
        const u32 end32 = static_cast<u32>(end);
        u32 pos = 0;
        while (pos < end32 && outcome == 0) {
            const u32 want = std::min<u32>(kChunk, end32 - pos);
            const u32 got = decoder->read(chunk, want);
            if (got != 0) {
                const u32 base = pos;
                pos += got;
                const u32 lo = std::max<u32>(base, static_cast<u32>(start));
                if (pos > lo) {
                    const u32 n = pos - lo;
                    crc = crc32_update(crc, chunk + (lo - base), n);
                    if (!put_bytes(chunk + (lo - base), n)) {
                        break;
                    }
                }
            }
            if (got == 0 || decoder->status() != LzxStatus::Ok) {
                std::fprintf(stderr, "%s: decode failed\n", path);
                outcome = 1;
                break;
            }
        }
        if (outcome == 0 && pos != end32) {
            std::fprintf(stderr, "%s: decode failed\n", path);
            outcome = 1;
        }
    }
    if (outcome == 0 && (crc ^ 0xFFFFFFFFu) != item.crc) {
        std::fprintf(stderr, "%s: crc mismatch\n", path);
        outcome = 1;
    }
    return outcome;
}

int cat_archive(const char* path, const char* wanted) {
    std::unique_ptr<FileSource> source;
    ArchiveIndex index;
    const int result = parse_archive(path, source, index);
    if (result != 0) {
        return result;
    }
    const ArchiveItem* found = nullptr;
    for (u32 i = 0; i < index.items.size(); ++i) {
        const ArchiveItem& item = index.items[i];
        if (item.directory || item.stream == kNoStream) {
            continue;
        }
        const std::string raw(path_of(index, item), item.path_length);
        if (path_matches(raw, wanted)) {
            found = &item;
            break;
        }
    }
    if (found == nullptr) {
        emit_error("no such entry");
        return 1;
    }
    HeapBlocks blocks;
    int outcome = 0;
    if (index.format == ArchiveFormat::Lzx) {
        outcome = cat_lzx(*source, index, *found, path);
    } else {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        ArchiveStream& record = index.streams[found->stream];
        const LhaStatus opened = stream.open(record);
        if (opened != LhaStatus::Ok) {
            if (opened == LhaStatus::Unsupported) {
                emit_error("unsupported method");
            } else if (opened == LhaStatus::NoMemory) {
                emit_error("no memory");
            } else {
                emit_error("damaged");
            }
            return 1;
        }
        u8 buffer[kChunk];
        u32 done = 0;
        while (done < found->size) {
            const u32 got = stream.read(buffer, kChunk);
            if (got != 0) {
                if (std::fwrite(buffer, 1, got, stdout) != got) {
                    std::fprintf(stderr, "%s: write error\n", path);
                    outcome = 1;
                    break;
                }
                done += got;
            }
            if (got == 0 || stream.status() != LhaStatus::Ok) {
                std::fprintf(stderr, "%s: decode failed\n", path);
                outcome = 1;
                break;
            }
        }
    }
    if (std::fflush(stdout) != 0 && outcome == 0) {
        std::fprintf(stderr, "%s: write error\n", path);
        outcome = 1;
    }
    return outcome;
}

void usage() {
    std::fprintf(stderr,
                 "usage: archive_check list <file>\n"
                 "       archive_check verify <file> [seed]\n"
                 "       archive_check cat <file> <path>\n");
}

}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "list") == 0) {
        return list_archive(argv[2]);
    }
    if ((argc == 3 || argc == 4) && std::strcmp(argv[1], "verify") == 0) {
        u32 seed = 1;
        if (argc == 4 && !parse_seed(argv[3], seed)) {
            std::fprintf(stderr, "archive_check: invalid seed: %s\n", argv[3]);
            return 2;
        }
        return verify_archive(argv[2], seed);
    }
    if (argc == 4 && std::strcmp(argv[1], "cat") == 0) {
        return cat_archive(argv[2], argv[3]);
    }
    usage();
    return 2;
}
