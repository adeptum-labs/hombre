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

constexpr char kBackdropFile[] = ".backdrop";
// More than any list of left out icons needs.
constexpr u32 kMaxBackdropBytes = 16384;

// Cuts the path of a file down to its drawer, which ends before the '/' or
// with the volume's ':', and gives the file's name. False when the path
// names no file or one too long.
bool split_file(char* path, char (&file)[32]) {
    u32 leaf = 0;
    for (u32 i = 0; path[i] != '\0'; ++i) {
        leaf = path[i] == '/' || path[i] == ':' ? i + 1 : leaf;
    }
    if (leaf == 0 || path[leaf] == '\0' || text_length(path + leaf) >= sizeof file) {
        return false;
    }
    copy_text(file, sizeof file, path + leaf);
    path[path[leaf - 1] == '/' ? leaf - 1 : leaf] = '\0';
    return true;
}

}  // namespace

// --- left out icons ------------------------------------------------------

const Workbench::LeftOut* Workbench::left_out(u32 icon_id) const {
    for (const LeftOut& out : left_out_) {
        if (out.icon == icon_id) {
            return &out;
        }
    }
    return nullptr;
}

const char* Workbench::drawer_of(const DrawerWindow& window, const IconEntry& icon) const {
    const LeftOut* out = left_out(icon.id);
    return out != nullptr ? out->drawer : window.path;
}

void Workbench::remove_root_icon(u32 icon_id) {
    IconEntry* icon = find_icon(icon_id);
    if (icon == nullptr) {
        return;
    }
    if (drag_holds(icon_id)) {
        cancel_drag();
    }
    if (DrawerWindow* root = find_window(kRootWindow); root != nullptr) {
        root->clicks.remove(icon_id);
    }
    if (icon->owned && icon->object != 0) {
        const u32 object = icon->object;
        icon_->free_object(object);
    }
    std::erase_if(left_out_, [&](const LeftOut& out) { return out.icon == icon_id; });
    // A patch on FreeDiskObject may have removed the icon itself.
    icon = find_icon(icon_id);
    if (icon != nullptr) {
        icons_.remove(icon);
    }
    sync_icons_menu();
}

bool Workbench::backdrop_entry(const char* path, char (&file)[Dos::kMaxPath],
                               char (&line)[Dos::kMaxPath]) const {
    u32 colon = 0;
    while (path[colon] != '\0' && path[colon] != ':') {
        ++colon;
    }
    if (path[colon] != ':' || colon + sizeof kBackdropFile + 1 > Dos::kMaxPath) {
        return false;
    }
    copy_text(file, sizeof file, path);
    copy_text(file + colon + 1, sizeof kBackdropFile, kBackdropFile);
    copy_text(line, sizeof line, path + colon);
    return true;
}

bool Workbench::set_backdrop_line(const char* file, const char* line, bool listed, u32& error) {
    const Dos::Target target = dos_->examine(file);
    const u32 size = target.kind == Dos::TargetKind::File ? target.size : 0;
    if (size > kMaxBackdropBytes) {
        error = ERROR_OBJECT_TOO_LARGE;
        return false;
    }
    std::vector<u8> old(size);
    u32 got = 0;
    if (size != 0 && !dos_->read_file(file, old.data(), size, got, error)) {
        return false;
    }
    // Every other line stays as it is.
    std::vector<u8> text;
    const u32 length = text_length(line);
    for (u32 start = 0, end = 0; start < got; start = end + 1) {
        for (end = start; end < got && old[end] != '\n'; ++end) {
        }
        u32 same = 0;
        while (same < length && start + same < end &&
               upper_ascii(static_cast<char>(old[start + same])) == upper_ascii(line[same])) {
            ++same;
        }
        if (same != length || start + same != end) {
            text.insert(text.end(), old.begin() + start, old.begin() + end);
            text.push_back('\n');
        }
    }
    if (listed) {
        text.insert(text.end(), line, line + length);
        text.push_back('\n');
    }
    if (text.empty()) {
        return size == 0 && target.kind == Dos::TargetKind::Missing
                   ? true
                   : dos_->delete_file(file, error);
    }
    return dos_->replace_file(file, text.data(), static_cast<u32>(text.size()), error);
}

