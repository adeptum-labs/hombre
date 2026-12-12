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

#include "dos_internal.hpp"

namespace hombre {

namespace {

constexpr u8 SIGB_DOS = 8;
constexpr char kDosName[] = "dos.library";

constexpr char kPrompt[] = "%N.%S> ";

void new_list(Bus& b, u32 list) {
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
}

// What a hunk load allocated, so that a failed load can give it back.
struct SegmentTracker {
    Exec* exec;
    u32 addr[kMaxHunks];
    u32 bytes[kMaxHunks];
    u32 count;

    static u32 alloc(void* ctx, u32 bytes, u32 flags) {
        SegmentTracker& t = *static_cast<SegmentTracker*>(ctx);
        if (t.count == kMaxHunks) {
            return 0;
        }
        const u32 at = t.exec->alloc_mem(bytes, MEMF_PUBLIC | flags);
        if (at != 0) {
            t.addr[t.count] = at;
            t.bytes[t.count] = bytes;
            ++t.count;
        }
        return at;
    }

    void free_all() {
        while (count > 0) {
            --count;
            exec->free_mem(addr[count], bytes[count]);
        }
    }
};

struct DosFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr DosFunction kDosFunctions[] = {
    {dos_lvo::Open, DosOps::open, "Open"},
    {dos_lvo::Close, DosOps::close, "Close"},
    {dos_lvo::StartNotify, DosOps::start_notify, "StartNotify"},
    {dos_lvo::EndNotify, DosOps::end_notify, "EndNotify"},
    {dos_lvo::Read, DosOps::read, "Read"},
    {dos_lvo::Write, DosOps::write, "Write"},
    {dos_lvo::Input, DosOps::input, "Input"},
    {dos_lvo::Output, DosOps::output, "Output"},
    {dos_lvo::Seek, DosOps::seek, "Seek"},
    {dos_lvo::DeleteFile, DosOps::delete_file, "DeleteFile"},
    {dos_lvo::Rename, DosOps::rename_lvo, "Rename"},
    {dos_lvo::Lock, DosOps::lock, "Lock"},
    {dos_lvo::UnLock, DosOps::unlock, "UnLock"},
    {dos_lvo::DupLock, DosOps::dup_lock, "DupLock"},
    {dos_lvo::Examine, DosOps::examine, "Examine"},
    {dos_lvo::ExNext, DosOps::ex_next, "ExNext"},
    {dos_lvo::Info, DosOps::info, "Info"},
    {dos_lvo::CreateDir, DosOps::create_dir, "CreateDir"},
    {dos_lvo::CurrentDir, DosOps::current_dir, "CurrentDir"},
    {dos_lvo::IoErr, DosOps::io_err, "IoErr"},
    {dos_lvo::CreateProc, DosOps::create_proc, "CreateProc"},
    {dos_lvo::Exit, DosOps::exit, "Exit"},
    {dos_lvo::LoadSeg, DosOps::load_seg_lvo, "LoadSeg"},
    {dos_lvo::UnLoadSeg, DosOps::unload_seg, "UnLoadSeg"},
    {dos_lvo::SetComment, DosOps::set_comment, "SetComment"},
    {dos_lvo::SetProtection, DosOps::set_protection, "SetProtection"},
    {dos_lvo::SetOwner, DosOps::set_owner, "SetOwner"},
    {dos_lvo::DateStamp, DosOps::date_stamp, "DateStamp"},
    {dos_lvo::Delay, DosOps::delay, "Delay"},
    {dos_lvo::WaitForChar, DosOps::wait_for_char, "WaitForChar"},
    {dos_lvo::ParentDir, DosOps::parent_dir, "ParentDir"},
    {dos_lvo::IsInteractive, DosOps::is_interactive, "IsInteractive"},
    {dos_lvo::Execute, DosOps::execute_native, "Execute"},
    {dos_lvo::AllocDosObject, DosOps::alloc_dos_object, "AllocDosObject"},
    {dos_lvo::FreeDosObject, DosOps::free_dos_object, "FreeDosObject"},
    {dos_lvo::DoPkt, DosOps::do_pkt, "DoPkt"},
    {dos_lvo::SelectInput, DosOps::select_input, "SelectInput"},
    {dos_lvo::SelectOutput, DosOps::select_output, "SelectOutput"},
    {dos_lvo::FGetC, DosOps::fget_c, "FGetC"},
    {dos_lvo::FPutC, DosOps::fput_c, "FPutC"},
    {dos_lvo::UnGetC, DosOps::unget_c, "UnGetC"},
    {dos_lvo::FRead, DosOps::fread, "FRead"},
    {dos_lvo::FWrite, DosOps::fwrite, "FWrite"},
    {dos_lvo::FGets, DosOps::fgets, "FGets"},
    {dos_lvo::FPuts, DosOps::fputs, "FPuts"},
    {dos_lvo::VFWritef, DosOps::vfwritef, "VFWritef"},
    {dos_lvo::VFPrintf, DosOps::vfprintf, "VFPrintf"},
    {dos_lvo::Flush, DosOps::flush, "Flush"},
    {dos_lvo::SetVBuf, DosOps::set_vbuf, "SetVBuf"},
    {dos_lvo::DupLockFromFH, DosOps::dup_lock_from_fh, "DupLockFromFH"},
    {dos_lvo::OpenFromLock, DosOps::open_from_lock, "OpenFromLock"},
    {dos_lvo::ParentOfFH, DosOps::parent_of_fh, "ParentOfFH"},
    {dos_lvo::ExamineFH, DosOps::examine_fh, "ExamineFH"},
    {dos_lvo::SetFileDate, DosOps::set_file_date, "SetFileDate"},
    {dos_lvo::NameFromLock, DosOps::name_from_lock, "NameFromLock"},
    {dos_lvo::NameFromFH, DosOps::name_from_fh, "NameFromFH"},
    {dos_lvo::SplitName, DosOps::split_name, "SplitName"},
    {dos_lvo::SameLock, DosOps::same_lock, "SameLock"},
    {dos_lvo::SetMode, DosOps::set_mode, "SetMode"},
    {dos_lvo::ChangeMode, DosOps::change_mode, "ChangeMode"},
    {dos_lvo::ExAll, DosOps::ex_all, "ExAll"},
    {dos_lvo::SetFileSize, DosOps::set_file_size, "SetFileSize"},
    {dos_lvo::SetIoErr, DosOps::set_io_err_lvo, "SetIoErr"},
    {dos_lvo::Fault, DosOps::fault, "Fault"},
    {dos_lvo::PrintFault, DosOps::print_fault, "PrintFault"},
    {dos_lvo::ErrorReport, DosOps::error_report, "ErrorReport"},
    {dos_lvo::Cli, DosOps::cli, "Cli"},
    {dos_lvo::CreateNewProc, DosOps::create_new_proc, "CreateNewProc"},
    {dos_lvo::RunCommand, DosOps::run_command_native, "RunCommand"},
    {dos_lvo::GetConsoleTask, DosOps::get_console_task, "GetConsoleTask"},
    {dos_lvo::SetConsoleTask, DosOps::set_console_task, "SetConsoleTask"},
    {dos_lvo::GetFileSysTask, DosOps::get_file_sys_task, "GetFileSysTask"},
    {dos_lvo::SetFileSysTask, DosOps::set_file_sys_task, "SetFileSysTask"},
    {dos_lvo::GetArgStr, DosOps::get_arg_str, "GetArgStr"},
    {dos_lvo::SetArgStr, DosOps::set_arg_str, "SetArgStr"},
    {dos_lvo::FindCliProc, DosOps::find_cli_proc, "FindCliProc"},
    {dos_lvo::MaxCli, DosOps::max_cli, "MaxCli"},
    {dos_lvo::SetCurrentDirName, DosOps::set_current_dir_name, "SetCurrentDirName"},
    {dos_lvo::GetCurrentDirName, DosOps::get_current_dir_name, "GetCurrentDirName"},
    {dos_lvo::SetProgramName, DosOps::set_program_name, "SetProgramName"},
    {dos_lvo::GetProgramName, DosOps::get_program_name, "GetProgramName"},
    {dos_lvo::SendPkt, DosOps::send_pkt, "SendPkt"},
    {dos_lvo::WaitPkt, DosOps::wait_pkt, "WaitPkt"},
    {dos_lvo::ReplyPkt, DosOps::reply_pkt, "ReplyPkt"},
    {dos_lvo::AbortPkt, DosOps::abort_pkt, "AbortPkt"},
    {dos_lvo::SetProgramDir, DosOps::set_program_dir, "SetProgramDir"},
    {dos_lvo::GetProgramDir, DosOps::get_program_dir, "GetProgramDir"},
    {dos_lvo::SetPrompt, DosOps::set_prompt, "SetPrompt"},
    {dos_lvo::GetPrompt, DosOps::get_prompt, "GetPrompt"},
    {dos_lvo::SystemTagList, DosOps::system_tag_list, "SystemTagList"},
    {dos_lvo::AssignLock, DosOps::assign_lock, "AssignLock"},
    {dos_lvo::AssignLate, DosOps::assign_late, "AssignLate"},
    {dos_lvo::AssignPath, DosOps::assign_path, "AssignPath"},
    {dos_lvo::AssignAdd, DosOps::assign_add, "AssignAdd"},
    {dos_lvo::RemAssignList, DosOps::rem_assign_list, "RemAssignList"},
    {dos_lvo::DeviceProc, DosOps::device_proc, "DeviceProc"},
    {dos_lvo::GetDeviceProc, DosOps::get_device_proc, "GetDeviceProc"},
    {dos_lvo::FreeDeviceProc, DosOps::free_device_proc, "FreeDeviceProc"},
    {dos_lvo::LockDosList, DosOps::lock_dos_list, "LockDosList"},
    {dos_lvo::UnLockDosList, DosOps::unlock_dos_list, "UnLockDosList"},
    {dos_lvo::AttemptLockDosList, DosOps::attempt_lock_dos_list, "AttemptLockDosList"},
    {dos_lvo::RemDosEntry, DosOps::rem_dos_entry, "RemDosEntry"},
    {dos_lvo::AddDosEntry, DosOps::add_dos_entry, "AddDosEntry"},
    {dos_lvo::FindDosEntry, DosOps::find_dos_entry, "FindDosEntry"},
    {dos_lvo::MakeDosEntry, DosOps::make_dos_entry, "MakeDosEntry"},
    {dos_lvo::FreeDosEntry, DosOps::free_dos_entry, "FreeDosEntry"},
    {dos_lvo::Relabel, DosOps::relabel, "Relabel"},
    {dos_lvo::Inhibit, DosOps::inhibit, "Inhibit"},
    {dos_lvo::AddBuffers, DosOps::add_buffers, "AddBuffers"},
    {dos_lvo::NextDosEntry, DosOps::next_dos_entry, "NextDosEntry"},
    {dos_lvo::IsFileSystem, DosOps::is_file_system, "IsFileSystem"},
    {dos_lvo::CompareDates, DosOps::compare_dates, "CompareDates"},
    {dos_lvo::DateToStr, DosOps::date_to_str, "DateToStr"},
    {dos_lvo::StrToDate, DosOps::str_to_date, "StrToDate"},
    {dos_lvo::NewLoadSeg, DosOps::load_seg_lvo, "NewLoadSeg"},
    {dos_lvo::FindSegment, DosOps::find_segment, "FindSegment"},
    {dos_lvo::CheckSignal, DosOps::check_signal, "CheckSignal"},
    {dos_lvo::ReadArgs, DosOps::read_args, "ReadArgs"},
    {dos_lvo::FindArg, DosOps::find_arg, "FindArg"},
    {dos_lvo::ReadItem, DosOps::read_item, "ReadItem"},
    {dos_lvo::StrToLong, DosOps::str_to_long, "StrToLong"},
    {dos_lvo::MatchFirst, DosOps::match_first, "MatchFirst"},
    {dos_lvo::MatchNext, DosOps::match_next, "MatchNext"},
    {dos_lvo::MatchEnd, DosOps::match_end, "MatchEnd"},
    {dos_lvo::ParsePattern, DosOps::parse_pattern, "ParsePattern"},
    {dos_lvo::MatchPattern, DosOps::match_pattern, "MatchPattern"},
    {dos_lvo::FreeArgs, DosOps::free_args, "FreeArgs"},
    {dos_lvo::FilePart, DosOps::file_part, "FilePart"},
    {dos_lvo::PathPart, DosOps::path_part, "PathPart"},
    {dos_lvo::AddPart, DosOps::add_part, "AddPart"},
    {dos_lvo::SetVar, DosOps::set_var, "SetVar"},
    {dos_lvo::GetVar, DosOps::get_var, "GetVar"},
    {dos_lvo::DeleteVar, DosOps::delete_var_lvo, "DeleteVar"},
    {dos_lvo::FindVar, DosOps::find_var_lvo, "FindVar"},
    {dos_lvo::WriteChars, DosOps::write_chars, "WriteChars"},
    {dos_lvo::PutStr, DosOps::put_str, "PutStr"},
    {dos_lvo::VPrintf, DosOps::vprintf, "VPrintf"},
    {dos_lvo::ParsePatternNoCase, DosOps::parse_pattern_nc, "ParsePatternNoCase"},
    {dos_lvo::MatchPatternNoCase, DosOps::match_pattern_nc, "MatchPatternNoCase"},
    {dos_lvo::SameDevice, DosOps::same_device, "SameDevice"},
    {dos_lvo::ExAllEnd, DosOps::ex_all_end, "ExAllEnd"},
};

}

bool Dos::refresh_overlays(Bus& b) {
    if (overlays_resolving_ || overlay_count_ == 0 ||
        (overlays_current_ && overlays_names_seen_ == names_changed_ &&
         overlays_ram_seen_ == ram_.dir_changes())) {
        return b.ok();
    }
    overlays_resolving_ = true;
    bool resolved_all = true;
    for (u32 i = 0; i < overlay_count_; ++i) {
        overlays_[i].present = false;
    }
    for (u32 i = 0; i < overlay_count_; ++i) {
        Overlay& o = overlays_[i];
        u8 vol = kVolDf0;
        char resolved[kMaxPath];
        u32 error = 0;
        if (!DosOps::resolve(*this, b, o.dir, vol, resolved, error, 0, 0, true)) {
            // Only a name that resolved is kept: a failure may have a cause
            // the counts do not follow.
            resolved_all = false;
            continue;
        }
        DirEntry entry{};
        if (DosOps::fs_find(*this, vol, resolved, entry) == 0 && entry.is_dir) {
            o.present = true;
            o.volume = vol;
            copy_cstr(o.path, resolved, kMaxPath);
        }
    }
    overlays_resolving_ = false;
    overlays_current_ = resolved_all && b.ok();
    overlays_names_seen_ = names_changed_;
    overlays_ram_seen_ = ram_.dir_changes();
    return b.ok();
}

bool Dos::add_rom_overlay(const char* dir, const RomFile* files, u32 count) {
    if (dir == nullptr || files == nullptr || overlay_count_ >= kMaxOverlays ||
        count > kMaxOverlayFiles || length_of(dir) >= kMaxPath) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        if (files[i].name == nullptr || files[i].name[0] == '\0' ||
            length_of(files[i].name) > kMaxComponent ||
            (files[i].data == nullptr && files[i].size != 0)) {
            return false;
        }
    }
    Overlay& o = overlays_[overlay_count_];
    o = Overlay{};
    copy_cstr(o.dir, dir, kMaxPath);
    o.count = count;
    for (u32 i = 0; i < count; ++i) {
        copy_cstr(o.files[i].name, files[i].name, sizeof o.files[i].name);
        o.files[i].data = files[i].data;
        o.files[i].size = files[i].size;
        o.files[i].key = kOverlayKeyBase + overlay_count_ * kMaxOverlayFiles + i;
    }
    ++overlay_count_;
    overlays_current_ = false;
    if (m_ == nullptr) {
        return true;
    }
    Bus b(*m_);
    return refresh_overlays(b);
}

