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

#include "listbrowser.hpp"

#include <iterator>

// The functions of listbrowser.gadget's library, with their vectors.

namespace hombre::reaction {

namespace {

i32 depth_of(u32 depth) { return static_cast<__INT16_TYPE__>(depth & 0xFFFF); }

// Without a node there is nothing below it: 0 is not the whole list here.
void show_below(lb::Store& store, u32 node, u32 depth) {
    if (node != 0) {
        store.show_children(node, depth_of(depth));
    }
}

void hide_below(lb::Store& store, u32 node) {
    if (node != 0) {
        store.hide_children(node);
    }
}

}

bool ListBrowser::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {
        {get_class_vector, "LISTBROWSER_GetClass"},
        {alloc_node_vector, "AllocListBrowserNodeA"},
        {free_node_vector, "FreeListBrowserNode"},
        {set_node_vector, "SetListBrowserNodeAttrsA"},
        {get_node_vector, "GetListBrowserNodeAttrsA"},
        {select_all_vector, "ListBrowserSelectAll"},
        {show_children_vector, "ShowListBrowserNodeChildren"},
        {hide_children_vector, "HideListBrowserNodeChildren"},
        {show_all_vector, "ShowAllListBrowserChildren"},
        {hide_all_vector, "HideAllListBrowserChildren"},
        {free_list_vector, "FreeListBrowserList"},
        {alloc_columns_vector, "AllocLBColumnInfoA"},
        {set_columns_vector, "SetLBColumnInfoAttrsA"},
        {get_columns_vector, "GetLBColumnInfoAttrsA"},
        {free_columns_vector, "FreeLBColumnInfo"},
        {clear_all_vector, "ListBrowserClearAll"},
    };
    records_.clear();
    drawings_ = nullptr;
    store_.use(host.machine, host.exec);
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void ListBrowser::get_class_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    native::set_result(m, self.class_ptr());
}

u32 ListBrowser::LISTBROWSER_GetClass() {
    static constexpr FunctionDef kDef{30, "LISTBROWSER_GetClass", get_class_vector, 0,
                                      {}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : class_ptr();
}

void ListBrowser::alloc_node_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    native::set_result(m, self.store_.make_node(m.cpu.d[0], m.cpu.a[0]));
}

u32 ListBrowser::AllocListBrowserNodeA(u32 columns, u32 tags) {
    static constexpr FunctionDef kDef{36, "AllocListBrowserNodeA", alloc_node_vector, 2,
                                      {Reg::D0, Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {columns, tags}, result) ? result : store_.make_node(columns, tags);
}

void ListBrowser::free_node_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.free_node(m.cpu.a[0]);
}

void ListBrowser::FreeListBrowserNode(u32 node) {
    static constexpr FunctionDef kDef{42, "FreeListBrowserNode", free_node_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        store_.free_node(node);
    }
}

void ListBrowser::set_node_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.set_node(m.cpu.a[0], m.cpu.a[1]);
}

void ListBrowser::SetListBrowserNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{48, "SetListBrowserNodeAttrsA", set_node_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        store_.set_node(node, tags);
    }
}

void ListBrowser::get_node_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.get_node(m.cpu.a[0], m.cpu.a[1]);
}

void ListBrowser::GetListBrowserNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{54, "GetListBrowserNodeAttrsA", get_node_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        store_.get_node(node, tags);
    }
}

void ListBrowser::select_all_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.select_all(m.cpu.a[0], true);
}

void ListBrowser::ListBrowserSelectAll(u32 list) {
    static constexpr FunctionDef kDef{60, "ListBrowserSelectAll", select_all_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {list}, result)) {
        store_.select_all(list, true);
    }
}

void ListBrowser::show_children_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    show_below(self.store_, m.cpu.a[0], m.cpu.d[0]);
}

void ListBrowser::ShowListBrowserNodeChildren(u32 node, u32 depth) {
    static constexpr FunctionDef kDef{66, "ShowListBrowserNodeChildren", show_children_vector, 2,
                                      {Reg::A0, Reg::D0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, depth}, result)) {
        show_below(store_, node, depth);
    }
}

void ListBrowser::hide_children_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    hide_below(self.store_, m.cpu.a[0]);
}

void ListBrowser::HideListBrowserNodeChildren(u32 node) {
    static constexpr FunctionDef kDef{72, "HideListBrowserNodeChildren", hide_children_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        hide_below(store_, node);
    }
}

void ListBrowser::show_all_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.show_children(0, -1, m.cpu.a[0]);
}

void ListBrowser::ShowAllListBrowserChildren(u32 list) {
    static constexpr FunctionDef kDef{78, "ShowAllListBrowserChildren", show_all_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {list}, result)) {
        store_.show_children(0, -1, list);
    }
}

void ListBrowser::hide_all_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.hide_children(0, m.cpu.a[0]);
}

void ListBrowser::HideAllListBrowserChildren(u32 list) {
    static constexpr FunctionDef kDef{84, "HideAllListBrowserChildren", hide_all_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {list}, result)) {
        store_.hide_children(0, list);
    }
}

void ListBrowser::free_list_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.free_list(m.cpu.a[0]);
}

void ListBrowser::FreeListBrowserList(u32 list) {
    static constexpr FunctionDef kDef{90, "FreeListBrowserList", free_list_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {list}, result)) {
        store_.free_list(list);
    }
}

void ListBrowser::alloc_columns_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    native::set_result(m, self.store_.make_columns(m.cpu.d[0], m.cpu.a[0]));
}

u32 ListBrowser::AllocLBColumnInfoA(u32 columns, u32 tags) {
    static constexpr FunctionDef kDef{96, "AllocLBColumnInfoA", alloc_columns_vector, 2,
                                      {Reg::D0, Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {columns, tags}, result) ? result : store_.make_columns(columns, tags);
}

void ListBrowser::set_columns_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    native::set_result(m, self.store_.set_columns(m.cpu.a[1], m.cpu.a[0]) ? 1 : 0);
}

u32 ListBrowser::SetLBColumnInfoAttrsA(u32 columns, u32 tags) {
    static constexpr FunctionDef kDef{102, "SetLBColumnInfoAttrsA", set_columns_vector, 2,
                                      {Reg::A1, Reg::A0}, false, 0, true};
    u32 result = 0;
    if (patched(kDef, {columns, tags}, result)) {
        return result;
    }
    return store_.set_columns(columns, tags) ? 1 : 0;
}

void ListBrowser::get_columns_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    native::set_result(m, self.store_.get_columns(m.cpu.a[1], m.cpu.a[0]));
}

u32 ListBrowser::GetLBColumnInfoAttrsA(u32 columns, u32 tags) {
    static constexpr FunctionDef kDef{108, "GetLBColumnInfoAttrsA", get_columns_vector, 2,
                                      {Reg::A1, Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {columns, tags}, result) ? result : store_.get_columns(columns, tags);
}

void ListBrowser::free_columns_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.free_columns(m.cpu.a[0]);
}

void ListBrowser::FreeLBColumnInfo(u32 columns) {
    static constexpr FunctionDef kDef{114, "FreeLBColumnInfo", free_columns_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {columns}, result)) {
        store_.free_columns(columns);
    }
}

void ListBrowser::clear_all_vector(void* ctx, m68k::Machine& m) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    self.store_.select_all(m.cpu.a[0], false);
}

void ListBrowser::ListBrowserClearAll(u32 list) {
    static constexpr FunctionDef kDef{120, "ListBrowserClearAll", clear_all_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {list}, result)) {
        store_.select_all(list, false);
    }
}

}
