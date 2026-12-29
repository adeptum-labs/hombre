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

#include "../../private_spaces.hpp"
#include "../../table_memory.hpp"
#include "con_handler.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

// How many bytes a CON: or RAW: window counts as having for a read.
constexpr u32 kConReadable = 0x7FFFFFFF;

// One entry of the array LockRecords and UnLockRecords take: a handle and
// the record of it, with the mode. A rec_FH of 0 ends the array.
constexpr u32 rec_FH = 0;
constexpr u32 rec_Offset = 4;
constexpr u32 rec_Length = 8;
constexpr u32 rec_Mode = 12;
constexpr u32 RecordLock_SIZEOF = 16;

}

// --- handles and locks -------------------------------------------------

// The slot of an open handle, by its BPTR alone; -1 if it is not one or
// its generation is not the slot's current one.
i64 DosOps::handle_slot(const Dos& d, u32 bptr) {
    const i64 slot = d.handle_chunks_.number_at(static_cast<u64>(bptr & kHandleBptrMask)
                                                << 2);
    if (slot < 0 || d.files_[slot].stream == Dos::Stream::Closed ||
        (bptr >> kHandleGenerationShift) !=
            (d.files_[slot].generation & kHandleGenerationMask)) {
        return -1;
    }
    return slot;
}

i64 DosOps::lock_slot(const Dos& d, u32 bptr) {
    const i64 slot = d.lock_chunks_.number_at(static_cast<u64>(bptr) << 2);
    if (slot < 0 || !d.lock_slots_[slot].used) {
        return -1;
    }
    return slot;
}

u32 DosOps::lock_serial(const Dos& d, u32 bptr) {
    const i64 slot = lock_slot(d, bptr);
    return slot >= 0 ? d.lock_slots_[slot].serial : 0;
}

i64 DosOps::assign_lock_slot(const Dos& d, u32 bptr) {
    const u64 at = static_cast<u64>(bptr) << 2;
    if (at < d.assign_locks_ || (at - d.assign_locks_) % fl_SIZEOF != 0) {
        return -1;
    }
    const u64 slot = (at - d.assign_locks_) / fl_SIZEOF;
    if (slot >= Dos::kMaxAssignLocks || !d.assign_lock_slots_[slot].used) {
        return -1;
    }
    return static_cast<i64>(slot);
}

Dos::LockSlot* DosOps::find_lock_slot(Dos& d, u32 bptr) {
    const i64 user = lock_slot(d, bptr);
    if (user >= 0) {
        return &d.lock_slots_[user];
    }
    const i64 assign = assign_lock_slot(d, bptr);
    if (assign >= 0) {
        return &d.assign_lock_slots_[assign];
    }
    return nullptr;
}

void DosOps::init_handle(Dos& d, Bus& b, u32 slot, bool interactive) {
    const u32 at = d.handle_chunks_.address(slot);
    for (u32 i = 0; i < fh_SIZEOF; i += 4) {
        b.w32(at + i, 0);
    }
    const Dos::FileSlot& f = d.files_[slot];
    const u32 type = f.stream == Dos::Stream::File  ? port_for_volume(d, f.entry.volume)
                     : f.stream == Dos::Stream::Con ? f.con_port
                                                    : d.port_[0];
    b.w32(at + fh_Interactive, interactive ? DOSTRUE : 0);
    b.w32(at + fh_Type, type);
    b.w32(at + fh_Args, slot);
}

// The lowest closed handle past the two console streams, the table grown
// for it when all are open; -1 when it cannot grow.
i64 DosOps::free_handle(Dos& d) {
    u32 slot = kConsoleOut + 1;
    while (slot < d.handle_chunks_.count() && d.files_[slot].stream != Dos::Stream::Closed) {
        ++slot;
    }
    // From chip memory, which fills from the bottom: a handle must lie
    // where its BPTR can name it.
    if (slot == d.handle_chunks_.count() &&
        !grow_table(d, d.handle_chunks_, d.files_, MEMF_CHIP,
                    (static_cast<u64>(kHandleBptrMask) + 1) << 2)) {
        return -1;
    }
    return slot;
}

// Hands bytes to the stream; false, with IoErr set, if it cannot take
// them.
bool DosOps::write_slot(Dos& d, Bus& b, u32 slot, const u8* data, u32 bytes) {
    Dos::FileSlot& f = d.files_[slot];
    if (f.stream == Dos::Stream::Console) {
        const Dos::ConsoleBinding& c = d.consoles_[f.console];
        if (c.write != nullptr && bytes != 0) {
            c.write(c.write_ctx, data, bytes);
        }
        return true;
    }
    if (f.stream == Dos::Stream::Nil) {
        return true;
    }
    if (f.stream == Dos::Stream::Con) {
        u32 error = 0;
        if (d.con_ == nullptr || d.con_->write(f.con_port, data, bytes, error) < 0) {
            set_io_err(d, b, error != 0 ? error : ERROR_OBJECT_NOT_FOUND);
            return false;
        }
        return true;
    }
    if (overlay_file_of(d, f.entry) != nullptr) {
        set_io_err(d, b, ERROR_WRITE_PROTECTED);
        return false;
    }
    f.written = true;
    RamFs* fs = ram_fs_of(d, f.entry.volume);
    if (fs == nullptr) {
        return write_disk(d, b, f, data, bytes);
    }
    if (f.entry.header_block == 0) {
        set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
        return false;
    }
    f.has_unget = false;
    f.has_last = false;
    const u32 node = f.entry.header_block - 1;
    if (ram_denies(*fs, node, kFibfWrite)) {
        set_io_err(d, b, ERROR_WRITE_PROTECTED);
        return false;
    }
    const u32 err = fs->write(node, f.pos, data, bytes);
    if (err != 0) {
        set_io_err(d, b, err);
        return false;
    }
    f.pos += bytes;
    f.entry.size = fs->node(node).size;
    return true;
}

