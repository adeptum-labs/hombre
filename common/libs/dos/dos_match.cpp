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

u32 DosOps::ex_all_header_size(u32 type) {
    switch (type) {
    case ED_NAME: return 8;
    case ED_TYPE: return 12;
    case ED_SIZE: return 16;
    case ED_PROTECTION: return 20;
    case ED_DATE: return 32;
    case ED_COMMENT: return 36;
    default: return 0;
    }
}

// --- pattern matching and directory anchors --------------------------------

// Reads a NUL-terminated tokenised pattern from guest memory. False if it
// faults (b.ok() is false) or exceeds kDosPatMaxTokens bytes.
bool DosOps::read_pattern_tokens(Bus& b, u32 addr,
                                 u8 (&tokens)[detail::kDosPatMaxTokens + 1]) {
    for (u32 i = 0; i <= detail::kDosPatMaxTokens; ++i) {
        const u32 c = b.r8(addr + i);
        if (!b.ok()) {
            return false;
        }
        tokens[i] = static_cast<u8>(c);
        if (c == 0) {
            return true;
        }
    }
    return false;
}

void DosOps::parse_pattern_impl(Dos& d, Machine& m, bool no_case) {
    Bus b(m);
    const u32 pat_addr = m.cpu.d[1];
    const u32 buf_addr = m.cpu.d[2];
    const u32 buflen = m.cpu.d[3];
    if (pat_addr == 0) {
        fail(d, b, ERROR_BAD_TEMPLATE, 0xFFFFFFFF);
        return;
    }
    if (buf_addr == 0 || buflen == 0 || (buflen & 0x80000000) != 0) {
        fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
        return;
    }
    char src[detail::kDosPatMaxPat + 1];
    if (!b.string(pat_addr, src, sizeof src)) {
        if (b.ok()) {
            fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
        }
        return;
    }
    u8 tokens[detail::kDosPatMaxTokens]{};
    const u32 src_len = length_of(src);
    const i32 wild = dos_parse_pattern(reinterpret_cast<const u8*>(src), src_len, tokens,
                                       sizeof tokens, no_case);
    if (wild < 0) {
        fail(d, b, ERROR_BAD_TEMPLATE, 0xFFFFFFFF);
        return;
    }
    u32 tok_len = 0;
    while (tok_len < sizeof tokens && tokens[tok_len] != '\0') {
        ++tok_len;
    }
    if (tok_len + 1 > buflen) {
        fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
        return;
    }
    for (u32 i = 0; i <= tok_len; ++i) {
        b.w8(buf_addr + i, tokens[i]);
    }
    if (b.ok()) {
        native::set_result(m, static_cast<u32>(wild));
    }
}

void DosOps::match_pattern_impl(Dos& d, Machine& m, bool no_case) {
    Bus b(m);
    const u32 pat_addr = m.cpu.d[1];
    const u32 str_addr = m.cpu.d[2];
    if (pat_addr == 0 || str_addr == 0) {
        native::set_result(m, DOSFALSE);
        return;
    }
    u8 tokens[detail::kDosPatMaxTokens + 1];
    if (!read_pattern_tokens(b, pat_addr, tokens)) {
        if (b.ok()) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        }
        return;
    }
    char str[detail::kDosPatMaxStr + 1];
    if (!b.string(str_addr, str, sizeof str)) {
        if (b.ok()) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        }
        return;
    }
    const bool matched =
        dos_match_pattern(tokens, reinterpret_cast<const u8*>(str), length_of(str), no_case);
    native::set_result(m, matched ? DOSTRUE : DOSFALSE);
}

void DosOps::parse_pattern(void* ctx, Machine& m) { parse_pattern_impl(of(ctx), m, false); }
void DosOps::match_pattern(void* ctx, Machine& m) { match_pattern_impl(of(ctx), m, false); }
void DosOps::parse_pattern_nc(void* ctx, Machine& m) { parse_pattern_impl(of(ctx), m, true); }
void DosOps::match_pattern_nc(void* ctx, Machine& m) { match_pattern_impl(of(ctx), m, true); }

