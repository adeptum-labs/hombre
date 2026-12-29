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

// struct IntuiMessage classes and input codes intuition sends.
constexpr u32 kMenuNull = 0xFFFF;

// struct NewMenu (intuition/intuition.h) and its types and flags.
constexpr u32 nm_Type = 0;
constexpr u32 nm_Label = 2;
constexpr u32 nm_CommKey = 6;
constexpr u32 nm_Flags = 10;
constexpr u32 nm_MutualExclude = 12;
constexpr u32 nm_UserData = 16;
constexpr u32 NewMenu_SIZEOF = 20;
constexpr u8 NM_END = 0;
constexpr u8 NM_TITLE = 1;
constexpr u8 NM_ITEM = 2;
constexpr u8 NM_SUB = 3;
constexpr u16 NM_ITEMDISABLED = 0x0010;
constexpr u16 CHECKIT = 0x0001;
constexpr u16 MENUTOGGLE = 0x0008;

// struct Menu and struct MenuItem (intuition/intuition.h).
constexpr u32 mu_NextMenu = 0;
constexpr u32 mu_FirstItem = 18;
constexpr u32 mi_NextItem = 0;
constexpr u32 mi_SubItem = 28;

// The menu labels, in the order the menus number them.
constexpr u16 kDisabled = NM_ITEMDISABLED;

struct MenuItemSpec {
    const char* label;
    bool enabled;
    bool toggle = false;  // a check mark each pick turns on or off
    const MenuItemSpec* subs = nullptr;  // the items of its submenu
    u32 sub_count = 0;
    // A check mark the desktop sets; the check-marked items of a submenu
    // exclude each other.
    bool check = false;
    bool checked = false;  // its check mark when the strip is built
};

struct MenuSpec {
    const char* title;
    const MenuItemSpec* items;
    u32 count;
};

constexpr MenuItemSpec kWorkbenchItems[] = {
    {"Backdrop", true, true}, {"Execute Command...", true}, {"Redraw All", true},
    {"Update All", true}, {"Last Message", true},        {"About...", true},
    {"Quit", true},
};

constexpr MenuItemSpec kSnapshotItems[] = {
    {"Window", true},
    {"All", true},
};

constexpr MenuItemSpec kShowItems[] = {
    {"Only Icons", true, false, nullptr, 0, true, true},
    {"All Files", true, false, nullptr, 0, true},
};

constexpr MenuItemSpec kViewItems[] = {
    {"Icon", true, false, nullptr, 0, true, true},
    {"Name", true, false, nullptr, 0, true},
    {"Date", true, false, nullptr, 0, true},
    {"Size", true, false, nullptr, 0, true},
    {"Type", true, false, nullptr, 0, true},
};

constexpr MenuItemSpec kWindowItems[] = {
    {"New Drawer", true},
    {"Open Parent", true},
    {"Close", true},
    {"Update", true},
    {"Select Contents", true},
    {"Clean Up", true},
    {"Snapshot", true, false, kSnapshotItems, sizeof kSnapshotItems / sizeof kSnapshotItems[0]},
    {"Show", true, false, kShowItems, sizeof kShowItems / sizeof kShowItems[0]},
    {"View By", true, false, kViewItems, sizeof kViewItems / sizeof kViewItems[0]},
    {"Toolbar", false, false, nullptr, 0, true},
};

constexpr MenuItemSpec kIconsItems[] = {
    {"Open", false},           {"Copy", false},       {"Rename...", false},
    {"Information...", false}, {"Snapshot", false},   {"Unsnapshot", false},
    {"Leave Out", false},      {"Put Away", false},   {"Delete...", false},
    {"Format Disk...", false}, {"Empty Trash", false},
};

constexpr MenuItemSpec kToolsItems[] = {
    {"ResetWB", true},
};

constexpr MenuSpec kMenus[] = {
    {"Workbench", kWorkbenchItems, sizeof kWorkbenchItems / sizeof kWorkbenchItems[0]},
    {"Window", kWindowItems, sizeof kWindowItems / sizeof kWindowItems[0]},
    {"Icons", kIconsItems, sizeof kIconsItems / sizeof kIconsItems[0]},
    {"Tools", kToolsItems, sizeof kToolsItems / sizeof kToolsItems[0]},
};

