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

// --- the desktop's actions ----------------------------------------------

const Workbench::IconEntry* Workbench::icon_at(u32 window_id, i32 x, i32 y) const {
    return icons_.find_if([&](const IconEntry& icon) {
        return icon.owner == window_id && x >= icon.left && x < icon.left + icon.width &&
               y >= icon.top && y < icon.top + icon.height;
    });
}

void Workbench::open_icon(u32 window_id, u32 icon_id) {
    const DrawerWindow* window = find_window(window_id);
    const IconEntry* icon = find_icon(icon_id);
    if (window == nullptr || icon == nullptr) {
        return;
    }
    const char* drawer = drawer_of(*window, *icon);
    switch (icon->type) {
    case kDisk:
    case kDrawer:
    case kGarbage:
        open_drawer(window_id, *icon);
        break;
    case kTool:
        start_tool(*icon, drawer);
        break;
    case kProject:
        start_project(*icon, drawer);
        break;
    case kAppIcon:
        if (const App* app = app_of_icon(icon_id); app != nullptr) {
            send_app_message(*app, {}, 0, 0, 0);
        }
        break;
    default:
        break;
    }
}

void Workbench::mouse_click(u32 window_id, i32 mx, i32 my, bool shift, u64 now_us) {
    DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    // A press on the toolbar strip between its buttons does nothing.
    if (window_id != kRootWindow && my < drawer->inner_top) {
        return;
    }
    cancel_drag();
    const i32 x = mx - drawer->inner_left + drawer->scroll_x;
    const i32 y = my - drawer->inner_top + drawer->scroll_y;
    const IconEntry* hit = icon_at(window_id, x, y);
    const u32 hit_id = hit != nullptr ? hit->id : kNoIcon;
    const std::vector<u32> before = drawer->clicks.selected();
    const ClickAction action = drawer->clicks.click(hit_id, shift, now_us);
    switch (action) {
    case ClickAction::Select:
    case ClickAction::Clear:
        repaint_selection(window_id, before);
        break;
    case ClickAction::Open:
        repaint_selection(window_id, before);
        open_window_ = window_id;
        open_icon_ = hit_id;
        break;
    case ClickAction::None:
        break;
    }
    if (hit == nullptr) {
        const bool inside = mx >= drawer->inner_left &&
                            mx < drawer->inner_left + drawer->inner_width &&
                            my >= drawer->inner_top &&
                            my < drawer->inner_top + drawer->inner_height;
        if (inside) {
            start_box(window_id, mx, my, x, y);
        }
        return;
    }
    if (action == ClickAction::Open) {
        return;
    }
    start_icon_drag(window_id, mx, my, x, y, *hit);
}

void Workbench::start_icon_drag(u32 window_id, i32 mx, i32 my, i32 x, i32 y,
                                const IconEntry& hit) {
    i32 origin_x = 0;
    i32 origin_y = 0;
    if (!screen_origin(window_id, origin_x, origin_y)) {
        return;
    }
    drag_ = IconDrag{};
    drag_.armed = true;
    drag_.window = window_id;
    drag_.icon = hit.id;
    drag_.grab_x = x - hit.left;
    drag_.grab_y = y - hit.top;
    drag_.start_x = origin_x + mx;
    drag_.start_y = origin_y + my;
    if (const DrawerWindow* drawer = find_window(window_id); drawer != nullptr) {
        intuition_->report_mouse(drawer->window, true);
    }
}

void Workbench::start_box(u32 window_id, i32 mx, i32 my, i32 x, i32 y) {
    DrawerWindow* drawer = find_window(window_id);
    i32 origin_x = 0;
    i32 origin_y = 0;
    if (drawer == nullptr || !screen_origin(window_id, origin_x, origin_y)) {
        return;
    }
    box_ = BoxDrag{};
    box_.armed = true;
    box_.window = window_id;
    box_.start_x = x;
    box_.start_y = y;
    box_.start_screen_x = origin_x + mx;
    box_.start_screen_y = origin_y + my;
    box_.base = drawer->clicks.selected();
    intuition_->report_mouse(drawer->window, true);
}

// The window's top-left corner on the screen; the pointer positions its
// messages carry are relative to it.
bool Workbench::screen_origin(u32 window_id, i32& x, i32& y) const {
    const DrawerWindow* w = find_window(window_id);
    if (w == nullptr) {
        return false;
    }
    Bus b(*machine_);
    x = static_cast<i16>(b.r16(w->window + ndk::wd_LeftEdge));
    y = static_cast<i16>(b.r16(w->window + ndk::wd_TopEdge));
    return b.ok();
}

