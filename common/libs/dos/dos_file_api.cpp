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

#include "../../hunk.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

// dos's gated functions.
constexpr FunctionDef kExamine{dos_lvo::Examine, "Examine", DosOps::examine, 2,
                               {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kExNext{dos_lvo::ExNext, "ExNext", DosOps::ex_next, 2,
                              {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kInfo{dos_lvo::Info, "Info", DosOps::info, 2, {Reg::D1, Reg::D2}, false, 0,
                            false};

// What a hunk load allocated, so that a failed load can give it back.
struct SegmentTracker {
    Exec* exec;
    u32 addr[kMaxHunks];
    u32 bytes[kMaxHunks];
    u32 count;

    static u32 alloc(void* ctx, u32 bytes, u32 flags) {
        SegmentTracker& t = *static_cast<SegmentTracker*>(ctx);
        if (t.count == kMaxHunks) {
            return 0;
        }
        const u32 at = t.exec->alloc_mem(bytes, MEMF_PUBLIC | flags);
        if (at != 0) {
            t.addr[t.count] = at;
            t.bytes[t.count] = bytes;
            ++t.count;
        }
        return at;
    }

    void free_all() {
        while (count > 0) {
            --count;
            exec->free_mem(addr[count], bytes[count]);
        }
    }
};

}

// body of: LoadSeg load_seg load_seg_lvo
u32 Dos::load_seg_body(const char* path) {
    if (m_ == nullptr || path == nullptr) {
        return 0;
    }
    Bus b(*m_);
    char name[kMaxName];
    u32 length = 0;
    while (path[length] != '\0') {
        if (++length == kMaxName) {
            DosOps::set_io_err(*this, b, ERROR_INVALID_COMPONENT_NAME);
            return 0;
        }
    }
    for (u32 i = 0; i <= length; ++i) {
        name[i] = path[i];
    }
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            DosOps::set_io_err(*this, b, error);
        }
        return 0;
    }
    if (entry.is_dir) {
        DosOps::set_io_err(*this, b, ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    const u32 file_size = DosOps::fs_size(*this, entry);
    if (file_size == 0) {
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    // The file is read into guest memory for the loader and dropped after.
    const u32 file = exec_->raw_alloc(file_size, MEMF_PUBLIC);
    if (file == 0) {
        DosOps::set_io_err(*this, b, ERROR_NO_FREE_STORE);
        return 0;
    }
    u32 got = 0;
    if (DosOps::fs_read(*this, entry, 0, m_->mem.base + file, file_size, got) != 0) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_NOT_A_DOS_DISK);
        return 0;
    }
    // A file that does not start with HUNK_HEADER is no executable; one
    // that does but fails to load is a bad one.
    u32 magic = 0;
    if (got < 4 || !m_->mem.read32(file, magic) || magic != hunk_detail::kHunkHeader) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    SegmentTracker tracker{exec_, {}, {}, 0};
    u32 seglist = 0;
    const HunkError loaded = hunk_load(m_->mem.base + file, got, m_->mem,
                                       HunkAllocator{SegmentTracker::alloc, &tracker}, seglist);
    exec_->raw_free(file, file_size);
    if (loaded != HunkError::Ok) {
        tracker.free_all();
        DosOps::set_io_err(*this, b,
                           loaded == HunkError::OutOfMemory ? ERROR_NO_FREE_STORE : ERROR_BAD_HUNK);
        return 0;
    }
    m_->jit->flush();
    return seglist;
}

// body of: Examine file_info
Dos::FileInfo Dos::file_info_body(const char* name) {
    FileInfo info;
    DirEntry entry{};
    info.kind = DosOps::find_named(*this, name, entry);
    if (info.kind != TargetKind::File && info.kind != TargetKind::Dir) {
        return info;
    }
    DosOps::FsMeta meta{};
    const u32 error = DosOps::fs_meta(*this, entry, meta);
    if (error != 0) {
        set_last_error(error);
        return FileInfo{};
    }
    info.protection = meta.protection;
    info.size = info.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    info.blocks = meta.num_blocks;
    info.days = meta.days;
    info.minutes = meta.minute;
    info.ticks = meta.tick;
    __builtin_memcpy(info.comment, meta.comment, sizeof info.comment);
    return info;
}

// body of: Examine examine
Dos::Target Dos::examine_body(const char* name) {
    DirEntry entry{};
    Target target;
    target.kind = DosOps::find_named(*this, name, entry);
    target.size = target.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    return target;
}

// body of: ExNext list_dir
bool Dos::list_dir_body(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                        void* ctx, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct Visit {
        void (*fn)(void* ctx, const char* name, bool is_dir);
        void* ctx;
    } v{visit, ctx};
    auto collect = [](void* at, const DirEntry& entry) {
        const Visit* visitor = static_cast<const Visit*>(at);
        if (visitor->fn != nullptr) {
            visitor->fn(visitor->ctx, entry.name, entry.is_dir);
        }
    };
    const u32 err = DosOps::fs_list(*this, vol, resolved, collect, &v);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    set_last_error(0);
    return true;
}

bool Dos::examine_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Examine)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExamine, base_, args_of<kExamine>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::examine_impl(*this, b, lock, fib);
}

