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

constexpr char kLibraryName[] = "workbench.library";
constexpr char kIdString[] = "workbench 60.0 (Hombre)\r\n";
constexpr char kTaskName[] = "workbench.task";

// The workbench.task ROM module: the Resident at the tag, then a
// one-segment seglist for each way LoadWB starts it, a longword 0 and the
// code CreateProc begins the process at, BADDR(seglist) + 4. Kickstart 1.2
// LoadWB asks for the entry at 26, its -debug run for the one at 34, and
// 1.3 LoadWB for the one at 42.
constexpr u32 kTagOffset = 2;  // tag % 4 == 2, as LoadWB's shift asks
constexpr u32 kEntry12 = 26;
constexpr u32 kEntry12Debug = 34;
constexpr u32 kEntry13 = 42;
constexpr u32 kSeglistCode = 4;  // the code's offset within an entry
constexpr u32 kSeglistEntryBytes = 8;
constexpr u32 kTaskNameOffset = kEntry13 + kSeglistEntryBytes;
constexpr u32 kTaskModuleBytes = (kTaskNameOffset + sizeof kTaskName + 1) & ~1u;
constexpr u32 kTaskBlockBytes = kTagOffset + kTaskModuleBytes;
constexpr u32 kReturnFail = 20;
// The startup message of Kickstart 1.3 LoadWB after its Message: the BPTR
// of its path list, and the long that sets -debug, which no entry uses.
constexpr u32 kTaskMessagePath = 20;
constexpr u32 kTaskMessageDebug = 24;
static_assert(kTaskMessageDebug == kTaskMessagePath + sizeof(u32));

void write_seglist(Bus& b, u32 entry, u16 native_id) {
    b.w32(entry, 0);
    b.w16(entry + kSeglistCode, native::kALine | native_id);
    b.w16(entry + kSeglistCode + 2, native::kRts);
}

}  // namespace

void Workbench::make_task_resident(Exec& exec, u32 id_string) {
    const u32 block = exec.alloc_mem(kTaskBlockBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        LogLine().text("workbench: no memory for workbench.task").send();
        return;
    }
    m68k::Jit& jit = *machine_->jit;
    const u16 id12 = jit.add_native(WorkbenchNatives::start_task_12, this, "WorkbenchTask12");
    const u16 id13 = jit.add_native(WorkbenchNatives::start_task_13, this, "WorkbenchTask13");
    if (id12 == 0 || id13 == 0) {
        LogLine().text("workbench: no native ids for workbench.task").send();
        exec.free_mem(block, kTaskBlockBytes);
        return;
    }
    const u32 tag = block + kTagOffset;
    Bus b(*machine_);
    b.w16(tag + ndk::RT_MATCHWORD, ndk::RTC_MATCHWORD);
    b.w32(tag + ndk::RT_MATCHTAG, tag);
    b.w32(tag + ndk::RT_ENDSKIP, tag + kTaskModuleBytes);
    b.w8(tag + ndk::RT_FLAGS, 0);
    b.w8(tag + ndk::RT_VERSION, static_cast<u8>(kHombreLibVersion));
    b.w8(tag + ndk::RT_TYPE, ndk::NT_TASK);
    b.w8(tag + ndk::RT_PRI, 0);
    b.w32(tag + ndk::RT_NAME, tag + kTaskNameOffset);
    b.w32(tag + ndk::RT_IDSTRING, id_string);
    b.w32(tag + ndk::RT_INIT, 0);
    for (u32 i = 0; i < sizeof kTaskName; ++i) {
        b.w8(tag + kTaskNameOffset + i, static_cast<u8>(kTaskName[i]));
    }
    write_seglist(b, tag + kEntry12, id12);
    write_seglist(b, tag + kEntry12Debug, id12);
    write_seglist(b, tag + kEntry13, id13);
    if (!b.ok()) {
        LogLine().text("workbench: cannot write workbench.task").send();
        exec.free_mem(block, kTaskBlockBytes);
        return;
    }
    jit.flush();
    if (!exec.add_rom_resident(tag)) {
        exec.free_mem(block, kTaskBlockBytes);
    }
}

u32 Workbench::start_task_12() { return start(0, 0) == ndk::DOSTRUE ? 0 : kReturnFail; }

u32 Workbench::start_task_13() {
    const u32 task = exec_->this_task();
    Bus b(*machine_);
    if (task == 0 || b.r8(task + ndk::LN_TYPE) != ndk::NT_PROCESS) {
        return kReturnFail;
    }
    const u32 port = task + ndk::pr_MsgPort;
    u32 message = 0;
    while ((message = exec_->get_message(port)) == 0) {
        const u32 bit = b.r8(port + ndk::mp_SigBit);
        if (!b.ok() || bit >= 32 || exec_->wait_for(1u << bit, ~u64(0)) == 0) {
            return kReturnFail;
        }
    }
    const u32 path = b.r32(message + kTaskMessagePath);
    const u32 result = start(0, path) == ndk::DOSTRUE ? 0 : kReturnFail;
    exec_->reply_message(message);
    return result;
}

// --- the vectors ---------------------------------------------------------

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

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
    make_task_resident(exec, id_string);
    return true;
}

}