u8 Dos::console_for_process(u32 process) const { return context_for(process).console; }

void Dos::set_context_error(const ProcContext& p, u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, code);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, code);
    }
}

u32 Dos::task_array_at(u32 cli) const {
    return cli_blocks_[(cli - 1) / kClisPerBlock] + ((cli - 1) % kClisPerBlock + 1) * 4;
}

u32 Dos::stack_size_of(const ProcContext& p) const {
    return p.stack_bytes != 0 ? p.stack_bytes : kStackBytes;
}

Dos::ProcContext* Dos::claim_process() {
    u32 index = 1;
    while (index < procs_.size() && (procs_[index].used || procs_[index].claimed)) {
        ++index;
    }
    // The index has room for every place, so a claimed one needs no more.
    if (!procs_.reserve(index) || !proc_index_.reserve(procs_.size())) {
        DosOps::log_no_memory_for("process");
        return nullptr;
    }
    ProcContext& p = procs_[index];
    p = ProcContext{};
    p.index = index;
    p.claimed = true;
    return &p;
}

u32 Dos::claim_cli_number() {
    // Number 1, bit 0, is the boot shell's.
    u32 word = 0;
    while (word < cli_used_.size() && cli_used_[word] == ~u64{0}) {
        ++word;
    }
    const u32 bit =
        word < cli_used_.size() ? static_cast<u32>(__builtin_ctzll(~cli_used_[word])) : 0;
    const u32 number = word * 64 + bit + 1;
    bool room = word < cli_used_.size() || cli_used_.push_back(0);
    // A number past the last block's brings the next block with it, which
    // goes at the end of rn_CliList and stays.
    while (room && (number - 1) / kClisPerBlock >= cli_blocks_.size()) {
        constexpr u32 kBytes = kCliNodeBytes + kTaskArrayEntries * 4;
        const u32 node = cli_blocks_.reserve(cli_blocks_.size() + 1)
                             ? exec_->raw_alloc(kBytes, MEMF_PUBLIC | MEMF_CLEAR)
                             : 0;
        room = node != 0;
        if (room) {
            Bus b(*m_);
            const u32 array = node + kCliNodeBytes;
            b.w32(node + kCliNodeFirst, cli_blocks_.size() * kClisPerBlock + 1);
            b.w32(node + kCliNodeArray, array);
            b.w32(array, kClisPerBlock);
            // Programs walk the list under Forbid.
            const ForbidScope forbidding(*exec_);
            const u32 list = root_ + rn_CliList;
            const u32 last = b.r32(list + MLH_TAILPRED);
            b.w32(node + LN_SUCC, list + MLH_TAIL);
            b.w32(node + LN_PRED, last);
            b.w32(last + LN_SUCC, node);
            b.w32(list + MLH_TAILPRED, node);
            (void)cli_blocks_.push_back(array);
        }
    }
    if (!room) {
        LogLine().text("dos: no memory for CLI number ").dec(number).send();
        return 0;
    }
    cli_used_[word] |= u64{1} << bit;
    return number;
}

void Dos::release_process(ProcContext& p) {
    if (p.used) {
        proc_index_.erase(p.process, p.index);
    }
    if (p.cli_number != 0) {
        cli_used_[(p.cli_number - 1) / 64] &= ~(u64{1} << (p.cli_number - 1) % 64);
    }
    const u32 index = p.index;
    p = ProcContext{};
    p.index = index;
}

u32 Dos::open_nil(u32 owner) {
    if (m_ == nullptr) {
        return 0;
    }
    const i64 slot = DosOps::free_handle(*this);
    if (slot < 0) {
        DosOps::log_no_memory_for("file handle");
        return 0;
    }
    Bus b(*m_);
    DosOps::open_slot(*this, static_cast<u32>(slot),
                      DosOps::make_file_slot(Stream::Nil, DirEntry{}, "", owner));
    DosOps::init_handle(*this, b, static_cast<u32>(slot), false);
    if (!b.ok()) {
        DosOps::close_slot(*this, static_cast<u32>(slot));
        return 0;
    }
    return DosOps::handle_bptr(*this, static_cast<u32>(slot));
}

bool Dos::open_console_handles(u8 console, u32& in_fh, u32& out_fh) {
    in_fh = 0;
    out_fh = 0;
    if (m_ == nullptr || console >= kMaxConsoles) {
        return false;
    }
    u32 slots[2] = {};
    Bus b(*m_);
    for (u32 found = 0; found < 2; ++found) {
        const i64 slot = DosOps::free_handle(*this);
        if (slot < 0) {
            DosOps::log_no_memory_for("file handle");
            if (found != 0) {
                DosOps::close_slot(*this, slots[0]);
            }
            return false;
        }
        slots[found] = static_cast<u32>(slot);
        DosOps::open_slot(*this, slots[found],
                          DosOps::make_file_slot(Stream::Console, DirEntry{}, "", 0, false,
                                                 console));
        DosOps::init_handle(*this, b, slots[found], true);
    }
    if (!b.ok()) {
        for (u32 slot : slots) {
            DosOps::close_handle(*this, DosOps::handle_bptr(*this, slot));
        }
        return false;
    }
    in_fh = DosOps::handle_bptr(*this, slots[0]);
    out_fh = DosOps::handle_bptr(*this, slots[1]);
    return true;
}

void Dos::defer_free(u32 at, u32 bytes) {
    if (deferred_.size() >= kMaxDeferred) {
        LogLine().text("dos: deferred free list full").send();
        return;
    }
    deferred_.push_back(DeferredFree{at, bytes});
}

void Dos::drain_deferred() {
    // A patch on FreeMem may defer more frees.
    std::vector<DeferredFree> due;
    due.swap(deferred_);
    for (const DeferredFree& entry : due) {
        if (exec_ != nullptr && entry.addr != 0) {
            exec_->free_mem(entry.addr, entry.bytes);
        }
    }
}

