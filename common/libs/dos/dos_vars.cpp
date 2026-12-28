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

namespace hombre {

using namespace dos_detail;

namespace {

void add_tail(Bus& b, u32 list, u32 node) {
    const u32 pred = b.r32(list + LH_TAILPRED);
    b.w32(node + LN_SUCC, list + LH_TAIL);
    b.w32(node + LN_PRED, pred);
    b.w32(pred + LN_SUCC, node);
    b.w32(list + LH_TAILPRED, node);
}

}

// --- variables -------------------------------------------------------------

// The name of a variable, in D1, into name. False if it is null or too
// long (IoErr and D0 are then set to code and result) or if reading it
// faulted.
bool DosOps::var_name(Dos& d, Bus& b, char (&name)[kMaxName], u32 result) {
    const u32 at = b.machine().cpu.d[1];
    if (at == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, result);
        return false;
    }
    if (!b.string(at, name, kMaxName)) {
        if (b.ok()) {
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, result);
        }
        return false;
    }
    return true;
}

// The local variable of the type with the name, compared without regard
// to case; 0 if there is none. A node marked LVF_IGNORE has another
// type, so it never matches.
u32 DosOps::find_var(Dos& d, Bus& b, const char* name, u32 type) {
    u32 node = b.r32(d.cur().process + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return 0;
        }
        if (b.r8(node + LN_TYPE) == type) {
            char other[kMaxName];
            if (b.string(b.r32(node + LN_NAME), other, kMaxName) &&
                same_name(other, length_of(other), name)) {
                return node;
            }
            if (!b.ok()) {
                return 0;
            }
        }
        node = succ;
    }
    LogLine().text("dos: the local variable list has no end").send();
    return 0;
}

// Frees what a variable's value takes.
void DosOps::free_value(Dos& d, Bus& b, u32 node) {
    const u32 value = b.r32(node + lv_Value);
    const u32 length = b.r32(node + lv_Len);
    if (b.ok() && value != 0) {
        d.exec_->free_mem(value, length);
    }
}

// Takes a variable off the list and frees it: the node, with its name
// after it, and the value.
void DosOps::delete_var(Dos& d, Bus& b, u32 node) {
    char name[kMaxName];
    if (!b.string(node + LocalVar_SIZEOF, name, kMaxName)) {
        return;
    }
    remove(b, node);
    free_value(d, b, node);
    if (b.ok()) {
        d.exec_->free_mem(node, LocalVar_SIZEOF + length_of(name) + 1);
    }
}

// Adds a copy of another process's local variable node to the process's list.
// False when there is no memory.
bool DosOps::copy_var(Dos& d, Bus& b, u32 process, u32 node) {
    char name[kMaxName];
    if (!b.string(b.r32(node + LN_NAME), name, kMaxName)) {
        return b.ok();
    }
    const u32 size = b.r32(node + lv_Len);
    const u32 from = b.r32(node + lv_Value);
    const u32 bytes = LocalVar_SIZEOF + length_of(name) + 1;
    const u32 copy = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 value = copy != 0 && size != 0 ? d.exec_->alloc_mem(size, MEMF_PUBLIC) : 0;
    if (copy == 0 || (size != 0 && value == 0)) {
        if (copy != 0) {
            d.exec_->free_mem(copy, bytes);
        }
        return false;
    }
    for (u32 i = 0; i < size && b.ok(); ++i) {
        b.w8(value + i, b.r8(from + i));
    }
    put_string(b, copy + LocalVar_SIZEOF, name);
    b.w8(copy + LN_TYPE, b.r8(node + LN_TYPE));
    b.w32(copy + LN_NAME, copy + LocalVar_SIZEOF);
    b.w16(copy + lv_Flags, b.r16(node + lv_Flags));
    b.w32(copy + lv_Value, value);
    b.w32(copy + lv_Len, size);
    add_tail(b, process + pr_LocalVars, copy);
    return b.ok();
}

