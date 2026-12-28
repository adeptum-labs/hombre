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

constexpr char kWbStartupDrawer[] = "SYS:WBStartup";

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

}  // namespace

// --- starting programs ---------------------------------------------------

u32 Workbench::args_bytes(const StartupArg* args, u32 count) {
    u32 bytes = count * WBArg_SIZEOF;
    for (u32 i = 0; i < count; ++i) {
        bytes += text_length(args[i].name) + 1;
    }
    return bytes;
}

bool Workbench::put_args(u32 at, const StartupArg* args, u32 count,
                         std::vector<HeldLock>& locks) {
    Bus b(*machine_);
    bool all = true;
    u32 name_at = at + count * WBArg_SIZEOF;
    for (u32 i = 0; i < count; ++i) {
        const u32 lock = args[i].drawer != nullptr ? dos_->lock_path(args[i].drawer) : 0;
        if (lock != 0) {
            locks.push_back(HeldLock{lock, dos_->lock_serial(lock)});
        } else if (args[i].drawer != nullptr) {
            all = false;
        }
        const u32 length = text_length(args[i].name);
        for (u32 k = 0; k <= length; ++k) {
            b.w8(name_at + k, static_cast<u8>(args[i].name[k]));
        }
        b.w32(at + i * WBArg_SIZEOF + wa_Lock, lock);
        b.w32(at + i * WBArg_SIZEOF + wa_Name, name_at);
        name_at += length + 1;
    }
    return all && b.ok();
}

void Workbench::release_locks(const std::vector<HeldLock>& locks) {
    for (const HeldLock& held : locks) {
        if (dos_->lock_serial(held.lock) == held.serial) {
            dos_->unlock_path(held.lock);
        }
    }
}

u32 Workbench::build_startup(u32 process, u32 seglist, const StartupArg* args, u32 nargs,
                             const char* tool_window, u32* locks, u32& lock_count, u32& bytes) {
    bytes = 0;
    lock_count = 0;
    if (machine_ == nullptr || process == 0 || args == nullptr || locks == nullptr ||
        nargs == 0 || nargs > 2) {
        return 0;
    }
    const u32 window_bytes =
        tool_window != nullptr && tool_window[0] != '\0' ? text_length(tool_window) + 1 : 0;
    const u32 total = WBStartup_SIZEOF + args_bytes(args, nargs) + window_bytes;
    const u32 message = exec_->alloc_mem(total, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (message == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 args_at = message + WBStartup_SIZEOF;
    std::vector<HeldLock> held;
    auto give_up = [&]() {
        release_locks(held);
        exec_->free_mem(message, total);
        return 0u;
    };
    if (!put_args(args_at, args, nargs, held)) {
        return give_up();
    }
    u32 window_at = 0;
    if (window_bytes != 0) {
        window_at = message + total - window_bytes;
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
        return give_up();
    }
    for (const HeldLock& lock : held) {
        locks[lock_count++] = lock.lock;
    }
    bytes = total;
    return message;
}

bool Workbench::start_program(const char* name, u32 seglist, const char* home_dir,
                              const StartupArg* args, u32 nargs, const char* tool_window,
                              u32 stack_size) {
    if (!tools_.reserve()) {
        LogLine().text("workbench: no memory for another program").send();
        dos_->unload_seg(seglist);
        return false;
    }
    const u32 home_lock = dos_->lock_path(home_dir);
    if (home_lock == 0) {
        LogLine().text("workbench: cannot lock ").text(home_dir).send();
        dos_->unload_seg(seglist);
        return false;
    }
    u32 process = 0;
    if (!dos_->create_program_process(name, seglist, stack_size, home_lock, process)) {
        dos_->unlock_path(home_lock);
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
        record.lock_serials[i] = dos_->lock_serial(locks[i]);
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
    return start_program(tool_name, seglist, tool_dir, args, 2, window_title, icon.stack_size);
}

// Starts the system's Format tool for each of the disks, which it is told of
// as of a project: by a lock on the root of its volume, or by the name of its
// device when it holds none.
void Workbench::format_disks(const std::vector<u32>& icons) {
    constexpr char kDrawer[] = "SYS:System";
    constexpr char kTool[] = "Format";
    constexpr u32 kStack = 4096;
    for (const u32 id : icons) {
        const IconEntry* icon = find_icon(id);
        if (icon == nullptr || icon->drive == kNoVolume) {
            continue;
        }
        char disk[Dos::kMaxPath];
        copy_text(disk, sizeof disk, dos_->device_name(icon->drive));
        const u32 length = text_length(disk);
        copy_text(disk + length, sizeof disk - length, ":");
        const bool holds_volume = dos_->has_disk(icon->drive);
        const u32 seglist = dos_->load_seg("SYS:System/Format");
        if (seglist == 0) {
            show_error("cannot find", "SYS:System/Format", ERROR_OBJECT_NOT_FOUND);
            return;
        }
        const StartupArg args[2] = {{kDrawer, kTool},
                                    {holds_volume ? disk : nullptr, holds_volume ? "" : disk}};
        if (!start_program(kTool, seglist, kDrawer, args, 2, "", kStack)) {
            return;
        }
    }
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
        if (dos_->lock_serial(tool.locks[i]) == tool.lock_serials[i]) {
            dos_->unlock_path(tool.locks[i]);
        }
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

}
