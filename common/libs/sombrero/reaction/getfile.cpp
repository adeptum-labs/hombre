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

#include "getfile.hpp"

#include "../../dos/dos_lvo.hpp"
#include "../../dos/dos_ndk.hpp"
#include "library_use.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr const char* kDos = "dos.library";
constexpr u32 ASL_FileRequest = 0;
constexpr u32 ASLFR_Dummy = 0x80080000;
// struct FileRequester and struct WBArg
constexpr u32 fr_Drawer = 8;
constexpr u32 fr_NumArgs = 32;
constexpr u32 fr_ArgList = 36;
constexpr u32 wa_Lock = 0;
constexpr u32 wa_Name = 4;
constexpr u32 WBArg_SIZEOF = 8;

constexpr const char* kBrowser = "gadgets/listbrowser.gadget";
constexpr u32 kAllocListBrowserNodeA = 36;
constexpr u32 kFreeListBrowserNode = 42;
constexpr u32 LBNA_Column = 0x85003504;
constexpr u32 LBNCA_Text = 0x85003505;
constexpr u32 LBNCA_CopyText = 0x8500350F;

constexpr u32 kNodeBytes = 14;  // struct Node
constexpr u32 kListBytes = 16;  // struct List, to a multiple of four

constexpr u32 row_of(u32 attr) { return attr - GETFILE_Dummy; }
constexpr u32 bit_of(u32 attr) { return 1u << row_of(attr); }

void start_list(Bus& b, u32 list) {
    b.w32(list, list + 4);
    b.w32(list + 4, 0);
    b.w32(list + 8, list);
}

void append(Bus& b, u32 list, u32 node) {
    const u32 last = b.r32(list + 8);
    b.w32(node, list + 4);
    b.w32(node + 4, last);
    b.w32(last, node);
    b.w32(list + 8, node);
}

// The two put together as AddPart does.
Chars joined(const Chars& drawer, const Chars& file) {
    const auto is_device = [](const Chars& c) {
        return std::find(c.data(), c.data() + c.size(), ':') != c.data() + c.size();
    };
    if (drawer.empty() || is_device(file)) {
        return file;
    }
    if (file.empty()) {
        return drawer;
    }
    const u8 last = drawer[drawer.size() - 1];
    const u32 parting = last != ':' && last != '/' ? 1 : 0;
    Chars made;
    u8* to = nullptr;
    if (made.start(drawer.size() + parting + file.size(), to)) {
        to = std::copy_n(drawer.data(), drawer.size(), to);
        if (parting != 0) {
            *to++ = '/';
        }
        std::copy_n(file.data(), file.size(), to);
    }
    return made;
}

}

constexpr RequesterGadget::Item GetFile::kItems[] = {
    {},
    {kText, ASLFR_Dummy + 1},                                   // TitleText
    {kPlace | kGet, ASLFR_Dummy + 3, ~0u, 22, 2},               // LeftEdge
    {kPlace | kGet, ASLFR_Dummy + 4, ~0u, 24, 2},               // TopEdge
    {kPlace | kGet, ASLFR_Dummy + 5, ~0u, 26, 2},               // Width
    {kPlace | kGet, ASLFR_Dummy + 6, ~0u, 28, 2},               // Height
    {kText | kGet | kNotify, ASLFR_Dummy + 8, 0, 4, 4},         // File
    {kText | kGet | kNotify, ASLFR_Dummy + 9, 0, fr_Drawer, 4}, // Drawer
    {kText | kGet | kNotify},                                   // FullFile
    {kSwitch, 0, 1},                                            // FullFileExpand
    {kText | kGet, ASLFR_Dummy + 10, 0, 52, 4},                 // Pattern
    {kSwitch, ASLFR_Dummy + 44},                                // DoSaveMode
    {kSwitch, ASLFR_Dummy + 45},                                // DoMultiSelect
    {kSwitch, ASLFR_Dummy + 46},                                // DoPatterns
    {kSwitch, ASLFR_Dummy + 47},                                // DrawersOnly
    {kPointer, ASLFR_Dummy + 49},                               // FilterFunc
    {kSwitch, ASLFR_Dummy + 60},                                // RejectIcons
    {kText, ASLFR_Dummy + 61},                                  // RejectPattern
    {kText, ASLFR_Dummy + 62},                                  // AcceptPattern
    {kSwitch, ASLFR_Dummy + 63},                                // FilterDrawers
    {kGet | kNotify},                                           // Filelist
    {kSwitch | kFixed},                                         // LBNodeStruct
    {kSwitch | kFixed},                                         // ReadOnly
    {kSwitch},                                                  // FilePartOnly
};