// Gives the process to copies of all the local variables, aliases among them,
// of the process from. False when there is no memory for one.
bool DosOps::copy_local_vars(Dos& d, Bus& b, u32 from, u32 to) {
    u32 node = b.r32(from + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return b.ok();
        }
        if (!copy_var(d, b, to, node)) {
            return false;
        }
        node = succ;
    }
    return true;
}

// Frees the local variables of a process that ends. A node dos did not make,
// whose name is not right after it, is left to the program that made it.
void DosOps::free_local_vars(Dos& d, Bus& b, u32 process) {
    u32 node = b.r32(process + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return;
        }
        if (b.r32(node + LN_NAME) == node + LocalVar_SIZEOF) {
            delete_var(d, b, node);
        }
        node = succ;
    }
}

bool DosOps::resolve_env(Dos& d, Bus& b, const char* name, VolumeId& vol,
                         char (&resolved)[Dos::kMaxPath], u32& error,
                         const char* area) {
    char env_path[kMaxName + sizeof kEnvArchive];
    copy_cstr(env_path, area, sizeof env_path);
    const u32 area_length = length_of(env_path);
    copy_cstr(env_path + area_length, name, sizeof env_path - area_length);
    return resolve(d, b, env_path, vol, resolved, error);
}

bool DosOps::write_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                           const char* area) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_env(d, b, name, vol, resolved, error, area)) {
        if (b.ok()) {
            set_io_err(d, b, error);
        }
        return false;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        const u32 disk_err = write_disk_file(d, vol, resolved, from, size);
        if (disk_err != 0) {
            set_io_err(d, b, disk_err);
            return false;
        }
        return b.ok();
    }
    if (resolved[0] == '\0') {
        set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    char parent[Dos::kMaxPath];
    const char* leaf = nullptr;
    split_parent_and_leaf(resolved, parent, leaf);
    u32 parent_node = RamFs::kNone;
    const u32 p_err = fs->find_path(parent, parent_node);
    if (p_err != 0) {
        set_io_err(d, b, p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err);
        return false;
    }
    if (!fs->node(parent_node).is_dir) {
        set_io_err(d, b, ERROR_DIR_NOT_FOUND);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 c_err = fs->create_file(parent_node, leaf, node);
    if (c_err != 0) {
        set_io_err(d, b, c_err);
        return false;
    }
    if (size != 0) {
        const u32 w_err = fs->write(node, 0, from, size);
        if (w_err != 0) {
            fs->remove(node);
            set_io_err(d, b, w_err);
            return false;
        }
    }
    return b.ok();
}

bool DosOps::delete_env_var(Dos& d, Bus& b, const char* name, const char* area) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_env(d, b, name, vol, resolved, error, area)) {
        if (b.ok()) {
            set_io_err(d, b, error);
        }
        return false;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        const u32 disk_err = delete_disk_object(d, vol, resolved, false);
        if (disk_err != 0) {
            set_io_err(d, b, disk_err);
            return false;
        }
        return b.ok();
    }
    if (resolved[0] == '\0') {
        set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 find_err = fs->find_path(resolved, node);
    if (find_err != 0) {
        set_io_err(d, b, find_err);
        return false;
    }
    if (node == 0 || fs->node(node).is_dir) {
        set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    const u32 err = fs->remove(node);
    if (err != 0) {
        set_io_err(d, b, err);
        return false;
    }
    return b.ok();
}

i32 DosOps::read_env_var(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_env(d, b, name, vol, resolved, error)) {
        out.put(0, 0);
        if (b.ok()) {
            set_io_err(d, b, error);
        }
        return -1;
    }
    DirEntry entry{};
    const u32 f_err = fs_find(d, vol, resolved, entry);
    if (f_err != 0) {
        out.put(0, 0);
        set_io_err(d, b, f_err);
        return -1;
    }
    if (entry.is_dir) {
        out.put(0, 0);
        set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
        return -1;
    }
    const u32 length = fs_size(d, entry);
    const bool terminate = (flags & GVF_DONT_NULL_TERM) == 0;
    const bool binary = (flags & GVF_BINARY_VAR) != 0;
    const u32 room = terminate ? size - 1 : size;
    const u32 limit = length < room ? length : room;
    u8 chunk[kChunk];
    u32 n = 0;
    bool stop = false;
    while (n < limit && !stop) {
        u32 want = limit - n;
        if (want > sizeof chunk) {
            want = sizeof chunk;
        }
        u32 got = 0;
        const u32 r_err = fs_read(d, entry, n, chunk, want, got);
        if (r_err != 0) {
            out.put(0, 0);
            set_io_err(d, b, ram_fs_of(d, entry.volume) != nullptr ? r_err : ERROR_NOT_A_DOS_DISK);
            return -1;
        }
        if (got == 0) {
            break;
        }
        for (u32 i = 0; i < got; ++i) {
            if (!binary && chunk[i] == '\n') {
                stop = true;
                break;
            }
            if (!out.put(n, chunk[i])) {
                return -1;
            }
            ++n;
        }
    }
    if (terminate && !out.put(n, 0)) {
        return -1;
    }
    set_io_err(d, b, length);
    return b.ok() ? static_cast<i32>(n) : -1;
}

