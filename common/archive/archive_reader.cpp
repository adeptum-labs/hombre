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

#include "archive_reader.hpp"

#include "../crc32.hpp"
#include "../dos_errors.hpp"
#include "../table_memory.hpp"
#include "lha_stream.hpp"
#include "lzx_decoder.hpp"

#include <new>

namespace hombre {

namespace {

struct LhaLive {
    explicit LhaLive(ArchiveArena& arena) : stream(arena) {}
    LhaStream stream;
};

struct LzxCheckpointHeader {
    u32 item;
    u32 item_pos;
    u32 crc;
    u32 valid;
};

void destroy_lha(void* object, ArchiveArena&) {
    static_cast<LhaLive*>(object)->~LhaLive();
    TableMemory::give(object);
}

void destroy_lzx(void* object, ArchiveArena& arena) {
    static_cast<LzxDecoder*>(object)->~LzxDecoder();
    arena.give(object);
}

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

enum class StreamKind : u8 { Stored, Unsupported, Compressed };

StreamKind classify(const ArchiveIndex& index, const ArchiveStream& stream) {
    if (index.format == ArchiveFormat::Lzx) {
        if (stream.pack_mode == 0) {
            return StreamKind::Stored;
        }
        if (stream.pack_mode == 2) {
            return StreamKind::Compressed;
        }
        return StreamKind::Unsupported;
    }
    if (same_method(stream.method, "-lh0-") || same_method(stream.method, "-lz4-") ||
        same_method(stream.method, "-pm0-")) {
        return StreamKind::Stored;
    }
    if (!LhaStream::supported(stream.method)) {
        return StreamKind::Unsupported;
    }
    return StreamKind::Compressed;
}

}

ArchiveReader::ArchiveReader(ArchiveCache& cache, u32 volume, ArchiveSource& source,
                             ArchiveIndex& index, const ArchiveReaderTuning& tuning)
    : cache_(cache),
      volume_(volume),
      source_(source),
      index_(index),
      tuning_(tuning),
      page_bytes_(tuning.page_bytes != 0 ? tuning.page_bytes : ArchiveCache::kPageBytes) {}

bool ArchiveReader::init() {
    if (!states_.resize(index_.items.size(), ItemState{})) {
        return false;
    }
    if (!stream_items_.resize(index_.streams.size(), StreamItems{})) {
        return false;
    }
    const bool lzx = index_.format == ArchiveFormat::Lzx;
    for (u32 i = 0; i < index_.items.size(); ++i) {
        ItemState& st = states_[i];
        st = ItemState{};
        st.cursor_value = lzx ? 0xFFFFFFFFu : 0u;
        const ArchiveItem& entry = index_.items[i];
        if (entry.size == 0) {
            st.check = entry.crc == 0 ? ArchiveCheck::Good : ArchiveCheck::Bad;
        }
    }
    for (u32 i = 0; i < stream_items_.size(); ++i) {
        stream_items_[i] = StreamItems{};
    }
    u32 with_stream = 0;
    for (u32 i = 0; i < index_.items.size(); ++i) {
        const ArchiveItem& entry = index_.items[i];
        if (entry.stream == kNoStream || entry.stream >= index_.streams.size()) {
            continue;
        }
        ++stream_items_[entry.stream].count;
        ++with_stream;
    }
    stream_order_.clear();
    if (!stream_order_.resize(with_stream, 0u)) {
        return false;
    }
    u32 next = 0;
    for (u32 i = 0; i < stream_items_.size(); ++i) {
        stream_items_[i].start = next;
        next += stream_items_[i].count;
        stream_items_[i].count = 0;
    }
    for (u32 i = 0; i < index_.items.size(); ++i) {
        const ArchiveItem& entry = index_.items[i];
        if (entry.stream == kNoStream || entry.stream >= index_.streams.size()) {
            continue;
        }
        StreamItems& list = stream_items_[entry.stream];
        if (list.count != 0) {
            const ArchiveItem& before = index_.items[stream_order_[list.start + list.count - 1]];
            if (u64(entry.stream_offset) < u64(before.stream_offset) + before.size) {
                list.ordered = false;
            }
        }
        stream_order_[list.start + list.count] = i;
        ++list.count;
    }
    return true;
}

u32 ArchiveReader::first_ending_after(const StreamItems& list, u64 pos) const {
    u32 low = 0;
    u32 high = list.count;
    if (!list.ordered) {
        return 0;
    }
    while (low < high) {
        const u32 middle = low + (high - low) / 2;
        const ArchiveItem& entry = index_.items[stream_order_[list.start + middle]];
        if (u64(entry.stream_offset) + entry.size > pos) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return low;
}

ArchiveCheck ArchiveReader::check_state(u32 item) const {
    if (item >= states_.size()) {
        return ArchiveCheck::Unchecked;
    }
    return states_[item].check;
}

bool ArchiveReader::gone() const {
    return __atomic_load_n(&gone_, __ATOMIC_RELAXED);
}

bool ArchiveReader::no_memory() const {
    return __atomic_load_n(&no_memory_, __ATOMIC_RELAXED);
}

bool ArchiveReader::take_event(ArchiveEventRecord& out) {
    if (events_.empty()) {
        return false;
    }
    out = events_[0];
    events_.erase(0);
    return true;
}

void ArchiveReader::queue_event(u32 item, ArchiveEvent kind) {
    if (item >= states_.size()) {
        return;
    }
    ItemState& st = states_[item];
    const u8 bit = static_cast<u8>(1u << static_cast<u8>(kind));
    if ((st.reported & bit) != 0) {
        return;
    }
    st.reported = static_cast<u8>(st.reported | bit);
    const ArchiveEventRecord record{kind, item};
    (void)events_.push_back(record);
}

void ArchiveReader::mark_gone(u32 item) {
    __atomic_store_n(&gone_, true, __ATOMIC_RELAXED);
    queue_event(item, ArchiveEvent::Gone);
}

void ArchiveReader::clear_no_memory() {
    __atomic_store_n(&no_memory_, false, __ATOMIC_RELAXED);
}

u32 ArchiveReader::fail_no_memory(u32 item) {
    __atomic_store_n(&no_memory_, true, __ATOMIC_RELAXED);
    queue_event(item, ArchiveEvent::NoMemory);
    return ERROR_NO_FREE_STORE;
}

u64 ArchiveReader::initial_working_set() const {
    if (index_.format == ArchiveFormat::Lzx) {
        return u64(sizeof(LzxDecoder)) + sizeof(LzxCheckpointHeader) + sizeof(LzxState) +
               page_bytes_;
    }
    // The lhasa block size is unknown until a decoder exists; the pass corrects
    // the working set as soon as it has one.
    return u64(sizeof(LhaLive)) + LhaStream::kInputChunk + sizeof(LhaCheckpoint) + page_bytes_;
}

u32 ArchiveReader::acquire_page(u32 item, u32 stream_id, u32 ps, u32 len, u32& page_item) {
    const ArchiveCache::Key key{volume_, stream_id, ArchiveCache::Kind::Page, u64(ps)};
    for (;;) {
        u32 found = cache_.find(key);
        if (found != ArchiveCache::kNoItem) {
            page_item = found;
            return 0;
        }
        found = cache_.add(key, len);
        if (found != ArchiveCache::kNoItem) {
            page_item = found;
            return 0;
        }
        if (!cache_.evict_one()) {
            return fail_no_memory(item);
        }
    }
}

void ArchiveReader::store_lha_checkpoint(LhaStream& stream, u32 stream_id, u32 ps,
                                         u32 image_bytes) {
    const ArchiveCache::Key key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, u64(ps)};
    const u32 existing = cache_.find(key);
    if (existing != ArchiveCache::kNoItem) {
        cache_.unpin(existing);
        return;
    }
    const u64 total = u64(sizeof(LhaCheckpoint)) + image_bytes;
    const u32 cp = cache_.add(key, total);
    if (cp == ArchiveCache::kNoItem) {
        return;
    }
    u8* blob = cache_.data(cp);
    const LhaCheckpoint at = stream.checkpoint();
    __builtin_memcpy(blob, &at, sizeof at);
    stream.save_image(blob + sizeof at);
    cache_.unpin(cp);
}

void ArchiveReader::store_lzx_checkpoint(const LzxDecoder& decoder, u32 stream_id, u32 ps) {
    const ArchiveCache::Key key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, u64(ps)};
    const u32 existing = cache_.find(key);
    if (existing != ArchiveCache::kNoItem) {
        cache_.unpin(existing);
        return;
    }
    LzxCheckpointHeader hdr{};
    const StreamItems list = stream_items_[stream_id];
    for (u32 k = first_ending_after(list, ps); k < list.count; ++k) {
        const u32 idx = stream_order_[list.start + k];
        const ArchiveItem& entry = index_.items[idx];
        if (entry.size == 0 || ps < entry.stream_offset ||
            u64(ps) >= u64(entry.stream_offset) + entry.size) {
            continue;
        }
        hdr.item = idx;
        hdr.item_pos = ps - entry.stream_offset;
        const ItemState& st = states_[idx];
        if (st.cursor_pos == hdr.item_pos) {
            hdr.crc = st.cursor_value;
            hdr.valid = 1;
        }
        break;
    }
    const u64 total = u64(sizeof(LzxCheckpointHeader)) + sizeof(LzxState);
    const u32 cp = cache_.add(key, total);
    if (cp == ArchiveCache::kNoItem) {
        return;
    }
    u8* blob = cache_.data(cp);
    __builtin_memcpy(blob, &hdr, sizeof hdr);
    // The state is too large for the kernel stack; save writes it straight into
    // the cached blob.
    LzxState* state =
        ::new (static_cast<void*>(blob + sizeof(LzxCheckpointHeader))) LzxState;
    decoder.save(*state);
    cache_.unpin(cp);
}

