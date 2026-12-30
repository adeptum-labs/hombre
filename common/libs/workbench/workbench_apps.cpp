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

// struct AppMessage (workbench/workbench.h), a Message first.
constexpr u32 am_Type = 20;
constexpr u32 am_UserData = 22;
constexpr u32 am_ID = 26;
constexpr u32 am_NumArgs = 30;
constexpr u32 am_ArgList = 34;
constexpr u32 am_Version = 38;
constexpr u32 am_MouseX = 42;
constexpr u32 am_MouseY = 44;
constexpr u32 am_Seconds = 46;
constexpr u32 am_Micros = 50;
constexpr u32 AppMessage_SIZEOF = 86;
constexpr u32 kAppMessageVersion = 1;
constexpr u16 AMTYPE_APPWINDOW = 7;
constexpr u16 AMTYPE_APPICON = 8;
constexpr u16 AMTYPE_APPMENUITEM = 9;

// PF_ACTION (exec/ports.h): the bits of mp_Flags that say what a message does.
constexpr u32 kPortAction = 3;

// A menu item's label with its NUL: gadtools measures 255 characters.
constexpr u32 kMaxMenuLabel = 256;

}

// --- application registrations -------------------------------------------

void Workbench::keep_app_icons(void* ctx) {
    Workbench& w = *static_cast<Workbench*>(ctx);
    for (const App& app : w.apps_) {
        if (app.port != 0) {
            w.exec_->keep_block_at(app.port);
        }
        const IconEntry* icon = app.kind == AppKind::Icon ? w.find_icon(app.icon) : nullptr;
        if (icon != nullptr) {
            w.exec_->keep_block_at(icon->object);
        }
    }
}

u32 Workbench::record_app(AppKind kind, u32 id, u32 user, u32 port) {
    // There is no Workbench to join before it opens or after it quit.
    if (reply_port_ == 0) {
        return 0;
    }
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
    app.port = port;
    return handle;
}

Workbench::App* Workbench::find_app(u32 handle, AppKind kind) {
    return apps_.find_if(
        [&](const App& app) { return app.handle == handle && app.kind == kind; });
}

bool Workbench::forget_app(u32 handle, AppKind kind) {
    if (find_app(handle, kind) == nullptr) {
        return false;
    }
    // A patch on FreeMem may give the registration back itself.
    exec_->free_mem(handle, kAppBytes);
    if (const App* app = find_app(handle, kind); app != nullptr) {
        apps_.remove(app);
    }
    return true;
}

const Workbench::App* Workbench::app_of_icon(u32 icon) const {
    return apps_.find_if(
        [&](const App& app) { return app.kind == AppKind::Icon && app.icon == icon; });
}

std::vector<Workbench::AppArg> Workbench::app_args(u32 window_id,
                                                   const std::vector<u32>& icons) const {
    std::vector<AppArg> args;
    const DrawerWindow* window = find_window(window_id);
    for (const u32 id : icons) {
        const IconEntry* icon = find_icon(id);
        if (window == nullptr || icon == nullptr || icon->owner != window_id) {
            continue;
        }
        AppArg& arg = args.emplace_back();
        if (icon->type == kAppIcon) {
            copy_text(arg.name, sizeof arg.name, icon->name);
        } else if (icon->not_dos) {
            // A disk without a file system is told by its drive, "DF0:".
            copy_text(arg.name, sizeof arg.name, icon->name);
            for (u32 i = 0; arg.name[i] != '\0'; ++i) {
                if (arg.name[i] == ':') {
                    arg.name[i + 1] = '\0';
                    break;
                }
            }
        } else if (icon->type == kDisk || icon->type == kDrawer || icon->type == kGarbage) {
            // The lock is the drawer's own, and there is no name in it.
            if (!icon_target_path(*window, *icon, arg.drawer)) {
                arg.drawer[0] = '\0';
            }
        } else {
            copy_text(arg.drawer, sizeof arg.drawer, drawer_of(*window, *icon));
            copy_text(arg.name, sizeof arg.name, icon->file);
        }
    }
    return args;
}