struct DosOps::MatchVisitor {
    u32 after;
    bool first;
    bool seen;
    bool found;
    const u8* tokens;
    DirEntry entry;

    static void visit(void* ctx, const DirEntry& e) {
        MatchVisitor& v = *static_cast<MatchVisitor*>(ctx);
        if (v.found) {
            return;
        }
        if (!v.first && !v.seen) {
            v.seen = e.header_block == v.after;
            return;
        }
        if (dos_match_pattern(v.tokens, reinterpret_cast<const u8*>(e.name),
                              length_of(e.name), true)) {
            v.entry = e;
            v.found = true;
        }
    }
};

bool DosOps::check_anchor_break(Dos& d, Bus& b, u32 anchor) {
    Dos::ProcContext& p = d.cur();
    const u32 break_bits = b.r32(anchor + ap_BreakBits);
    b.w32(anchor + ap_FoundBreak, 0);
    if (!b.ok() || break_bits == 0) {
        return false;
    }
    const u32 recvd = b.r32(p.process + TC_SIGRECVD);
    if (!b.ok()) {
        return false;
    }
    const u32 hit = recvd & break_bits;
    if (hit != 0) {
        b.w32(p.process + TC_SIGRECVD, recvd & ~hit);
        b.w32(anchor + ap_FoundBreak, hit);
        fail(d, b, ERROR_BREAK, ERROR_BREAK);
        return true;
    }
    return false;
}

void DosOps::join_path(const char* a, const char* b, char* out, u32 cap) {
    u32 pos = 0;
    for (u32 i = 0; a[i] != '\0' && pos + 1 < cap; ++i) {
        out[pos++] = a[i];
    }
    for (u32 i = 0; b[i] != '\0' && pos + 1 < cap; ++i) {
        out[pos++] = b[i];
    }
    out[pos] = '\0';
}

bool DosOps::join_volume_path(const char* parent, const char* child,
                              char (&out)[Dos::kMaxPath]) {
    u32 pos = 0;
    for (u32 i = 0; parent[i] != '\0'; ++i) {
        if (pos + 1 >= Dos::kMaxPath) {
            return false;
        }
        out[pos++] = parent[i];
    }
    if (pos > 0 && child[0] != '\0') {
        if (pos + 1 >= Dos::kMaxPath) {
            return false;
        }
        out[pos++] = '/';
    }
    for (u32 i = 0; child[i] != '\0'; ++i) {
        if (pos + 1 >= Dos::kMaxPath) {
            return false;
        }
        out[pos++] = child[i];
    }
    out[pos] = '\0';
    return true;
}

bool DosOps::build_match_path(const Dos::AnchorSlot& s, u32 level_idx, const char* entry_name,
                              char* out, u32 cap) {
    u32 pos = 0;
    auto push_char = [&](char c) -> bool {
        if (pos + 1 >= cap) {
            return false;
        }
        out[pos++] = c;
        return true;
    };
    auto push_part = [&](const char* part, bool need_sep) -> bool {
        if (part[0] == '\0') {
            return true;
        }
        if (need_sep && pos > 0 && out[pos - 1] != ':' && out[pos - 1] != '/') {
            if (!push_char('/')) {
                return false;
            }
        }
        for (u32 i = 0; part[i] != '\0'; ++i) {
            if (!push_char(part[i])) {
                return false;
            }
        }
        return true;
    };
    if (!push_part(s.prefix, false)) {
        return false;
    }
    for (u32 i = 1; i <= level_idx; ++i) {
        if (!push_part(s.levels[i].dir_label, true)) {
            return false;
        }
    }
    if (!push_part(entry_name, true)) {
        return false;
    }
    out[pos] = '\0';
    return true;
}

