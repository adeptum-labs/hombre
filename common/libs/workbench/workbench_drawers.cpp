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

// The room between two cells of the rows All Files fills.
constexpr i32 kCellGapX = 16;
constexpr i32 kCellGapY = 12;
// The columns of icons without a place, as on 3.1: where the first begins,
// how wide each is and the room between two, how far down the first icon's
// frame stands, and the rows under a label before the next frame or the
// window's bottom.
constexpr i32 kColumnLeft = 6;
constexpr i32 kColumnWidth = 66;
constexpr i32 kColumnGapX = 12;
constexpr i32 kColumnTop = 4;
constexpr i32 kDefaultDrawerWidth = 320;
constexpr i32 kDefaultDrawerHeight = 160;
// Tall enough for the title bar, both vertical arrows and a slider.
constexpr i32 kCascadeY = 44;
constexpr i32 kCascadeStep = 20;
constexpr u32 kCascadeSlots = 7;

}

// --- drawer windows ------------------------------------------------------

void Workbench::add_dir_icon(const DrawerWindow& drawer, const char* entry, bool is_dir) {
    if (is_dir || !ends_with_ci(entry, ".info")) {
        return;
    }
    char stem[32];
    file_stem(entry, stem);
    if (stem[0] == '\0') {
        return;
    }
    if (is_volume_root(drawer.path) && same_ci(stem, "Disk")) {
        return;
    }
    char path[Dos::kMaxPath];
    if (!join_path(drawer.path, stem, path)) {
        return;
    }
    const u32 object = icon_->load_object(path);
    if (object == 0) {
        return;
    }
    // A patch that ran the read may have closed the window.
    if (find_window(drawer.id) != &drawer) {
        icon_->free_object(object);
        return;
    }
    IconEntry* icon = take_icon(drawer.id);
    if (icon == nullptr) {
        icon_->free_object(object);
        LogLine().text("workbench: icon table full").send();
        return;
    }
    Bus b(*machine_);
    icon->object = object;
    icon->owned = true;
    icon->type = static_cast<u8>(b.r8(object + do_Type));
    read_position(*icon);
    copy_text(icon->name, sizeof icon->name, stem);
    copy_text(icon->file, sizeof icon->file, stem);
    measure(*icon);
}

// The type of the icon a file without an .info gets: a drawer for a
// drawer, a tool for a loadable program, a project for anything else.
u8 Workbench::plain_type(const char* path, bool is_dir) const {
    if (is_dir) {
        return kDrawer;
    }
    u8 magic[4]{};
    if (dos_->read_head(path, magic, sizeof magic) && magic[0] == 0x00 && magic[1] == 0x00 &&
        magic[2] == 0x03 && magic[3] == 0xF3) {
        return kTool;
    }
    return kProject;
}

void Workbench::add_plain_icon(const DrawerWindow& drawer, const char* name, bool is_dir) {
    if (text_length(name) >= sizeof(IconEntry::file)) {
        return;
    }
    char path[Dos::kMaxPath];
    if (!join_path(drawer.path, name, path)) {
        return;
    }
    const u8 type = plain_type(path, is_dir);
    const u32 object = icon_->default_object(type);
    if (object == 0) {
        return;
    }
    // A patch that ran the read may have closed the window.
    if (find_window(drawer.id) != &drawer) {
        icon_->free_object(object);
        return;
    }
    IconEntry* icon = take_icon(drawer.id);
    if (icon == nullptr) {
        icon_->free_object(object);
        LogLine().text("workbench: icon table full").send();
        return;
    }
    icon->object = object;
    icon->owned = true;
    icon->plain = true;
    icon->type = type;
    copy_text(icon->name, sizeof icon->name, name);
    copy_text(icon->file, sizeof icon->file, name);
    measure(*icon);
}