bool ArchiveReader::restore_lzx(LzxDecoder& decoder, u8* blob, const ArchiveStream& stream,
                                u32 stream_id) {
    LzxCheckpointHeader hdr{};
    __builtin_memcpy(&hdr, blob, sizeof hdr);
    // The blob already holds the bytes; starting the object's lifetime in place
    // avoids a large stack copy.
    LzxState* state = ::new (static_cast<void*>(blob + sizeof(LzxCheckpointHeader))) LzxState;
    if (!decoder.restore(source_, stream.data_offset, stream.packed_size, stream.size, *state)) {
        return false;
    }
    if (hdr.valid != 0 && hdr.item < states_.size() &&
        index_.items[hdr.item].stream == stream_id &&
        hdr.item_pos <= index_.items[hdr.item].size) {
        ItemState& st = states_[hdr.item];
        if (st.cursor_pos < hdr.item_pos) {
            st.cursor_pos = hdr.item_pos;
            st.cursor_value = hdr.crc;
        }
    }
    return true;
}

void ArchiveReader::check_lha_crc(u32 stream_id, u16 crc) {
    const StreamItems list = stream_items_[stream_id];
    for (u32 k = 0; k < list.count; ++k) {
        const u32 idx = stream_order_[list.start + k];
        const ArchiveItem& entry = index_.items[idx];
        if (entry.size == 0) {
            continue;
        }
        ItemState& st = states_[idx];
        if (st.check != ArchiveCheck::Unchecked) {
            continue;
        }
        if (crc == static_cast<u16>(entry.crc)) {
            st.check = ArchiveCheck::Good;
        } else {
            st.check = ArchiveCheck::Bad;
            queue_event(idx, ArchiveEvent::CrcError);
        }
    }
}