bool DosOps::write_anchor_match(Dos& d, Bus& b, u32 anchor, const char* full_path,
                                const DirEntry& entry) {
    const u32 ap_len = b.r16(anchor + ap_Strlen);
    if (!b.ok()) {
        return false;
    }
    if ((ap_len & 0x8000u) == 0 && ap_len > 0) {
        const u32 len = length_of(full_path);
        if (len + 1 > ap_len) {
            fail(d, b, ERROR_BUFFER_OVERFLOW, ERROR_BUFFER_OVERFLOW);
            return false;
        }
        put_string(b, anchor + ap_Buf, full_path);
    }
    if (!fill_fib(d, b, anchor + ap_Info, entry)) {
        if (b.ok()) {
            const u32 err = b.r32(d.cur().process + pr_Result2);
            native::set_result(b.machine(), err);
        }
        return false;
    }
    return b.ok();
}

bool DosOps::alloc_achain_node(Dos& d, Bus& b, u32 parent_chain, const char* dir_path,
                               const DirEntry& dir_entry, u8 an_flags, const char* label,
                               Dos::AnchorLevel& lvl, bool& oom) {
    oom = false;
    u32 lock_bptr = 0;
    if (!alloc_user_lock(d, b, dir_path, dir_entry, SHARED_LOCK, lock_bptr)) {
        oom = b.ok() && b.r32(d.cur().process + pr_Result2) == ERROR_NO_FREE_STORE;
        return false;
    }
    const u32 label_len = length_of(label);
    const u32 bytes = an_String + label_len + 1;
    const u32 chain = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (chain == 0) {
        free_user_lock(d, lock_bptr);
        oom = true;
        return false;
    }
    b.w32(chain + an_Child, 0);
    b.w32(chain + an_Parent, parent_chain);
    b.w32(chain + an_Lock, lock_bptr);
    if (!fill_fib(d, b, chain + an_Info, dir_entry)) {
        d.exec_->free_mem(chain, bytes);
        free_user_lock(d, lock_bptr);
        return false;
    }
    b.w8(chain + an_Flags, an_flags);
    put_string(b, chain + an_String, label);
    if (!b.ok()) {
        d.exec_->free_mem(chain, bytes);
        free_user_lock(d, lock_bptr);
        return false;
    }
    lvl.chain_addr = chain;
    lvl.chain_bytes = bytes;
    lvl.lock_bptr = lock_bptr;
    lvl.dir = dir_entry;
    copy_cstr(lvl.dir_path, dir_path, Dos::kMaxPath);
    copy_cstr(lvl.dir_label, label, sizeof lvl.dir_label);
    lvl.after = 0;
    lvl.first = true;
    lvl.exhausted = false;
    return true;
}

void DosOps::free_achain_level(Dos& d, Dos::AnchorLevel& lvl) {
    free_user_lock(d, lvl.lock_bptr);
    if (lvl.chain_addr != 0) {
        d.exec_->free_mem(lvl.chain_addr, lvl.chain_bytes);
    }
    lvl.chain_addr = 0;
    lvl.chain_bytes = 0;
    lvl.lock_bptr = 0;
}

void DosOps::cleanup_anchor(Dos& d, Bus& b, Dos::AnchorSlot* slot, u32 anchor) {
    release_anchor_slot(d, *slot);
    d.anchors_.remove(slot);
    if (anchor != 0) {
        b.w32(anchor + ap_Base, 0);
        b.w32(anchor + ap_Current, 0);
    }
}

void DosOps::fail_achain_alloc(Dos& d, Bus& b, u32 anchor, u8 flags, bool oom) {
    if (!b.ok()) {
        return;
    }
    if (oom) {
        b.w8(anchor + ap_Flags, static_cast<u8>(flags | APF_NOMEMERR));
        fail(d, b, ERROR_NO_FREE_STORE, ERROR_NO_FREE_STORE);
    } else {
        const u32 err = b.r32(d.cur().process + pr_Result2);
        native::set_result(b.machine(), err);
    }
}