// Copies a guest string into the sink; false if the guest faulted or
// the stream failed. The walk ends at the end of guest memory.
bool DosOps::put_guest_string(Bus& b, Sink& out, u32 addr) {
    for (;; ++addr) {
        const u32 c = b.r8(addr);
        if (!b.ok()) {
            out.flush();
            return false;
        }
        if (c == 0) {
            return true;
        }
        if (!out.put(c)) {
            return false;
        }
    }
}

// --- console and files -------------------------------------------------

Dos::FileSlot DosOps::make_file_slot(Dos::Stream stream, const DirEntry& entry,
                                       const char* path, u32 owner,
                                       bool exclusive, u8 console) {
    Dos::FileSlot s{};
    s.stream = stream;
    s.entry = entry;
    s.pos = 0;
    s.has_unget = false;
    s.unget = 0;
    s.has_last = false;
    s.last_char = 0;
    s.owner = owner;
    s.exclusive = exclusive;
    s.console = console;
    copy_cstr(s.path, path, Dos::kMaxPath);
    return s;
}

void DosOps::close_slot(Dos& d, u32 slot) {
    const u8 generation = d.files_[slot].generation;
    const u32 con_port = d.files_[slot].stream == Dos::Stream::Con ? d.files_[slot].con_port : 0;
    d.files_[slot] = make_file_slot(Dos::Stream::Closed, DirEntry{}, "");
    d.files_[slot].generation = generation;
    if (con_port != 0 && d.con_ != nullptr) {
        d.con_->close(con_port);
    }
    // Closing a handle gives the records it had locked back.
    d.record_locks_.remove_if([slot](const Dos::RecordLock& r) { return r.slot == slot; });
    if (!d.record_waiters_.empty()) {
        wake_record_waiters(d);
    }
}

// The console input of the current process: its argument line, then its
// pr_CIS console's reader.
bool DosOps::refill_console(Dos& d) {
    Dos::ProcContext& p = d.cur();
    if (p.input_pos < p.input_length) {
        return true;
    }
    const Dos::ConsoleBinding& c = d.consoles_[d.console_for_process(p.process)];
    if (c.read == nullptr) {
        return false;
    }
    u32 n = c.read(c.read_ctx, reinterpret_cast<u8*>(p.input), Dos::kMaxArgs + 1);
    if (n > Dos::kMaxArgs + 1) {
        n = Dos::kMaxArgs + 1;
    }
    p.input_pos = 0;
    p.input_length = n;
    return n > 0;
}

u32 DosOps::available_bytes(Dos& d, const Dos::FileSlot& f) {
    const u32 buffered = f.has_unget ? 1u : 0u;
    if (f.stream == Dos::Stream::Console) {
        const Dos::ProcContext& p = d.cur();
        const u32 left = p.input_length > p.input_pos ? p.input_length - p.input_pos : 0u;
        return buffered + left;
    }
    if (f.stream == Dos::Stream::Nil) {
        return buffered;
    }
    if (f.stream == Dos::Stream::Con) {
        // What a window has comes as it is typed: a read asks for all.
        return buffered + kConReadable;
    }
    const u32 size = fs_size(d, f.entry);
    const u32 left = f.pos < size ? size - f.pos : 0u;
    return buffered + left;
}

// Reads up to length bytes from slot into to, consuming any pushed-back
// byte first. False with IoErr set on a disk error.
bool DosOps::read_from_slot(Dos& d, Bus& b, u32 slot, u8* to, u32 length, u32& got) {
    got = 0;
    if (length == 0) {
        return true;
    }
    Dos::FileSlot& f = d.files_[slot];
    Dos::ProcContext& p = d.cur();
    if (f.has_unget) {
        to[0] = f.unget;
        f.has_unget = false;
        got = 1;
        if (length == 1) {
            f.last_char = to[0];
            f.has_last = true;
            return true;
        }
    }
    const u32 rem = length - got;
    if (f.stream == Dos::Stream::Console) {
        if (p.input_pos >= p.input_length && got == 0) {
            refill_console(d);
        }
        const u32 left = p.input_length > p.input_pos ? p.input_length - p.input_pos : 0u;
        const u32 n = rem < left ? rem : left;
        for (u32 i = 0; i < n; ++i) {
            to[got + i] = static_cast<u8>(p.input[p.input_pos + i]);
        }
        p.input_pos += n;
        got += n;
    } else if (f.stream == Dos::Stream::Con) {
        if (got == 0) {
            u32 error = 0;
            const i32 n = d.con_ != nullptr ? d.con_->read(f.con_port, to, rem, error) : -1;
            if (n < 0) {
                set_io_err(d, b, error != 0 ? error : ERROR_OBJECT_NOT_FOUND);
                return false;
            }
            got = static_cast<u32>(n);
        }
    } else if (f.stream != Dos::Stream::Nil) {
        const u32 size = fs_size(d, f.entry);
        const u32 left = f.pos < size ? size - f.pos : 0u;
        const u32 n = rem < left ? rem : left;
        if (n != 0) {
            u32 n_got = 0;
            const u32 err = fs_read(d, f.entry, f.pos, to + got, n, n_got);
            if (err != 0) {
                set_io_err(d, b, ram_fs_of(d, f.entry.volume) != nullptr ? err : ERROR_NOT_A_DOS_DISK);
                return false;
            }
            f.pos += n_got;
            got += n_got;
        }
    }
    if (got != 0) {
        f.last_char = to[got - 1];
        f.has_last = true;
    } else {
        f.has_last = false;
    }
    return true;
}

// Open of a CON: or RAW: name: a window of its own, which the handle's
// fh_Type is the handler port of.
void DosOps::open_con(Dos& d, Bus& b, i64 slot, const char* name) {
    if (d.con_ == nullptr) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
        return;
    }
    if (slot < 0) {
        no_memory_for(d, b, "file handle");
        return;
    }
    u32 error = 0;
    const u32 port = d.con_->open(name, error);
    if (port == 0) {
        fail(d, b, error, 0);
        return;
    }
    Dos::FileSlot f = make_file_slot(Dos::Stream::Con, DirEntry{}, "", d.cur_owner());
    f.con_port = port;
    open_slot(d, static_cast<u32>(slot), f);
    init_handle(d, b, static_cast<u32>(slot), true);
    set_io_err(d, b, 0);
    native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
}