// Reads with Examine what a list view shows of each icon's file. The ids
// are walked: an Examine that runs a patch may take the window or an icon
// away.
void Workbench::read_details(u32 window_id) {
    std::vector<u32> ids;
    for (const IconEntry& icon : icons_) {
        if (icon.owner == window_id) {
            ids.push_back(icon.id);
        }
    }
    for (const u32 id : ids) {
        const DrawerWindow* window = find_window(window_id);
        IconEntry* icon = find_icon(id);
        if (window == nullptr) {
            return;
        }
        if (icon == nullptr) {
            continue;
        }
        char path[Dos::kMaxPath];
        if (!icon_target_path(*window, *icon, path)) {
            continue;
        }
        const Dos::FileInfo info = dos_->file_info(path);
        window = find_window(window_id);
        icon = find_icon(id);
        if (window == nullptr || icon == nullptr) {
            continue;
        }
        icon->facts.known = true;
        icon->facts.has_file = info.kind != Dos::TargetKind::Missing;
        icon->facts.size = info.size;
        icon->facts.protection = info.protection;
        icon->facts.days = info.days;
        icon->facts.minutes = info.minutes;
        icon->facts.ticks = info.ticks;
    }
}

void Workbench::fill_drawer(DrawerWindow& drawer) {
    cancel_drag();
    free_icons(drawer.id);
    // The icon the selection named is gone with the others.
    drawer.clicks.clear();
    struct Collect {
        Workbench* self;
        const DrawerWindow* drawer;
        u32 id;
    } collect{this, &drawer, drawer.id};
    auto visit = [](void* at, const char* name, bool is_dir) {
        const Collect& c = *static_cast<const Collect*>(at);
        if (c.self->find_window(c.id) == c.drawer) {
            c.self->add_dir_icon(*c.drawer, name, is_dir);
        }
    };
    u32 error = 0;
    dos_->list_dir(drawer.path, visit, &collect, error);
    if (drawer.show_all && drawer.id != kRootWindow) {
        struct Listing {
            char name[32];
            bool is_dir;
        };
        std::vector<Listing> plain;
        struct CollectPlain {
            Workbench* self;
            const DrawerWindow* drawer;
            std::vector<Listing>* out;
        } collect_plain{this, &drawer, &plain};
        auto visit_plain = [](void* at, const char* name, bool is_dir) {
            const CollectPlain& c = *static_cast<const CollectPlain*>(at);
            if (!is_dir && ends_with_ci(name, ".info")) {
                return;
            }
            char path[Dos::kMaxPath];
            char info[Dos::kMaxPath];
            if (!join_path(c.drawer->path, name, path) || !info_path(path, info) ||
                c.self->dos_->examine(info).kind != Dos::TargetKind::Missing) {
                return;
            }
            Listing entry{};
            entry.is_dir = is_dir;
            if (text_length(name) >= sizeof entry.name) {
                return;
            }
            copy_text(entry.name, sizeof entry.name, name);
            c.out->push_back(entry);
        };
        dos_->list_dir(drawer.path, visit_plain, &collect_plain, error);
        std::sort(plain.begin(), plain.end(),
                  [](const Listing& a, const Listing& b) { return less_ci(a.name, b.name); });
        for (const Listing& entry : plain) {
            add_plain_icon(drawer, entry.name, entry.is_dir);
        }
    }
    if (workbench_list::is_list(drawer.view) && drawer.id != kRootWindow) {
        const u32 window_id = drawer.id;
        read_details(window_id);
        // A patch on an Examine may have closed the window.
        if (find_window(window_id) != &drawer) {
            return;
        }
    }
    lay_out(drawer);
    if (find_window(drawer.id) != &drawer) {
        return;
    }
    selection_changed(drawer.id);
}