void DosOps::match_first(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 pat_addr = m.cpu.d[1];
    const u32 anchor = m.cpu.d[2];
    if (pat_addr == 0 || anchor == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, ERROR_REQUIRED_ARG_MISSING);
        return;
    }
    const u32 raw_flags = b.r8(anchor + ap_Flags);
    if (!b.ok()) {
        return;
    }
    const u32 key = native::guest_address(m, anchor);
    if (Dos::AnchorSlot* existing = find_anchor_slot(d, key); existing != nullptr) {
        cleanup_anchor(d, b, existing, anchor);
    }
    b.w32(anchor + ap_Base, 0);
    b.w32(anchor + ap_Current, 0);
    if (check_anchor_break(d, b, anchor) || !b.ok()) {
        return;
    }
    char pat_str[detail::kDosPatMaxPat + 1];
    if (!b.string(pat_addr, pat_str, sizeof pat_str)) {
        if (b.ok()) {
            fail(d, b, ERROR_LINE_TOO_LONG, ERROR_LINE_TOO_LONG);
        }
        return;
    }
    const u32 pat_len = length_of(pat_str);
    u32 split = 0;
    for (u32 i = 0; i < pat_len; ++i) {
        if (pat_str[i] == '/' || pat_str[i] == ':') {
            split = i + 1;
        }
    }
    char prefix[detail::kDosPatMaxPat + 1];
    for (u32 i = 0; i < split; ++i) {
        prefix[i] = pat_str[i];
    }
    prefix[split] = '\0';
    const char* leaf = pat_str + split;
    const u32 leaf_len = pat_len - split;

    u8 tokens[detail::kDosPatMaxTokens + 1]{};
    const i32 wild = dos_parse_pattern(reinterpret_cast<const u8*>(leaf), leaf_len, tokens,
                                       sizeof tokens, true);
    if (wild < 0) {
        fail(d, b, ERROR_BAD_TEMPLATE, ERROR_BAD_TEMPLATE);
        return;
    }
    u8 flags = static_cast<u8>(raw_flags & ~(APF_DODIR | APF_DIDDIR | APF_NOMEMERR |
                                            APF_DirChanged | APF_ITSWILD));
    if (wild > 0) {
        flags |= static_cast<u8>(APF_ITSWILD);
    }
    b.w8(anchor + ap_Flags, flags);
    if (!b.ok()) {
        return;
    }

    Dos::AnchorSlot* slot = d.anchors_.add();
    if (slot == nullptr) {
        LogLine().text("dos: anchor table full, ").dec(Dos::kMaxAnchors)
            .text(" entries in use").send();
        fail(d, b, ERROR_NO_FREE_STORE, ERROR_NO_FREE_STORE);
        return;
    }

    Dos::AnchorSlot& s = *slot;
    copy_cstr(s.prefix, prefix, sizeof s.prefix);

    if (wild == 0) {
        char lookup[detail::kDosPatMaxPat + 1];
        if (leaf_len == 0) {
            copy_cstr(lookup, pat_str, sizeof lookup);
        } else {
            join_path(prefix, reinterpret_cast<const char*>(tokens), lookup, sizeof lookup);
        }
        VolumeId vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        if (!locate(d, b, lookup, vol, resolved, entry, error)) {
            if (b.ok()) {
                fail(d, b, error, error);
            }
            cleanup_anchor(d, b, slot, anchor);
            return;
        }
        char parent_path[Dos::kMaxPath];
        parent_path_of(resolved, parent_path);
        DirEntry parent_entry{};
        const u32 p_err = fs_find(d, vol, parent_path, parent_entry);
        if (p_err != 0) {
            cleanup_anchor(d, b, slot, anchor);
            fail(d, b, p_err, p_err);
            return;
        }
        bool oom = false;
        const u8 an_flags = static_cast<u8>(DDF_ExaminedBit | DDF_Single);
        if (!alloc_achain_node(d, b, 0, parent_path, parent_entry, an_flags, "",
                               s.levels[0], oom)) {
            d.anchors_.remove(slot);
            fail_achain_alloc(d, b, anchor, flags, oom);
            return;
        }
        s.depth = 1;
        s.is_wild = false;
        s.leaf_empty = leaf_len == 0;
        s.cur_entry = entry;
        s.levels[0].first = false;
        s.levels[0].exhausted = true;
        s.levels[0].after = entry.header_block;
        dos_parse_pattern(reinterpret_cast<const u8*>("#?"), 2, s.tokens, sizeof s.tokens,
                          true);
        b.w32(anchor + ap_Base, s.levels[0].chain_addr);
        b.w32(anchor + ap_Current, s.levels[0].chain_addr);
        char full[detail::kDosPatMaxPat + 32 + 1];
        if (leaf_len == 0) {
            copy_cstr(full, pat_str, sizeof full);
        } else {
            join_path(prefix, entry.name, full, sizeof full);
        }
        if (!write_anchor_match(d, b, anchor, full, entry)) {
            cleanup_anchor(d, b, slot, anchor);
            return;
        }
        s.owner = d.cur_owner();
        s.anchor_addr = key;
        set_io_err(d, b, 0);
        native::set_result(m, 0);
        return;
    }

    VolumeId vol = Dos::kVolDf0;
    char dir_path[Dos::kMaxPath];
    DirEntry dir_entry{};
    u32 error = 0;
    if (!locate(d, b, prefix, vol, dir_path, dir_entry, error)) {
        if (b.ok()) {
            if (error == ERROR_OBJECT_NOT_FOUND) {
                error = ERROR_DIR_NOT_FOUND;
            }
            fail(d, b, error, error);
        }
        cleanup_anchor(d, b, slot, anchor);
        return;
    }
    if (!dir_entry.is_dir) {
        d.anchors_.remove(slot);
        fail(d, b, ERROR_DIR_NOT_FOUND, ERROR_DIR_NOT_FOUND);
        return;
    }
    MatchVisitor mv{0, true, false, false, tokens, DirEntry{}};
    const u32 list_err = fs_list(d, vol, dir_path, MatchVisitor::visit, &mv);
    if (list_err != 0) {
        d.anchors_.remove(slot);
        fail(d, b, list_err, list_err);
        return;
    }
    if (!mv.found) {
        d.anchors_.remove(slot);
        fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
        return;
    }
    bool oom = false;
    const u8 an_flags = static_cast<u8>(DDF_PatternBit | DDF_ExaminedBit);
    if (!alloc_achain_node(d, b, 0, dir_path, dir_entry, an_flags, "", s.levels[0], oom)) {
        d.anchors_.remove(slot);
        fail_achain_alloc(d, b, anchor, flags, oom);
        return;
    }
    s.depth = 1;
    s.is_wild = true;
    s.leaf_empty = false;
    s.cur_entry = mv.entry;
    s.levels[0].first = false;
    s.levels[0].after = mv.entry.header_block;
    s.levels[0].exhausted = false;
    for (u32 i = 0; i <= detail::kDosPatMaxTokens; ++i) {
        s.tokens[i] = tokens[i];
        if (tokens[i] == 0) {
            break;
        }
    }
    b.w32(anchor + ap_Base, s.levels[0].chain_addr);
    b.w32(anchor + ap_Current, s.levels[0].chain_addr);
    char full[detail::kDosPatMaxPat + 32 + 1];
    join_path(prefix, mv.entry.name, full, sizeof full);
    if (!write_anchor_match(d, b, anchor, full, mv.entry)) {
        cleanup_anchor(d, b, slot, anchor);
        return;
    }
    s.owner = d.cur_owner();
    s.anchor_addr = key;
    set_io_err(d, b, 0);
    native::set_result(m, 0);
}