bool Dos::build_process(const NewProcess& spec, u32& process_out, u32& cli_number) {
    process_out = 0;
    cli_number = 0;
    if (m_ == nullptr) {
        return false;
    }
    ProcContext* const claimed = claim_process();
    if (claimed == nullptr) {
        set_context_error(cur(), ERROR_NO_FREE_STORE);
        return false;
    }
    ProcContext& p = *claimed;
    const u32 index = p.index;
    u32 cli = 0;
    if (spec.cli) {
        cli = claim_cli_number();
        if (cli == 0) {
            release_process(p);
            set_context_error(cur(), ERROR_NO_FREE_STORE);
            return false;
        }
        p.cli_number = cli;
    }
    const char* name = spec.name != nullptr ? spec.name : "";
    const char* args = spec.args != nullptr ? spec.args : "";
    const u32 stack_bytes = spec.stack_bytes < 1024 ? 1024 : spec.stack_bytes;
    const u32 name_len = length_of(name);
    const u32 args_off = align4(pr_SIZEOF + name_len + 1);
    const u32 process_bytes = args_off + kMaxArgs + 2;
    constexpr u32 kCliBlockBytes = cli_SIZEOF + 4 * 260;
    Bus b(*m_);
    ProcContext& parent = spec.parent != 0 ? context_for(spec.parent) : cur();
    const u32 parent_cli = b.r32(parent.process + pr_CLI);
    const u32 parent_dir = b.r32(parent.process + pr_CurrentDir);
    const u32 parent_home = b.r32(parent.process + pr_HomeDir);
    const u32 parent_cos = b.r32(parent.process + pr_COS);
    p.console = spec.console != kNoConsole ? spec.console : parent.console;
    u32 process = exec_->alloc_mem(process_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 cli_at = spec.cli ? exec_->alloc_mem(kCliBlockBytes, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    u32 stack = exec_->alloc_mem(stack_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 input = spec.input;
    u32 output = spec.output;
    u32 current_dir = spec.current_dir;
    u32 home_dir = spec.home_dir;
    bool close_input = spec.close_input;
    bool close_output = spec.close_output;
    u32 created_input = 0;
    u32 created_console_in = 0;
    u32 created_console_out = 0;
    // Whether it is memory that the making of the process ran out of.
    bool no_memory = false;
    auto rollback = [&]() -> bool {
        if (created_input != 0) {
            DosOps::close_handle(*this, created_input);
        }
        if (created_console_in != 0) {
            DosOps::close_handle(*this, created_console_in);
        }
        if (created_console_out != 0) {
            DosOps::close_handle(*this, created_console_out);
        }
        DosOps::free_paths(*this, p);
        if (spec.current_dir == 0 && current_dir != 0) {
            DosOps::free_user_lock(*this, current_dir);
        }
        if (spec.home_dir == 0 && home_dir != 0) {
            DosOps::free_user_lock(*this, home_dir);
        }
        if (stack != 0) {
            exec_->free_mem(stack, stack_bytes);
        }
        if (cli_at != 0) {
            exec_->free_mem(cli_at, kCliBlockBytes);
        }
        if (process != 0) {
            exec_->free_mem(process, process_bytes);
        }
        release_process(p);
        if (no_memory) {
            set_context_error(cur(), ERROR_NO_FREE_STORE);
        }
        return false;
    };
    if (process == 0 || (spec.cli && cli_at == 0) || stack == 0) {
        no_memory = true;
        return rollback();
    }
    put_string(b, process + pr_SIZEOF, name);
    const u32 args_at = process + args_off;
    u32 length = length_of(args);
    if (length > kMaxArgs) {
        return rollback();
    }
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
        b.w8(args_at + i, static_cast<u8>(args[i]));
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length] = '\n';
        b.w8(args_at + length, '\n');
        ++length;
    }
    b.w8(args_at + length, 0);
    p.input[length] = '\0';
    p.input_length = length;
    p.input_pos = 0;
    if (spec.console != kNoConsole) {
        u32 console_in = 0;
        u32 console_out = 0;
        if (!open_console_handles(spec.console, console_in, console_out)) {
            no_memory = true;
            return rollback();
        }
        created_console_in = console_in;
        created_console_out = console_out;
        input = console_in;
        output = console_out;
        close_input = true;
        close_output = true;
    }
    if (input == 0) {
        created_input = open_nil(0);
        input = created_input;
        close_input = true;
        if (input == 0) {
            no_memory = true;
            return rollback();
        }
    }
    if (output == 0) {
        output = parent_cos;
        close_output = false;
    }
    constexpr u32 kPathNodeBytes = 8;
    for (u32 i = 0; i < parent.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(*this, parent.path_locks[i]);
        if (slot < 0) {
            continue;
        }
        const Dos::LockSlot& l = lock_slots_[slot];
        u32 lock_bptr = 0;
        if (!DosOps::alloc_user_lock(*this, b, l.path, l.entry, SHARED_LOCK, lock_bptr, 0)) {
            return rollback();
        }
        const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            DosOps::free_user_lock(*this, lock_bptr);
            no_memory = true;
            return rollback();
        }
        b.w32(node, 0);
        b.w32(node + 4, lock_bptr);
        p.path_locks[p.path_count] = lock_bptr;
        p.path_nodes[p.path_count] = node;
        ++p.path_count;
    }
    for (u32 i = 0; i + 1 < p.path_count; ++i) {
        b.w32(p.path_nodes[i], p.path_nodes[i + 1] >> 2);
    }
    if (current_dir == 0 && parent_dir != 0) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_dir);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, current_dir,
                                     0)) {
            current_dir = 0;
        }
    }
    if (home_dir == 0 && parent_home != 0) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_home);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, home_dir,
                                     0)) {
            home_dir = 0;
        }
    }

    b.w8(process + LN_TYPE, NT_PROCESS);
    b.w8(process + LN_PRI, static_cast<u8>(spec.priority));
    b.w32(process + LN_NAME, process + pr_SIZEOF);
    const u32 port = process + pr_MsgPort;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + MP_FLAGS, PA_SIGNAL);
    b.w8(port + MP_SIGBIT, SIGB_DOS);
    b.w32(port + MP_SIGTASK, process);
    new_list(b, port + MP_MSGLIST);
    b.w32(process + pr_TaskNum, cli);
    b.w32(process + pr_StackSize, stack_bytes);
    b.w32(process + pr_StackBase, (stack + stack_bytes) >> 2);
    b.w32(process + TC_SPLOWER, stack);
    b.w32(process + TC_SPUPPER, stack + stack_bytes);
    b.w32(process + pr_Result2, 0);
    b.w32(process + pr_CurrentDir, current_dir);
    b.w32(process + pr_HomeDir, home_dir);
    b.w32(process + pr_CIS, input);
    b.w32(process + pr_COS, output);
    b.w32(process + pr_FileSystemTask, port_[boot_vol_]);
    b.w32(process + pr_CLI, cli_at >> 2);
    new_list(b, process + pr_LocalVars);
    b.w32(process + pr_Arguments, args_at);
    const u32 top = stack + stack_bytes;
    b.w32(top - 4, stack_bytes);
    b.w32(process + pr_ReturnAddr, top - 4);
    b.w32(process + TC_SPREG, top - 4);

    char set_text[260];
    char prompt_text[260];
    char command_text[260];
    set_text[0] = '\0';
    copy_cstr(prompt_text, kPrompt, sizeof prompt_text);
    copy_cstr(command_text, spec.command_name != nullptr ? spec.command_name : "",
              sizeof command_text);
    if (cli_at != 0) {
        if (parent_cli != 0) {
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_SetName), set_text,
                                    sizeof set_text);
            char parent_prompt[260];
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_Prompt), parent_prompt,
                                    sizeof parent_prompt);
            if (parent_prompt[0] != '\0') {
                copy_cstr(prompt_text, parent_prompt, sizeof prompt_text);
            }
        }
        const u32 set_name_at = cli_at + cli_SIZEOF;
        const u32 prompt_at = set_name_at + 260;
        const u32 command_name_at = prompt_at + 260;
        const u32 command_file_at = command_name_at + 260;
        put_bstr(b, set_name_at, set_text, 255);
        put_bstr(b, prompt_at, prompt_text, 255);
        put_bstr(b, command_name_at, command_text, 255);
        put_bstr(b, command_file_at, "", 0);
        b.w32(cli_at + cli_Result2, 0);
        b.w32(cli_at + cli_SetName, set_name_at >> 2);
        b.w32(cli_at + cli_CommandDir, p.path_count != 0 ? p.path_nodes[0] >> 2 : 0);
        b.w32(cli_at + cli_ReturnCode, 0);
        b.w32(cli_at + cli_CommandName, command_name_at >> 2);
        b.w32(cli_at + cli_FailLevel, kFailLevel);
        b.w32(cli_at + cli_Prompt, prompt_at >> 2);
        b.w32(cli_at + cli_StandardInput, input);
        b.w32(cli_at + cli_CurrentInput, input);
        b.w32(cli_at + cli_CommandFile, command_file_at >> 2);
        b.w32(cli_at + cli_Interactive, spec.interactive ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_Background, spec.background ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_CurrentOutput, output);
        b.w32(cli_at + cli_DefaultStack, stack_bytes / 4);
        b.w32(cli_at + cli_StandardOutput, output);
        // The command owns its code while cli_Module holds it, so a program
        // can hand it to a process it starts by clearing the field.
        b.w32(cli_at + cli_Module, spec.free_seglist ? spec.seglist : 0);
        p.command_name = command_name_at;
        p.prompt = prompt_at;
        p.set_name = set_name_at;
    }
    if (!b.ok()) {
        return rollback();
    }

    const u32 entry = spec.entry != 0 ? spec.entry
                                     : (spec.seglist != 0 ? (spec.seglist << 2) + 4 : 0);
    if (spec.start && entry == 0) {
        return rollback();
    }
    p.used = true;
    p.process = process;
    (void)proc_index_.add(process, index);
    p.cli = cli_at;
    p.args = args_at;
    p.stack = stack;
    p.running = spec.start;
    p.exited = false;
    p.exit_code = 0;
    p.seglist = spec.seglist;
    p.free_seglist = spec.free_seglist;
    p.first_link = spec.seglist != 0 ? b.r32(spec.seglist << 2) : 0;
    p.cli_number = cli;
    p.process_bytes = process_bytes;
    p.cli_bytes = spec.cli ? kCliBlockBytes : 0;
    p.stack_bytes = stack_bytes;
    p.in_handle = input;
    p.out_handle = output;
    p.close_input = close_input;
    p.close_output = close_output;
    p.shell_console = spec.console != kNoConsole;
    m_->cpu.d[0] = length;
    m_->cpu.a[0] = args_at;
    // A process that does not own its seglist shares its starter's code, so
    // it ends with the command that started it.
    const bool detached = spec.seglist != 0 && spec.free_seglist;
    if (spec.start && exec_->spawn(process, entry, 0, detached) == 0) {
        no_memory = true;
        return rollback();
    }
    // A process with code of its own is a program of its own; one that
    // shares its starter's code belongs to the starter's program.
    if (spec.start && spec.seglist != 0) {
        exec_->begin_program(process, spec.seglist, detached);
    }

    // A handle handed over with its close flag becomes the new process's, so
    // the parent's command cleanup leaves it open.
    auto take_handle = [&](u32 handle, bool close) {
        if (handle == 0 || !close) {
            return;
        }
        const i64 slot = DosOps::handle_slot(*this, handle);
        if (slot > static_cast<i64>(kConsoleOut)) {
            files_[slot].owner = index + 1;
        }
    };
    if (spec.console == kNoConsole) {
        take_handle(spec.input, close_input);
        take_handle(spec.output, close_output);
    }
    if (spec.current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, spec.current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    } else if (current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (home_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, home_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (cli != 0) {
        b.w32(task_array_at(cli), port);
    }
    process_out = process;
    cli_number = cli;
    return b.ok();
}

bool Dos::spawn_process(const NewProcess& spec, u32& process, u32& cli_number) {
    return build_process(spec, process, cli_number);
}

bool Dos::create_shell_process(u8 console, u32& process, u32& cli_number) {
    process = 0;
    cli_number = 0;
    if (m_ == nullptr || console >= kMaxConsoles || procs_.size() == 0 ||
        procs_[0].process == 0) {
        return false;
    }
    NewProcess spec{};
    spec.name = "HombreShell";
    spec.stack_bytes = kStackBytes;
    spec.args = "";
    spec.command_name = "HombreShell";
    spec.cli = true;
    spec.console = console;
    spec.start = false;
    spec.interactive = true;
    spec.background = false;
    spec.parent = procs_[0].process;
    return build_process(spec, process, cli_number);
}

void Dos::process_ended(u32 task, bool self) {
    if (m_ == nullptr) {
        return;
    }
    drain_deferred();
    const i32 found = proc_index_.find(task);
    if (found <= 0) {
        return;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    Bus b(*m_);
    char name[kMaxName];
    name[0] = '\0';
    const u32 name_at = b.r32(p.process + LN_NAME);
    if (name_at != 0) {
        b.string(name_at, name, sizeof name);
    }
    u32 rc = 0;
    if (p.exited) {
        rc = p.exit_code;
    } else if (self) {
        rc = m_->cpu.d[0];
    }
    if (p.cli_number != 0) {
        LogLine().text("dos: CLI ").dec(p.cli_number).text(" ended, returned ").dec(rc).send();
    } else {
        LogLine().text("dos: process ").text(name).text(" ended, returned ").dec(rc).send();
    }
    u32 current_dir = 0;
    u32 home_dir = 0;
    u32 cis = 0;
    u32 cos = 0;
    m_->mem.read32(p.process + pr_CurrentDir, current_dir);
    m_->mem.read32(p.process + pr_HomeDir, home_dir);
    m_->mem.read32(p.process + pr_CIS, cis);
    m_->mem.read32(p.process + pr_COS, cos);
    DosOps::cleanup_command(*this, p.process, current_dir, home_dir, cis, cos,
                            index + 1);
    // The owner goes to the next process in this slot.
    DosOps::end_args_of(*this, index + 1, !self);
    // cleanup_command keeps the process's current directory and home
    // directory locks for this: they go only if the process owns them.
    const i64 dir_slot = DosOps::lock_slot(*this, current_dir);
    if (dir_slot >= 0 && lock_slots_[dir_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, current_dir);
    }
    // The home directory lock belongs to the process and goes with it.
    const i64 home_slot = DosOps::lock_slot(*this, home_dir);
    if (home_slot >= 0 && lock_slots_[home_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, home_dir);
    }
    // A shell's console handles live as long as a process still uses them as
    // its pr_CIS or pr_COS; the close passes to that process.
    auto other_user = [&](u32 handle, bool& as_input) -> ProcContext* {
        as_input = false;
        for (u32 i = 0; i < procs_.size(); ++i) {
            ProcContext& q = procs_[i];
            if (i == index || !q.used) {
                continue;
            }
            u32 q_in = 0;
            u32 q_out = 0;
            m_->mem.read32(q.process + pr_CIS, q_in);
            m_->mem.read32(q.process + pr_COS, q_out);
            if (q_in == handle) {
                as_input = true;
                return &q;
            }
            if (q_out == handle) {
                return &q;
            }
        }
        return nullptr;
    };
    auto pass_on = [&](u32 handle) {
        bool as_input = false;
        ProcContext* user = p.shell_console ? other_user(handle, as_input) : nullptr;
        if (user == nullptr) {
            return false;
        }
        if (as_input) {
            user->close_input = true;
        } else {
            user->close_output = true;
        }
        return true;
    };
    if (p.close_input && p.in_handle != 0 && !pass_on(p.in_handle)) {
        DosOps::close_handle(*this, p.in_handle);
    }
    if (p.close_output && p.out_handle != 0 && !pass_on(p.out_handle)) {
        DosOps::close_handle(*this, p.out_handle);
    }
    DosOps::free_paths(*this, p);
    if (p.free_seglist && p.seglist != 0) {
        // A command that put another seglist in cli_Module, or cut the link
        // out of its first segment, keeps that code for the processes it
        // started: only what cli_Module still holds is unloaded.
        u32 module = p.seglist;
        u32 link_now = p.first_link;
        if (p.cli_bytes != 0) {
            m_->mem.read32(p.cli + cli_Module, module);
            m_->mem.read32(p.seglist << 2, link_now);
            if (module != p.seglist || link_now != p.first_link) {
                exec_->detach_tasks_of(p.process);
            }
            if (link_now != p.first_link && module == p.seglist) {
                module = 0;
            }
        }
        if (module != 0) {
            DosOps::unload(*this, module);
        }
    }
    if (p.cli_number != 0) {
        b.w32(task_array_at(p.cli_number), 0);
    }
    if (p.cli_bytes != 0) {
        exec_->free_mem(p.cli, p.cli_bytes);
    }
    if (p.stack_bytes != 0) {
        if (self) {
            defer_free(p.stack, p.stack_bytes);
        } else {
            exec_->free_mem(p.stack, p.stack_bytes);
        }
    }
    if (p.process_bytes != 0) {
        if (self) {
            defer_free(p.process, p.process_bytes);
        } else {
            exec_->free_mem(p.process, p.process_bytes);
        }
    }
    release_process(p);
}

u32 Dos::start_background(const char* path, const char* args) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return 0;
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        return 0;
    }
    const u32 input = open_nil(0);
    if (input == 0) {
        unload_seg(seglist);
        return 0;
    }
    // The output of the shell that starts it, shared: the shell keeps it
    // open after the process ends.
    u32 output = 0;
    if (cur().process != 0) {
        m_->mem.read32(cur().process + pr_COS, output);
    }
    NewProcess spec{};
    spec.name = path;
    spec.seglist = seglist;
    spec.free_seglist = true;
    spec.stack_bytes = kStackBytes;
    spec.input = input;
    spec.output = output;
    spec.close_input = true;
    spec.close_output = false;
    spec.args = args;
    spec.command_name = path;
    spec.cli = true;
    Bus b(*m_);
    spec.home_dir = DosOps::program_dir_lock(*this, b, path, cur().process);
    u32 process = 0;
    u32 cli = 0;
    if (!spawn_process(spec, process, cli)) {
        DosOps::free_user_lock(*this, spec.home_dir);
        close_redirection(input);
        unload_seg(seglist);
        return 0;
    }
    (void)process;
    return cli;
}

bool Dos::init(Machine& m, Exec& exec, const AdfVolume& volume, ConsoleWrite out, void* ctx) {
    Drives drives;
    drives.volume[0] = &volume;
    return init(m, exec, drives, out, ctx);
}

// The volume node of a drive: filled for the disk it holds, cleared when it
// holds none.
void Dos::write_volume_node(Bus& b, u32 i) {
    const u32 node = volume_node_[i];
    const u32 name_at = node + DosList_SIZEOF;
    if (!drives_[i].has_disk) {
        b.w32(node + dol_Type, 0);
        b.w32(node + dol_Task, 0);
        b.w32(node + dol_Name, 0);
        return;
    }
    const AdfVolume& disk = drives_[i].volume;
    u8 root_buf[amiga_fs_detail::block_bytes];
    const u8* root_block = amiga_fs_detail::block_at(disk, disk.root_block, root_buf);
    b.w32(node + dol_Type, DLT_VOLUME);
    b.w32(node + dol_Task, port_[i]);
    for (u32 k = 0; k < 3; ++k) {
        // The volume's creation date, longs 121 to 123 of the root block.
        b.w32(node + dol_VolumeDate + k * 4,
              root_block != nullptr ? amiga_fs_detail::long_at(root_block, 121 + k) : 0);
    }
    b.w32(node + dol_DiskType, ID_DOS_DISK | disk.dos_type);
    put_bstr(b, name_at, disk.name, 30);
    b.w32(node + dol_Name, name_at >> 2);
}

bool Dos::replace_disk(u32 drive, const AdfVolume* volume, bool not_dos) {
    return drive < kFloppyDrives && swap_disk(drive, volume, not_dos);
}

// The change of a drive's disk, for a floppy or a partition: replace_disk
// above, and what Inhibit does.
bool Dos::swap_disk(u32 drive, const AdfVolume* volume, bool not_dos) {
    if (m_ == nullptr || drive >= kMaxDrives) {
        return false;
    }
    const u8 vol = static_cast<u8>(drive);
    // The volume list changes with the disk, under its locks; where nothing
    // may wait for them, only while nobody holds one.
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks,
                    exec_->may_wait() ? LockWait::Block : LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, true, set); })) {
        return false;
    }
    // What the old disk had locked or open goes: a program that still holds
    // them finds the handles dead.
    for (u32 i = 0; i < lock_slots_.size(); ++i) {
        LockSlot& l = lock_slots_[i];
        if (l.used && l.entry.volume == vol) {
            l.used = false;
            l.owner = 0;
            l.exclusive = false;
        }
    }
    for (u32 i = kConsoleOut + 1; i < files_.size(); ++i) {
        if (files_[i].stream == Stream::File && files_[i].entry.volume == vol) {
            DosOps::close_slot(*this, i);
        }
    }
    anchors_.remove_if([this, vol](AnchorSlot& a) {
        if (a.cur_entry.volume != vol) {
            return false;
        }
        DosOps::release_anchor_slot(*this, a);
        return true;
    });
    notifies_.remove_if([vol](const NotifySlot& n) { return n.vol == vol; });

    Drive& d = drives_[drive];
    const bool readable =
        volume != nullptr && (volume->image != nullptr || volume->source.read != nullptr);
    d.has_disk = readable;
    d.not_dos = !readable && not_dos;
    d.inhibited = false;
    d.volume = readable ? *volume : AdfVolume{};
    Bus b(*m_);
    write_volume_node(b, drive);
    DosOps::relink_dos_list(*this, b);
    ++disk_serial_[drive];
    if (readable) {
        LogLine().text("dos: ").text(d.info.device).text(": disk changed to ")
            .text(d.volume.name).send();
    } else if (d.not_dos) {
        LogLine().text("dos: ").text(d.info.device).text(": not a DOS disk").send();
    } else {
        LogLine().text("dos: ").text(d.info.device).text(": disk removed").send();
    }
    return b.ok();
}

bool Dos::disk_change_possible() const {
    if (m_ == nullptr || exec_->may_wait()) {
        return true;
    }
    u32 semaphores[3];
    const u32 count = DosOps::dos_list_semaphores(*this, LDF_ALL | LDF_ENTRY | LDF_DELETE,
                                                  semaphores);
    return std::all_of(semaphores, semaphores + count,
                       [this](u32 lock) { return exec_->semaphore_free(lock); });
}

