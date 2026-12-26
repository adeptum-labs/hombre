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

// Library vector offsets of exec.library, n of LVO -n, as the 3.1 function
// description numbers them.
namespace exec_lvo {

constexpr u32 Supervisor = 30;
constexpr u32 InitStruct = 78;
constexpr u32 MakeLibrary = 84;
constexpr u32 MakeFunctions = 90;
constexpr u32 FindResident = 96;
constexpr u32 InitResident = 102;
constexpr u32 Alert = 108;
constexpr u32 Debug = 114;
constexpr u32 Disable = 120;
constexpr u32 Enable = 126;
constexpr u32 Forbid = 132;
constexpr u32 Permit = 138;
constexpr u32 SetSR = 144;
constexpr u32 SuperState = 150;
constexpr u32 UserState = 156;
constexpr u32 SetIntVector = 162;
constexpr u32 AddIntServer = 168;
constexpr u32 RemIntServer = 174;
constexpr u32 Cause = 180;
constexpr u32 AllocMem = 198;
constexpr u32 Allocate = 186;
constexpr u32 Deallocate = 192;
constexpr u32 AllocAbs = 204;
constexpr u32 FreeMem = 210;
constexpr u32 AvailMem = 216;
constexpr u32 AllocEntry = 222;
constexpr u32 FreeEntry = 228;
constexpr u32 Insert = 234;
constexpr u32 AddHead = 240;
constexpr u32 AddTail = 246;
constexpr u32 Remove = 252;
constexpr u32 RemHead = 258;
constexpr u32 RemTail = 264;
constexpr u32 Enqueue = 270;
constexpr u32 FindName = 276;
constexpr u32 AddTask = 282;
constexpr u32 RemTask = 288;
constexpr u32 FindTask = 294;
constexpr u32 SetTaskPri = 300;
constexpr u32 SetSignal = 306;
constexpr u32 Wait = 318;
constexpr u32 Signal = 324;
constexpr u32 AllocSignal = 330;
constexpr u32 FreeSignal = 336;
constexpr u32 AllocTrap = 342;
constexpr u32 FreeTrap = 348;
constexpr u32 AddPort = 354;
constexpr u32 RemPort = 360;
constexpr u32 PutMsg = 366;
constexpr u32 GetMsg = 372;
constexpr u32 ReplyMsg = 378;
constexpr u32 WaitPort = 384;
constexpr u32 FindPort = 390;
constexpr u32 AddLibrary = 396;
constexpr u32 RemLibrary = 402;
constexpr u32 OldOpenLibrary = 408;
constexpr u32 CloseLibrary = 414;
constexpr u32 SetFunction = 420;
constexpr u32 SumLibrary = 426;
constexpr u32 AddDevice = 432;
constexpr u32 RemDevice = 438;
constexpr u32 OpenDevice = 444;
constexpr u32 CloseDevice = 450;
constexpr u32 DoIO = 456;
constexpr u32 SendIO = 462;
constexpr u32 CheckIO = 468;
constexpr u32 WaitIO = 474;
constexpr u32 AbortIO = 480;
constexpr u32 AddResource = 486;
constexpr u32 RemResource = 492;
constexpr u32 OpenResource = 498;
constexpr u32 RawDoFmt = 522;
constexpr u32 GetCC = 528;
constexpr u32 TypeOfMem = 534;
constexpr u32 Procure = 540;
constexpr u32 Vacate = 546;
constexpr u32 OpenLibrary = 552;
constexpr u32 InitSemaphore = 558;
constexpr u32 ObtainSemaphore = 564;
constexpr u32 ReleaseSemaphore = 570;
constexpr u32 AttemptSemaphore = 576;
constexpr u32 ObtainSemaphoreList = 582;
constexpr u32 ReleaseSemaphoreList = 588;
constexpr u32 FindSemaphore = 594;
constexpr u32 AddSemaphore = 600;
constexpr u32 RemSemaphore = 606;
constexpr u32 SumKickData = 612;
constexpr u32 AddMemList = 618;
constexpr u32 CopyMem = 624;
constexpr u32 CopyMemQuick = 630;
constexpr u32 CacheClearU = 636;
constexpr u32 CacheClearE = 642;
constexpr u32 CacheControl = 648;
constexpr u32 CreateIORequest = 654;
constexpr u32 DeleteIORequest = 660;
constexpr u32 CreateMsgPort = 666;
constexpr u32 DeleteMsgPort = 672;
constexpr u32 ObtainSemaphoreShared = 678;
constexpr u32 AllocVec = 684;
constexpr u32 FreeVec = 690;
constexpr u32 CreatePool = 696;
constexpr u32 DeletePool = 702;
constexpr u32 AllocPooled = 708;
constexpr u32 FreePooled = 714;
constexpr u32 AttemptSemaphoreShared = 720;
constexpr u32 ColdReboot = 726;
constexpr u32 StackSwap = 732;
constexpr u32 CachePreDMA = 762;
constexpr u32 CachePostDMA = 768;
constexpr u32 AddMemHandler = 774;
constexpr u32 RemMemHandler = 780;
constexpr u32 NewMinList = 828;

// Hombre's own, from exec 60.1, past every offset AmigaOS 3.2, MorphOS
// and AmigaOS 4 give exec's 68000 jump table. Hombre keeps 3000 to 3594.
constexpr u32 AllocPrivate = 3000;
constexpr u32 FreePrivate = 3006;
constexpr u32 CreatePrivateStore = 3012;
constexpr u32 DeletePrivateStore = 3018;
constexpr u32 MapPrivate = 3024;
constexpr u32 UnmapPrivate = 3030;
constexpr u32 PrivateInfo = 3036;

}

// The standard vectors every library starts with.
namespace lib_lvo {

constexpr u32 Open = 6;
constexpr u32 Close = 12;
constexpr u32 Expunge = 18;
constexpr u32 Reserved = 24;

}

// The standard vectors every device starts with.
namespace dev_lvo {

constexpr u32 Open = 6;
constexpr u32 Close = 12;
constexpr u32 Expunge = 18;
constexpr u32 Reserved = 24;
constexpr u32 BeginIO = 30;
constexpr u32 AbortIO = 36;

}

}
