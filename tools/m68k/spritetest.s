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

| A magenta sprite and a yellow attached pair over the background, as a
| game shows them: sprite 0 moves left and right along a sine of HSTART
| 0x80 to 0x1B0 at line 0x60, and sprites 2 and 3, attached, move up and
| down between lines 0x40 and 0xD0 at HSTART 0x100. The program takes the
| copper over, runs under Forbid until the left mouse button is pressed,
| then gives the display back to the system, calls Permit and returns 0.
| It runs on any Amiga with a 68000 and Kickstart 1.2 or later, from the
| Shell or from the Workbench.
|
| The copper list, the sprites' data and a line of zeros are one block of
| chip memory. The display has one plane, whose pointer goes back to that
| line after each line: Denise shows sprites only on lines whose bitplane
| DMA wrote BPL1DAT.
| Each frame, after the vertical blank, the program writes the control
| words that move the sprite and the pair along their sines.
|
| Returns 20 when graphics.library cannot be opened or there is no chip
| memory for the list.

        .set    Forbid, -132
        .set    Permit, -138
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    FindTask, -294
        .set    GetMsg, -372
        .set    ReplyMsg, -378
        .set    WaitPort, -384
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    LoadView, -222
        .set    WaitTOF, -270

        .set    pr_MsgPort, 92
        .set    pr_CLI, 172
        .set    gb_ActiView, 34
        .set    gb_copinit, 38

        .set    MEMF_CHIP, 0x2
        .set    MEMF_CLEAR, 0x10000

        .set    CUSTOM, 0xDFF000
        .set    DMACONR, 0x002
        .set    VPOSR, 0x004
        .set    COP1LC, 0x080
        .set    COPJMP1, 0x088
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DDFSTRT, 0x092
        .set    DDFSTOP, 0x094
        .set    DMACON, 0x096
        .set    BPL1PTH, 0x0E0
        .set    BPL1PTL, 0x0E2
        .set    BPLCON0, 0x100
        .set    BPLCON2, 0x104
        .set    BPL1MOD, 0x108
        .set    SPR0PTH, 0x120
        .set    SPR0PTL, 0x122
        .set    COLOR00, 0x180
        .set    COLOR17, 0x1A2
        .set    COLOR18, 0x1A4
        .set    COLOR19, 0x1A6
        .set    COLOR31, 0x1BE
        .set    CIAA_PRA, 0xBFE001

        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_RASTER, 0x0100
        .set    DMAF_COPPER, 0x0080
        .set    DMAF_SPRITE, 0x0020
        .set    CIAB_GAMEPORT0, 6
        .set    RETURN_FAIL, 20

| The display: NTSC lines 0x2C to 0xF3, 320 low resolution pixels wide.
| Where the sprites start, and how far along the display they move.
        .set    SPRITE_LINE, 0x60
        .set    SPRITE_HSTART, 0x80
        .set    SPRITE_STEP, 0x130
        .set    PAIR_LINE, 0x40
        .set    PAIR_HSTART, 0x100
        .set    PAIR_STEP, 0x90
        .set    SPRITE_LINES, 16
| How far the pair's sine is ahead of the sprite's, and its length.
        .set    SINE_QUARTER, 32
        .set    SINE_STEPS, 128
        .set    SINE_MAX, 185

| The block: the list, the data of sprites 0, 2 and 3, a pair of zero
| words for the channels that show nothing, and the plane's line of zeros.
        .set    SPRITES, 8
        .set    POINTER_BYTES, 8
        .set    LINE_BYTES, 40
        .set    SPRITE_BYTES, 4 + SPRITE_LINES * 4 + 4
        .set    LIST_BYTES, 12 * 4 + POINTER_BYTES + SPRITES * POINTER_BYTES + 4
        .set    SPRITE0_DATA, LIST_BYTES
        .set    SPRITE2_DATA, SPRITE0_DATA + SPRITE_BYTES
        .set    SPRITE3_DATA, SPRITE2_DATA + SPRITE_BYTES
        .set    ZERO_PAIR, SPRITE3_DATA + SPRITE_BYTES
        .set    ZERO_LINE, ZERO_PAIR + 4
        .set    BLOCK_BYTES, ZERO_LINE + LINE_BYTES

        .text
        .globl  _start

| A5 = GfxBase, A4 = the block, A3 = the View shown before, A2 = the custom
| chips, D7 = the Workbench's startup message, D6 = the return code,
| D5 = DMACONR as it was, D4 = the sprites' place on their sines.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #0,%d7
        moveq   #RETURN_FAIL,%d6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        movea.l %d0,%a2
        tst.l   pr_CLI(%a2)
        bne.s   open_graphics
        lea     pr_MsgPort(%a2),%a0
        jsr     WaitPort(%a6)
        lea     pr_MsgPort(%a2),%a0
        jsr     GetMsg(%a6)
        move.l  %d0,%d7

