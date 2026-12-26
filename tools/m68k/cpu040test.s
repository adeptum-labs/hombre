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

| Checks that the machine is a 68040: what exec reports, a register only it
| has, MOVE16, and its floating-point unit with what the support software
| adds, whose registers a second task and an exception leave alone.
|
| Returns 0, or the number of the first check that failed.

        .set    EXECBASE, 4
        .set    ATTNFLAGS, 296
        .set    LVO_SUPERVISOR, -30
        .set    LVO_FORBID, -132
        .set    LVO_ALLOCMEM, -198
        .set    LVO_FREEMEM, -210
        .set    LVO_ADDTASK, -282
        .set    LVO_FINDTASK, -294
        .set    LVO_WAIT, -318
        .set    LVO_SIGNAL, -324
        .set    LVO_CACHECLEARU, -636
        .set    AFF_ALL_040, 0x7F       | 68010 to 68040, 68881, 68882, FPU40
        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    SIGF_SINGLE, 0x10
        .set    NT_TASK, 1
        .set    LN_TYPE, 8
        .set    TC_TRAPCODE, 50
        .set    TC_SPREG, 54
        .set    TC_SPLOWER, 58
        .set    TC_SPUPPER, 62

| The memory at A3: the other task, what the two share, and its stack.
        .set    PARENT, 96
        .set    WRONG, 100              | what the other task found wrong
        .set    CHILD_STACK, 128
        .set    MEMORY, 4096
        .set    ROUNDS, 200
        .set    SCRATCH, 128

        .text
        .globl  _start

