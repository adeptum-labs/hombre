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

#include "../nothrow_array.hpp"
#include "../types.hpp"
#include "archive_cache.hpp"
#include "archive_item.hpp"
#include "archive_source.hpp"

namespace hombre {

class LhaStream;
class LzxDecoder;

struct ArchiveReaderTuning {
    u32 page_bytes = ArchiveCache::kPageBytes;  // output page of the cache
    u32 checkpoint_spacing = 0;  // 0: ArchiveCache::spacing(state_bytes, page_bytes)
};

enum class ArchiveEvent : u8 { CrcError, DamagedData, Unsupported, NoMemory, Gone, SourceError };
struct ArchiveEventRecord { ArchiveEvent kind; u32 item; };
enum class ArchiveCheck : u8 { Unchecked, Good, Bad };

class ArchiveReader {
public:
    // cache, source and index must outlive the reader; `volume` is the id under
    // which its items live in the cache.
    ArchiveReader(ArchiveCache& cache, u32 volume, ArchiveSource& source, ArchiveIndex& index,
                  const ArchiveReaderTuning& tuning = {});
    // Builds the per-item check state and the per-stream item lists. False
    // when there is no memory.
    bool init();
    // The bytes [pos, pos + n) of item `item`, clipped at its size (got is the
    // clipped count). Returns a DOS error code of dos_errors.hpp, 0 on success.
    u32 read(u32 item, u32 pos, u8* dst, u32 n, u32& got);
    ArchiveCheck check_state(u32 item) const;
    bool gone() const;       // a read met a vanished source; atomic, never cleared
    bool no_memory() const;  // set by a failed read, cleared by the next success; atomic
    bool take_event(ArchiveEventRecord& out);  // oldest pending event; false when none
    bool has_event() const { return !events_.empty(); }

private:
    struct ItemState {
        ArchiveCheck check = ArchiveCheck::Unchecked;
        u32 cursor_pos = 0;
        u32 cursor_value = 0;
        u8 reported = 0;
    };
    // The items that read a stream, as a run of stream_order_; entries
    // without data may lie between them in the archive. ordered: their
    // offsets in the stream rise without overlap, so a search by position
    // can bisect.
    struct StreamItems {
        u32 start = 0;
        u32 count = 0;
        bool ordered = true;
    };
    // The first of a stream's items, in order, that ends after a position.
    u32 first_ending_after(const StreamItems& list, u64 pos) const;

    u32 read_stored(u32 item, const ArchiveItem& entry, const ArchiveStream& stream, u32 pos,
                    u8* dst, u32 n, u32& got);
    u32 read_compressed(u32 item, const ArchiveItem& entry, u32 stream_id, u32 pos, u8* dst,
                        u32 n, u32& got);
    u64 initial_working_set() const;
    u32 run_lha_pass(u32 item, u32 stream_id, u64 start, u32& target_page);
    u32 run_lzx_pass(u32 item, u32 stream_id, u64 start, u32& target_page);
    u32 acquire_page(u32 item, u32 stream_id, u32 ps, u32 len, u32& page_item);
    void store_lha_checkpoint(LhaStream& stream, u32 stream_id, u32 ps, u32 image_bytes);
    void store_lzx_checkpoint(const LzxDecoder& decoder, u32 stream_id, u32 ps);
    bool restore_lzx(LzxDecoder& decoder, u8* blob, const ArchiveStream& stream, u32 stream_id);
    void check_lha_crc(u32 stream_id, u16 crc);
    void update_lzx_crc(u32 stream_id, u32 ps, u32 len, const u8* data);
    u32 fail_no_memory(u32 item);
    void mark_gone(u32 item);
    void queue_event(u32 item, ArchiveEvent kind);
    void clear_no_memory();

    ArchiveCache& cache_;
    u32 volume_;
    ArchiveSource& source_;
    ArchiveIndex& index_;
    ArchiveReaderTuning tuning_;
    u32 page_bytes_;
    NothrowArray<ItemState> states_;
    NothrowArray<StreamItems> stream_items_;
    NothrowArray<u32> stream_order_;
    NothrowArray<ArchiveEventRecord> events_;
    bool gone_ = false;
    bool no_memory_ = false;
};

}