constexpr u32 kMenuCount = sizeof kMenus / sizeof kMenus[0];

constexpr u32 kMenuWorkbench = 0;
constexpr u32 kMenuWindow = 1;
constexpr u32 kMenuIcons = 2;
constexpr u32 kMenuTools = 3;
constexpr u32 kItemUpdateAll = 3;
constexpr u32 kItemLastMessage = 4;
constexpr u32 kItemAbout = 5;
constexpr u32 kItemQuit = 6;
constexpr u32 kItemResetWb = 0;
constexpr u32 kItemBackdrop = 0;
constexpr u32 kItemExecute = 1;
constexpr u32 kItemNewDrawer = 0;
constexpr u32 kItemWindowUpdate = 3;
constexpr u32 kItemWindowCleanUp = 5;
constexpr u32 kItemWindowSnapshot = 6;
constexpr u32 kItemWindowShow = 7;
constexpr u32 kItemWindowView = 8;
constexpr u32 kItemWindowToolbar = 9;
constexpr u32 kShowItemCount = 2;  // Only Icons and All Files
constexpr u32 kViewItemCount = 5;  // Icon, Name, Date, Size and Type
constexpr u32 kSubAll = 1;
constexpr u32 kSubAllFiles = 1;
constexpr u32 kNoSub = 31;
constexpr u32 kMaxItems = 63;  // a menu number has no item above 62

}  // namespace

// --- the menus -----------------------------------------------------------

Workbench::MenuStrip Workbench::build_menu_strip() {
    static_assert(sizeof kIconsItems / sizeof kIconsItems[0] == kIconsItemCount);
    static_assert(kMenuTools == kMenuCount - 1);
    MenuStrip made;
    if (gadtools_ == nullptr || exec_ == nullptr) {
        return made;
    }
    u32 entries = 1;  // NM_END
    u32 label_bytes = 0;
    for (u32 m = 0; m < kMenuCount; ++m) {
        entries += 1 + kMenus[m].count;
        label_bytes += text_length(kMenus[m].title) + 1;
        for (u32 i = 0; i < kMenus[m].count; ++i) {
            const MenuItemSpec& spec = kMenus[m].items[i];
            label_bytes += text_length(spec.label) + 1;
            entries += spec.sub_count;
            for (u32 k = 0; k < spec.sub_count; ++k) {
                label_bytes += text_length(spec.subs[k].label) + 1;
            }
        }
    }
    // The AppMenuItems follow the Tools menu's own items in the order they
    // were added. The labels are copied first: a patch on AllocMem may take
    // a registration back.
    std::vector<std::vector<char>> app_labels;
    for (const App& app : apps_) {
        if (app.kind == AppKind::MenuItem &&
            kMenus[kMenuTools].count + app_labels.size() < kMaxItems) {
            app_labels.push_back(app.text);
            made.app_items.push_back(app.handle);
            label_bytes += text_length(app.text.data()) + 1;
            ++entries;
        }
    }
    const u32 bytes = entries * NewMenu_SIZEOF + label_bytes;
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return MenuStrip{};
    }
    Bus b(*machine_);
    u32 at = block;
    u32 label_at = block + entries * NewMenu_SIZEOF;
    auto put_label = [&](const char* text) {
        const u32 length = text_length(text);
        for (u32 i = 0; i <= length; ++i) {
            b.w8(label_at + i, static_cast<u8>(text[i]));
        }
        const u32 start = label_at;
        label_at += length + 1;
        return start;
    };
    auto put_entry = [&](u8 type, const char* label, u16 flags, u32 exclude) {
        b.w8(at + nm_Type, type);
        b.w32(at + nm_Label, label != nullptr ? put_label(label) : 0);
        b.w32(at + nm_CommKey, 0);
        b.w16(at + nm_Flags, flags);
        b.w32(at + nm_MutualExclude, exclude);
        b.w32(at + nm_UserData, 0);
        at += NewMenu_SIZEOF;
    };
    for (u32 m = 0; m < kMenuCount; ++m) {
        put_entry(NM_TITLE, kMenus[m].title, 0, 0);
        for (u32 i = 0; i < kMenus[m].count; ++i) {
            const MenuItemSpec& spec = kMenus[m].items[i];
            u16 flags = spec.enabled ? 0 : kDisabled;
            if (spec.toggle) {
                flags |= CHECKIT | MENUTOGGLE | (backdrop_ ? CHECKED : 0);
            } else if (spec.check) {
                flags |= CHECKIT | (spec.checked ? CHECKED : 0);
            }
            put_entry(NM_ITEM, spec.label, flags, 0);
            for (u32 k = 0; k < spec.sub_count; ++k) {
                const MenuItemSpec& sub = spec.subs[k];
                u16 sub_flags = sub.enabled ? 0 : kDisabled;
                u32 exclude = 0;
                if (sub.check) {
                    sub_flags |= CHECKIT | (sub.checked ? CHECKED : 0);
                    for (u32 n = 0; n < spec.sub_count; ++n) {
                        if (n != k && spec.subs[n].check) {
                            exclude |= 1u << n;
                        }
                    }
                }
                put_entry(NM_SUB, sub.label, sub_flags, exclude);
            }
        }
    }
    // The Tools menu is the last one.
    for (const std::vector<char>& label : app_labels) {
        put_entry(NM_ITEM, label.data(), 0, 0);
    }
    put_entry(NM_END, nullptr, 0, 0);
    made.menu = b.ok() ? gadtools_->create_menus(block) : 0;
    if (made.menu == 0) {
        exec_->free_mem(block, bytes);
        return MenuStrip{};
    }
    gadtools_->layout_menus(made.menu);
    made.labels = block;
    made.label_bytes = bytes;
    return made;
}