open_graphics:
        lea     gfxname(%pc),%a1
        moveq   #33,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     no_graphics
        movea.l %d0,%a5
        move.l  #BLOCK_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        movea.l %d0,%a4
        bsr     build_list
        bsr     build_sprite_data
        moveq   #0,%d4
        bsr     move_sprites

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
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_RASTER+DMAF_COPPER+DMAF_SPRITE,DMACON(%a2)

frame:
        bsr     wait_vertical_blank
        addq.w  #1,%d4
        bsr     move_sprites
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        bne.s   frame

        move.l  gb_copinit(%a5),COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        | DMA as it was: off what was off, on what was on.
        move.w  %d5,%d0
        not.w   %d0
        andi.w  #DMAF_MASTER+DMAF_RASTER+DMAF_COPPER+DMAF_SPRITE,%d0
        move.w  %d0,DMACON(%a2)
        move.w  %d5,%d0
        andi.w  #DMAF_MASTER+DMAF_RASTER+DMAF_COPPER+DMAF_SPRITE,%d0
        ori.w   #DMAF_SETCLR,%d0
        move.w  %d0,DMACON(%a2)

        movea.l %a5,%a6
        movea.l %a3,%a1
        jsr     LoadView(%a6)
        movea.l 4.w,%a6
        jsr     Permit(%a6)
        movea.l %a5,%a6
        jsr     WaitTOF(%a6)

        movea.l 4.w,%a6
        movea.l %a4,%a1
        move.l  #BLOCK_BYTES,%d0
        jsr     FreeMem(%a6)
        moveq   #0,%d6

no_memory:
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)

no_graphics:
        tst.l   %d7
        beq.s   done
        jsr     Forbid(%a6)
        movea.l %d7,%a1
        jsr     ReplyMsg(%a6)

done:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Waits for the beam to pass the display and come back to the top of the
| next frame: line 0xF8 or later, then an earlier line. A2 = custom chips.
wait_vertical_blank:
        bsr.s   beam_line
        cmpi.w  #0xF8,%d0
        blo.s   wait_vertical_blank
1:      bsr.s   beam_line
        cmpi.w  #0xF8,%d0
        bhs.s   1b
        rts

| D0 = the line the beam is on, V8 and the low eight bits from VPOSR and
| VHPOSR read as one long.
beam_line:
        move.l  VPOSR(%a2),%d0
        lsr.l   #8,%d0
        andi.w  #0x1FF,%d0
        rts

| The fixed part of the list at A4: one low resolution plane of zeros, its
| pointer back at the line after each line, the normal NTSC window, the
| colours, the sprite pointers and the end.
build_list:
        movea.l %a4,%a0
        move.l  #(BPLCON0 << 16) + 0x1200,(%a0)+
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.l  #(DIWSTOP << 16) + 0xF4C1,(%a0)+
        move.l  #(DDFSTRT << 16) + 0x0038,(%a0)+
        move.l  #(DDFSTOP << 16) + 0x00D0,(%a0)+
        move.l  #(BPL1MOD << 16) + (-LINE_BYTES & 0xFFFF),(%a0)+
        move.w  #BPL1PTH,%d2
        move.w  #BPL1PTL,%d3
        lea     ZERO_LINE(%a4),%a1
        bsr     put_pointer
        move.l  #(COLOR00 << 16) + 0x0004,(%a0)+
        move.l  #(COLOR17 << 16) + 0x0F0F,(%a0)+
        move.l  #(COLOR18 << 16) + 0x0F0F,(%a0)+
        move.l  #(COLOR19 << 16) + 0x0F0F,(%a0)+
        move.l  #(COLOR31 << 16) + 0x0FF0,(%a0)+
        move.l  #(BPLCON2 << 16) + 0x0024,(%a0)+
        move.w  #SPR0PTH,%d2
        move.w  #SPR0PTL,%d3
        lea     SPRITE0_DATA(%a4),%a1
        bsr     put_pointer
        lea     ZERO_PAIR(%a4),%a1
        bsr     put_pointer
        lea     SPRITE2_DATA(%a4),%a1
        bsr     put_pointer
        lea     SPRITE3_DATA(%a4),%a1
        bsr     put_pointer
        lea     ZERO_PAIR(%a4),%a1
        bsr     put_pointer
        bsr     put_pointer
        bsr     put_pointer
        bsr     put_pointer
        move.l  #0xFFFFFFFE,(%a0)
        rts