bool Dos::init(Machine& m, Exec& exec, const Drives& drives, ConsoleWrite out, void* ctx) {
    m_ = nullptr;
    exec_ = &exec;
    for (u32 i = 0; i < kMaxDrives; ++i) {
        const AdfVolume* disk = drives.volume[i];
        const bool readable =
            disk != nullptr && (disk->image != nullptr || disk->source.read != nullptr);
        Drive& drive = drives_[i];
        drive = Drive{};
        if (i >= kFloppyDrives && (!readable || drives.info[i].device[0] == '\0')) {
            continue;
        }
        drive.info = drives.info[i];
        drive.info.device[kMaxComponent] = '\0';
        if (drive.info.device[0] == '\0') {
            const char floppy_name[] = {'D', 'F', static_cast<char>('0' + i), '\0'};
            copy_cstr(drive.info.device, floppy_name, sizeof drive.info.device);
        }
        if (readable) {
            drive.has_disk = true;
            drive.volume = *disk;
        } else if (i < kFloppyDrives) {
            drive.not_dos = drives.not_dos[i];
        }
    }
    ram_.reset();
    for (ConsoleBinding& c : consoles_) {
        c = ConsoleBinding{};
    }
    set_console(0, out, nullptr, nullptr, ctx);
    base_ = 0;
    bcpl_stub_ = 0;
    // The tables start over, each at the size it has on a boot.
    procs_.reset();
    proc_index_ = AddrIndex{};
    cli_used_ = NothrowArray<u64>{};
    cli_blocks_ = NothrowArray<u32>{};
    files_.reset();
    handle_chunks_ = GuestChunks{};
    lock_slots_.reset();
    lock_chunks_ = GuestChunks{};
    if (!procs_.reserve(0) || !proc_index_.reserve(1) || !cli_used_.push_back(1) ||
        !cli_blocks_.reserve(1) || !files_.reserve(kBlockHandles - 1) ||
        !lock_slots_.reserve(kBlockLocks - 1)) {
        return false;
    }
    for (Overlay& o : overlays_) {
        o = Overlay{};
    }
    overlay_count_ = 0;
    overlays_resolving_ = false;
    overlays_current_ = false;
    for (LockSlot& l : assign_lock_slots_) {
        l.used = false;
        l.owner = 0;
    }
    assigns_.clear();
    arg_blocks_.clear();
    anchors_.clear();
    for (u32& act : unknown_pkt_actions_) {
        act = 0;
    }
    unknown_pkt_count_ = 0;
    notifies_.clear();
    user_entries_.clear();
    residents_.clear();
    for (u32& serial : disk_serial_) {
        serial = 0;
    }
    for (u32& buffers : buffers_) {
        buffers = kDefaultBuffers;
    }
    notify_reply_port_ = 0;
    now_ticks_ = nullptr;
    deferred_.clear();
    const u32 boot = DosOps::pick_boot_volume(*this);
    if (m.jit == nullptr || m.mem.base == nullptr || boot == kMaxDrives) {
        return false;
    }
    boot_vol_ = static_cast<u8>(boot);
    const AdfVolume& volume = drives_[boot_vol_].volume;

    // From chip memory, which fills from the bottom: a file handle's BPTR
    // keeps a generation count in its top byte, so the handle table must
    // lie in the first 16 MiB.
    block_ = exec.alloc_mem(kBlockBytes, MEMF_CHIP | MEMF_PUBLIC | MEMF_CLEAR);
    if (block_ == 0) {
        return false;
    }
    if (static_cast<u64>(block_) + kBlockBytes > (static_cast<u64>(kHandleBptrMask) + 1) << 2) {
        exec.free_mem(block_, kBlockBytes);
        block_ = 0;
        return false;
    }
    m_ = &m;
    exec.set_message_hook(MessageHook{&DosOps::take_message, this});
    root_ = block_ + kRootAt;
    for (u32 i = 0; i < kMaxDrives; ++i) {
        volume_node_[i] = block_ + kVolumeAt + i * kVolumeBytes;
        device_node_[i] = block_ + kDeviceAt + i * kDeviceBytes;
        port_[i] = block_ + kPortAt + i * kPortBytes;
    }
    ram_volume_node_ = block_ + kRamVolumeAt;
    ram_device_node_ = block_ + kRamDeviceAt;
    ram_port_ = block_ + kRamPortAt;
    ProcContext& proc = procs_[0];
    proc.used = true;
    proc.process = block_ + kProcessAt;
    proc.cli = block_ + kCliAt;
    proc.set_name = block_ + kSetNameAt;
    proc.prompt = block_ + kPromptAt;
    proc.command_name = block_ + kCommandNameAt;
    handle_chunks_.reset(block_ + kHandlesAt, kBlockHandles, fh_SIZEOF);
    lock_chunks_.reset(block_ + kLocksAt, kBlockLocks, fl_SIZEOF);
    (void)cli_blocks_.push_back(block_ + kTaskArrayAt);
    (void)proc_index_.add(block_ + kProcessAt, 0);
    assign_locks_ = block_ + kAssignLocksAt;
    proc.args = block_ + kArgsAt;
    proc.stack = block_ + kStackAt;

    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const DosFunction& f : kDosFunctions) {
        vectors_[f.lvo / LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    base_ = exec.make_native_library(kDosName, kHombreLibVersion, vectors_, kVectors, this,
                                     dl_SIZEOF, slots_);
    if (base_ == 0) {
        exec.free_mem(block_, kBlockBytes);
        m_ = nullptr;
        return false;
    }
    // Without Forbid in LockDosList, as on AmigaOS, a task that walks the
    // list under Forbid alone waits for its writers instead.
    (void)exec.add_forbid_gate(ForbidGate{"the DOS list", &DosOps::forbid_gate_semaphores, this});

    ram_.init(RamFs::Store{
        this,
        DosOps::ram_alloc,
        DosOps::ram_free,
        DosOps::ram_read,
        DosOps::ram_write,
        DosOps::ram_now,
    });

    Bus b(m);
    const u32 info = block_ + kInfoAt;
    const u32 tasks = block_ + kTaskArrayAt;
    put_string(b, block_ + kIdStringAt, kIdString);
    b.w16(base_ + LIB_REVISION, kHombreLibRevision);
    b.w32(base_ + LIB_IDSTRING, block_ + kIdStringAt);
    b.w32(base_ + dl_Root, root_);

    // RootNode, DosInfo and the volume's node.
    b.w32(root_ + rn_TaskArray, tasks >> 2);
    b.w32(root_ + rn_Info, info >> 2);
    // The first block of CLI numbers is the list's first node.
    const u32 cli_node = block_ + kCliNodeAt;
    new_list(b, root_ + rn_CliList);
    b.w32(cli_node + LN_SUCC, root_ + rn_CliList + MLH_TAIL);
    b.w32(cli_node + LN_PRED, root_ + rn_CliList);
    b.w32(root_ + rn_CliList + MLH_HEAD, cli_node);
    b.w32(root_ + rn_CliList + MLH_TAILPRED, cli_node);
    b.w32(cli_node + kCliNodeFirst, 1);
    b.w32(cli_node + kCliNodeArray, tasks);
    b.w32(tasks, Dos::kClisPerBlock);
    b.w32(tasks + 4, proc.process + pr_MsgPort);
    b.w32(info + di_DevInfo, volume_node_[boot_vol_] >> 2);
    // A node a program adds to the list stays when the program is ended.
    exec.add_kept_list(info + di_DevInfo, true);
    exec.watch_semaphore(info + di_DevLock);
    exec.watch_semaphore(info + di_EntryLock);
    exec.watch_semaphore(info + di_DeleteLock);
    put_bstr(b, block_ + kStartupDeviceAt, kStartupDevice, sizeof kStartupDevice - 1);
    // A volume node for each disk, a device node for each drive in use and a
    // port for each slot.
    for (u32 i = 0; i < kMaxDrives; ++i) {
        write_volume_node(b, i);
        if (DosOps::has_device(*this, i)) {
            const u32 device = device_node_[i];
            b.w32(device + dol_Type, DLT_DEVICE);
            b.w32(device + dol_Task, port_[i]);
            put_bstr(b, device + DosList_SIZEOF, drives_[i].info.device, kMaxComponent);
            b.w32(device + dol_Name, (device + DosList_SIZEOF) >> 2);
            if (i >= kFloppyDrives && drives_[i].info.has_env) {
                const u32 startup = block_ + kStartupAt + (i - kFloppyDrives) * kStartupBytes;
                const u32 env_at = startup + FileSysStartupMsg_SIZEOF;
                b.w32(startup + fssm_Unit, drives_[i].info.unit);
                b.w32(startup + fssm_Device, (block_ + kStartupDeviceAt) >> 2);
                b.w32(startup + fssm_Environ, env_at >> 2);
                for (u32 k = 0; k < envec::longs; ++k) {
                    b.w32(env_at + k * 4, drives_[i].info.env[k]);
                }
                b.w32(device + dol_Startup, startup >> 2);
            }
        }
        // The file system ports, which nothing sends to.
        b.w8(port_[i] + LN_TYPE, NT_MSGPORT);
        new_list(b, port_[i] + MP_MSGLIST);
    }
    b.w32(ram_volume_node_ + dol_Type, DLT_VOLUME);
    b.w32(ram_volume_node_ + dol_Task, ram_port_);
    const RamFs::Date& ram_date = ram_.node(0).date;
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Days, ram_date.days);
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Minute, ram_date.minute);
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Tick, ram_date.tick);
    b.w32(ram_volume_node_ + dol_DiskType, ID_DOS_DISK);
    put_bstr(b, block_ + kRamVolumeNameAt, "Ram Disk", 30);
    b.w32(ram_volume_node_ + dol_Name, (block_ + kRamVolumeNameAt) >> 2);
    b.w32(ram_device_node_ + dol_Type, DLT_DEVICE);
    b.w32(ram_device_node_ + dol_Task, ram_port_);
    put_bstr(b, block_ + kRamDeviceNameAt, "RAM", 30);
    b.w32(ram_device_node_ + dol_Name, (block_ + kRamDeviceNameAt) >> 2);

    b.w8(ram_port_ + LN_TYPE, NT_MSGPORT);
    new_list(b, ram_port_ + MP_MSGLIST);

    // The shell Process and its CLI.
    put_string(b, block_ + kProcessNameAt, kProcessName);
    b.w8(proc.process + LN_TYPE, NT_PROCESS);
    b.w32(proc.process + LN_NAME, block_ + kProcessNameAt);
    b.w8(proc.process + TC_STATE, TS_RUN);
    b.w32(proc.process + TC_SIGALLOC, 0xFFFF);
    new_list(b, proc.process + TC_MEMENTRY);
    const u32 port = proc.process + pr_MsgPort;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + MP_SIGBIT, SIGB_DOS);
    b.w32(port + MP_SIGTASK, proc.process);
    new_list(b, port + MP_MSGLIST);
    b.w32(proc.process + pr_TaskNum, 1);
    b.w32(proc.process + pr_StackSize, kStackBytes);
    b.w32(proc.process + pr_StackBase, (proc.stack + kStackBytes) >> 2);
    b.w32(proc.process + TC_SPLOWER, proc.stack);
    b.w32(proc.process + TC_SPUPPER, proc.stack + kStackBytes);
    b.w32(proc.process + pr_CIS, handle_chunks_.address(kConsoleIn) >> 2);
    b.w32(proc.process + pr_COS, handle_chunks_.address(kConsoleOut) >> 2);
    b.w32(proc.process + pr_FileSystemTask, port_[boot_vol_]);
    b.w32(proc.process + pr_CLI, proc.cli >> 2);
    new_list(b, proc.process + pr_LocalVars);

    char set_name[32];
    u32 n = 0;
    for (; volume.name[n] != '\0' && n < 30; ++n) {
        set_name[n] = volume.name[n];
    }
    set_name[n++] = ':';
    set_name[n] = '\0';
    put_bstr(b, proc.set_name, set_name, 31);
    put_bstr(b, proc.prompt, kPrompt, sizeof kPrompt - 1);
    put_bstr(b, block_ + kCommandFileAt, "", 0);
    put_bstr(b, proc.command_name, "", 0);
    b.w32(proc.cli + cli_SetName, proc.set_name >> 2);
    b.w32(proc.cli + cli_CommandName, proc.command_name >> 2);
    b.w32(proc.cli + cli_FailLevel, kFailLevel);
    b.w32(proc.cli + cli_Prompt, proc.prompt >> 2);
    b.w32(proc.cli + cli_StandardInput, b.r32(proc.process + pr_CIS));
    b.w32(proc.cli + cli_CurrentInput, b.r32(proc.process + pr_CIS));
    b.w32(proc.cli + cli_CommandFile, (block_ + kCommandFileAt) >> 2);
    b.w32(proc.cli + cli_Interactive, DOSTRUE);
    b.w32(proc.cli + cli_CurrentOutput, b.r32(proc.process + pr_COS));
    b.w32(proc.cli + cli_DefaultStack, kStackBytes / 4);
    b.w32(proc.cli + cli_StandardOutput, b.r32(proc.process + pr_COS));
    proc.cli_number = 1;
    proc.in_handle = b.r32(proc.process + pr_CIS);
    proc.out_handle = b.r32(proc.process + pr_COS);
    proc.close_input = false;
    proc.close_output = false;

    // The console streams.
    files_[kConsoleIn] = DosOps::make_file_slot(Stream::Console, DirEntry{}, "");
    files_[kConsoleOut] = DosOps::make_file_slot(Stream::Console, DirEntry{}, "");
    DosOps::init_handle(*this, b, kConsoleIn, true);
    DosOps::init_handle(*this, b, kConsoleOut, true);

    // Default assigns for the standard directories present on the volume.
    struct DefaultAssign {
        const char* name;
        const char* path;
    };
    constexpr DefaultAssign kDefaultAssigns[] = {
        {"SYS", ""},           {"C", "C"},               {"S", "S"},
        {"L", "L"},            {"LIBS", "LIBS"},         {"DEVS", "DEVS"},
        {"FONTS", "FONTS"},    {"LOCALE", "LOCALE"},     {"KEYMAPS", "KEYMAPS"},
        {"PRINTERS", "PRINTERS"}, {"ENVARC", "Prefs/Env-Archive"},
    };
    for (const DefaultAssign& def : kDefaultAssigns) {
        DirEntry entry{};
        if (DosOps::fs_find(*this, boot_vol_, def.path, entry) != 0 || !entry.is_dir) {
            continue;
        }
        char lock_path[kMaxPath];
        if (def.path[0] == '\0') {
            lock_path[0] = '\0';
        } else if (same_name(def.name, length_of(def.name), "ENVARC")) {
            DirEntry prefs{};
            if (DosOps::fs_find(*this, boot_vol_, "Prefs", prefs) == 0 && prefs.is_dir) {
                u32 p = 0;
                for (u32 i = 0; prefs.name[i] != '\0' && p + 2 < kMaxPath; ++i) {
                    lock_path[p++] = prefs.name[i];
                }
                lock_path[p++] = '/';
                for (u32 i = 0; entry.name[i] != '\0' && p + 1 < kMaxPath; ++i) {
                    lock_path[p++] = entry.name[i];
                }
                lock_path[p] = '\0';
            } else {
                copy_cstr(lock_path, def.path, kMaxPath);
            }
        } else {
            copy_cstr(lock_path, entry.name, kMaxPath);
        }
        bool table_full = false;
        if (!DosOps::add_default_assign(*this, b, def.name, lock_path, entry, table_full)) {
            if (table_full) {
                break;
            }
            m_ = nullptr;
            return false;
        }
    }

    DosOps::relink_dos_list(*this, b);
    if (!b.ok() || (!ram_defaults_deferred_ && !add_ram_defaults())) {
        m_ = nullptr;
        return false;
    }

    // A BCPL command's initial A5 points at this native, so that its first
    // jump through A5 ends it cleanly instead of running address 0.
    const u16 bcpl_id = m.jit->add_native(DosOps::bcpl_program, this, "BCPL");
    if (bcpl_id != 0) {
        const u32 stub = exec.alloc_mem(4, MEMF_CHIP | MEMF_PUBLIC);
        if (stub != 0) {
            b.w16(stub, static_cast<u16>(native::kALine | bcpl_id));
            b.w16(stub + 2, native::kRts);
            if (b.ok()) {
                bcpl_stub_ = stub;
            } else {
                exec.free_mem(stub, 4);
            }
        }
    }
    exec.set_this_task(proc.process);
    exec.set_segment_loader(SegmentLoader{DosOps::load_segment, this});
    exec.set_task_end_hook(DosOps::task_ended, this);
    notify_reply_port_ = exec.create_port();
    if (notify_reply_port_ == 0) {
        m_ = nullptr;
        return false;
    }
    exec.set_reply_handler(notify_reply_port_, DosOps::notify_reply, this);
    exec.add_program_keeper(DosOps::keep_notify_requests, this);
    return true;
}