bool Dos::ex_next_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::ExNext)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExNext, base_, args_of<kExNext>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::ex_next_impl(*this, b, lock, fib);
}

bool Dos::info_lock(u32 lock, u32 id) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Info)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kInfo, base_, args_of<kInfo>(lock, id));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::fill_info_data(*this, b, lock, id);
}

Dos::Target Dos::examine_through_patches(const char* name) {
    Target target;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return target;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return target;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return target;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return target;
    }
    target.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                  : type > 0                    ? TargetKind::Dir
                                                : TargetKind::File;
    target.size = target.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    return b.ok() ? target : Target{};
}

Dos::FileInfo Dos::file_info_through_patches(const char* name) {
    FileInfo info;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return info;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return info;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return info;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return info;
    }
    info.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                : type > 0                    ? TargetKind::Dir
                                              : TargetKind::File;
    if (info.kind == TargetKind::VolumeRoot) {
        return info;
    }
    info.protection = b.r32(fib + fib_Protection);
    info.size = info.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    info.blocks = b.r32(fib + fib_NumBlocks);
    info.days = b.r32(fib + fib_DateStamp + ds_Days);
    info.minutes = b.r32(fib + fib_DateStamp + ds_Minute);
    info.ticks = b.r32(fib + fib_DateStamp + ds_Tick);
    b.string(fib + fib_Comment, info.comment, sizeof info.comment);
    return b.ok() ? info : FileInfo{};
}

bool Dos::list_dir_through_patches(const char* name,
                                   void (*visit)(void* ctx, const char* name, bool is_dir),
                                   void* ctx, u32& error) {
    error = 0;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    bool ok = fib != 0;
    if (!ok) {
        error = ERROR_NO_FREE_STORE;
        LogLine().text("dos: no memory to list ").text(name).text(" through a patch").send();
    } else {
        ok = examine_lock(lock, fib);
    }
    while (ok) {
        if (!ex_next_lock(lock, fib)) {
            const u32 err = last_error(exec_->this_task());
            if (err != 0 && err != ERROR_NO_MORE_ENTRIES) {
                error = err;
                ok = false;
            }
            break;
        }
        Bus b(*m_);
        char entry[108];
        const bool named = b.string(fib + fib_FileName, entry, sizeof entry);
        const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
        if (!named || !b.ok()) {
            ok = false;
            break;
        }
        if (visit != nullptr) {
            visit(ctx, entry, type > 0);
        }
    }
    unlock_path(lock);
    if (!ok) {
        if (error == 0) {
            error = last_error(exec_->this_task());
        }
        set_last_error(error);
        return false;
    }
    set_last_error(0);
    return true;
}

// body of: Lock lock_path
u32 Dos::lock_path_body(const char* name) {
    if (m_ == nullptr || name == nullptr) {
        return 0;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return 0;
    }
    u32 lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, resolved, entry, SHARED_LOCK, lock)) {
        return 0;
    }
    return lock;
}