constexpr RequesterGadget::Kind GetFile::kKind{
    GETFILE_Dummy, kItems, std::size(kItems), GFILE_REQUEST, ASL_FileRequest, BAG_POPFILE};

bool GetFile::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "GETFILE_GetClass"}};
    start();
    lists_.clear();
    objects_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void GetFile::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<GetFile>(ctx).get_class_body());
}

u32 GetFile::GETFILE_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "GETFILE_GetClass", get_class_vector, 0,
                                      {},           false,              0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

// --- the names ---------------------------------------------------------------

const RequesterGadget::Value* GetFile::value(u32 object, u32 attr) const {
    const Record* r = records_.find(object);
    return r != nullptr ? &r->values[row_of(attr)] : nullptr;
}

bool GetFile::on(u32 object, u32 attr) const {
    const Value* v = value(object, attr);
    return v != nullptr && v->number != 0;
}

Chars GetFile::text(u32 object, u32 attr) const {
    const Value* v = value(object, attr);
    return v != nullptr ? v->text : Chars();
}

bool GetFile::editable(const Record& r) const {
    return r.values[row_of(GETFILE_ReadOnly)].number == 0;
}

u32 GetFile::mark(const Record& r) const {
    return r.values[row_of(GETFILE_DrawersOnly)].number != 0 ? BAG_POPDRAWER : kKind.mark;
}

Chars GetFile::label(u32 object) {
    return on(object, GETFILE_DrawersOnly)    ? text(object, GETFILE_Drawer)
           : on(object, GETFILE_FilePartOnly) ? text(object, GETFILE_File)
                                              : joined(text(object, GETFILE_Drawer),
                                                       text(object, GETFILE_File));
}

void GetFile::split(u32 object, const Chars& path) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const bool drawers = on(object, GETFILE_DrawersOnly);
    u32 file = path.size();
    while (!drawers && file != 0 && path[file - 1] != '/' && path[file - 1] != ':') {
        --file;
    }
    // The slash that parts the two goes, unless it stands for a parent.
    const bool parting = file >= 2 && file < path.size() && path[file - 1] == '/' &&
                         path[file - 2] != '/' && path[file - 2] != ':';
    Chars drawer;
    Chars name;
    if (drawer.copy(path.data(), file - (parting ? 1 : 0)) &&
        name.copy(path.data() + file, path.size() - file)) {
        r->values[row_of(GETFILE_Drawer)].text = std::move(drawer);
        r->values[row_of(GETFILE_File)].text = std::move(name);
        r->values[row_of(GETFILE_Drawer)].given = true;
        r->values[row_of(GETFILE_File)].given = true;
    }
}

void GetFile::changed(u32 object, u32 rows) {
    if ((rows & bit_of(GETFILE_FullFile)) != 0) {
        split(object, text(object, GETFILE_FullFile));
    }
    show(object);
}

void GetFile::entered(u32 object, const Chars& typed) {
    const bool drawer = on(object, GETFILE_DrawersOnly);
    if (!drawer && !on(object, GETFILE_FilePartOnly)) {
        split(object, typed);
    } else if (Record* r = records_.find(object); r != nullptr) {
        Value& value = r->values[row_of(drawer ? GETFILE_Drawer : GETFILE_File)];
        value.text = typed;
        value.given = true;
    }
}

Chars GetFile::path_of(u32 lock) {
    const LibraryUse dos(*exec_, kDos);
    Bus b(*machine_);
    Chars path;
    for (u32 room = 256; room <= kMostText; room *= 4) {
        const u32 buffer = exec_->alloc_vec(room, MEMF_PUBLIC);
        const bool ok =
            buffer != 0 && dos.call(dos_lvo::NameFromLock, {.d = {0, lock, buffer, room}}) != 0;
        const bool longer = buffer != 0 && !ok &&
                            dos.call(dos_lvo::IoErr, {}) == ERROR_LINE_TOO_LONG;
        if (ok) {
            (void)read_text(b, buffer, path);
        }
        exec_->free_vec(buffer);
        if (!longer) {
            break;
        }
    }
    return path;
}

