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

namespace {

// workbench's gated functions.
constexpr FunctionDef kAddAppWindowA{workbench_lvo::AddAppWindowA, "AddAppWindowA",
                                     WorkbenchNatives::add_app_window, 5,
                                     {Reg::D0, Reg::D1, Reg::A0, Reg::A1, Reg::A2}, false, 0,
                                     false};
constexpr FunctionDef kRemoveAppWindow{workbench_lvo::RemoveAppWindow, "RemoveAppWindow",
                                       WorkbenchNatives::remove_app_window, 1, {Reg::A0}, false,
                                       0, true};
constexpr FunctionDef kAddAppIconA{workbench_lvo::AddAppIconA, "AddAppIconA",
                                   WorkbenchNatives::add_app_icon, 7,
                                   {Reg::D0, Reg::D1, Reg::A0, Reg::A1, Reg::A2, Reg::A3, Reg::A4},
                                   false, 0, false};
constexpr FunctionDef kRemoveAppIcon{workbench_lvo::RemoveAppIcon, "RemoveAppIcon",
                                     WorkbenchNatives::remove_app_icon, 1, {Reg::A0}, false, 0,
                                     true};
constexpr FunctionDef kAddAppMenuItemA{workbench_lvo::AddAppMenuItemA, "AddAppMenuItemA",
                                       WorkbenchNatives::add_app_menu_item, 5,
                                       {Reg::D0, Reg::D1, Reg::A0, Reg::A1, Reg::A2}, false, 0,
                                       false};
constexpr FunctionDef kRemoveAppMenuItem{workbench_lvo::RemoveAppMenuItem, "RemoveAppMenuItem",
                                         WorkbenchNatives::remove_app_menu_item, 1, {Reg::A0},
                                         false, 0, true};

}

// --- application registrations -------------------------------------------

void Workbench::keep_app_icons(void* ctx) {
    Workbench& w = *static_cast<Workbench*>(ctx);
    for (const App& app : w.apps_) {
        const IconEntry* icon = app.kind == AppKind::Icon ? w.find_icon(app.icon) : nullptr;
        if (icon != nullptr) {
            w.exec_->keep_block_at(icon->object);
        }
    }
}

u32 Workbench::record_app(AppKind kind, u32 id, u32 user) {
    if (!apps_.reserve()) {
        LogLine().text("workbench: application table full").send();
        return 0;
    }
    const u32 handle = exec_->alloc_mem(kAppBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (handle == 0) {
        return 0;
    }
    App& app = *apps_.add();
    app.kind = kind;
    app.handle = handle;
    app.id = id;
    app.user = user;
    return handle;
}

Workbench::App* Workbench::find_app(u32 handle, AppKind kind) {
    return apps_.find_if(
        [&](const App& app) { return app.handle == handle && app.kind == kind; });
}

void Workbench::drop_app_icon(const App& app) {
    IconEntry* icon = find_icon(app.icon);
    if (icon == nullptr || icon->owner != kRootWindow) {
        return;
    }
    if (drag_holds(app.icon)) {
        cancel_drag();
    }
    icons_.remove(icon);
    DrawerWindow* root = find_window(kRootWindow);
    if (root != nullptr) {
        root->clicks.remove(app.icon);
    }
    sync_icons_menu();
    draw_window(kRootWindow);
}

u32 Workbench::add_app_window(u32 id, u32 user, u32 window, u32 msg_port, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::AddAppWindowA)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAddAppWindowA, base_,
            args_of<kAddAppWindowA>(id, user, window, msg_port, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return add_app_window_body(id, user, window, msg_port, tags);
}

// body of: AddAppWindowA add_app_window
u32 Workbench::add_app_window_body(u32 id, u32 user, u32 window, u32 msg_port, u32 tags) {
    (void)window;
    (void)msg_port;
    (void)tags;
    return record_app(AppKind::Window, id, user);
}

bool Workbench::remove_app_window(u32 handle) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::RemoveAppWindow)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kRemoveAppWindow, base_, args_of<kRemoveAppWindow>(handle));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return remove_app_window_body(handle);
}

