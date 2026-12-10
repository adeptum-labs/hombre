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

| Checks that the machine is a 68020: what exec reports, the vector base
| register, and a sample of the instructions and addressing modes a 68000
| does not have.
|
| Returns 0, or the number of the first check that failed.

        .set    EXECBASE, 4
        .set    ATTNFLAGS, 296
        .set    LVO_SUPERVISOR, -30
        .set    AFF_68010_68020, 3
        .set    SCRATCH, 64

        .text
        .globl  _start

| D7 = the check running, A2 = scratch memory on the stack.
_start:
        movem.l %d1-%d7/%a2-%a6,-(%sp)
        lea     -SCRATCH(%sp),%sp
        move.l  %sp,%a2

        moveq   #21,%d7                 | AttnFlags
        move.l  EXECBASE.w,%a6
        move.w  ATTNFLAGS(%a6),%d0
        and.w   #AFF_68010_68020,%d0
        cmp.w   #AFF_68010_68020,%d0
        bne     failed

        moveq   #22,%d7                 | the vector base register is 0
        lea     read_vbr(%pc),%a5
        moveq   #-1,%d0
        jsr     LVO_SUPERVISOR(%a6)
        tst.l   %d0
        bne     failed

        moveq   #23,%d7                 | a long at an odd address
        move.l  #0x00112233,(%a2)
        move.l  #0x44556677,4(%a2)
        move.l  1(%a2),%d0
        cmp.l   #0x11223344,%d0
        bne     failed

        moveq   #24,%d7                 | a 64-bit product
        move.l  #0x12345678,%d0
        moveq   #16,%d1
        mulu.l  %d1,%d2:%d0
        cmp.l   #0x23456780,%d0
        bne     failed
        cmp.l   #1,%d2
        bne     failed

        moveq   #25,%d7                 | a 32-bit divide
        move.l  #-100000,%d0
        moveq   #7,%d1
        divs.l  %d1,%d0
        cmp.l   #-14285,%d0
        bne     failed

        moveq   #26,%d7                 | a bit field
        move.l  #0x12345678,%d0
        bfextu  %d0{#4:#8},%d1
        cmp.l   #0x23,%d1
        bne     failed

        moveq   #27,%d7                 | compare and swap, match then miss
        moveq   #5,%d1
        moveq   #9,%d2
        move.l  %d1,(%a2)
        cas.l   %d1,%d2,(%a2)
        bne     failed
        cmp.l   (%a2),%d2
        bne     failed
        moveq   #5,%d1
        cas.l   %d1,%d2,(%a2)
        beq     failed
        cmp.l   %d2,%d1
        bne     failed

        moveq   #28,%d7                 | a value within its bounds
        move.w  #10,(%a2)
        move.w  #20,2(%a2)
        moveq   #15,%d0
        chk2.w  (%a2),%d0
        bcs     failed

        moveq   #29,%d7                 | memory indirect with a scaled index
        lea     16(%a2),%a0
        move.l  %a0,(%a2)
        move.l  #0x12345678,8(%a0)
        moveq   #2,%d1
        move.l  ([%a2],%d1.l*4),%d0
        cmp.l   #0x12345678,%d0
        bne     failed

        moveq   #30,%d7                 | a conditional trap not taken
        moveq   #1,%d0
        trapeq

        moveq   #31,%d7                 | a byte extended to a long
        move.l  #0x1280,%d0
        extb.l  %d0
        cmp.l   #-128,%d0
        bne     failed

        moveq   #32,%d7                 | a branch with a long displacement
        bra.l   passed
        bra     failed

passed:
        moveq   #0,%d7

failed:
        move.l  %d7,%d0
        lea     SCRATCH(%sp),%sp
        movem.l (%sp)+,%d1-%d7/%a2-%a6
        rts

read_vbr:
        movec   %vbr,%d0
        rte