| Writes the two MOVEs that set the sprite pointer D2/D3 to A1 at (A0)+,
| then moves D2/D3 on to the next sprite's pointer.
put_pointer:
        move.l  %a1,%d0
        swap    %d0
        move.w  %d2,(%a0)+
        move.w  %d0,(%a0)+
        swap    %d0
        move.w  %d3,(%a0)+
        move.w  %d0,(%a0)+
        addq.w  #4,%d2
        addq.w  #4,%d3
        rts

| Fills the data of sprites 0, 2 and 3: a magenta square of A bits alone,
| and two squares of A and B bits for the attached pair. The control pairs
| and the terminators stay zero for move_sprites to set and the DMA to end
| the channels.
build_sprite_data:
        lea     SPRITE0_DATA+4(%a4),%a0
        move.w  #SPRITE_LINES-1,%d0
1:      move.w  #0xFFFF,(%a0)+
        clr.w   (%a0)+
        dbra    %d0,1b

        lea     SPRITE2_DATA+4(%a4),%a0
        move.w  #SPRITE_LINES-1,%d0
2:      move.w  #0xFFFF,(%a0)+
        move.w  #0xFFFF,(%a0)+
        dbra    %d0,2b

        lea     SPRITE3_DATA+4(%a4),%a0
        move.w  #SPRITE_LINES-1,%d0
3:      move.w  #0xFFFF,(%a0)+
        move.w  #0xFFFF,(%a0)+
        dbra    %d0,3b
        rts

| Puts sprite 0 on its sine at line SPRITE_LINE, and the attached pair on
| theirs, D4 steps along the sine, and writes their control words into the
| sprite data.
move_sprites:
        lea     sine(%pc),%a0
        move.w  %d4,%d0
        andi.w  #SINE_STEPS-1,%d0
        moveq   #0,%d1
        move.b  (%a0,%d0.w),%d1
        mulu    #SPRITE_STEP,%d1
        divu.w  #SINE_MAX,%d1
        addi.w  #SPRITE_HSTART,%d1
        move.w  %d1,%d2
        lsr.w   #1,%d2
        ori.w   #(SPRITE_LINE << 8),%d2
        move.w  %d2,SPRITE0_DATA(%a4)
        andi.w  #1,%d1
        ori.w   #((SPRITE_LINE + SPRITE_LINES) << 8),%d1
        move.w  %d1,SPRITE0_DATA+2(%a4)

        move.w  %d4,%d0
        addi.w  #SINE_QUARTER,%d0
        andi.w  #SINE_STEPS-1,%d0
        moveq   #0,%d1
        move.b  (%a0,%d0.w),%d1
        mulu    #PAIR_STEP,%d1
        divu.w  #SINE_MAX,%d1
        addi.w  #PAIR_LINE,%d1
        move.w  %d1,%d2
        lsl.w   #8,%d2
        ori.w   #(PAIR_HSTART >> 1),%d2
        move.w  %d2,SPRITE2_DATA(%a4)
        move.w  %d2,SPRITE3_DATA(%a4)
        addi.w  #SPRITE_LINES,%d1
        lsl.w   #8,%d1
        move.w  %d1,SPRITE2_DATA+2(%a4)
        ori.w   #0x0080,%d1
        move.w  %d1,SPRITE3_DATA+2(%a4)
        rts

gfxname:
        .asciz  "graphics.library"
        .even

| Where a sprite's place on the display lies, 0 to SINE_MAX, round the sine.
sine:
        .byte   92, 97, 102, 106, 111, 115, 119, 124, 128, 132, 136, 140, 144, 148, 151, 155
        .byte   158, 161, 164, 167, 169, 172, 174, 176, 178, 180, 181, 182, 183, 184, 185, 185
        .byte   185, 185, 185, 184, 183, 182, 181, 180, 178, 176, 174, 172, 169, 167, 164, 161
        .byte   158, 155, 151, 148, 144, 140, 136, 132, 128, 124, 119, 115, 111, 106, 102, 97
        .byte   93, 88, 83, 79, 74, 70, 66, 61, 57, 53, 49, 45, 41, 37, 34, 30
        .byte   27, 24, 21, 18, 16, 13, 11, 9, 7, 5, 4, 3, 2, 1, 0, 0
        .byte   0, 0, 0, 1, 2, 3, 4, 5, 7, 9, 11, 13, 16, 18, 21, 24
        .byte   27, 30, 34, 37, 41, 45, 49, 53, 57, 61, 66, 70, 74, 79, 83, 88