// body of: UnLock unlock_path
bool Dos::unlock_path_body(u32 lock) {
    if (m_ == nullptr) {
        return false;
    }
    return DosOps::free_user_lock(*this, lock);
}

// body of: Info volume_usage
bool Dos::volume_usage_body(const char* name, u32& blocks, u32& used) {
    VolumeInfo info;
    const bool found = volume_info(name, info);
    blocks = info.blocks;
    used = info.used;
    return found;
}

// body of: Info volume_info
bool Dos::volume_info_body(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    if (m_ == nullptr || name == nullptr) {
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    DirEntry entry{};
    const u32 err = DosOps::fs_find(*this, vol, resolved, entry);
    if (err != 0) {
        if (b.ok()) {
            set_last_error(err);
        }
        return false;
    }
    DosOps::volume_blocks(*this, entry, out.blocks, out.used);
    u32 node = 0;
    if (DosOps::ram_fs_of(*this, entry.volume) != nullptr) {
        out.block_bytes = 512;
        node = DosOps::volume_node(*this, entry.volume);
    } else if (entry.volume == kVolRomFonts) {
        out.block_bytes = 512;
    } else {
        out.block_bytes = drives_[entry.volume].volume.ffs ? 512 : 488;
        node = volume_node_[entry.volume];
    }
    out.writable = DosOps::writable(*this, entry.volume);
    if (node != 0) {
        out.days = b.r32(node + dol_VolumeDate + ds_Days);
        out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
        out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
    }
    return b.ok();
}

bool Dos::volume_info_through_patches(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return false;
    }
    GuestArgs args(*exec_);
    const u32 id = args.buffer(id_SIZEOF);
    if (id == 0) {
        LogLine().text("dos: no memory to ask the volume of ").text(name).send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return false;
    }
    const bool informed = info_lock(lock, id);
    Bus b(*m_);
    bool ok = informed;
    if (ok) {
        out.blocks = b.r32(id + id_NumBlocks);
        out.used = b.r32(id + id_NumBlocksUsed);
        out.block_bytes = b.r32(id + id_BytesPerBlock);
        out.writable = b.r32(id + id_DiskState) == ID_VALIDATED;
        // The function has no word for the date; the lock names the volume
        // node that keeps it.
        const u32 volume = b.r32((lock << 2) + fl_Volume);
        if (volume != 0) {
            const u32 node = volume << 2;
            out.days = b.r32(node + dol_VolumeDate + ds_Days);
            out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
            out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
        }
        ok = b.ok();
    }
    unlock_path(lock);
    return ok;
}

// body of: UnLoadSeg unload_seg
void Dos::unload_seg_body(u32 seglist) {
    if (m_ != nullptr && seglist != 0) {
        DosOps::unload(*this, seglist);
    }
}

// body of: Open read_file
bool Dos::read_file_body(const char* name, u8* data, u32 capacity, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    if (!DosOps::locate_readable(*this, name, entry, error)) {
        return false;
    }
    const u32 size = DosOps::fs_size(*this, entry);
    if (size > capacity) {
        error = ERROR_OBJECT_TOO_LARGE;
        set_last_error(error);
        return false;
    }
    u32 read = 0;
    const u32 err = DosOps::fs_read(*this, entry, 0, data, size, read);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    got = read;
    return true;
}

// body of: Open read_head
bool Dos::read_head_body(const char* name, u8* data, u32 bytes) {
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    u32 error = 0;
    u32 read = 0;
    return DosOps::locate_readable(*this, name, entry, error) &&
           DosOps::fs_size(*this, entry) >= bytes &&
           DosOps::fs_read(*this, entry, 0, data, bytes, read) == 0 && read == bytes;
}

bool Dos::read_file_through_patches(const char* name, u8* data, u32 capacity, u32& got,
                                    u32& error) {
    got = 0;
    error = 0;
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    bool ok = true;
    bool too_large = false;
    u32 total = 0;
    for (;;) {
        const bool full = total == capacity;
        u8 beyond = 0;
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, full ? &beyond : data + total, full ? 1 : capacity - total, n,
                         step_error)) {
            error = step_error;
            ok = false;
            break;
        }
        if (n == 0) {
            break;
        }
        if (full) {
            too_large = true;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    if (too_large) {
        error = ERROR_OBJECT_TOO_LARGE;
    }
    if (too_large || !ok) {
        set_last_error(error);
        return false;
    }
    got = total;
    return true;
}