void Workbench::place_icons(const DrawerWindow& drawer) {
    // The icons go down the columns. All Files, which has many, fills rows
    // across the window instead, so it scrolls downwards, in cells wide
    // enough for the names under them.
    if (!drawer.show_all) {
        place_down_columns(drawer);
        return;
    }
    const i32 label_height = label_metrics().y_size;
    i32 cell_width = 16;
    i32 cell_height = 16;
    for (const IconEntry& icon : icons_) {
        if (icon.owner != drawer.id) {
            continue;
        }
        cell_width = std::max(std::max(icon.width, label_span(icon)) + kCellGapX, cell_width);
        cell_height = icon.height + label_height + kCellGapY > cell_height
                          ? icon.height + label_height + kCellGapY
                          : cell_height;
    }
    i32 run = (drawer.inner_width - kGridMarginX) / cell_width;
    if (run < 1) {
        run = 1;
    }
    // Whether the icon at left, top would cover one with a place of its own,
    // counting the frames both icons stand in.
    const i32 frame_x = 2 * kFrameOutX;
    const i32 frame_y = 2 * kFrameOutY;
    const auto taken = [&](const IconEntry& icon, i32 left, i32 top) {
        for (const IconEntry& other : icons_) {
            if (other.owner == drawer.id && other.placed &&
                left < other.left + other.width + frame_x &&
                other.left < left + icon.width + frame_x &&
                top < other.top + other.height + label_height + frame_y &&
                other.top < top + icon.height + label_height + frame_y) {
                return true;
            }
        }
        return false;
    };
    u32 slot = 0;
    for (IconEntry& icon : icons_) {
        if (icon.owner != drawer.id || icon.placed) {
            continue;
        }
        do {
            const i32 along = static_cast<i32>(slot % static_cast<u32>(run));
            const i32 line = static_cast<i32>(slot / static_cast<u32>(run));
            icon.left = kGridMarginX + along * cell_width +
                        (cell_width - kCellGapX - icon.width) / 2;
            icon.top = kGridMarginY + line * cell_height;
            ++slot;
        } while (taken(icon, icon.left, icon.top));
    }
}

// The columns 3.1 fills: an icon takes the first gap, going down each column
// from the left, that its frame and the label under it fit in, both centred
// in the column or, when wider than it, from its left edge on.
void Workbench::place_down_columns(const DrawerWindow& drawer) {
    struct Box {
        i64 left;
        i64 top;
        i64 right;
        i64 bottom;
    };
    Bus b(*machine_);
    const i32 below = kLabelGap + label_metrics().y_size;  // image to the label's end
    // The image is what the frame and the label go by; its gadget may be
    // larger.
    const auto width_of = [](const IconArt& art, const IconEntry& icon) {
        return art.render != 0 && art.width > 0 ? art.width : icon.width;
    };
    const auto height_of = [](const IconArt& art, const IconEntry& icon) {
        return art.render != 0 && art.width > 0 ? art.height : icon.height;
    };
    const auto box_of = [&](const IconEntry& icon) {
        const IconArt art = art_of(b, icon.object, icon_);
        const i64 width = width_of(art, icon);
        const i64 span = label_span(icon);
        const i64 label = icon.left + (width - span) / 2;
        const i64 frame = i64{icon.left} - kFrameOutX;
        return Box{std::min(label, frame), i64{icon.top} - kFrameOutY,
                   std::max(label + span, frame + width + 2 * kFrameOutX),
                   i64{icon.top} + height_of(art, icon) + below};
    };
    std::vector<Box> taken;
    for (const IconEntry& icon : icons_) {
        if (icon.owner == drawer.id && icon.placed) {
            taken.push_back(box_of(icon));
        }
    }
    // The smallest cell each column had no gap for. A column only fills up,
    // so it has none for a cell at least as large either.
    struct Cell {
        i32 width;
        i32 height;
    };
    std::vector<Cell> refused;
    for (IconEntry& icon : icons_) {
        if (icon.owner != drawer.id || icon.placed) {
            continue;
        }
        const IconArt art = art_of(b, icon.object, icon_);
        const i32 frame = width_of(art, icon) + 2 * kFrameOutX;
        const Cell cell{std::max({kColumnWidth, frame, label_span(icon)}),
                        kFrameOutY + height_of(art, icon) + below};
        // The top of the first gap in a column, or -1.
        const auto gap_in = [&](i64 left) {
            i64 top = kColumnTop;
            for (;;) {
                const auto hit = std::find_if(taken.begin(), taken.end(), [&](const Box& box) {
                    return left < box.right + kColumnGapX &&
                           box.left < left + cell.width + kColumnGapX &&
                           top < box.bottom + kColumnGapY &&
                           box.top < top + cell.height + kColumnGapY;
                });
                if (hit == taken.end()) {
                    return top;
                }
                top = hit->bottom + kColumnGapY;
                if (top + cell.height + kColumnGapY > drawer.inner_height) {
                    return i64{-1};
                }
            }
        };
        i64 left = kColumnLeft;
        i64 top = -1;
        for (usize column = 0; top < 0; ++column) {
            if (column == refused.size()) {
                refused.push_back(Cell{INT32_MAX, INT32_MAX});
            }
            Cell& no = refused[column];
            left = kColumnLeft + static_cast<i64>(column) * (kColumnWidth + kColumnGapX);
            if (cell.width >= no.width && cell.height >= no.height) {
                continue;
            }
            top = gap_in(left);
            if (top < 0 && cell.width <= no.width && cell.height <= no.height) {
                no = cell;
            }
        }
        icon.left = static_cast<i32>(left) + cell.width / 2 - frame / 2 + kFrameOutX;
        icon.top = static_cast<i32>(top) + kFrameOutY;
        taken.push_back(box_of(icon));
    }
}

