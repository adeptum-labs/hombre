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

| Holds the display and Forbid and waits for vertical blanks in three
| polling loops: one for a frame counter byte to change, one for a hook
| long the vertical blank server clears, and one for a flag word it sets.
| After each wait it calls a subroutine that waits for beam line 240.
| Each frame it gives COLOR00 a new colour in its copper list and checks
| the left mouse button. On a press it gives the display back to the
| system, calls Permit and returns 0.
|
| Returns 20 when graphics.library cannot be opened or there is no chip
| memory for the list.

        .set    Forbid, -132
        .set    Permit, -138
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AddIntServer, -168
        .set    RemIntServer, -174
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    LoadView, -222
        .set    WaitTOF, -270

        .set    gb_ActiView, 34
        .set    gb_copinit, 38

        .set    MEMF_CHIP, 0x2
        .set    MEMF_CLEAR, 0x10000

        .set    CUSTOM, 0xDFF000
        .set    VPOSR, 0x004
        .set    DMACONR, 0x002
        .set    COP1LC, 0x080
        .set    COPJMP1, 0x088
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DMACON, 0x096
        .set    BPLCON0, 0x100
        .set    COLOR00, 0x180
        .set    CIAA_PRA, 0xBFE001

        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_COPPER, 0x0080
        .set    DMAF_SPRITE, 0x0020
        .set    CIAB_GAMEPORT0, 6
        .set    INTB_VERTB, 5

        .set    RETURN_FAIL, 20

| The list: BPLCON0, DIWSTRT, DIWSTOP, COLOR00 and the end, four bytes
| each. The colour word is the last word of the COLOR00 MOVE.
        .set    LIST_BYTES, 20
        .set    COLOR_WORD, 14

        .text
        .globl  _start

| A5 = GfxBase, A4 = the copper list, A3 = the View shown before, A2 = the
| custom chips, D5 = DMACONR as it was, D4 = the colour of the frame,
| D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #RETURN_FAIL,%d6
        lea     gfxname(%pc),%a1
        moveq   #33,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     no_graphics
        movea.l %d0,%a5
        move.l  #LIST_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        movea.l %d0,%a4
        bsr     build_list

        movea.l gb_ActiView(%a5),%a3
        movea.l %a5,%a6
        suba.l  %a1,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        jsr     Forbid(%a6)

        lea     CUSTOM,%a2
        move.w  DMACONR(%a2),%d5
        move.w  #DMAF_SPRITE,DMACON(%a2)
        move.l  %a4,COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_COPPER,DMACON(%a2)

        moveq   #INTB_VERTB,%d0
        lea     vertb_interrupt(%pc),%a1
        jsr     AddIntServer(%a6)

        moveq   #0,%d4

frame:
        move.b  count(%pc),%d0
1:      cmp.b   count(%pc),%d0
        beq.s   1b
        bsr     beam_wait
        lea     hook(%pc),%a0
        move.l  #1,(%a0)
2:      move.l  hook(%pc),%d0
        bne.s   2b
        bsr     beam_wait
        lea     flag(%pc),%a0
        clr.w   (%a0)
3:      move.w  flag(%pc),%d0
        beq.s   3b
        bsr     beam_wait
        addq.w  #1,%d4
        move.w  %d4,COLOR_WORD(%a4)
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        bne.s   frame

        move.l  gb_copinit(%a5),COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        | DMA as it was: off what was off, on what was on.
        move.w  %d5,%d0
        not.w   %d0
        andi.w  #DMAF_MASTER+DMAF_COPPER,%d0
        move.w  %d0,DMACON(%a2)
        move.w  %d5,%d0
        andi.w  #DMAF_MASTER+DMAF_COPPER+DMAF_SPRITE,%d0
        ori.w   #DMAF_SETCLR,%d0
        move.w  %d0,DMACON(%a2)

        movea.l %a5,%a6
        movea.l %a3,%a1
        jsr     LoadView(%a6)
        movea.l 4.w,%a6
        moveq   #INTB_VERTB,%d0
        lea     vertb_interrupt(%pc),%a1
        jsr     RemIntServer(%a6)
        jsr     Permit(%a6)
        movea.l %a5,%a6
        jsr     WaitTOF(%a6)

        movea.l 4.w,%a6
        movea.l %a4,%a1
        move.l  #LIST_BYTES,%d0
        jsr     FreeMem(%a6)
        moveq   #0,%d6

no_memory:
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)

no_graphics:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Waits for beam line 240: the read of VPOSR and VHPOSR puts the line in
| the low word after a rotate by 8.
beam_wait:
4:      move.l  VPOSR(%a2),%d0
        ror.l   #8,%d0
        cmpi.w  #240,%d0
        bne.s   4b
        rts

| The fixed part of the list at A4: no bitplanes, the window copperbars
| uses, black, and the end.
build_list:
        movea.l %a4,%a0
        move.l  #(BPLCON0 << 16) + 0x0200,(%a0)+
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.l  #(DIWSTOP << 16) + 0xF4C1,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

| The vertical blank server: A0 = the chips, A1 = its data. It increments
| the frame counter byte, clears the hook and sets the flag. It ends with
| Z set, for the chain to go on.
vertb:
        lea     count(%pc),%a0
        addq.b  #1,(%a0)
        lea     hook(%pc),%a0
        clr.l   (%a0)
        lea     flag(%pc),%a0
        move.w  #1,(%a0)
        moveq   #0,%d0
        rts

        .even
vertb_interrupt:
        .long   0, 0
        .byte   2, 0
        .long   vblwaitname
        .long   0
        .long   vertb

vblwaitname:    .asciz  "vblwait"
gfxname:        .asciz  "graphics.library"

| The bytes the main loop polls and the server writes, in this section so
| the PC-relative operands stay inside one hunk.
        .even
count:          .byte   0
        .even
hook:           .long   0
flag:           .word   0