void Workbench::drag_to(u32 window_id, i32 mx, i32 my) {
    if (drag_.armed && window_id == drag_.window) {
        drag_icon_to(window_id, mx, my);
    } else if (box_.armed && window_id == box_.window) {
        drag_box_to(window_id, mx, my);
    }
}

void Workbench::drag_icon_to(u32 window_id, i32 mx, i32 my) {
    DrawerWindow* drawer = find_window(window_id);
    i32 origin_x = 0;
    i32 origin_y = 0;
    if (drawer == nullptr || !screen_origin(window_id, origin_x, origin_y)) {
        return;
    }
    const i32 sx = origin_x + mx;
    const i32 sy = origin_y + my;
    if (!drag_.active) {
        const i32 dx = sx - drag_.start_x;
        const i32 dy = sy - drag_.start_y;
        if (dx <= kDragThreshold && dx >= -kDragThreshold && dy <= kDragThreshold &&
            dy >= -kDragThreshold) {
            return;
        }
        drag_.active = true;
        drag_.icons = drawer->clicks.selected();
        if (!listed(drag_.icons, drag_.icon)) {
            drag_.icons.push_back(drag_.icon);
        }
    }
    const IconEntry* anchor = find_icon(drag_.icon);
    if (anchor == nullptr) {
        return;
    }
    Bus b(*machine_);
    std::vector<Intuition::DragIcon> images;
    for (const u32 id : drag_.icons) {
        const IconEntry* icon = find_icon(id);
        if (icon == nullptr) {
            continue;
        }
        const IconArt art = art_of(b, icon->object, icon_);
        if (art.render == 0) {
            continue;
        }
        // Every image keeps the icon's place from the anchor's.
        images.push_back(Intuition::DragIcon{art.render,
                                            sx - drag_.grab_x + (icon->left - anchor->left),
                                            sy - drag_.grab_y + (icon->top - anchor->top)});
    }
    intuition_->set_drag_images(screen_, images);
}

void Workbench::drag_box_to(u32 window_id, i32 mx, i32 my) {
    DrawerWindow* drawer = find_window(window_id);
    i32 origin_x = 0;
    i32 origin_y = 0;
    if (drawer == nullptr || !screen_origin(window_id, origin_x, origin_y)) {
        return;
    }
    const i32 sx = origin_x + mx;
    const i32 sy = origin_y + my;
    if (!box_.active) {
        const i32 dx = sx - box_.start_screen_x;
        const i32 dy = sy - box_.start_screen_y;
        if (dx <= kDragThreshold && dx >= -kDragThreshold && dy <= kDragThreshold &&
            dy >= -kDragThreshold) {
            return;
        }
        box_.active = true;
    }
    const Rect area = box_rect(*drawer, mx, my);
    select_box(window_id, area);
    const i32 shift_x = origin_x + drawer->inner_left - drawer->scroll_x;
    const i32 shift_y = origin_y + drawer->inner_top - drawer->scroll_y;
    const Rect inner = inner_area(*drawer);
    const Rect shown{
        std::max(area.x0 + shift_x, origin_x + inner.x0),
        std::max(area.y0 + shift_y, origin_y + inner.y0),
        std::min(area.x1 + shift_x, origin_x + inner.x1),
        std::min(area.y1 + shift_y, origin_y + inner.y1)};
    if (shown.x1 < shown.x0 || shown.y1 < shown.y0) {
        intuition_->clear_drag_box();
    } else {
        intuition_->set_drag_box(screen_, shown);
    }
}

Rect Workbench::box_rect(const DrawerWindow& drawer, i32 mx, i32 my) const {
    const i32 right = std::max(drawer.inner_left, drawer.inner_left + drawer.inner_width - 1);
    const i32 bottom = std::max(drawer.inner_top, drawer.inner_top + drawer.inner_height - 1);
    const i32 px = std::clamp(mx, drawer.inner_left, right);
    const i32 py = std::clamp(my, drawer.inner_top, bottom);
    const i32 x = px - drawer.inner_left + drawer.scroll_x;
    const i32 y = py - drawer.inner_top + drawer.scroll_y;
    return Rect{std::min(box_.start_x, x), std::min(box_.start_y, y),
                std::max(box_.start_x, x), std::max(box_.start_y, y)};
}