void Workbench::send_app_message(const App& app, const std::vector<AppArg>& args, i32 x, i32 y,
                                 u64 when_us) {
    // A patch run on the way may take the registration back, and its record
    // may then be another's.
    const u32 port = app.port;
    const u32 user = app.user;
    const u32 id = app.id;
    const u16 type = app.kind == AppKind::Window ? AMTYPE_APPWINDOW
                     : app.kind == AppKind::Icon ? AMTYPE_APPICON
                                                 : AMTYPE_APPMENUITEM;
    if (port == 0) {
        return;
    }
    std::vector<StartupArg> list;
    for (const AppArg& arg : args) {
        list.push_back(StartupArg{arg.drawer[0] != '\0' ? arg.drawer : nullptr, arg.name});
    }
    const u32 count = static_cast<u32>(list.size());
    const u32 bytes = AppMessage_SIZEOF + args_bytes(list.data(), count);
    const u32 message = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (message == 0) {
        LogLine().text("workbench: no memory for an AppMessage").send();
        return;
    }
    Bus b(*machine_);
    b.w32(message + ndk::mn_ReplyPort, reply_port_);
    b.w16(message + am_Type, type);
    b.w32(message + am_UserData, user);
    b.w32(message + am_ID, id);
    b.w32(message + am_NumArgs, count);
    b.w32(message + am_ArgList, count != 0 ? message + AppMessage_SIZEOF : 0);
    b.w16(message + am_Version, kAppMessageVersion);
    b.w16(message + am_MouseX, static_cast<u16>(x));
    b.w16(message + am_MouseY, static_cast<u16>(y));
    b.w32(message + am_Seconds, static_cast<u32>(when_us / 1000000));
    b.w32(message + am_Micros, static_cast<u32>(when_us % 1000000));
    std::vector<HeldLock> locks;
    // An icon whose drawer is gone goes with a lock of 0.
    (void)put_args(message + AppMessage_SIZEOF, list.data(), count, locks);
    SentAppMessage* sent = b.ok() ? app_messages_.add() : nullptr;
    if (sent == nullptr) {
        release_locks(locks);
        exec_->free_mem(message, bytes);
        return;
    }
    sent->message = message;
    sent->bytes = bytes;
    sent->locks = locks;
    // Whoever the port signals is the one to reply.
    if ((b.r8(port + ndk::mp_Flags) & kPortAction) == ndk::PA_SIGNAL) {
        sent->task = b.r32(port + ndk::mp_SigTask);
        sent->program = exec_->program_of(sent->task);
    }
    if (!exec_->post_message(port, message)) {
        LogLine().text("workbench: an AppMessage found no port").send();
        app_reply(message);
    }
}

bool Workbench::app_reply(u32 message) {
    const SentAppMessage* found = app_messages_.find_if(
        [&](const SentAppMessage& candidate) { return candidate.message == message; });
    if (found == nullptr) {
        return false;
    }
    const SentAppMessage sent = *found;
    app_messages_.remove(found);
    release_locks(sent.locks);
    exec_->free_mem(sent.message, sent.bytes);
    return true;
}

void Workbench::reap_app_messages() {
    // The messages are walked, not the records: a patch on FreeMem may give
    // a message back itself.
    std::vector<u32> left;
    for (const SentAppMessage& sent : app_messages_) {
        // A command's program ends before the shell's task it ran on.
        const bool ended = sent.program != 0
                               ? !exec_->program_exists(sent.program)
                               : sent.task != 0 && !exec_->task_exists(sent.task);
        if (ended) {
            left.push_back(sent.message);
        }
    }
    for (const u32 message : left) {
        if (app_messages_.find_if([&](const SentAppMessage& candidate) {
                return candidate.message == message;
            }) == nullptr) {
            continue;
        }
        LogLine().text("workbench: took back an AppMessage of an ended program").send();
        // It may still wait on the application's port, or on the reply port.
        exec_->unlink_message(message);
        app_reply(message);
    }
}

void Workbench::drop_app_icon(u32 icon_id) {
    IconEntry* icon = find_icon(icon_id);
    if (icon == nullptr || icon->owner != kRootWindow) {
        return;
    }
    if (drag_holds(icon_id)) {
        cancel_drag();
    }
    icons_.remove(icon);
    DrawerWindow* root = find_window(kRootWindow);
    if (root != nullptr) {
        root->clicks.remove(icon_id);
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
    (void)tags;
    const u32 handle = record_app(AppKind::Window, id, user, msg_port);
    if (App* app = find_app(handle, AppKind::Window); app != nullptr) {
        app->window = window;
    }
    return handle;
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
    return forget_app(handle, AppKind::Window);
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
    (void)lock;
    (void)tags;
    if (object == 0) {
        return 0;
    }
    const u32 handle = record_app(AppKind::Icon, id, user, msg_port);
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
    read_position(*icon);
    if (!icon->placed) {
        place_root_icon(*root, *icon);
    }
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
    drop_app_icon(app->icon);
    // A patch run by the drop may have given the registration back.
    (void)forget_app(handle, AppKind::Icon);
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
    (void)tags;
    // The program may reuse its text at once.
    char label[kMaxMenuLabel];
    Bus b(*machine_);
    if (text == 0 || !b.string(text, label, sizeof label)) {
        label[0] = '\0';
    }
    const u32 handle = record_app(AppKind::MenuItem, id, user, msg_port);
    App* app = find_app(handle, AppKind::MenuItem);
    if (app == nullptr) {
        return handle;
    }
    app->text.assign(label, label + text_length(label) + 1);
    app_items_changed_ = true;
    wake();
    return handle;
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
    if (!forget_app(handle, AppKind::MenuItem)) {
        return false;
    }
    app_items_changed_ = true;
    wake();
    return true;
}

}