void Workbench::rebuild_menu_strip() {
    app_items_changed_ = false;
    const MenuStrip made = build_menu_strip();
    if (made.menu == 0) {
        LogLine().text("workbench: no memory for the menus").send();
        return;
    }
    const u32 old_menu = menu_;
    const u32 old_labels = menu_labels_;
    const u32 old_label_bytes = menu_label_bytes_;
    menu_ = made.menu;
    menu_labels_ = made.labels;
    menu_label_bytes_ = made.label_bytes;
    // SetMenuStrip waits while the user has a menu open, and windows may
    // open, with the new strip, and close meanwhile.
    std::vector<u32> ids;
    for (const DrawerWindow& w : windows_) {
        ids.push_back(w.id);
    }
    for (const u32 id : ids) {
        if (const DrawerWindow* w = find_window(id); w != nullptr) {
            intuition_->set_menu_strip(w->window, menu_);
        }
    }
    // A pick made meanwhile numbers the items of the old strip.
    while (take_window_messages()) {
    }
    // A reset among them has made the strip anew.
    if (menu_ == made.menu) {
        menu_app_items_ = made.app_items;
    }
    gadtools_->free_menus(old_menu);
    if (old_labels != 0) {
        exec_->free_mem(old_labels, old_label_bytes);
    }
    if (const u32 item = backdrop_item(); item != 0) {
        Bus b(*machine_);
        const u16 flags = static_cast<u16>(b.r16(item + mi_Flags));
        b.w16(item + mi_Flags, backdrop_ ? flags | CHECKED : flags & ~CHECKED);
    }
    sync_menu(active_window_id());
}

u32 Workbench::backdrop_item() const {
    if (menu_ == 0) {
        return 0;
    }
    Bus b(*machine_);
    u32 item = b.r32(menu_ + mu_FirstItem);  // the Workbench menu comes first
    for (u32 i = 0; i < kItemBackdrop && item != 0; ++i) {
        item = b.r32(item + mi_NextItem);
    }
    return b.ok() ? item : 0;
}

// The menu menu_ numbers along, its item item and, when sub is not kNoSub,
// its sub item sub; 0 when anything is missing.
u32 Workbench::menu_item_at(u32 menu, u32 item, u32 sub) const {
    if (menu_ == 0) {
        return 0;
    }
    Bus b(*machine_);
    u32 at = menu_;
    for (u32 i = 0; i < menu && at != 0; ++i) {
        at = b.r32(at + mu_NextMenu);
    }
    if (at == 0) {
        return 0;
    }
    at = b.r32(at + mu_FirstItem);
    for (u32 i = 0; i < item && at != 0; ++i) {
        at = b.r32(at + mi_NextItem);
    }
    if (at == 0) {
        return 0;
    }
    if (sub != kNoSub) {
        at = b.r32(at + mi_SubItem);
        for (u32 i = 0; i < sub && at != 0; ++i) {
            at = b.r32(at + mi_NextItem);
        }
    }
    return b.ok() ? at : 0;
}

