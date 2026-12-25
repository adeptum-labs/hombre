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

#include "workbench_internal.hpp"

namespace hombre {

using namespace workbench_detail;

// --- snapshots -----------------------------------------------------------

bool Workbench::keeps_snapshot(const IconEntry& icon) const {
    return icon.owned && icon.object != 0 && icon.type != kAppIcon && !icon.not_dos &&
           left_out(icon.id) == nullptr;
}

bool Workbench::snapshot_icon(u32 window_id, u32 icon_id) {
    const DrawerWindow* window = find_window(window_id);
    IconEntry* found = find_icon(icon_id);
    if (window == nullptr || found == nullptr || found->owner != window_id) {
        return false;
    }
    IconEntry& icon = *found;
    // The place a left out icon has in its .info is the one in its drawer.
    if (!keeps_snapshot(icon)) {
        LogLine().text("workbench: ").text(icon.name).text(" keeps no snapshot").send();
        return false;
    }
    char path[Dos::kMaxPath];
    if (!icon_path(*window, icon, path)) {
        return false;
    }
    char name[32];
    copy_text(name, sizeof name, icon.name);
    Bus b(*machine_);
    b.w32(icon.object + do_CurrentX, static_cast<u32>(icon.left) - kFrameOutX);
    b.w32(icon.object + do_CurrentY, static_cast<u32>(icon.top) - kFrameOutY);
    u32 error = 0;
    if (!b.ok() || !icon_->save_object(path, icon.object, error)) {
        show_error("cannot snapshot", name, error);
        return false;
    }
    // A patch run by the save may remove the icon.
    if (IconEntry* live = find_icon(icon_id); live != nullptr) {
        live->placed = true;
    }
    LogLine().text("workbench: snapshot ").text(path).send();
    return true;
}

bool Workbench::unsnapshot_icon(u32 window_id, u32 icon_id) {
    const DrawerWindow* window = find_window(window_id);
    IconEntry* found = find_icon(icon_id);
    if (window == nullptr || found == nullptr || found->owner != window_id) {
        return false;
    }
    IconEntry& icon = *found;
    if (icon.plain || !keeps_snapshot(icon)) {
        LogLine().text("workbench: ").text(icon.name).text(" keeps no snapshot").send();
        return false;
    }
    char path[Dos::kMaxPath];
    if (!icon_path(*window, icon, path)) {
        return false;
    }
    char name[32];
    copy_text(name, sizeof name, icon.name);
    Bus b(*machine_);
    b.w32(icon.object + do_CurrentX, kNoIconPosition);
    b.w32(icon.object + do_CurrentY, kNoIconPosition);
    u32 error = 0;
    if (!b.ok() || !icon_->save_object(path, icon.object, error)) {
        show_error("cannot unsnapshot", name, error);
        return false;
    }
    // A patch run by the save may remove the icon or close the window.
    IconEntry* live_icon = find_icon(icon_id);
    DrawerWindow* live_window = find_window(window_id);
    if (live_icon == nullptr || live_window == nullptr) {
        return false;
    }
    live_icon->placed = false;
    if (window_id == kRootWindow) {
        place_root_icons(*live_window);
    } else {
        lay_out(*live_window);
    }
    draw_window(window_id);
    LogLine().text("workbench: unsnapshot ").text(path).send();
    return true;
}

// Gives the icon's tool types TOOLBAR when on and takes it away when not,
// keeping every other entry and its string as it is. The array, bytes and
// name are the memory the caller frees once the icon has been written.
bool Workbench::set_toolbar_tooltype(Bus& b, u32 object, bool on, u32& array, u32& bytes,
                                     u32& name) {
    array = 0;
    bytes = 0;
    name = 0;
    const u32 list = b.r32(object + do_ToolTypes);
    std::vector<u32> kept;
    bool present = false;
    for (u32 i = 0; list != 0 && i < kMaxIconToolTypes; ++i) {
        const u32 entry = b.r32(list + i * 4);
        if (!b.ok()) {
            return false;
        }
        if (entry == 0) {
            break;
        }
        if (tool_type_named(b, entry, "TOOLBAR")) {
            present = true;
        } else {
            kept.push_back(entry);
        }
    }
    if (present == on) {
        return true;
    }
    if (kept.empty() && !on) {
        b.w32(object + do_ToolTypes, 0);
        return b.ok();
    }
    bytes = (static_cast<u32>(kept.size()) + (on ? 2u : 1u)) * 4;
    array = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (on) {
        name = exec_->alloc_mem(sizeof "TOOLBAR", ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (array == 0 || (on && name == 0)) {
        if (array != 0) {
            exec_->free_mem(array, bytes);
        }
        if (name != 0) {
            exec_->free_mem(name, sizeof "TOOLBAR");
        }
        array = 0;
        bytes = 0;
        name = 0;
        return false;
    }
    for (u32 i = 0; i < kept.size(); ++i) {
        b.w32(array + i * 4, kept[i]);
    }
    if (on) {
        for (u32 i = 0; i < sizeof "TOOLBAR"; ++i) {
            b.w8(name + i, static_cast<u8>("TOOLBAR"[i]));
        }
        b.w32(array + static_cast<u32>(kept.size()) * 4, name);
    }
    b.w32(object + do_ToolTypes, array);
    if (!b.ok()) {
        exec_->free_mem(array, bytes);
        if (name != 0) {
            exec_->free_mem(name, sizeof "TOOLBAR");
        }
        array = 0;
        bytes = 0;
        name = 0;
        return false;
    }
    return true;
}

bool Workbench::snapshot_window(u32 window_id, bool all) {
    const DrawerWindow* found = find_window(window_id);
    if (found == nullptr) {
        return false;
    }
    if (window_id == kRootWindow) {
        LogLine().text("workbench: the Workbench window keeps no snapshot").send();
        return false;
    }
    // A disk keeps its window in Disk.info, a drawer in its own icon.
    char path[Dos::kMaxPath];
    const bool volume = is_volume_root(found->path);
    char name[32];
    copy_text(name, sizeof name, found->name);
    if (volume) {
        if (!join_path(found->path, "Disk", path)) {
            return false;
        }
    } else {
        copy_text(path, sizeof path, found->path);
    }
    u32 object = icon_->load_object(path);
    if (object == 0) {
        object = icon_->default_object(volume ? kDisk : kDrawer);
    }
    if (object == 0) {
        show_error("cannot snapshot", name, ERROR_NO_FREE_STORE);
        return false;
    }
    // A patch run by a read may close the window.
    found = find_window(window_id);
    if (found == nullptr) {
        icon_->free_object(object);
        return false;
    }
    const DrawerWindow& drawer = *found;
    // A list view keeps no icon places: All stores the window alone.
    const bool list_view = workbench_list::is_list(drawer.view);
    Bus b(*machine_);
    const u32 data = b.r32(object + do_DrawerData);
    u32 error = ERROR_OBJECT_NOT_FOUND;
    bool saved = false;
    if (b.ok() && data != 0) {
        b.w16(data + ndk::nw_LeftEdge, b.r16(drawer.window + ndk::wd_LeftEdge));
        b.w16(data + ndk::nw_TopEdge, b.r16(drawer.window + ndk::wd_TopEdge));
        b.w16(data + ndk::nw_Width, b.r16(drawer.window + ndk::wd_Width));
        b.w16(data + ndk::nw_Height, b.r16(drawer.window + ndk::wd_Height));
        b.w32(data + dd_CurrentX, static_cast<u32>(drawer.scroll_x));
        b.w32(data + dd_CurrentY, static_cast<u32>(drawer.scroll_y));
        b.w32(data + dd_Flags, drawer.show_all ? DDFLAGS_SHOWALL : DDFLAGS_SHOWICONS);
        b.w16(data + dd_ViewModes, drawer.view);
        // The revision byte makes the save write the DrawerData flags.
        const u32 gadget = object + do_Gadget;
        const u32 user_data = b.r32(gadget + ndk::gg_UserData);
        b.w32(gadget + ndk::gg_UserData, (user_data & ~0xFFu) | 1u);
        const u32 original_types = b.r32(object + do_ToolTypes);
        u32 types = 0;
        u32 type_bytes = 0;
        u32 toolbar = 0;
        const bool typed =
            set_toolbar_tooltype(b, object, drawer.toolbar != 0, types, type_bytes, toolbar);
        saved = typed && b.ok() && icon_->save_object(path, object, error);
        b.w32(object + do_ToolTypes, original_types);
        if (types != 0) {
            exec_->free_mem(types, type_bytes);
        }
        if (toolbar != 0) {
            exec_->free_mem(toolbar, sizeof "TOOLBAR");
        }
        if (!typed) {
            error = ERROR_NO_FREE_STORE;
        }
    }
    icon_->free_object(object);
    if (!saved) {
        show_error("cannot snapshot", name, error);
        return false;
    }
    LogLine().text("workbench: snapshot ").text(path).send();
    bool every = true;
    if (all && !list_view) {
        // Ids, not the icons themselves: a snapshot that fails waits for its
        // requester to be answered, and other tasks may remove icons then.
        std::vector<u32> ids;
        for (const IconEntry& icon : icons_) {
            if (icon.owner == window_id && !icon.plain) {
                ids.push_back(icon.id);
            }
        }
        for (const u32 id : ids) {
            every = snapshot_icon(window_id, id) && every;
        }
    }
    return every;
}

void Workbench::update_all() {
    // A patch run while a window refills may close another one: the ids are
    // walked, not the records.
    std::vector<u32> ids;
    for (const DrawerWindow& w : windows_) {
        ids.push_back(w.id);
    }
    for (const u32 id : ids) {
        DrawerWindow* w = find_window(id);
        if (w != nullptr) {
            update_window(*w);
        }
    }
}

void Workbench::update_window(DrawerWindow& drawer) {
    const u32 window_id = drawer.id;
    if (window_id != kRootWindow) {
        fill_drawer(drawer);
        // A patch on an icon read may close the window.
        if (find_window(window_id) != nullptr) {
            draw_window(window_id);
        }
    }
}

void Workbench::set_view(u32 window_id, u8 view) {
    DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return;
    }
    if (window_id != kRootWindow && view >= workbench_list::kViewIcon &&
        view <= workbench_list::kViewType && view != window->view) {
        window->view = view;
        window->scroll_x = 0;
        window->scroll_y = 0;
        char name[32];
        copy_text(name, sizeof name, window->name);
        update_window(*window);
        LogLine().text("workbench: ").text(name).text(" viewed by ")
            .text(workbench_list::view_word(view)).send();
    }
    // The marks follow the window; a pick in the root window puts Icon
    // back. A patch on a fill may have closed the window.
    if (find_window(window_id) != nullptr) {
        sync_menu(window_id);
        update_toolbar(window_id);
    }
}

}