void ArchiveReader::update_lzx_crc(u32 stream_id, u32 ps, u32 len, const u8* data) {
    const StreamItems list = stream_items_[stream_id];
    const u64 page_start = ps;
    const u64 page_end = u64(ps) + len;
    for (u32 k = first_ending_after(list, page_start); k < list.count; ++k) {
        const u32 idx = stream_order_[list.start + k];
        const ArchiveItem& entry = index_.items[idx];
        if (entry.size == 0) {
            continue;
        }
        const u64 item_start = entry.stream_offset;
        const u64 item_end = item_start + entry.size;
        if (list.ordered && item_start >= page_end) {
            break;
        }
        const u64 ov_start = page_start > item_start ? page_start : item_start;
        const u64 ov_end = page_end < item_end ? page_end : item_end;
        if (ov_start >= ov_end) {
            continue;
        }
        ItemState& st = states_[idx];
        if (st.check != ArchiveCheck::Unchecked) {
            continue;
        }
        const u32 rel = static_cast<u32>(ov_start - item_start);
        if (rel != st.cursor_pos) {
            continue;
        }
        const u32 count = static_cast<u32>(ov_end - ov_start);
        const u32 offset = static_cast<u32>(ov_start - page_start);
        st.cursor_value = crc32_update(st.cursor_value, data + offset, count);
        st.cursor_pos += count;
        if (st.cursor_pos == entry.size) {
            if ((st.cursor_value ^ 0xFFFFFFFFu) == entry.crc) {
                st.check = ArchiveCheck::Good;
            } else {
                st.check = ArchiveCheck::Bad;
                queue_event(idx, ArchiveEvent::CrcError);
            }
        }
    }
}

