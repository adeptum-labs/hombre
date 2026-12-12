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

// dos's gated functions.
constexpr FunctionDef kCurrentDir{dos_lvo::CurrentDir, "CurrentDir", DosOps::current_dir, 1,
                                  {Reg::D1}, false, 0, false};

}

// body of: CurrentDir change_dir
bool Dos::change_dir_body(const char* path, u32& error, u32 process) {
    if (m_ == nullptr || path == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = context_for(process);
    if (length_of(path) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_context_error(p, error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, path, vol, resolved, entry, error, p.process)) {
        if (b.ok()) {
            set_context_error(p, error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_context_error(p, error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    // The boot shell's directory lock never ends; a process's does, so it
    // is owned by that process.
    const u32 owner = p.index == 0 ? 0 : p.index + 1;
    u32 new_lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, new_lock, owner)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    const u32 old_lock = b.r32(p.process + pr_CurrentDir);
    b.w32(p.process + pr_CurrentDir, new_lock);
    if (old_lock != 0) {
        DosOps::free_user_lock(*this, old_lock);
    }
    if (p.cli != 0) {
        char full_name[kMaxName];
        format_volume_path(DosOps::volume_name(*this, vol), canonical, full_name,
                           sizeof full_name);
        put_bstr(b, p.set_name, full_name, 255);
        b.w32(p.cli + cli_SetName, p.set_name >> 2);
    }
    error = 0;
    return b.ok();
}

bool Dos::current_dir_lock(u32 lock, u32& old) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::CurrentDir)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCurrentDir, base_, args_of<kCurrentDir>(lock));
        if (c.state != CallState::Refused) {
            old = c.d0;
            return c.state == CallState::Ran;
        }
    }
    Bus b(*m_);
    old = b.r32(cur().process + pr_CurrentDir);
    b.w32(cur().process + pr_CurrentDir, lock);
    return b.ok();
}

bool Dos::change_dir_through_patches(const char* path, u32& error, u32 process) {
    const u32 lock = lock_path(path);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    const bool examined = fib != 0 && examine_lock(lock, fib);
    u32 type = 0;
    if (!examined || !m_->mem.read32(fib + fib_DirEntryType, type) ||
        static_cast<i32>(type) <= 0) {
        error = fib == 0     ? ERROR_NO_FREE_STORE
                : examined   ? ERROR_OBJECT_WRONG_TYPE
                             : last_error(exec_->this_task());
        unlock_path(lock);
        set_last_error(error);
        return false;
    }
    u32 old = 0;
    if (!current_dir_lock(lock, old)) {
        error = last_error(exec_->this_task());
        unlock_path(lock);
        return false;
    }
    unlock_path(old);
    // cli_SetName names the directory the process is in, which the
    // function has no word for.
    const i64 slot = DosOps::lock_slot(*this, lock);
    ProcContext& p = context_for(process);
    if (p.cli != 0 && slot >= 0) {
        Bus b(*m_);
        char full_name[kMaxName];
        if (format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                               lock_slots_[slot].path, full_name, sizeof full_name)) {
            put_bstr(b, p.set_name, full_name, 255);
            b.w32(p.cli + cli_SetName, p.set_name >> 2);
        }
    }
    error = 0;
    return true;
}

// body of: GetCurrentDirName current_dir_name
bool Dos::current_dir_name_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_SetName, out, size);
}

// body of: GetPrompt prompt
bool Dos::prompt_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_Prompt, out, size);
}

// body of: SetPrompt set_prompt
void Dos::set_prompt_body(const char* text, u32 process) {
    if (m_ == nullptr || text == nullptr) {
        return;
    }
    ProcContext& p = context_for(process);
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    put_bstr(b, p.prompt, text, 255);
    b.w32(p.cli + cli_Prompt, p.prompt >> 2);
}

// body of: IoErr last_error
u32 Dos::last_error_body(u32 process) const {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(context_for(process).process + pr_Result2);
}

void Dos::set_last_error(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    set_context_error(cur(), code);
}

Dos::SavedError Dos::save_error() const {
    SavedError saved{};
    if (m_ == nullptr) {
        return saved;
    }
    const ProcContext& p = procs_[cur_index()];
    if (p.process == 0) {
        return saved;
    }
    Bus b(*m_);
    saved.process = b.r32(p.process + pr_Result2);
    saved.cli = p.cli != 0 ? b.r32(p.cli + cli_Result2) : 0;
    return saved;
}

void Dos::restore_error(const SavedError& saved) {
    if (m_ == nullptr) {
        return;
    }
    const ProcContext& p = cur();
    if (p.process == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, saved.process);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, saved.cli);
    }
}

// body of: SetIoErr set_io_err
void Dos::set_io_err_body(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, code);
}

u32 Dos::last_return_code(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_ReturnCode);
}

void Dos::set_return_code(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_ReturnCode, code);
}

u32 Dos::fail_level(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return kFailLevel;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_FailLevel);
}