// Open("*") of a process whose console is a CON: window: another handle
// on that window. False, with nothing done, for any other console.
bool DosOps::open_con_console(Dos& d, Bus& b, i64 slot) {
    const u32 port = d.con_ != nullptr ? b.r32(d.cur().process + pr_ConsoleTask) : 0;
    if (!b.ok() || port == 0 || !d.con_->owns(port)) {
        return false;
    }
    if (slot < 0) {
        no_memory_for(d, b, "file handle");
        return true;
    }
    d.con_->attach(port);
    Dos::FileSlot f = make_file_slot(Dos::Stream::Con, DirEntry{}, "", d.cur_owner());
    f.con_port = port;
    open_slot(d, static_cast<u32>(slot), f);
    init_handle(d, b, static_cast<u32>(slot), true);
    native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
    return true;
}

void DosOps::open(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 mode = m.cpu.d[2];
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        native::set_result(m, 0);
        return;
    }
    const i64 slot = free_handle(d);
    if (is_console(name) && open_con_console(d, b, slot)) {
        return;
    }
    if (is_con_name(name)) {
        open_con(d, b, slot, name);
        return;
    }
    if (is_console(name)) {
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        open_slot(d, static_cast<u32>(slot),
                  make_file_slot(Dos::Stream::Console, DirEntry{}, "", d.cur_owner(), false,
                                 d.console_for_process(d.cur().process)));
        init_handle(d, b, static_cast<u32>(slot), true);
        native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
        return;
    }
    if (is_nil(name)) {
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        open_slot(d, static_cast<u32>(slot),
                  make_file_slot(Dos::Stream::Nil, DirEntry{}, "", d.cur_owner()));
        init_handle(d, b, static_cast<u32>(slot), false);
        native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
        return;
    }
    if (mode != MODE_OLDFILE && mode != MODE_NEWFILE && mode != MODE_READWRITE) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
        return;
    }
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve(d, b, name, vol, resolved, error)) {
        if (b.ok()) {
            fail(d, b, error, 0);
        }
        return;
    }
    // MODE_NEWFILE makes a file of the directory, which hides the
    // built-in one; the built-in bytes themselves take no write.
    const Dos::OverlayFile* builtin =
        mode == MODE_NEWFILE ? nullptr : overlay_file_for_change(d, vol, resolved);
    if (builtin != nullptr) {
        if (mode != MODE_OLDFILE) {
            fail(d, b, ERROR_WRITE_PROTECTED, 0);
            return;
        }
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        char canonical[Dos::kMaxPath];
        fs_canonical(d, vol, resolved, canonical);
        open_slot(d, static_cast<u32>(slot),
                  make_file_slot(Dos::Stream::File, overlay_entry(vol, *builtin), canonical,
                                 d.cur_owner()));
        init_handle(d, b, static_cast<u32>(slot), false);
        native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
        return;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        open_disk(d, b, slot, vol, resolved, mode);
        return;
    }

    u32 node = RamFs::kNone;
    bool exclusive = false;
    auto create_ram_leaf = [&]() -> bool {
        if (resolved[0] == '\0') {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
            return false;
        }
        char parent[Dos::kMaxPath];
        const char* leaf = nullptr;
        split_parent_and_leaf(resolved, parent, leaf);
        u32 parent_node = RamFs::kNone;
        const u32 p_err = fs->find_path(parent, parent_node);
        if (p_err != 0) {
            fail(d, b, p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err, 0);
            return false;
        }
        if (!fs->node(parent_node).is_dir) {
            fail(d, b, ERROR_DIR_NOT_FOUND, 0);
            return false;
        }
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return false;
        }
        u32 existing = RamFs::kNone;
        if (fs->find(parent_node, leaf, existing) == 0 &&
            ram_denies(*fs, existing, kFibfWrite)) {
            fail(d, b, ERROR_WRITE_PROTECTED, 0);
            return false;
        }
        const u32 c_err = fs->create_file(parent_node, leaf, node);
        if (c_err != 0) {
            fail(d, b, c_err, 0);
            return false;
        }
        return true;
    };

    if (mode == MODE_NEWFILE) {
        if (!create_ram_leaf()) {
            return;
        }
        exclusive = true;
    } else {
        const u32 err = fs->find_path(resolved, node);
        if (err == 0) {
            if (fs->node(node).is_dir) {
                fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
                return;
            }
            const u32 needs = mode == MODE_READWRITE ? kFibfWrite : kFibfRead;
            if (ram_denies(*fs, node, needs)) {
                fail(d, b, needs == kFibfWrite ? ERROR_WRITE_PROTECTED : ERROR_READ_PROTECTED,
                     0);
                return;
            }
            if (ram_node_busy(d, vol, node, false)) {
                fail(d, b, ERROR_OBJECT_IN_USE, 0);
                return;
            }
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
        } else if (mode == MODE_READWRITE && err == ERROR_OBJECT_NOT_FOUND) {
            if (!create_ram_leaf()) {
                return;
            }
        } else {
            fail(d, b, err, 0);
            return;
        }
    }
    const DirEntry entry = ram_entry(*fs, vol, node);
    char canonical[Dos::kMaxPath];
    ram_node_path(*fs, node, canonical);
    open_slot(d, static_cast<u32>(slot),
              make_file_slot(Dos::Stream::File, entry, canonical, d.cur_owner(), exclusive));
    retain_entry(d, entry);
    init_handle(d, b, static_cast<u32>(slot), false);
    native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
}