void Workbench::select_box(u32 window_id, const Rect& area) {
    DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    const std::vector<u32> before = drawer->clicks.selected();
    const auto hits = [&](const IconEntry& icon) {
        return icon.owner == window_id && area.x0 < icon.left + icon.width &&
               area.x1 >= icon.left && area.y0 < icon.top + icon.height &&
               area.y1 >= icon.top;
    };
    std::vector<u32> touched;
    for (const u32 id : box_.touched) {
        const IconEntry* icon = find_icon(id);
        if (icon != nullptr && hits(*icon) && !listed(box_.base, id)) {
            touched.push_back(id);
        }
    }
    for (const IconEntry& icon : icons_) {
        if (!hits(icon) || listed(box_.base, icon.id) || listed(touched, icon.id)) {
            continue;
        }
        touched.push_back(icon.id);
    }
    box_.touched = touched;
    drawer->clicks.clear();
    for (const u32 id : box_.base) {
        // An icon removed while the box is out stays out of the selection.
        if (find_icon(id) != nullptr) {
            drawer->clicks.add(id);
        }
    }
    for (const u32 id : touched) {
        drawer->clicks.add(id);
    }
    repaint_selection(window_id, before);
}

void Workbench::end_drag(u32 window_id, i32 mx, i32 my) {
    if (open_icon_ != kNoIcon) {
        // The double click's icon opens as the button comes up, wherever
        // the pointer went meanwhile.
        const u32 window = open_window_;
        const u32 icon = open_icon_;
        open_window_ = kNoWindow;
        open_icon_ = kNoIcon;
        if (const IconEntry* entry = find_icon(icon); entry != nullptr && entry->owner == window) {
            open_icon(window, icon);
        }
        return;
    }
    if (drag_.armed && window_id == drag_.window) {
        end_icon_drag(window_id, mx, my);
        return;
    }
    if (box_.armed && window_id == box_.window) {
        end_box();
        return;
    }
    if (drag_.armed || box_.armed) {
        return;
    }
    DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    const std::vector<u32> before = drawer->clicks.selected();
    if (drawer->clicks.release()) {
        repaint_selection(window_id, before);
    }
}

void Workbench::end_icon_drag(u32 window_id, i32 mx, i32 my) {
    DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    const IconDrag ended = drag_;
    i32 origin_x = 0;
    i32 origin_y = 0;
    const bool placed = screen_origin(window_id, origin_x, origin_y);
    cancel_drag();
    if (ended.active) {
        // A drag applies nothing a release would and is no first click of a
        // double click.
        drawer->clicks.forget();
        if (placed) {
            drop(ended, origin_x + mx, origin_y + my);
        }
        return;
    }
    const std::vector<u32> before = drawer->clicks.selected();
    if (drawer->clicks.release()) {
        repaint_selection(window_id, before);
    }
}

void Workbench::end_box() {
    if (!box_.armed) {
        return;
    }
    DrawerWindow* drawer = find_window(box_.window);
    if (drawer != nullptr) {
        intuition_->report_mouse(drawer->window, false);
    }
    if (box_.active && drawer != nullptr) {
        // A box is no first click of a double click.
        drawer->clicks.forget();
    }
    intuition_->clear_drag_box();
    box_ = BoxDrag{};
}

void Workbench::cancel_drag() {
    open_window_ = kNoWindow;
    open_icon_ = kNoIcon;
    if (drag_.armed) {
        const DrawerWindow* drawer = find_window(drag_.window);
        if (drawer != nullptr) {
            intuition_->report_mouse(drawer->window, false);
        }
        intuition_->clear_drag_images();
        drag_ = IconDrag{};
    }
    cancel_box();
}

void Workbench::cancel_box() {
    if (!box_.armed) {
        return;
    }
    const DrawerWindow* drawer = find_window(box_.window);
    if (drawer != nullptr) {
        intuition_->report_mouse(drawer->window, false);
    }
    intuition_->clear_drag_box();
    box_ = BoxDrag{};
}

bool Workbench::drag_holds(u32 icon_id) const {
    if (!drag_.armed) {
        return false;
    }
    if (drag_.icon == icon_id || listed(drag_.icons, icon_id)) {
        return true;
    }
    const DrawerWindow* window = find_window(drag_.window);
    return window != nullptr && window->clicks.is_selected(icon_id);
}