// The rows of a list: every icon its own row, widest text of each column,
// in the order the view asks for. Measuring and sorting touch no guest
// memory.
void Workbench::place_rows(DrawerWindow& drawer) {
    std::vector<IconEntry*> rows;
    for (IconEntry& icon : icons_) {
        if (icon.owner == drawer.id) {
            rows.push_back(&icon);
        }
    }
    workbench_list::Columns columns;
    const u32 font = icon_font();
    const auto width_of = [&](const char* text) {
        return static_cast<i32>(graphics_->text_width(
            font, reinterpret_cast<const u8*>(text), text_length(text)));
    };
    for (const IconEntry* icon : rows) {
        columns.name = std::max(columns.name, width_of(icon->name));
        char size[16]{};
        workbench_list::format_size(icon->type, icon->facts, size);
        columns.size = std::max(columns.size, width_of(size));
        if (icon->facts.has_file) {
            char protection[9]{};
            char date[16]{};
            char time[16]{};
            workbench_list::format_protection(icon->facts.protection, protection);
            workbench_list::format_stamp(icon->facts, date, time);
            columns.protection = std::max(columns.protection, width_of(protection));
            columns.date = std::max(columns.date, width_of(date));
            columns.time = std::max(columns.time, width_of(time));
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [&](const IconEntry* a, const IconEntry* b) {
        return workbench_list::row_before(drawer.view,
                                          workbench_list::RowKey{a->name, a->type, &a->facts},
                                          workbench_list::RowKey{b->name, b->type, &b->facts});
    });
    const i32 row_height = label_metrics().y_size + workbench_list::kRowGapY;
    const workbench_list::ColumnPlaces places = workbench_list::place_columns(columns);
    for (u32 i = 0; i < rows.size(); ++i) {
        IconEntry& icon = *rows[i];
        icon.left = workbench_list::kListMarginX;
        icon.top = workbench_list::kListMarginY + static_cast<i32>(i) * row_height;
        icon.width = places.width;
        icon.height = row_height;
        icon.placed = false;
    }
    drawer.columns = columns;
    drawer.row_height = row_height;
}

void Workbench::lay_out(DrawerWindow& drawer) {
    if (workbench_list::is_list(drawer.view)) {
        place_rows(drawer);
    } else {
        place_icons(drawer);
    }
}

void Workbench::open_drawer(u32 window_id, const IconEntry& icon) {
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return;
    }
    char path[Dos::kMaxPath];
    if (!icon_target_path(*window, icon, path)) {
        return;
    }
    // The window's box comes from the icon as it is saved now, so a
    // Snapshot since the icon was read counts.
    char info[Dos::kMaxPath];
    const u32 icon_id = icon.id;
    const u32 fresh = icon_path(*window, icon, info) ? icon_->load_object(info) : 0;
    // A patch run by the read may remove the icon or close the window.
    const IconEntry* live = find_icon(icon_id);
    window = find_window(window_id);
    if (live == nullptr || window == nullptr) {
        if (fresh != 0) {
            icon_->free_object(fresh);
        }
        return;
    }
    open_drawer_window(path, live->name, fresh != 0 ? fresh : live->object, nullptr,
                       window->show_all, window->view);
    if (fresh != 0) {
        icon_->free_object(fresh);
    }
}

