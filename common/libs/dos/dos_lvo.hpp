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

#include "../../types.hpp"

namespace hombre {

// Library vector offsets of dos.library, n of LVO -n, as the 3.2 function
// description numbers them.
namespace dos_lvo {

constexpr u32 Open = 30;
constexpr u32 Close = 36;
constexpr u32 Read = 42;
constexpr u32 Write = 48;
constexpr u32 Input = 54;
constexpr u32 Output = 60;
constexpr u32 Seek = 66;
constexpr u32 DeleteFile = 72;
constexpr u32 Rename = 78;
constexpr u32 Lock = 84;
constexpr u32 UnLock = 90;
constexpr u32 DupLock = 96;
constexpr u32 Examine = 102;
constexpr u32 ExNext = 108;
constexpr u32 Info = 114;
constexpr u32 CreateDir = 120;
constexpr u32 CurrentDir = 126;
constexpr u32 IoErr = 132;
constexpr u32 CreateProc = 138;
constexpr u32 Exit = 144;
constexpr u32 LoadSeg = 150;
constexpr u32 UnLoadSeg = 156;
constexpr u32 SetComment = 180;
constexpr u32 SetProtection = 186;
constexpr u32 DateStamp = 192;
constexpr u32 Delay = 198;
constexpr u32 WaitForChar = 204;
constexpr u32 ParentDir = 210;
constexpr u32 IsInteractive = 216;
constexpr u32 Execute = 222;
constexpr u32 AllocDosObject = 228;
constexpr u32 FreeDosObject = 234;
constexpr u32 DoPkt = 240;
constexpr u32 SendPkt = 246;
constexpr u32 WaitPkt = 252;
constexpr u32 ReplyPkt = 258;
constexpr u32 AbortPkt = 264;
constexpr u32 LockRecord = 270;
constexpr u32 LockRecords = 276;
constexpr u32 UnLockRecord = 282;
constexpr u32 UnLockRecords = 288;
constexpr u32 SelectInput = 294;
constexpr u32 SelectOutput = 300;
constexpr u32 FGetC = 306;
constexpr u32 FPutC = 312;
constexpr u32 UnGetC = 318;
constexpr u32 FRead = 324;
constexpr u32 FWrite = 330;
constexpr u32 FGets = 336;
constexpr u32 FPuts = 342;
constexpr u32 VFWritef = 348;
constexpr u32 VFPrintf = 354;
constexpr u32 Flush = 360;
constexpr u32 SetVBuf = 366;
constexpr u32 DupLockFromFH = 372;
constexpr u32 OpenFromLock = 378;
constexpr u32 ParentOfFH = 384;
constexpr u32 ExamineFH = 390;
constexpr u32 SetFileDate = 396;
constexpr u32 NameFromLock = 402;
constexpr u32 NameFromFH = 408;
constexpr u32 SplitName = 414;
constexpr u32 SameLock = 420;
constexpr u32 SetMode = 426;
constexpr u32 ExAll = 432;
constexpr u32 ChangeMode = 450;
constexpr u32 SetFileSize = 456;
constexpr u32 SetIoErr = 462;
constexpr u32 Fault = 468;
constexpr u32 PrintFault = 474;
constexpr u32 ErrorReport = 480;
constexpr u32 Cli = 492;
constexpr u32 CreateNewProc = 498;
constexpr u32 RunCommand = 504;
constexpr u32 GetConsoleTask = 510;
constexpr u32 SetConsoleTask = 516;
constexpr u32 GetFileSysTask = 522;
constexpr u32 SetFileSysTask = 528;
constexpr u32 GetArgStr = 534;
constexpr u32 SetArgStr = 540;
constexpr u32 FindCliProc = 546;
constexpr u32 MaxCli = 552;
constexpr u32 SetCurrentDirName = 558;
constexpr u32 GetCurrentDirName = 564;
constexpr u32 SetProgramName = 570;
constexpr u32 GetProgramName = 576;
constexpr u32 SetProgramDir = 594;
constexpr u32 GetProgramDir = 600;
constexpr u32 SetPrompt = 582;
constexpr u32 GetPrompt = 588;
constexpr u32 SystemTagList = 606;
constexpr u32 AssignLock = 612;
constexpr u32 AssignLate = 618;
constexpr u32 AssignPath = 624;
constexpr u32 AssignAdd = 630;
constexpr u32 RemAssignList = 636;
constexpr u32 DeviceProc = 174;
constexpr u32 GetDeviceProc = 642;
constexpr u32 FreeDeviceProc = 648;
constexpr u32 LockDosList = 654;
constexpr u32 UnLockDosList = 660;
constexpr u32 AttemptLockDosList = 666;
constexpr u32 RemDosEntry = 672;
constexpr u32 AddDosEntry = 678;
constexpr u32 FindDosEntry = 684;
constexpr u32 MakeDosEntry = 696;
constexpr u32 FreeDosEntry = 702;
constexpr u32 AddBuffers = 732;
constexpr u32 NextDosEntry = 690;
constexpr u32 IsFileSystem = 708;
constexpr u32 Format = 714;
constexpr u32 Relabel = 720;
constexpr u32 Inhibit = 726;
constexpr u32 CompareDates = 738;
constexpr u32 DateToStr = 744;
constexpr u32 StrToDate = 750;
constexpr u32 NewLoadSeg = 768;
constexpr u32 FindSegment = 780;
constexpr u32 CheckSignal = 792;
constexpr u32 ReadArgs = 798;
constexpr u32 FindArg = 804;
constexpr u32 ReadItem = 810;
constexpr u32 StrToLong = 816;
constexpr u32 MatchFirst = 822;
constexpr u32 MatchNext = 828;
constexpr u32 MatchEnd = 834;
constexpr u32 ParsePattern = 840;
constexpr u32 MatchPattern = 846;
constexpr u32 FreeArgs = 858;
constexpr u32 FilePart = 870;
constexpr u32 PathPart = 876;
constexpr u32 AddPart = 882;
constexpr u32 StartNotify = 888;
constexpr u32 EndNotify = 894;
constexpr u32 SetVar = 900;
constexpr u32 GetVar = 906;
constexpr u32 DeleteVar = 912;
constexpr u32 FindVar = 918;
constexpr u32 WriteChars = 942;
constexpr u32 PutStr = 948;
constexpr u32 VPrintf = 954;
constexpr u32 ParsePatternNoCase = 966;
constexpr u32 MatchPatternNoCase = 972;
constexpr u32 SameDevice = 984;
constexpr u32 ExAllEnd = 990;
// The last vector of the 3.1 library.
constexpr u32 SetOwner = 996;
constexpr u32 GetCurrentDir = 1026;
constexpr u32 PutErrStr = 1128;
constexpr u32 ErrorOutput = 1134;
// The last vector of the 3.2 library; dos's table reaches down to it, so
// that every vector a 3.2 program may call is there.
constexpr u32 ScanStackToken = 1158;

}

}
