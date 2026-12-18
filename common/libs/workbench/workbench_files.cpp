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

// A name a file can have: not empty, not too long and no path.
bool is_file_name(const char* name) {
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    for (u32 i = 0; name[i] != '\0'; ++i) {
        if (name[i] == ':' || name[i] == '/' || i >= Workbench::kMaxName) {
            return false;
        }
    }
    return true;
}

// The volume a path is on: a disk's by the device name of its drive ("DF0",
// "DH0"), whether the path names the drive or a volume name that reaches it
// (archive volumes included), and RAM: by the Ram Disk's name.
void volume_of(const Dos& dos, const char* path, char (&out)[Dos::kMaxPath]) {
    copy_text(out, sizeof out, path);
    for (u32 i = 0; out[i] != '\0'; ++i) {
        if (out[i] == ':') {
            out[i] = '\0';
            break;
        }
    }
    if (same_ci(out, "RAM")) {
        copy_text(out, sizeof out, "Ram Disk");
        return;
    }
    for (VolumeId n = dos.next_disk_volume(kNoVolume); n != kNoVolume;
         n = dos.next_disk_volume(n)) {
        const char* device = dos.device_name(n);
        if (same_ci(out, device) ||
            (dos.has_disk(n) && same_ci(out, dos.path_volume_name(n)))) {
            copy_text(out, sizeof out, device);
            return;
        }
    }
}

bool same_volume(const Dos& dos, const char* a, const char* b) {
    char va[Dos::kMaxPath];
    char vb[Dos::kMaxPath];
    volume_of(dos, a, va);
    volume_of(dos, b, vb);
    return same_ci(va, vb);
}

}  // namespace

// --- file operations -----------------------------------------------------

// Copies the file and its icon from one drawer to another, the icon at
// left, top; on the same volume the originals then go, so the file moves.
bool Workbench::transfer(const IconEntry& icon, const char* from, const char* to, i32 left,
                         i32 top) {
    char src[Dos::kMaxPath];
    char dst[Dos::kMaxPath];
    if (!join_path(from, icon.file, src) || !join_path(to, icon.file, dst)) {
        LogLine().text("workbench: path too long for ").text(icon.file).send();
        return false;
    }
    if (dos_->examine(dst).kind != Dos::TargetKind::Missing) {
        show_error("cannot copy", icon.file, ERROR_OBJECT_EXISTS);
        return false;
    }
    u32 error = 0;
    if (!copy_file(src, dst, error)) {
        show_error("cannot copy", icon.file, error);
        return false;
    }
    // A plain icon has no .info to take along or to write.
    bool saved = true;
    if (!icon.plain) {
        const u32 object = icon_->load_object(src);
        saved = false;
        if (object != 0) {
            Bus b(*machine_);
            b.w32(object + do_CurrentX, static_cast<u32>(left));
            b.w32(object + do_CurrentY, static_cast<u32>(top));
            saved = b.ok() && icon_->save_object(dst, object, error);
            icon_->free_object(object);
        }
    }
    if (!saved) {
        u32 ignored = 0;
        dos_->delete_file(dst, ignored);
        show_error("cannot copy", icon.file, error);
        return false;
    }
    if (!same_volume(*dos_, from, to)) {
        LogLine().text("workbench: copied ").text(src).text(" to ").text(to).send();
        return true;
    }
    char src_info[Dos::kMaxPath];
    u32 ignored = 0;
    dos_->delete_file(src, ignored);
    if (!icon.plain && info_path(src, src_info)) {
        dos_->delete_file(src_info, ignored);
    }
    move_left_outs(src, dst);
    LogLine().text("workbench: moved ").text(src).text(" to ").text(to).send();
    return true;
}

bool Workbench::stands_for_file(u32 window_id, const IconEntry& icon) {
    return window_id != kRootWindow && icon.type != kDisk && icon.type != kAppIcon;
}

const Workbench::IconEntry* Workbench::file_icon(u32 window_id, u32 icon_id) const {
    const IconEntry* icon = find_icon(icon_id);
    const bool file = find_window(window_id) != nullptr && icon != nullptr &&
                      icon->owner == window_id && stands_for_file(window_id, *icon);
    return file ? icon : nullptr;
}