// The window's icons are filled again: only the places an icon left, took,
// moved to or changed its selection at are painted, unless the view moved.
void Workbench::refill_window(DrawerWindow& drawer) {
    struct Shown {
        char file[32];
        Rect area;
        bool selected;
    };
    std::vector<Shown> before;
    for (const IconEntry& icon : icons_) {
        if (icon.owner != drawer.id) {
            continue;
        }
        Shown shown{};
        copy_text(shown.file, sizeof shown.file, icon.file);
        shown.area = icon_area(drawer, icon);
        shown.selected = drawer.clicks.is_selected(icon.id);
        before.push_back(shown);
    }
    fill_drawer(drawer);
    const i32 old_x = drawer.scroll_x;
    const i32 old_y = drawer.scroll_y;
    update_scroll(drawer);
    if (drawer.scroll_x != old_x || drawer.scroll_y != old_y) {
        paint_window(drawer);
        return;
    }
    for (const Shown& shown : before) {
        const IconEntry* icon = nullptr;
        for (const IconEntry& now : icons_) {
            if (now.owner == drawer.id && same_ci(now.file, shown.file)) {
                icon = &now;
                break;
            }
        }
        if (icon == nullptr) {
            paint_area(drawer, shown.area);
            continue;
        }
        const Rect area = icon_area(drawer, *icon);
        if (area.x0 != shown.area.x0 || area.y0 != shown.area.y0 ||
            area.x1 != shown.area.x1 || area.y1 != shown.area.y1 ||
            drawer.clicks.is_selected(icon->id) != shown.selected) {
            paint_area(drawer, shown.area);
            paint_area(drawer, area);
        }
    }
    for (const IconEntry& icon : icons_) {
        if (icon.owner != drawer.id) {
            continue;
        }
        const bool was_shown = std::any_of(before.begin(), before.end(),
                                           [&](const Shown& shown) {
                                               return same_ci(shown.file, icon.file);
                                           });
        if (!was_shown) {
            paint_area(drawer, icon_area(drawer, icon));
        }
    }
}