// GVF_SAVE_VAR: the variable is kept in ENVARC: as well, or removed from
// it. An ENVARC: that cannot be written is no error and leaves IoErr as
// the ENV: part of the call set it.
void DosOps::archive_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                             bool has_value) {
    const u32 io_err = b.r32(d.cur().process + pr_Result2);
    if (has_value) {
        write_env_var(d, b, name, from, size, kEnvArchive);
    } else {
        delete_env_var(d, b, name, kEnvArchive);
    }
    set_io_err(d, b, io_err);
}

bool DosOps::set_var_impl(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                          bool has_value, u32 flags) {
    const u32 type = flags & 0xFF;
    if ((flags & GVF_GLOBAL_ONLY) != 0) {
        const bool done = has_value ? write_env_var(d, b, name, from, size)
                                    : delete_env_var(d, b, name);
        if (done && (flags & GVF_SAVE_VAR) != 0) {
            archive_env_var(d, b, name, from, size, has_value);
        }
        return done;
    }
    u32 node = find_var(d, b, name, type);
    if (!b.ok()) {
        return false;
    }
    if (!has_value) {
        if (node == 0) {
            set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
            return false;
        }
        delete_var(d, b, node);
        return b.ok();
    }
    u32 value = 0;
    if (size != 0) {
        value = d.exec_->alloc_mem(size, MEMF_PUBLIC);
        if (value == 0) {
            set_io_err(d, b, ERROR_NO_FREE_STORE);
            return false;
        }
        // exec handed the block out, so it is guest memory.
        for (u32 i = 0; i < size; ++i) {
            b.machine().mem.base[value + i] = from[i];
        }
    }
    if (node == 0) {
        const u32 bytes = LocalVar_SIZEOF + length_of(name) + 1;
        node = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            d.exec_->free_mem(value, size);
            set_io_err(d, b, ERROR_NO_FREE_STORE);
            return false;
        }
        put_string(b, node + LocalVar_SIZEOF, name);
        b.w8(node + LN_TYPE, type);
        b.w32(node + LN_NAME, node + LocalVar_SIZEOF);
        add_tail(b, d.cur().process + pr_LocalVars, node);
    } else {
        free_value(d, b, node);
    }
    b.w16(node + lv_Flags, flags & (GVF_BINARY_VAR | GVF_DONT_NULL_TERM));
    b.w32(node + lv_Value, value);
    b.w32(node + lv_Len, size);
    return b.ok();
}

