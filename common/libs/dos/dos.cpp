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

using namespace dos_detail;

namespace {

constexpr u32 kConsoleIn = 0;  // the handle slots of pr_CIS and pr_COS

constexpr char kIdString[] = "dos 60.0 (Hombre)\r\n";

constexpr u32 kSetNameAt = kCliAt + cli_SIZEOF;            // up to 255 characters
constexpr u32 kPromptAt = kSetNameAt + 260;                // up to 255 characters
constexpr u32 kCommandFileAt = kPromptAt + 260;
constexpr u32 kCommandNameAt = kCommandFileAt + 4;         // up to 255 characters
constexpr u32 kIdStringAt = kCommandNameAt + 260;
constexpr u32 kHandlesAt = align4(kIdStringAt + sizeof kIdString);
constexpr u32 kLocksAt = kHandlesAt + Dos::kBlockHandles * fh_SIZEOF;
constexpr u32 kAssignLocksAt = kLocksAt + Dos::kBlockLocks * fl_SIZEOF;
constexpr u32 kArgsAt = kAssignLocksAt + Dos::kMaxAssignLocks * fl_SIZEOF;
constexpr u32 kStackAt = (kArgsAt + Dos::kMaxArgs + 2 + 7) & ~7u;
constexpr u32 kBlockBytes = kStackAt + Dos::kStackBytes;

// One long of the DosEnvec of floppy drive `drive`: 80 cylinders of two heads
// and 11 sectors, and the boot priorities 5, -10, -20 and -30.
u32 floppy_env(u32 drive, u32 index) {
    switch (index) {
    case envec::table_size: return envec::longs - 1;
    case envec::size_block: return 128;
    case envec::surfaces: return 2;
    case envec::sectors_per_block: return 1;
    case envec::blocks_per_track: return 11;
    case envec::reserved: return 2;
    case envec::high_cyl: return 79;
    case envec::num_buffers: return 5;
    case envec::buf_mem_type: return MEMF_PUBLIC;
    case envec::max_transfer: return 0x200000;
    case envec::mask: return 0x7FFFFFFE;
    case envec::boot_pri:
        return static_cast<u32>(DosOps::floppy_boot_priority(drive));
    case envec::dos_type: return ID_DOS_DISK;
    case envec::boot_blocks: return 2;
    default: return 0;
    }
}

// dos's gated functions.
constexpr FunctionDef kOpen{dos_lvo::Open, "Open", DosOps::open, 2,
                            {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kClose{dos_lvo::Close, "Close", DosOps::close, 1, {Reg::D1}, false, 0,
                             true};
constexpr FunctionDef kRead{dos_lvo::Read, "Read", DosOps::read, 3, {Reg::D1, Reg::D2, Reg::D3},
                            false, 0xFFFFFFFFu, false};
constexpr FunctionDef kWrite{dos_lvo::Write, "Write", DosOps::write, 3,
                             {Reg::D1, Reg::D2, Reg::D3}, false, 0xFFFFFFFFu, false};
constexpr FunctionDef kSeek{dos_lvo::Seek, "Seek", DosOps::seek, 3, {Reg::D1, Reg::D2, Reg::D3},
                            false, 0xFFFFFFFFu, false};
constexpr FunctionDef kDeleteFile{dos_lvo::DeleteFile, "DeleteFile", DosOps::delete_file, 1,
                                  {Reg::D1}, false, 0, false};
constexpr FunctionDef kRename{dos_lvo::Rename, "Rename", DosOps::rename_lvo, 2,
                              {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kLock{dos_lvo::Lock, "Lock", DosOps::lock, 2, {Reg::D1, Reg::D2}, false, 0,
                            false};
constexpr FunctionDef kUnLock{dos_lvo::UnLock, "UnLock", DosOps::unlock, 1, {Reg::D1}, false, 0,
                              true};
constexpr FunctionDef kCreateDir{dos_lvo::CreateDir, "CreateDir", DosOps::create_dir, 1,
                                 {Reg::D1}, false, 0, false};
constexpr FunctionDef kIoErr{dos_lvo::IoErr, "IoErr", DosOps::io_err, 0, {}, true, 0, true};
constexpr FunctionDef kLoadSeg{dos_lvo::LoadSeg, "LoadSeg", DosOps::load_seg_lvo, 1, {Reg::D1},
                               false, 0, false};
constexpr FunctionDef kUnLoadSeg{dos_lvo::UnLoadSeg, "UnLoadSeg", DosOps::unload_seg, 1,
                                 {Reg::D1}, false, 0, true};
constexpr FunctionDef kSetComment{dos_lvo::SetComment, "SetComment", DosOps::set_comment, 2,
                                  {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetProtection{dos_lvo::SetProtection, "SetProtection",
                                     DosOps::set_protection, 2, {Reg::D1, Reg::D2}, false, 0,
                                     false};
constexpr FunctionDef kSetVar{dos_lvo::SetVar, "SetVar", DosOps::set_var, 4,
                              {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0, false};
constexpr FunctionDef kGetVar{dos_lvo::GetVar, "GetVar", DosOps::get_var, 4,
                              {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0xFFFFFFFFu, false};
constexpr FunctionDef kDeleteVar{dos_lvo::DeleteVar, "DeleteVar", DosOps::delete_var_lvo, 2,
                                 {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetIoErr{dos_lvo::SetIoErr, "SetIoErr", DosOps::set_io_err_lvo, 1,
                                {Reg::D1}, false, 0, true};
constexpr FunctionDef kFault{dos_lvo::Fault, "Fault", DosOps::fault, 4,
                             {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0, false};
constexpr FunctionDef kGetCurrentDirName{dos_lvo::GetCurrentDirName, "GetCurrentDirName",
                                         DosOps::get_current_dir_name, 2, {Reg::D1, Reg::D2},
                                         false, 0, false};
constexpr FunctionDef kGetPrompt{dos_lvo::GetPrompt, "GetPrompt", DosOps::get_prompt, 2,
                                 {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetPrompt{dos_lvo::SetPrompt, "SetPrompt", DosOps::set_prompt, 1,
                                 {Reg::D1}, false, 0, false};

constexpr char kDosName[] = "dos.library";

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
    {dos_lvo::LockRecord, DosOps::lock_record, "LockRecord"},
    {dos_lvo::LockRecords, DosOps::lock_records, "LockRecords"},
    {dos_lvo::UnLockRecord, DosOps::un_lock_record, "UnLockRecord"},
    {dos_lvo::UnLockRecords, DosOps::un_lock_records, "UnLockRecords"},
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
    {dos_lvo::Format, DosOps::format, "Format"},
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
    {dos_lvo::GetCurrentDir, DosOps::get_current_dir, "GetCurrentDir"},
    {dos_lvo::PutErrStr, DosOps::put_err_str, "PutErrStr"},
    {dos_lvo::ErrorOutput, DosOps::error_output, "ErrorOutput"},
};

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

bool Dos::replace_disk(u32 drive, const AdfVolume* volume, bool not_dos,
                       const ImageFile& file) {
    if (drive >= kFloppyDrives || !swap_disk(drive, volume, not_dos)) {
        return false;
    }
    image_files_[drive] = file;
    return true;
}

bool Dos::file_in_use(VolumeId volume, u32 header_block) const {
    return DosOps::object_busy(*this, volume, header_block, true);
}

void Dos::protect_disk(u32 drive) {
    if (drive >= kFloppyDrives) {
        return;
    }
    for (AdfVolume* v : {&drives_[drive].volume, &drives_[drive].held}) {
        v->source.write = nullptr;
        v->source.flush = nullptr;
    }
}

// The change of a drive's disk, for a floppy or a partition: replace_disk
// above, and what Inhibit does.
bool Dos::swap_disk(u32 drive, const AdfVolume* volume, bool not_dos) {
    if (m_ == nullptr || drive >= kMaxDrives) {
        return false;
    }
    const VolumeId vol = drive;
    // The volume list changes with the disk, under its locks; where nothing
    // may wait for them, only while nobody holds one.
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks,
                    exec_->may_wait() ? LockWait::Block : LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, true, set); })) {
        return false;
    }
    // What the old disk had locked or open goes: a program that still holds
    // them finds the handles dead. The lock an assign has stays, so the name
    // is good again once the disk is back, and no other lock takes its place.
    const auto assigned = [this](u32 lock) {
        for (const AssignEntry& e : assigns_) {
            if (std::find(e.locks, e.locks + e.dir_count, lock) != e.locks + e.dir_count) {
                return true;
            }
        }
        return false;
    };
    for (u32 i = 0; i < lock_slots_.size(); ++i) {
        LockSlot& l = lock_slots_[i];
        if (l.used && l.entry.volume == vol && !assigned(DosOps::lock_bptr(*this, i))) {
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
        const bool there =
            disk != nullptr && (disk->image != nullptr || disk->source.read != nullptr);
        const bool readable = there && !drives.not_dos[i];
        Drive& drive = drives_[i];
        drive = Drive{};
        if (i >= kFloppyDrives && (!there || drives.info[i].device[0] == '\0')) {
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
        } else {
            drive.not_dos = drives.not_dos[i];
            if (there && i >= kFloppyDrives) {
                drive.held = *disk;
            }
        }
    }
    floppy_medium_ = drives.floppy_medium;
    hard_disk_room_ = drives.hard_disk_room;
    for (u32 i = 0; i < kFloppyDrives; ++i) {
        image_files_[i] = drives.floppy_file[i];
    }
    // Archives mounted before a restart go with their guest memory.
    free_archives(false);
    ram_.reset();
    for (ConsoleBinding& c : consoles_) {
        c = ConsoleBinding{};
    }
    set_console(0, out, nullptr, nullptr, ctx);
    base_ = 0;
    bcpl_ = Bcpl{};
    // The tables start over, each at the size it has on a boot.
    procs_.reset();
    proc_index_ = AddrIndex{};
    cli_used_ = NothrowArray<u64>{};
    cli_blocks_ = NothrowArray<u32>{};
    files_.reset();
    record_locks_.clear();
    record_waiters_.clear();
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
    if (m.jit == nullptr || m.mem.base == nullptr) {
        return false;
    }
    boot_vol_ = boot;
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
    block_bytes_ = kBlockBytes;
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

    if (!ram_.init(ram_store())) {
        LogLine().text("dos: RAM: has no memory for its table").send();
    }
    if (high_ != nullptr) {
        LogLine().text("dos: RAM: keeps its files in high memory").send();
    }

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
    put_bstr(b, block_ + kFloppyDeviceAt, kFloppyDevice, sizeof kFloppyDevice - 1);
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
            const bool floppy = i < kFloppyDrives;
            if (floppy || drives_[i].info.has_env) {
                const u32 startup = block_ + kStartupAt + i * kStartupBytes;
                const u32 env_at = startup + FileSysStartupMsg_SIZEOF;
                const u32 device_name = floppy ? kFloppyDeviceAt : kStartupDeviceAt;
                b.w32(startup + fssm_Unit, floppy ? i : drives_[i].info.unit);
                b.w32(startup + fssm_Device, (block_ + device_name) >> 2);
                b.w32(startup + fssm_Environ, env_at >> 2);
                for (u32 k = 0; k < envec::longs; ++k) {
                    b.w32(env_at + k * 4,
                          floppy ? floppy_env(i, k) : drives_[i].info.env[k]);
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

    if (!DosOps::bcpl_init(*this, m, exec)) {
        m_ = nullptr;
        return false;
    }
    DosOps::bcpl_fill_process(*this, b, proc.process);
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
    // Without a boot disk the boot shell starts in RAM:, the one volume
    // there is; the processes it starts are there too.
    if (!drives_[boot_vol_].has_disk) {
        u32 error = 0;
        if (!change_dir_body("RAM:", error, 0)) {
            LogLine().text("dos: no boot disk, and RAM: cannot be the current directory").send();
        }
    }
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
                                        DosOps::ram_entry(ram_, kVolRam, node), table_full)) {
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

void Dos::set_console(u8 console, ConsoleWrite write, ConsoleRead read, ConsoleReady ready,
                      void* ctx) {
    if (console >= kConsoleSlots) {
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

}