const Workbench::IconEntry* Workbench::deletable_icon(u32 window_id, u32 icon_id) const {
    const IconEntry* icon = file_icon(window_id, icon_id);
    return icon != nullptr && icon->type == kGarbage ? nullptr : icon;
}

bool Workbench::collect_tree(const char* path, std::vector<TreeEntry>& out, u32& error) {
    out.clear();
    error = 0;
    const Dos::TargetKind kind = dos_->examine(path).kind;
    if (kind == Dos::TargetKind::Missing) {
        return true;
    }
    TreeEntry root{};
    copy_text(root.path, sizeof root.path, path);
    root.is_dir = kind == Dos::TargetKind::Dir;
    out.push_back(root);
    // The list grows as its drawers are read, so no call nests per level.
    struct Found {
        std::vector<TreeEntry>* out;
        char parent[Dos::kMaxPath];
        bool fits;
    } found{&out, {}, true};
    for (usize at = 0; at < out.size(); ++at) {
        if (!out[at].is_dir) {
            continue;
        }
        copy_text(found.parent, sizeof found.parent, out[at].path);
        const auto add = [](void* ctx, const char* name, bool is_dir) {
            Found& f = *static_cast<Found*>(ctx);
            TreeEntry entry{};
            entry.is_dir = is_dir;
            if (join_path(f.parent, name, entry.path)) {
                f.out->push_back(entry);
            } else {
                f.fits = false;
            }
        };
        if (!dos_->list_dir(found.parent, add, &found, error)) {
            return false;
        }
        if (!found.fits) {
            error = ERROR_INVALID_COMPONENT_NAME;
            return false;
        }
        if (out.size() > kMaxTreeEntries) {
            error = ERROR_NO_FREE_STORE;
            return false;
        }
    }
    return true;
}

void Workbench::close_windows_below(const char* path) {
    std::vector<u32> below;
    for (const DrawerWindow& w : windows_) {
        if (w.id != kRootWindow && at_or_below(w.path, path)) {
            below.push_back(w.id);
        }
    }
    for (const u32 id : below) {
        close_drawer(id);
    }
}

bool Workbench::delete_tree(const char* path, u32& error) {
    std::vector<TreeEntry> tree;
    bool done = collect_tree(path, tree, error);
    // What is in a drawer goes before the drawer.
    for (usize i = tree.size(); done && i > 0; --i) {
        done = dos_->delete_object(tree[i - 1].path, error);
    }
    return done;
}

bool Workbench::copy_file(const char* from, const char* to, u32& error) {
    const Dos::Target source = dos_->examine(from);
    if (source.kind != Dos::TargetKind::File) {
        error = ERROR_OBJECT_NOT_FOUND;
        return false;
    }
    if (source.size == 0) {
        return dos_->write_file(to, nullptr, 0, error);
    }
    // The bytes go through exec memory: the task's stack is small.
    const u32 block = exec_->alloc_mem(source.size, ndk::MEMF_PUBLIC);
    if (block == 0) {
        error = ERROR_NO_FREE_STORE;
        return false;
    }
    Bus b(*machine_);
    u8* data = b.bytes_at(block, source.size);
    u32 got = 0;
    const bool copied = data != nullptr &&
                        dos_->read_file(from, data, source.size, got, error) &&
                        dos_->write_file(to, data, got, error);
    exec_->free_mem(block, source.size);
    return copied;
}

// The position is written over in the bytes of the .info, as writing the
// icon anew would drop what follows the parts the icon library knows.
void Workbench::clear_icon_position(const char* info) {
    const Dos::Target file = dos_->examine(info);
    if (file.kind != Dos::TargetKind::File || file.size < do_CurrentY + 4) {
        return;
    }
    std::vector<u8> bytes(file.size);
    u32 got = 0;
    u32 error = 0;
    if (!dos_->read_file(info, bytes.data(), file.size, got, error) || bytes[0] != 0xE3 ||
        bytes[1] != 0x10) {
        return;
    }
    for (u32 i = 0; i < 4; ++i) {
        const u8 byte = static_cast<u8>(kNoIconPosition >> (24 - 8 * i));
        bytes[do_CurrentX + i] = byte;
        bytes[do_CurrentY + i] = byte;
    }
    if (!dos_->replace_file(info, bytes.data(), got, error)) {
        LogLine().text("workbench: the copy keeps its place, ").text(info).send();
    }
}