// Releases the handle; ignore it, and leave the console streams open.
void DosOps::close_handle(Dos& d, u32 bptr) {
    const i64 slot = handle_slot(d, bptr);
    if (slot > static_cast<i64>(kConsoleOut)) {
        const Dos::FileSlot& f = d.files_[slot];
        if (f.written && f.stream == Dos::Stream::File) {
            char path[Dos::kMaxPath];
            copy_cstr(path, f.path, Dos::kMaxPath);
            const VolumeId vol = f.entry.volume;
            if (writable_disk(d, vol)) {
                finish_write(d, vol, FsError::Ok);
            }
            release_entry(d, f.entry);
            close_slot(d, static_cast<u32>(slot));
            notify_changed(d, vol, path);
            if (d.file_closed_ != nullptr) {
                d.file_closed_(d.file_closed_ctx_, path);
            }
            return;
        }
        release_entry(d, f.entry);
        close_slot(d, static_cast<u32>(slot));
    }
}

// True when a request on request hears about a change at changed: the
// same path, or a directory directly holding it.
bool DosOps::notify_path_matches(const char* request, const char* changed) {
    u32 at = 0;
    for (; request[at] != '\0' && changed[at] != '\0'; ++at) {
        if (upper(request[at]) != upper(changed[at])) {
            return false;
        }
    }
    if (request[at] == '\0' && changed[at] == '\0') {
        return true;
    }
    if (request[at] != '\0') {
        return false;
    }
    if (at != 0) {
        if (changed[at] != '/') {
            return false;
        }
        ++at;
    }
    if (changed[at] == '\0') {
        return false;
    }
    for (; changed[at] != '\0'; ++at) {
        if (changed[at] == '/') {
            return false;
        }
    }
    return true;
}

