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

| Splits the display as games do that change the colours from a handler of
| the copper interrupt, which they take with SetIntVector, and from a
| vertical blank server: its copper list asks for the copper interrupt at
| line 0x80. Each handler reads the beam as it starts, for a second from
| two frames after the list starts. Then the program puts the display and
| the interrupts back and says whether every handler found the beam where
| its request came, the copper's at line 0x80 and the vertical blank's at
| line 0, as on an Amiga, where the processor takes the interrupt at once.
|
| Returns 20 when one did not, or ran too seldom to tell.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AddIntServer, -168
        .set    RemIntServer, -174
        .set    SetIntVector, -162
        .set    OpenLibrary, -552
        .set    Delay, -198
        .set    Write, -48
        .set    Output, -60
        .set    LoadView, -222
        .set    WaitTOF, -270

        .set    gb_ActiView, 34
        .set    gb_copinit, 38

        .set    MEMF_CHIP, 2
        .set    MEMF_CLEAR, 0x10000
        .set    CUSTOM, 0xDFF000
        .set    VHPOSR, 0x006
        .set    COP1LC, 0x080
        .set    COPJMP1, 0x088
        .set    DMACON, 0x096
        .set    INTENA, 0x09A
        .set    INTREQ, 0x09C
        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_COPPER, 0x0080
        .set    INTF_SETCLR, 0x8000
        .set    INTF_COPER, 0x0010
        .set    INTB_COPER, 4
        .set    INTB_VERTB, 5

        .set    REQUEST_LINE, 0x80
        .set    LIST_BYTES, 12
        .set    SETTLE_TICKS, 2
        .set    TICKS, 50
        .set    ENOUGH, 10
| A handler's notes: how often it ran, how often it found the beam on
| another line than its request's, and the last such line.
        .set    n_count, 0
        .set    n_off, 4
        .set    n_line, 8

        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A6 = ExecBase, A5 = DOSBase, A4 = GfxBase, A3 = the copper list, A2 = the
| custom chips, D5 = the Interrupt SetIntVector replaced, D7 = the View
| shown before, D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     fail
        movea.l %d0,%a5
        lea     gfxname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        lea     nogfx(%pc),%a0
        moveq   #nogfx_end-nogfx,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a4
        moveq   #LIST_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        lea     nochip(%pc),%a0
        moveq   #nochip_end-nochip,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a3
        | WAIT for the line, MOVE the copper's request to INTREQ, the end.
        move.l  #(REQUEST_LINE<<24)+0x01FFFE,(%a3)
        move.l  #(INTREQ<<16)+INTF_SETCLR+INTF_COPER,4(%a3)
        move.l  #0xFFFFFFFE,8(%a3)

        moveq   #INTB_COPER,%d0
        lea     coper_interrupt(%pc),%a1
        jsr     SetIntVector(%a6)
        move.l  %d0,%d5
        moveq   #INTB_VERTB,%d0
        lea     vertb_interrupt(%pc),%a1
        jsr     AddIntServer(%a6)

        move.l  gb_ActiView(%a4),%d7
        movea.l %a4,%a6
        suba.l  %a1,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        | The interrupt is on before the list that asks for it runs.
        lea     CUSTOM,%a2
        move.w  #INTF_COPER,INTREQ(%a2)
        move.w  #INTF_SETCLR+INTF_COPER,INTENA(%a2)
        move.l  %a3,COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_COPPER,DMACON(%a2)
        movea.l %a5,%a6
        moveq   #SETTLE_TICKS,%d1
        jsr     Delay(%a6)
        st      measuring
        moveq   #TICKS,%d1
        jsr     Delay(%a6)
        sf      measuring

        move.w  #INTF_COPER,INTENA(%a2)
        move.l  gb_copinit(%a4),COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        movea.l %a4,%a6
        movea.l %d7,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        moveq   #INTB_VERTB,%d0
        lea     vertb_interrupt(%pc),%a1
        jsr     RemIntServer(%a6)
        moveq   #INTB_COPER,%d0
        movea.l %d5,%a1
        jsr     SetIntVector(%a6)
        movea.l %a3,%a1
        moveq   #LIST_BYTES,%d0
        jsr     FreeMem(%a6)

        lea     coper_notes(%pc),%a3
        lea     coper_name(%pc),%a0
        moveq   #coper_name_end-coper_name,%d3
        bsr     report
        move.l  %d0,%d6
        lea     vertb_notes(%pc),%a3
        lea     vertb_name(%pc),%a0
        moveq   #vertb_name_end-vertb_name,%d3
        bsr     report
        or.l    %d6,%d0
        bra     done