void Dos::set_fail_level(u32 level) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_FailLevel, level);
}

// body of: Fault fault
u32 Dos::fault_body(u32 code, char* out, u32 size) const {
    return copy_fault_message(code, out, size);
}

bool Dos::path_add(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    if (length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_last_error(error);
        return false;
    }
    ProcContext& p = cur();
    if (p.path_count >= kMaxPathDirs) {
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    if (path_index_of(*this, p, vol, canonical) < p.path_count) {
        error = 0;
        return true;  // already in the path
    }
    u32 lock_bptr = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, lock_bptr, 0)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    b.w32(node, 0);
    b.w32(node + 4, lock_bptr);
    if (p.cli != 0) {
        if (p.path_count == 0) {
            b.w32(p.cli + cli_CommandDir, node >> 2);
        } else {
            b.w32(p.path_nodes[p.path_count - 1], node >> 2);
        }
    }
    if (!b.ok()) {
        exec_->free_mem(node, kPathNodeBytes);
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_INVALID_LOCK;
        return false;
    }
    p.path_locks[p.path_count] = lock_bptr;
    p.path_nodes[p.path_count] = node;
    ++p.path_count;
    error = 0;
    return true;
}

u32 Dos::path_index_of(const Dos& d, const ProcContext& p, u8 vol, const char* canonical) {
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(d, p.path_locks[i]);
        if (slot < 0 || d.lock_slots_[slot].entry.volume != vol) {
            continue;
        }
        const char* held = d.lock_slots_[slot].path;
        if (same_name(held, length_of(held), canonical)) {
            return i;
        }
    }
    return p.path_count;
}

bool Dos::path_remove(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr || length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = cur();
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    const u32 index = path_index_of(*this, p, vol, canonical);
    if (index >= p.path_count) {
        error = ERROR_OBJECT_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    DosOps::free_user_lock(*this, p.path_locks[index]);
    exec_->free_mem(p.path_nodes[index], kPathNodeBytes);
    for (u32 i = index; i + 1 < p.path_count; ++i) {
        p.path_locks[i] = p.path_locks[i + 1];
        p.path_nodes[i] = p.path_nodes[i + 1];
    }
    --p.path_count;
    p.path_locks[p.path_count] = 0;
    p.path_nodes[p.path_count] = 0;
    // Relink the guest list in order.
    if (p.cli != 0) {
        b.w32(p.cli + cli_CommandDir, p.path_count == 0 ? 0 : p.path_nodes[0] >> 2);
    }
    for (u32 i = 0; i < p.path_count; ++i) {
        b.w32(p.path_nodes[i], i + 1 < p.path_count ? p.path_nodes[i + 1] >> 2 : 0);
    }
    error = 0;
    return true;
}

void Dos::path_reset() {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    DosOps::free_paths(*this, p);
    if (p.cli != 0) {
        Bus b(*m_);
        b.w32(p.cli + cli_CommandDir, 0);
    }
}

bool Dos::path_name(u32 i, char* out, u32 size) const {
    const ProcContext& p = procs_[cur_index()];
    if (m_ == nullptr || out == nullptr || size == 0 || i >= p.path_count) {
        return false;
    }
    const i64 slot = DosOps::lock_slot(*this, p.path_locks[i]);
    if (slot < 0) {
        out[0] = '\0';
        return false;
    }
    return format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                              lock_slots_[slot].path, out, size);
}