// Sends the notification a request asks for.
void DosOps::send_notification(Dos& d, Dos::NotifySlot& slot) {
    Bus b(*d.m_);
    const u32 request = slot.request;
    const u32 flags = b.r32(request + nr_Flags);
    if (!b.ok()) {
        return;
    }
    if ((flags & NRF_SEND_MESSAGE) != 0) {
        const u32 count = b.r32(request + nr_MsgCount);
        const u32 port = b.r32(request + nr_Port);
        if (!b.ok() || port == 0) {
            return;
        }
        if ((flags & NRF_WAIT_REPLY) != 0 && count > 0) {
            return;
        }
        const u32 message =
            d.exec_->alloc_mem(NotifyMessage_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
        if (message == 0) {
            return;
        }
        b.w8(message + LN_TYPE, NT_MESSAGE);
        b.w16(message + mn_Length, NotifyMessage_SIZEOF);
        b.w32(message + mn_ReplyPort, d.notify_reply_port_);
        b.w32(message + nm_Class, NOTIFY_CLASS);
        b.w16(message + nm_Code, NOTIFY_CODE);
        b.w32(message + nm_NReq, request);
        if (!b.ok() || !d.exec_->post_message(port, message)) {
            d.exec_->free_mem(message, NotifyMessage_SIZEOF);
            return;
        }
        b.w32(request + nr_MsgCount, count + 1);
        return;
    }
    if ((flags & NRF_SEND_SIGNAL) != 0) {
        const u32 task = b.r32(request + nr_Task);
        const u32 bit = b.r8(request + nr_SignalNum);
        if (b.ok() && bit < 32) {
            d.exec_->signal_task(task, 1u << bit);
        }
    }
}

// Tells every request that watches the changed path.
void DosOps::notify_changed(Dos& d, VolumeId vol, const char* path) {
    for (Dos::NotifySlot& slot : d.notifies_) {
        if (slot.vol == vol && notify_path_matches(slot.path, path)) {
            send_notification(d, slot);
        }
    }
}

// The reply port's handler: a sent message came back, so the request may
// send another if it waits for replies.
// What exec must not free with an ended program: a NotifyRequest dos
// still watches for, and the port it sends to.
void DosOps::keep_notify_requests(void* ctx) {
    Dos& d = of(ctx);
    for (const Dos::NotifySlot& slot : d.notifies_) {
        d.exec_->keep_block_at(slot.request);
        u32 port = 0;
        if (d.m_->mem.read32(slot.request + nr_Port, port) && port != 0) {
            d.exec_->keep_block_at(port);
        }
    }
}

void DosOps::notify_reply(void* ctx, u32 message) {
    Dos& d = of(ctx);
    if (d.m_ == nullptr) {
        return;
    }
    Bus b(*d.m_);
    const u32 request = b.r32(message + nm_NReq);
    if (!b.ok()) {
        return;
    }
    for (Dos::NotifySlot& slot : d.notifies_) {
        if (slot.request == request) {
            const u32 count = b.r32(request + nr_MsgCount);
            if (b.ok() && count > 0) {
                b.w32(request + nr_MsgCount, count - 1);
            }
            break;
        }
    }
    d.exec_->free_mem(message, NotifyMessage_SIZEOF);
}

// StartNotify(request D1): remembers the request for the path it names
// and sends the notification it asks for when that path changes.
void DosOps::start_notify(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 request = native::guest_address(m, m.cpu.d[1]);
    if (request == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    const u32 name = b.r32(request + nr_Name);
    if (!b.ok()) {
        return;
    }
    char path[kMaxName];
    if (name == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    if (!read_name(d, b, name, path)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve(d, b, path, vol, resolved, error)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return;
    }
    Dos::NotifySlot* slot = d.notifies_.add();
    if (slot == nullptr) {
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    char full[Dos::kMaxPath + 32];
    if (!format_volume_path(path_volume_name(d, vol), resolved, full, sizeof full)) {
        d.notifies_.remove(slot);
        fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
        return;
    }
    const u32 bytes = length_of(full) + 1;
    const u32 full_name = d.exec_->alloc_mem(bytes, MEMF_PUBLIC);
    if (full_name == 0) {
        d.notifies_.remove(slot);
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    for (u32 i = 0; i < bytes; ++i) {
        b.w8(full_name + i, static_cast<u8>(full[i]));
    }
    slot->request = request;
    slot->vol = vol;
    slot->full_name_bytes = bytes;
    copy_cstr(slot->path, resolved, Dos::kMaxPath);
    b.w32(request + nr_FullName, full_name);
    b.w32(request + nr_MsgCount, 0);
    if (!b.ok()) {
        d.exec_->free_mem(full_name, bytes);
        d.notifies_.remove(slot);
        return;
    }
    if ((b.r32(request + nr_Flags) & NRF_NOTIFY_INITIAL) != 0) {
        send_notification(d, *slot);
    }
    native::set_result(m, DOSTRUE);
}

// EndNotify(request D1): forgets the request. Messages already sent are
// freed when they come back.
void DosOps::end_notify(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 request = native::guest_address(m, m.cpu.d[1]);
    Dos::NotifySlot* slot = d.notifies_.find_if(
        [request](const Dos::NotifySlot& s) { return s.request == request; });
    if (slot == nullptr) {
        return;
    }
    const u32 full_name = b.r32(request + nr_FullName);
    if (b.ok() && full_name != 0) {
        d.exec_->free_mem(full_name, slot->full_name_bytes);
    }
    b.w32(request + nr_FullName, 0);
    d.notifies_.remove(slot);
}

// Close(0) does nothing; the console streams stay open whatever is
// closed.
void DosOps::close(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 fh = m.cpu.d[1];
    if (fh == 0) {
        native::set_result(m, DOSTRUE);
        return;
    }
    if (handle_slot(d, fh) < 0) {
        LogLine().text("dos: Close of a bad file handle ").hex(fh).send();
        native::set_result(m, DOSFALSE);
        return;
    }
    close_handle(d, fh);
    native::set_result(m, DOSTRUE);
}

// The checks of Read and the bytes it can return: the handle must be
// open and length not negative.
bool DosOps::read_setup(Dos& d, Bus& b, u32 fh, u32 length, u32& slot, u32& n, u32& error) {
    n = 0;
    const i64 found = handle_slot(d, fh);
    if (found < 0) {
        log_bad_handle("Read from", fh);
        error = ERROR_INVALID_LOCK;
    } else if ((length & 0x80000000) != 0) {
        error = ERROR_BAD_NUMBER;
    } else {
        slot = static_cast<u32>(found);
        if (length != 0 && d.files_[slot].stream == Dos::Stream::Console &&
            available_bytes(d, d.files_[slot]) == 0) {
            refill_console(d);
        }
        const u32 avail = available_bytes(d, d.files_[slot]);
        n = length < avail ? length : avail;
        if (n == 0) {
            d.files_[slot].has_last = false;
        }
        return true;
    }
    set_io_err(d, b, error);
    return false;
}

namespace {

// What dos copies private memory through.
constexpr u32 kStagingBytes = 64u << 10;

}  // namespace

// Reads into private memory through a buffer of its own: a handler may
// wait, and meanwhile another task of the program may unmap the memory, so
// each piece goes in only after its read, with the memory looked up again.
void DosOps::read_into_private(Dos& d, Bus& b, u32 slot, u32 buffer, u32 n) {
    if (b.bytes_at(buffer, n) == nullptr) {
        return;
    }
    u8* staging = static_cast<u8*>(TableMemory::take(kStagingBytes));
    if (staging == nullptr) {
        set_io_err(d, b, ERROR_NO_FREE_STORE);
        native::set_result(b.machine(), 0xFFFFFFFF);
        return;
    }
    u32 done = 0;
    bool ok = true;
    while (done < n) {
        const u32 want = n - done < kStagingBytes ? n - done : kStagingBytes;
        u32 got = 0;
        ok = read_from_slot(d, b, slot, staging, want, got);
        if (!ok) {
            break;
        }
        u8* to = got != 0 ? b.bytes_at(buffer + done, got) : nullptr;
        if (got != 0 && to == nullptr) {
            TableMemory::give(staging);
            return;
        }
        if (got != 0) {
            __builtin_memcpy(to, staging, got);
        }
        done += got;
        if (got < want) {
            break;
        }
    }
    TableMemory::give(staging);
    native::set_result(b.machine(), ok ? done : 0xFFFFFFFF);
}

// Writes from private memory the same way: each piece is copied out under
// the lock before the handler may wait.
void DosOps::write_from_private(Dos& d, Bus& b, u32 slot, u32 buffer, u32 n) {
    u8* staging = static_cast<u8*>(TableMemory::take(kStagingBytes));
    if (staging == nullptr) {
        fail(d, b, ERROR_NO_FREE_STORE, 0xFFFFFFFF);
        return;
    }
    u32 done = 0;
    while (done < n) {
        const u32 piece = n - done < kStagingBytes ? n - done : kStagingBytes;
        const u8* from = b.bytes_at(buffer + done, piece);
        if (from == nullptr) {
            TableMemory::give(staging);
            return;
        }
        __builtin_memcpy(staging, from, piece);
        if (!write_slot(d, b, slot, staging, piece)) {
            TableMemory::give(staging);
            native::set_result(b.machine(), 0xFFFFFFFF);
            return;
        }
        done += piece;
    }
    TableMemory::give(staging);
    native::set_result(b.machine(), n);
}

void DosOps::read(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 slot = 0;
    u32 n = 0;
    u32 error = 0;
    if (!read_setup(d, b, m.cpu.d[1], m.cpu.d[3], slot, n, error)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    if (n == 0) {
        native::set_result(m, 0);
        return;
    }
    if (in_private_window(native::guest_address(m, m.cpu.d[2]))) {
        b.allow_private();
        read_into_private(d, b, slot, m.cpu.d[2], n);
        return;
    }
    u8* to = b.bytes_at(m.cpu.d[2], n);
    if (to == nullptr) {
        return;
    }
    u32 got = 0;
    const bool ok = read_from_slot(d, b, slot, to, n, got);
    wrote_guest(m, m.cpu.d[2], ok ? got : n);
    native::set_result(m, ok ? got : 0xFFFFFFFF);
}

void DosOps::write_to_fh(Dos& d, Bus& b, u32 fh, u32 buffer, u32 length, const char* what) {
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle(what, fh);
        fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
        return;
    }
    if ((length & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
        return;
    }
    if (length != 0 && in_private_window(native::guest_address(b.machine(), buffer))) {
        b.allow_private();
        write_from_private(d, b, static_cast<u32>(slot), buffer, length);
        return;
    }
    const u8* from = length != 0 ? b.bytes_at(buffer, length) : nullptr;
    if (length != 0 && from == nullptr) {
        return;
    }
    const bool ok = write_slot(d, b, static_cast<u32>(slot), from, length);
    native::set_result(b.machine(), ok ? length : 0xFFFFFFFF);
}

void DosOps::write(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    write_to_fh(d, b, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], "Write to");
}

void DosOps::write_chars(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = b.r32(d.cur().process + pr_COS);
    if (b.ok()) {
        write_to_fh(d, b, fh, m.cpu.d[1], m.cpu.d[2], "WriteChars to");
    }
}

// Seek returns the old position; a position outside the file is an
// error that leaves it where it was.
bool DosOps::seek_setup(Dos& d, Bus& b, u32 fh, i32 offset, u32 mode, u32& old, u32& error) {
    old = 0;
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("Seek on", fh);
        error = ERROR_INVALID_LOCK;
    } else {
        Dos::FileSlot& f = d.files_[slot];
        if (f.stream == Dos::Stream::Console || f.stream == Dos::Stream::Con) {
            error = ERROR_ACTION_NOT_KNOWN;
        } else {
            const u32 size = fs_size(d, f.entry);
            i64 from = 0;
            if (mode == OFFSET_BEGINNING) {
                from = 0;
            } else if (mode == OFFSET_CURRENT) {
                from = f.pos;
            } else if (mode == OFFSET_END) {
                from = size;
            } else {
                error = ERROR_SEEK_ERROR;
                set_io_err(d, b, error);
                return false;
            }
            const i64 to = from + offset;
            if (to < 0 || to > static_cast<i64>(size)) {
                error = ERROR_SEEK_ERROR;
                set_io_err(d, b, error);
                return false;
            }
            old = f.pos;
            f.pos = static_cast<u32>(to);
            f.has_unget = false;
            f.has_last = false;
            set_io_err(d, b, 0);
            return true;
        }
    }
    set_io_err(d, b, error);
    return false;
}

void DosOps::seek(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    u32 old = 0;
    u32 error = 0;
    if (!seek_setup(d, b, m.cpu.d[1], static_cast<i32>(m.cpu.d[2]), m.cpu.d[3], old,
                    error)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    native::set_result(m, old);
}

void DosOps::set_file_size(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("SetFileSize on", fh);
        fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
        return;
    }
    Dos::FileSlot& f = d.files_[slot];
    if (f.stream == Dos::Stream::Console || f.stream == Dos::Stream::Con) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, 0xFFFFFFFF);
        return;
    }
    if (overlay_file_of(d, f.entry) != nullptr) {
        fail(d, b, ERROR_WRITE_PROTECTED, 0xFFFFFFFF);
        return;
    }
    if (!writable(d, f.entry.volume)) {
        fail(d, b, ERROR_DISK_WRITE_PROTECTED, 0xFFFFFFFF);
        return;
    }
    if (f.entry.header_block == 0) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, 0xFFFFFFFF);
        return;
    }
    const u32 node = f.entry.header_block - 1;
    const u32 cur_size = fs_size(d, f.entry);
    const u32 mode = m.cpu.d[3];
    i64 from = 0;
    if (mode == OFFSET_BEGINNING) {
        from = 0;
    } else if (mode == OFFSET_CURRENT) {
        from = f.pos;
    } else if (mode == OFFSET_END) {
        from = cur_size;
    } else {
        fail(d, b, ERROR_SEEK_ERROR, 0xFFFFFFFF);
        return;
    }
    const i64 new_size = from + static_cast<i64>(static_cast<__INT32_TYPE__>(m.cpu.d[2]));
    if (new_size < 0 || new_size > 0xFFFFFFFFll) {
        fail(d, b, ERROR_SEEK_ERROR, 0xFFFFFFFF);
        return;
    }
    const u32 target = static_cast<u32>(new_size);
    u32 err = 0;
    RamFs* fs = ram_fs_of(d, f.entry.volume);
    if (fs == nullptr) {
        err = disk_denies(d, f.entry, kFibfWrite)
                  ? ERROR_WRITE_PROTECTED
              : archive_file_guarded(d, f.entry.volume, f.entry.header_block)
                  ? ERROR_OBJECT_IN_USE
                  : finish_write(d, f.entry.volume,
                                 adf_set_size(d.drives_[f.entry.volume].volume,
                                              f.entry.header_block, target, amiga_now(d)));
    } else if (ram_denies(*fs, node, kFibfWrite)) {
        fail(d, b, ERROR_WRITE_PROTECTED, 0xFFFFFFFF);
        return;
    } else {
        err = fs->set_size(node, target);
    }
    if (err != 0) {
        fail(d, b, err, 0xFFFFFFFF);
        return;
    }
    f.entry.size = target;
    if (f.pos > target) {
        f.pos = target;
        f.has_unget = false;
        f.has_last = false;
    }
    set_io_err(d, b, 0);
    native::set_result(m, target);
}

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

