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

#include "dos_internal.hpp"

#include <utility>

namespace hombre {

using namespace dos_detail;

namespace {

// One entry of the array LockRecords and UnLockRecords take: a handle and
// the record of it, with the mode. A rec_FH of 0 ends the array.
constexpr u32 rec_FH = 0;
constexpr u32 rec_Offset = 4;
constexpr u32 rec_Length = 8;
constexpr u32 rec_Mode = 12;
constexpr u32 RecordLock_SIZEOF = 16;

}

// --- records of files --------------------------------------------------------

// Whether a record of slot is held by another handle in the same file. Records
// of one handle never collide, and neither do two that are only shared; what
// is left collides when the two records overlap, in wrapping arithmetic, so
// that records that only touch do not.
bool DosOps::record_taken(const Dos& d, u32 slot, u32 offset, u32 length, bool shared) {
    const DirEntry& mine = d.files_[slot].entry;
    for (const Dos::RecordLock& r : d.record_locks_) {
        if (r.slot == slot || (r.shared && shared)) {
            continue;
        }
        const DirEntry& other = d.files_[r.slot].entry;
        if (other.volume != mine.volume || other.header_block != mine.header_block) {
            continue;
        }
        if (offset < r.offset + r.length && r.offset < offset + length) {
            return true;
        }
    }
    return false;
}

// Locks a record, waiting up to ticks for others to give it back. error is the
// code of a failure, 0 for a stream that has no records.
bool DosOps::take_record(Dos& d, u32 fh, u32 offset, u32 length, u32 mode, u32 ticks,
                         u32& error) {
    error = 0;
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    if (d.files_[slot].stream != Dos::Stream::File) {
        return false;
    }
    const u32 own = static_cast<u32>(slot);
    const u8 generation = d.files_[slot].generation;
    const bool immediate = (mode & 1) != 0;
    const bool shared = (mode & 2) != 0;
    const u64 deadline = d.exec_->now_us() + static_cast<u64>(ticks) * 20000;
    while (record_taken(d, own, offset, length, shared)) {
        if (immediate) {
            error = ERROR_LOCK_COLLISION;
            return false;
        }
        const u64 now = d.exec_->now_us();
        if (now >= deadline) {
            error = ERROR_LOCK_TIMEOUT;
            return false;
        }
        const u32 self = d.exec_->this_task();
        if (!d.record_waiters_.push_back(self)) {
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        NativeWait slept;
        const bool waited = d.exec_->wait_native(0, deadline - now, slept);
        // Only a record given back took the task off the list.
        d.record_waiters_.remove_if([self](u32 task) { return task == self; });
        if (!waited) {
            error = ERROR_LOCK_TIMEOUT;
            return false;
        }
        if (handle_slot(d, fh) != slot || d.files_[slot].generation != generation) {
            error = ERROR_INVALID_LOCK;
            return false;
        }
    }
    if (!d.record_locks_.push_back(Dos::RecordLock{own, offset, length, shared})) {
        error = ERROR_NO_FREE_STORE;
        return false;
    }
    return true;
}

// Gives one record of the handle back; the offset and length must be one it
// locked.
bool DosOps::drop_record(Dos& d, u32 fh, u32 offset, u32 length, u32& error) {
    error = 0;
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    if (d.files_[slot].stream != Dos::Stream::File) {
        return false;
    }
    const u32 own = static_cast<u32>(slot);
    const auto held = std::find_if(d.record_locks_.begin(), d.record_locks_.end(),
                                   [own, offset, length](const Dos::RecordLock& r) {
                                       return r.slot == own && r.offset == offset &&
                                              r.length == length;
                                   });
    if (held == d.record_locks_.end()) {
        error = ERROR_RECORD_NOT_LOCKED;
        return false;
    }
    d.record_locks_.erase(static_cast<u32>(held - d.record_locks_.begin()));
    wake_record_waiters(d);
    return true;
}

// Gives back every record a handle that closes had locked.
void DosOps::drop_records_of(Dos& d, u32 slot) {
    d.record_locks_.remove_if([slot](const Dos::RecordLock& r) { return r.slot == slot; });
    if (!d.record_waiters_.empty()) {
        wake_record_waiters(d);
    }
}

// Everyone waiting looks again; those still kept out wait anew.
void DosOps::wake_record_waiters(Dos& d) {
    const NothrowArray<u32> waiting = std::exchange(d.record_waiters_, {});
    for (const u32 task : waiting) {
        d.exec_->wake_native(task);
    }
}

void DosOps::lock_record(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 error = 0;
    const bool locked =
        take_record(d, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], m.cpu.d[4], m.cpu.d[5], error);
    if (native::run_ended(m)) {
        return;
    }
    if (!locked) {
        fail(d, b, error, DOSFALSE);
        return;
    }
    set_io_err(d, b, 0);
    native::set_result(m, DOSTRUE);
}

// Locks every record of the array in D1, waiting up to the ticks in D2 for
// each. The first one that fails hands back the records this call had locked
// before it, so the array is left as it was found.
void DosOps::lock_records(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 array = m.cpu.d[1];
    const u32 ticks = m.cpu.d[2];
    for (u32 at = array;; at += RecordLock_SIZEOF) {
        const u32 fh = b.r32(at + rec_FH);
        if (!b.ok()) {
            return;
        }
        if (fh == 0) {
            break;
        }
        const u32 offset = b.r32(at + rec_Offset);
        const u32 length = b.r32(at + rec_Length);
        const u32 mode = b.r32(at + rec_Mode);
        if (!b.ok()) {
            return;
        }
        u32 error = 0;
        const bool locked = take_record(d, fh, offset, length, mode, ticks, error);
        if (native::run_ended(m)) {
            return;
        }
        if (!locked) {
            u32 ignored = 0;
            for (u32 done = array; done != at; done += RecordLock_SIZEOF) {
                drop_record(d, b.r32(done + rec_FH), b.r32(done + rec_Offset),
                            b.r32(done + rec_Length), ignored);
            }
            fail(d, b, error, DOSFALSE);
            return;
        }
    }
    set_io_err(d, b, 0);
    native::set_result(m, DOSTRUE);
}

void DosOps::un_lock_record(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 error = 0;
    const bool unlocked = drop_record(d, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], error);
    if (native::run_ended(m)) {
        return;
    }
    if (!unlocked) {
        fail(d, b, error, DOSFALSE);
        return;
    }
    set_io_err(d, b, 0);
    native::set_result(m, DOSTRUE);
}

// Gives back every record of the array in D1, going on past the ones that are
// not held. IoErr is that of the last record it handled.
void DosOps::un_lock_records(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 array = m.cpu.d[1];
    bool all = true;
    u32 error = 0;
    for (u32 at = array;; at += RecordLock_SIZEOF) {
        const u32 fh = b.r32(at + rec_FH);
        if (!b.ok()) {
            return;
        }
        if (fh == 0) {
            break;
        }
        const u32 offset = b.r32(at + rec_Offset);
        const u32 length = b.r32(at + rec_Length);
        if (!b.ok()) {
            return;
        }
        all = drop_record(d, fh, offset, length, error) && all;
        if (native::run_ended(m)) {
            return;
        }
    }
    set_io_err(d, b, error);
    native::set_result(m, all ? DOSTRUE : DOSFALSE);
}

}