bool Dos::add_ram_defaults() {
    if (m_ == nullptr) {
        return false;
    }
    Bus b(*m_);
    LockSet locks(*exec_);
    DosOps::list_change_locks(*this, false, locks);
    if (!locks.acquire()) {
        return false;
    }
    struct RamDefault {
        const char* drawer;
        const char* assign;  // nullptr for none
    };
    constexpr RamDefault kDefaults[] = {
        {"T", "T"}, {"Env", "ENV"}, {"Clipboards", nullptr}};
    u32 env_node = RamFs::kNone;
    bool env_made = false;
    for (const RamDefault& def : kDefaults) {
        u32 node = RamFs::kNone;
        const bool made = ram_.find_path(def.drawer, node) != 0;
        if (made && ram_.create_dir(0, def.drawer, node) != 0) {
            return false;
        }
        if (def.assign == nullptr) {
            continue;
        }
        if (same_name(def.assign, length_of(def.assign), "ENV")) {
            env_node = node;
            env_made = made;
        }
        bool table_full = false;
        if (DosOps::find_assign(*this, def.assign, length_of(def.assign)) == nullptr &&
            !DosOps::add_default_assign(*this, b, def.assign, def.drawer,
                                        DosOps::ram_entry(*this, node), table_full)) {
            return false;
        }
    }
    DosOps::relink_dos_list(*this, b);
    locks.release();
    if (!b.ok()) {
        return false;
    }
    // The saved variables, unless a script made ENV: and so filled it.
    DirEntry envarc_dir{};
    if (env_made &&
        DosOps::fs_find(*this, boot_vol_, "Prefs/Env-Archive", envarc_dir) == 0 &&
        envarc_dir.is_dir) {
        bool copy_failed = false;
        DosOps::copy_envarc_dir(*this, "Prefs/Env-Archive", env_node, 0, copy_failed);
    }
    return true;
}

u32 Dos::load_seg(const char* path) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::LoadSeg)];
    if (m_ != nullptr && exec_ != nullptr && path != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(path);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(path).text(" to a patch").send();
            return 0;
        }
        const CallResult c = exec_->call_patched(s, kLoadSeg, base_, args_of<kLoadSeg>(copy));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return load_seg_body(path);
}

// body of: LoadSeg load_seg load_seg_lvo
u32 Dos::load_seg_body(const char* path) {
    if (m_ == nullptr || path == nullptr) {
        return 0;
    }
    Bus b(*m_);
    char name[kMaxName];
    u32 length = 0;
    while (path[length] != '\0') {
        if (++length == kMaxName) {
            DosOps::set_io_err(*this, b, ERROR_INVALID_COMPONENT_NAME);
            return 0;
        }
    }
    for (u32 i = 0; i <= length; ++i) {
        name[i] = path[i];
    }
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            DosOps::set_io_err(*this, b, error);
        }
        return 0;
    }
    if (entry.is_dir) {
        DosOps::set_io_err(*this, b, ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    const u32 file_size = DosOps::fs_size(*this, entry);
    if (file_size == 0) {
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    // The file is read into guest memory for the loader and dropped after.
    const u32 file = exec_->raw_alloc(file_size, MEMF_PUBLIC);
    if (file == 0) {
        DosOps::set_io_err(*this, b, ERROR_NO_FREE_STORE);
        return 0;
    }
    u32 got = 0;
    if (DosOps::fs_read(*this, entry, 0, m_->mem.base + file, file_size, got) != 0) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_NOT_A_DOS_DISK);
        return 0;
    }
    // A file that does not start with HUNK_HEADER is no executable; one
    // that does but fails to load is a bad one.
    u32 magic = 0;
    if (got < 4 || !m_->mem.read32(file, magic) || magic != hunk_detail::kHunkHeader) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    SegmentTracker tracker{exec_, {}, {}, 0};
    u32 seglist = 0;
    const HunkError loaded = hunk_load(m_->mem.base + file, got, m_->mem,
                                       HunkAllocator{SegmentTracker::alloc, &tracker}, seglist);
    exec_->raw_free(file, file_size);
    if (loaded != HunkError::Ok) {
        tracker.free_all();
        DosOps::set_io_err(*this, b,
                           loaded == HunkError::OutOfMemory ? ERROR_NO_FREE_STORE : ERROR_BAD_HUNK);
        return 0;
    }
    m_->jit->flush();
    return seglist;
}

Dos::FileInfo Dos::file_info(const char* name) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(unlock))) {
        return file_info_through_patches(name);
    }
    return file_info_body(name);
}

// body of: Examine file_info
Dos::FileInfo Dos::file_info_body(const char* name) {
    FileInfo info;
    DirEntry entry{};
    info.kind = DosOps::find_named(*this, name, entry);
    if (info.kind != TargetKind::File && info.kind != TargetKind::Dir) {
        return info;
    }
    DosOps::FsMeta meta{};
    const u32 error = DosOps::fs_meta(*this, entry, meta);
    if (error != 0) {
        set_last_error(error);
        return FileInfo{};
    }
    info.protection = meta.protection;
    info.size = info.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    info.blocks = meta.num_blocks;
    info.days = meta.days;
    info.minutes = meta.minute;
    info.ticks = meta.tick;
    __builtin_memcpy(info.comment, meta.comment, sizeof info.comment);
    return info;
}

Dos::Target Dos::examine(const char* name) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(unlock))) {
        return examine_through_patches(name);
    }
    return examine_body(name);
}

// body of: Examine examine
Dos::Target Dos::examine_body(const char* name) {
    DirEntry entry{};
    Target target;
    target.kind = DosOps::find_named(*this, name, entry);
    target.size = target.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    return target;
}

bool Dos::list_dir(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                   void* ctx, u32& error) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& ex_next = slots_[slot_of(dos_lvo::ExNext)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(ex_next) ||
         exec_->patched(unlock))) {
        return list_dir_through_patches(name, visit, ctx, error);
    }
    return list_dir_body(name, visit, ctx, error);
}

// body of: ExNext list_dir
bool Dos::list_dir_body(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                        void* ctx, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct Visit {
        void (*fn)(void* ctx, const char* name, bool is_dir);
        void* ctx;
    } v{visit, ctx};
    auto collect = [](void* at, const DirEntry& entry) {
        const Visit* visitor = static_cast<const Visit*>(at);
        if (visitor->fn != nullptr) {
            visitor->fn(visitor->ctx, entry.name, entry.is_dir);
        }
    };
    const u32 err = DosOps::fs_list(*this, vol, resolved, collect, &v);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    set_last_error(0);
    return true;
}

bool Dos::examine_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Examine)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExamine, base_, args_of<kExamine>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::examine_impl(*this, b, lock, fib);
}

bool Dos::ex_next_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::ExNext)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExNext, base_, args_of<kExNext>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::ex_next_impl(*this, b, lock, fib);
}

bool Dos::info_lock(u32 lock, u32 id) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Info)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kInfo, base_, args_of<kInfo>(lock, id));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::fill_info_data(*this, b, lock, id);
}

Dos::Target Dos::examine_through_patches(const char* name) {
    Target target;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return target;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return target;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return target;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return target;
    }
    target.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                  : type > 0                    ? TargetKind::Dir
                                                : TargetKind::File;
    target.size = target.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    return b.ok() ? target : Target{};
}

Dos::FileInfo Dos::file_info_through_patches(const char* name) {
    FileInfo info;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return info;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return info;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return info;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return info;
    }
    info.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                : type > 0                    ? TargetKind::Dir
                                              : TargetKind::File;
    if (info.kind == TargetKind::VolumeRoot) {
        return info;
    }
    info.protection = b.r32(fib + fib_Protection);
    info.size = info.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    info.blocks = b.r32(fib + fib_NumBlocks);
    info.days = b.r32(fib + fib_DateStamp + ds_Days);
    info.minutes = b.r32(fib + fib_DateStamp + ds_Minute);
    info.ticks = b.r32(fib + fib_DateStamp + ds_Tick);
    b.string(fib + fib_Comment, info.comment, sizeof info.comment);
    return b.ok() ? info : FileInfo{};
}

bool Dos::list_dir_through_patches(const char* name,
                                   void (*visit)(void* ctx, const char* name, bool is_dir),
                                   void* ctx, u32& error) {
    error = 0;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    bool ok = fib != 0;
    if (!ok) {
        error = ERROR_NO_FREE_STORE;
        LogLine().text("dos: no memory to list ").text(name).text(" through a patch").send();
    } else {
        ok = examine_lock(lock, fib);
    }
    while (ok) {
        if (!ex_next_lock(lock, fib)) {
            const u32 err = last_error(exec_->this_task());
            if (err != 0 && err != ERROR_NO_MORE_ENTRIES) {
                error = err;
                ok = false;
            }
            break;
        }
        Bus b(*m_);
        char entry[108];
        const bool named = b.string(fib + fib_FileName, entry, sizeof entry);
        const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
        if (!named || !b.ok()) {
            ok = false;
            break;
        }
        if (visit != nullptr) {
            visit(ctx, entry, type > 0);
        }
    }
    unlock_path(lock);
    if (!ok) {
        if (error == 0) {
            error = last_error(exec_->this_task());
        }
        set_last_error(error);
        return false;
    }
    set_last_error(0);
    return true;
}

u32 Dos::lock_path(const char* name) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Lock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return 0;
        }
        const CallResult c =
            exec_->call_patched(s, kLock, base_, args_of<kLock>(copy, SHARED_LOCK));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return lock_path_body(name);
}

// body of: Lock lock_path
u32 Dos::lock_path_body(const char* name) {
    if (m_ == nullptr || name == nullptr) {
        return 0;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return 0;
    }
    u32 lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, resolved, entry, SHARED_LOCK, lock)) {
        return 0;
    }
    return lock;
}

bool Dos::unlock_path(u32 lock) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kUnLock, base_, args_of<kUnLock>(lock));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return unlock_path_body(lock);
}

// body of: UnLock unlock_path
bool Dos::unlock_path_body(u32 lock) {
    if (m_ == nullptr) {
        return false;
    }
    return DosOps::free_user_lock(*this, lock);
}

bool Dos::volume_usage(const char* name, u32& blocks, u32& used) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Info)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        VolumeInfo info;
        const bool found = volume_info(name, info);
        blocks = info.blocks;
        used = info.used;
        return found;
    }
    return volume_usage_body(name, blocks, used);
}

// body of: Info volume_usage
bool Dos::volume_usage_body(const char* name, u32& blocks, u32& used) {
    VolumeInfo info;
    const bool found = volume_info(name, info);
    blocks = info.blocks;
    used = info.used;
    return found;
}

bool Dos::volume_info(const char* name, VolumeInfo& out) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& info = slots_[slot_of(dos_lvo::Info)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(info) || exec_->patched(unlock))) {
        return volume_info_through_patches(name, out);
    }
    return volume_info_body(name, out);
}

// body of: Info volume_info
bool Dos::volume_info_body(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    if (m_ == nullptr || name == nullptr) {
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    DirEntry entry{};
    const u32 err = DosOps::fs_find(*this, vol, resolved, entry);
    if (err != 0) {
        if (b.ok()) {
            set_last_error(err);
        }
        return false;
    }
    DosOps::volume_blocks(*this, entry, out.blocks, out.used);
    u32 node = 0;
    if (entry.volume == kVolRam) {
        out.block_bytes = 512;
        node = ram_volume_node_;
    } else if (entry.volume == kVolRomFonts) {
        out.block_bytes = 512;
    } else {
        out.block_bytes = drives_[entry.volume].volume.ffs ? 512 : 488;
        node = volume_node_[entry.volume];
    }
    out.writable = DosOps::writable(*this, entry.volume);
    if (node != 0) {
        out.days = b.r32(node + dol_VolumeDate + ds_Days);
        out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
        out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
    }
    return b.ok();
}

bool Dos::volume_info_through_patches(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return false;
    }
    GuestArgs args(*exec_);
    const u32 id = args.buffer(id_SIZEOF);
    if (id == 0) {
        LogLine().text("dos: no memory to ask the volume of ").text(name).send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return false;
    }
    const bool informed = info_lock(lock, id);
    Bus b(*m_);
    bool ok = informed;
    if (ok) {
        out.blocks = b.r32(id + id_NumBlocks);
        out.used = b.r32(id + id_NumBlocksUsed);
        out.block_bytes = b.r32(id + id_BytesPerBlock);
        out.writable = b.r32(id + id_DiskState) == ID_VALIDATED;
        // The function has no word for the date; the lock names the volume
        // node that keeps it.
        const u32 volume = b.r32((lock << 2) + fl_Volume);
        if (volume != 0) {
            const u32 node = volume << 2;
            out.days = b.r32(node + dol_VolumeDate + ds_Days);
            out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
            out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
        }
        ok = b.ok();
    }
    unlock_path(lock);
    return ok;
}

void Dos::unload_seg(u32 seglist) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::UnLoadSeg)];
    if (m_ != nullptr && exec_ != nullptr && seglist != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kUnLoadSeg, base_, args_of<kUnLoadSeg>(seglist));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    unload_seg_body(seglist);
}

// body of: UnLoadSeg unload_seg
void Dos::unload_seg_body(u32 seglist) {
    if (m_ != nullptr && seglist != 0) {
        DosOps::unload(*this, seglist);
    }
}