u32 ArchiveReader::read(u32 item, u32 pos, u8* dst, u32 n, u32& got) {
    got = 0;
    if (item >= index_.items.size() || item >= states_.size()) {
        return ERROR_OBJECT_NOT_FOUND;
    }
    const ArchiveItem& entry = index_.items[item];
    if (entry.directory) {
        return ERROR_OBJECT_WRONG_TYPE;
    }
    if (states_[item].check == ArchiveCheck::Bad) {
        return ERROR_NOT_A_DOS_DISK;
    }
    if (n == 0 || pos >= entry.size) {
        clear_no_memory();
        return 0;
    }
    if (!source_.present()) {
        mark_gone(item);
        return ERROR_NO_DISK;
    }
    u32 count = n;
    if (count > entry.size - pos) {
        count = entry.size - pos;
    }
    if (entry.stream == kNoStream) {
        clear_no_memory();
        return 0;
    }
    if (entry.stream >= index_.streams.size()) {
        return ERROR_NOT_A_DOS_DISK;
    }
    const ArchiveStream& stream = index_.streams[entry.stream];
    const StreamKind kind = classify(index_, stream);
    if (kind == StreamKind::Unsupported) {
        queue_event(item, ArchiveEvent::Unsupported);
        return ERROR_NOT_IMPLEMENTED;
    }
    if (kind == StreamKind::Stored) {
        return read_stored(item, entry, stream, pos, dst, count, got);
    }
    return read_compressed(item, entry, entry.stream, pos, dst, count, got);
}

u32 ArchiveReader::read_stored(u32 item, const ArchiveItem& entry, const ArchiveStream& stream,
                               u32 pos, u8* dst, u32 n, u32& got) {
    const u64 offset = stream.data_offset + u64(entry.stream_offset) + pos;
    const ArchiveSource::Status result = source_.read(offset, dst, n);
    if (result != ArchiveSource::Status::Ok) {
        if (result == ArchiveSource::Status::Gone || !source_.present()) {
            mark_gone(item);
            return ERROR_NO_DISK;
        }
        queue_event(item, ArchiveEvent::SourceError);
        return ERROR_NOT_A_DOS_DISK;
    }
    ItemState& st = states_[item];
    if (st.check == ArchiveCheck::Unchecked && pos == st.cursor_pos) {
        if (index_.format == ArchiveFormat::Lzx) {
            st.cursor_value = crc32_update(st.cursor_value, dst, n);
        } else {
            u16 crc = static_cast<u16>(st.cursor_value);
            lha_crc16_buf(&crc, dst, n);
            st.cursor_value = crc;
        }
        st.cursor_pos += n;
        if (st.cursor_pos == entry.size) {
            const bool good = index_.format == ArchiveFormat::Lzx
                                  ? (st.cursor_value ^ 0xFFFFFFFFu) == entry.crc
                                  : static_cast<u16>(st.cursor_value) ==
                                        static_cast<u16>(entry.crc);
            if (good) {
                st.check = ArchiveCheck::Good;
            } else {
                st.check = ArchiveCheck::Bad;
                queue_event(item, ArchiveEvent::CrcError);
            }
        }
    }
    if (st.check == ArchiveCheck::Bad) {
        got = 0;
        return ERROR_NOT_A_DOS_DISK;
    }
    got = n;
    clear_no_memory();
    return 0;
}