u32 Dos::resident_command(const char* args) {
    if (m_ == nullptr || args == nullptr) {
        return 20;
    }
    // The arguments split at blanks; a quoted one keeps its blanks. A
    // redirection, or the file after a lone one, is left out.
    char tokens[4][kMaxPath];
    u32 count = 0;
    bool remove = false;
    const char* p = args;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        char token[kMaxPath];
        u32 t = 0;
        const bool quoted = *p == '"';
        if (quoted) {
            ++p;
        }
        while (*p != '\0' && (quoted ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\n'))) {
            if (t + 1 < sizeof token) {
                token[t++] = *p;
            }
            ++p;
        }
        if (quoted && *p == '"') {
            ++p;
        }
        token[t] = '\0';
        if (!quoted && (token[0] == '>' || token[0] == '<')) {
            if (t == 1 || (t == 2 && token[1] == token[0])) {
                while (*p == ' ' || *p == '\t') {
                    ++p;
                }
                while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n') {
                    ++p;
                }
            }
            continue;
        }
        if (!quoted && (same_name(token, t, "PURE") || same_name(token, t, "FORCE") ||
                        same_name(token, t, "SYSTEM") || same_name(token, t, "ADD") ||
                        same_name(token, t, "REPLACE"))) {
            continue;
        }
        if (!quoted && same_name(token, t, "REMOVE")) {
            remove = true;
            continue;
        }
        if (count < 4) {
            copy_cstr(tokens[count++], token, kMaxPath);
        }
    }
    if (count == 0) {
        return remove ? 20u : 0u;  // no arguments: nothing to list
    }
    if (remove) {
        ResidentEntry* e = residents_.find_if([&](const ResidentEntry& r) {
            return same_name(tokens[0], length_of(tokens[0]), r.name);
        });
        if (e == nullptr) {
            return 20;
        }
        residents_.remove(e);
        return 0;
    }
    const char* file = tokens[count - 1];
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, file, vol, resolved, entry, error) || entry.is_dir) {
        return 20;
    }
    ResidentEntry made{};
    if (!format_volume_path(DosOps::volume_name(*this, vol), resolved, made.path,
                            sizeof made.path)) {
        return 20;
    }
    if (count >= 2) {
        copy_cstr(made.name, tokens[0], sizeof made.name);
    } else {
        // The file's own name, after the last slash or colon.
        const char* leaf = file;
        for (const char* c = file; *c != '\0'; ++c) {
            if (*c == '/' || *c == ':') {
                leaf = c + 1;
            }
        }
        copy_cstr(made.name, leaf, sizeof made.name);
    }
    if (made.name[0] == '\0') {
        return 20;
    }
    ResidentEntry* old = residents_.find_if([&](const ResidentEntry& r) {
        return same_name(made.name, length_of(made.name), r.name);
    });
    if (old != nullptr) {
        *old = made;
        return 0;
    }
    ResidentEntry* slot = residents_.add();
    if (slot == nullptr) {
        return 20;
    }
    *slot = made;
    return 0;
}

bool Dos::find_command(const char* word, char* out, u32 size, u32 process) {
    if (m_ == nullptr || word == nullptr || word[0] == '\0' || out == nullptr || size == 0) {
        return false;
    }
    const u32 word_len = length_of(word);
    if (word_len >= kMaxName) {
        return false;
    }
    bool has_sep = false;
    for (u32 i = 0; i < word_len; ++i) {
        if (word[i] == ':' || word[i] == '/') {
            has_sep = true;
            break;
        }
    }
    const ProcContext& p = context_for(process);
    Bus b(*m_);
    auto exists_file = [&](const char* candidate) -> bool {
        u8 vol = kVolDf0;
        char resolved[kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        return DosOps::locate(*this, b, candidate, vol, resolved, entry, error, p.process) &&
               !entry.is_dir;
    };
    auto copy_out = [&](const char* candidate) -> bool {
        const u32 len = length_of(candidate);
        if (len + 1 > size) {
            return false;
        }
        copy_cstr(out, candidate, size);
        return true;
    };

    if (has_sep) {
        return exists_file(word) && copy_out(word);
    }

    // A resident command comes first, if the disk it is on is still there.
    for (const ResidentEntry& r : residents_) {
        if (same_name(word, word_len, r.name) && exists_file(r.path)) {
            return copy_out(r.path);
        }
    }

    if (exists_file(word)) {
        return copy_out(word);
    }

    char cand[kMaxName + 32];
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 lock = DosOps::lock_slot(*this, p.path_locks[i]);
        if (lock < 0) {
            continue;
        }
        char dir[kMaxName];
        const LockSlot& l = lock_slots_[lock];
        if (!format_volume_path(DosOps::volume_name(*this, l.entry.volume), l.path, dir,
                                sizeof dir)) {
            continue;
        }
        const u32 dir_len = length_of(dir);
        const bool need_slash = dir_len > 0 && dir[dir_len - 1] != ':' && dir[dir_len - 1] != '/';
        if (dir_len + (need_slash ? 1u : 0u) + word_len >= sizeof cand) {
            continue;
        }
        copy_cstr(cand, dir, sizeof cand);
        u32 pos = dir_len;
        if (need_slash) {
            cand[pos++] = '/';
        }
        copy_cstr(cand + pos, word, sizeof cand - pos);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }

    if (2 + word_len < sizeof cand) {
        cand[0] = 'C';
        cand[1] = ':';
        copy_cstr(cand + 2, word, sizeof cand - 2);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }
    return false;
}

bool Dos::read_console_line(char* out, u32 size) {
    if (out == nullptr || size == 0 || m_ == nullptr) {
        return false;
    }
    out[0] = '\0';
    const ConsoleBinding& c = consoles_[console_for_process(cur().process)];
    if (c.read == nullptr) {
        return false;
    }
    u8 raw[kMaxArgs + 2];
    u32 n = c.read(c.read_ctx, raw, kMaxArgs + 1);
    if (n == 0) {
        return false;
    }
    if (n > kMaxArgs + 1) {
        n = kMaxArgs + 1;
    }
    while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r')) {
        --n;
    }
    const u32 copy = n < size - 1 ? n : size - 1;
    for (u32 i = 0; i < copy; ++i) {
        out[i] = static_cast<char>(raw[i]);
    }
    out[copy] = '\0';
    return true;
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
    u8 vol = kVolDf0;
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