bool Dos::create_native_process(const char* name, u32 stack_bytes, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.stack_bytes = stack_bytes;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

bool Dos::create_program_process(const char* name, u32 seglist, u32 stack_bytes,
                                 u32 current_dir, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.seglist = seglist;
    spec.free_seglist = false;
    spec.stack_bytes = stack_bytes;
    spec.current_dir = current_dir;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

void Dos::end_process(u32 process) {
    if (m_ != nullptr && process != 0) {
        process_ended(process, false);
    }
}

bool Dos::read_file(const char* name, u8* data, u32 capacity, u32& got, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& read = slots_[slot_of(dos_lvo::Read)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && data != nullptr &&
        (exec_->patched(open) || exec_->patched(read) || exec_->patched(close))) {
        return read_file_through_patches(name, data, capacity, got, error);
    }
    return read_file_body(name, data, capacity, got, error);
}

// body of: Open read_file
bool Dos::read_file_body(const char* name, u8* data, u32 capacity, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    if (!DosOps::locate_readable(*this, name, entry, error)) {
        return false;
    }
    const u32 size = DosOps::fs_size(*this, entry);
    if (size > capacity) {
        error = ERROR_OBJECT_TOO_LARGE;
        set_last_error(error);
        return false;
    }
    u32 read = 0;
    const u32 err = DosOps::fs_read(*this, entry, 0, data, size, read);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    got = read;
    return true;
}

bool Dos::read_head(const char* name, u8* data, u32 bytes) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& read = slots_[slot_of(dos_lvo::Read)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && data != nullptr &&
        (exec_->patched(open) || exec_->patched(read) || exec_->patched(close))) {
        return read_head_through_patches(name, data, bytes);
    }
    return read_head_body(name, data, bytes);
}

// body of: Open read_head
bool Dos::read_head_body(const char* name, u8* data, u32 bytes) {
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    u32 error = 0;
    u32 read = 0;
    return DosOps::locate_readable(*this, name, entry, error) &&
           DosOps::fs_size(*this, entry) >= bytes &&
           DosOps::fs_read(*this, entry, 0, data, bytes, read) == 0 && read == bytes;
}

bool Dos::read_file_through_patches(const char* name, u8* data, u32 capacity, u32& got,
                                    u32& error) {
    got = 0;
    error = 0;
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    bool ok = true;
    bool too_large = false;
    u32 total = 0;
    for (;;) {
        const bool full = total == capacity;
        u8 beyond = 0;
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, full ? &beyond : data + total, full ? 1 : capacity - total, n,
                         step_error)) {
            error = step_error;
            ok = false;
            break;
        }
        if (n == 0) {
            break;
        }
        if (full) {
            too_large = true;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    if (too_large) {
        error = ERROR_OBJECT_TOO_LARGE;
    }
    if (too_large || !ok) {
        set_last_error(error);
        return false;
    }
    got = total;
    return true;
}

bool Dos::read_head_through_patches(const char* name, u8* data, u32 bytes) {
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        return false;
    }
    bool ok = true;
    u32 total = 0;
    while (total < bytes) {
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, data + total, bytes - total, n, step_error) || n == 0) {
            ok = false;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    return ok;
}

bool Dos::write_file(const char* name, const u8* data, u32 bytes, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& write = slots_[slot_of(dos_lvo::Write)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    const FunctionSlot& remove = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (data != nullptr || bytes == 0) &&
        (exec_->patched(open) || exec_->patched(write) || exec_->patched(close) ||
         exec_->patched(remove))) {
        return write_file_through_patches(name, data, bytes, error);
    }
    return write_file_body(name, data, bytes, error);
}

// body of: Open write_file
bool Dos::write_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || (data == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (vol != kVolRam) {
        error = DosOps::write_disk_file(*this, vol, resolved, data, bytes);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char parent[kMaxPath];
    const char* leaf = nullptr;
    DosOps::split_parent_and_leaf(resolved, parent, leaf);
    u32 parent_node = RamFs::kNone;
    const u32 p_err = ram_.find_path(parent, parent_node);
    if (p_err != 0) {
        error = p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
        set_last_error(error);
        return false;
    }
    if (!ram_.node(parent_node).is_dir) {
        error = ERROR_DIR_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    u32 existing = RamFs::kNone;
    if (ram_.find(parent_node, leaf, existing) == 0 &&
        DosOps::ram_denies(*this, existing, DosOps::kFibfWrite)) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 c_err = ram_.create_file(parent_node, leaf, node);
    if (c_err != 0) {
        error = c_err;
        set_last_error(error);
        return false;
    }
    const u32 w_err = ram_.write(node, 0, data, bytes);
    if (w_err != 0) {
        error = w_err;
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::write_file_through_patches(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    const u32 fh = open_redirection(name, true, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    const bool written = bytes == 0 || write_handle(fh, data, bytes);
    close_redirection(fh);
    if (!written) {
        error = last_error(exec_->this_task());
        // A file that cannot be written to its end is not left behind.
        u32 ignored = 0;
        delete_file(name, ignored);
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::replace_file(const char* name, const u8* data, u32 bytes, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& write = slots_[slot_of(dos_lvo::Write)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    const bool through_patches =
        exec_ != nullptr &&
        (exec_->patched(open) || exec_->patched(write) || exec_->patched(close));
    const bool ok = replace_file_body(name, data, bytes, error);
    if (!ok && through_patches && error == 0) {
        error = last_error(exec_->this_task());
    }
    return ok;
}

// body of: Open replace_file
bool Dos::replace_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    const Target old = examine(name);
    std::vector<u8> kept(old.kind == TargetKind::File ? old.size : 0);
    u32 got = 0;
    u32 ignored = 0;
    const bool restore = old.kind == TargetKind::File &&
                         (old.size == 0 || read_file(name, kept.data(), old.size, got, ignored));
    if (write_file(name, data, bytes, error)) {
        return true;
    }
    if (restore) {
        write_file(name, kept.data(), got, ignored);
        set_last_error(error);
    }
    return false;
}

bool Dos::delete_file(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kDeleteFile, base_, args_of<kDeleteFile>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return delete_file_body(name, error);
}

// body of: DeleteFile delete_file
bool Dos::delete_file_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (DosOps::overlay_file_for_change(*this, vol, resolved) != nullptr) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    if (vol != kVolRam) {
        error = DosOps::delete_disk_object(*this, vol, resolved, false);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 f_err = ram_.find_path(resolved, node);
    if (f_err != 0) {
        error = f_err;
        set_last_error(error);
        return false;
    }
    if (node == 0 || ram_.node(node).is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    const u32 r_err = ram_.remove(node);
    if (r_err != 0) {
        error = r_err;
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::delete_object(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kDeleteFile, base_, args_of<kDeleteFile>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return delete_object_body(name, error);
}

// body of: DeleteFile delete_object
bool Dos::delete_object_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::delete_resolved(*this, vol, resolved);
    return DosOps::end_public(*this, error);
}

bool Dos::rename_path(const char* from, const char* to, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Rename)];
    if (m_ != nullptr && exec_ != nullptr && from != nullptr && to != nullptr &&
        exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 old_copy = args.string(from);
        const u32 new_copy = args.string(to);
        if (old_copy == 0 || new_copy == 0) {
            LogLine().text("dos: no memory to hand a rename to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kRename, base_, args_of<kRename>(old_copy, new_copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return rename_path_body(from, to, error);
}

// body of: Rename rename_path
bool Dos::rename_path_body(const char* from, const char* to, u32& error) {
    error = 0;
    if (m_ == nullptr || from == nullptr || to == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 old_vol = kVolDf0;
    u8 new_vol = kVolDf0;
    char old_resolved[kMaxPath];
    char new_resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, from, old_vol, old_resolved, error) ||
        !DosOps::resolve_public(*this, b, to, new_vol, new_resolved, error)) {
        return false;
    }
    error = DosOps::rename_resolved(*this, b, old_vol, old_resolved, new_vol, new_resolved);
    return DosOps::end_public(*this, error) && b.ok();
}

bool Dos::make_dir(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::CreateDir)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kCreateDir, base_, args_of<kCreateDir>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                // CreateDir answers a lock, which Hombre does not keep.
                unlock_path(c.d0);
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return make_dir_body(name, error);
}

// body of: CreateDir make_dir
bool Dos::make_dir_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    DirEntry entry{};
    char canonical[kMaxPath];
    error = DosOps::create_dir_resolved(*this, vol, resolved, entry, canonical);
    return DosOps::end_public(*this, error);
}

bool Dos::set_protection_bits(const char* name, u32 mask, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetProtection)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kSetProtection, base_, args_of<kSetProtection>(copy, mask));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return set_protection_bits_body(name, mask, error);
}

// body of: SetProtection set_protection_bits
bool Dos::set_protection_bits_body(const char* name, u32 mask, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_protection_resolved(*this, vol, resolved, mask);
    return DosOps::end_public(*this, error);
}

bool Dos::set_file_comment(const char* name, const char* comment, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetComment)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && comment != nullptr &&
        exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 comment_copy = args.string(comment);
        if (name_copy == 0 || comment_copy == 0) {
            LogLine().text("dos: no memory to hand a comment to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kSetComment, base_, args_of<kSetComment>(name_copy, comment_copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return set_file_comment_body(name, comment, error);
}

// body of: SetComment set_file_comment
bool Dos::set_file_comment_body(const char* name, const char* comment, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || comment == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    // A disk would call a comment that does not fit a bad name.
    u32 length = 0;
    while (length <= RamFs::kMaxComment && comment[length] != '\0') {
        ++length;
    }
    if (length > RamFs::kMaxComment) {
        error = ERROR_COMMENT_TOO_BIG;
        return DosOps::end_public(*this, error);
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_comment_resolved(*this, vol, resolved, comment);
    return DosOps::end_public(*this, error);
}

bool Dos::run_command(const char* path, const char* args, u32& result, u64 max_blocks) {
    return run_command_in(procs_[0].process, path, args, result, max_blocks);
}

bool Dos::run_command_in(u32 process, const char* path, const char* args, u32& result,
                         u64 max_blocks, u32 input, u32 output) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return false;
    }
    const i32 found = proc_index_.find(process);
    if (found < 0) {
        LogLine().text("dos: ").text(path).text(" for an unknown process ").hex(process).send();
        return false;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    if (p.running) {
        LogLine().text("dos: ").text(path).text(" started while a command runs").send();
        return false;
    }
    if (p.cli == 0) {
        LogLine().text("dos: ").text(path).text(" in a process with no CLI").send();
        return false;
    }
    // A shell process runs its own commands from its own task. Only the
    // boot task's command comes from the kernel, which sets that task.
    if (index != 0 && exec_->this_task() != p.process) {
        LogLine().text("dos: ").text(path).text(" started outside its process").send();
        return false;
    }
    u32 length = 0;
    while (args[length] != '\0') {
        if (++length > kMaxArgs) {
            LogLine().text("dos: the argument line of ").text(path).text(" is longer than ")
                .dec(kMaxArgs).text(" bytes").send();
            return false;
        }
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        LogLine().text("dos: cannot load ").text(path).send();
        return false;
    }

    // The argument line ends in a newline, as the shell passes it.
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length++] = '\n';
    }
    p.input_length = length;
    p.input_pos = 0;

    Bus b(*m_);
    for (u32 i = 0; i < length; ++i) {
        b.w8(p.args + i, static_cast<u8>(p.input[i]));
    }
    b.w8(p.args + length, 0);
    put_bstr(b, p.command_name, path, 255);
    b.w32(p.cli + cli_CommandName, p.command_name >> 2);
    b.w32(p.cli + cli_Module, seglist);
    // The link out of the first segment, to see whether the program cut its
    // seglist to keep the rest of its code after it returns.
    const u32 first_link = b.r32(seglist << 2);
    b.w32(p.cli + cli_ReturnCode, 0);
    b.w32(p.process + pr_Result2, 0);
    b.w32(p.process + pr_Arguments, p.args);

    // The stack: its size at 4(SP), which pr_ReturnAddr points at, and the
    // return address call_guest pushes at (SP).
    const u32 top = p.stack + kStackBytes;
    b.w32(top - 4, kStackBytes);
    b.w32(p.process + pr_ReturnAddr, top - 4);
    b.w32(p.process + TC_SPREG, top - 8);
    const u32 saved_current_dir = b.r32(p.process + pr_CurrentDir);
    const u32 saved_cis = b.r32(p.process + pr_CIS);
    const u32 saved_cos = b.r32(p.process + pr_COS);
    const u32 saved_home_dir = b.r32(p.process + pr_HomeDir);
    if (!b.ok()) {
        unload_seg(seglist);
        return false;
    }
    if (input != 0) {
        b.w32(p.process + pr_CIS, input);
    }
    if (output != 0) {
        b.w32(p.process + pr_COS, output);
    }
    // PROGDIR: is the directory the program was loaded from. Its lock is
    // the command's, so that the cleanup of the command, or of a process
    // removed while it runs, frees it.
    const u32 home_dir = DosOps::program_dir_lock(*this, b, path, p.process);
    if (const i64 slot = DosOps::lock_slot(*this, home_dir); home_dir != 0 && slot >= 0) {
        lock_slots_[slot].owner = index + 1;
    }
    b.w32(p.process + pr_HomeDir, home_dir);
    CpuState& cpu = m_->cpu;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = 0;
        cpu.a[i] = 0;
    }
    cpu.d[0] = length;
    cpu.a[0] = p.args;
    // A BCPL command's first jump through A5 reaches the unsupported stub;
    // other programs never look at its initial value.
    cpu.a[5] = bcpl_stub_;
    cpu.a[7] = top - 4;
    if (index == 0) {
        exec_->set_this_task(p.process);
    }

    // The command is a program of its own, which the caller ends with
    // Exec::end_program once all it left is cleaned up.
    exec_->begin_program(p.process, seglist, true);
    p.running = true;
    p.exited = false;
    const GuestRun guest(*exec_);
    const ExitReason why = m_->jit->call_guest((seglist << 2) + 4, max_blocks);
    // A process another processor removed is cleaned up already, and its
    // memory and context may be another's by now.
    if (exec_->leave_if_removed()) {
        return false;
    }
    p.running = false;
    // What the program locked and did not give back goes before its end is
    // seen to, which may wait for the same locks.
    exec_->release_program_locks(p.process);
    // A program that put another seglist in cli_Module, or cut the link out
    // of its first segment, keeps that code for the processes it started:
    // they outlive it, and only what cli_Module still holds is unloaded.
    u32 module = seglist;
    m_->mem.read32(p.cli + cli_Module, module);
    u32 link_now = first_link;
    m_->mem.read32(seglist << 2, link_now);
    const bool detached = module != seglist || link_now != first_link;
    if (detached) {
        exec_->detach_tasks_of(p.process);
    }
    // Ending the boot task's children and restoring its nest counts switches
    // back to the boot task, which is the kernel's call and no shell's.
    if (index == 0 && exec_->scheduler().current() == 0) {
        exec_->end_child_tasks();
        exec_->reset_nest_counts();
    }
    exec_->end_tasks_of(p.process);
    exec_->reset_task_state(p.process);
    DosOps::cleanup_command(*this, p.process, saved_current_dir, saved_home_dir, saved_cis,
                            saved_cos, index + 1);
    // A command that did not end by itself, as one the system monitor ended,
    // never reaches its FreeArgs. One whose processes outlive it may have
    // handed them its arguments.
    const bool ended_by_itself =
        why == ExitReason::Returned || (why == ExitReason::Halt && p.exited);
    DosOps::end_args_of(*this, index + 1, !ended_by_itself && !detached);
    if (input != 0) {
        m_->mem.write32(p.process + pr_CIS, saved_cis);
    }
    if (output != 0) {
        m_->mem.write32(p.process + pr_COS, saved_cos);
    }
    // cleanup_command freed the command's PROGDIR: lock with its others.
    m_->mem.write32(p.process + pr_HomeDir, saved_home_dir);
    drain_deferred();
    bool ok = false;
    if (why == ExitReason::Returned) {
        result = cpu.d[0];
        ok = true;
    } else if (why == ExitReason::Halt && p.exited) {
        result = p.exit_code;
        cpu.exit = ExitReason::None;
        ok = true;
    } else {
        LogLine().text("dos: ").text(path).text(" ended with ").text(exit_reason_name(why)).send();
    }
    p.exited = false;
    p.input_length = 0;
    p.input_pos = 0;
    m_->mem.write32(p.cli + cli_Module, 0);
    if (ok) {
        m_->mem.write32(p.cli + cli_ReturnCode, result);
        u32 io_err = 0;
        m_->mem.read32(p.process + pr_Result2, io_err);
        m_->mem.write32(p.cli + cli_Result2, io_err);
    }
    unload_seg(module);
    return ok;
}

bool Dos::target_runs(u32 process) const {
    if (exec_ == nullptr || exec_->this_task() == 0) {
        return false;
    }
    const u32 task = exec_->this_task();
    if (process == 0) {
        return task == procs_[0].process;
    }
    return proc_index_.find(process) >= 0 && task == process;
}

bool Dos::change_dir(const char* path, u32& error, u32 process) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& current = slots_[slot_of(dos_lvo::CurrentDir)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && path != nullptr && target_runs(process) &&
        (exec_->patched(lock) || exec_->patched(current) || exec_->patched(unlock))) {
        return change_dir_through_patches(path, error, process);
    }
    return change_dir_body(path, error, process);
}

// body of: CurrentDir change_dir
bool Dos::change_dir_body(const char* path, u32& error, u32 process) {
    if (m_ == nullptr || path == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = context_for(process);
    if (length_of(path) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_context_error(p, error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, path, vol, resolved, entry, error, p.process)) {
        if (b.ok()) {
            set_context_error(p, error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_context_error(p, error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    // The boot shell's directory lock never ends; a process's does, so it
    // is owned by that process.
    const u32 owner = p.index == 0 ? 0 : p.index + 1;
    u32 new_lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, new_lock, owner)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    const u32 old_lock = b.r32(p.process + pr_CurrentDir);
    b.w32(p.process + pr_CurrentDir, new_lock);
    if (old_lock != 0) {
        DosOps::free_user_lock(*this, old_lock);
    }
    if (p.cli != 0) {
        char full_name[kMaxName];
        format_volume_path(DosOps::volume_name(*this, vol), canonical, full_name,
                           sizeof full_name);
        put_bstr(b, p.set_name, full_name, 255);
        b.w32(p.cli + cli_SetName, p.set_name >> 2);
    }
    error = 0;
    return b.ok();
}

bool Dos::current_dir_lock(u32 lock, u32& old) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::CurrentDir)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCurrentDir, base_, args_of<kCurrentDir>(lock));
        if (c.state != CallState::Refused) {
            old = c.d0;
            return c.state == CallState::Ran;
        }
    }
    Bus b(*m_);
    old = b.r32(cur().process + pr_CurrentDir);
    b.w32(cur().process + pr_CurrentDir, lock);
    return b.ok();
}

bool Dos::change_dir_through_patches(const char* path, u32& error, u32 process) {
    const u32 lock = lock_path(path);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    const bool examined = fib != 0 && examine_lock(lock, fib);
    u32 type = 0;
    if (!examined || !m_->mem.read32(fib + fib_DirEntryType, type) ||
        static_cast<i32>(type) <= 0) {
        error = fib == 0     ? ERROR_NO_FREE_STORE
                : examined   ? ERROR_OBJECT_WRONG_TYPE
                             : last_error(exec_->this_task());
        unlock_path(lock);
        set_last_error(error);
        return false;
    }
    u32 old = 0;
    if (!current_dir_lock(lock, old)) {
        error = last_error(exec_->this_task());
        unlock_path(lock);
        return false;
    }
    unlock_path(old);
    // cli_SetName names the directory the process is in, which the
    // function has no word for.
    const i64 slot = DosOps::lock_slot(*this, lock);
    ProcContext& p = context_for(process);
    if (p.cli != 0 && slot >= 0) {
        Bus b(*m_);
        char full_name[kMaxName];
        if (format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                               lock_slots_[slot].path, full_name, sizeof full_name)) {
            put_bstr(b, p.set_name, full_name, 255);
            b.w32(p.cli + cli_SetName, p.set_name >> 2);
        }
    }
    error = 0;
    return true;
}

bool Dos::current_dir_name(char* out, u32 size, u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetCurrentDirName)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        target_runs(process) && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to read a directory name for a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kGetCurrentDirName, base_, args_of<kGetCurrentDirName>(buffer, size));
        if (c.state != CallState::Refused) {
            const bool read = c.state == CallState::Ran && c.d0 != 0 &&
                              args.copy_out(buffer, out, size);
            // The patch need not have ended its string.
            out[read ? size - 1 : 0] = '\0';
            return read;
        }
    }
    return current_dir_name_body(out, size, process);
}