void DosOps::input(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = b.r32(d.cur().process + pr_CIS);
    native::set_result(m, fh);
}

void DosOps::output(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = b.r32(d.cur().process + pr_COS);
    native::set_result(m, fh);
}

void DosOps::select(Machine& m, Dos& d, u32 field) {
    Bus b(m);
    Dos::ProcContext& p = d.cur();
    const u32 old = b.r32(p.process + field);
    b.w32(p.process + field, m.cpu.d[1]);
    native::set_result(m, old);
}

void DosOps::select_input(void* ctx, Machine& m) { select(m, of(ctx), pr_CIS); }
void DosOps::select_output(void* ctx, Machine& m) { select(m, of(ctx), pr_COS); }

// The slot of the handle in D1 for an output call, or -1 with IoErr set
// and the bad handle logged.
i64 DosOps::output_slot(Dos& d, Bus& b, u32 fh, const char* what) {
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle(what, fh);
        set_io_err(d, b, ERROR_INVALID_LOCK);
    }
    return slot;
}

// PutStr returns 0 or the IoErr code.
void DosOps::put_str(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = b.r32(d.cur().process + pr_COS);
    if (!b.ok()) {
        return;
    }
    const i64 slot = output_slot(d, b, fh, "PutStr to");
    if (slot < 0) {
        native::set_result(m, ERROR_INVALID_LOCK);
        return;
    }
    Sink out(d, b, static_cast<u32>(slot));
    const bool ok = put_guest_string(b, out, m.cpu.d[1]) && out.flush();
    if (b.ok()) {
        native::set_result(m, ok ? 0 : b.r32(d.cur().process + pr_Result2));
    }
}