say_fail:
        bsr     say
fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Says, after the D3 bytes at A0, what the notes at A3 tell: D0 is 0 when
| the handler ran often enough and found the beam on its request's line
| every time, RETURN_FAIL otherwise.
report:
        bsr     say
        cmpi.l  #ENOUGH,n_count(%a3)
        bhs.s   1f
        lea     seldom(%pc),%a0
        moveq   #seldom_end-seldom,%d3
        bsr     say
        moveq   #RETURN_FAIL,%d0
        rts
1:      tst.l   n_off(%a3)
        bne.s   2f
        lea     ontime(%pc),%a0
        moveq   #ontime_end-ontime,%d3
        bsr     say
        moveq   #0,%d0
        rts
2:      move.w  n_line(%a3),%d0
        lea     late_digits(%pc),%a0
        moveq   #1,%d1
3:      move.w  %d0,%d2
        andi.w  #15,%d2
        cmpi.w  #10,%d2
        blo.s   4f
        addi.w  #'A'-'0'-10,%d2
4:      addi.w  #'0',%d2
        move.b  %d2,(%a0,%d1.w)
        lsr.w   #4,%d0
        dbra    %d1,3b
        lea     late(%pc),%a0
        moveq   #late_end-late,%d3
        bsr     say
        moveq   #RETURN_FAIL,%d0
        rts

| Writes D3 bytes at A0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| The copper interrupt's handler: A0 the chips, A1 its notes. It reads the
| beam first, as it starts, and clears the request.
coper:
        move.w  VHPOSR(%a0),%d0
        move.w  #INTF_COPER,INTREQ(%a0)
        move.w  #REQUEST_LINE,%d1
        bra.s   note

| The vertical blank server: A0 the chips, A1 its notes. It ends with Z
| set, for the chain to go on.
vertb:
        move.w  VHPOSR(%a0),%d0
        moveq   #0,%d1
        bsr.s   note
        moveq   #0,%d0
        rts

| Notes at A1 a run that found the beam's line in D0's high byte, where the
| request came on line D1, while the program measures.
note:
        lea     measuring(%pc),%a0
        tst.b   (%a0)
        beq.s   1f
        lsr.w   #8,%d0
        addq.l  #1,n_count(%a1)
        cmp.w   %d1,%d0
        beq.s   1f
        addq.l  #1,n_off(%a1)
        move.w  %d0,n_line(%a1)
1:      rts

        .even
measuring:      .byte   0
        .even
coper_notes:    .long   0, 0
                .word   0
vertb_notes:    .long   0, 0
                .word   0
coper_interrupt:
                .long   0, 0
                .byte   2, 0
                .long   beamtestname
                .long   coper_notes
                .long   coper
vertb_interrupt:
                .long   0, 0
                .byte   2, 0
                .long   beamtestname
                .long   vertb_notes
                .long   vertb

dosname:        .asciz  "dos.library"
gfxname:        .asciz  "graphics.library"
beamtestname:   .asciz  "beamtest"
nogfx:          .ascii  "beamtest: no graphics.library\n"
nogfx_end:
nochip:         .ascii  "beamtest: no chip memory\n"
nochip_end:
coper_name:     .ascii  "beamtest: the copper interrupt "
coper_name_end:
vertb_name:     .ascii  "beamtest: the vertical blank "
vertb_name_end:
seldom:         .ascii  "ran too seldom\n"
seldom_end:
ontime:         .ascii  "came at its line\n"
ontime_end:
late:           .ascii  "came late, at line $"
late_digits:    .ascii  "00\n"
late_end:
        .even