Chars GetFile::expanded(const Chars& drawer) {
    Bus b(*machine_);
    const u32 task = exec_->this_task();
    if (b.r8(task + LN_TYPE) != NT_PROCESS || !b.ok()) {
        return drawer;
    }
    const LibraryUse dos(*exec_, kDos);
    const GuestText name(*exec_, drawer);
    if (name.at() == 0) {
        return drawer;
    }
    // Nobody is asked for a disk that is not there.
    const u32 window = b.r32(task + pr_WindowPtr);
    b.w32(task + pr_WindowPtr, 0xFFFFFFFF);
    const u32 lock = dos.call(dos_lvo::Lock, {.d = {0, name.at(), SHARED_LOCK}});
    b.w32(task + pr_WindowPtr, window);
    if (lock == 0) {
        return drawer;
    }
    const Chars path = path_of(lock);
    dos.call(dos_lvo::UnLock, {.d = {0, lock}});
    return path.empty() ? drawer : path;
}

Chars GetFile::full(u32 object) {
    const Chars drawer = text(object, GETFILE_Drawer);
    const Chars file = on(object, GETFILE_DrawersOnly) ? Chars() : text(object, GETFILE_File);
    if (!on(object, GETFILE_FullFileExpand) || (drawer.empty() && file.empty()) ||
        std::find(file.data(), file.data() + file.size(), ':') != file.data() + file.size()) {
        return joined(drawer, file);
    }
    return joined(expanded(drawer), file);
}

u32 GetFile::value_of(u32 object, u32 row, bool asked) {
    if (row == row_of(GETFILE_FullFile)) {
        Chars path = full(object);
        if (Record* r = records_.find(object); r != nullptr) {
            r->values[row].text = std::move(path);
        }
    } else if (row == row_of(GETFILE_Filelist)) {
        const Value* v = value(object, GETFILE_Filelist);
        if (List* list = lists_.find(v != nullptr ? v->number : 0); list != nullptr) {
            list->given = list->given || asked || on(object, GETFILE_DoMultiSelect);
        }
    }
    return RequesterGadget::value_of(object, row, asked);
}

// --- what was chosen ---------------------------------------------------------

u32 GetFile::chosen(u32 object, u32 requester, u16) {
    if (const Value* last = value(object, GETFILE_Filelist);
        last != nullptr && last->number != 0) {
        if (const List* list = lists_.find(last->number); list != nullptr && !list->given) {
            free_list(last->number);
        }
    }
    const bool file = !text(object, GETFILE_File).empty() || on(object, GETFILE_DrawersOnly);
    if (file) {
        make_list(object, requester);
    }
    return file ? 1 : 0;
}

// The whole paths of what was chosen, one behind the other with a NUL.
void GetFile::make_list(u32 object, u32 requester) {
    Bus b(*machine_);
    NothrowArray<u8> names;
    u32 count = 0;
    const auto add = [&](const Chars& path) {
        const u32 at = names.size();
        if (path.empty() || !names.resize(at + path.size() + 1, 0)) {
            return path.empty();
        }
        std::copy_n(path.data(), path.size(), names.begin() + at);
        ++count;
        return true;
    };
    const u32 chosen = on(object, GETFILE_DoMultiSelect) ? b.r32(requester + fr_NumArgs) : 0;
    const u32 args = b.r32(requester + fr_ArgList);
    if (args == 0 || chosen == 0 || chosen > 0x7FFFFFFF) {
        if (!add(joined(expanded(text(object, GETFILE_Drawer)),
                        on(object, GETFILE_DrawersOnly) ? Chars()
                                                        : text(object, GETFILE_File)))) {
            return;
        }
    }
    // Most are in the same drawer, whose path is asked for once.
    u32 lock = 0;
    Chars drawer;
    for (u32 i = 0; args != 0 && i < chosen && chosen <= 0x7FFFFFFF; ++i) {
        const u32 at = args + i * WBArg_SIZEOF;
        const u32 in = b.r32(at + wa_Lock);
        Chars name;
        if (!read_text(b, b.r32(at + wa_Name), name) || !b.ok()) {
            return;
        }
        if (in != lock || i == 0) {
            lock = in;
            drawer = in != 0 ? path_of(in) : expanded(text(object, GETFILE_Drawer));
        }
        if (!add(joined(drawer, name))) {
            return;
        }
    }
    const bool browser = on(object, GETFILE_LBNodeStruct);
    const u32 made = build_list(names, count, browser);
    List* list = made != 0 ? lists_.add(made) : nullptr;
    if (list == nullptr) {
        exec_->free_vec(made);
        return;
    }
    *list = List{object, browser, false, 0, 0};
    Record* r = records_.find(object);
    Lists* lists = objects_.find(object);
    if (r == nullptr || (lists == nullptr && (lists = objects_.add(object)) == nullptr)) {
        free_list(made);
        return;
    }
    list->older = lists->newest;
    if (List* before = lists_.find(lists->newest); before != nullptr) {
        before->newer = made;
    }
    lists->newest = made;
    r->values[row_of(GETFILE_Filelist)].number = made;
}