bool Workbench::add_left_out(const char* drawer, const char* file) {
    const DrawerWindow* root = find_window(kRootWindow);
    char path[Dos::kMaxPath];
    if (root == nullptr || !join_path(drawer, file, path)) {
        return false;
    }
    for (const LeftOut& out : left_out_) {
        const IconEntry* icon = find_icon(out.icon);
        if (icon != nullptr && same_ci(out.drawer, drawer) && same_ci(icon->file, file)) {
            return true;
        }
    }
    const u32 object = icon_->load_object(path);
    if (object == 0) {
        return false;
    }
    // A patch that ran the read may have closed the root window.
    root = find_window(kRootWindow);
    if (root == nullptr) {
        icon_->free_object(object);
        return false;
    }
    IconEntry* icon = take_icon(kRootWindow);
    if (icon == nullptr) {
        icon_->free_object(object);
        LogLine().text("workbench: icon table full").send();
        return false;
    }
    Bus b(*machine_);
    icon->object = object;
    icon->owned = true;
    icon->type = static_cast<u8>(b.r8(object + do_Type));
    copy_text(icon->name, sizeof icon->name, file);
    copy_text(icon->file, sizeof icon->file, file);
    LeftOut out;
    out.icon = icon->id;
    copy_text(out.drawer, sizeof out.drawer, drawer);
    left_out_.push_back(out);
    measure(*icon);
    place_root_icon(*root, *icon);
    LogLine().text("workbench: left out ").text(path).send();
    return true;
}

void Workbench::add_left_outs(const char* volume) {
    char list[Dos::kMaxPath];
    if (!join_path(volume, kBackdropFile, list)) {
        return;
    }
    const Dos::Target target = dos_->examine(list);
    if (target.kind != Dos::TargetKind::File || target.size > kMaxBackdropBytes) {
        return;
    }
    std::vector<u8> text(target.size);
    u32 got = 0;
    u32 error = 0;
    if (target.size == 0 || !dos_->read_file(list, text.data(), target.size, got, error)) {
        return;
    }
    // Each line names a file from the volume's root: ":Drawer/File".
    for (u32 start = 0, end = 0; start < got; start = end + 1) {
        for (end = start; end < got && text[end] != '\n'; ++end) {
        }
        if (text[start] != ':' || end - start >= Dos::kMaxPath) {
            continue;
        }
        char name[Dos::kMaxPath]{};
        __builtin_memcpy(name, text.data() + start + 1, end - start - 1);
        char path[Dos::kMaxPath];
        char file[32];
        if (join_path(volume, name, path) && split_file(path, file)) {
            add_left_out(path, file);
        }
    }
}

