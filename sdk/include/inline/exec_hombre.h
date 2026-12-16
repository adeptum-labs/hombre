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

#ifndef INLINE_EXEC_HOMBRE_H
#define INLINE_EXEC_HOMBRE_H

#include <inline/macros.h>

#ifndef EXEC_BASE_NAME
#define EXEC_BASE_NAME SysBase
#endif

#define AllocPrivate(byteSize, flags) \
    LP2(0xbb8, APTR, AllocPrivate, ULONG, byteSize, d0, ULONG, flags, d1, , EXEC_BASE_NAME)
#define FreePrivate(memory) \
    LP1NR(0xbbe, FreePrivate, APTR, memory, a1, , EXEC_BASE_NAME)
#define CreatePrivateStore(byteSize, flags) \
    LP2(0xbc4, APTR, CreatePrivateStore, ULONG, byteSize, d0, ULONG, flags, d1, , EXEC_BASE_NAME)
#define DeletePrivateStore(store) \
    LP1NR(0xbca, DeletePrivateStore, APTR, store, a0, , EXEC_BASE_NAME)
#define MapPrivate(store, offset, byteSize, address) \
    LP4(0xbd0, APTR, MapPrivate, APTR, store, a0, ULONG, offset, d0, ULONG, byteSize, d1, \
        APTR, address, a1, , EXEC_BASE_NAME)
#define UnmapPrivate(address, byteSize) \
    LP2NR(0xbd6, UnmapPrivate, APTR, address, a1, ULONG, byteSize, d0, , EXEC_BASE_NAME)
#define PrivateInfo(info) \
    LP1(0xbdc, ULONG, PrivateInfo, struct PrivateInfo *, info, a0, , EXEC_BASE_NAME)

#endif