// Where the dragged icons land: their own window gives them their new
// places; a drawer or disk icon, or another drawer's window, takes their
// files; an application's window or AppIcon is told of them and they stay.
void Workbench::drop(const IconDrag& drag, i32 sx, i32 sy) {
    const IconEntry* anchor = find_icon(drag.icon);
    const DrawerWindow* source = find_window(drag.window);
    if (anchor == nullptr || anchor->owner != drag.window || source == nullptr) {
        return;
    }
    const bool from_list = workbench_list::is_list(source->view);
    const i32 anchor_left = anchor->left;
    const i32 anchor_top = anchor->top;
    std::vector<u32> ids = drag.icons;
    if (!listed(ids, drag.icon)) {
        ids.push_back(drag.icon);
    }
    // The values are read after the first transfer, which may take files
    // away.
    std::vector<IconEntry> moving;
    for (const u32 id : ids) {
        const IconEntry* icon = find_icon(id);
        if (icon != nullptr && icon->owner == drag.window) {
            moving.push_back(*icon);
        }
    }
    if (moving.empty()) {
        return;
    }
    const u32 under = intuition_->window_under(sx, sy);
    DrawerWindow* to =
        windows_.find_if([&](const DrawerWindow& w) { return w.window == under; });
    const App* app = to == nullptr && under != 0 ? apps_.find_if([&](const App& candidate) {
                                                     return candidate.kind == AppKind::Window &&
                                                            candidate.window == under;
                                                 })
                                                 : nullptr;
    if (app != nullptr) {
        // The place counts from the window's corner, borders included.
        Bus b(*machine_);
        const i32 left = static_cast<i16>(b.r16(under + ndk::wd_LeftEdge));
        const i32 top = static_cast<i16>(b.r16(under + ndk::wd_TopEdge));
        send_app_message(*app, app_args(drag.window, ids), sx - left, sy - top, event_us_);
        return;
    }
    i32 origin_x = 0;
    i32 origin_y = 0;
    if (to == nullptr || !screen_origin(to->id, origin_x, origin_y)) {
        LogLine().text("workbench: ").text(anchor->name).text(" dropped nowhere").send();
        return;
    }
    const bool to_list = workbench_list::is_list(to->view);
    const i32 px = sx - origin_x - to->inner_left + to->scroll_x;
    const i32 py = sy - origin_y - to->inner_top + to->scroll_y;
    const i32 drop_left = px - drag.grab_x;
    const i32 drop_top = py - drag.grab_y;
    i32 min_left = drop_left + (moving.front().left - anchor_left);
    i32 min_top = drop_top + (moving.front().top - anchor_top);
    for (const IconEntry& icon : moving) {
        min_left = std::min(min_left, drop_left + (icon.left - anchor_left));
        min_top = std::min(min_top, drop_top + (icon.top - anchor_top));
    }
    // The group shifts as one when it would leave the window at its edge.
    const i32 shift_left = min_left < 0 ? -min_left : 0;
    const i32 shift_top = min_top < 0 ? -min_top : 0;
    const auto new_left = [&](const IconEntry& icon) {
        return drop_left + (icon.left - anchor_left) + shift_left;
    };
    const auto new_top = [&](const IconEntry& icon) {
        return drop_top + (icon.top - anchor_top) + shift_top;
    };
    // The topmost icon under the pointer that is not one of the dragged.
    const IconEntry* on = nullptr;
    for (usize i = icons_.size(); i > 0; --i) {
        const IconEntry& icon = icons_[i - 1];
        if (icon.owner == to->id && !listed(ids, icon.id) && px >= icon.left &&
            px < icon.left + icon.width && py >= icon.top && py < icon.top + icon.height) {
            on = &icon;
            break;
        }
    }
    if (on != nullptr && on->type == kAppIcon) {
        if (const App* taker = app_of_icon(on->id); taker != nullptr) {
            send_app_message(*taker, app_args(drag.window, ids), 0, 0, 0);
        }
        return;
    }
    const bool into_icon =
        on != nullptr && (on->type == kDrawer || on->type == kDisk || on->type == kGarbage);
    if (to->id == drag.window && !into_icon) {
        // A list keeps its order; only a drawer row still takes the files.
        if (from_list) {
            return;
        }
        std::vector<Rect> before;
        for (const IconEntry& placed : moving) {
            if (const IconEntry* icon = find_icon(placed.id); icon != nullptr) {
                before.push_back(icon_area(*to, *icon));
            }
        }
        for (const IconEntry& placed : moving) {
            if (IconEntry* icon = find_icon(placed.id); icon != nullptr) {
                icon->left = new_left(placed);
                icon->top = new_top(placed);
                icon->placed = true;
            }
        }
        const i32 old_x = to->scroll_x;
        const i32 old_y = to->scroll_y;
        update_scroll(*to);
        if (to->scroll_x != old_x || to->scroll_y != old_y) {
            paint_window(*to);
        } else {
            for (const Rect& area : before) {
                paint_area(*to, area);
            }
            for (const IconEntry& placed : moving) {
                if (const IconEntry* icon = find_icon(placed.id); icon != nullptr) {
                    paint_area(*to, icon_area(*to, *icon));
                }
            }
        }
        return;
    }
    struct Touched {
        char path[Dos::kMaxPath];
    };
    std::vector<Touched> touched;
    const auto remember = [&](const char* path) {
        for (const Touched& seen : touched) {
            if (same_ci(seen.path, path)) {
                return;
            }
        }
        Touched entry{};
        copy_text(entry.path, sizeof entry.path, path);
        touched.push_back(entry);
    };
    char from[Dos::kMaxPath];
    copy_text(from, sizeof from, source->path);
    bool moved = false;
    for (const IconEntry& icon : moving) {
        if ((icon.type != kTool && icon.type != kProject) || left_out(icon.id) != nullptr) {
            LogLine().text("workbench: ").text(icon.name).text(" cannot be moved there").send();
            continue;
        }
        char dest[Dos::kMaxPath];
        if (into_icon) {
            if (on->not_dos) {
                show_error("cannot copy", icon.file, ERROR_NOT_A_DOS_DISK);
                return;
            }
            if (!icon_target_path(*to, *on, dest)) {
                continue;
            }
        } else if (to->id == kRootWindow) {
            LogLine().text("workbench: ").text(icon.name).text(" cannot be left out").send();
            continue;
        } else {
            copy_text(dest, sizeof dest, to->path);
        }
        if (same_ci(dest, from)) {
            continue;
        }
        const bool no_place = into_icon || from_list || to_list;
        const i32 left = no_place ? static_cast<i32>(kNoIconPosition) : new_left(icon) - kFrameOutX;
        const i32 top = no_place ? static_cast<i32>(kNoIconPosition) : new_top(icon) - kFrameOutY;
        if (!transfer(icon, from, dest, left, top)) {
            continue;
        }
        moved = true;
        remember(from);
        remember(dest);
    }
    if (!moved) {
        return;
    }
    for (DrawerWindow& w : windows_) {
        if (w.id == kRootWindow) {
            continue;
        }
        bool affected = false;
        for (const Touched& path : touched) {
            if (same_ci(w.path, path.path)) {
                affected = true;
                break;
            }
        }
        if (affected) {
            refill_window(w);
        }
    }
}