// body of: GetCurrentDirName current_dir_name
bool Dos::current_dir_name_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_SetName, out, size);
}

bool Dos::prompt(char* out, u32 size, u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetPrompt)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        target_runs(process) && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to read a prompt for a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(s, kGetPrompt, base_,
                                                 args_of<kGetPrompt>(buffer, size));
        if (c.state != CallState::Refused) {
            const bool read = c.state == CallState::Ran && c.d0 != 0 &&
                              args.copy_out(buffer, out, size);
            out[read ? size - 1 : 0] = '\0';
            return read;
        }
    }
    return prompt_body(out, size, process);
}

// body of: GetPrompt prompt
bool Dos::prompt_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_Prompt, out, size);
}

void Dos::set_prompt(const char* text, u32 process) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetPrompt)];
    if (m_ != nullptr && exec_ != nullptr && text != nullptr && target_runs(process) &&
        context_for(process).cli != 0 && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(text);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand a prompt to a patch").send();
            return;
        }
        const CallResult c =
            exec_->call_patched(s, kSetPrompt, base_, args_of<kSetPrompt>(copy));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    set_prompt_body(text, process);
}

// body of: SetPrompt set_prompt
void Dos::set_prompt_body(const char* text, u32 process) {
    if (m_ == nullptr || text == nullptr) {
        return;
    }
    ProcContext& p = context_for(process);
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    put_bstr(b, p.prompt, text, 255);
    b.w32(p.cli + cli_Prompt, p.prompt >> 2);
}

u32 Dos::last_error(u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::IoErr)];
    if (m_ != nullptr && exec_ != nullptr && target_runs(process) && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kIoErr, base_, args_of<kIoErr>());
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return last_error_body(process);
}

// body of: IoErr last_error
u32 Dos::last_error_body(u32 process) const {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(context_for(process).process + pr_Result2);
}

void Dos::set_last_error(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    set_context_error(cur(), code);
}

Dos::SavedError Dos::save_error() const {
    SavedError saved{};
    if (m_ == nullptr) {
        return saved;
    }
    const ProcContext& p = procs_[cur_index()];
    if (p.process == 0) {
        return saved;
    }
    Bus b(*m_);
    saved.process = b.r32(p.process + pr_Result2);
    saved.cli = p.cli != 0 ? b.r32(p.cli + cli_Result2) : 0;
    return saved;
}

void Dos::restore_error(const SavedError& saved) {
    if (m_ == nullptr) {
        return;
    }
    const ProcContext& p = cur();
    if (p.process == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, saved.process);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, saved.cli);
    }
}

void Dos::set_io_err(u32 code) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetIoErr)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kSetIoErr, base_, args_of<kSetIoErr>(code));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    set_io_err_body(code);
}

// body of: SetIoErr set_io_err
void Dos::set_io_err_body(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, code);
}

u32 Dos::last_return_code(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_ReturnCode);
}

void Dos::set_return_code(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_ReturnCode, code);
}

u32 Dos::fail_level(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return kFailLevel;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_FailLevel);
}

void Dos::set_fail_level(u32 level) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_FailLevel, level);
}

u32 Dos::fault(u32 code, char* out, u32 size) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Fault)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to hand a fault to a patch").send();
            return 0;
        }
        const CallResult c = exec_->call_patched(
            s, kFault, base_, args_of<kFault>(code, 0, buffer, size));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran) {
                return 0;
            }
            const u32 n = c.d0 < size ? c.d0 : size - 1;
            if (!args.copy_out(buffer, out, n)) {
                LogLine().text("dos: a patch's fault text is not in guest memory").send();
                return 0;
            }
            out[n] = '\0';
            return n;
        }
    }
    return fault_body(code, out, size);
}

// body of: Fault fault
u32 Dos::fault_body(u32 code, char* out, u32 size) const {
    return copy_fault_message(code, out, size);
}

bool Dos::path_add(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    if (length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_last_error(error);
        return false;
    }
    ProcContext& p = cur();
    if (p.path_count >= kMaxPathDirs) {
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    if (path_index_of(*this, p, vol, canonical) < p.path_count) {
        error = 0;
        return true;  // already in the path
    }
    u32 lock_bptr = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, lock_bptr, 0)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    b.w32(node, 0);
    b.w32(node + 4, lock_bptr);
    if (p.cli != 0) {
        if (p.path_count == 0) {
            b.w32(p.cli + cli_CommandDir, node >> 2);
        } else {
            b.w32(p.path_nodes[p.path_count - 1], node >> 2);
        }
    }
    if (!b.ok()) {
        exec_->free_mem(node, kPathNodeBytes);
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_INVALID_LOCK;
        return false;
    }
    p.path_locks[p.path_count] = lock_bptr;
    p.path_nodes[p.path_count] = node;
    ++p.path_count;
    error = 0;
    return true;
}

u32 Dos::path_index_of(const Dos& d, const ProcContext& p, u8 vol, const char* canonical) {
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(d, p.path_locks[i]);
        if (slot < 0 || d.lock_slots_[slot].entry.volume != vol) {
            continue;
        }
        const char* held = d.lock_slots_[slot].path;
        if (same_name(held, length_of(held), canonical)) {
            return i;
        }
    }
    return p.path_count;
}

bool Dos::path_remove(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr || length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = cur();
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    const u32 index = path_index_of(*this, p, vol, canonical);
    if (index >= p.path_count) {
        error = ERROR_OBJECT_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    DosOps::free_user_lock(*this, p.path_locks[index]);
    exec_->free_mem(p.path_nodes[index], kPathNodeBytes);
    for (u32 i = index; i + 1 < p.path_count; ++i) {
        p.path_locks[i] = p.path_locks[i + 1];
        p.path_nodes[i] = p.path_nodes[i + 1];
    }
    --p.path_count;
    p.path_locks[p.path_count] = 0;
    p.path_nodes[p.path_count] = 0;
    // Relink the guest list in order.
    if (p.cli != 0) {
        b.w32(p.cli + cli_CommandDir, p.path_count == 0 ? 0 : p.path_nodes[0] >> 2);
    }
    for (u32 i = 0; i < p.path_count; ++i) {
        b.w32(p.path_nodes[i], i + 1 < p.path_count ? p.path_nodes[i + 1] >> 2 : 0);
    }
    error = 0;
    return true;
}

void Dos::path_reset() {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    DosOps::free_paths(*this, p);
    if (p.cli != 0) {
        Bus b(*m_);
        b.w32(p.cli + cli_CommandDir, 0);
    }
}

bool Dos::path_name(u32 i, char* out, u32 size) const {
    const ProcContext& p = procs_[cur_index()];
    if (m_ == nullptr || out == nullptr || size == 0 || i >= p.path_count) {
        return false;
    }
    const i64 slot = DosOps::lock_slot(*this, p.path_locks[i]);
    if (slot < 0) {
        out[0] = '\0';
        return false;
    }
    return format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                              lock_slots_[slot].path, out, size);
}

u32 Dos::resident_command(const char* args) {
    if (m_ == nullptr || args == nullptr) {
        return 20;
    }
    // The arguments split at blanks; a quoted one keeps its blanks. A
    // redirection, or the file after a lone one, is left out.
    char tokens[4][kMaxPath];
    u32 count = 0;
    bool remove = false;
    const char* p = args;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        char token[kMaxPath];
        u32 t = 0;
        const bool quoted = *p == '"';
        if (quoted) {
            ++p;
        }
        while (*p != '\0' && (quoted ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\n'))) {
            if (t + 1 < sizeof token) {
                token[t++] = *p;
            }
            ++p;
        }
        if (quoted && *p == '"') {
            ++p;
        }
        token[t] = '\0';
        if (!quoted && (token[0] == '>' || token[0] == '<')) {
            if (t == 1 || (t == 2 && token[1] == token[0])) {
                while (*p == ' ' || *p == '\t') {
                    ++p;
                }
                while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n') {
                    ++p;
                }
            }
            continue;
        }
        if (!quoted && (same_name(token, t, "PURE") || same_name(token, t, "FORCE") ||
                        same_name(token, t, "SYSTEM") || same_name(token, t, "ADD") ||
                        same_name(token, t, "REPLACE"))) {
            continue;
        }
        if (!quoted && same_name(token, t, "REMOVE")) {
            remove = true;
            continue;
        }
        if (count < 4) {
            copy_cstr(tokens[count++], token, kMaxPath);
        }
    }
    if (count == 0) {
        return remove ? 20u : 0u;  // no arguments: nothing to list
    }
    if (remove) {
        ResidentEntry* e = residents_.find_if([&](const ResidentEntry& r) {
            return same_name(tokens[0], length_of(tokens[0]), r.name);
        });
        if (e == nullptr) {
            return 20;
        }
        residents_.remove(e);
        return 0;
    }
    const char* file = tokens[count - 1];
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, file, vol, resolved, entry, error) || entry.is_dir) {
        return 20;
    }
    ResidentEntry made{};
    if (!format_volume_path(DosOps::volume_name(*this, vol), resolved, made.path,
                            sizeof made.path)) {
        return 20;
    }
    if (count >= 2) {
        copy_cstr(made.name, tokens[0], sizeof made.name);
    } else {
        // The file's own name, after the last slash or colon.
        const char* leaf = file;
        for (const char* c = file; *c != '\0'; ++c) {
            if (*c == '/' || *c == ':') {
                leaf = c + 1;
            }
        }
        copy_cstr(made.name, leaf, sizeof made.name);
    }
    if (made.name[0] == '\0') {
        return 20;
    }
    ResidentEntry* old = residents_.find_if([&](const ResidentEntry& r) {
        return same_name(made.name, length_of(made.name), r.name);
    });
    if (old != nullptr) {
        *old = made;
        return 0;
    }
    ResidentEntry* slot = residents_.add();
    if (slot == nullptr) {
        return 20;
    }
    *slot = made;
    return 0;
}