| D7 = the check running, A2 = scratch memory on the stack.
_start:
        movem.l %d1-%d7/%a2-%a6,-(%sp)
        lea     -SCRATCH(%sp),%sp
        move.l  %sp,%a2
        suba.l  %a3,%a3

        moveq   #21,%d7                 | AttnFlags
        move.l  EXECBASE.w,%a6
        move.w  ATTNFLAGS(%a6),%d0
        and.w   #AFF_ALL_040,%d0
        cmp.w   #AFF_ALL_040,%d0
        bne     failed

        moveq   #22,%d7                 | the translation control register
        lea     read_tc(%pc),%a5
        moveq   #-1,%d0
        jsr     LVO_SUPERVISOR(%a6)
        tst.l   %d0
        bne     failed

        moveq   #23,%d7                 | a line of 16 bytes
        move.l  %a2,%d0
        add.l   #15,%d0
        and.w   #0xFFF0,%d0
        move.l  %d0,%a0
        lea     16(%a0),%a1
        move.l  #0x01020304,(%a0)
        move.l  #0x0D0E0F10,12(%a0)
        clr.l   (%a1)
        clr.l   12(%a1)
        move.l  %a1,%a4
        move16  (%a0)+,(%a1)+
        cmp.l   #0x01020304,(%a4)
        bne     failed
        cmp.l   #0x0D0E0F10,12(%a4)
        bne     failed

        moveq   #24,%d7                 | the root of 2, to the last bit
        fmove.w #2,%fp0
        fsqrt.x %fp0
        fmove.x %fp0,(%a2)
        cmp.l   #0x3FFF0000,(%a2)
        bne     failed
        cmp.l   #0xB504F333,4(%a2)
        bne     failed
        cmp.l   #0xF9DE6484,8(%a2)
        bne     failed

        moveq   #25,%d7                 | the sine of 1
        fsin.w  #1,%fp1
        fmove.x %fp1,(%a2)
        cmp.l   #0x3FFE0000,(%a2)
        bne     failed
        cmp.l   #0xD76AA478,4(%a2)
        bne     failed
        cmp.l   #0x48677021,8(%a2)
        bne     failed

        moveq   #26,%d7                 | packed decimal, out and in
        fmove.l #12345678,%fp0
        fmove.p %fp0,(%a2){#5}
        cmp.l   #0x00070001,(%a2)
        bne     failed
        cmp.l   #0x23460000,4(%a2)
        bne     failed
        fmove.p (%a2),%fp0
        fmove.l %fp0,%d0
        cmp.l   #12346000,%d0
        bne     failed

        moveq   #27,%d7                 | conditions, and one with a NaN
        fmove.w #1,%fp0
        fcmp.w  #2,%fp0
        fbge    failed
        fsne    %d0
        tst.b   %d0
        beq     failed
        fmove.s #0x7FC00000,%fp0
        ftst.x  %fp0
        fbor    failed

| Two tasks hand each other the processor, each with numbers and a rounding
| mode of its own.
        moveq   #28,%d7
        move.l  #MEMORY,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     LVO_ALLOCMEM(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a3
        suba.l  %a1,%a1
        jsr     LVO_FINDTASK(%a6)
        move.l  %d0,%a4
        move.l  %d0,PARENT(%a3)
        move.b  #NT_TASK,LN_TYPE(%a3)
        lea     CHILD_STACK(%a3),%a0
        move.l  %a0,TC_SPLOWER(%a3)
        lea     MEMORY(%a3),%a0
        move.l  %a0,TC_SPUPPER(%a3)
        move.l  %a3,-(%a0)              | which the task finds at 4(SP)
        move.l  %a0,TC_SPREG(%a3)
        fmove.w #100,%fp2
        fmove.l #0x10,%fpcr
        movem.l %a2-%a3,-(%sp)
        move.l  %a3,%a1
        lea     other_task(%pc),%a2
        suba.l  %a3,%a3
        jsr     LVO_ADDTASK(%a6)
        movem.l (%sp)+,%a2-%a3
        move.w  #ROUNDS-1,%d6
1:      moveq   #SIGF_SINGLE,%d0
        jsr     LVO_WAIT(%a6)
        fadd.w  #1,%fp2
        move.l  %a3,%a1
        moveq   #SIGF_SINGLE,%d0
        jsr     LVO_SIGNAL(%a6)
        dbra    %d6,1b
        moveq   #SIGF_SINGLE,%d0        | the other task ends
        jsr     LVO_WAIT(%a6)
        fmove.l %fpcr,%d0
        cmp.l   #0x10,%d0
        bne     failed
        fcmp.w  #100+ROUNDS,%fp2
        fbne    failed
        tst.l   WRONG(%a3)
        bne     failed

| A division by zero with its exception on, taken by the task's handler
| before the next floating-point instruction.
        moveq   #29,%d7
        move.l  TC_TRAPCODE(%a4),%d5
        lea     trap(%pc),%a0
        move.l  %a0,TC_TRAPCODE(%a4)
        jsr     LVO_CACHECLEARU(%a6)
        moveq   #0,%d6
        fmove.l #0x400,%fpcr
        fmove.w #7,%fp0
        fdiv.w  #0,%fp0
        fmove.l %fp0,%d4
        fmove.l #0,%fpcr
        move.l  %d5,TC_TRAPCODE(%a4)
        cmp.l   #50,%d6
        bne     failed
        cmp.l   #7,%d4                  | the number the division left alone
        bne     failed

passed:
        moveq   #0,%d7

failed:
        move.l  %a3,%d0
        beq     2f
        move.l  %a3,%a1
        move.l  #MEMORY,%d0
        jsr     LVO_FREEMEM(%a6)
2:      move.l  %d7,%d0
        lea     SCRATCH(%sp),%sp
        movem.l (%sp)+,%d1-%d7/%a2-%a6
        rts

| The other task: another number, rounded another way.
other_task:
        move.l  4(%sp),%a3
        move.l  EXECBASE.w,%a6
        move.l  PARENT(%a3),%a4
        fmove.w #3,%fp2
        fmove.l #0x20,%fpcr
        move.w  #ROUNDS-1,%d6
1:      fadd.w  #2,%fp2
        move.l  %a4,%a1
        moveq   #SIGF_SINGLE,%d0
        jsr     LVO_SIGNAL(%a6)
        moveq   #SIGF_SINGLE,%d0
        jsr     LVO_WAIT(%a6)
        dbra    %d6,1b
        fmove.l %fpcr,%d0
        cmp.l   #0x20,%d0
        bne     2f
        fcmp.w  #3+2*ROUNDS,%fp2
        fbeq    3f
2:      addq.l  #1,WRONG(%a3)
3:      jsr     LVO_FORBID(%a6)         | until it is gone
        move.l  %a4,%a1
        moveq   #SIGF_SINGLE,%d0
        jsr     LVO_SIGNAL(%a6)
        rts

read_tc:
        movec   %tc,%d0
        rte

| The number of the vector lies above the exception's frame. FSAVE takes the
| exception out of the unit, and what it stores is thrown away.
trap:
        move.l  (%sp)+,%d6
        fsave   -(%sp)
        lea     52(%sp),%sp
        rte