// The Window menu's Show submenu item at index: 0 Only Icons, 1 All Files.
u32 Workbench::show_item(u32 index) const {
    return menu_item_at(kMenuWindow, kItemWindowShow, index);
}

// Sets the Show check marks to the setting, touching no other flag, as
// set_backdrop does with its own.
void Workbench::set_show_marks(bool all) {
    Bus b(*machine_);
    for (u32 i = 0; i < kShowItemCount; ++i) {
        const u32 item = show_item(i);
        if (item == 0) {
            return;
        }
        const u16 flags = static_cast<u16>(b.r16(item + mi_Flags));
        const bool checked = (i == kSubAllFiles) == all;
        b.w16(item + mi_Flags, checked ? flags | CHECKED : flags & ~CHECKED);
    }
}

// Sets the View By check mark to the view, Icon's for any view that names
// no other.
void Workbench::set_view_marks(u8 view) {
    const u32 marked =
        workbench_list::is_list(view)
            ? static_cast<u32>(view - workbench_list::kViewIcon)
            : 0;
    Bus b(*machine_);
    for (u32 i = 0; i < kViewItemCount; ++i) {
        const u32 item = menu_item_at(kMenuWindow, kItemWindowView, i);
        if (item == 0) {
            return;
        }
        const u16 flags = static_cast<u16>(b.r16(item + mi_Flags));
        const bool checked = i == marked;
        b.w16(item + mi_Flags, checked ? flags | CHECKED : flags & ~CHECKED);
    }
}

void Workbench::set_toolbar_mark(bool checked) {
    const u32 item = menu_item_at(kMenuWindow, kItemWindowToolbar, kNoSub);
    if (item == 0) {
        return;
    }
    Bus b(*machine_);
    const u16 flags = static_cast<u16>(b.r16(item + mi_Flags));
    b.w16(item + mi_Flags, checked ? flags | CHECKED : flags & ~CHECKED);
}

u32 Workbench::active_window_id() const {
    const u32 active = intuition_->active_window();
    const DrawerWindow* window = windows_.find_if([&](const DrawerWindow& w) {
        return w.window == active;
    });
    return window != nullptr ? window->id : kNoWindow;
}

u32 Workbench::icons_items_for(u32 window_id, const IconEntry& icon) const {
    const bool file = stands_for_file(window_id, icon);
    const bool disk = window_id == kRootWindow && icon.type == kDisk;
    u32 items = 0;
    const auto add = [&](IconsItem item, bool takes) { items |= takes ? icons_bit(item) : 0u; };
    add(IconsItem::Open, !icon.not_dos && (icon.type == kDisk || icon.type == kDrawer ||
                                           icon.type == kGarbage || icon.type == kTool ||
                                           icon.type == kProject || icon.type == kAppIcon));
    add(IconsItem::Copy, file);
    add(IconsItem::Rename, file);
    add(IconsItem::Information, (file || disk) && !icon.not_dos && icon.object != 0);
    add(IconsItem::Snapshot, keeps_snapshot(icon));
    add(IconsItem::Unsnapshot, keeps_snapshot(icon) && !icon.plain);
    add(IconsItem::LeaveOut, file && icon.type != kGarbage && !icon.plain);
    add(IconsItem::PutAway, left_out(icon.id) != nullptr);
    add(IconsItem::Delete, file && icon.type != kGarbage);
    add(IconsItem::FormatDisk, disk && icon.drive < dos_->drive_count());
    add(IconsItem::EmptyTrash, icon.type == kGarbage);
    return items;
}

u32 Workbench::icons_items_allowed(u32 window_id) const {
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return 0;
    }
    u32 allowed = (1u << kIconsItemCount) - 1;
    bool any = false;
    for (const IconEntry& icon : icons_) {
        if (icon.owner == window_id && window->clicks.is_selected(icon.id)) {
            allowed &= icons_items_for(window_id, icon);
            any = true;
        }
    }
    if (!any) {
        return 0;
    }
    // No icon places are kept in a list view.
    if (window_id != kRootWindow && workbench_list::is_list(window->view)) {
        allowed &= ~(icons_bit(IconsItem::Snapshot) | icons_bit(IconsItem::Unsnapshot));
    }
    return allowed;
}

