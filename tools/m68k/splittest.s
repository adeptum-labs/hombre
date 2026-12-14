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

| Splits the display in colour as games do from a handler of the copper
| interrupt, which they take with SetIntVector: its copper list shows a
| bitplane of ones, and at each of five lines down the display it shows
| the line before in green and asks for the copper interrupt on a blue
| line. The handler waits for the beam to reach the next line and turns
| the display red from there, up to the next green line. On an Amiga each
| line of a request stays blue, as tall as the green one above it, as the
| beam has passed it when the handler changes the colour. The program
| shows this for three seconds, then puts the display and the interrupt
| back.
|
| Returns 20 when it cannot run.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    SetIntVector, -162
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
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
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DDFSTRT, 0x092
        .set    DDFSTOP, 0x094
        .set    DMACON, 0x096
        .set    INTENA, 0x09A
        .set    INTREQ, 0x09C
        .set    BPL1PTH, 0x0E0
        .set    BPL1PTL, 0x0E2
        .set    BPLCON0, 0x100
        .set    BPL1MOD, 0x108
        .set    COLOR00, 0x180
        .set    COLOR01, 0x182
        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_RASTER, 0x0100
        .set    DMAF_COPPER, 0x0080
        .set    INTF_SETCLR, 0x8000
        .set    INTF_COPER, 0x0010
        .set    INTB_COPER, 4

        .set    BLUE, 0x00F
        .set    GREEN, 0x0F0
        .set    RED, 0xF00
| The copper list, then the bitplane's one row, which every line shows.
        .set    LIST_BYTES, 4*(10+5*5+1)
        .set    ROW_BYTES, 40
        .set    CHIP_BYTES, LIST_BYTES+ROW_BYTES
        .set    TICKS, 150

        .set    RETURN_FAIL, 20

| A split at line: green on the line before, blue and the copper's request
| on the line itself.
        .macro  split line
        .word   (((\line)-1)<<8)+0x01, 0xFFFE
        .word   COLOR01, GREEN
        .word   ((\line)<<8)+0x01, 0xFFFE
        .word   COLOR01, BLUE
        .word   INTREQ, INTF_SETCLR+INTF_COPER
        .endm

        .text
        .globl  _start

| A6 = ExecBase, A5 = DOSBase, A4 = GfxBase, A3 = the copper list and the
| row, A2 = the custom chips, D5 = the Interrupt SetIntVector replaced, D7
| = the View shown before.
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
        move.l  #CHIP_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        lea     nochip(%pc),%a0
        moveq   #nochip_end-nochip,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a3
        lea     list(%pc),%a0
        movea.l %a3,%a1
        moveq   #LIST_BYTES/4-1,%d0
1:      move.l  (%a0)+,(%a1)+
        dbra    %d0,1b
        moveq   #ROW_BYTES/4-1,%d0
2:      move.l  #0xFFFFFFFF,(%a1)+
        dbra    %d0,2b
        lea     LIST_BYTES(%a3),%a0
        move.l  %a0,%d0
        move.w  %d0,list_plane_low-list(%a3)
        swap    %d0
        move.w  %d0,list_plane_high-list(%a3)

        moveq   #INTB_COPER,%d0
        lea     coper_interrupt(%pc),%a1
        jsr     SetIntVector(%a6)
        move.l  %d0,%d5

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
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_RASTER+DMAF_COPPER,DMACON(%a2)
        lea     shown(%pc),%a0
        moveq   #shown_end-shown,%d3
        bsr     say
        move.l  #TICKS,%d1
        jsr     Delay(%a6)

        move.w  #INTF_COPER,INTENA(%a2)
        move.l  gb_copinit(%a4),COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        movea.l %a4,%a6
        movea.l %d7,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        moveq   #INTB_COPER,%d0
        movea.l %d5,%a1
        jsr     SetIntVector(%a6)
        movea.l %a3,%a1
        move.l  #CHIP_BYTES,%d0
        jsr     FreeMem(%a6)
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        moveq   #0,%d0
        bra     done

say_fail:
        bsr     say
fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Writes D3 bytes at A0 to the output; leaves A6 DOSBase.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| The copper interrupt's handler: A0 the chips. It clears the request,
| waits for the line after the one the beam is on as it starts and turns
| the display red from there.
coper:
        move.w  #INTF_COPER,INTREQ(%a0)
        move.w  VHPOSR(%a0),%d0
        andi.w  #0xFF00,%d0
        addi.w  #0x0100,%d0
1:      cmp.w   VHPOSR(%a0),%d0
        bhi.s   1b
        move.w  #RED,COLOR01(%a0)
        moveq   #0,%d0
        rts

| The copper list: a bitplane of ones in blue, its row read again on every
| line, the splits, the end.
        .even
list:           .word   BPLCON0, 0x1200
                .word   DIWSTRT, 0x2C81
                .word   DIWSTOP, 0x2CC1
                .word   DDFSTRT, 0x0038
                .word   DDFSTOP, 0x00D0
                .word   BPL1MOD, -ROW_BYTES
                .word   BPL1PTH
list_plane_high:
                .word   0
                .word   BPL1PTL
list_plane_low:
                .word   0
                .word   COLOR00, 0x000
                .word   COLOR01, BLUE
                split   0x50
                split   0x70
                split   0x90
                split   0xB0
                split   0xD0
                .long   0xFFFFFFFE
list_end:
        .if     list_end-list-LIST_BYTES
        .error  "the copper list is not LIST_BYTES long"
        .endif

        .even
coper_interrupt:
                .long   0, 0
                .byte   2, 0
                .long   splittestname
                .long   0
                .long   coper

dosname:        .asciz  "dos.library"
gfxname:        .asciz  "graphics.library"
splittestname:  .asciz  "splittest"
nogfx:          .ascii  "splittest: no graphics.library\n"
nogfx_end:
nochip:         .ascii  "splittest: no chip memory\n"
nochip_end:
shown:          .ascii  "splittest: split display shown\n"
shown_end:
        .even