// Gives to the comment and protection of from, the comment first as the
// protection may forbid it.
void Workbench::copy_attributes(const char* from, const char* to) {
    const Dos::FileInfo info = dos_->file_info(from);
    if (info.kind == Dos::TargetKind::Missing) {
        return;
    }
    u32 error = 0;
    if (info.comment[0] != '\0') {
        dos_->set_file_comment(to, info.comment, error);
    }
    dos_->set_protection_bits(to, info.protection, error);
}

bool Workbench::duplicate(const char* from, const char* to, u32& error) {
    std::vector<TreeEntry> tree;
    if (!collect_tree(from, tree, error)) {
        return false;
    }
    const u32 length = text_length(from);
    // The same path below to as the entry has below from.
    const auto target_of = [&](const TreeEntry& entry, char (&out)[Dos::kMaxPath]) {
        const char* below = entry.path + length;
        if (*below == '\0') {
            copy_text(out, sizeof out, to);
            return true;
        }
        return join_path(to, *below == '/' ? below + 1 : below, out);
    };
    char target[Dos::kMaxPath];
    for (const TreeEntry& entry : tree) {
        if (!target_of(entry, target)) {
            error = ERROR_INVALID_COMPONENT_NAME;
            return false;
        }
        if (entry.is_dir ? !dos_->make_dir(target, error)
                         : !copy_file(entry.path, target, error)) {
            return false;
        }
    }
    char from_info[Dos::kMaxPath];
    char to_info[Dos::kMaxPath];
    if (!info_path(from, from_info) || !info_path(to, to_info)) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    if (dos_->examine(from_info).kind != Dos::TargetKind::Missing) {
        if (!copy_file(from_info, to_info, error)) {
            return false;
        }
        // The copy takes a free place, not the one of what it copies.
        clear_icon_position(to_info);
        copy_attributes(from_info, to_info);
    }
    // Last, so that a copy that fails can still be deleted.
    for (const TreeEntry& entry : tree) {
        if (target_of(entry, target)) {
            copy_attributes(entry.path, target);
        }
    }
    return true;
}

bool Workbench::copy_icon(u32 window_id, u32 icon_id) {
    // A refused icon leaves the window as it was.
    const bool file = file_icon(window_id, icon_id) != nullptr;
    const bool done = copy_one_icon(window_id, icon_id);
    if (file) {
        if (DrawerWindow* window = find_window(window_id); window != nullptr) {
            update_window(*window);
        }
    }
    return done;
}