void Workbench::open_parent(u32 window_id) {
    const DrawerWindow* window = find_window(window_id);
    if (window_id == kRootWindow || window == nullptr) {
        return;
    }
    const char* path = window->path;
    if (is_volume_root(path)) {
        return;  // a disk's window has no drawer above it
    }
    // The drawer above: the path up to its last '/', or the volume itself.
    i32 cut = -1;
    i32 colon = -1;
    for (i32 i = 0; path[i] != '\0'; ++i) {
        if (path[i] == '/') {
            cut = i;
        } else if (path[i] == ':') {
            colon = i;
        }
    }
    if (cut < 0 && colon < 0) {
        return;
    }
    char parent[Dos::kMaxPath];
    copy_text(parent, sizeof parent, path);
    const bool is_volume = cut < 0;
    parent[static_cast<u32>(is_volume ? colon + 1 : cut)] = '\0';
    // Its title and icon: the volume's name and Disk.info, or the drawer's
    // own name and icon.
    char name[32];
    char icon_path[Dos::kMaxPath];
    if (is_volume) {
        copy_text(name, sizeof name, parent);
        const u32 length = text_length(name);
        if (length != 0 && name[length - 1] == ':') {
            name[length - 1] = '\0';
        }
        if (!join_path(parent, "Disk", icon_path)) {
            icon_path[0] = '\0';
        }
    } else {
        i32 start = 0;
        for (i32 i = 0; parent[i] != '\0'; ++i) {
            if (parent[i] == '/' || parent[i] == ':') {
                start = i + 1;
            }
        }
        copy_text(name, sizeof name, parent + start);
        copy_text(icon_path, sizeof icon_path, parent);
    }
    // The window's view and All Files setting, read before the icon load
    // may close it.
    const bool show_all = window->show_all;
    const u8 view = window->view;
    const u32 object = icon_path[0] != '\0' ? icon_->load_object(icon_path) : 0;
    open_drawer_window(parent, name, object, nullptr, show_all, view);
    if (object != 0) {
        icon_->free_object(object);
    }
}

void Workbench::select_contents(u32 window_id) {
    DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr) {
        return;
    }
    const std::vector<u32> before = drawer->clicks.selected();
    drawer->clicks.clear();
    // A click made before this is no first half of a double click.
    drawer->clicks.forget();
    for (const IconEntry& icon : icons_) {
        if (icon.owner == window_id) {
            drawer->clicks.add(icon.id);
        }
    }
    repaint_selection(window_id, before);
}

void Workbench::clean_up(u32 window_id) {
    const DrawerWindow* drawer = find_window(window_id);
    if (drawer == nullptr || workbench_list::is_list(drawer->view)) {
        return;
    }
    for (IconEntry& icon : icons_) {
        if (icon.owner == window_id) {
            icon.placed = false;
        }
    }
    place_icons(*drawer);
    draw_window(window_id);
}

std::vector<u32> Workbench::selected_icons(u32 window_id) const {
    const DrawerWindow* window = find_window(window_id);
    return window != nullptr ? window->clicks.selected() : std::vector<u32>{};
}

auto Workbench::icon_targets(const std::vector<u32>& icons) const
    -> std::vector<IconTarget> {
    std::vector<IconTarget> targets;
    for (const u32 id : icons) {
        const IconEntry* icon = find_icon(id);
        if (icon == nullptr) {
            continue;
        }
        IconTarget target;
        target.id = id;
        copy_text(target.file, sizeof target.file, icon->file);
        targets.push_back(target);
    }
    return targets;
}