u32 ArchiveReader::read_compressed(u32 item, const ArchiveItem& entry, u32 stream_id, u32 pos,
                                   u8* dst, u32 n, u32& got) {
    const ArchiveStream& stream = index_.streams[stream_id];
    const u64 want_start = u64(entry.stream_offset) + pos;
    u64 want_end = want_start + n;
    const u64 item_end = u64(entry.stream_offset) + entry.size;
    if (want_end > item_end) {
        want_end = item_end;
    }
    if (want_end > stream.size) {
        want_end = stream.size;
    }
    bool working_set_set = false;
    u32 copied = 0;
    u64 at = want_start;
    while (at < want_end) {
        const u64 page_start = at - (at % page_bytes_);
        const u64 page_limit = page_start + page_bytes_;
        const u64 seg_end = want_end < page_limit ? want_end : page_limit;
        const u32 seg_offset = static_cast<u32>(at - page_start);
        const u32 seg_len = static_cast<u32>(seg_end - at);
        const ArchiveCache::Key key{volume_, stream_id, ArchiveCache::Kind::Page, page_start};
        u32 page_item = cache_.find(key);
        if (page_item == ArchiveCache::kNoItem) {
            if (!working_set_set) {
                cache_.set_working_set(initial_working_set());
                working_set_set = true;
            }
            const u32 error = index_.format == ArchiveFormat::Lzx
                                  ? run_lzx_pass(item, stream_id, page_start, page_item)
                                  : run_lha_pass(item, stream_id, page_start, page_item);
            if (error != 0) {
                return error;
            }
        }
        const u8* data = cache_.data(page_item);
        __builtin_memcpy(dst + copied, data + seg_offset, seg_len);
        cache_.unpin(page_item);
        copied += seg_len;
        at = seg_end;
    }
    if (states_[item].check == ArchiveCheck::Bad) {
        got = 0;
        return ERROR_NOT_A_DOS_DISK;
    }
    got = copied;
    clear_no_memory();
    return 0;
}