bool Workbench::copy_one_icon(u32 window_id, u32 icon_id) {
    const IconEntry* icon = file_icon(window_id, icon_id);
    if (icon == nullptr) {
        const IconEntry* other = find_icon(icon_id);
        show_error("cannot copy", other != nullptr ? other->name : "?",
                   ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    char name[32];
    char file[32];
    copy_text(name, sizeof name, icon->name);
    copy_text(file, sizeof file, icon->file);
    const DrawerWindow& window = *find_window(window_id);
    char from[Dos::kMaxPath];
    char to[Dos::kMaxPath];
    char info[Dos::kMaxPath];
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    bool done = icon_path(window, *icon, from);
    for (u32 number = 1; done; ++number) {
        Message copy;
        copy.add("copy_");
        if (number > 1) {
            copy.number(number).add("_");
        }
        copy.add("of_").add(file);
        // Room stays for the ".info".
        copy.text[kMaxName - (sizeof ".info" - 1)] = '\0';
        done = join_path(window.path, copy.text, to) && info_path(to, info);
        if (done && dos_->examine(to).kind == Dos::TargetKind::Missing &&
            dos_->examine(info).kind == Dos::TargetKind::Missing) {
            break;
        }
    }
    if (done && !duplicate(from, to, error)) {
        done = false;
        u32 ignored = 0;
        delete_tree(to, ignored);
        dos_->delete_object(info, ignored);
    }
    if (done) {
        LogLine().text("workbench: copied ").text(from).text(" to ").text(to).send();
    } else {
        show_error("cannot copy", name, error);
    }
    return done;
}

bool Workbench::delete_icon(u32 window_id, u32 icon_id) {
    // A refused icon leaves the window as it was.
    const bool file = deletable_icon(window_id, icon_id) != nullptr;
    const bool done = delete_one_icon(window_id, icon_id);
    if (file) {
        if (DrawerWindow* window = find_window(window_id); window != nullptr) {
            update_window(*window);
        }
    }
    return done;
}

bool Workbench::delete_one_icon(u32 window_id, u32 icon_id) {
    const IconEntry* icon = deletable_icon(window_id, icon_id);
    if (icon == nullptr) {
        const IconEntry* other = find_icon(icon_id);
        show_error("cannot delete", other != nullptr ? other->name : "?",
                   ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    char path[Dos::kMaxPath];
    char info[Dos::kMaxPath];
    char name[32];
    copy_text(name, sizeof name, icon->name);
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    bool done = icon_path(*find_window(window_id), *icon, path) && info_path(path, info);
    if (done) {
        close_windows_below(path);
        done = delete_tree(path, error);
    }
    if (done && dos_->examine(info).kind != Dos::TargetKind::Missing) {
        done = dos_->delete_object(info, error);
    }
    if (done) {
        move_left_outs(path, nullptr);
        LogLine().text("workbench: deleted ").text(path).send();
    } else {
        show_error("cannot delete", name, error);
    }
    return done;
}

void Workbench::ask_delete(u32 window_id, u32 icon_id) {
    const IconEntry* icon = deletable_icon(window_id, icon_id);
    char path[Dos::kMaxPath];
    std::vector<TreeEntry> tree;
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    if (icon == nullptr) {
        // Refused, and shown, there.
        delete_icon(window_id, icon_id);
        return;
    }
    // Nothing is deleted that could not be asked about.
    if (!icon_path(*find_window(window_id), *icon, path) || !collect_tree(path, tree, error)) {
        show_error("cannot delete", icon->name, error);
        return;
    }
    Message message;
    message.add("Warning: you cannot get back\nwhat you delete!\nOK to delete ").add(icon->name);
    if (tree.size() > 1) {
        message.add("\nand the ").number(tree.size() - 1).add(" objects in it");
    }
    message.add("?");
    if (confirm("Delete", message.text)) {
        delete_icon(window_id, icon_id);
    }
}

bool Workbench::rename_with_info(const char* from, const char* to, u32& error) {
    char from_info[Dos::kMaxPath];
    char to_info[Dos::kMaxPath];
    if (!info_path(from, from_info) || !info_path(to, to_info)) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    // An icon may stand for nothing but its .info.
    const bool object = dos_->examine(from).kind != Dos::TargetKind::Missing;
    if (object && !dos_->rename_path(from, to, error)) {
        return false;
    }
    if (dos_->examine(from_info).kind == Dos::TargetKind::Missing ||
        dos_->rename_path(from_info, to_info, error)) {
        return true;
    }
    u32 ignored = 0;
    if (object) {
        dos_->rename_path(to, from, ignored);
    }
    return false;
}

bool Workbench::rename_icon(u32 window_id, u32 icon_id, const char* new_name) {
    const IconEntry* icon = file_icon(window_id, icon_id);
    if (icon == nullptr) {
        const IconEntry* other = find_icon(icon_id);
        show_error("cannot rename", other != nullptr ? other->name : "?",
                   ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    char name[32];
    copy_text(name, sizeof name, icon->name);
    char from[Dos::kMaxPath];
    char to[Dos::kMaxPath];
    const DrawerWindow& window = *find_window(window_id);
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    bool done = is_file_name(new_name) && icon_path(window, *icon, from) &&
                join_path(window.path, new_name, to);
    if (done) {
        close_windows_below(from);
        done = rename_with_info(from, to, error);
    }
    if (done) {
        move_left_outs(from, to);
        LogLine().text("workbench: renamed ").text(from).text(" to ").text(new_name).send();
    } else {
        show_error("cannot rename", name, error);
    }
    if (DrawerWindow* w = find_window(window_id); w != nullptr) {
        update_window(*w);
    }
    return done;
}

void Workbench::ask_rename(u32 window_id, u32 icon_id) {
    const IconEntry* icon = file_icon(window_id, icon_id);
    if (icon == nullptr) {
        rename_icon(window_id, icon_id, "");
        return;
    }
    char old_name[32];
    char new_name[kMaxName + 1];
    copy_text(old_name, sizeof old_name, icon->file);
    if (ask_text("Rename", "Enter a new name", old_name, new_name, sizeof new_name) &&
        !same_text(old_name, new_name)) {
        rename_icon(window_id, icon_id, new_name);
    }
}

bool Workbench::new_drawer(u32 window_id, const char* name) {
    const DrawerWindow* window = window_id != kRootWindow ? find_window(window_id) : nullptr;
    if (window == nullptr) {
        show_error("cannot make", name != nullptr ? name : "?", ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    char path[Dos::kMaxPath];
    char info[Dos::kMaxPath];
    u32 error = ERROR_INVALID_COMPONENT_NAME;
    bool done = is_file_name(name) && join_path(window->path, name, path) && info_path(path, info);
    // An icon that is there already, with no drawer, is not written over.
    if (done && dos_->examine(info).kind != Dos::TargetKind::Missing) {
        error = ERROR_OBJECT_EXISTS;
        done = false;
    }
    done = done && dos_->make_dir(path, error);
    if (done) {
        const u32 object = icon_->default_object(kDrawer);
        error = ERROR_NO_FREE_STORE;
        done = object != 0 && icon_->save_object(path, object, error);
        if (object != 0) {
            icon_->free_object(object);
        }
        if (!done) {
            u32 ignored = 0;
            dos_->delete_object(path, ignored);
        }
    }
    if (done) {
        LogLine().text("workbench: made ").text(path).send();
    } else {
        show_error("cannot make", name != nullptr ? name : "?", error);
    }
    if (DrawerWindow* w = find_window(window_id); w != nullptr) {
        update_window(*w);
    }
    return done;
}

void Workbench::ask_new_drawer(u32 window_id) {
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr || window_id == kRootWindow) {
        return;
    }
    // The first "Unnamed" number that neither a file nor an icon has.
    char suggested[kMaxName + 1];
    for (u32 number = 1;; ++number) {
        Message candidate;
        candidate.add("Unnamed").number(number);
        copy_text(suggested, sizeof suggested, candidate.text);
        char path[Dos::kMaxPath];
        char info[Dos::kMaxPath];
        if (!join_path(window->path, suggested, path) || !info_path(path, info) ||
            (dos_->examine(path).kind == Dos::TargetKind::Missing &&
             dos_->examine(info).kind == Dos::TargetKind::Missing)) {
            break;
        }
    }
    char name[kMaxName + 1];
    if (ask_text("New Drawer", "Enter the name of the drawer", suggested, name, sizeof name)) {
        new_drawer(window_id, name);
    }
}

bool Workbench::execute_command(const char* command) {
    if (command == nullptr || command[0] == '\0') {
        return false;
    }
    if (run_command_ == nullptr || !run_command_(run_command_ctx_, command)) {
        show_error("cannot run", command, ERROR_NO_FREE_STORE);
        return false;
    }
    LogLine().text("workbench: running ").text(command).send();
    return true;
}

void Workbench::ask_command() {
    char command[kMaxCommand];
    if (ask_text("Execute a File", "Enter command and its arguments", last_command_, command,
                 sizeof command)) {
        copy_text(last_command_, sizeof last_command_, command);
        execute_command(command);
    }
}

}