i32 DosOps::get_var_impl(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags) {
    if (!out.valid() || size == 0 || (size & 0x80000000) != 0) {
        set_io_err(d, b, ERROR_BAD_NUMBER);
        return -1;
    }
    const u32 type = flags & 0xFF;
    const bool global_only = (flags & GVF_GLOBAL_ONLY) != 0;
    const bool local_only = (flags & GVF_LOCAL_ONLY) != 0;
    if (!global_only) {
        const u32 node = find_var(d, b, name, type);
        if (!b.ok()) {
            return -1;
        }
        if (node != 0) {
            const u32 value = b.r32(node + lv_Value);
            const u32 length = b.r32(node + lv_Len);
            const bool terminate = (flags & GVF_DONT_NULL_TERM) == 0;
            const u32 room = terminate ? size - 1 : size;
            u32 n = 0;
            for (; n < length && n < room; ++n) {
                const u32 c = b.r8(value + n);
                if (!b.ok() || ((flags & GVF_BINARY_VAR) == 0 && c == '\n')) {
                    break;
                }
                if (!out.put(n, static_cast<u8>(c))) {
                    return -1;
                }
            }
            if (terminate && !out.put(n, 0)) {
                return -1;
            }
            set_io_err(d, b, length);
            return b.ok() ? static_cast<i32>(n) : -1;
        }
    }
    if (!local_only && (global_only || type == LV_VAR)) {
        return read_env_var(d, b, name, out, size, flags);
    }
    out.put(0, 0);
    set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
    return -1;
}

bool DosOps::delete_var_impl(Dos& d, Bus& b, const char* name, u32 flags) {
    const u32 type = flags & 0xFF;
    const bool global_only = (flags & GVF_GLOBAL_ONLY) != 0;
    const bool local_only = (flags & GVF_LOCAL_ONLY) != 0;
    if (!global_only) {
        const u32 node = find_var(d, b, name, type);
        if (!b.ok()) {
            return false;
        }
        if (node != 0) {
            delete_var(d, b, node);
            return b.ok();
        }
    }
    if (!local_only && (global_only || type == LV_VAR)) {
        const bool done = delete_env_var(d, b, name);
        if (done && (flags & GVF_SAVE_VAR) != 0) {
            archive_env_var(d, b, name, nullptr, 0, false);
        }
        return done;
    }
    set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
    return false;
}

// SetVar(name, buffer, size, flags): sets a local variable of the type
// in the low byte of flags (default), or writes ENV:<name> when
// GVF_GLOBAL_ONLY is set, to size bytes from buffer (up to NUL for -1);
// a null buffer deletes it. GVF_SAVE_VAR does the same in ENVARC:, where
// that is on a disk that can be written, and is ignored where it is not.
void DosOps::set_var(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 buffer = m.cpu.d[2];
    u32 size = m.cpu.d[3];
    const u32 flags = m.cpu.d[4];
    char name[kMaxName];
    if (!var_name(d, b, name, DOSFALSE)) {
        return;
    }
    const u8* from = nullptr;
    if (buffer != 0) {
        if (size == 0xFFFFFFFF) {
            size = 0;
            while (b.r8(buffer + size) != 0 && b.ok()) {
                ++size;
            }
        }
        from = b.ok() && size != 0 ? b.bytes_at(buffer, size) : nullptr;
        if (!b.ok()) {
            return;
        }
    }
    const bool ok = set_var_impl(d, b, name, from, size, buffer != 0, flags);
    if (b.ok()) {
        native::set_result(m, ok ? DOSTRUE : DOSFALSE);
    }
}

