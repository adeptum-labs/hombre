|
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

| Shows that many commands run at the same time. It starts COMMANDS copies of
| itself with the argument w through SystemTagList, each a command of its own,
| waits until all of them are running, and then lets them end. They meet
| through the public port manytest, which the first one adds: each counts
| itself in when it has found it, waits for the word to end and counts itself
| out.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    Forbid, -132
        .set    Permit, -138
        .set    AddPort, -354
        .set    RemPort, -360
        .set    FindPort, -390
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198
        .set    SystemTagList, -606

        .set    SYS_Asynch, 0x80000023

        .set    LN_TYPE, 8
        .set    LN_NAME, 10
        .set    mp_Flags, 14
        .set    NT_MSGPORT, 4
        .set    PA_IGNORE, 2
        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    RETURN_FAIL, 20

| The block all see: the port, then the counts.
        .set    ARRIVED, 64
        .set    GO, 68
        .set    LEFT, 72
        .set    NAME, 76
        .set    BLOCK_BYTES, 88

        .set    COMMANDS, 48
        .set    WAITS, 750              | the most waits of two ticks
        .set    PATIENCE, 3000          | those of a command for the word

        .text
        .globl  _start

| A5 = dos.library, A2 = the block, D6 = the argument, D7 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        move.b  (%a0),%d6
        moveq   #RETURN_FAIL,%d7
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done
        cmpi.b  #'w',%d6
        beq     waiter

| Adds the port and starts the commands.
        move.l  #BLOCK_BYTES,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     close_dos
        move.l  #0x6d616e79,NAME(%a2)   | "many"
        move.l  #0x74657374,NAME+4(%a2) | "test"
        move.b  #NT_MSGPORT,LN_TYPE(%a2)
        move.b  #PA_IGNORE,mp_Flags(%a2)
        lea     NAME(%a2),%a0
        move.l  %a0,LN_NAME(%a2)
        movea.l %a2,%a1
        jsr     AddPort(%a6)
        moveq   #COMMANDS-1,%d4
1:      movea.l %a5,%a6
        lea     command(%pc),%a0
        move.l  %a0,%d1
        lea     tags(%pc),%a0
        move.l  %a0,%d2
        jsr     SystemTagList(%a6)
        lea     msg_refused(%pc),%a0
        tst.l   %d0
        bne.s   4f
        dbra    %d4,1b
        move.w  #WAITS,%d5
2:      cmpi.l  #COMMANDS,ARRIVED(%a2)
        beq.s   3f
        bsr     wait_a_moment
        dbra    %d5,2b
        lea     msg_missing(%pc),%a0
        bra.s   4f
3:      moveq   #0,%d7
        lea     msg_running(%pc),%a0
4:      bsr     print

| Lets them end, and waits until each of those that came has.
        move.l  #1,GO(%a2)
        move.w  #WAITS,%d5
5:      move.l  LEFT(%a2),%d0
        cmp.l   ARRIVED(%a2),%d0
        beq.s   6f
        bsr     wait_a_moment
        dbra    %d5,5b
        | A command may still use the block: it stays allocated.
        moveq   #RETURN_FAIL,%d7
        lea     msg_stayed(%pc),%a0
        bsr     print
        bra     close_dos
6:      lea     msg_ended(%pc),%a0
        tst.l   %d7
        bne.s   7f
        bsr     print
7:      movea.l 4.w,%a6
        movea.l %a2,%a1
        jsr     RemPort(%a6)
        movea.l %a2,%a1
        move.l  #BLOCK_BYTES,%d0
        jsr     FreeMem(%a6)
        bra     close_dos

| One of the commands: counts itself in, waits for the word and counts itself
| out.
waiter:
        movea.l 4.w,%a6
        jsr     Forbid(%a6)
        lea     portname(%pc),%a1
        jsr     FindPort(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.s   1f
        addq.l  #1,ARRIVED(%a2)
1:      jsr     Permit(%a6)
        move.l  %a2,%d0
        beq.s   close_dos
        move.w  #PATIENCE,%d5
2:      tst.l   GO(%a2)
        bne.s   3f
        bsr     wait_a_moment
        dbra    %d5,2b
3:      moveq   #0,%d7
        movea.l 4.w,%a6
        jsr     Forbid(%a6)
        addq.l  #1,LEFT(%a2)
        jsr     Permit(%a6)

close_dos:
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d7,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Delay(2).
wait_a_moment:
        movem.l %d1/%a6,-(%sp)
        movea.l %a5,%a6
        moveq   #2,%d1
        jsr     Delay(%a6)
        movem.l (%sp)+,%d1/%a6
        rts

| Prints NUL-terminated string at A0 through dos Write(Output()).
print:
        movem.l %d2-%d3/%a2/%a6,-(%sp)
        movea.l %a0,%a2
        moveq   #0,%d3
1:      tst.b   (%a0)+
        beq.s   2f
        addq.l  #1,%d3
        bra.s   1b
2:      movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        move.l  %a2,%d2
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a2/%a6
        rts

        .even
tags:   .long   SYS_Asynch, 1, 0, 0

dosname:        .asciz  "dos.library"
portname:       .asciz  "manytest"
command:        .asciz  "C:manytest w"
msg_running:    .asciz  "manytest: 48 commands run at once\n"
msg_ended:      .asciz  "manytest: all of them ended\n"
msg_refused:    .asciz  "manytest: a command did not start\n"
msg_missing:    .asciz  "manytest: not every command came to run\n"
msg_stayed:     .asciz  "manytest: not every command ended\n"
        .even
