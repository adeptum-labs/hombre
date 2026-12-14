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

#pragma once

#include "../../dos_errors.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"

namespace hombre {

// Offsets, sizes and values of the AmigaOS structures dos works with,
// named as the NDK assembler includes name them.
namespace ndk {

constexpr u8 NT_PROCESS = 13;

// struct Task, the field dos sets beyond exec's Task
constexpr u32 TC_MEMENTRY = 74;

// struct MsgPort
constexpr u32 MP_FLAGS = 14;
constexpr u32 MP_SIGBIT = 15;
constexpr u32 MP_SIGTASK = 16;
constexpr u32 MP_MSGLIST = 20;

// struct DateStamp
constexpr u32 ds_Days = 0;
constexpr u32 ds_Minute = 4;
constexpr u32 ds_Tick = 8;
constexpr u32 ds_SIZEOF = 12;

// struct DateTime
constexpr u32 dat_Stamp = 0;
constexpr u32 dat_Format = 12;
constexpr u32 dat_Flags = 13;
constexpr u32 dat_StrDay = 14;
constexpr u32 dat_StrDate = 18;
constexpr u32 dat_StrTime = 22;
constexpr u32 dat_SIZEOF = 26;

// struct Process
constexpr u32 pr_Task = 0;
constexpr u32 pr_MsgPort = 92;
constexpr u32 pr_Pad = 126;
constexpr u32 pr_SegList = 128;
constexpr u32 pr_StackSize = 132;
constexpr u32 pr_GlobVec = 136;
constexpr u32 pr_TaskNum = 140;
constexpr u32 pr_StackBase = 144;
constexpr u32 pr_Result2 = 148;
constexpr u32 pr_CurrentDir = 152;
constexpr u32 pr_CIS = 156;
constexpr u32 pr_COS = 160;
constexpr u32 pr_ConsoleTask = 164;
constexpr u32 pr_FileSystemTask = 168;
constexpr u32 pr_CLI = 172;
constexpr u32 pr_ReturnAddr = 176;
constexpr u32 pr_PktWait = 180;
constexpr u32 pr_WindowPtr = 184;
constexpr u32 pr_HomeDir = 188;
constexpr u32 pr_Flags = 192;
constexpr u32 pr_ExitCode = 196;
constexpr u32 pr_ExitData = 200;
constexpr u32 pr_Arguments = 204;
constexpr u32 pr_LocalVars = 208;
constexpr u32 pr_ShellPrivate = 220;
constexpr u32 pr_CES = 224;
constexpr u32 pr_SIZEOF = 228;

// struct CommandLineInterface
constexpr u32 cli_Result2 = 0;
constexpr u32 cli_SetName = 4;
constexpr u32 cli_CommandDir = 8;
constexpr u32 cli_ReturnCode = 12;
constexpr u32 cli_CommandName = 16;
constexpr u32 cli_FailLevel = 20;
constexpr u32 cli_Prompt = 24;
constexpr u32 cli_StandardInput = 28;
constexpr u32 cli_CurrentInput = 32;
constexpr u32 cli_CommandFile = 36;
constexpr u32 cli_Interactive = 40;
constexpr u32 cli_Background = 44;
constexpr u32 cli_CurrentOutput = 48;
constexpr u32 cli_DefaultStack = 52;  // in longwords
constexpr u32 cli_StandardOutput = 56;
constexpr u32 cli_Module = 60;
constexpr u32 cli_SIZEOF = 64;

// CreateNewProc tags (dos/dostags.h), as their full 32-bit values.
constexpr u32 NP_Dummy = 0x800003E8;
constexpr u32 NP_Seglist = NP_Dummy + 1;
constexpr u32 NP_FreeSeglist = NP_Dummy + 2;
constexpr u32 NP_Entry = NP_Dummy + 3;
constexpr u32 NP_Input = NP_Dummy + 4;
constexpr u32 NP_Output = NP_Dummy + 5;
constexpr u32 NP_CloseInput = NP_Dummy + 6;
constexpr u32 NP_CloseOutput = NP_Dummy + 7;
constexpr u32 NP_Error = NP_Dummy + 8;
constexpr u32 NP_CloseError = NP_Dummy + 9;
constexpr u32 NP_CurrentDir = NP_Dummy + 10;
constexpr u32 NP_StackSize = NP_Dummy + 11;
constexpr u32 NP_Name = NP_Dummy + 12;
constexpr u32 NP_Priority = NP_Dummy + 13;
constexpr u32 NP_ConsoleTask = NP_Dummy + 14;
constexpr u32 NP_WindowPtr = NP_Dummy + 15;
constexpr u32 NP_HomeDir = NP_Dummy + 16;
constexpr u32 NP_CopyVars = NP_Dummy + 17;
constexpr u32 NP_Cli = NP_Dummy + 18;
constexpr u32 NP_Path = NP_Dummy + 19;
constexpr u32 NP_CommandName = NP_Dummy + 20;
constexpr u32 NP_Arguments = NP_Dummy + 21;

// SystemTagList and Execute tags (dos/dostags.h).
constexpr u32 SYS_Dummy = 0x80000020;
constexpr u32 SYS_Input = SYS_Dummy + 1;
constexpr u32 SYS_Output = SYS_Dummy + 2;
constexpr u32 SYS_Asynch = SYS_Dummy + 3;
constexpr u32 SYS_UserShell = SYS_Dummy + 4;
constexpr u32 SYS_CustomShell = SYS_Dummy + 5;

// struct FileHandle
constexpr u32 fh_Link = 0;
constexpr u32 fh_Interactive = 4;
constexpr u32 fh_Type = 8;
constexpr u32 fh_Buf = 12;
constexpr u32 fh_Pos = 16;
constexpr u32 fh_End = 20;
constexpr u32 fh_Funcs = 24;
constexpr u32 fh_Func2 = 28;
constexpr u32 fh_Func3 = 32;
constexpr u32 fh_Args = 36;
constexpr u32 fh_Arg2 = 40;
constexpr u32 fh_SIZEOF = 44;

// struct FileLock
constexpr u32 fl_Link = 0;
constexpr u32 fl_Key = 4;
constexpr u32 fl_Access = 8;
constexpr u32 fl_Task = 12;
constexpr u32 fl_Volume = 16;
constexpr u32 fl_SIZEOF = 20;

// struct DosLibrary
constexpr u32 dl_Root = 34;
constexpr u32 dl_GV = 38;
constexpr u32 dl_A2 = 42;
constexpr u32 dl_A5 = 46;
constexpr u32 dl_A6 = 50;
constexpr u32 dl_Errors = 54;
constexpr u32 dl_TimeReq = 58;
constexpr u32 dl_UtilityBase = 62;
constexpr u32 dl_IntuitionBase = 66;
constexpr u32 dl_SIZEOF = 70;

// struct RootNode
constexpr u32 rn_TaskArray = 0;
constexpr u32 rn_ConsoleSegment = 4;
constexpr u32 rn_Time = 8;
constexpr u32 rn_RestartSeg = 20;
constexpr u32 rn_Info = 24;
constexpr u32 rn_FileHandlerSegment = 28;
constexpr u32 rn_CliList = 32;
constexpr u32 rn_BootProc = 44;
constexpr u32 rn_ShellSegment = 48;
constexpr u32 rn_Flags = 52;
constexpr u32 rn_SIZEOF = 56;

// struct DosInfo
constexpr u32 di_McName = 0;
constexpr u32 di_DevInfo = 4;
constexpr u32 di_Devices = 8;
constexpr u32 di_Handlers = 12;
constexpr u32 di_NetHand = 16;
constexpr u32 di_DevLock = 20;
constexpr u32 di_EntryLock = 66;
constexpr u32 di_DeleteLock = 112;
constexpr u32 di_SIZEOF = 158;

// struct DosList, for devices, volumes and assigns
constexpr u32 dol_Next = 0;
constexpr u32 dol_Type = 4;
constexpr u32 dol_Task = 8;
constexpr u32 dol_Lock = 12;
constexpr u32 dol_Handler = 16;
constexpr u32 dol_StackSize = 20;
constexpr u32 dol_Priority = 24;
constexpr u32 dol_Startup = 28;
constexpr u32 dol_SegList = 32;
constexpr u32 dol_GlobVec = 36;
constexpr u32 dol_VolumeDate = 16;
constexpr u32 dol_LockList = 28;
constexpr u32 dol_DiskType = 32;
constexpr u32 dol_AssignName = 16;
constexpr u32 dol_List = 20;
constexpr u32 dol_Name = 40;
constexpr u32 DosList_SIZEOF = 44;
constexpr u32 DLT_DEVICE = 0;
constexpr u32 DLT_DIRECTORY = 1;
constexpr u32 DLT_VOLUME = 2;
constexpr u32 DLT_LATE = 3;
constexpr u32 DLT_NONBINDING = 4;

// struct FileSysStartupMsg, which dol_Startup of a disk's device node points to
constexpr u32 fssm_Unit = 0;
constexpr u32 fssm_Device = 4;
constexpr u32 fssm_Environ = 8;
constexpr u32 fssm_Flags = 12;
constexpr u32 FileSysStartupMsg_SIZEOF = 16;

// struct AssignList
constexpr u32 al_Next = 0;
constexpr u32 al_Lock = 4;
constexpr u32 AssignList_SIZEOF = 8;

// LockDosList, NextDosEntry and FindDosEntry flags
constexpr u32 LDF_READ = 1u << 0;
constexpr u32 LDF_WRITE = 1u << 1;
constexpr u32 LDF_DEVICES = 1u << 2;
constexpr u32 LDF_VOLUMES = 1u << 3;
constexpr u32 LDF_ASSIGNS = 1u << 4;
constexpr u32 LDF_ENTRY = 1u << 5;
constexpr u32 LDF_DELETE = 1u << 6;
constexpr u32 LDF_ALL = LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS;

// struct DevProc and dvp_Flags
constexpr u32 dvp_Port = 0;
constexpr u32 dvp_Lock = 4;
constexpr u32 dvp_Flags = 8;
constexpr u32 dvp_DevNode = 12;
constexpr u32 DevProc_SIZEOF = 16;
constexpr u32 DVPF_UNLOCK = 1u << 0;
constexpr u32 DVPF_ASSIGN = 1u << 1;

// struct FileInfoBlock
constexpr u32 fib_DiskKey = 0;
constexpr u32 fib_DirEntryType = 4;
constexpr u32 fib_FileName = 8;
constexpr u32 fib_Protection = 116;
constexpr u32 fib_EntryType = 120;
constexpr u32 fib_Size = 124;
constexpr u32 fib_NumBlocks = 128;
constexpr u32 fib_DateStamp = 132;
constexpr u32 fib_Comment = 144;
constexpr u32 fib_OwnerUID = 224;
constexpr u32 fib_OwnerGID = 226;
constexpr u32 fib_Reserved = 228;
constexpr u32 fib_SIZEOF = 260;

// struct InfoData
constexpr u32 id_NumSoftErrors = 0;
constexpr u32 id_UnitNumber = 4;
constexpr u32 id_DiskState = 8;
constexpr u32 id_NumBlocks = 12;
constexpr u32 id_NumBlocksUsed = 16;
constexpr u32 id_BytesPerBlock = 20;
constexpr u32 id_DiskType = 24;
constexpr u32 id_VolumeNode = 28;
constexpr u32 id_InUse = 32;
constexpr u32 id_SIZEOF = 36;
constexpr u32 ID_WRITE_PROTECTED = 80;
constexpr u32 ID_VALIDATED = 82;
constexpr u32 ID_DOS_DISK = 0x444F5300;  // 'DOS\0'
constexpr u32 ID_NO_DISK_PRESENT = 0xFFFFFFFF;  // -1
constexpr u32 ID_NOT_REALLY_DOS = 0x4E444F53;   // 'NDOS'

// struct CSource and struct RDArgs
constexpr u32 CS_Buffer = 0;
constexpr u32 CS_Length = 4;
constexpr u32 CS_CurChr = 8;
constexpr u32 RDA_Source = 0;
constexpr u32 RDA_DAList = 12;
constexpr u32 RDA_Buffer = 16;
constexpr u32 RDA_BufSiz = 20;
constexpr u32 RDA_ExtHelp = 24;
constexpr u32 RDA_Flags = 28;
constexpr u32 RDA_SIZEOF = 32;

// struct LocalVar and the variable types and flags
constexpr u32 lv_Node = 0;
constexpr u32 lv_Flags = 14;
constexpr u32 lv_Value = 16;
constexpr u32 lv_Len = 20;
constexpr u32 LocalVar_SIZEOF = 24;
constexpr u32 LV_VAR = 0;
constexpr u32 LV_ALIAS = 1;
constexpr u32 LVF_IGNORE = 0x80;
constexpr u32 GVF_GLOBAL_ONLY = 0x100;
constexpr u32 GVF_LOCAL_ONLY = 0x200;
constexpr u32 GVF_BINARY_VAR = 0x400;
constexpr u32 GVF_DONT_NULL_TERM = 0x800;
constexpr u32 GVF_SAVE_VAR = 0x1000;

constexpr u32 DOSTRUE = 0xFFFFFFFF;
constexpr u32 DOSFALSE = 0;
constexpr u32 MODE_OLDFILE = 1005;
constexpr u32 MODE_NEWFILE = 1006;
constexpr u32 MODE_READWRITE = 1004;
constexpr u32 OFFSET_BEGINNING = 0xFFFFFFFF;  // -1
constexpr u32 OFFSET_CURRENT = 0;
constexpr u32 OFFSET_END = 1;
constexpr u32 SHARED_LOCK = 0xFFFFFFFE;     // -2, ACCESS_READ
constexpr u32 EXCLUSIVE_LOCK = 0xFFFFFFFF;  // -1, ACCESS_WRITE
constexpr u32 CHANGE_LOCK = 0;
constexpr u32 CHANGE_FH = 1;
constexpr u32 ST_ROOT = 1;
constexpr u32 ST_USERDIR = 2;
constexpr u32 ST_FILE = 0xFFFFFFFD;  // -3

constexpr u32 LOCK_SAME = 0;
constexpr u32 LOCK_SAME_VOLUME = 1;
constexpr u32 LOCK_DIFFERENT = 0xFFFFFFFF;  // -1

constexpr u32 ITEM_EQUAL = 0xFFFFFFFE;      // -2
constexpr u32 ITEM_ERROR = 0xFFFFFFFF;      // -1
constexpr u32 ITEM_NOTHING = 0;
constexpr u32 ITEM_UNQUOTED = 1;
constexpr u32 ITEM_QUOTED = 2;

constexpr u32 DOS_FILEHANDLE = 0;
constexpr u32 DOS_EXALLCONTROL = 1;
constexpr u32 DOS_FIB = 2;
constexpr u32 DOS_STDPKT = 3;
constexpr u32 DOS_CLI = 4;
constexpr u32 DOS_RDARGS = 5;

constexpr u32 ED_NAME = 1;
constexpr u32 ED_TYPE = 2;
constexpr u32 ED_SIZE = 3;
constexpr u32 ED_PROTECTION = 4;
constexpr u32 ED_DATE = 5;
constexpr u32 ED_COMMENT = 6;

// struct ExAllData and struct ExAllControl
constexpr u32 ed_Next = 0;
constexpr u32 ed_Name = 4;
constexpr u32 ed_Type = 8;
constexpr u32 ed_Size = 12;
constexpr u32 ed_Prot = 16;
constexpr u32 ed_Days = 20;
constexpr u32 ed_Mins = 24;
constexpr u32 ed_Ticks = 28;
constexpr u32 ed_Comment = 32;
constexpr u32 eac_Entries = 0;
constexpr u32 eac_LastKey = 4;
constexpr u32 eac_MatchString = 8;
constexpr u32 eac_MatchFunc = 12;
constexpr u32 eac_SIZEOF = 16;

// struct NotifyRequest and its flags (dos/notify.h)
constexpr u32 nr_Name = 0;
constexpr u32 nr_FullName = 4;
constexpr u32 nr_UserData = 8;
constexpr u32 nr_Flags = 12;
constexpr u32 nr_Port = 16;
constexpr u32 nr_Task = 16;
constexpr u32 nr_SignalNum = 20;
constexpr u32 nr_MsgCount = 40;
constexpr u32 nr_Handler = 44;
constexpr u32 NotifyRequest_SIZEOF = 48;
constexpr u32 NRF_SEND_MESSAGE = 1;
constexpr u32 NRF_SEND_SIGNAL = 2;
constexpr u32 NRF_WAIT_REPLY = 8;
constexpr u32 NRF_NOTIFY_INITIAL = 16;

// struct NotifyMessage, a Message with the notification fields after it
constexpr u32 nm_Class = 20;
constexpr u32 nm_Code = 24;
constexpr u32 nm_NReq = 26;
constexpr u32 nm_DoNotTouch = 30;
constexpr u32 nm_DoNotTouch2 = 34;
constexpr u32 NotifyMessage_SIZEOF = 38;
constexpr u32 NOTIFY_CLASS = 0x40000000;
constexpr u32 NOTIFY_CODE = 0x1234;

// struct DosPacket, struct StandardPacket and packet action numbers
constexpr u32 dp_Link = 0;
constexpr u32 dp_Port = 4;
constexpr u32 dp_Type = 8;
constexpr u32 dp_Res1 = 12;
constexpr u32 dp_Res2 = 16;
constexpr u32 dp_Arg1 = 20;
constexpr u32 dp_SIZEOF = 48;
constexpr u32 sp_Msg = 0;
constexpr u32 sp_Pkt = MN_SIZE;
constexpr u32 sp_SIZEOF = MN_SIZE + dp_SIZEOF;

constexpr u32 ACTION_CURRENT_VOLUME = 7;
constexpr u32 ACTION_LOCATE_OBJECT = 8;
constexpr u32 ACTION_FREE_LOCK = 15;
constexpr u32 ACTION_DELETE_OBJECT = 16;
constexpr u32 ACTION_RENAME_OBJECT = 17;
constexpr u32 ACTION_COPY_DIR = 19;
constexpr u32 ACTION_SET_PROTECT = 21;
constexpr u32 ACTION_CREATE_DIR = 22;
constexpr u32 ACTION_EXAMINE_OBJECT = 23;
constexpr u32 ACTION_EXAMINE_NEXT = 24;
constexpr u32 ACTION_RENAME_DISK = 9;
constexpr u32 ACTION_DISK_INFO = 25;
constexpr u32 ACTION_FORMAT = 1020;
constexpr u32 ACTION_INHIBIT = 31;
constexpr u32 ACTION_INFO = 26;
constexpr u32 ACTION_SET_COMMENT = 28;
constexpr u32 ACTION_PARENT = 29;
constexpr u32 ACTION_SET_DATE = 34;
constexpr u32 ACTION_SAME_LOCK = 40;
constexpr u32 ACTION_READ = 82;
constexpr u32 ACTION_WRITE = 87;
constexpr u32 ACTION_IS_FILESYSTEM = 1027;

// struct AnchorPath, struct AChain and their flag bits (dos/dosasl.h)
constexpr u32 ap_Base = 0;
constexpr u32 ap_Last = 4;
constexpr u32 ap_Current = 4;
constexpr u32 ap_BreakBits = 8;
constexpr u32 ap_FoundBreak = 12;
constexpr u32 ap_Flags = 16;
constexpr u32 ap_Reserved = 17;
constexpr u32 ap_Strlen = 18;
constexpr u32 ap_Info = 20;
constexpr u32 ap_Buf = 280;
constexpr u32 APF_DOWILD = 1;
constexpr u32 APF_ITSWILD = 2;
constexpr u32 APF_DODIR = 4;
constexpr u32 APF_DIDDIR = 8;
constexpr u32 APF_NOMEMERR = 16;
constexpr u32 APF_DODOT = 32;
constexpr u32 APF_DirChanged = 64;
constexpr u32 APF_FollowHLinks = 128;

constexpr u32 an_Child = 0;
constexpr u32 an_Parent = 4;
constexpr u32 an_Lock = 8;
constexpr u32 an_Info = 12;
constexpr u32 an_Flags = 272;
constexpr u32 an_String = 273;
constexpr u32 AChain_SIZEOF = 274;
constexpr u32 DDF_PatternBit = 1;
constexpr u32 DDF_ExaminedBit = 2;
constexpr u32 DDF_Completed = 4;
constexpr u32 DDF_AllBit = 8;
constexpr u32 DDF_Single = 16;

// IoErr() codes
using hombre::ERROR_NO_FREE_STORE;
using hombre::ERROR_TASK_TABLE_FULL;
using hombre::ERROR_BAD_TEMPLATE;
using hombre::ERROR_BAD_NUMBER;
using hombre::ERROR_REQUIRED_ARG_MISSING;
using hombre::ERROR_KEY_NEEDS_ARG;
using hombre::ERROR_TOO_MANY_ARGS;
using hombre::ERROR_UNMATCHED_QUOTES;
using hombre::ERROR_LINE_TOO_LONG;
using hombre::ERROR_FILE_NOT_OBJECT;
using hombre::ERROR_INVALID_RESIDENT_LIBRARY;
using hombre::ERROR_NO_DEFAULT_DIR;
using hombre::ERROR_OBJECT_IN_USE;
using hombre::ERROR_OBJECT_EXISTS;
using hombre::ERROR_DIR_NOT_FOUND;
using hombre::ERROR_OBJECT_NOT_FOUND;
using hombre::ERROR_BAD_STREAM_NAME;
using hombre::ERROR_OBJECT_TOO_LARGE;
using hombre::ERROR_ACTION_NOT_KNOWN;
using hombre::ERROR_INVALID_COMPONENT_NAME;
using hombre::ERROR_INVALID_LOCK;
using hombre::ERROR_OBJECT_WRONG_TYPE;
using hombre::ERROR_DISK_NOT_VALIDATED;
using hombre::ERROR_DISK_WRITE_PROTECTED;
using hombre::ERROR_RENAME_ACROSS_DEVICES;
using hombre::ERROR_DIRECTORY_NOT_EMPTY;
using hombre::ERROR_TOO_MANY_LEVELS;
using hombre::ERROR_DEVICE_NOT_MOUNTED;
using hombre::ERROR_SEEK_ERROR;
using hombre::ERROR_COMMENT_TOO_BIG;
using hombre::ERROR_DISK_FULL;
using hombre::ERROR_DELETE_PROTECTED;
using hombre::ERROR_WRITE_PROTECTED;
using hombre::ERROR_READ_PROTECTED;
using hombre::ERROR_NOT_A_DOS_DISK;
using hombre::ERROR_NO_DISK;
using hombre::ERROR_NO_MORE_ENTRIES;
using hombre::ERROR_IS_SOFT_LINK;
using hombre::ERROR_OBJECT_LINKED;
using hombre::ERROR_BAD_HUNK;
using hombre::ERROR_NOT_IMPLEMENTED;
using hombre::ERROR_RECORD_NOT_LOCKED;
using hombre::ERROR_LOCK_COLLISION;
using hombre::ERROR_LOCK_TIMEOUT;
using hombre::ERROR_UNLOCK_ERROR;
using hombre::ERROR_BUFFER_OVERFLOW;
using hombre::ERROR_BREAK;
using hombre::ERROR_NOT_EXECUTABLE;

}

}