u32 ArchiveReader::run_lha_pass(u32 item, u32 stream_id, u64 start, u32& target_page) {
    ArchiveStream& record = index_.streams[stream_id];
    const ArchiveCache::Key dec_key{volume_, stream_id, ArchiveCache::Kind::Decoder, 0};
    u32 dec_item = cache_.find(dec_key);
    bool dec_pinned = dec_item != ArchiveCache::kNoItem;
    LhaLive* live = dec_item != ArchiveCache::kNoItem
                        ? static_cast<LhaLive*>(cache_.object(dec_item))
                        : nullptr;
    if (live == nullptr && dec_item != ArchiveCache::kNoItem) {
        cache_.unpin(dec_item);
        dec_item = ArchiveCache::kNoItem;
        dec_pinned = false;
    }
    u32 cp_item = ArchiveCache::kNoItem;

    auto map_failure = [&](LhaStatus status) -> u32 {
        switch (status) {
        case LhaStatus::Unsupported:
            queue_event(item, ArchiveEvent::Unsupported);
            return ERROR_NOT_IMPLEMENTED;
        case LhaStatus::NoMemory:
            return fail_no_memory(item);
        case LhaStatus::Gone:
            mark_gone(item);
            return ERROR_NO_DISK;
        case LhaStatus::SourceError:
            if (!source_.present()) {
                mark_gone(item);
                return ERROR_NO_DISK;
            }
            queue_event(item, ArchiveEvent::SourceError);
            return ERROR_NOT_A_DOS_DISK;
        case LhaStatus::Damaged:
        case LhaStatus::Ok:
            queue_event(item, ArchiveEvent::DamagedData);
            return ERROR_NOT_A_DOS_DISK;
        }
        queue_event(item, ArchiveEvent::DamagedData);
        return ERROR_NOT_A_DOS_DISK;
    };

    auto open_from = [&](LhaStream& stream_out, u32 from_cp) -> LhaStatus {
        if (from_cp == ArchiveCache::kNoItem) {
            return stream_out.open(record);
        }
        const u8* blob = cache_.data(from_cp);
        LhaCheckpoint at{};
        __builtin_memcpy(&at, blob, sizeof at);
        return stream_out.open_at(record, at, blob + sizeof at);
    };

    if (live != nullptr && u64(live->stream.position()) > start) {
        cp_item = cache_.find_floor(
            ArchiveCache::Key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, start});
        const LhaStatus status = open_from(live->stream, cp_item);
        if (status == LhaStatus::Ok) {
            if (cp_item != ArchiveCache::kNoItem) {
                cache_.unpin(cp_item);
                cp_item = ArchiveCache::kNoItem;
            }
        } else if (status == LhaStatus::NoMemory) {
            cache_.remove(dec_item);
            dec_item = ArchiveCache::kNoItem;
            dec_pinned = false;
            live = nullptr;
        } else {
            if (cp_item != ArchiveCache::kNoItem) {
                cache_.unpin(cp_item);
                cp_item = ArchiveCache::kNoItem;
            }
            cache_.remove(dec_item);
            dec_item = ArchiveCache::kNoItem;
            dec_pinned = false;
            return map_failure(status);
        }
    }

    if (live == nullptr) {
        if (cp_item == ArchiveCache::kNoItem) {
            cp_item = cache_.find_floor(
                ArchiveCache::Key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, start});
        }
        for (;;) {
            void* raw = TableMemory::take(sizeof(LhaLive));
            if (raw == nullptr) {
                if (!cache_.evict_one()) {
                    if (cp_item != ArchiveCache::kNoItem) {
                        cache_.unpin(cp_item);
                    }
                    return fail_no_memory(item);
                }
                continue;
            }
            LhaLive* fresh = ::new (raw) LhaLive(cache_.arena());
            const LhaStatus status = open_from(fresh->stream, cp_item);
            if (status == LhaStatus::NoMemory) {
                fresh->~LhaLive();
                TableMemory::give(raw);
                if (!cache_.evict_one()) {
                    if (cp_item != ArchiveCache::kNoItem) {
                        cache_.unpin(cp_item);
                    }
                    return fail_no_memory(item);
                }
                continue;
            }
            if (status != LhaStatus::Ok) {
                fresh->~LhaLive();
                TableMemory::give(raw);
                if (cp_item != ArchiveCache::kNoItem) {
                    cache_.unpin(cp_item);
                }
                return map_failure(status);
            }
            const u64 cost = u64(fresh->stream.decoder_bytes()) + LhaStream::kInputChunk +
                             sizeof(LhaLive);
            const u32 added = cache_.add_object(dec_key, fresh, cost, &destroy_lha);
            if (added == ArchiveCache::kNoItem) {
                if (!cache_.evict_one()) {
                    if (cp_item != ArchiveCache::kNoItem) {
                        cache_.unpin(cp_item);
                    }
                    return fail_no_memory(item);
                }
                continue;
            }
            dec_item = added;
            dec_pinned = true;
            live = fresh;
            if (cp_item != ArchiveCache::kNoItem) {
                cache_.unpin(cp_item);
                cp_item = ArchiveCache::kNoItem;
            }
            break;
        }
    }

    const u64 decoder_cost =
        u64(live->stream.decoder_bytes()) + LhaStream::kInputChunk + sizeof(LhaLive);
    const u32 image_bytes = live->stream.checkpoint_bytes();
    const u64 checkpoint_cost =
        image_bytes != 0 ? u64(sizeof(LhaCheckpoint)) + image_bytes : u64{0};
    cache_.set_working_set(decoder_cost + checkpoint_cost + page_bytes_);

    const bool checkpoints = image_bytes != 0;
    u32 spacing = tuning_.checkpoint_spacing;
    if (checkpoints && spacing == 0) {
        spacing = ArchiveCache::spacing(image_bytes, page_bytes_);
    }

    u32 ps = live->stream.position();
    for (;;) {
        if (u64(ps) > start) {
            cache_.remove(dec_item);
            return map_failure(LhaStatus::Damaged);
        }
        if (checkpoints && ps > 0 && (u64(ps) % spacing) == 0) {
            store_lha_checkpoint(live->stream, stream_id, ps, image_bytes);
        }
        const u32 remaining = record.size - ps;
        const u32 len = remaining < page_bytes_ ? remaining : page_bytes_;
        u32 page_item = ArchiveCache::kNoItem;
        const u32 error = acquire_page(item, stream_id, ps, len, page_item);
        if (error != 0) {
            cache_.remove(dec_item);
            return error;
        }
        u8* data = cache_.data(page_item);
        const u32 produced = live->stream.read(data, len);
        if (produced < len) {
            const LhaStatus status = live->stream.status();
            cache_.remove(page_item);
            cache_.remove(dec_item);
            return map_failure(status);
        }
        if (live->stream.finished()) {
            check_lha_crc(stream_id, live->stream.crc());
        }
        if (u64(ps) == start) {
            target_page = page_item;
            break;
        }
        cache_.unpin(page_item);
        ps += page_bytes_;
    }
    if (dec_pinned) {
        cache_.unpin(dec_item);
    }
    return 0;
}