bool Dos::read_head_through_patches(const char* name, u8* data, u32 bytes) {
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        return false;
    }
    bool ok = true;
    u32 total = 0;
    while (total < bytes) {
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, data + total, bytes - total, n, step_error) || n == 0) {
            ok = false;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    return ok;
}

// body of: Open write_file
bool Dos::write_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || (data == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    RamFs* fs = DosOps::ram_fs_of(*this, vol);
    if (fs == nullptr) {
        error = DosOps::write_disk_file(*this, vol, resolved, data, bytes);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char parent[kMaxPath];
    const char* leaf = nullptr;
    DosOps::split_parent_and_leaf(resolved, parent, leaf);
    u32 parent_node = RamFs::kNone;
    const u32 p_err = fs->find_path(parent, parent_node);
    if (p_err != 0) {
        error = p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
        set_last_error(error);
        return false;
    }
    if (!fs->node(parent_node).is_dir) {
        error = ERROR_DIR_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    u32 existing = RamFs::kNone;
    if (fs->find(parent_node, leaf, existing) == 0 &&
        DosOps::ram_denies(*fs, existing, DosOps::kFibfWrite)) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 c_err = fs->create_file(parent_node, leaf, node);
    if (c_err != 0) {
        error = c_err;
        set_last_error(error);
        return false;
    }
    const u32 w_err = fs->write(node, 0, data, bytes);
    if (w_err != 0) {
        error = w_err;
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::write_file_through_patches(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    const u32 fh = open_redirection(name, true, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    const bool written = bytes == 0 || write_handle(fh, data, bytes);
    close_redirection(fh);
    if (!written) {
        error = last_error(exec_->this_task());
        // A file that cannot be written to its end is not left behind.
        u32 ignored = 0;
        delete_file(name, ignored);
        set_last_error(error);
        return false;
    }
    return true;
}

// body of: Open replace_file
bool Dos::replace_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    const Target old = examine(name);
    std::vector<u8> kept(old.kind == TargetKind::File ? old.size : 0);
    u32 got = 0;
    u32 ignored = 0;
    const bool restore = old.kind == TargetKind::File &&
                         (old.size == 0 || read_file(name, kept.data(), old.size, got, ignored));
    if (write_file(name, data, bytes, error)) {
        return true;
    }
    if (restore) {
        write_file(name, kept.data(), got, ignored);
        set_last_error(error);
    }
    return false;
}

// body of: DeleteFile delete_file
bool Dos::delete_file_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (DosOps::overlay_file_for_change(*this, vol, resolved) != nullptr) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    RamFs* fs = DosOps::ram_fs_of(*this, vol);
    if (fs == nullptr) {
        error = DosOps::delete_disk_object(*this, vol, resolved, false);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 f_err = fs->find_path(resolved, node);
    if (f_err != 0) {
        error = f_err;
        set_last_error(error);
        return false;
    }
    if (node == 0 || fs->node(node).is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    const u32 r_err = fs->remove(node);
    if (r_err != 0) {
        error = r_err;
        set_last_error(error);
        return false;
    }
    return true;
}

// body of: DeleteFile delete_object
bool Dos::delete_object_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::delete_resolved(*this, vol, resolved);
    return DosOps::end_public(*this, error);
}

// body of: Rename rename_path
bool Dos::rename_path_body(const char* from, const char* to, u32& error) {
    error = 0;
    if (m_ == nullptr || from == nullptr || to == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId old_vol = kVolDf0;
    VolumeId new_vol = kVolDf0;
    char old_resolved[kMaxPath];
    char new_resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, from, old_vol, old_resolved, error) ||
        !DosOps::resolve_public(*this, b, to, new_vol, new_resolved, error)) {
        return false;
    }
    error = DosOps::rename_resolved(*this, b, old_vol, old_resolved, new_vol, new_resolved);
    return DosOps::end_public(*this, error) && b.ok();
}

// body of: CreateDir make_dir
bool Dos::make_dir_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    DirEntry entry{};
    char canonical[kMaxPath];
    error = DosOps::create_dir_resolved(*this, vol, resolved, entry, canonical);
    return DosOps::end_public(*this, error);
}

// body of: SetProtection set_protection_bits
bool Dos::set_protection_bits_body(const char* name, u32 mask, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_protection_resolved(*this, vol, resolved, mask);
    return DosOps::end_public(*this, error);
}

// body of: SetComment set_file_comment
bool Dos::set_file_comment_body(const char* name, const char* comment, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || comment == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    // A disk would call a comment that does not fit a bad name.
    u32 length = 0;
    while (length <= RamFs::kMaxComment && comment[length] != '\0') {
        ++length;
    }
    if (length > RamFs::kMaxComment) {
        error = ERROR_COMMENT_TOO_BIG;
        return DosOps::end_public(*this, error);
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_comment_resolved(*this, vol, resolved, comment);
    return DosOps::end_public(*this, error);
}

// body of: Open open_redirection
u32 Dos::open_redirection_body(const char* name, bool output, bool append) {
    if (m_ == nullptr || exec_ == nullptr || name == nullptr) {
        return 0;
    }
    const u32 length = length_of(name);
    const u32 copy = exec_->alloc_mem(length + 1, MEMF_PUBLIC);
    if (copy == 0) {
        return 0;
    }
    Bus b(*m_);
    for (u32 i = 0; i <= length; ++i) {
        b.w8(copy + i, static_cast<u8>(name[i]));
    }
    CpuState& cpu = m_->cpu;
    const u32 d0 = cpu.d[0];
    const u32 d1 = cpu.d[1];
    const u32 d2 = cpu.d[2];
    cpu.d[1] = copy;
    cpu.d[2] = !output ? MODE_OLDFILE : append ? MODE_READWRITE : MODE_NEWFILE;
    DosOps::open(this, *m_);
    const u32 fh = cpu.d[0];
    cpu.d[0] = d0;
    cpu.d[1] = d1;
    cpu.d[2] = d2;
    exec_->free_mem(copy, length + 1);
    if (fh != 0 && append) {
        const i64 slot = DosOps::handle_slot(*this, fh);
        if (slot >= 0 && files_[slot].stream == Stream::File) {
            files_[slot].pos = DosOps::fs_size(*this, files_[slot].entry);
        }
    }
    return fh;
}

// body of: Close close_redirection
void Dos::close_redirection_body(u32 fh) {
    if (fh != 0) {
        DosOps::close_handle(*this, fh);
    }
}

// body of: Write write_handle
bool Dos::write_handle_body(u32 fh, const u8* data, u32 bytes) {
    if (m_ == nullptr) {
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::write_slot(*this, b, static_cast<u32>(slot), data, bytes);
}

// body of: Read read_handle
bool Dos::read_handle_body(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || (buffer == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u32 slot = 0;
    u32 n = 0;
    if (!DosOps::read_setup(*this, b, fh, bytes, slot, n, error)) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    u32 count = 0;
    if (!DosOps::read_from_slot(*this, b, slot, buffer, n, count)) {
        error = b.ok() ? b.r32(cur().process + pr_Result2) : 0;
        return false;
    }
    got = count;
    return true;
}

// body of: Seek seek_handle
bool Dos::seek_handle_body(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error) {
    old_position = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    Bus b(*m_);
    return DosOps::seek_setup(*this, b, fh, offset, mode, old_position, error);
}

bool Dos::handle_size(u32 fh, u32& size, u32& error) {
    size = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        error = ERROR_INVALID_LOCK;
    } else if (files_[slot].stream == Stream::Console || files_[slot].stream == Stream::Con) {
        error = ERROR_ACTION_NOT_KNOWN;
    } else {
        size = DosOps::fs_size(*this, files_[slot].entry);
        return true;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, error);
    return false;
}

}