void Workbench::sync_icons_menu() {
    const u32 allowed = icons_items_allowed(active_window_id());
    for (u32 i = 0; i < kIconsItemCount; ++i) {
        set_item_enabled(kMenuIcons, i, (allowed >> i & 1u) != 0);
    }
}

void Workbench::selection_changed(u32 window_id) {
    update_toolbar(window_id);
    sync_icons_menu();
}

// The Window > Toolbar item acts on the active window: it can only act on
// a drawer window, and its check mark shows whether that one has a toolbar.
void Workbench::sync_toolbar_item() {
    const DrawerWindow* window = find_window(active_window_id());
    const bool drawer = window != nullptr && window->id != kRootWindow;
    set_item_enabled(kMenuWindow, kItemWindowToolbar, drawer);
    set_toolbar_mark(drawer && window->toolbar != 0);
}

void Workbench::set_item_enabled(u32 menu, u32 item, bool on) {
    const u32 address = menu_item_at(menu, item, kNoSub);
    if (address == 0) {
        return;
    }
    Bus b(*machine_);
    const u16 flags = static_cast<u16>(b.r16(address + mi_Flags));
    b.w16(address + mi_Flags, on ? flags | ITEMENABLED : flags & ~ITEMENABLED);
}

// The menu's marks and items follow the window's All Files and view
// settings, Clean Up cannot act in a list view, and the Icons menu follows
// the selection.
void Workbench::sync_menu(u32 window_id) {
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return;
    }
    const bool drawer = window->id != kRootWindow;
    set_show_marks(drawer && window->show_all);
    const u8 view = drawer ? window->view : workbench_list::kViewIcon;
    set_view_marks(view);
    const bool list = workbench_list::is_list(view);
    set_item_enabled(kMenuWindow, kItemWindowCleanUp, !list);
    sync_toolbar_item();
    sync_icons_menu();
}

void Workbench::pick_show(u32 window_id, bool all) {
    DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return;
    }
    // The root window shows only icons, whatever the menu says.
    if (window->id != kRootWindow && window->show_all != all) {
        window->show_all = all;
        update_window(*window);
    }
    sync_menu(window_id);
}

// The requester is built in guest memory, answered by the Workbench task
// itself, and given back once a button is picked.
void Workbench::show_about() {
    if (machine_ == nullptr || exec_ == nullptr || intuition_ == nullptr) {
        return;
    }
    constexpr char kText[] =
        "Workbench version %ld.%ld\nKickstart version %ld.%ld\n\nCopyright \xA9 2026\n"
        "Adam Waldenberg and Adeptum AB";
    constexpr char kGadgetFormat[] = "Ok";
    constexpr char kTitle[] = "About Workbench";
    constexpr u32 kArgs = 4;
    const u32 bytes = ndk::EasyStruct_SIZEOF + sizeof kText + sizeof kGadgetFormat +
                      sizeof kTitle + kArgs * 4;
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        LogLine().text("workbench: no memory for About").send();
        return;
    }
    Bus b(*machine_);
    const u32 args = block + ndk::EasyStruct_SIZEOF;
    u32 at = args + kArgs * 4;
    auto put = [&](const char* text, u32 length) {
        const u32 start = at;
        for (u32 i = 0; i < length; ++i) {
            b.w8(at + i, static_cast<u8>(text[i]));
        }
        at += length;
        return start;
    };
    const u32 text_at = put(kText, sizeof kText);
    const u32 gadget_at = put(kGadgetFormat, sizeof kGadgetFormat);
    const u32 title_at = put(kTitle, sizeof kTitle);
    b.w32(block + ndk::es_StructSize, ndk::EasyStruct_SIZEOF);
    b.w32(block + ndk::es_Flags, 0);
    b.w32(block + ndk::es_Title, title_at);
    b.w32(block + ndk::es_TextFormat, text_at);
    b.w32(block + ndk::es_GadgetFormat, gadget_at);
    b.w32(args, kHombreLibVersion);
    b.w32(args + 4, kHombreLibRevision);
    b.w32(args + 8, kHombreLibVersion);
    b.w32(args + 12, kHombreLibRevision);
    const DrawerWindow* root = find_window(kRootWindow);
    const u32 window = root != nullptr ? root->window : 0;
    if (b.ok()) {
        intuition_->easy_request(window, block, 0, args);
    }
    exec_->free_mem(block, bytes);
}

