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

#include "archive_volume.hpp"

#include "../dos_errors.hpp"
#include "../table_memory.hpp"
#include "archive_names.hpp"
#include "archive_sniff.hpp"
#include "lha_header.hpp"
#include "lzx_header.hpp"

#include <new>

namespace hombre {

namespace {

// The fold RamFs applies when it looks a name up, so a hint key or a table
// comparison agrees with what the file system treats as the same name.
char lower_ascii(char c) {
    return static_cast<char>(detail::dos_to_lower(static_cast<u8>(c)));
}

u32 text_length(const char* text) {
    u32 length = 0;
    if (text == nullptr) {
        return 0;
    }
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

// A log line assembled in pieces; a line that cannot be allocated is dropped.
class Line {
public:
    void add(const char* text, u32 length) {
        if (!ok_) {
            return;
        }
        const u64 needed = u64{used_} + length + 1;
        if (needed > 0xFFFFFFFFu || !bytes_.resize(static_cast<u32>(needed), 0)) {
            ok_ = false;
            return;
        }
        for (u32 i = 0; i < length; ++i) {
            bytes_[used_ + i] = text[i];
        }
        bytes_[used_ + length] = '\0';
        used_ += length;
    }

    void add(const char* text) { add(text, text_length(text)); }

    void send(ArchiveLog log, void* ctx) const {
        if (ok_ && log != nullptr && !bytes_.empty()) {
            log(ctx, bytes_.begin());
        }
    }

private:
    NothrowArray<char> bytes_;
    u32 used_ = 0;
    bool ok_ = true;
};

struct ShortenRecord {
    u32 dir;
    u32 name_offset;
    u32 name_length;
    u32 node;
};

// '~' and a u32 number take at most 11 of the 30 characters of a short name,
// so every numbered form of a name keeps its first 19.
constexpr u32 kHintKeyLength = RamFs::kMaxName - 1 - 10;

// Where the search for a free numbered short name of a directory and key
// prefix goes on: every number below next is taken.
struct SuffixHint {
    u32 dir;
    u32 next;
    char key[kHintKeyLength + 1];
};

}

ArchiveVolume::ArchiveVolume(ArchiveCache& cache, u32 cache_volume, ArchiveSource* source)
    : cache_(cache), cache_volume_(cache_volume), source_(source) {}

ArchiveVolume::~ArchiveVolume() {
    cache_.drop_volume(cache_volume_);
    if (reader_ != nullptr) {
        reader_->~ArchiveReader();
        TableMemory::give(reader_);
        reader_ = nullptr;
    }
    delete source_;
    source_ = nullptr;
}

RamFs& ArchiveVolume::fs() {
    return fs_;
}

const RamFs& ArchiveVolume::fs() const {
    return fs_;
}

ArchiveSource& ArchiveVolume::source() {
    return *source_;
}

ArchiveReader& ArchiveVolume::reader() {
    return *reader_;
}

ArchiveFormat ArchiveVolume::format() const {
    return index_.format;
}

u32 ArchiveVolume::files() const {
    return files_;
}

u32 ArchiveVolume::cache_volume() const {
    return cache_volume_;
}

u32 ArchiveVolume::read_source(void* source_ctx, u32 source, u32 pos, u8* dst, u32 n) {
    ArchiveVolume* volume = static_cast<ArchiveVolume*>(source_ctx);
    if (volume == nullptr || volume->reader_ == nullptr) {
        return ERROR_NOT_A_DOS_DISK;
    }
    u32 got = 0;
    const u32 error = volume->reader_->read(source, pos, dst, n, got);
    if (error != 0) {
        return error;
    }
    return got < n ? ERROR_NOT_A_DOS_DISK : 0;
}

u32 ArchiveVolume::item_path(u32 item, char* out, u32 cap) const {
    if (out == nullptr || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (item >= item_nodes_.size()) {
        return 0;
    }
    const u32 node = item_nodes_[item];
    if (node == RamFs::kNone || !fs_.valid(node) || fs_.node(node).source != item) {
        return 0;
    }
    u32 total = 0;
    for (u32 current = node; current != 0;) {
        const u32 parent = fs_.parent(current);
        if (parent == RamFs::kNone) {
            return 0;
        }
        const char* name = fs_.node(current).name;
        total += text_length(name);
        if (parent != 0) {
            ++total;
        }
        current = parent;
    }
    const u32 limit = cap - 1;
    u32 position = total;
    for (u32 current = node; current != 0;) {
        const u32 parent = fs_.parent(current);
        const char* name = fs_.node(current).name;
        const u32 name_length = text_length(name);
        const u32 start = position - name_length;
        for (u32 i = 0; i < name_length; ++i) {
            const u32 at = start + i;
            if (at < limit) {
                out[at] = name[i];
            }
        }
        position = start;
        if (parent != 0) {
            --position;
            if (position < limit) {
                out[position] = '/';
            }
        }
        current = parent;
    }
    const u32 written = total < limit ? total : limit;
    out[written] = '\0';
    return written;
}

bool ArchiveVolume::has_event() const {
    return reader_ != nullptr && reader_->has_event();
}

bool ArchiveVolume::take_event(ArchiveEvent& kind, char* path, u32 cap, char* method,
                               u32 method_cap) {
    if (reader_ == nullptr) {
        return false;
    }
    ArchiveEventRecord record{};
    if (!reader_->take_event(record)) {
        return false;
    }
    kind = record.kind;
    if (path != nullptr && cap != 0) {
        if (item_path(record.item, path, cap) == 0) {
            path[0] = '\0';
        }
    }
    if (method != nullptr && method_cap != 0) {
        method[0] = '\0';
        if (record.item < index_.items.size()) {
            const u32 stream = index_.items[record.item].stream;
            if (stream != kNoStream && stream < index_.streams.size()) {
                const char* name = index_.streams[stream].method;
                u32 n = 0;
                for (; name[n] != '\0' && n + 1 < method_cap; ++n) {
                    method[n] = name[n];
                }
                method[n] = '\0';
            }
        }
    }
    return true;
}

ArchiveBuildResult ArchiveVolume::build(const RamFs::Store& store, const char* file_name,
                                        const char* device, const DosStamp& volume_date,
                                        ArchiveLog log, void* log_ctx) {
    ArchiveBuildResult result;
    if (source_ == nullptr) {
        result.error = ArchiveError::NotArchive;
        return result;
    }
    if (reader_ != nullptr) {
        cache_.drop_volume(cache_volume_);
        reader_->~ArchiveReader();
        TableMemory::give(reader_);
        reader_ = nullptr;
    }
    files_ = 0;

    u8 head[kArchiveSniffBytes]{};
    const u64 source_size = source_->size();
    const u32 head_bytes = source_size < sizeof(head) ? static_cast<u32>(source_size)
                                                      : static_cast<u32>(sizeof(head));
    if (head_bytes != 0 && source_->read(0, head, head_bytes) != ArchiveSource::Status::Ok) {
        result.error = ArchiveError::Damaged;
        return result;
    }
    const ArchiveFormat sniffed = archive_sniff(head, head_bytes);
    if (sniffed == ArchiveFormat::None) {
        result.error = ArchiveError::NotArchive;
        return result;
    }
    result.format = sniffed;
    const ArchiveError parse_error =
        sniffed == ArchiveFormat::Lzx ? lzx_parse(*source_, volume_date, index_)
                                      : lha_parse(*source_, volume_date, index_);
    result.damaged = index_.damaged;
    result.damaged_after = index_.damaged_after;
    if (parse_error == ArchiveError::NoMemory) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    if (parse_error == ArchiveError::NotArchive) {
        result.error = ArchiveError::NotArchive;
        return result;
    }
    if ((parse_error == ArchiveError::Damaged || parse_error == ArchiveError::Source) &&
        index_.items.empty()) {
        result.error = ArchiveError::Damaged;
        return result;
    }

    const char* device_name = device != nullptr ? device : "";
    const u32 device_length = text_length(device_name);
    char root_name[RamFs::kMaxName + 1]{};
    archive_volume_name(file_name, device_name, root_name);
    RamFs::Store wired = store;
    wired.source_ctx = this;
    wired.read_source = &ArchiveVolume::read_source;
    if (!fs_.init(wired, root_name)) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    fs_.set_date(0, volume_date.days, volume_date.minutes, volume_date.ticks);
    item_nodes_.clear();
    if (!item_nodes_.resize(index_.items.size(), RamFs::kNone)) {
        result.error = ArchiveError::NoMemory;
        return result;
    }

    NothrowArray<ShortenRecord> short_records;
    NothrowArray<SuffixHint> suffix_hints;
    NothrowArray<char> short_names;
    NothrowArray<char> path_buffer;
    u32 file_count = 0;
    u32 dir_count = 0;

    auto log_path_too_long = [&](const char* path) {
        if (log == nullptr) {
            return;
        }
        Line line;
        line.add("archive: ");
        line.add(device_name);
        line.add(": path too long: ");
        line.add(path);
        line.send(log, log_ctx);
    };
    auto log_clash = [&](const char* path, const char* kind) {
        if (log == nullptr) {
            return;
        }
        Line line;
        line.add("archive: ");
        line.add(device_name);
        line.add(": ");
        line.add(path);
        line.add(": clashes with a ");
        line.add(kind);
        line.send(log, log_ctx);
    };
    auto name_is_free = [&](u32 dir, const char* name) {
        u32 existing = RamFs::kNone;
        return fs_.find(dir, name, existing) == ERROR_OBJECT_NOT_FOUND;
    };
    auto compare_record = [&](const ShortenRecord& record, u32 dir, const char* name,
                              u32 length) {
        if (record.dir != dir) {
            return record.dir < dir ? -1 : 1;
        }
        const char* stored = short_names.begin() + record.name_offset;
        const u32 common = record.name_length < length ? record.name_length : length;
        for (u32 i = 0; i < common; ++i) {
            const u8 a = static_cast<u8>(lower_ascii(stored[i]));
            const u8 b = static_cast<u8>(lower_ascii(name[i]));
            if (a != b) {
                return a < b ? -1 : 1;
            }
        }
        if (record.name_length == length) {
            return 0;
        }
        return record.name_length < length ? -1 : 1;
    };
    auto table_lookup = [&](u32 dir, const char* name, u32 length, u32& found) {
        u32 low = 0;
        u32 high = short_records.size();
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            const int order = compare_record(short_records[middle], dir, name, length);
            if (order < 0) {
                low = middle + 1;
            } else if (order > 0) {
                high = middle;
            } else {
                found = middle;
                return true;
            }
        }
        return false;
    };

    struct Resolved {
        char short_name[RamFs::kMaxName + 1];
        u32 node;
        bool hit;
        bool fresh;
    };
    auto resolve_component = [&](u32 dir, const char* component, u32 length, Resolved& out) {
        for (u32 i = 0; i <= RamFs::kMaxName; ++i) {
            out.short_name[i] = '\0';
        }
        out.node = RamFs::kNone;
        out.hit = false;
        out.fresh = false;
        if (length <= RamFs::kMaxName) {
            for (u32 i = 0; i < length; ++i) {
                out.short_name[i] = component[i];
            }
            return;
        }
        u32 found = 0;
        if (table_lookup(dir, component, length, found)) {
            out.hit = true;
            out.node = short_records[found].node;
            const RamFs::Node& existing = fs_.node(out.node);
            for (u32 i = 0; i < RamFs::kMaxName && existing.name[i] != '\0'; ++i) {
                out.short_name[i] = existing.name[i];
            }
            return;
        }
        archive_short_name(component, length, 0, out.short_name);
        out.fresh = true;
        if (name_is_free(dir, out.short_name)) {
            return;
        }
        SuffixHint probe{};
        probe.dir = dir;
        for (u32 i = 0; i < kHintKeyLength && out.short_name[i] != '\0'; ++i) {
            probe.key[i] = lower_ascii(out.short_name[i]);
        }
        const auto order = [](const SuffixHint& hint, const SuffixHint& other) {
            if (hint.dir != other.dir) {
                return hint.dir < other.dir ? -1 : 1;
            }
            return __builtin_strcmp(hint.key, other.key);
        };
        u32 low = 0;
        u32 high = suffix_hints.size();
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            if (order(suffix_hints[middle], probe) < 0) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        const bool known = low < suffix_hints.size() && order(suffix_hints[low], probe) == 0;
        u32 number = known ? suffix_hints[low].next : 1;
        archive_short_name(component, length, number, out.short_name);
        while (!name_is_free(dir, out.short_name)) {
            archive_short_name(component, length, ++number, out.short_name);
        }
        // A hint is only a place to start: with no memory for it the next
        // search starts at the beginning.
        probe.next = number + 1;
        if (known) {
            suffix_hints[low].next = probe.next;
        } else {
            (void)suffix_hints.insert(low, probe);
        }
    };
    auto record_shortened = [&](u32 dir, const char* full, u32 length, u32 node,
                                const char* shortened) {
        const u32 offset = short_names.size();
        const u64 needed = u64{offset} + length;
        if (needed > 0xFFFFFFFFu || !short_names.resize(static_cast<u32>(needed), 0)) {
            return false;
        }
        for (u32 i = 0; i < length; ++i) {
            short_names[offset + i] = full[i];
        }
        const ShortenRecord record{dir, offset, length, node};
        u32 low = 0;
        u32 high = short_records.size();
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            if (compare_record(short_records[middle], dir, full, length) < 0) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (!short_records.insert(low, record)) {
            return false;
        }
        if (log != nullptr) {
            Line line;
            line.add("archive: ");
            line.add(device_name);
            line.add(": name shortened: ");
            line.add(full, length);
            line.add(" as ");
            line.add(shortened);
            line.send(log, log_ctx);
        }
        return true;
    };

    for (u32 item_index = 0; item_index < index_.items.size(); ++item_index) {
        const ArchiveItem& entry = index_.items[item_index];
        const char* raw_path = path_of(index_, entry);
        const bool directory =
            entry.directory ||
            (entry.path_length != 0 && raw_path[entry.path_length - 1] == '/');
        const u64 buffer_size = u64{entry.path_length} + 1;
        if (buffer_size > 0xFFFFFFFFu ||
            !path_buffer.resize(static_cast<u32>(buffer_size), 0)) {
            result.error = ArchiveError::NoMemory;
            return result;
        }
        const u32 path_length =
            archive_clean_path(raw_path, entry.path_length, path_buffer.begin());
        if (path_length == 0) {
            continue;
        }
        const char* path = path_buffer.begin();
        if (u64{device_length} + 1 + path_length > kArchiveMaxPath - 1) {
            log_path_too_long(path);
            continue;
        }
        char note[RamFs::kMaxComment + 1]{};
        const u32 note_length = entry.note_length < RamFs::kMaxComment
                                    ? entry.note_length
                                    : RamFs::kMaxComment;
        const char* source_note = note_of(index_, entry);
        for (u32 i = 0; i < note_length; ++i) {
            note[i] = source_note[i];
        }
        note[note_length] = '\0';

        u32 dir_node = 0;
        u32 position = 0;
        while (position < path_length) {
            u32 end = position;
            while (end < path_length && path[end] != '/') {
                ++end;
            }
            const u32 component_length = end - position;
            const bool last = end == path_length;
            Resolved resolved{};
            resolve_component(dir_node, path + position, component_length, resolved);
            if (!last) {
                u32 child = RamFs::kNone;
                if (resolved.hit) {
                    child = resolved.node;
                    if (!fs_.valid(child) || !fs_.node(child).is_dir) {
                        log_clash(path, "file");
                        break;
                    }
                } else {
                    u32 existing = RamFs::kNone;
                    const u32 found = fs_.find(dir_node, resolved.short_name, existing);
                    if (found == 0) {
                        if (!fs_.node(existing).is_dir) {
                            log_clash(path, "file");
                            break;
                        }
                        child = existing;
                    } else {
                        const u32 created = fs_.create_dir(dir_node, resolved.short_name, child);
                        if (created != 0) {
                            if (created == ERROR_DISK_FULL) {
                                result.error = ArchiveError::NoMemory;
                                return result;
                            }
                            break;
                        }
                        ++dir_count;
                        fs_.set_date(child, entry.date.days, entry.date.minutes,
                                     entry.date.ticks);
                        if (resolved.fresh &&
                            !record_shortened(dir_node, path + position, component_length, child,
                                              resolved.short_name)) {
                            result.error = ArchiveError::NoMemory;
                            return result;
                        }
                    }
                }
                dir_node = child;
                position = end + 1;
                continue;
            }
            if (directory) {
                u32 existing = RamFs::kNone;
                const u32 found = fs_.find(dir_node, resolved.short_name, existing);
                u32 node = RamFs::kNone;
                bool created_new = false;
                if (found == 0) {
                    if (!fs_.node(existing).is_dir) {
                        log_clash(path, "file");
                        break;
                    }
                    node = existing;
                } else if (found == ERROR_OBJECT_NOT_FOUND) {
                    const u32 created = fs_.create_dir(dir_node, resolved.short_name, node);
                    if (created != 0) {
                        if (created == ERROR_DISK_FULL) {
                            result.error = ArchiveError::NoMemory;
                            return result;
                        }
                        break;
                    }
                    ++dir_count;
                    created_new = true;
                } else {
                    break;
                }
                fs_.set_protection(node, entry.protection);
                fs_.set_date(node, entry.date.days, entry.date.minutes, entry.date.ticks);
                fs_.set_comment(node, note);
                if (resolved.fresh && created_new &&
                    !record_shortened(dir_node, path + position, component_length, node,
                                      resolved.short_name)) {
                    result.error = ArchiveError::NoMemory;
                    return result;
                }
            } else {
                u32 existing = RamFs::kNone;
                const u32 found = fs_.find(dir_node, resolved.short_name, existing);
                bool replaces = false;
                if (found == 0) {
                    if (fs_.node(existing).is_dir) {
                        log_clash(path, "directory");
                        break;
                    }
                    replaces = true;
                } else if (found != ERROR_OBJECT_NOT_FOUND) {
                    break;
                }
                u32 node = RamFs::kNone;
                const u32 created = fs_.create_backed(dir_node, resolved.short_name,
                                                      entry.size, item_index, node);
                if (created != 0) {
                    if (created == ERROR_DISK_FULL) {
                        result.error = ArchiveError::NoMemory;
                        return result;
                    }
                    break;
                }
                if (!replaces) {
                    ++file_count;
                }
                item_nodes_[item_index] = node;
                fs_.set_protection(node, entry.protection);
                fs_.set_date(node, entry.date.days, entry.date.minutes, entry.date.ticks);
                fs_.set_comment(node, note);
                if (resolved.fresh &&
                    !record_shortened(dir_node, path + position, component_length, node,
                                      resolved.short_name)) {
                    result.error = ArchiveError::NoMemory;
                    return result;
                }
            }
            break;
        }
    }

    index_.names = NothrowArray<char>{};
    short_records = NothrowArray<ShortenRecord>{};
    short_names = NothrowArray<char>{};
    path_buffer = NothrowArray<char>{};

    void* raw_reader = TableMemory::take(sizeof(ArchiveReader));
    if (raw_reader == nullptr) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    reader_ = ::new (raw_reader) ArchiveReader(cache_, cache_volume_, *source_, index_);
    if (!reader_->init()) {
        reader_->~ArchiveReader();
        TableMemory::give(raw_reader);
        reader_ = nullptr;
        result.error = ArchiveError::NoMemory;
        return result;
    }
    files_ = file_count;
    result.files = file_count;
    result.directories = dir_count;
    result.error = ArchiveError::None;
    result.format = index_.format;
    result.damaged = index_.damaged;
    result.damaged_after = index_.damaged_after;
    return result;
}

}