// body of: RemoveAppWindow remove_app_window
bool Workbench::remove_app_window_body(u32 handle) {
    const App* app = find_app(handle, AppKind::Window);
    if (app == nullptr) {
        return false;
    }
    // A patch on FreeMem may give the registration back itself.
    exec_->free_mem(app->handle, kAppBytes);
    app = find_app(handle, AppKind::Window);
    if (app != nullptr) {
        apps_.remove(app);
    }
    return true;
}

u32 Workbench::add_app_icon(u32 id, u32 user, u32 name, u32 msg_port, u32 lock, u32 object,
                            u32 tags) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::AddAppIconA)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAddAppIconA, base_,
            args_of<kAddAppIconA>(id, user, name, msg_port, lock, object, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return add_app_icon_body(id, user, name, msg_port, lock, object, tags);
}

// body of: AddAppIconA add_app_icon
u32 Workbench::add_app_icon_body(u32 id, u32 user, u32 name, u32 msg_port, u32 lock,
                                 u32 object, u32 tags) {
    (void)msg_port;
    (void)lock;
    (void)tags;
    if (object == 0) {
        return 0;
    }
    const u32 handle = record_app(AppKind::Icon, id, user);
    if (handle == 0) {
        return 0;
    }
    App* app = find_app(handle, AppKind::Icon);
    const DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        return handle;
    }
    IconEntry* icon = take_icon(kRootWindow);
    if (icon == nullptr) {
        return handle;
    }
    char label[32];
    label[0] = '\0';
    if (name != 0) {
        Bus b(*machine_);
        if (!b.string(name, label, sizeof label)) {
            label[0] = '\0';
        }
    }
    icon->type = kAppIcon;
    icon->object = object;
    icon->owned = false;
    copy_text(icon->name, sizeof icon->name, label);
    copy_text(icon->file, sizeof icon->file, label);
    measure(*icon);
    place_root_icon(*root, *icon);
    app->icon = icon->id;
    draw_window(kRootWindow);
    return handle;
}

bool Workbench::remove_app_icon(u32 handle) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::RemoveAppIcon)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kRemoveAppIcon, base_, args_of<kRemoveAppIcon>(handle));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return remove_app_icon_body(handle);
}

// body of: RemoveAppIcon remove_app_icon
bool Workbench::remove_app_icon_body(u32 handle) {
    const App* app = find_app(handle, AppKind::Icon);
    if (app == nullptr) {
        return false;
    }
    drop_app_icon(*app);
    // A patch run by the drop or the free may give the registration back.
    const App* live = find_app(handle, AppKind::Icon);
    if (live == nullptr) {
        return true;
    }
    exec_->free_mem(live->handle, kAppBytes);
    live = find_app(handle, AppKind::Icon);
    if (live != nullptr) {
        apps_.remove(live);
    }
    return true;
}

u32 Workbench::add_app_menu_item(u32 id, u32 user, u32 text, u32 msg_port, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::AddAppMenuItemA)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAddAppMenuItemA, base_,
            args_of<kAddAppMenuItemA>(id, user, text, msg_port, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return add_app_menu_item_body(id, user, text, msg_port, tags);
}

// body of: AddAppMenuItemA add_app_menu_item
u32 Workbench::add_app_menu_item_body(u32 id, u32 user, u32 text, u32 msg_port, u32 tags) {
    (void)text;
    (void)msg_port;
    (void)tags;
    return record_app(AppKind::MenuItem, id, user);
}

bool Workbench::remove_app_menu_item(u32 handle) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::RemoveAppMenuItem)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kRemoveAppMenuItem, base_, args_of<kRemoveAppMenuItem>(handle));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return remove_app_menu_item_body(handle);
}

// body of: RemoveAppMenuItem remove_app_menu_item
bool Workbench::remove_app_menu_item_body(u32 handle) {
    const App* app = find_app(handle, AppKind::MenuItem);
    if (app == nullptr) {
        return false;
    }
    // A patch on FreeMem may give the registration back itself.
    exec_->free_mem(app->handle, kAppBytes);
    app = find_app(handle, AppKind::MenuItem);
    if (app != nullptr) {
        apps_.remove(app);
    }
    return true;
}

}