bool Dos::find_command(const char* word, char* out, u32 size, u32 process) {
    if (m_ == nullptr || word == nullptr || word[0] == '\0' || out == nullptr || size == 0) {
        return false;
    }
    const u32 word_len = length_of(word);
    if (word_len >= kMaxName) {
        return false;
    }
    bool has_sep = false;
    for (u32 i = 0; i < word_len; ++i) {
        if (word[i] == ':' || word[i] == '/') {
            has_sep = true;
            break;
        }
    }
    const ProcContext& p = context_for(process);
    Bus b(*m_);
    auto exists_file = [&](const char* candidate) -> bool {
        u8 vol = kVolDf0;
        char resolved[kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        return DosOps::locate(*this, b, candidate, vol, resolved, entry, error, p.process) &&
               !entry.is_dir;
    };
    auto copy_out = [&](const char* candidate) -> bool {
        const u32 len = length_of(candidate);
        if (len + 1 > size) {
            return false;
        }
        copy_cstr(out, candidate, size);
        return true;
    };

    if (has_sep) {
        return exists_file(word) && copy_out(word);
    }

    // A resident command comes first, if the disk it is on is still there.
    for (const ResidentEntry& r : residents_) {
        if (same_name(word, word_len, r.name) && exists_file(r.path)) {
            return copy_out(r.path);
        }
    }

    if (exists_file(word)) {
        return copy_out(word);
    }

    char cand[kMaxName + 32];
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 lock = DosOps::lock_slot(*this, p.path_locks[i]);
        if (lock < 0) {
            continue;
        }
        char dir[kMaxName];
        const LockSlot& l = lock_slots_[lock];
        if (!format_volume_path(DosOps::volume_name(*this, l.entry.volume), l.path, dir,
                                sizeof dir)) {
            continue;
        }
        const u32 dir_len = length_of(dir);
        const bool need_slash = dir_len > 0 && dir[dir_len - 1] != ':' && dir[dir_len - 1] != '/';
        if (dir_len + (need_slash ? 1u : 0u) + word_len >= sizeof cand) {
            continue;
        }
        copy_cstr(cand, dir, sizeof cand);
        u32 pos = dir_len;
        if (need_slash) {
            cand[pos++] = '/';
        }
        copy_cstr(cand + pos, word, sizeof cand - pos);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }

    if (2 + word_len < sizeof cand) {
        cand[0] = 'C';
        cand[1] = ':';
        copy_cstr(cand + 2, word, sizeof cand - 2);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }
    return false;
}

void Dos::set_console(u8 console, ConsoleWrite write, ConsoleRead read, ConsoleReady ready,
                      void* ctx) {
    if (console >= kMaxConsoles) {
        return;
    }
    ConsoleBinding& c = consoles_[console];
    c.write = write;
    c.read = read;
    c.ready = ready;
    c.write_ctx = ctx;
    c.read_ctx = ctx;
}

void Dos::set_console_input(ConsoleRead read, ConsoleReady ready, void* ctx) {
    ConsoleBinding& c = consoles_[0];
    c.read = read;
    c.ready = ready;
    c.read_ctx = ctx;
}

bool Dos::read_console_line(char* out, u32 size) {
    if (out == nullptr || size == 0 || m_ == nullptr) {
        return false;
    }
    out[0] = '\0';
    const ConsoleBinding& c = consoles_[console_for_process(cur().process)];
    if (c.read == nullptr) {
        return false;
    }
    u8 raw[kMaxArgs + 2];
    u32 n = c.read(c.read_ctx, raw, kMaxArgs + 1);
    if (n == 0) {
        return false;
    }
    if (n > kMaxArgs + 1) {
        n = kMaxArgs + 1;
    }
    while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r')) {
        --n;
    }
    const u32 copy = n < size - 1 ? n : size - 1;
    for (u32 i = 0; i < copy; ++i) {
        out[i] = static_cast<char>(raw[i]);
    }
    out[copy] = '\0';
    return true;
}

u32 Dos::open_redirection(const char* name, bool output, bool append) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Open)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return 0;
        }
        const u32 mode = !output ? MODE_OLDFILE : append ? MODE_READWRITE : MODE_NEWFILE;
        const CallResult c =
            exec_->call_patched(s, kOpen, base_, args_of<kOpen>(copy, mode));
        if (c.state != CallState::Refused) {
            if (append && c.d0 != 0) {
                const i64 slot = DosOps::handle_slot(*this, c.d0);
                if (slot >= 0 && files_[slot].stream == Stream::File) {
                    files_[slot].pos = DosOps::fs_size(*this, files_[slot].entry);
                }
            }
            return c.d0;
        }
    }
    return open_redirection_body(name, output, append);
}

// body of: Open open_redirection
u32 Dos::open_redirection_body(const char* name, bool output, bool append) {
    if (m_ == nullptr || exec_ == nullptr || name == nullptr) {
        return 0;
    }
    const u32 length = length_of(name);
    const u32 copy = exec_->alloc_mem(length + 1, MEMF_PUBLIC);
    if (copy == 0) {
        return 0;
    }
    Bus b(*m_);
    for (u32 i = 0; i <= length; ++i) {
        b.w8(copy + i, static_cast<u8>(name[i]));
    }
    CpuState& cpu = m_->cpu;
    const u32 d0 = cpu.d[0];
    const u32 d1 = cpu.d[1];
    const u32 d2 = cpu.d[2];
    cpu.d[1] = copy;
    cpu.d[2] = !output ? MODE_OLDFILE : append ? MODE_READWRITE : MODE_NEWFILE;
    DosOps::open(this, *m_);
    const u32 fh = cpu.d[0];
    cpu.d[0] = d0;
    cpu.d[1] = d1;
    cpu.d[2] = d2;
    exec_->free_mem(copy, length + 1);
    if (fh != 0 && append) {
        const i64 slot = DosOps::handle_slot(*this, fh);
        if (slot >= 0 && files_[slot].stream == Stream::File) {
            files_[slot].pos = DosOps::fs_size(*this, files_[slot].entry);
        }
    }
    return fh;
}

void Dos::close_redirection(u32 fh) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && fh != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kClose, base_, args_of<kClose>(fh));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    close_redirection_body(fh);
}

// body of: Close close_redirection
void Dos::close_redirection_body(u32 fh) {
    if (fh != 0) {
        DosOps::close_handle(*this, fh);
    }
}

bool Dos::write_handle(u32 fh, const u8* data, u32 bytes) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Write)];
    if (m_ != nullptr && exec_ != nullptr && (data != nullptr || bytes == 0) &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.bytes(data, bytes);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand data to a patch").send();
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kWrite, base_, args_of<kWrite>(fh, copy, bytes));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 == bytes;
        }
    }
    return write_handle_body(fh, data, bytes);
}

// body of: Write write_handle
bool Dos::write_handle_body(u32 fh, const u8* data, u32 bytes) {
    if (m_ == nullptr) {
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::write_slot(*this, b, static_cast<u32>(slot), data, bytes);
}

bool Dos::read_handle(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error) {
    got = 0;
    error = 0;
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Read)];
    if (m_ != nullptr && exec_ != nullptr && (buffer != nullptr || bytes == 0) &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.buffer(bytes);
        if (copy == 0) {
            LogLine().text("dos: no memory to read for a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kRead, base_, args_of<kRead>(fh, copy, bytes));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu || c.d0 > bytes) {
                error = last_error(exec_->this_task());
                return false;
            }
            got = c.d0;
            if (buffer != nullptr && !args.copy_out(copy, buffer, got)) {
                LogLine().text("dos: a patch's bytes are not in guest memory").send();
                error = ERROR_NO_FREE_STORE;
                got = 0;
                return false;
            }
            return true;
        }
    }
    return read_handle_body(fh, buffer, bytes, got, error);
}

// body of: Read read_handle
bool Dos::read_handle_body(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || (buffer == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u32 slot = 0;
    u32 n = 0;
    if (!DosOps::read_setup(*this, b, fh, bytes, slot, n, error)) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    u32 count = 0;
    if (!DosOps::read_from_slot(*this, b, slot, buffer, n, count)) {
        error = b.ok() ? b.r32(cur().process + pr_Result2) : 0;
        return false;
    }
    got = count;
    return true;
}

bool Dos::seek_handle(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error) {
    old_position = 0;
    error = 0;
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Seek)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSeek, base_, args_of<kSeek>(fh, static_cast<u32>(offset), mode));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu) {
                error = last_error(exec_->this_task());
                return false;
            }
            old_position = c.d0;
            return true;
        }
    }
    return seek_handle_body(fh, offset, mode, old_position, error);
}

// body of: Seek seek_handle
bool Dos::seek_handle_body(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error) {
    old_position = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    Bus b(*m_);
    return DosOps::seek_setup(*this, b, fh, offset, mode, old_position, error);
}

bool Dos::handle_size(u32 fh, u32& size, u32& error) {
    size = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        error = ERROR_INVALID_LOCK;
    } else if (files_[slot].stream == Stream::Console || files_[slot].stream == Stream::Con) {
        error = ERROR_ACTION_NOT_KNOWN;
    } else {
        size = DosOps::fs_size(*this, files_[slot].entry);
        return true;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, error);
    return false;
}

void Dos::set_file_closed(FileClosed hook, void* ctx) {
    file_closed_ = hook;
    file_closed_ctx_ = ctx;
}

void Dos::set_clock(u64 (*now_ticks)()) {
    now_ticks_ = now_ticks;
    if (now_ticks_ == nullptr || m_ == nullptr) {
        return;
    }
    ram_.stamp_zero_dates();
    if (ram_volume_node_ != 0) {
        Bus b(*m_);
        if (b.r32(ram_volume_node_ + dol_VolumeDate + ds_Days) == 0 &&
            b.r32(ram_volume_node_ + dol_VolumeDate + ds_Minute) == 0 &&
            b.r32(ram_volume_node_ + dol_VolumeDate + ds_Tick) == 0) {
            const RamFs::Date& d = ram_.node(0).date;
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Days, d.days);
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Minute, d.minute);
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Tick, d.tick);
        }
    }
}

bool Dos::set_var(const char* name, const char* value, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 size = value != nullptr ? length_of(value) : 0;
        const u32 value_copy = value != nullptr ? args.bytes(value, size) : 0;
        if (name_copy == 0 || (value != nullptr && value_copy == 0)) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kSetVar, base_, args_of<kSetVar>(name_copy, value_copy, size, flags));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    return set_var_body(name, value, flags);
}

// body of: SetVar set_var
bool Dos::set_var_body(const char* name, const char* value, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    const u8* data = reinterpret_cast<const u8*>(value);
    const u32 size = value != nullptr ? length_of(value) : 0;
    return DosOps::set_var_impl(*this, b, name, data, size, value != nullptr, flags);
}

i32 Dos::get_var(const char* name, char* out, u32 size, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && out != nullptr && size != 0 &&
        (size & 0x80000000) == 0 && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 buffer = args.buffer(size);
        if (name_copy == 0 || buffer == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return -1;
        }
        const CallResult c = exec_->call_patched(
            s, kGetVar, base_, args_of<kGetVar>(name_copy, buffer, size, flags));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu) {
                return -1;
            }
            // Only a binary variable asked for without a NUL fills the
            // whole buffer.
            const bool ended = (flags & GVF_DONT_NULL_TERM) == 0;
            const u32 room = ended ? size - 1 : size;
            const u32 n = c.d0 < room ? c.d0 : room;
            if (!args.copy_out(buffer, out, n)) {
                LogLine().text("dos: a patch's variable is not in guest memory").send();
                return -1;
            }
            if (n < size) {
                out[n] = '\0';
            }
            return static_cast<i32>(n);
        }
    }
    return get_var_body(name, out, size, flags);
}

// body of: GetVar get_var
i32 Dos::get_var_body(const char* name, char* out, u32 size, u32 flags) {
    if (m_ == nullptr) {
        return -1;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return -1;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return -1;
    }
    Bus b(*m_);
    return DosOps::get_var_impl(*this, b, name,
                                DosOps::VarOut{nullptr, 0, reinterpret_cast<u8*>(out)}, size,
                                flags);
}

bool Dos::delete_var(const char* name, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kDeleteVar, base_, args_of<kDeleteVar>(copy, flags));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    return delete_var_body(name, flags);
}

// body of: DeleteVar delete_var
bool Dos::delete_var_body(const char* name, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    return DosOps::delete_var_impl(*this, b, name, flags);
}

void Dos::list_local_vars(u32 type,
                          void (*visit)(void* ctx, const char* name, const char* value),
                          void* ctx, u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || visit == nullptr || p.process == 0) {
        return;
    }
    Bus b(*m_);
    u32 node = b.r32(p.process + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return;
        }
        if (b.r8(node + LN_TYPE) == (type & 0xFF)) {
            char name[kMaxName];
            if (b.string(b.r32(node + LN_NAME), name, kMaxName)) {
                const u32 value = b.r32(node + lv_Value);
                const u32 length = b.r32(node + lv_Len);
                char val[kMaxArgs + 1];
                u32 out_len = 0;
                for (; out_len < length && out_len < kMaxArgs; ++out_len) {
                    const u32 c = b.r8(value + out_len);
                    if (!b.ok() || c == '\n') {
                        break;
                    }
                    val[out_len] = static_cast<char>(c);
                }
                if (!b.ok()) {
                    return;
                }
                val[out_len] = '\0';
                visit(ctx, name, val);
            } else if (!b.ok()) {
                return;
            }
        }
        node = succ;
    }
}

bool Dos::list_env_vars(void (*visit)(void* ctx, const char* name), void* ctx) {
    if (m_ == nullptr || visit == nullptr) {
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, "ENV:", vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct EnvVisit {
        void (*visit)(void* ctx, const char* name);
        void* ctx;
    } ev{visit, ctx};
    const u32 err = DosOps::fs_list(
        *this, vol, resolved,
        [](void* p, const DirEntry& e) {
            const EnvVisit& w = *static_cast<const EnvVisit*>(p);
            w.visit(w.ctx, e.name);
        },
        &ev);
    if (err != 0) {
        set_last_error(err);
        return false;
    }
    return b.ok();
}

}