u32 GetFile::build_list(const NothrowArray<u8>& names, u32 count, bool browser) {
    const u32 nodes = browser ? 0 : count * ((kNodeBytes + 3) & ~3u);
    const u32 bytes = kListBytes + nodes + (browser ? 0 : names.size());
    if (count > names.size() || nodes / 16 != (browser ? 0 : count)) {
        return 0;
    }
    const u32 list = exec_->alloc_vec(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (list == 0) {
        return 0;
    }
    Bus b(*machine_);
    start_list(b, list);
    if (browser) {
        const LibraryUse gadget(*exec_, kBrowser);
        for (u32 at = 0; at < names.size() && gadget;) {
            const char* chars = reinterpret_cast<const char*>(names.begin() + at);
            const GuestText path(*exec_, chars);
            const GuestTags tags(*machine_, *exec_,
                                 {{LBNA_Column, 0}, {LBNCA_CopyText, 1}, {LBNCA_Text, path.at()}});
            const u32 node = path.at() != 0 && tags.list() != 0
                                 ? gadget.call(kAllocListBrowserNodeA,
                                               {.d = {1}, .a = {tags.list()}})
                                 : 0;
            if (node == 0) {
                break;
            }
            append(b, list, node);
            at += static_cast<u32>(__builtin_strlen(chars)) + 1;
        }
        return list;
    }
    const u32 texts = list + kListBytes + nodes;
    u32 at = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 node = list + kListBytes + i * 16;
        b.w32(node + LN_NAME, texts + at);
        append(b, list, node);
        while (names[at++] != 0) {
        }
    }
    for (u32 i = 0; i < names.size(); ++i) {
        b.w8(texts + i, names[i]);
    }
    return list;
}

void GetFile::free_list(u32 at) {
    const List* found = lists_.find(at);
    if (found == nullptr) {
        return;
    }
    const List list = *found;
    lists_.remove(at);
    if (List* older = lists_.find(list.older); older != nullptr) {
        older->newer = list.newer;
    }
    if (List* newer = lists_.find(list.newer); newer != nullptr) {
        newer->older = list.older;
    } else if (Lists* lists = objects_.find(list.object); lists != nullptr) {
        lists->newest = list.older;
    }
    if (Record* r = records_.find(list.object);
        r != nullptr && r->values[row_of(GETFILE_Filelist)].number == at) {
        r->values[row_of(GETFILE_Filelist)].number = 0;
    }
    if (list.browser) {
        Bus b(*machine_);
        const LibraryUse gadget(*exec_, kBrowser);
        ListLoop loop;
        for (u32 node = b.r32(at); node != 0 && gadget && !loop.met(node);) {
            const u32 next = b.r32(node);
            if (next == 0 || !b.ok()) {
                break;
            }
            gadget.call(kFreeListBrowserNode, {.a = {node}});
            node = next;
        }
    }
    exec_->free_vec(at);
}

bool GetFile::other_method(u32 object, u32 msg, u32& result) {
    Bus b(*machine_);
    if (b.r32(msg) != GFILE_FREELIST) {
        return false;
    }
    const u32 at = b.r32(msg + 4);
    if (const List* list = lists_.find(at); list != nullptr && list->object == object) {
        free_list(at);
    }
    result = 0;
    return true;
}

void GetFile::disposing(u32 object) {
    for (const Lists* l = objects_.find(object); l != nullptr && lists_.find(l->newest) != nullptr;
         l = objects_.find(object)) {
        free_list(l->newest);
    }
    objects_.remove(object);
}

}
