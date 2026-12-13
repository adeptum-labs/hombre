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

| Takes CIA-A's timer A through ciaa.resource, as games that take the
| machine over do for their music, lets it run half a second at 100 Hz and
| says whether its handler ran, then gives the timer back.
|
| With an argument starting with c it then goes on as a game that has
| crashed: it closes the active window, turns the interrupts off with
| INTENA and runs MOVE16, an instruction the 68000 and 68020 do not have.

        .set    OpenResource, -498
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    Delay, -198
        .set    Write, -48
        .set    Output, -60
        .set    CloseWindow, -72
        .set    AddICRVector, -6
        .set    RemICRVector, -12

        .set    ib_ActiveWindow, 52
        .set    CIAA, 0xBFE001
        .set    ciatalo, 0x400
        .set    ciatahi, 0x500
        .set    ciacra, 0xE00
        .set    INTENA, 0xDFF09A
        .set    TICKS, 7093
        .set    ICRB_TA, 0

        .set    RETURN_WARN, 5
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d4/%a2-%a3/%a5-%a6,-(%sp)
        move.b  (%a0),%d4
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     fail
        movea.l %d0,%a5
        lea     ciaaname(%pc),%a1
        jsr     OpenResource(%a6)
        lea     noresource(%pc),%a0
        moveq   #noresource_end-noresource,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a3
        movea.l %a3,%a6
        moveq   #ICRB_TA,%d0
        lea     interrupt(%pc),%a1
        jsr     AddICRVector(%a6)
        lea     taken(%pc),%a0
        moveq   #taken_end-taken,%d3
        tst.l   %d0
        bne     say_fail
        lea     CIAA,%a2
        move.b  #TICKS&0xFF,ciatalo(%a2)
        move.b  #TICKS>>8,ciatahi(%a2)
        move.b  #0x11,ciacra(%a2)
        movea.l %a5,%a6
        moveq   #25,%d1
        jsr     Delay(%a6)
        clr.b   ciacra(%a2)
        movea.l %a3,%a6
        moveq   #ICRB_TA,%d0
        lea     interrupt(%pc),%a1
        jsr     RemICRVector(%a6)
        lea     none(%pc),%a0
        moveq   #none_end-none,%d3
        move.l  count(%pc),%d0
        cmpi.l  #10,%d0
        blo.s   say_fail
        lea     ran(%pc),%a0
        moveq   #ran_end-ran,%d3
        bsr.s   say
        cmpi.b  #'c',%d4
        beq.s   crash
        moveq   #0,%d0
        bra.s   done

say_fail:
        bsr.s   say
fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d4/%a2-%a3/%a5-%a6
        rts

| Writes d3 bytes at a0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| The crashed game: no window, no interrupts, an instruction of the 68040
| and 68060.
crash:  lea     crashing(%pc),%a0
        moveq   #crashing_end-crashing,%d3
        bsr.s   say
        movea.l 4.w,%a6
        lea     intuitionname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq.s   nowindow
        movea.l %d0,%a6
        movea.l ib_ActiveWindow(%a6),%a0
        cmpa.w  #0,%a0
        beq.s   nowindow
        jsr     CloseWindow(%a6)
nowindow:
        move.w  #0x4000,INTENA
        lea     interrupt(%pc),%a0
        movea.l %a0,%a1
        .word   0xF620, 0x9000          | MOVE16 (A0)+,(A1)+
        moveq   #RETURN_WARN,%d0
        bra.s   done

| The timer's handler: A1 is is_Data, the count.
handler:
        addq.l  #1,(%a1)
        moveq   #0,%d0
        rts

        .even
count:          .long   0
interrupt:      .long   0, 0
                .byte   2, 0
                .long   ciatestname
                .long   count
                .long   handler

dosname:        .asciz  "dos.library"
intuitionname:  .asciz  "intuition.library"
ciaaname:       .asciz  "ciaa.resource"
ciatestname:    .asciz  "ciatest"
noresource:     .ascii  "ciatest: no ciaa.resource\n"
noresource_end:
taken:          .ascii  "ciatest: timer A is taken\n"
taken_end:
none:           .ascii  "ciatest: timer A ran no handler\n"
none_end:
ran:            .ascii  "ciatest: timer A ran its handler\n"
ran_end:
crashing:       .ascii  "ciatest: crashing\n"
crashing_end:
        .even
