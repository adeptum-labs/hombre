* The Hombre Operating System.
* Copyright © 2026 Adam Waldenberg and Adeptum AB.
*
* SPDX-License-Identifier: MIT
*
* Permission is hereby granted, free of charge, to any person obtaining
* a copy of this software and associated documentation files (the
* "Software"), to deal in the Software without restriction, including
* without limitation the rights to use, copy, modify, merge, publish,
* distribute, sublicense, and/or sell copies of the Software, and to
* permit persons to whom the Software is furnished to do so, subject to
* the following conditions:
*
* The above copyright notice and this permission notice shall be
* included in all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
* NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
* BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
* ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
* CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
* SOFTWARE.
*
* Website: https://www.adeptum.se
* Contact: info@adeptum.se

IFND EXEC_PRIVATE_I
EXEC_PRIVATE_I SET 1

INCLUDE "exec/types.i"

PRIVATE_EXEC_VERSION EQU 60
PRIVATE_EXEC_REVISION EQU 1
PRIVATE_UNIT EQU $00200000
PRIVATE_WINDOW_START EQU $80000000
PRIVATE_WINDOW_END EQU $F0000000

 STRUCTURE PrivateInfo,0
    ULONG pi_Size
    ULONG pi_UnitSize
    ULONG pi_WindowStart
    ULONG pi_WindowUnits
    ULONG pi_FreeWindowUnits
    ULONG pi_LargestFreeRun
    ULONG pi_PoolUnits
    ULONG pi_ProgramUnits
    ULONG pi_ProgramLimit
 LABEL PrivateInfo_SIZEOF

 ENDC
