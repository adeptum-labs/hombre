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


| bcpltest: a BCPL command made by hand, with the startup every BCPL
| command of AmigaDOS 1.x begins with in its first hunk.
|
|     bcpltest NAME/A,FAIL/S
|
| Prints "bcpltest: hello <name>, 42" and returns 0, or 10 with FAIL.

        .set    G1_START, 4
        .set    G2_STOP, 8
        .set    G28_GLOBIN, 112
        .set    G29_GETVEC, 116
        .set    G30_FREEVEC, 120
        .set    G73_WRITES, 292
        .set    G74_WRITEF, 296
        .set    G78_RDARGS, 312
        .set    G89_SEGARRAY, 356
        .set    G134_FINDCLI, 536
        .set    LOWEST_MAX, 149
        .set    NEGATIVE, 50
        .set    FAILED, 20
        .set    FRAME, 16

| The startup. In: A2 the system global vector, A5 and A6 the call and
| return routines, 4(SP) the stack size in bytes. Values that live across
| a BCPL call stay in D5 to D7, which BCPL code leaves alone.
        .text
        .globl  _start
_start:
        lea     4(%sp),%a0              | the BCPL stack grows up from the
        move.l  (%a0)+,%d0              | lower end of the stack
        suba.l  %d0,%a0
        movea.l %a0,%a1
        move.l  G28_GLOBIN(%a2),(%a1)   | 0(A1): globin of the system vector
        movea.l G89_SEGARRAY(%a2),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        move.l  %d1,%d6                 | D6 = the segment array (BPTR)
        lea     _start(%pc),%a0
        move.l  -4(%a0),%d5             | D5 = the BCPL hunk (BPTR)
        move.l  #LOWEST_MAX,%d7         | D7 = the highest global
        move.l  %d5,%d0
1:      lsl.l   #2,%d0
        beq.s   2f
        movea.l %d0,%a0
        move.l  4(%a0),%d1              | the section's length in longs
        lsl.l   #2,%d1
        move.l  0(%a0,%d1.l),%d1        | its last long: its highest global
        cmp.l   %d7,%d1
        ble.s   3f
        move.l  %d1,%d7
3:      move.l  (%a0),%d0
        bra.s   1b
2:      move.l  %d7,%d1
        add.l   #NEGATIVE,%d1
        movea.l G29_GETVEC(%a2),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        tst.l   %d1
        beq     failed
        add.l   #NEGATIVE,%d1
        lsl.l   #2,%d1
        movea.l %d1,%a2                 | A2 = the command's own vector
        movea.l %a2,%a0
        move.l  %d7,(%a0)+              | G0: its size
        move.l  %d7,%d0
        subq.l  #1,%d0
4:      clr.l   (%a0)+
        dbf     %d0,4b
        lsl.l   #2,%d6
        movea.l %d6,%a0
        move.l  (%a0),%d7               | D7 = the array's entries
5:      tst.l   %d7
        beq.s   6f
        addq.l  #4,%d6
        movea.l %d6,%a0
        move.l  (%a0),%d1
        movea.l (%a1),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        tst.l   %d1
        beq     unwind
        subq.l  #1,%d7
        bra.s   5b
6:      move.l  %d5,%d1                 | then the command's own globals
        movea.l (%a1),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        tst.l   %d1
        beq     unwind
        movea.l G134_FINDCLI(%a2),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        move.l  %d1,%d6                 | D6 = the CLI (BPTR), or 0
        beq.s   8f
        lsl.l   #2,%d1
        movea.l %d1,%a0
        lea     G134_FINDCLI(%a2),%a3   | G134 to G149: the CLI's fields
        moveq   #15,%d0
7:      move.l  (%a0)+,(%a3)+
        dbf     %d0,7b
8:      lea     stop(%pc),%a0
        move.l  %a0,G2_STOP(%a2)
        suba.l  %a0,%a0                 | BCPL code indexes from A0 = 0
        movea.l G1_START(%a2),%a4
        moveq   #FRAME,%d0
        moveq   #0,%d1
        jsr     (%a5)
        moveq   #0,%d1
stopped:
        move.l  %d1,%d7                 | the return code
        tst.l   %d6
        beq.s   10f
        move.l  %d6,%d1
        lsl.l   #2,%d1
        movea.l %d1,%a0
        lea     G134_FINDCLI(%a2),%a3
        moveq   #15,%d0
9:      move.l  (%a3)+,(%a0)+
        dbf     %d0,9b
10:     bsr.s   release
        move.l  %d7,%d0
        rts
unwind: bsr.s   release
failed: moveq   #FAILED,%d0
        rts
| stop(code): BCPL code keeps SP as start found it, so the RTS above
| returns to AmigaDOS.
stop:   bra.s   stopped

release:
        move.l  %a2,%d1
        lsr.l   #2,%d1
        sub.l   #NEGATIVE,%d1
        movea.l G30_FREEVEC(%a2),%a4
        moveq   #FRAME,%d0
        jsr     (%a5)
        rts

| The BCPL section: its length in longs, the code, the strings, and the
| table globin reads from its end.
        .data
bcpl:   .long   (bcpl_end - bcpl) / 4

| start(): frame 0..15 its arguments, 16..99 v (upb 20), 100 v as BPTR;
| a call's frame offset is 116, past the linkage at 104..115.
start:  move.l  %a1,%d2
        add.l   #16,%d2
        lsr.l   #2,%d2
        move.l  %d2,100(%a1)
        lea     template(%pc),%a3
        move.l  %a3,%d1
        lsr.l   #2,%d1
        moveq   #20,%d3
        movea.l G78_RDARGS(%a2),%a4
        moveq   #116,%d0
        jsr     (%a5)
        tst.l   %d1
        bne.s   1f
        lea     badargs(%pc),%a3
        move.l  %a3,%d1
        lsr.l   #2,%d1
        movea.l G73_WRITES(%a2),%a4
        moveq   #116,%d0
        jsr     (%a5)
        moveq   #FAILED,%d1
        movea.l G2_STOP(%a2),%a4
        moveq   #116,%d0
        jsr     (%a5)
1:      moveq   #6,%d1
        moveq   #7,%d2
        jsr     16(%a5)                 | D1 = 6 * 7
        move.l  %d1,%d3
        move.l  100(%a1),%d2
        lsl.l   #2,%d2
        move.l  0(%a0,%d2.l),%d2        | v!0: the name
        lea     hello(%pc),%a3
        move.l  %a3,%d1
        lsr.l   #2,%d1
        movea.l G74_WRITEF(%a2),%a4
        moveq   #116,%d0
        jsr     (%a5)
        moveq   #0,%d1
        move.l  100(%a1),%d2
        lsl.l   #2,%d2
        tst.l   4(%a0,%d2.l)            | v!1: FAIL
        beq.s   2f
        moveq   #10,%d1
2:      movea.l G2_STOP(%a2),%a4
        moveq   #116,%d0
        jsr     (%a5)
        jmp     (%a6)

        .balign 4
template:
        .byte   13
        .ascii  "NAME/A,FAIL/S"
        .balign 4
hello:  .byte   hello_end - hello - 1
        .ascii  "bcpltest: hello %S, %N\n"
hello_end:
        .balign 4
badargs:
        .byte   badargs_end - badargs - 1
        .ascii  "bcpltest: bad arguments\n"
badargs_end:
        .balign 4
        .long   0
        .long   1, start - bcpl         | G1 = start
        .long   1                       | the highest global it sets
bcpl_end:
