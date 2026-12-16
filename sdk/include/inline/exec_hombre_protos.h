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

#ifndef INLINE_EXEC_HOMBRE_PROTOS_H
#define INLINE_EXEC_HOMBRE_PROTOS_H

APTR __AllocPrivate(__reg("a6") void *, __reg("d0") ULONG byteSize,
                    __reg("d1") ULONG flags) = "\tjsr\t-3000(a6)";
#define AllocPrivate(byteSize, flags) __AllocPrivate(SysBase, (byteSize), (flags))

VOID __FreePrivate(__reg("a6") void *, __reg("a1") APTR memory) =
    "\tjsr\t-3006(a6)";
#define FreePrivate(memory) __FreePrivate(SysBase, (memory))

APTR __CreatePrivateStore(__reg("a6") void *, __reg("d0") ULONG byteSize,
                          __reg("d1") ULONG flags) = "\tjsr\t-3012(a6)";
#define CreatePrivateStore(byteSize, flags) \
    __CreatePrivateStore(SysBase, (byteSize), (flags))

VOID __DeletePrivateStore(__reg("a6") void *, __reg("a0") APTR store) =
    "\tjsr\t-3018(a6)";
#define DeletePrivateStore(store) __DeletePrivateStore(SysBase, (store))

APTR __MapPrivate(__reg("a6") void *, __reg("a0") APTR store,
                  __reg("d0") ULONG offset, __reg("d1") ULONG byteSize,
                  __reg("a1") APTR address) = "\tjsr\t-3024(a6)";
#define MapPrivate(store, offset, byteSize, address) \
    __MapPrivate(SysBase, (store), (offset), (byteSize), (address))

VOID __UnmapPrivate(__reg("a6") void *, __reg("a1") APTR address,
                    __reg("d0") ULONG byteSize) = "\tjsr\t-3030(a6)";
#define UnmapPrivate(address, byteSize) \
    __UnmapPrivate(SysBase, (address), (byteSize))

ULONG __PrivateInfo(__reg("a6") void *, __reg("a0") struct PrivateInfo *info) =
    "\tjsr\t-3036(a6)";
#define PrivateInfo(info) __PrivateInfo(SysBase, (info))

#endif