// GetVar(name, buffer, size, flags): copies the local variable of the
// type in the low byte of flags, or reads ENV:<name> when no local is
// found (unless GVF_LOCAL_ONLY) or when GVF_GLOBAL_ONLY is set, into
// buffer, up to its first newline unless GVF_BINARY_VAR is set, and
// ends it with a NUL unless GVF_DONT_NULL_TERM is set. D0 is the number
// of bytes copied, the NUL left out, and IoErr the size of the whole
// variable. A missing variable gives -1 and an empty buffer; a null
// buffer or a size that is not positive gives -1 and ERROR_BAD_NUMBER.
void DosOps::get_var(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 buffer = m.cpu.d[2];
    const u32 size = m.cpu.d[3];
    const u32 flags = m.cpu.d[4];
    if (buffer == 0 || size == 0 || (size & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
        return;
    }
    char name[kMaxName];
    const bool named = var_name(d, b, name, 0xFFFFFFFF);
    if (!b.ok()) {
        return;
    }
    if (!named) {
        b.w8(buffer, 0);
        return;
    }
    const i32 res = get_var_impl(d, b, name, VarOut{&b, buffer, nullptr}, size, flags);
    if (b.ok()) {
        native::set_result(m, res < 0 ? 0xFFFFFFFFu : static_cast<u32>(res));
    }
}

void DosOps::find_var_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (!var_name(d, b, name, 0)) {
        return;
    }
    const u32 node = find_var(d, b, name, m.cpu.d[2]);
    if (!b.ok()) {
        return;
    }
    if (node == 0) {
        set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
    }
    if (b.ok()) {
        native::set_result(m, node);
    }
}

void DosOps::delete_var_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 flags = m.cpu.d[2];
    char name[kMaxName];
    if (!var_name(d, b, name, DOSFALSE)) {
        return;
    }
    const bool ok = delete_var_impl(d, b, name, flags);
    if (b.ok()) {
        native::set_result(m, ok ? DOSTRUE : DOSFALSE);
    }
}

// body of: SetVar set_var
bool Dos::set_var_body(const char* name, const char* value, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    const u8* data = reinterpret_cast<const u8*>(value);
    const u32 size = value != nullptr ? length_of(value) : 0;
    return DosOps::set_var_impl(*this, b, name, data, size, value != nullptr, flags);
}

// body of: GetVar get_var
i32 Dos::get_var_body(const char* name, char* out, u32 size, u32 flags) {
    if (m_ == nullptr) {
        return -1;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return -1;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return -1;
    }
    Bus b(*m_);
    return DosOps::get_var_impl(*this, b, name,
                                DosOps::VarOut{nullptr, 0, reinterpret_cast<u8*>(out)}, size,
                                flags);
}

// body of: DeleteVar delete_var
bool Dos::delete_var_body(const char* name, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    return DosOps::delete_var_impl(*this, b, name, flags);
}

void Dos::list_local_vars(u32 type,
                          void (*visit)(void* ctx, const char* name, const char* value),
                          void* ctx, u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || visit == nullptr || p.process == 0) {
        return;
    }
    Bus b(*m_);
    u32 node = b.r32(p.process + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return;
        }
        if (b.r8(node + LN_TYPE) == (type & 0xFF)) {
            char name[kMaxName];
            if (b.string(b.r32(node + LN_NAME), name, kMaxName)) {
                const u32 value = b.r32(node + lv_Value);
                const u32 length = b.r32(node + lv_Len);
                char val[kMaxArgs + 1];
                u32 out_len = 0;
                for (; out_len < length && out_len < kMaxArgs; ++out_len) {
                    const u32 c = b.r8(value + out_len);
                    if (!b.ok() || c == '\n') {
                        break;
                    }
                    val[out_len] = static_cast<char>(c);
                }
                if (!b.ok()) {
                    return;
                }
                val[out_len] = '\0';
                visit(ctx, name, val);
            } else if (!b.ok()) {
                return;
            }
        }
        node = succ;
    }
}

bool Dos::list_env_vars(void (*visit)(void* ctx, const char* name), void* ctx) {
    if (m_ == nullptr || visit == nullptr) {
        return false;
    }
    Bus b(*m_);
    VolumeId vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, "ENV:", vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct EnvVisit {
        void (*visit)(void* ctx, const char* name);
        void* ctx;
    } ev{visit, ctx};
    const u32 err = DosOps::fs_list(
        *this, vol, resolved,
        [](void* p, const DirEntry& e) {
            const EnvVisit& w = *static_cast<const EnvVisit*>(p);
            w.visit(w.ctx, e.name);
        },
        &ev);
    if (err != 0) {
        set_last_error(err);
        return false;
    }
    return b.ok();
}

}
