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

#include "../keymap_library/keymap_library.hpp"

namespace hombre {

using namespace workbench_detail;

namespace {

// struct WBStartup and struct WBArg (workbench/startup.h).
constexpr u32 sm_Message = 0;
constexpr u32 sm_Process = 20;
constexpr u32 sm_Segment = 24;
constexpr u32 sm_NumArgs = 28;
constexpr u32 sm_ToolWindow = 32;
constexpr u32 sm_ArgList = 36;
constexpr u32 WBStartup_SIZEOF = 40;
constexpr u32 wa_Lock = 0;
constexpr u32 wa_Name = 4;
constexpr u32 WBArg_SIZEOF = 8;

bool starts_with_ci(const char* text, const char* prefix) {
    const u32 prefix_len = text_length(prefix);
    if (prefix_len > text_length(text)) {
        return false;
    }
    char head[Dos::kMaxPath];
    u32 i = 0;
    for (; i < prefix_len && i + 1 < sizeof head; ++i) {
        head[i] = text[i];
    }
    head[i] = '\0';
    return same_ci(head, prefix);
}

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

}  // namespace

// --- the click state of a window -----------------------------------------

bool Workbench::Clicks::is_selected(u32 icon) const {
    return std::find(selected_.begin(), selected_.end(), icon) != selected_.end();
}

void Workbench::Clicks::add(u32 icon) {
    if (!is_selected(icon)) {
        selected_.push_back(icon);
    }
}

void Workbench::Clicks::remove(u32 icon) {
    std::erase(selected_, icon);
    if (pending_ == icon) {
        pending_ = kNoIcon;
    }
    if (last_icon_ == icon) {
        last_icon_ = kNoIcon;
    }
}

void Workbench::Clicks::clear() {
    selected_.clear();
    pending_ = kNoIcon;
}

void Workbench::Clicks::forget() {
    pending_ = kNoIcon;
    last_icon_ = kNoIcon;
}

void Workbench::Clicks::select(u32 icon) {
    selected_.assign(1, icon);
    pending_ = kNoIcon;
    last_icon_ = kNoIcon;
}

bool Workbench::Clicks::release() {
    if (pending_ == kNoIcon) {
        return false;
    }
    const u32 icon = pending_;
    const bool remove_it = pending_remove_;
    pending_ = kNoIcon;
    if (remove_it) {
        const bool was_selected = is_selected(icon);
        remove(icon);
        return was_selected;
    }
    if (selected_.size() <= 1u) {
        return false;
    }
    selected_.assign(1, icon);
    return true;
}

Workbench::ClickAction Workbench::Clicks::click(u32 icon, bool shift, u64 now_us) {
    pending_ = kNoIcon;
    if (icon == kNoIcon) {
        last_icon_ = kNoIcon;
        if (shift || selected_.empty()) {
            return ClickAction::None;
        }
        selected_.clear();
        return ClickAction::Clear;
    }
    if (shift) {
        // A shift click is never the first of a double click.
        last_icon_ = kNoIcon;
        if (!is_selected(icon)) {
            add(icon);
            return ClickAction::Select;
        }
        // The icon goes when the button comes up, so that it can be dragged.
        pending_ = icon;
        pending_remove_ = true;
        return ClickAction::None;
    }
    const bool again = icon == last_icon_ && now_us >= last_us_ &&
                       now_us - last_us_ <= kDoubleClickUs;
    last_icon_ = icon;
    last_us_ = now_us;
    if (again) {
        // The click that opened the icon is not the first of another pair.
        last_icon_ = kNoIcon;
        selected_.assign(1, icon);
        return ClickAction::Open;
    }
    if (is_selected(icon)) {
        // The whole selection stays so that it can be dragged; a press on
        // one icon of several collapses it when the button comes up.
        if (selected_.size() > 1u) {
            pending_ = icon;
            pending_remove_ = false;
        }
        return ClickAction::None;
    }
    selected_.assign(1, icon);
    return ClickAction::Select;
}

// --- the desktop ---------------------------------------------------------

void Workbench::measure_window(DrawerWindow& w) {
    Bus b(*machine_);
    w.inner_left = b.r8(w.window + ndk::wd_BorderLeft);
    w.inner_top = b.r8(w.window + ndk::wd_BorderTop);
    const i32 width = static_cast<i16>(b.r16(w.window + ndk::wd_Width));
    const i32 height = static_cast<i16>(b.r16(w.window + ndk::wd_Height));
    const i32 right = b.r8(w.window + ndk::wd_BorderRight);
    const i32 bottom = b.r8(w.window + ndk::wd_BorderBottom);
    w.inner_width = width - w.inner_left - right;
    w.inner_height = height - w.inner_top - bottom;
    set_clip(w, inner_area(w));
}

void Workbench::set_clip(const DrawerWindow& w, const Rect& area) {
    if (w.clip == 0) {
        return;
    }
    Bus b(*machine_);
    // The Region's box and its one rectangle, which is relative to the
    // box; an empty area has no rectangle and clips everything.
    const u32 rect = w.clip + ndk::Region_SIZEOF;
    const bool empty = area.x1 < area.x0 || area.y1 < area.y0;
    b.w16(w.clip + ndk::rg_bounds, static_cast<u32>(area.x0));
    b.w16(w.clip + ndk::rg_bounds + 2, static_cast<u32>(area.y0));
    b.w16(w.clip + ndk::rg_bounds + 4, static_cast<u32>(area.x1));
    b.w16(w.clip + ndk::rg_bounds + 6, static_cast<u32>(area.y1));
    b.w32(w.clip + ndk::rg_RegionRectangle, empty ? 0 : rect);
    b.w32(rect + ndk::rr_Next, 0);
    b.w32(rect + ndk::rr_Prev, 0);
    b.w16(rect + ndk::rr_bounds, 0);
    b.w16(rect + ndk::rr_bounds + 2, 0);
    b.w16(rect + ndk::rr_bounds + 4, static_cast<u32>(area.x1 - area.x0));
    b.w16(rect + ndk::rr_bounds + 6, static_cast<u32>(area.y1 - area.y0));
}

// Gives back the window record, its clip Region, its scroll gadgets and
// its fuel gauge; the window itself is the caller's to close first.
void Workbench::release_window(DrawerWindow& w) {
    if (box_.armed && box_.window == w.id) {
        cancel_box();
    }
    if (w.clip != 0) {
        exec_->free_mem(w.clip, kClipBytes);
    }
    if (w.gauge_image != 0) {
        exec_->free_mem(w.gauge_image, w.gauge_bytes);
    }
    if (w.gauge != 0) {
        exec_->free_mem(w.gauge, ndk::Gadget_SIZEOF);
    }
    if (w.gadgets != 0) {
        exec_->free_mem(w.gadgets, kScrollBlockBytes);
    }
    windows_.remove(&w);
}

// The tags that give the NewWindow's window a zoom gadget, in a block of
// kZoomTagBytes the caller frees, or 0 when there is no memory for them. The
// window zooms to where it is, as wide as the title and the bar buttons need
// and as high as the title bar and the bottom border. Intuition holds that box
// to the drawer's smallest size, so no drawer zooms to less than that.
u32 Workbench::make_zoom_tags(u32 new_window, const char* title) {
    const u32 block = exec_->alloc_mem(kZoomTagBytes, ndk::MEMF_PUBLIC);
    if (block == 0) {
        return 0;
    }
    Bus b(*machine_);
    // The bar buttons are as large as the screen's font makes its bar.
    chrome::Metrics metrics;
    metrics.font_height =
        static_cast<i32>(b.r8(screen_ + ndk::sc_BarHeight)) - static_cast<i32>(chrome::kWBorTop);
    const u32 flags = b.r32(new_window + ndk::nw_Flags) | ndk::WFLG_HASZOOM;
    const i32 text_width = static_cast<i32>(graphics_->text_width(
        intuition_->font_of_screen(screen_), reinterpret_cast<const u8*>(title),
        text_length(title)));
    const u32 box = block + 2 * ndk::ti_SIZEOF;
    b.w32(block + ndk::ti_Tag, ndk::WA_Zoom);
    b.w32(block + ndk::ti_Data, box);
    b.w32(block + ndk::ti_SIZEOF + ndk::ti_Tag, ndk::TAG_DONE);
    b.w32(block + ndk::ti_SIZEOF + ndk::ti_Data, 0);
    b.w16(box, 0xFFFF);
    b.w16(box + 2, 0xFFFF);
    b.w16(box + 4, static_cast<u32>(chrome::title_bar_width(text_width, flags, metrics)));
    b.w16(box + 6, static_cast<u32>(metrics.border_top()) + chrome::kSizeBorderBottom);
    return block;
}

// The Workbench's windows share one message port, as the Amiga Workbench's
// do, so a desktop of many windows takes one signal bit: a window opens
// without IDCMP, adopts the port and then asks for its messages. Closing it
// takes its queued messages off the port again and leaves the port alone. A
// window opened with a zoom_title gets a zoom gadget whose other box is made
// for that title.
u32 Workbench::open_window_on_port(u32 new_window, u32 idcmp, const char* zoom_title) {
    const u32 tags = zoom_title != nullptr ? make_zoom_tags(new_window, zoom_title) : 0;
    const u32 window = intuition_->open_window(new_window, tags);
    if (tags != 0) {
        exec_->free_mem(tags, kZoomTagBytes);
    }
    if (window == 0) {
        return 0;
    }
    Bus(*machine_).w32(window + ndk::wd_UserPort, window_port_);
    // The mouse wheel scrolls a drawer: it comes as RAWKEY, without the
    // keys, which still go to the shell.
    intuition_->take_wheel(window);
    if (!intuition_->modify_idcmp(window, idcmp)) {
        intuition_->close_window(window);
        return 0;
    }
    return window;
}

// The caller has made sure there is room for it: windows_ is not full.
Workbench::DrawerWindow& Workbench::attach_window(u32 id, u32 window, const char* name,
                                                  const char* path, u32 gadgets) {
    DrawerWindow& w = *windows_.add();
    w.id = id;
    w.window = window;
    w.gadgets = gadgets;
    Bus b(*machine_);
    w.rp = b.r32(window + ndk::wd_RPort);
    w.clip = exec_->alloc_mem(kClipBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    measure_window(w);
    copy_text(w.name, sizeof w.name, name);
    copy_text(w.path, sizeof w.path, path);
    if (menu_ != 0) {
        // The screen may have taken another font since the strip was made.
        gadtools_->layout_menus(menu_);
        intuition_->set_menu_strip(window, menu_);
    }
    return w;
}

// The root window as backdrop_ asks for it: a borderless backdrop under
// the screen's bar, or an ordinary window of the same size that can be
// dragged, sized and put behind the drawers, but not closed.
void Workbench::open_root() {
    if (!windows_.reserve()) {
        LogLine().text("workbench: no window left for the backdrop").send();
        return;
    }
    Bus b(*machine_);
    const u32 bar_height = b.r8(screen_ + ndk::sc_BarHeight);
    const u32 new_window =
        exec_->alloc_mem(ndk::NewWindow_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 title = exec_->alloc_mem(sizeof kBackdropName, ndk::MEMF_PUBLIC);
    if (new_window == 0 || title == 0) {
        if (new_window != 0) {
            exec_->free_mem(new_window, ndk::NewWindow_SIZEOF);
        }
        if (title != 0) {
            exec_->free_mem(title, sizeof kBackdropName);
        }
        LogLine().text("workbench: no memory for the backdrop").send();
        return;
    }
    for (u32 i = 0; i < sizeof kBackdropName; ++i) {
        b.w8(title + i, static_cast<u8>(kBackdropName[i]));
    }
    b.w16(new_window + ndk::nw_LeftEdge, 0);
    b.w16(new_window + ndk::nw_TopEdge, bar_height);
    b.w16(new_window + ndk::nw_Width, 0);
    b.w16(new_window + ndk::nw_Height, 0);
    const u32 gadgets = backdrop_ ? 0 : make_scroll_gadgets();
    u32 idcmp;
    if (backdrop_) {
        idcmp = ndk::IDCMP_MOUSEBUTTONS | ndk::IDCMP_MOUSEMOVE | kIdcmpMenuPick |
                kIdcmpRefreshWindow | ndk::IDCMP_ACTIVEWINDOW;
        b.w32(new_window + ndk::nw_Flags, ndk::WFLG_BACKDROP | ndk::WFLG_BORDERLESS |
                                               ndk::WFLG_WBENCHWINDOW);
    } else {
        b.w8(new_window + ndk::nw_DetailPen, 0);
        b.w8(new_window + ndk::nw_BlockPen, 1);
        idcmp = ndk::IDCMP_MOUSEBUTTONS | ndk::IDCMP_MOUSEMOVE | ndk::IDCMP_NEWSIZE |
                ndk::IDCMP_GADGETDOWN | ndk::IDCMP_GADGETUP | kIdcmpMenuPick |
                kIdcmpRefreshWindow | ndk::IDCMP_ACTIVEWINDOW;
        b.w32(new_window + ndk::nw_FirstGadget, gadgets);
        b.w32(new_window + ndk::nw_Flags,
              ndk::WFLG_DRAGBAR | ndk::WFLG_DEPTHGADGET | ndk::WFLG_SIZEGADGET |
                  ndk::WFLG_SIZEBRIGHT | ndk::WFLG_SIZEBBOTTOM | ndk::WFLG_ACTIVATE |
                  ndk::WFLG_WBENCHWINDOW);
        b.w16(new_window + ndk::nw_MinWidth, kMinDrawerWidth);
        b.w16(new_window + ndk::nw_MinHeight, kMinDrawerHeight);
        b.w16(new_window + ndk::nw_MaxWidth, 0xFFFF);
        b.w16(new_window + ndk::nw_MaxHeight, 0xFFFF);
    }
    b.w32(new_window + ndk::nw_Title, title);
    b.w32(new_window + ndk::nw_Screen, screen_);
    b.w16(new_window + ndk::nw_Type, ndk::CUSTOMSCREEN);
    const u32 window =
        b.ok() ? open_window_on_port(new_window, idcmp, backdrop_ ? nullptr : kBackdropName) : 0;
    exec_->free_mem(new_window, ndk::NewWindow_SIZEOF);
    exec_->free_mem(title, sizeof kBackdropName);
    if (window == 0) {
        if (gadgets != 0) {
            exec_->free_mem(gadgets, kScrollBlockBytes);
        }
        LogLine().text("workbench: could not open the root window").send();
        return;
    }
    attach_window(kRootWindow, window, kBackdropName, "", gadgets);
    if (gadgets != 0) {
        intuition_->set_size_hook(window, &Workbench::window_sized, this);
    }
}

// The right-hand column of the root window, top to bottom, then the next
// column to the left once one is full.
void Workbench::place_root_icon(const DrawerWindow& root, IconEntry& icon) {
    const Graphics::FontMetrics metrics = label_metrics();
    const i32 label_width = static_cast<i32>(kDiskLabelChars) * metrics.x_size;
    // The column's icons are centred on one line, far enough in for a
    // label of kDiskLabelChars characters to stay on the screen.
    const i32 centre = root.inner_width - kDiskMargin - label_width / 2;
    i32 left = centre - icon.width / 2;
    i32 top = volume_top_ == 0 ? kVolumeTop : volume_top_;
    if (top + icon.height + metrics.y_size > root.inner_height) {
        left -= label_width + kIconGapX;
        top = kVolumeTop;
    }
    icon.left = left < 0 ? 0 : left;
    icon.top = top;
    volume_top_ = top + icon.height + metrics.y_size + kIconGapY;
}

// Icons with a place of their own keep it, moved inside the window when
// it no longer reaches there; the others go down the right-hand column.
void Workbench::place_root_icons(const DrawerWindow& root) {
    volume_top_ = 0;
    const Graphics::FontMetrics metrics = label_metrics();
    for (IconEntry& icon : icons_) {
        if (icon.owner != kRootWindow) {
            continue;
        }
        if (!icon.placed) {
            place_root_icon(root, icon);
            continue;
        }
        const i32 max_left = root.inner_width - icon.width;
        const i32 max_top = root.inner_height - icon.height - metrics.y_size;
        icon.left = icon.left > max_left ? max_left : icon.left;
        icon.top = icon.top > max_top ? max_top : icon.top;
        icon.left = icon.left < 0 ? 0 : icon.left;
        icon.top = icon.top < 0 ? 0 : icon.top;
    }
}

// The place the icon's DiskObject keeps, if it keeps one.
void Workbench::read_position(IconEntry& icon) {
    icon.placed = false;
    if (icon.object == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 x = b.r32(icon.object + do_CurrentX);
    const u32 y = b.r32(icon.object + do_CurrentY);
    if (b.ok() && x != kNoIconPosition && y != kNoIconPosition) {
        icon.left = static_cast<i32>(x);
        icon.top = static_cast<i32>(y);
        icon.placed = true;
    }
}

void Workbench::set_backdrop(bool on) {
    DrawerWindow* old_root = find_window(kRootWindow);
    if (!desktop_open_ || old_root == nullptr || on == backdrop_) {
        return;
    }
    cancel_drag();
    // The icons stay, so the selection does.
    const Clicks selection = old_root->clicks;
    const u32 old_window = old_root->window;
    intuition_->clear_menu_strip(old_window);
    intuition_->close_window(old_window);
    // A patch run by the close may have given the record up.
    old_root = find_window(kRootWindow);
    if (old_root != nullptr && old_root->window == old_window) {
        release_window(*old_root);
    }
    backdrop_ = on;
    open_root();
    DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        // The old kind of window comes back rather than none at all.
        backdrop_ = !on;
        open_root();
        root = find_window(kRootWindow);
        if (root == nullptr) {
            return;
        }
    }
    root->clicks = selection;
    place_root_icons(*root);
    draw_window(kRootWindow);
    refresh_title();
    const u32 item = backdrop_item();
    if (item != 0) {
        Bus b(*machine_);
        const u16 flags = static_cast<u16>(b.r16(item + mi_Flags));
        b.w16(item + mi_Flags, backdrop_ ? flags | CHECKED : flags & ~CHECKED);
    }
    // A root window that took the activation shows only icons.
    root = find_window(kRootWindow);
    if (root != nullptr && intuition_->active_window() == root->window) {
        set_show_marks(false);
    }
    LogLine().text("workbench: backdrop ").text(backdrop_ ? "on" : "off").send();
}

void Workbench::measure(IconEntry& icon) {
    if (icon.object == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 gadget = icon.object + do_Gadget;
    icon.width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    icon.height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    if (icon.width < 8) {
        icon.width = 8;
    }
    if (icon.height < 8) {
        icon.height = 8;
    }
    const u32 stack = b.r32(icon.object + do_StackSize);
    icon.stack_size = stack < kMinStack ? kMinStack : stack;
    icon.tool_window = b.r32(icon.object + do_ToolWindow);
}

Workbench::DrawerWindow* Workbench::find_window(u32 id) {
    return windows_.find_if([&](const DrawerWindow& w) { return w.id == id; });
}

const Workbench::DrawerWindow* Workbench::find_window(u32 id) const {
    return windows_.find_if([&](const DrawerWindow& w) { return w.id == id; });
}

Workbench::IconEntry* Workbench::find_icon(u32 id) {
    return icons_.find_if([&](const IconEntry& icon) { return icon.id == id; });
}

const Workbench::IconEntry* Workbench::find_icon(u32 id) const {
    return icons_.find_if([&](const IconEntry& icon) { return icon.id == id; });
}

Workbench::IconEntry* Workbench::take_icon(u32 owner) {
    IconEntry* icon = icons_.add();
    if (icon != nullptr) {
        icon->id = ++last_icon_id_;
        icon->owner = owner;
    }
    return icon;
}

void Workbench::free_icons(u32 owner) {
    // A patch on FreeDiskObject may remove icons itself, so the ids are
    // walked and each icon looked up again.
    std::vector<u32> doomed;
    for (const IconEntry& icon : icons_) {
        if (icon.owner == owner) {
            doomed.push_back(icon.id);
        }
    }
    for (const u32 id : doomed) {
        IconEntry* icon = find_icon(id);
        if (icon == nullptr) {
            continue;
        }
        const bool owned = icon->owned && icon->object != 0;
        const u32 object = icon->object;
        if (owned) {
            icon_->free_object(object);
        }
        std::erase_if(left_out_, [&](const LeftOut& out) { return out.icon == id; });
        if (icon->id == id) {
            icons_.remove(icon);
        }
    }
}

void Workbench::add_volume(const char* label, const char* icon_path, u8 drive) {
    const DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        return;
    }
    IconEntry* icon = take_icon(kRootWindow);
    if (icon == nullptr) {
        LogLine().text("workbench: icon table full").send();
        return;
    }
    // A patch run by a read may remove the icon or close the root window:
    // the records are looked up again before they are used.
    const u32 icon_id = icon->id;
    icon->type = kDisk;
    icon->not_dos = drive != kNoDrive && dos_->not_dos_disk(drive);
    u32 object = icon_path != nullptr ? icon_->load_object(icon_path) : 0;
    icon = find_icon(icon_id);
    if (icon == nullptr) {
        if (object != 0) {
            icon_->free_object(object);
        }
        return;
    }
    if (object == 0) {
        object = drive == kNoDrive ? icon_->ram_disk_object() : icon_->default_object(kDisk);
        icon = find_icon(icon_id);
        if (icon == nullptr) {
            if (object != 0) {
                icon_->free_object(object);
            }
            return;
        }
    }
    icon->object = object;
    icon->owned = object != 0;
    copy_text(icon->name, sizeof icon->name, label);
    copy_text(icon->file, sizeof icon->file, "Disk");
    icon->drive = drive;
    measure(*icon);
    read_position(*icon);
    root = find_window(kRootWindow);
    if (root == nullptr) {
        return;
    }
    if (!icon->placed) {
        place_root_icon(*root, *icon);
    }
    LogLine().text("workbench: volume ").text(label).send();
    char volume[Dos::kMaxPath];
    if (volume_root(*icon, volume)) {
        add_left_outs(volume);
    }
}

// A disk in every drive that holds one, the floppy drives first, then the
// hard disk partitions, then the Ram Disk.
void Workbench::add_volume_icons() {
    for (u32 n = 0; n < dos_->drive_count(); ++n) {
        add_drive_volume(n);
    }
    add_volume(kRamDiskName, "RAM:Disk", kNoDrive);
}

// The label of the icon the drive's disk has: its volume's name, or
// "<device>:NDOS" for a disk without a volume. False for an empty drive.
bool Workbench::disk_label(u32 drive, char (&out)[sizeof(IconEntry::name)]) const {
    if (dos_->has_disk(drive)) {
        copy_text(out, sizeof out, dos_->volume_name(drive));
        return true;
    }
    if (!dos_->not_dos_disk(drive)) {
        return false;
    }
    copy_text(out, sizeof out, dos_->device_name(drive));
    const u32 length = text_length(out);
    copy_text(out + length, sizeof out - length, ":NDOS");
    return true;
}

// The icon of the disk in a drive, when the drive holds one.
void Workbench::add_drive_volume(u32 drive) {
    IconEntry probe;
    if (!disk_label(drive, probe.name)) {
        return;
    }
    if (dos_->not_dos_disk(drive)) {
        add_volume(probe.name, nullptr, static_cast<u8>(drive));
        return;
    }
    probe.type = kDisk;
    probe.drive = static_cast<u8>(drive);
    char root[Dos::kMaxPath];
    char path[Dos::kMaxPath];
    if (volume_root(probe, root) && join_path(root, "Disk", path)) {
        add_volume(probe.name, path, probe.drive);
    }
}

void Workbench::refresh_volumes() {
    DrawerWindow* root = find_window(kRootWindow);
    if (!desktop_open_ || root == nullptr) {
        return;
    }
    bool changed = false;
    for (;;) {
        IconEntry* stale = icons_.find_if([&](const IconEntry& icon) {
            char label[sizeof icon.name];
            return icon.owner == kRootWindow && icon.type == kDisk && icon.drive != kNoDrive &&
                   (!disk_label(icon.drive, label) || !same_ci(label, icon.name));
        });
        if (stale == nullptr) {
            break;
        }
        // The windows of the volume go: whatever path begins with its name,
        // or with the device of its drive.
        char by_name[Dos::kMaxPath];
        char by_device[Dos::kMaxPath];
        copy_text(by_name, sizeof by_name, stale->name);
        const u32 name_length = text_length(by_name);
        by_name[name_length] = ':';
        by_name[name_length + 1] = '\0';
        copy_text(by_device, sizeof by_device, dos_->device_name(stale->drive));
        by_device[text_length(by_device)] = ':';
        by_device[text_length(by_device) + 1] = '\0';
        for (;;) {
            const DrawerWindow* drawer = windows_.find_if([&](const DrawerWindow& w) {
                return w.id != kRootWindow &&
                       (starts_with_ci(w.path, by_name) || starts_with_ci(w.path, by_device));
            });
            if (drawer == nullptr) {
                break;
            }
            close_drawer(drawer->id);
        }
        const u32 gone = stale->id;
        for (;;) {
            const auto out = std::find_if(left_out_.begin(), left_out_.end(), [&](const LeftOut& o) {
                return starts_with_ci(o.drawer, by_name) || starts_with_ci(o.drawer, by_device);
            });
            if (out == left_out_.end()) {
                break;
            }
            remove_root_icon(out->icon);
        }
        remove_root_icon(gone);
        changed = true;
    }
    const usize before = icons_.size();
    for (u32 n = 0; n < dos_->drive_count(); ++n) {
        const bool shown = icons_.find_if([&](const IconEntry& icon) {
                               return icon.owner == kRootWindow && icon.type == kDisk &&
                                      icon.drive == n;
                           }) != nullptr;
        if (!shown) {
            add_drive_volume(n);
        }
    }
    changed = changed || icons_.size() != before;
    if (changed) {
        draw_window(kRootWindow);
    }
}

// The root of the disk an icon stands for: "Name:" by its volume's name,
// or "<device>:" of its drive when another drive holds a disk of the same
// name.
bool Workbench::volume_root(const IconEntry& icon, char (&out)[Dos::kMaxPath]) const {
    if (icon.not_dos) {
        return false;
    }
    bool shared = false;
    if (icon.drive != kNoDrive) {
        for (u32 n = 0; n < dos_->drive_count(); ++n) {
            shared = shared || (n != icon.drive && dos_->has_disk(n) &&
                                same_ci(dos_->volume_name(n), icon.name));
        }
    }
    const char* name = shared ? dos_->device_name(icon.drive) : icon.name;
    const u32 length = text_length(name);
    if (length + 2 > sizeof out) {
        return false;
    }
    copy_text(out, sizeof out, name);
    out[length] = ':';
    out[length + 1] = '\0';
    return true;
}

// --- messages ------------------------------------------------------------

void Workbench::handle_message(u32 message) {
    Bus b(*machine_);
    const u32 idcmp_class = b.r32(message + ndk::im_Class);
    const u32 code = b.r16(message + ndk::im_Code);
    const i32 mx = static_cast<i16>(b.r16(message + ndk::im_MouseX));
    const i32 my = static_cast<i16>(b.r16(message + ndk::im_MouseY));
    const u64 when = static_cast<u64>(b.r32(message + ndk::im_Seconds)) * 1000000 +
                     b.r32(message + ndk::im_Micros);
    const u32 window = b.r32(message + ndk::im_IDCMPWindow);
    const DrawerWindow* source =
        windows_.find_if([&](const DrawerWindow& w) { return w.window == window; });
    const u32 window_id = source != nullptr ? source->id : kNoWindow;
    const u16 scroll_id = scroll_gadget_id(window_id, b.r32(message + ndk::im_IAddress));
    // The message goes back before it is acted on: closing the window it
    // came from takes everything still tied to it away.
    exec_->reply_message(message);
    // A message for a window the desktop no longer has is only answered.
    if (!b.ok() || window_id == kNoWindow) {
        return;
    }
    if (idcmp_class == ndk::IDCMP_CLOSEWINDOW) {
        close_drawer(window_id);
    } else if (idcmp_class == ndk::IDCMP_NEWSIZE) {
        if (DrawerWindow* w = find_window(window_id); w != nullptr) {
            measure_window(*w);
            layout_gauge(*w);
            const i32 old_x = w->scroll_x;
            const i32 old_y = w->scroll_y;
            update_scroll(*w);
            if (w->scroll_x != old_x || w->scroll_y != old_y) {
                paint_window(*w);
            } else {
                paint_new_size(*w);
            }
        }
    } else if (idcmp_class == ndk::IDCMP_ACTIVEWINDOW ||
               idcmp_class == ndk::IDCMP_INACTIVEWINDOW) {
        // The border changed its face under the gauge; the menu's Show
        // marks follow the window that became active.
        if (DrawerWindow* w = find_window(window_id); w != nullptr) {
            layout_gauge(*w);
            if (idcmp_class == ndk::IDCMP_ACTIVEWINDOW) {
                set_show_marks(w->id != kRootWindow && w->show_all);
            }
        }
    } else if (scroll_id != 0 &&
               (idcmp_class == ndk::IDCMP_GADGETDOWN || idcmp_class == ndk::IDCMP_GADGETUP ||
                idcmp_class == ndk::IDCMP_MOUSEMOVE)) {
        scroll_message(window_id, idcmp_class, scroll_id);
    } else if (idcmp_class == ndk::IDCMP_MOUSEBUTTONS && code == ndk::SELECTDOWN) {
        const u32 qualifier = b.r16(message + ndk::im_Qualifier);
        const bool shift =
            (qualifier & (keymap_ndk::IEQUALIFIER_LSHIFT | keymap_ndk::IEQUALIFIER_RSHIFT)) != 0;
        mouse_click(window_id, mx, my, shift, when);
    } else if (idcmp_class == ndk::IDCMP_MOUSEBUTTONS && code == ndk::SELECTUP) {
        end_drag(window_id, mx, my);
    } else if (idcmp_class == ndk::IDCMP_MOUSEMOVE) {
        drag_to(window_id, mx, my);
    } else if (idcmp_class == kIdcmpMenuPick) {
        menu_pick(window_id, code);
    } else if (idcmp_class == ndk::IDCMP_RAWKEY &&
               (code == ndk::NM_WHEEL_UP || code == ndk::NM_WHEEL_DOWN)) {
        // Up and down, or across when the drawer is as tall as its icons.
        const i32 step = code == ndk::NM_WHEEL_UP ? -kWheelStep : kWheelStep;
        // The backdrop, which has no scroll gadgets, does not scroll.
        if (const DrawerWindow* w = find_window(window_id); w != nullptr && w->gadgets != 0) {
            const i32 old_y = w->scroll_y;
            scroll_by(window_id, 0, step);
            if (w->scroll_y == old_y) {
                scroll_by(window_id, step, 0);
            }
        }
    }
}

bool Workbench::pump() {
    bool more = false;
    if (reply_port_ != 0) {
        // The replies a pass takes; the rest wait for the next.
        for (u32 i = 0;; ++i) {
            if (i == kMaxRepliesPerPump) {
                more = true;
                break;
            }
            const u32 message = exec_->get_message(reply_port_);
            if (message == 0) {
                break;
            }
            tool_reply(message);
        }
    }
    reap_tools();
    if (window_port_ != 0) {
        for (u32 n = 0;; ++n) {
            if (n == kMaxMessagesPerPump) {
                more = true;
                break;
            }
            const u32 message = exec_->get_message(window_port_);
            if (message == 0) {
                break;
            }
            handle_message(message);
        }
    }
    return more;
}

u32 Workbench::wait_mask() const {
    if (machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    u32 mask = 0;
    auto add = [&](u32 port) {
        if (port == 0) {
            return;
        }
        const u32 bit = b.r8(port + ndk::mp_SigBit);
        if (b.ok() && bit < 32) {
            mask |= 1u << bit;
        }
    };
    add(reply_port_);
    add(window_port_);
    return mask;
}

void Workbench::run() {
    open_desktop();
    for (;;) {
        const bool more = pump();
        if (quit_pending_) {
            quit_pending_ = false;
            if (quit()) {
                return;
            }
        }
        const u64 now = exec_->now_us();
        if (reopen_pending_) {
            // OpenWorkBench after a reset: the windows come back.
            reopen_pending_ = false;
            open_after_reset();
        }
        if (patterns_changed_) {
            // WBPattern's Test and Use show at once.
            patterns_changed_ = false;
            refresh_patterns();
        }
        if (now >= next_volume_us_) {
            refresh_volumes();
            next_volume_us_ = now + kVolumeCheckUs;
        }
        if (now >= next_refresh_us_) {
            // WBPattern's Use, and a change of the screen's colours, take
            // effect at the next look.
            refresh_patterns();
            refresh_title();
            refresh_gauges();
            next_refresh_us_ = now + kRefreshUs;
        }
        // Until a message arrives at one of the ports, or the title is due
        // again. Messages a full pump left behind are taken at once.
        if (!more) {
            const u64 due = next_volume_us_ < next_refresh_us_ ? next_volume_us_ : next_refresh_us_;
            exec_->wait_for(wait_mask(), due > now ? due - now : 0);
        }
    }
}

void Workbench::refresh_patterns() {
    if (load_patterns()) {
        redraw_all();
    }
}

void Workbench::task_entry(void* ctx) { static_cast<Workbench*>(ctx)->run(); }

// A file written and closed: when it is the pattern prefs, the Workbench
// wakes to read them.
void Workbench::file_closed(void* ctx, const char* path) {
    Workbench& wb = *static_cast<Workbench*>(ctx);
    constexpr char kName[] = "WBPattern.prefs";
    constexpr u32 kNameLength = sizeof kName - 1;
    u32 length = 0;
    while (path[length] != '\0') {
        ++length;
    }
    if (length < kNameLength) {
        return;
    }
    for (u32 i = 0; i < kNameLength; ++i) {
        char c = path[length - kNameLength + i];
        char want = kName[i];
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        want = want >= 'A' && want <= 'Z' ? static_cast<char>(want - 'A' + 'a') : want;
        if (c != want) {
            return;
        }
    }
    wb.wake_for_patterns();
}

// The Workbench wakes to read the pattern prefs again.
void Workbench::wake_for_patterns() {
    patterns_changed_ = true;
    Bus b(*machine_);
    const u32 bit = reply_port_ != 0 ? b.r8(reply_port_ + ndk::mp_SigBit) : 32;
    if (b.ok() && bit < 32 && process_ != 0) {
        exec_->signal_task(process_, 1u << bit);
    }
}

u32 Workbench::icon_font() const {
    if (icon_font_ == 0 || machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    return b.r32(icon_font_ + fc_TextFont);
}

u32 Workbench::system_font() const {
    if (system_font_config_ == 0 || machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    return b.r32(system_font_config_ + fc_TextFont);
}

// WBConfig: IPrefs passes the desktop's and the windows' backdrop, kinds 1
// and 2, as it applies WBPattern's prefs. The Workbench reads those prefs
// itself, so a backdrop only wakes it. Kinds 3 and 4 are the icon text font
// and the system font: the struct is kept for the Workbench to draw with
// and the one it replaces goes back, IPrefs closing its font. Every other
// kind is taken and left.
u32 Workbench::wb_config(u32 kind, u32 data) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::WBConfig)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kWBConfig, base_, args_of<kWBConfig>(kind, data));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return wb_config_body(kind, data);
}

// body of: WBConfig wb_config
u32 Workbench::wb_config_body(u32 kind, u32 data) {
    if (kind == 1 || kind == 2) {
        wake_for_patterns();
        return 0;
    }
    if (kind != 3 && kind != 4) {
        return 0;
    }
    u32& config = kind == 3 ? icon_font_ : system_font_config_;
    const u32 previous = config;
    if (data == previous) {
        return previous;
    }
    config = data;
    if (kind == 3) {
        relayout_labels();
    }
    return previous;
}

// --- starting programs ---------------------------------------------------

u32 Workbench::build_startup(u32 process, u32 seglist, const StartupArg* args, u32 nargs,
                             const char* tool_window, u32* locks, u32& lock_count, u32& bytes) {
    bytes = 0;
    lock_count = 0;
    if (machine_ == nullptr || process == 0 || args == nullptr || locks == nullptr ||
        nargs == 0 || nargs > 2) {
        return 0;
    }
    u32 name_bytes = 0;
    for (u32 i = 0; i < nargs; ++i) {
        name_bytes += text_length(args[i].name) + 1;
    }
    const u32 window_bytes =
        tool_window != nullptr && tool_window[0] != '\0' ? text_length(tool_window) + 1 : 0;
    const u32 total = WBStartup_SIZEOF + nargs * WBArg_SIZEOF + name_bytes + window_bytes;
    const u32 message = exec_->alloc_mem(total, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (message == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 args_at = message + WBStartup_SIZEOF;
    u32 name_at = args_at + nargs * WBArg_SIZEOF;
    u32 locked = 0;
    auto unlock_all = [&]() {
        for (u32 i = 0; i < locked; ++i) {
            dos_->unlock_path(locks[i]);
        }
        locked = 0;
        exec_->free_mem(message, total);
    };
    for (u32 i = 0; i < nargs; ++i) {
        const u32 lock = dos_->lock_path(args[i].drawer);
        if (lock == 0) {
            unlock_all();
            return 0;
        }
        locks[locked++] = lock;
        const u32 length = text_length(args[i].name);
        for (u32 k = 0; k <= length; ++k) {
            b.w8(name_at + k, static_cast<u8>(args[i].name[k]));
        }
        b.w32(args_at + i * WBArg_SIZEOF + wa_Lock, lock);
        b.w32(args_at + i * WBArg_SIZEOF + wa_Name, name_at);
        name_at += length + 1;
    }
    u32 window_at = 0;
    if (window_bytes != 0) {
        window_at = name_at;
        for (u32 i = 0; i < window_bytes; ++i) {
            b.w8(window_at + i, static_cast<u8>(tool_window[i]));
        }
    }
    b.w32(message + sm_Message + ndk::mn_ReplyPort, reply_port_);
    b.w16(message + sm_Message + ndk::mn_Length, WBStartup_SIZEOF);
    b.w32(message + sm_Process, process + ndk::pr_MsgPort);
    b.w32(message + sm_Segment, seglist);
    b.w32(message + sm_NumArgs, nargs);
    b.w32(message + sm_ToolWindow, window_at);
    b.w32(message + sm_ArgList, args_at);
    if (!b.ok()) {
        unlock_all();
        return 0;
    }
    lock_count = locked;
    bytes = total;
    return message;
}

bool Workbench::start_program(const char* name, u32 seglist, const char* current_dir,
                              const StartupArg* args, u32 nargs, const char* tool_window,
                              u32 stack_size) {
    if (!tools_.reserve()) {
        LogLine().text("workbench: no memory for another program").send();
        dos_->unload_seg(seglist);
        return false;
    }
    const u32 current_lock = dos_->lock_path(current_dir);
    if (current_lock == 0) {
        LogLine().text("workbench: cannot lock ").text(current_dir).send();
        dos_->unload_seg(seglist);
        return false;
    }
    u32 process = 0;
    if (!dos_->create_program_process(name, seglist, stack_size, current_lock, process)) {
        dos_->unlock_path(current_lock);
        dos_->unload_seg(seglist);
        LogLine().text("workbench: cannot make a process for ").text(name).send();
        return false;
    }
    u32 locks[2]{};
    u32 lock_count = 0;
    u32 message_bytes = 0;
    const u32 message =
        build_startup(process, seglist, args, nargs, tool_window, locks, lock_count, message_bytes);
    // The process is scheduled first, so the message's signal reaches a
    // task exec knows; it cannot run before this call is over, and by then
    // the message is on its port.
    machine_->cpu.d[0] = 0;
    machine_->cpu.a[0] = 0;
    const u32 port = process + ndk::pr_MsgPort;
    if (message == 0 || exec_->spawn(process, (seglist << 2) + 4, 0, true) == 0) {
        for (u32 i = 0; i < lock_count; ++i) {
            dos_->unlock_path(locks[i]);
        }
        if (message != 0) {
            exec_->free_mem(message, message_bytes);
        }
        dos_->end_process(process);
        dos_->unload_seg(seglist);
        LogLine().text("workbench: cannot start ").text(name).send();
        return false;
    }
    // The tool is a program of its own, whatever task started it.
    exec_->begin_program(process, seglist, true);
    if (!exec_->post_message(port, message)) {
        LogLine().text("workbench: no startup message for ").text(name).send();
    }
    RunningTool& record = *tools_.add();
    record.message = message;
    record.message_bytes = message_bytes;
    record.process = process;
    record.seglist = seglist;
    for (u32 i = 0; i < lock_count; ++i) {
        record.locks[i] = locks[i];
    }
    record.lock_count = lock_count;
    copy_text(record.name, sizeof record.name, name);
    LogLine().text("workbench: started ").text(name).send();
    return true;
}

bool Workbench::start_tool(const IconEntry& icon, const char* drawer) {
    char path[Dos::kMaxPath];
    if (!join_path(drawer, icon.file, path)) {
        LogLine().text("workbench: cannot start ").text(icon.file).send();
        return false;
    }
    const u32 seglist = dos_->load_seg(path);
    if (seglist == 0) {
        LogLine().text("workbench: cannot load ").text(path).send();
        return false;
    }
    char window_title[kMaxWindowTitle];
    window_title[0] = '\0';
    if (icon.tool_window != 0) {
        Bus b(*machine_);
        if (!b.string(icon.tool_window, window_title, sizeof window_title)) {
            window_title[0] = '\0';
        }
    }
    const StartupArg args[1] = {{drawer, icon.file}};
    return start_program(icon.file, seglist, drawer, args, 1, window_title, icon.stack_size);
}

bool Workbench::split_tool(const char* reference, const char* drawer,
                           char (&dir)[Dos::kMaxPath], char (&name)[Dos::kMaxPath]) const {
    i32 slash = -1;
    i32 colon = -1;
    for (i32 i = 0; reference[i] != '\0'; ++i) {
        if (reference[i] == '/') {
            slash = i;
        } else if (reference[i] == ':') {
            colon = i;
        }
    }
    if (slash >= 0) {
        // Without a volume the path is relative to the drawer, and each
        // leading slash steps up one level: "/Installer" is the tool in the
        // drawer's parent.
        char full[Dos::kMaxPath];
        const char* rest = reference;
        if (colon >= 0) {
            copy_text(full, Dos::kMaxPath, reference);
        } else {
            copy_text(full, Dos::kMaxPath, drawer);
            while (*rest == '/') {
                u32 end = text_length(full);
                while (end > 0 && full[end - 1] != '/' && full[end - 1] != ':') {
                    --end;
                }
                if (end > 0 && full[end - 1] == '/') {
                    --end;
                }
                full[end] = '\0';
                ++rest;
            }
            char joined[Dos::kMaxPath];
            if (!join_path(full, rest, joined)) {
                return false;
            }
            copy_text(full, Dos::kMaxPath, joined);
        }
        u32 last = 0;
        for (u32 i = 0; full[i] != '\0'; ++i) {
            if (full[i] == '/' || full[i] == ':') {
                last = i;
            }
        }
        copy_text(name, Dos::kMaxPath, full + last + 1);
        full[full[last] == ':' ? last + 1 : last] = '\0';
        copy_text(dir, Dos::kMaxPath, full);
        return name[0] != '\0';
    }
    if (colon >= 0) {
        copy_text(dir, Dos::kMaxPath, reference);
        dir[static_cast<u32>(colon) + 1] = '\0';
        copy_text(name, Dos::kMaxPath, reference + colon + 1);
        return name[0] != '\0';
    }
    copy_text(name, Dos::kMaxPath, reference);
    copy_text(dir, Dos::kMaxPath, drawer);
    char probe[Dos::kMaxPath];
    if (join_path(drawer, reference, probe) &&
        dos_->examine(probe).kind != Dos::TargetKind::Missing) {
        return true;
    }
    static const char* const kToolPath[] = {"C:", "SYS:Utilities", "SYS:System", "SYS:Tools",
                                            "SYS:Tools/Commodities", "SYS:Prefs"};
    for (const char* where : kToolPath) {
        if (join_path(where, reference, probe) &&
            dos_->examine(probe).kind != Dos::TargetKind::Missing) {
            copy_text(dir, Dos::kMaxPath, where);
            return name[0] != '\0';
        }
    }
    copy_text(dir, Dos::kMaxPath, "C:");
    return name[0] != '\0';
}

bool Workbench::start_project(const IconEntry& icon, const char* drawer) {
    char reference[Dos::kMaxPath];
    reference[0] = '\0';
    Bus b(*machine_);
    const u32 tool_at = icon.object != 0 ? b.r32(icon.object + do_DefaultTool) : 0;
    if (tool_at == 0 || !b.string(tool_at, reference, sizeof reference) ||
        reference[0] == '\0') {
        LogLine().text("workbench: ").text(icon.file).text(" has no default tool").send();
        return false;
    }
    char tool_dir[Dos::kMaxPath];
    char tool_name[Dos::kMaxPath];
    if (!split_tool(reference, drawer, tool_dir, tool_name)) {
        LogLine().text("workbench: bad default tool ").text(reference).send();
        return false;
    }
    char tool_path[Dos::kMaxPath];
    if (!join_path(tool_dir, tool_name, tool_path)) {
        return false;
    }
    const u32 seglist = dos_->load_seg(tool_path);
    if (seglist == 0) {
        LogLine().text("workbench: cannot load ").text(tool_path).send();
        return false;
    }
    char window_title[kMaxWindowTitle];
    window_title[0] = '\0';
    if (icon.tool_window != 0 &&
        !b.string(icon.tool_window, window_title, sizeof window_title)) {
        window_title[0] = '\0';
    }
    const StartupArg args[2] = {{tool_dir, tool_name}, {drawer, icon.file}};
    return start_program(tool_name, seglist, drawer, args, 2, window_title, icon.stack_size);
}

bool Workbench::launch(const IconEntry& icon, const char* drawer) {
    if (icon.type == kProject) {
        return start_project(icon, drawer);
    }
    return start_tool(icon, drawer);
}

void Workbench::release_tool(RunningTool& tool) {
    dos_->unload_seg(tool.seglist);
    for (u32 i = 0; i < tool.lock_count; ++i) {
        dos_->unlock_path(tool.locks[i]);
    }
    exec_->free_mem(tool.message, tool.message_bytes);
}

bool Workbench::tool_reply(u32 message) {
    RunningTool* tool =
        tools_.find_if([&](const RunningTool& candidate) { return candidate.message == message; });
    if (tool == nullptr) {
        LogLine().text("workbench: reply to no running program").send();
        return false;
    }
    LogLine().text("workbench: ").text(tool->name).text(" ended").send();
    release_tool(*tool);
    // A patch on FreeMem may give the program back itself.
    tool = tools_.find_if(
        [&](const RunningTool& candidate) { return candidate.message == message; });
    if (tool != nullptr) {
        tools_.remove(tool);
    }
    return true;
}

void Workbench::reap_tools() {
    // The messages are walked, not the records: a patch on FreeMem may give
    // a program back itself.
    std::vector<u32> ended;
    for (const RunningTool& tool : tools_) {
        if (exec_->scheduler().find(tool.process) < 0) {
            ended.push_back(tool.message);
        }
    }
    for (const u32 message : ended) {
        RunningTool* tool = tools_.find_if(
            [&](const RunningTool& candidate) { return candidate.message == message; });
        if (tool == nullptr) {
            continue;
        }
        LogLine().text("workbench: ").text(tool->name).text(" ended without a reply").send();
        release_tool(*tool);
        tool = tools_.find_if(
            [&](const RunningTool& candidate) { return candidate.message == message; });
        if (tool != nullptr) {
            tools_.remove(tool);
        }
    }
}

void Workbench::start_wbstartup() {
    char names[kMaxDirEntries][32]{};
    struct Collect {
        char (*names)[32];
        u32 count;
    } collect{names, 0};
    auto visit = [](void* at, const char* name, bool is_dir) {
        Collect& c = *static_cast<Collect*>(at);
        if (is_dir || c.count >= kMaxDirEntries) {
            return;
        }
        copy_text(c.names[c.count++], 32, name);
    };
    u32 error = 0;
    if (!dos_->list_dir(kWbStartupDrawer, visit, &collect, error)) {
        return;
    }
    for (u32 i = 1; i < collect.count; ++i) {
        char name[32];
        copy_text(name, sizeof name, names[i]);
        u32 j = i;
        for (; j > 0 && less_ci(name, names[j - 1]); --j) {
            copy_text(names[j], 32, names[j - 1]);
        }
        copy_text(names[j], 32, name);
    }
    for (u32 i = 0; i < collect.count; ++i) {
        if (!ends_with_ci(names[i], ".info")) {
            continue;
        }
        char stem[32];
        file_stem(names[i], stem);
        char path[Dos::kMaxPath];
        if (stem[0] == '\0' || !join_path(kWbStartupDrawer, stem, path)) {
            continue;
        }
        const u32 object = icon_->load_object(path);
        if (object == 0) {
            continue;
        }
        Bus b(*machine_);
        IconEntry icon;
        icon.object = object;
        icon.owned = true;
        icon.type = static_cast<u8>(b.r8(object + do_Type));
        copy_text(icon.file, sizeof icon.file, stem);
        copy_text(icon.name, sizeof icon.name, stem);
        measure(icon);
        if (icon.type == kTool || icon.type == kProject) {
            launch(icon, kWbStartupDrawer);
        }
        icon_->free_object(object);
    }
}

// --- the desktop as a whole ---------------------------------------------

void Workbench::open_desktop() {
    if (desktop_open_ || machine_ == nullptr) {
        return;
    }
    screen_ = intuition_->default_screen();
    if (screen_ == 0) {
        LogLine().text("workbench: no screen").send();
        return;
    }
    reply_port_ = exec_->create_port();
    window_port_ = exec_->create_port();
    if (reply_port_ == 0 || window_port_ == 0) {
        LogLine().text("workbench: no message port").send();
        return;
    }
    // A desktop that quit has its menu strip still.
    if (menu_ == 0) {
        menu_ = build_menu_strip();
    }
    open_root();
    if (!has_window(kRootWindow)) {
        return;
    }
    set_show_marks(false);
    add_volume_icons();
    load_patterns();
    dos_->set_file_closed(&Workbench::file_closed, this);
    intuition_->set_workbench_hooks(
        Intuition::WorkbenchHooks{&Workbench::hook_close, &Workbench::hook_open, this});
    intuition_->set_workbench_redraw(&Workbench::hook_redraw, this);
    intuition_->set_workbench_retheme(&Workbench::hook_retheme, this);
    draw_window(kRootWindow);
    LogLine().text("workbench: root window drawn").send();
    start_wbstartup();
    desktop_open_ = true;
    refresh_title();
    next_refresh_us_ = exec_->now_us() + kRefreshUs;
}

bool Workbench::close_for_reset() {
    DrawerWindow* root = find_window(kRootWindow);
    if (!desktop_open_ || root == nullptr) {
        return false;
    }
    cancel_drag();
    remembered_.clear();
    Bus b(*machine_);
    for (const DrawerWindow& w : windows_) {
        if (w.id == kRootWindow) {
            continue;
        }
        RememberedDrawer& drawer = remembered_.emplace_back();
        copy_text(drawer.path, sizeof drawer.path, w.path);
        copy_text(drawer.name, sizeof drawer.name, w.name);
        drawer.left = static_cast<i16>(b.r16(w.window + ndk::wd_LeftEdge));
        drawer.top = static_cast<i16>(b.r16(w.window + ndk::wd_TopEdge));
        drawer.width = static_cast<i16>(b.r16(w.window + ndk::wd_Width));
        drawer.height = static_cast<i16>(b.r16(w.window + ndk::wd_Height));
        drawer.show_all = w.show_all;
    }
    while (const DrawerWindow* drawer = windows_.find_if(
               [](const DrawerWindow& w) { return w.id != kRootWindow; })) {
        close_drawer(drawer->id);
    }
    const u32 root_window = root->window;
    intuition_->clear_menu_strip(root_window);
    intuition_->close_window(root_window);
    // A patch run by the close may have given the record up.
    root = find_window(kRootWindow);
    if (root != nullptr && root->window == root_window) {
        release_window(*root);
    }
    return true;
}

bool Workbench::quit() {
    reap_tools();
    // A program that registered an application icon, window or menu item
    // would lose it.
    if (desktop_open_ && (!tools_.empty() || !apps_.empty())) {
        constexpr char kRunning[] = "Cannot quit while programs are using\nthe Workbench";
        LogLine().text("workbench: cannot quit, programs are using it").send();
        show_requester("Workbench Request", kRunning);
        return false;
    }
    if (!close_for_reset()) {
        return false;
    }
    remembered_.clear();
    free_icons(kRootWindow);
    // A picture of this screen's format goes with the screen; the next
    // desktop reads the prefs and makes the pictures again.
    drop_picture(0);
    drop_picture(1);
    pattern_screen_ = 0;
    pattern_colormap_ = 0;
    pattern_format_ = 0;
    pattern_palette_ = 0;
    dos_->set_file_closed(nullptr, nullptr);
    intuition_->set_workbench_hooks({});
    intuition_->set_workbench_redraw(nullptr, nullptr);
    intuition_->set_workbench_retheme(nullptr, nullptr);
    exec_->delete_port(reply_port_);
    exec_->delete_port(window_port_);
    reply_port_ = 0;
    window_port_ = 0;
    volume_top_ = 0;
    next_volume_us_ = 0;
    reopen_pending_ = false;
    desktop_open_ = false;
    running_ = false;
    process_ = 0;
    LogLine().text("workbench: quit").send();
    return true;
}

void Workbench::open_after_reset() {
    if (!desktop_open_ || machine_ == nullptr || has_window(kRootWindow)) {
        return;
    }
    // The screen may be another one, or another format, than the pictures
    // in hand were made for.
    load_patterns();
    open_root();
    const DrawerWindow* root = find_window(kRootWindow);
    if (root == nullptr) {
        remembered_.clear();
        return;
    }
    place_root_icons(*root);
    draw_window(kRootWindow);
    refresh_title();
    set_show_marks(false);
    for (const RememberedDrawer& drawer : remembered_) {
        const DrawerBox box{drawer.left, drawer.top, drawer.width, drawer.height};
        open_drawer_window(drawer.path, drawer.name, 0, &box, drawer.show_all);
    }
    remembered_.clear();
}

bool Workbench::hook_close(void* ctx) { return static_cast<Workbench*>(ctx)->close_for_reset(); }

void Workbench::hook_redraw(void* ctx, u32 screen) {
    Workbench& wb = *static_cast<Workbench*>(ctx);
    if (wb.screen_ == screen) {
        wb.redraw_all();
    }
}

// The cached images are made in the screen's skin; a theme change makes them
// again, and the gauges keep the colours of the borders they sit in.
void Workbench::hook_retheme(void* ctx) {
    Workbench& wb = *static_cast<Workbench*>(ctx);
    if (wb.arrows_ != 0) {
        wb.arrow_depth_ = 0;
        wb.paint_arrow_images();
    }
    for (DrawerWindow& w : wb.windows_) {
        if (w.gauge_image != 0 && w.gauge_height > 0) {
            wb.fill_gauge_image(w);
        }
    }
}

// The windows reopen in the Workbench's own task, so they belong to it and
// not to the task that called OpenWorkBench; without a task of its own they
// reopen at once. Their port is the one it made, whichever task opens them.
void Workbench::hook_open(void* ctx) {
    Workbench& wb = *static_cast<Workbench*>(ctx);
    Bus b(*wb.machine_);
    const u32 bit = wb.reply_port_ != 0 ? b.r8(wb.reply_port_ + ndk::mp_SigBit) : 32;
    if (!b.ok() || bit >= 32 || wb.process_ == 0) {
        wb.open_after_reset();
        return;
    }
    wb.reopen_pending_ = true;
    wb.exec_->signal_task(wb.process_, 1u << bit);
}

u32 Workbench::start(u32 flags, u32 path) {
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::StartWorkbench)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kStartWorkbench, base_, args_of<kStartWorkbench>(flags, path));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return start_body(flags, path);
}

// body of: StartWorkbench start
u32 Workbench::start_body(u32 flags, u32 path) {
    (void)flags;
    (void)path;
    if (running_) {
        return ndk::DOSTRUE;
    }
    if (machine_ == nullptr || dos_ == nullptr) {
        return ndk::DOSFALSE;
    }
    u32 process = 0;
    if (!dos_->create_native_process(kProcessName, kTaskStackBytes, process)) {
        LogLine().text("workbench: no process").send();
        return ndk::DOSFALSE;
    }
    if (exec_->spawn_native(process, Workbench::task_entry, this, 1, true) == 0) {
        dos_->end_process(process);
        LogLine().text("workbench: cannot start").send();
        return ndk::DOSFALSE;
    }
    running_ = true;
    process_ = process;
    LogLine().text("workbench: started").send();
    return ndk::DOSTRUE;
}

bool Workbench::update_workbench(u32 name) {
    // UpdateWorkbench names a lock and an action beside the drawer, which
    // Hombre's own callers do not have.
    const FunctionSlot& s = slots_[slot_of(workbench_lvo::UpdateWorkbench)];
    if (exec_ != nullptr && name != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kUpdateWorkbench, base_, args_of<kUpdateWorkbench>(name, 0, 0));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return update_workbench_body(name);
}

// body of: UpdateWorkbench update_workbench
bool Workbench::update_workbench_body(u32 name) {
    if (name == 0 || machine_ == nullptr) {
        return false;
    }
    char text[Dos::kMaxPath];
    Bus b(*machine_);
    if (!b.string(name, text, sizeof text)) {
        return false;
    }
    DrawerWindow* drawer = windows_.find_if([&](const DrawerWindow& w) {
        return w.id != kRootWindow && (same_ci(w.path, text) || same_ci(w.name, text));
    });
    if (drawer == nullptr) {
        return false;
    }
    update_window(*drawer);
    return true;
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

// --- the vectors ---------------------------------------------------------

namespace {

constexpr Function kFunctions[] = {
    {workbench_lvo::UpdateWorkbench, WorkbenchNatives::update_workbench, "UpdateWorkbench"},
    {workbench_lvo::QuoteWorkbench, WorkbenchNatives::quote_workbench, "QuoteWorkbench"},
    {workbench_lvo::StartWorkbench, WorkbenchNatives::start_workbench, "StartWorkbench"},
    {workbench_lvo::AddAppWindowA, WorkbenchNatives::add_app_window, "AddAppWindowA"},
    {workbench_lvo::RemoveAppWindow, WorkbenchNatives::remove_app_window, "RemoveAppWindow"},
    {workbench_lvo::AddAppIconA, WorkbenchNatives::add_app_icon, "AddAppIconA"},
    {workbench_lvo::RemoveAppIcon, WorkbenchNatives::remove_app_icon, "RemoveAppIcon"},
    {workbench_lvo::AddAppMenuItemA, WorkbenchNatives::add_app_menu_item, "AddAppMenuItemA"},
    {workbench_lvo::RemoveAppMenuItem, WorkbenchNatives::remove_app_menu_item,
     "RemoveAppMenuItem"},
    {workbench_lvo::WBConfig, WorkbenchNatives::wb_config, "WBConfig"},
    {workbench_lvo::WBInfo, WorkbenchNatives::wb_info, "WBInfo"},
};

}  // namespace

bool Workbench::init(Machine& m, Exec& exec, Dos& dos, Graphics& graphics, Intuition& intuition,
                     GadTools& gadtools, Icon& icon) {
    machine_ = &m;
    exec_ = &exec;
    dos_ = &dos;
    graphics_ = &graphics;
    intuition_ = &intuition;
    gadtools_ = &gadtools;
    icon_ = &icon;
    intuition.set_workbench_hooks(Intuition::WorkbenchHooks{nullptr, nullptr, nullptr});
    intuition.set_workbench_redraw(nullptr, nullptr);
    intuition.set_workbench_retheme(nullptr, nullptr);
    exec.add_program_keeper(&Workbench::keep_app_icons, this);
    base_ = 0;
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    const u32 id_string = exec.alloc_mem(sizeof kIdString, ndk::MEMF_PUBLIC);
    if (id_string == 0) {
        return false;
    }
    const u32 base = exec.make_native_library(kLibraryName, kHombreLibVersion, vectors_, kVectors,
                                              this, ndk::LIB_SIZE, slots_);
    if (base == 0) {
        exec.free_mem(id_string, sizeof kIdString);
        return false;
    }
    Bus b(m);
    for (u32 i = 0; i < sizeof kIdString; ++i) {
        b.w8(id_string + i, static_cast<u8>(kIdString[i]));
    }
    b.w16(base + ndk::LIB_REVISION, kHombreLibRevision);
    b.w32(base + ndk::LIB_IDSTRING, id_string);
    if (!b.ok()) {
        return false;
    }
    base_ = base;
    return true;
}

}