void Workbench::menu_pick(u32 window_id, u32 number) {
    const u32 menu = number & 0x1F;
    const u32 item = (number >> 5) & 0x3F;
    const u32 sub = (number >> 11) & 0x1F;
    if (number == kMenuNull || item == 0x3F) {
        return;
    }
    if (menu == kMenuWorkbench) {
        if (item == kItemBackdrop) {
            // Intuition has turned the check mark over already.
            const u32 address = backdrop_item();
            if (address != 0) {
                Bus b(*machine_);
                const bool checked = (b.r16(address + mi_Flags) & CHECKED) != 0;
                if (b.ok()) {
                    set_backdrop(checked);
                }
            }
        } else if (item == kItemExecute) {
            ask_command();
        } else if (item == 2) {
            redraw_all();
        } else if (item == kItemUpdateAll) {
            update_all();
        } else if (item == kItemLastMessage) {
            show_requester("Workbench Request",
                           last_message_[0] != '\0' ? last_message_ : "No messages");
        } else if (item == kItemAbout) {
            show_about();
        } else if (item == kItemQuit) {
            // The task quits once the pass over its messages ends.
            quit_pending_ = confirm("Quit", "OK to quit Workbench?");
        }
    } else if (menu == kMenuWindow) {
        if (item == kItemNewDrawer) {
            ask_new_drawer(window_id);
        } else if (item == 1) {
            open_parent(window_id);
        } else if (item == 2) {
            close_drawer(window_id);
        } else if (item == kItemWindowUpdate) {
            if (DrawerWindow* w = find_window(window_id); w != nullptr) {
                update_window(*w);
            }
        } else if (item == 4) {
            select_contents(window_id);
        } else if (item == kItemWindowCleanUp) {
            clean_up(window_id);
        } else if (item == kItemWindowSnapshot && sub != kNoSub) {
            snapshot_window(window_id, sub == kSubAll);
        } else if (item == kItemWindowShow && sub != kNoSub) {
            pick_show(window_id, sub == kSubAllFiles);
        } else if (item == kItemWindowView && sub != kNoSub) {
            set_view(window_id, static_cast<u8>(sub + 1));
        } else if (item == kItemWindowToolbar) {
            const DrawerWindow* window = find_window(window_id);
            if (window != nullptr) {
                set_toolbar(window_id, window->toolbar == 0);
            }
        }
    } else if (menu == kMenuTools) {
        const u32 own = kMenus[kMenuTools].count;
        if (item == kItemResetWb) {
            if (close_for_reset()) {
                open_after_reset();
            }
        } else if (item >= own && item - own < menu_app_items_.size()) {
            const App* app = find_app(menu_app_items_[item - own], AppKind::MenuItem);
            if (app != nullptr) {
                send_app_message(*app, app_args(window_id, selected_icons(window_id)), 0, 0,
                                 event_us_);
            }
        }
    } else if (menu == kMenuIcons && item < kIconsItemCount) {
        const IconsItem pick = static_cast<IconsItem>(item);
        // A pick sent before the selection changed may name a ghosted item.
        if ((icons_items_allowed(window_id) & icons_bit(pick)) == 0) {
            return;
        }
        const std::vector<u32> selected = selected_icons(window_id);
        switch (pick) {
        case IconsItem::Open:
            open_selected(window_id);
            break;
        case IconsItem::Copy:
            copy_icons(window_id, selected);
            break;
        case IconsItem::Rename:
            rename_icons(window_id, selected);
            break;
        case IconsItem::Information:
            information_icons(window_id, selected);
            break;
        case IconsItem::Snapshot:
            snapshot_icons(window_id, selected, true);
            break;
        case IconsItem::Unsnapshot:
            snapshot_icons(window_id, selected, false);
            break;
        case IconsItem::LeaveOut:
            leave_out_icons(window_id, selected);
            break;
        case IconsItem::PutAway:
            put_away_icons(selected);
            break;
        case IconsItem::Delete:
            delete_icons(window_id, selected);
            break;
        case IconsItem::FormatDisk:
            format_disks(selected);
            break;
        case IconsItem::EmptyTrash:
            empty_trash_icons(window_id, selected);
            break;
        }
    }
}

}
