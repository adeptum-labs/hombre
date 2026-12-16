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

| wbtask: starts the Workbench the way Kickstart 1.x LoadWB does. Without
| an argument it starts workbench.task through its 1.3 entry, posts the
| startup message with a null path, waits for the reply and checks that
| the Workbench task exists. An argument starting with 'o' starts it
| through the 1.2 entry and returns at once. Returns 0 on success and 20
| on failure.

        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    FindResident, -96
        .set    FindTask, -294
        .set    PutMsg, -366
        .set    WaitPort, -384
        .set    GetMsg, -372
        .set    CreateProc, -138
        .set    pr_MsgPort, 92
        .set    mn_ReplyPort, 14
        .set    SEGLIST_12, 26
        .set    SEGLIST_13, 42
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = the workbench.task tag, D5 = this Process,
| D6 = 1 for the 1.2 way, D7 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        cmpi.b  #'o',(%a0)
        bne.s   1f
        moveq   #1,%d6
1:      moveq   #RETURN_FAIL,%d7
        suba.l  %a5,%a5
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done

        movea.l 4.w,%a6
        lea     taskname(%pc),%a1
        jsr     FindResident(%a6)
        tst.l   %d0
        beq     close
        movea.l %d0,%a4
        tst.l   %d6
        bne     old

| 1.3: CreateProc("workbench.task", 1, (tag + 42) >> 2, 5000).
        movea.l %a5,%a6
        lea     taskname(%pc),%a0
        move.l  %a0,%d1
        moveq   #1,%d2
        move.l  %a4,%d3
        addi.l  #SEGLIST_13,%d3
        lsr.l   #2,%d3
        move.l  #5000,%d4
        jsr     CreateProc(%a6)
        tst.l   %d0
        beq     close
        movea.l %d0,%a2

| The message: a 20-byte Message, a null path BPTR and a null debug long.
        movea.l 4.w,%a6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        tst.l   %d0
        beq     close
        move.l  %d0,%d5
        moveq   #0,%d0
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %d0,-(%sp)
        movea.l %sp,%a3
        movea.l %d5,%a0
        lea     pr_MsgPort(%a0),%a0
        move.l  %a0,mn_ReplyPort(%a3)
        movea.l %a2,%a0
        movea.l %a3,%a1
        jsr     PutMsg(%a6)
| Wait for the reply on this process's own port.
        movea.l %d5,%a0
        lea     pr_MsgPort(%a0),%a0
        jsr     WaitPort(%a6)
        movea.l %d5,%a0
        lea     pr_MsgPort(%a0),%a0
        jsr     GetMsg(%a6)
        lea     28(%sp),%sp
        tst.l   %d0
        beq     close
        lea     wbname(%pc),%a1
        jsr     FindTask(%a6)
        tst.l   %d0
        beq     close
        moveq   #0,%d7
        bra     close

| 1.2: CreateProc("workbench.task", 1, (tag + 26) >> 2, 5000) and return.
old:    movea.l %a5,%a6
        lea     taskname(%pc),%a0
        move.l  %a0,%d1
        moveq   #1,%d2
        move.l  %a4,%d3
        addi.l  #SEGLIST_12,%d3
        lsr.l   #2,%d3
        move.l  #5000,%d4
        jsr     CreateProc(%a6)
        tst.l   %d0
        beq     close
        moveq   #0,%d7

close:
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d7,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

dosname:  .asciz "dos.library"
taskname: .asciz "workbench.task"
wbname:   .asciz "Workbench"
        .even
