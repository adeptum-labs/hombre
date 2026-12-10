| The Hombre Operating System.
| Copyright © 2026 Adam Waldenberg and Adeptum AB.
|
| SPDX-License-Identifier: GPL-3.0-or-later
|
| This program is free software: you can redistribute it and/or modify
| it under the terms of the GNU General Public License as published by
| the Free Software Foundation, either version 3 of the License, or
| (at your option) any later version.
|
| This program is distributed in the hope that it will be useful,
| but WITHOUT ANY WARRANTY; without even the implied warranty of
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
| GNU General Public License for more details.
|
| You should have received a copy of the GNU General Public License
| along with this program.  If not, see <https://www.gnu.org/licenses/>.
|
| Website: https://www.adeptum.se
| Contact: info@adeptum.se

| Checks bsdsocket.library as a program uses it. With an argument starting
| with "e" it also talks to an echo peer on the network.
|
| Returns 0, or the number of the check that failed.

        .set    EXECBASE, 4
        .set    LVO_AllocMem, -198
        .set    LVO_FreeMem, -210
        .set    LVO_CloseLibrary, -414
        .set    LVO_OpenLibrary, -552
        .set    LVO_Delay, -198

        .set    LVO_getdtablesize, -138
        .set    LVO_Errno, -162
        .set    LVO_SetErrnoPtr, -168
        .set    LVO_gethostid, -288
        .set    LVO_SocketBaseTagList, -294
        .set    LVO_bpf_open, -366

        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    SCRATCH, 65536
        .set    ENOSYS, 78
        .set    SBTM_GETVAL_BREAKMASK, 0x80000002
        .set    LOOPBACK, 0x7F000001
        .set    ADDRESS_TRIES, 20       | of half a second each

        .macro  check n
        move.l  #\n,%d7
        .endm

        .text
        .globl  _start

| D7 = the check running, D6 = 1 in echo mode, A5 = the bsdsocket base,
| A4 = 64 KiB of cleared memory.
_start:
        movem.l %d1-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        tst.l   %d0
        beq     1f
        cmp.b   #'e',(%a0)
        bne     1f
        moveq   #1,%d6
1:
        move.l  EXECBASE.w,%a6
        move.l  #SCRATCH,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     LVO_AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        move.l  %d0,%a4

        check   1                       | the library opens
        bsr     open_bsdsocket
        move.l  %d0,%a5
        tst.l   %d0
        beq     free_scratch

        check   2                       | each open has a base of its own
        bsr     open_bsdsocket
        tst.l   %d0
        beq     failed
        cmp.l   %a5,%d0
        beq     failed
        move.l  %d0,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)

        check   3                       | 64 descriptors to start with
        move.l  %a5,%a6
        jsr     LVO_getdtablesize(%a6)
        cmp.l   #64,%d0
        bne     failed

        check   4                       | a function left out sets errno
        move.l  %a4,%a0
        moveq   #4,%d0
        jsr     LVO_SetErrnoPtr(%a6)
        moveq   #0,%d0
        jsr     LVO_bpf_open(%a6)
        cmp.l   #-1,%d0
        bne     failed
        cmp.l   #ENOSYS,(%a4)
        bne     failed

        check   5                       | which Errno() gives too
        jsr     LVO_Errno(%a6)
        cmp.l   #ENOSYS,%d0
        bne     failed

        check   6                       | the break mask is Ctrl+C
        lea     16(%a4),%a0
        move.l  #SBTM_GETVAL_BREAKMASK,(%a0)
        clr.l   4(%a0)
        clr.l   8(%a0)
        jsr     LVO_SocketBaseTagList(%a6)
        tst.l   %d0
        bne     failed
        cmp.l   #0x1000,20(%a4)
        bne     failed

        tst.l   %d6
        beq     passed
        bsr     wait_for_address

passed:
        moveq   #0,%d7
failed:
        move.l  %a5,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)
free_scratch:
        move.l  %a4,%a1
        move.l  #SCRATCH,%d0
        move.l  EXECBASE.w,%a6
        jsr     LVO_FreeMem(%a6)
out:
        move.l  %d7,%d0
        movem.l (%sp)+,%d1-%d7/%a2-%a6
        rts
no_memory:
        moveq   #1,%d7
        bra     out

| D0 = a new bsdsocket base of version 4, or 0.
open_bsdsocket:
        move.l  EXECBASE.w,%a6
        lea     socket_name(%pc),%a1
        moveq   #4,%d0
        jsr     LVO_OpenLibrary(%a6)
        rts

| Waits until the network has given the machine an address, 10 s at most.
| What follows fails by itself if none comes.
wait_for_address:
        movem.l %d2/%a6,-(%sp)
        move.l  EXECBASE.w,%a6
        lea     dos_name(%pc),%a1
        moveq   #0,%d0
        jsr     LVO_OpenLibrary(%a6)
        tst.l   %d0
        beq     3f
        move.l  %d0,%a3
        moveq   #ADDRESS_TRIES-1,%d2
1:      move.l  %a5,%a6
        jsr     LVO_gethostid(%a6)
        cmp.l   #LOOPBACK,%d0
        bne     2f
        moveq   #25,%d1
        move.l  %a3,%a6
        jsr     LVO_Delay(%a6)
        dbra    %d2,1b
2:      move.l  %a3,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)
3:      movem.l (%sp)+,%d2/%a6
        rts

socket_name:
        .asciz  "bsdsocket.library"
dos_name:
        .asciz  "dos.library"
        .even
