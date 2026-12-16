/*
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
 */

#ifndef EXEC_PRIVATE_H
#define EXEC_PRIVATE_H

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif
#ifndef EXEC_LIBRARIES_H
#include <exec/libraries.h>
#endif

/* Private memory of Hombre's exec 60.1: memory only the calling program
 * sees, shown from PRIVATE_WINDOW_START on in units of PRIVATE_UNIT. Never
 * give it to a device, put a stack, task, port, message or IORequest in
 * it, or run code from it. */
#define PRIVATE_EXEC_VERSION   60
#define PRIVATE_EXEC_REVISION  1
#define PRIVATE_UNIT           0x00200000UL
#define PRIVATE_WINDOW_START   0x80000000UL
#define PRIVATE_WINDOW_END     0xF0000000UL

/* Whether exec has the functions: check this, and that lib_IdString
 * contains "(Hombre)". PrivateInfo returning 0 then means the PC has no
 * memory for it. */
#define PRIVATE_EXEC_OK(lib) \
    ((lib)->lib_Version > PRIVATE_EXEC_VERSION || \
     ((lib)->lib_Version == PRIVATE_EXEC_VERSION && \
      (lib)->lib_Revision >= PRIVATE_EXEC_REVISION))

/* All sizes are in units of pi_UnitSize. */
struct PrivateInfo {
    ULONG pi_Size;            /* set by the caller: the bytes it has room for */
    ULONG pi_UnitSize;
    ULONG pi_WindowStart;
    ULONG pi_WindowUnits;
    ULONG pi_FreeWindowUnits;
    ULONG pi_LargestFreeRun;
    ULONG pi_PoolUnits;       /* left for every program */
    ULONG pi_ProgramUnits;    /* held by the calling program */
    ULONG pi_ProgramLimit;    /* what it may hold */
};

#endif