u32 ArchiveReader::run_lzx_pass(u32 item, u32 stream_id, u64 start, u32& target_page) {
    ArchiveStream& record = index_.streams[stream_id];
    const ArchiveCache::Key dec_key{volume_, stream_id, ArchiveCache::Kind::Decoder, 0};
    u32 dec_item = cache_.find(dec_key);
    bool dec_pinned = dec_item != ArchiveCache::kNoItem;
    LzxDecoder* live = dec_item != ArchiveCache::kNoItem
                           ? static_cast<LzxDecoder*>(cache_.object(dec_item))
                           : nullptr;
    if (live == nullptr && dec_item != ArchiveCache::kNoItem) {
        cache_.unpin(dec_item);
        dec_item = ArchiveCache::kNoItem;
        dec_pinned = false;
    }
    u32 cp_item = ArchiveCache::kNoItem;

    auto map_failure = [&](LzxStatus status) -> u32 {
        switch (status) {
        case LzxStatus::Gone:
            mark_gone(item);
            return ERROR_NO_DISK;
        case LzxStatus::SourceError:
            if (!source_.present()) {
                mark_gone(item);
                return ERROR_NO_DISK;
            }
            queue_event(item, ArchiveEvent::SourceError);
            return ERROR_NOT_A_DOS_DISK;
        case LzxStatus::Damaged:
        case LzxStatus::Ok:
            queue_event(item, ArchiveEvent::DamagedData);
            return ERROR_NOT_A_DOS_DISK;
        }
        queue_event(item, ArchiveEvent::DamagedData);
        return ERROR_NOT_A_DOS_DISK;
    };

    if (live != nullptr && u64(live->position()) > start) {
        cp_item = cache_.find_floor(
            ArchiveCache::Key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, start});
        bool ok = false;
        if (cp_item != ArchiveCache::kNoItem) {
            ok = restore_lzx(*live, cache_.data(cp_item), record, stream_id);
        } else {
            live->start(source_, record.data_offset, record.packed_size, record.size);
            ok = true;
        }
        if (!ok) {
            if (cp_item != ArchiveCache::kNoItem) {
                cache_.unpin(cp_item);
            }
            cache_.remove(dec_item);
            dec_item = ArchiveCache::kNoItem;
            dec_pinned = false;
            return map_failure(LzxStatus::Damaged);
        }
        if (cp_item != ArchiveCache::kNoItem) {
            cache_.unpin(cp_item);
            cp_item = ArchiveCache::kNoItem;
        }
    }

    if (live == nullptr) {
        if (cp_item == ArchiveCache::kNoItem) {
            cp_item = cache_.find_floor(
                ArchiveCache::Key{volume_, stream_id, ArchiveCache::Kind::Checkpoint, start});
        }
        for (;;) {
            void* raw = cache_.arena().take(sizeof(LzxDecoder));
            if (raw == nullptr) {
                if (!cache_.evict_one()) {
                    if (cp_item != ArchiveCache::kNoItem) {
                        cache_.unpin(cp_item);
                    }
                    return fail_no_memory(item);
                }
                continue;
            }
            LzxDecoder* fresh = ::new (raw) LzxDecoder;
            bool ok = false;
            if (cp_item != ArchiveCache::kNoItem) {
                ok = restore_lzx(*fresh, cache_.data(cp_item), record, stream_id);
            } else {
                fresh->start(source_, record.data_offset, record.packed_size, record.size);
                ok = true;
            }
            if (!ok) {
                destroy_lzx(fresh, cache_.arena());
                if (cp_item != ArchiveCache::kNoItem) {
                    cache_.unpin(cp_item);
                }
                return map_failure(LzxStatus::Damaged);
            }
            const u32 added =
                cache_.add_object(dec_key, fresh, sizeof(LzxDecoder), &destroy_lzx);
            if (added == ArchiveCache::kNoItem) {
                if (!cache_.evict_one()) {
                    if (cp_item != ArchiveCache::kNoItem) {
                        cache_.unpin(cp_item);
                    }
                    return fail_no_memory(item);
                }
                continue;
            }
            dec_item = added;
            dec_pinned = true;
            live = fresh;
            if (cp_item != ArchiveCache::kNoItem) {
                cache_.unpin(cp_item);
                cp_item = ArchiveCache::kNoItem;
            }
            break;
        }
    }

    cache_.set_working_set(u64(sizeof(LzxDecoder)) + sizeof(LzxCheckpointHeader) +
                           sizeof(LzxState) + page_bytes_);

    u32 spacing = tuning_.checkpoint_spacing;
    if (spacing == 0) {
        spacing = ArchiveCache::spacing(LzxDecoder::state_bytes(), page_bytes_);
    }

    u32 ps = live->position();
    for (;;) {
        if (u64(ps) > start) {
            cache_.remove(dec_item);
            return map_failure(LzxStatus::Damaged);
        }
        if (ps > 0 && (u64(ps) % spacing) == 0) {
            store_lzx_checkpoint(*live, stream_id, ps);
        }
        const u32 remaining = record.size - ps;
        const u32 len = remaining < page_bytes_ ? remaining : page_bytes_;
        u32 page_item = ArchiveCache::kNoItem;
        const u32 error = acquire_page(item, stream_id, ps, len, page_item);
        if (error != 0) {
            cache_.remove(dec_item);
            return error;
        }
        u8* data = cache_.data(page_item);
        const u32 produced = live->read(data, len);
        if (produced < len) {
            const LzxStatus status = live->status();
            cache_.remove(page_item);
            cache_.remove(dec_item);
            return map_failure(status);
        }
        update_lzx_crc(stream_id, ps, len, data);
        if (u64(ps) == start) {
            target_page = page_item;
            break;
        }
        cache_.unpin(page_item);
        ps += page_bytes_;
    }
    if (dec_pinned) {
        cache_.unpin(dec_item);
    }
    return 0;
}

}