bool DosOps::write_level_match(Dos& d, Bus& b, u32 anchor, const Dos::AnchorSlot& s,
                               u32 level_idx, const DirEntry& entry, const char* leaf_name) {
    char full[600];
    if (!build_match_path(s, level_idx, leaf_name, full, sizeof full)) {
        const u32 ap_len = b.r16(anchor + ap_Strlen);
        if (b.ok() && (ap_len & 0x8000u) == 0 && ap_len > 0) {
            fail(d, b, ERROR_BUFFER_OVERFLOW, ERROR_BUFFER_OVERFLOW);
            return false;
        }
        full[0] = '\0';
    }
    return write_anchor_match(d, b, anchor, full, entry);
}

void DosOps::match_next(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 anchor = m.cpu.d[1];
    if (anchor == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, ERROR_REQUIRED_ARG_MISSING);
        return;
    }
    if (check_anchor_break(d, b, anchor) || !b.ok()) {
        return;
    }
    Dos::AnchorSlot* slot = find_anchor_slot(d, native::guest_address(m, anchor));
    if (slot == nullptr) {
        fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
        return;
    }
    Dos::AnchorSlot& s = *slot;
    if (s.depth == 0 || s.depth > Dos::kMaxAnchorDepth) {
        fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
        return;
    }
    const u32 raw_flags = b.r8(anchor + ap_Flags);
    if (!b.ok()) {
        return;
    }
    const bool want_dodir = (raw_flags & APF_DODIR) != 0;
    u8 flags = static_cast<u8>(raw_flags & ~(APF_DODIR | APF_DirChanged));

    if (want_dodir && s.cur_entry.is_dir) {
        if (s.depth >= Dos::kMaxAnchorDepth) {
            b.w8(anchor + ap_Flags, flags);
            fail(d, b, ERROR_TOO_MANY_LEVELS, ERROR_TOO_MANY_LEVELS);
            return;
        }
        Dos::AnchorLevel& parent = s.levels[s.depth - 1];
        char sub_path[Dos::kMaxPath];
        if (is_root_entry(d, s.cur_entry)) {
            sub_path[0] = '\0';
        } else if (!join_volume_path(parent.dir_path, s.cur_entry.name, sub_path)) {
            b.w8(anchor + ap_Flags, flags);
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, ERROR_INVALID_COMPONENT_NAME);
            return;
        }
        const char* label =
            (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : s.cur_entry.name;
        const u8 an_flags =
            static_cast<u8>(DDF_ExaminedBit | (s.is_wild ? DDF_PatternBit : DDF_AllBit));
        bool oom = false;
        Dos::AnchorLevel& child = s.levels[s.depth];
        if (!alloc_achain_node(d, b, parent.chain_addr, sub_path, s.cur_entry, an_flags, label,
                               child, oom)) {
            if (!oom) {
                b.w8(anchor + ap_Flags, flags);
            }
            fail_achain_alloc(d, b, anchor, flags, oom);
            return;
        }
        MatchVisitor mv{0, true, false, false, s.tokens, DirEntry{}};
        const u32 list_err = fs_list(d, child.dir.volume, child.dir_path, MatchVisitor::visit, &mv);
        if (list_err != 0) {
            free_achain_level(d, child);
            fail(d, b, list_err, list_err);
            return;
        }
        if (!mv.found) {
            free_achain_level(d, child);
            flags |= static_cast<u8>(APF_DIDDIR);
            b.w8(anchor + ap_Flags, flags);
            const char* leaf_name =
                (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : s.cur_entry.name;
            if (!write_level_match(d, b, anchor, s, s.depth - 1, s.cur_entry, leaf_name)) {
                return;
            }
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }
        b.w32(parent.chain_addr + an_Child, child.chain_addr);
        b.w32(anchor + ap_Current, child.chain_addr);
        flags |= static_cast<u8>(APF_DirChanged);
        b.w8(anchor + ap_Flags, flags);
        child.first = false;
        child.after = mv.entry.header_block;
        ++s.depth;
        if (!write_level_match(d, b, anchor, s, s.depth - 1, mv.entry, mv.entry.name)) {
            return;
        }
        s.cur_entry = mv.entry;
        set_io_err(d, b, 0);
        native::set_result(m, 0);
        return;
    }

    const u32 cur_idx = s.depth - 1;
    Dos::AnchorLevel& cur = s.levels[cur_idx];
    if (cur_idx == 0 && (!s.is_wild || cur.exhausted)) {
        cur.exhausted = true;
        b.w8(anchor + ap_Flags, flags);
        fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
        return;
    }
    const bool first = cur.first ||
                       (ram_fs_of(d, cur.dir.volume) != nullptr && !is_overlay_key(cur.after));
    MatchVisitor mv{cur.after, first, false, false, s.tokens, DirEntry{}};
    const u32 list_err =
        fs_list_from(d, cur.dir, cur.dir_path, cur.after, cur.first, MatchVisitor::visit, &mv);
    if (list_err != 0) {
        fail(d, b, list_err, list_err);
        return;
    }
    if (mv.found) {
        b.w8(anchor + ap_Flags, flags);
        cur.first = false;
        cur.after = mv.entry.header_block;
        if (!write_level_match(d, b, anchor, s, cur_idx, mv.entry, mv.entry.name)) {
            return;
        }
        s.cur_entry = mv.entry;
        set_io_err(d, b, 0);
        native::set_result(m, 0);
        return;
    }
    if (cur_idx == 0) {
        cur.exhausted = true;
        b.w8(anchor + ap_Flags, flags);
        fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
        return;
    }
    const DirEntry dir_entry = cur.dir;
    free_achain_level(d, cur);
    --s.depth;
    Dos::AnchorLevel& parent = s.levels[s.depth - 1];
    b.w32(parent.chain_addr + an_Child, 0);
    b.w32(anchor + ap_Current, parent.chain_addr);
    flags |= static_cast<u8>(APF_DIDDIR | APF_DirChanged);
    b.w8(anchor + ap_Flags, flags);
    s.cur_entry = dir_entry;
    const char* leaf_name =
        (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : dir_entry.name;
    if (!write_level_match(d, b, anchor, s, s.depth - 1, dir_entry, leaf_name)) {
        return;
    }
    set_io_err(d, b, 0);
    native::set_result(m, 0);
}

void DosOps::match_end(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 anchor = m.cpu.d[1];
    if (anchor == 0) {
        return;
    }
    Dos::AnchorSlot* slot = find_anchor_slot(d, native::guest_address(m, anchor));
    if (slot != nullptr) {
        Bus b(m);
        cleanup_anchor(d, b, slot, anchor);
    }
}

struct DosOps::ExAllCollector {
    Dos& d;
    Bus& b;
    u32 buffer;
    u32 size;
    u32 type;
    u32 hdr_size;
    u32 after;
    const u8* match_pat;
    bool seen;
    u32 offset;
    u32 entries;
    u32 prev_entry;
    u32 last_key;
    bool full;
    bool more;
    bool error;

    static void visit(void* ctx, const DirEntry& e) {
        ExAllCollector& c = *static_cast<ExAllCollector*>(ctx);
        if (c.error || c.full) {
            if (!c.error) {
                c.more = true;
            }
            return;
        }
        if (c.after != 0 && !c.seen) {
            c.seen = e.header_block == c.after;
            return;
        }
        const u32 name_len = length_of(e.name);
        if (c.match_pat != nullptr &&
            !dos_match_pattern(c.match_pat, reinterpret_cast<const u8*>(e.name), name_len,
                               true)) {
            return;
        }
        FsMeta meta{};
        if (c.type >= ED_PROTECTION) {
            const u32 err = fs_meta(c.d, e, meta);
            if (err != 0) {
                set_io_err(c.d, c.b, err);
                c.error = true;
                return;
            }
        }
        const u32 comment_len = c.type >= ED_COMMENT ? meta.comment_len : 0;
        const u32 name_at = c.offset + c.hdr_size;
        const u32 comment_at = name_at + name_len + 1;
        const u32 end = c.type >= ED_COMMENT ? comment_at + comment_len + 1 : comment_at;
        if (end < c.offset || end > c.size) {
            c.full = true;
            c.more = true;
            return;
        }
        const u32 at = c.buffer + c.offset;
        if (c.prev_entry != 0) {
            c.b.w32(c.prev_entry + ed_Next, at);
        }
        c.b.w32(at + ed_Next, 0);
        c.b.w32(at + ed_Name, c.buffer + name_at);
        for (u32 i = 0; i <= name_len; ++i) {
            c.b.w8(c.buffer + name_at + i, static_cast<u8>(e.name[i]));
        }
        if (c.type >= ED_TYPE) {
            c.b.w32(at + ed_Type, e.is_dir ? ST_USERDIR : ST_FILE);
        }
        if (c.type >= ED_SIZE) {
            c.b.w32(at + ed_Size, e.is_dir ? 0 : e.size);
        }
        if (c.type >= ED_PROTECTION) {
            c.b.w32(at + ed_Prot, meta.protection);
        }
        if (c.type >= ED_DATE) {
            c.b.w32(at + ed_Days, meta.days);
            c.b.w32(at + ed_Mins, meta.minute);
            c.b.w32(at + ed_Ticks, meta.tick);
        }
        if (c.type >= ED_COMMENT) {
            c.b.w32(at + ed_Comment, c.buffer + comment_at);
            for (u32 i = 0; i < comment_len; ++i) {
                c.b.w8(c.buffer + comment_at + i, static_cast<u8>(meta.comment[i]));
            }
            c.b.w8(c.buffer + comment_at + comment_len, 0);
        }
        if (!c.b.ok()) {
            c.error = true;
            return;
        }
        c.prev_entry = at;
        c.offset = align4(end);
        c.entries += 1;
        c.last_key = e.header_block;
    }
};

// Lists directory entries into ExAllData records for ED_NAME..ED_COMMENT.
// Honours eac_MatchString; eac_MatchFunc is ignored.
void DosOps::ex_all(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 buffer = m.cpu.d[2];
    const u32 size = m.cpu.d[3];
    const u32 type = m.cpu.d[4];
    const u32 control = m.cpu.d[5];
    if (control == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    const u32 hdr_size = ex_all_header_size(type);
    if (hdr_size == 0) {
        fail(d, b, ERROR_BAD_NUMBER, DOSFALSE);
        return;
    }
    if (buffer == 0 || size == 0 || (size & 0x80000000) != 0) {
        fail(d, b, ERROR_BUFFER_OVERFLOW, DOSFALSE);
        return;
    }
    DirEntry dir{};
    const char* path = nullptr;
    if (!lock_entry(d, b, m.cpu.d[1], dir, path)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    if (!dir.is_dir) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return;
    }
    const u32 after = b.r32(control + eac_LastKey);
    const u32 match_str = b.r32(control + eac_MatchString);
    if (!b.ok()) {
        return;
    }
    u8 match_tokens[detail::kDosPatMaxTokens + 1];
    const u8* match_pat = nullptr;
    if (match_str != 0) {
        if (!read_pattern_tokens(b, match_str, match_tokens)) {
            if (b.ok()) {
                fail(d, b, ERROR_BAD_TEMPLATE, DOSFALSE);
            }
            return;
        }
        match_pat = match_tokens;
    }
    const bool seen = ram_fs_of(d, dir.volume) != nullptr && !is_overlay_key(after);
    ExAllCollector col{d, b, buffer, size, type, hdr_size, after, match_pat, seen,
                       0, 0, 0, after, false, false, false};
    const u32 err =
        fs_list_from(d, dir, path, after, after == 0, ExAllCollector::visit, &col);
    if (!b.ok()) {
        return;
    }
    if (col.error) {
        native::set_result(m, DOSFALSE);
        return;
    }
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return;
    }
    b.w32(control + eac_Entries, col.entries);
    b.w32(control + eac_LastKey, col.last_key);
    if (!b.ok()) {
        return;
    }
    if (col.more) {
        if (col.entries == 0) {
            fail(d, b, ERROR_BUFFER_OVERFLOW, DOSFALSE);
            return;
        }
        native::set_result(m, DOSTRUE);
        return;
    }
    fail(d, b, ERROR_NO_MORE_ENTRIES, DOSFALSE);
}

void DosOps::ex_all_end(void*, Machine&) {}

}