// The drawer a disk or drawer icon stands for: "Name:" for a volume on
// the root window, the drawer's path for anything else, a disk-typed icon
// inside a drawer included.
bool Workbench::icon_target_path(const DrawerWindow& window, const IconEntry& icon,
                                 char (&out)[Dos::kMaxPath]) const {
    if (window.id == kRootWindow && icon.type == kDisk) {
        return volume_root(icon, out);
    }
    return join_path(drawer_of(window, icon), icon.file, out);
}

// The path of the icon's .info without the suffix: "Name:Disk" for a disk.
bool Workbench::icon_path(const DrawerWindow& window, const IconEntry& icon,
                          char (&out)[Dos::kMaxPath]) const {
    if (window.id == kRootWindow && icon.type == kDisk) {
        char volume[Dos::kMaxPath];
        return icon_target_path(window, icon, volume) && join_path(volume, "Disk", out);
    }
    return join_path(drawer_of(window, icon), icon.file, out);
}

void Workbench::open_drawer_window(const char* path, const char* name, u32 object,
                                   const DrawerBox* box, bool inherit_all, u8 inherit_view,
                                   bool inherit_toolbar) {
    const DrawerWindow* existing = windows_.find_if([&](const DrawerWindow& w) {
        return w.id != kRootWindow && same_ci(w.path, path);
    });
    if (existing != nullptr) {
        intuition_->window_to_front(existing->window);
        return;
    }
    if (!windows_.reserve()) {
        LogLine().text("workbench: no window left for ").text(name).send();
        return;
    }
    Bus b(*machine_);
    i32 left = -1;
    i32 top = -1;
    i32 width = 0;
    i32 height = 0;
    i32 scroll_x = 0;
    i32 scroll_y = 0;
    bool show_all = inherit_all;
    u8 view = inherit_view;
    bool toolbar_on = inherit_toolbar;
    if (box != nullptr) {
        left = box->left;
        top = box->top;
        width = box->width;
        height = box->height;
    } else {
        const u32 drawer_data = object != 0 ? b.r32(object + do_DrawerData) : 0;
        if (drawer_data != 0) {
            left = static_cast<i16>(b.r16(drawer_data + ndk::nw_LeftEdge));
            top = static_cast<i16>(b.r16(drawer_data + ndk::nw_TopEdge));
            width = static_cast<i16>(b.r16(drawer_data + ndk::nw_Width));
            height = static_cast<i16>(b.r16(drawer_data + ndk::nw_Height));
            scroll_x = static_cast<i32>(b.r32(drawer_data + dd_CurrentX));
            scroll_y = static_cast<i32>(b.r32(drawer_data + dd_CurrentY));
            // Only a revision 1 icon keeps the DrawerData flags.
            const u32 user_data = b.r32(object + do_Gadget + ndk::gg_UserData);
            if ((user_data & 0xFF) == 1) {
                const u32 flags = b.r32(drawer_data + dd_Flags);
                if (flags == DDFLAGS_SHOWALL) {
                    show_all = true;
                } else if (flags == DDFLAGS_SHOWICONS) {
                    show_all = false;
                }
                view = workbench_list::view_or(b.r16(drawer_data + dd_ViewModes),
                                               inherit_view);
            }
        }
    }
    // Only the drawer's icon says whether it has a toolbar; the window it
    // opens from does not pass its own on.
    if (object != 0) {
        toolbar_on = icon_has_tool_type(b, object, "TOOLBAR");
    }
    if (width <= 0) {
        width = kDefaultDrawerWidth;
    }
    if (height <= 0) {
        height = kDefaultDrawerHeight;
    }
    // A window with a toolbar needs its buttons' room; without, it needs
    // the room it always did.
    width = std::max(width, toolbar_on ? workbench_list::kToolbarMinWidth
                                       : static_cast<i32>(kMinDrawerWidth));
    height = std::max(height, toolbar_on ? static_cast<i32>(kMinDrawerHeight +
                                                            workbench_list::kToolbarRows)
                                         : static_cast<i32>(kMinDrawerHeight));
    // A box at the screen's corner is the place of an icon that was never
    // snapshot, as a default drawer icon's is: such a window cascades as
    // one without a box does.
    if (box == nullptr && left == 0 && top == 0) {
        left = -1;
        top = -1;
    }
    // Each drawer without a box of its own opens a step below and to the
    // right of the one before, and the steps start over after kCascadeSlots.
    const i32 cascade = static_cast<i32>((windows_.size() - 1) % kCascadeSlots);
    if (left < 0) {
        left = kCascadeX + kCascadeStep * cascade;
    }
    if (top < 0) {
        top = kCascadeY + kCascadeStep * cascade;
    }
    // No drawer opens over the screen's title bar.
    const i32 bar_height = static_cast<i32>(b.r8(screen_ + ndk::sc_BarHeight));
    if (top < bar_height) {
        top = bar_height;
    }
    const u32 new_window =
        exec_->alloc_mem(ndk::NewWindow_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 title_bytes = text_length(name) + 1;
    const u32 title = exec_->alloc_mem(title_bytes, ndk::MEMF_PUBLIC);
    const u32 gadgets = make_scroll_gadgets();
    if (new_window == 0 || title == 0 || gadgets == 0) {
        if (new_window != 0) {
            exec_->free_mem(new_window, ndk::NewWindow_SIZEOF);
        }
        if (title != 0) {
            exec_->free_mem(title, title_bytes);
        }
        if (gadgets != 0) {
            exec_->free_mem(gadgets, kScrollBlockBytes);
        }
        LogLine().text("workbench: no memory for ").text(name).send();
        return;
    }
    // The vertical slider starts below the toolbar's strip.
    if (toolbar_on) {
        b.w16(gadgets + ndk::gg_TopEdge,
              b.r16(gadgets + ndk::gg_TopEdge) +
                  static_cast<u32>(workbench_list::kToolbarRows));
        b.w16(gadgets + ndk::gg_Height,
              static_cast<u32>(static_cast<i16>(b.r16(gadgets + ndk::gg_Height)) -
                               static_cast<i16>(workbench_list::kToolbarRows)));
    }
    for (u32 i = 0; i < title_bytes; ++i) {
        b.w8(title + i, static_cast<u8>(name[i]));
    }
    b.w16(new_window + ndk::nw_LeftEdge, static_cast<u32>(left));
    b.w16(new_window + ndk::nw_TopEdge, static_cast<u32>(top));
    b.w16(new_window + ndk::nw_Width, static_cast<u32>(width));
    b.w16(new_window + ndk::nw_Height, static_cast<u32>(height));
    b.w8(new_window + ndk::nw_DetailPen, 0);
    b.w8(new_window + ndk::nw_BlockPen, 1);
    b.w32(new_window + ndk::nw_FirstGadget, gadgets);
    b.w32(new_window + ndk::nw_Flags,
          ndk::WFLG_DRAGBAR | ndk::WFLG_DEPTHGADGET | ndk::WFLG_CLOSEGADGET |
              ndk::WFLG_SIZEGADGET | ndk::WFLG_SIZEBRIGHT | ndk::WFLG_SIZEBBOTTOM |
              ndk::WFLG_ACTIVATE | ndk::WFLG_WBENCHWINDOW);
    b.w32(new_window + ndk::nw_Title, title);
    b.w32(new_window + ndk::nw_Screen, screen_);
    b.w16(new_window + ndk::nw_Type, ndk::CUSTOMSCREEN);
    // The size gadget takes the drawer from a few icons' room up to the
    // whole screen.
    b.w16(new_window + ndk::nw_MinWidth,
          toolbar_on ? workbench_list::kToolbarMinWidth : kMinDrawerWidth);
    b.w16(new_window + ndk::nw_MinHeight,
          toolbar_on ? kMinDrawerHeight + static_cast<u32>(workbench_list::kToolbarRows)
                     : kMinDrawerHeight);
    b.w16(new_window + ndk::nw_MaxWidth, 0xFFFF);
    b.w16(new_window + ndk::nw_MaxHeight, 0xFFFF);
    // A volume window shows how full its disk is; the gauge joins the
    // gadget list before the window opens, for the border it needs.
    u32 gauge = 0;
    if (is_volume_root(path)) {
        const i32 gauge_top =
            (toolbar_on ? workbench_list::toolbar_border_top(bar_height) : bar_height + 1) +
            kGaugeInset;
        gauge = make_volume_gauge(
            gadgets, gauge_top, height - gauge_top - static_cast<i32>(chrome::kSizeBorderBottom));
    }
    // A window with a toolbar gets its images and its gadgets after the
    // gauge.
    u32 toolbar = 0;
    if (toolbar_on) {
        const bool toolbar_ready = toolbar_images_ != 0 || build_toolbar_images();
        if (toolbar_ready) {
            paint_toolbar_images();
        }
        toolbar = toolbar_ready ? make_toolbar(!is_volume_root(path), view, bar_height) : 0;
        if (toolbar == 0) {
            if (gauge != 0) {
                exec_->free_mem(gauge, ndk::Gadget_SIZEOF);
            }
            exec_->free_mem(new_window, ndk::NewWindow_SIZEOF);
            exec_->free_mem(title, title_bytes);
            exec_->free_mem(gadgets, kScrollBlockBytes);
            LogLine().text("workbench: no memory for ").text(name).send();
            return;
        }
        u32 last = gadgets;
        while (b.r32(last + ndk::gg_NextGadget) != 0) {
            last = b.r32(last + ndk::gg_NextGadget);
        }
        b.w32(last + ndk::gg_NextGadget, toolbar);
    }

    // The gauge's face is the border's, which follows the window's state.
    const u32 idcmp = ndk::IDCMP_CLOSEWINDOW | ndk::IDCMP_MOUSEBUTTONS | ndk::IDCMP_MOUSEMOVE |
                      ndk::IDCMP_NEWSIZE | ndk::IDCMP_GADGETDOWN | ndk::IDCMP_GADGETUP |
                      kIdcmpMenuPick | kIdcmpRefreshWindow | ndk::IDCMP_ACTIVEWINDOW |
                      (gauge != 0 ? ndk::IDCMP_INACTIVEWINDOW : 0u);
    // The window keeps a copy of its title, so the one built here goes
    // back with the NewWindow.
    const u32 window = b.ok() ? open_window_on_port(new_window, idcmp, name) : 0;
    exec_->free_mem(new_window, ndk::NewWindow_SIZEOF);
    exec_->free_mem(title, title_bytes);
    if (window == 0) {
        if (gauge != 0) {
            exec_->free_mem(gauge, ndk::Gadget_SIZEOF);
        }
        if (toolbar != 0) {
            exec_->free_mem(toolbar, kToolbarBlockBytes);
        }
        exec_->free_mem(gadgets, kScrollBlockBytes);
        LogLine().text("workbench: could not open ").text(name).send();
        return;
    }
    DrawerWindow& drawer = attach_window(++open_count_, window, name, path, gadgets);
    drawer.gauge = gauge;
    drawer.toolbar = toolbar;
    intuition_->set_size_hook(window, &Workbench::window_sized, this);
    // The view a snapshot kept; drawing keeps it from passing the icons'
    // end. Window coordinates are 16 bits, so none starts further back.
    constexpr i32 kFirstCoordinate = -32768;
    drawer.scroll_x = std::max(scroll_x, kFirstCoordinate);
    drawer.scroll_y = std::max(scroll_y, kFirstCoordinate);
    drawer.show_all = show_all;
    drawer.view = view;
    const u32 drawer_id = drawer.id;
    fill_drawer(drawer);
    layout_gauge(drawer);
    draw_window(drawer_id);
    // The drawer opened as the active window.
    sync_menu(drawer_id);
    LogLine().text("workbench: opened ").text(name).send();
    if (workbench_list::is_list(view)) {
        LogLine().text("workbench: ").text(name).text(" viewed by ")
            .text(workbench_list::view_word(view)).send();
    }
}

void Workbench::close_drawer(u32 window_id) {
    DrawerWindow* drawer = find_window(window_id);
    if (window_id == kRootWindow || drawer == nullptr) {
        return;
    }
    cancel_drag();
    free_icons(window_id);
    // A patch on FreeMem may have closed it already.
    drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    intuition_->close_window(drawer->window);
    // A patch run by the close may have given the record up.
    drawer = find_window(window_id);
    if (drawer != nullptr) {
        release_window(*drawer);
    }
    sync_toolbar_item();
    sync_icons_menu();
    draw_window(kRootWindow);
}

}