bool Workbench::leave_out(u32 window_id, u32 icon_id) {
    const IconEntry* icon = file_icon(window_id, icon_id);
    if (icon == nullptr || icon->type == kGarbage) {
        const IconEntry* other = find_icon(icon_id);
        show_error("cannot leave out", other != nullptr ? other->name : "?",
                   ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    // An icon without an .info cannot come back with the volume.
    if (icon->plain) {
        LogLine().text("workbench: ").text(icon->name).text(" cannot be left out").send();
        return false;
    }
    const DrawerWindow& window = *find_window(window_id);
    char drawer[Dos::kMaxPath];
    char file[32];
    copy_text(drawer, sizeof drawer, window.path);
    copy_text(file, sizeof file, icon->file);
    char path[Dos::kMaxPath];
    char list[Dos::kMaxPath];
    char line[Dos::kMaxPath];
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    const usize shown = left_out_.size();
    if (!join_path(drawer, file, path) || !backdrop_entry(path, list, line)) {
        show_error("cannot leave out", file, error);
        return false;
    }
    // The icon comes first: a line without one would stay unseen.
    if (!add_left_out(drawer, file)) {
        show_error("cannot leave out", file, ERROR_NO_FREE_STORE);
        return false;
    }
    if (!set_backdrop_line(list, line, true, error)) {
        if (left_out_.size() > shown) {
            remove_root_icon(left_out_.back().icon);
        }
        show_error("cannot leave out", file, error);
        return false;
    }
    draw_window(kRootWindow);
    return true;
}

void Workbench::move_left_outs(const char* from, const char* to) {
    struct Moved {
        u32 icon;
        char path[Dos::kMaxPath];
    };
    std::vector<Moved> moved;
    for (const LeftOut& out : left_out_) {
        const IconEntry* icon = find_icon(out.icon);
        Moved candidate{out.icon, {}};
        if (icon != nullptr && join_path(out.drawer, icon->file, candidate.path) &&
            at_or_below(candidate.path, from)) {
            moved.push_back(candidate);
        }
    }
    for (const Moved& gone : moved) {
        char list[Dos::kMaxPath];
        char line[Dos::kMaxPath];
        u32 error = 0;
        if (backdrop_entry(gone.path, list, line)) {
            set_backdrop_line(list, line, false, error);
        }
        remove_root_icon(gone.icon);
        if (to == nullptr) {
            continue;
        }
        // The same path below to as the icon's file had below from.
        const char* below = gone.path + text_length(from);
        char path[Dos::kMaxPath];
        char file[32];
        copy_text(path, sizeof path, to);
        if ((*below != '/' || join_path(to, below + 1, path)) &&
            backdrop_entry(path, list, line) && set_backdrop_line(list, line, true, error) &&
            split_file(path, file)) {
            add_left_out(path, file);
        }
    }
    if (!moved.empty()) {
        draw_window(kRootWindow);
    }
}

bool Workbench::put_away(u32 icon_id) {
    const LeftOut* out = left_out(icon_id);
    const IconEntry* icon = find_icon(icon_id);
    if (out == nullptr || icon == nullptr) {
        return false;
    }
    char path[Dos::kMaxPath];
    char list[Dos::kMaxPath];
    char line[Dos::kMaxPath];
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    if (!join_path(out->drawer, icon->file, path) || !backdrop_entry(path, list, line) ||
        !set_backdrop_line(list, line, false, error)) {
        show_error("cannot put away", icon->name, error);
        return false;
    }
    remove_root_icon(icon_id);
    draw_window(kRootWindow);
    LogLine().text("workbench: put away ").text(path).send();
    return true;
}

bool Workbench::trash_path(u32 window_id, u32 icon_id, char (&out)[Dos::kMaxPath]) const {
    const DrawerWindow* window = find_window(window_id);
    const IconEntry* icon = find_icon(icon_id);
    return window != nullptr && icon != nullptr && icon->owner == window_id &&
           icon->type == kGarbage && icon_target_path(*window, *icon, out);
}

bool Workbench::empty_trash(u32 window_id, u32 icon_id) {
    char path[Dos::kMaxPath];
    if (!trash_path(window_id, icon_id, path)) {
        return false;
    }
    std::vector<TreeEntry> tree;
    u32 error = 0;
    bool done = collect_tree(path, tree, error);
    for (usize i = 1; i < tree.size(); ++i) {
        if (tree[i].is_dir) {
            close_windows_below(tree[i].path);
        }
    }
    // Everything but the drawer itself, what is in a drawer first.
    for (usize i = tree.size(); done && i > 1; --i) {
        done = dos_->delete_object(tree[i - 1].path, error);
    }
    if (done) {
        LogLine().text("workbench: emptied ").text(path).send();
    } else {
        show_error("cannot empty", path, error);
    }
    for (DrawerWindow& w : windows_) {
        if (same_ci(w.path, path)) {
            update_window(w);
        }
    }
    return done;
}

void Workbench::ask_empty_trash(u32 window_id, u32 icon_id) {
    char path[Dos::kMaxPath];
    if (trash_path(window_id, icon_id, path) &&
        confirm("Empty Trash", "Warning: you cannot get back\nwhat you delete!\nOK to empty the "
                               "Trashcan?")) {
        empty_trash(window_id, icon_id);
    }
}

}