u32 Workbench::resolve_icon(u32 window_id, const IconTarget& target) const {
    if (find_icon(target.id) != nullptr) {
        return target.id;
    }
    const IconEntry* found = icons_.find_if([&](const IconEntry& icon) {
        return icon.owner == window_id && same_text(icon.file, target.file);
    });
    return found != nullptr ? found->id : kNoIcon;
}

void Workbench::open_selected(u32 window_id) {
    for (const u32 id : selected_icons(window_id)) {
        // Opening an icon may take another one away.
        if (find_icon(id) != nullptr) {
            open_icon(window_id, id);
        }
    }
}

void Workbench::copy_icons(u32 window_id, const std::vector<u32>& icons) {
    if (icons.size() == 1u) {
        copy_icon(window_id, icons.front());
        return;
    }
    for (const u32 id : icons) {
        copy_one_icon(window_id, id);
    }
    if (DrawerWindow* window = find_window(window_id); window != nullptr) {
        update_window(*window);
    }
}

void Workbench::delete_icons(u32 window_id, const std::vector<u32>& icons) {
    if (icons.size() == 1u) {
        ask_delete(window_id, icons.front());
        return;
    }
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr) {
        return;
    }
    std::vector<u32> doomed;
    u32 files = 0;
    u32 drawers = 0;
    u32 objects = 0;
    for (const u32 id : icons) {
        const IconEntry* icon = deletable_icon(window_id, id);
        if (icon == nullptr) {
            const IconEntry* other = find_icon(id);
            show_error("cannot delete", other != nullptr ? other->name : "?",
                       ERROR_OBJECT_WRONG_TYPE);
            continue;
        }
        char path[Dos::kMaxPath];
        std::vector<TreeEntry> tree;
        u32 error = ERROR_INVALID_COMPONENT_NAME;
        if (!icon_path(*window, *icon, path) || !collect_tree(path, tree, error)) {
            show_error("cannot delete", icon->name, error);
            return;
        }
        doomed.push_back(id);
        ++(icon->type == kDrawer ? drawers : files);
        if (tree.size() > 1u) {
            objects += static_cast<u32>(tree.size() - 1);
        }
    }
    if (doomed.empty()) {
        return;
    }
    Message message;
    message.add("Warning: you cannot get back\nwhat you delete!\nOK to delete ");
    const auto count = [&](u32 n, const char* word) {
        message.number(n).add(" ").add(word).add(n == 1u ? "" : "s");
    };
    if (files > 0) {
        count(files, "file");
    }
    if (files > 0 && drawers > 0) {
        message.add(" and ");
    }
    if (drawers > 0) {
        count(drawers, "drawer");
    }
    if (objects > 0) {
        message.add("\nand the ").number(objects).add(" objects in them");
    }
    message.add("?");
    if (!confirm("Delete", message.text)) {
        return;
    }
    for (const u32 id : doomed) {
        delete_one_icon(window_id, id);
    }
    if (DrawerWindow* w = find_window(window_id); w != nullptr) {
        update_window(*w);
    }
}

void Workbench::rename_icons(u32 window_id, const std::vector<u32>& icons) {
    for (const IconTarget& target : icon_targets(icons)) {
        const u32 id = resolve_icon(window_id, target);
        if (id != kNoIcon) {
            ask_rename(window_id, id);
        }
    }
}

void Workbench::information_icons(u32 window_id, const std::vector<u32>& icons) {
    for (const IconTarget& target : icon_targets(icons)) {
        const u32 id = resolve_icon(window_id, target);
        if (id != kNoIcon) {
            show_information(window_id, id);
        }
    }
}

void Workbench::snapshot_icons(u32 window_id, const std::vector<u32>& icons, bool keep) {
    for (const u32 id : icons) {
        if (keep) {
            snapshot_icon(window_id, id);
        } else {
            unsnapshot_icon(window_id, id);
        }
    }
}

void Workbench::leave_out_icons(u32 window_id, const std::vector<u32>& icons) {
    for (const u32 id : icons) {
        leave_out(window_id, id);
    }
}

void Workbench::put_away_icons(const std::vector<u32>& icons) {
    for (const u32 id : icons) {
        put_away(id);
    }
}

void Workbench::empty_trash_icons(u32 window_id, const std::vector<u32>& icons) {
    for (const u32 id : icons) {
        ask_empty_trash(window_id, id);
    }
}

}