u32 DosOps::error_stream(Dos& d, Bus& b) {
    const u32 process = d.cur().process;
    const u32 error = b.r32(process + pr_CES);
    return error != 0 ? error : b.r32(process + pr_COS);
}

// ErrorOutput: the stream for diagnostics, which is Output() while the
// process has none of its own.
void DosOps::error_output(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = error_stream(d, b);
    if (b.ok()) {
        native::set_result(m, fh);
    }
}

// PutErrStr writes the string to ErrorOutput() and returns 0, or -1 if the
// stream is no handle or failed.
void DosOps::put_err_str(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = error_stream(d, b);
    if (!b.ok()) {
        return;
    }
    const i64 slot = output_slot(d, b, fh, "PutErrStr to");
    if (slot < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    Sink out(d, b, static_cast<u32>(slot));
    const bool ok = put_guest_string(b, out, m.cpu.d[1]) && out.flush();
    if (b.ok()) {
        native::set_result(m, ok ? 0 : 0xFFFFFFFF);
    }
}

void DosOps::fput_c(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = output_slot(d, b, m.cpu.d[1], "FPutC to");
    const u8 c = static_cast<u8>(m.cpu.d[2]);
    if (slot < 0 || !write_slot(d, b, static_cast<u32>(slot), &c, 1)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    native::set_result(m, c);
}

void DosOps::fputs(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = output_slot(d, b, m.cpu.d[1], "FPuts to");
    if (slot < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    Sink out(d, b, static_cast<u32>(slot));
    const bool ok = put_guest_string(b, out, m.cpu.d[2]) && out.flush();
    native::set_result(m, ok ? 0 : 0xFFFFFFFF);
}

// Formats as RawDoFmt does and returns the count of bytes written, -1
// if the stream failed.
void DosOps::printf_to(Machine& m, Dos& d, u32 fh, u32 format, u32 args, const char* what) {
    Bus b(m);
    const i64 slot = output_slot(d, b, fh, what);
    if (slot < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    Sink out(d, b, static_cast<u32>(slot));
    u32 data = args;
    const bool ok = d.exec_->format_text(b, format, data, FormatSink(out));
    out.flush();
    if (!b.ok()) {
        return;
    }
    native::set_result(m, ok && !out.failed ? out.total : 0xFFFFFFFF);
}

void DosOps::vfprintf(void* ctx, Machine& m) {
    printf_to(m, of(ctx), m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], "VFPrintf to");
}

void DosOps::vprintf(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = b.r32(d.cur().process + pr_COS);
    if (b.ok()) {
        printf_to(m, d, fh, m.cpu.d[1], m.cpu.d[2], "VPrintf to");
    }
}

void DosOps::flush(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (handle_slot(d, m.cpu.d[1]) < 0) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    native::set_result(m, DOSTRUE);
}

// The console takes raw and cooked mode alike; a file has no mode.
void DosOps::set_mode(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = output_slot(d, b, m.cpu.d[1], "SetMode on");
    if (slot < 0) {
        native::set_result(m, DOSFALSE);
    } else if (d.files_[slot].stream == Dos::Stream::Con) {
        d.con_->set_mode(d.files_[slot].con_port, m.cpu.d[2] != 0);
        native::set_result(m, DOSTRUE);
    } else if (d.files_[slot].stream != Dos::Stream::Console) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
    } else {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::fget_c(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("FGetC from", fh);
        fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
        return;
    }
    u8 c = 0;
    u32 got = 0;
    if (!read_from_slot(d, b, static_cast<u32>(slot), &c, 1, got)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    if (got == 0) {
        set_io_err(d, b, 0);
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    native::set_result(m, c);
}

void DosOps::unget_c(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const u32 ch = m.cpu.d[2];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("UnGetC on", fh);
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    Dos::FileSlot& f = d.files_[slot];
    if (f.has_unget) {
        native::set_result(m, DOSFALSE);
        return;
    }
    if (ch == 0xFFFFFFFF) {
        if (!f.has_last) {
            native::set_result(m, DOSFALSE);
            return;
        }
        f.unget = f.last_char;
    } else {
        f.unget = static_cast<u8>(ch);
    }
    f.has_unget = true;
    f.has_last = false;
    native::set_result(m, DOSTRUE);
}

void DosOps::fgets(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const u32 buf = m.cpu.d[2];
    const u32 len = m.cpu.d[3];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("FGets from", fh);
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    if (buf == 0 || len == 0 || (len & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0);
        return;
    }
    u32 i = 0;
    while (i < len - 1) {
        u8 c = 0;
        u32 got = 0;
        if (!read_from_slot(d, b, static_cast<u32>(slot), &c, 1, got)) {
            native::set_result(m, 0);
            return;
        }
        if (got == 0) {
            if (i == 0) {
                set_io_err(d, b, 0);
                native::set_result(m, 0);
                return;
            }
            break;
        }
        b.w8(buf + i, c);
        if (!b.ok()) {
            return;
        }
        ++i;
        if (c == '\n') {
            break;
        }
    }
    b.w8(buf + i, 0);
    if (b.ok()) {
        wrote_guest(m, buf, i + 1);
        native::set_result(m, buf);
    }
}

void DosOps::fread(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const u32 buf = m.cpu.d[2];
    const u32 blocklen = m.cpu.d[3];
    const u32 blocks = m.cpu.d[4];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("FRead from", fh);
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    if ((blocklen & 0x80000000) != 0 || (blocks & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0);
        return;
    }
    if (blocklen == 0 || blocks == 0) {
        native::set_result(m, 0);
        return;
    }
    if (d.files_[slot].stream == Dos::Stream::Console &&
        available_bytes(d, d.files_[slot]) == 0) {
        refill_console(d);
    }
    const u64 want = static_cast<u64>(blocklen) * blocks;
    const u32 avail = available_bytes(d, d.files_[slot]);
    const u32 n = want < avail ? static_cast<u32>(want) : avail;
    if (n == 0) {
        d.files_[slot].has_last = false;
        set_io_err(d, b, 0);
        native::set_result(m, 0);
        return;
    }
    u8* to = b.bytes_at(buf, n);
    if (to == nullptr) {
        return;
    }
    u32 got = 0;
    const bool ok = read_from_slot(d, b, static_cast<u32>(slot), to, n, got);
    wrote_guest(m, buf, ok ? got : n);
    native::set_result(m, ok ? got / blocklen : 0);
}

void DosOps::fwrite(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const u32 buf = m.cpu.d[2];
    const u32 blocklen = m.cpu.d[3];
    const u32 blocks = m.cpu.d[4];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        log_bad_handle("FWrite to", fh);
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    if ((blocklen & 0x80000000) != 0 || (blocks & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0);
        return;
    }
    if (blocklen == 0 || blocks == 0) {
        native::set_result(m, 0);
        return;
    }
    const u64 total = static_cast<u64>(blocklen) * blocks;
    const u32 bytes = total > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(total);
    const u8* from = b.bytes_at(buf, bytes);
    if (from == nullptr) {
        return;
    }
    const bool ok = write_slot(d, b, static_cast<u32>(slot), from, bytes);
    native::set_result(m, ok ? blocks : 0);
}

// BCPL-style formatting (%S, %T, %N, %I, %U, %X, %O, %C, %$, %%) from
// an array of 32-bit values.
void DosOps::vfwritef(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = output_slot(d, b, m.cpu.d[1], "VFWritef to");
    if (slot < 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    u32 fmt = m.cpu.d[2];
    u32 argv = m.cpu.d[3];
    Sink sink(d, b, static_cast<u32>(slot));
    native::format_detail::Capped<Sink> out{sink, native::format_detail::kMaxOutput};
    for (;;) {
        u32 c = b.r8(fmt++);
        if (!b.ok()) {
            sink.flush();
            return;
        }
        if (c == 0) {
            break;
        }
        if (c != '%') {
            if (!out.put(c)) {
                sink.flush();
                native::set_result(m, 0xFFFFFFFF);
                return;
            }
            continue;
        }
        u32 width = 0;
        c = b.r8(fmt++);
        while (c >= '0' && c <= '9' && b.ok()) {
            if (width < native::format_detail::kMaxWidth) {
                width = width * 10 + (c - '0');
            }
            c = b.r8(fmt++);
        }
        if (!b.ok()) {
            sink.flush();
            return;
        }
        bool ok = true;
        const char uc = upper(static_cast<char>(c));
        if (uc == '\0') {
            --fmt;
        } else if (uc == '%') {
            ok = out.put('%');
        } else if (uc == '$') {
            argv += 4;
        } else if (uc == 'C') {
            const u32 v = b.r32(argv);
            argv += 4;
            if (!b.ok()) {
                sink.flush();
                return;
            }
            const u32 pad = width > 1 ? width - 1 : 0;
            ok = out.put(v & 0xFF) && native::format_detail::repeat(out, ' ', pad);
        } else if (uc == 'S' || uc == 'T') {
            const u32 ptr = b.r32(argv);
            argv += 4;
            if (!b.ok()) {
                sink.flush();
                return;
            }
            u32 len = 0;
            if (ptr != 0) {
                for (;; ++len) {
                    const u32 ch = b.r8(ptr + len);
                    if (!b.ok()) {
                        sink.flush();
                        return;
                    }
                    if (ch == 0) {
                        break;
                    }
                    if (!out.put(ch)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok && width > len) {
                ok = native::format_detail::repeat(out, ' ', width - len);
            }
        } else if (uc == 'N' || uc == 'I' || uc == 'U' || uc == 'X') {
            u32 v = b.r32(argv);
            argv += 4;
            if (!b.ok()) {
                sink.flush();
                return;
            }
            bool negative = false;
            if ((uc == 'N' || uc == 'I') && (v & 0x80000000) != 0) {
                negative = true;
                v = 0u - v;
            }
            char digits[12];
            format_u64(digits, sizeof digits, v, uc == 'X' ? 16 : 10);
            if (uc == 'X') {
                for (char* p = digits; *p != '\0'; ++p) {
                    *p = *p >= 'a' && *p <= 'f' ? static_cast<char>(*p - 'a' + 'A') : *p;
                }
            }
            const native::format_detail::Field f{width, false, uc == 'X'};
            ok = native::format_detail::put_number(out, f, negative, digits);
        } else if (uc == 'O') {
            u32 v = b.r32(argv);
            argv += 4;
            if (!b.ok()) {
                sink.flush();
                return;
            }
            char buf[12];
            u32 n = 0;
            do {
                buf[n++] = static_cast<char>('0' + (v & 7));
                v >>= 3;
            } while (v != 0);
            char digits[12];
            for (u32 i = 0; i < n; ++i) {
                digits[i] = buf[n - 1 - i];
            }
            digits[n] = '\0';
            const native::format_detail::Field f{width, false, false};
            ok = native::format_detail::put_number(out, f, false, digits);
        } else {
            ok = out.put(c);
        }
        if (!ok) {
            sink.flush();
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
    }
    sink.flush();
    if (b.ok()) {
        native::set_result(m, sink.failed ? 0xFFFFFFFF : sink.total);
    }
}

void DosOps::is_interactive(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = handle_slot(d, m.cpu.d[1]);
    if (slot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    const Dos::Stream stream = d.files_[slot].stream;
    native::set_result(m, stream == Dos::Stream::Console || stream == Dos::Stream::Con
                              ? DOSTRUE
                              : DOSFALSE);
}

void DosOps::set_vbuf(void*, Machine& m) { native::set_result(m, 0); }

}
