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

| Copper bars on a 320x200 display, as a demo shows them: the program
| takes the copper over, runs under Forbid until the left mouse button is
| pressed, then gives the display back to the system, calls Permit and
| returns 0. It runs on any Amiga with a 68000 and Kickstart 1.2 or later,
| from the Shell or from the Workbench. A Shell argument starting with P or
| p gives the list a 256-line PAL display window, DIWSTOP 0x2CC1, instead of
| NTSC's, 0xF4C1; the bars stay in the first 200 lines. One starting with N
| or n writes 0 to BEAMCON0 once the copper is the program's, which makes
| the ECS and AGA chips NTSC; the system sets the register again when it
| has the display back. One starting with O or o turns the copper's DMA off
| for a while once the bars have moved, with the list left in COP1LC, as a
| demo does between two parts. One starting with W or w writes to an address
| without memory at every frame, and once more after the display is given
| back: the first are lost, the last ends the program with a bus error.
|
| Seven bars, each a gradient of 15 lines, move up and down the display
| along a sine. Every line of the display has a WAIT and a MOVE to COLOR00
| in the copper list, in chip memory; at each vertical blank the bars are
| drawn into a table of the line colours, which the MOVEs are then given.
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
        .set    DMACON, 0x096
        .set    BPLCON0, 0x100
        .set    BEAMCON0, 0x1DC
        .set    COLOR00, 0x180
        .set    CIAA_PRA, 0xBFE001

        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_COPPER, 0x0080
        .set    DMAF_SPRITE, 0x0020
        .set    CIAB_GAMEPORT0, 6

        .set    RETURN_FAIL, 20

| The display: NTSC lines 0x2C to 0xF3, 320 low resolution pixels wide.
        .set    FIRST_LINE, 0x2C
        .set    LINES, 200
        .set    BAR_LINES, 15
        .set    BARS, 7
| The display window's stop word: NTSC's, ending at line 0xF4, or PAL's,
| ending at line 0x12C.
        .set    DIWSTOP_NTSC, 0xF4C1
        .set    DIWSTOP_PAL, 0x2CC1
| How far apart the bars are on the sine, and its length, a power of two.
        .set    BAR_SPACING, 6
        .set    SINE_STEPS, 128
| With O: the frame the copper stops after and how many it stays off.
        .set    OFF_AFTER, 25
        .set    OFF_FRAMES, 15
| With W: where it writes.
        .set    NO_MEMORY, 0xF0000000

| The list: four MOVEs, a WAIT and a MOVE for each line, the MOVE to black
| after the last line and the end.
        .set    HEADER_BYTES, 16
        .set    LINE_BYTES, 8
        .set    LIST_BYTES, HEADER_BYTES + LINES * LINE_BYTES + 8 + 4

        .text
        .globl  _start

| A5 = GfxBase, A4 = the copper list, A3 = the View shown before, A2 = the
| custom chips, D7 = the Workbench's startup message, D6 = the return code,
| D5 = DMACONR as it was, D4 = the bars' place on the sine, D3 = the
| window's stop word until build_list has put it in the list, D2 and A3 =
| the Shell's argument line, its length and its text, until it is read.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        move.l  %d0,%d2
        movea.l %a0,%a3
        move.w  #DIWSTOP_NTSC,%d3
        movea.l 4.w,%a6
        moveq   #0,%d7
        sf      ntsc_wanted
        sf      off_wanted
        sf      wild_wanted
        moveq   #RETURN_FAIL,%d6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        movea.l %d0,%a2
        tst.l   pr_CLI(%a2)
        bne.s   shell_argument
        lea     pr_MsgPort(%a2),%a0
        jsr     WaitPort(%a6)
        lea     pr_MsgPort(%a2),%a0
        jsr     GetMsg(%a6)
        move.l  %d0,%d7
        bra.s   open_graphics

| Started from the Shell: the argument line is at A3, D2 bytes long.
shell_argument:
        tst.l   %d2
        beq.s   open_graphics
        move.b  (%a3),%d1
        andi.b  #0xDF,%d1
        cmpi.b  #'N',%d1
        bne.s   1f
        st      ntsc_wanted
        bra.s   open_graphics
1:      cmpi.b  #'O',%d1
        bne.s   2f
        st      off_wanted
        bra.s   open_graphics
2:      cmpi.b  #'W',%d1
        bne.s   3f
        st      wild_wanted
        bra.s   open_graphics
3:      cmpi.b  #'P',%d1
        bne.s   open_graphics
        move.w  #DIWSTOP_PAL,%d3

open_graphics:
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
        moveq   #0,%d4
        bsr     draw_bars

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

        | NTSC asked for: BEAMCON0's PAL bit clear. A move, as the 68000's
        | clr reads the register first.
        tst.b   ntsc_wanted
        beq.s   frame
        move.w  #0,BEAMCON0(%a2)

frame:
        bsr     wait_vertical_blank
        addq.w  #1,%d4
        bsr     draw_bars
        tst.b   wild_wanted
        beq.s   3f
        move.l  %d4,NO_MEMORY
3:      tst.b   off_wanted
        beq.s   2f
        cmpi.w  #OFF_AFTER,%d4
        bne.s   2f
        move.w  #DMAF_COPPER,DMACON(%a2)
        moveq   #OFF_FRAMES-1,%d3
1:      bsr     wait_vertical_blank
        dbra    %d3,1b
        move.w  #DMAF_SETCLR+DMAF_COPPER,DMACON(%a2)
2:      btst    #CIAB_GAMEPORT0,CIAA_PRA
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
        jsr     Permit(%a6)
        movea.l %a5,%a6
        jsr     WaitTOF(%a6)
        tst.b   wild_wanted
        beq.s   1f
        move.l  %d4,NO_MEMORY

1:      movea.l 4.w,%a6
        movea.l %a4,%a1
        move.l  #LIST_BYTES,%d0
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

| The fixed part of the list at A4: no bitplanes, the window whose stop word
| is in D3, black, a WAIT for the start of each line with its MOVE to
| COLOR00, then black again below the display, and the end.
build_list:
        movea.l %a4,%a0
        move.l  #(BPLCON0 << 16) + 0x0200,(%a0)+
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.w  #DIWSTOP,(%a0)+
        move.w  %d3,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.w  #FIRST_LINE,%d0
        move.w  #LINES-1,%d1
1:      move.w  %d0,%d2
        lsl.w   #8,%d2
        ori.w   #0x07,%d2
        move.w  %d2,(%a0)+
        move.w  #0xFFFE,(%a0)+
        move.w  #COLOR00,(%a0)+
        clr.w   (%a0)+
        addq.w  #1,%d0
        dbra    %d1,1b
        move.w  %d0,%d2
        lsl.w   #8,%d2
        ori.w   #0x07,%d2
        move.w  %d2,(%a0)+
        move.w  #0xFFFE,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

| Draws the bars at D4 into the line colours, the later over the earlier,
| and gives the list's MOVEs those colours.
draw_bars:
        lea     line_colours,%a0
        move.w  #LINES-1,%d0
1:      clr.w   (%a0)+
        dbra    %d0,1b

        lea     bar_colours(%pc),%a1
        move.w  %d4,%d2
        moveq   #BARS-1,%d3
2:      andi.w  #SINE_STEPS-1,%d2
        lea     sine(%pc),%a0
        moveq   #0,%d0
        move.b  (%a0,%d2.w),%d0
        add.w   %d0,%d0
        lea     line_colours,%a0
        adda.w  %d0,%a0
        moveq   #BAR_LINES-1,%d1
3:      move.w  (%a1)+,(%a0)+
        dbra    %d1,3b
        addq.w  #BAR_SPACING,%d2
        dbra    %d3,2b

        lea     line_colours,%a0
        lea     HEADER_BYTES+6(%a4),%a1
        move.w  #LINES-1,%d0
4:      move.w  (%a0)+,(%a1)
        addq.l  #LINE_BYTES,%a1
        dbra    %d0,4b
        rts

gfxname:
        .asciz  "graphics.library"
        .even

| Where a bar's top line lies, 0 to LINES - BAR_LINES, round the sine.
sine:
        .byte   92, 97, 102, 106, 111, 115, 119, 124, 128, 132, 136, 140, 144, 148, 151, 155
        .byte   158, 161, 164, 167, 169, 172, 174, 176, 178, 180, 181, 182, 183, 184, 185, 185
        .byte   185, 185, 185, 184, 183, 182, 181, 180, 178, 176, 174, 172, 169, 167, 164, 161
        .byte   158, 155, 151, 148, 144, 140, 136, 132, 128, 124, 119, 115, 111, 106, 102, 97
        .byte   93, 88, 83, 79, 74, 70, 66, 61, 57, 53, 49, 45, 41, 37, 34, 30
        .byte   27, 24, 21, 18, 16, 13, 11, 9, 7, 5, 4, 3, 2, 1, 0, 0
        .byte   0, 0, 0, 1, 2, 3, 4, 5, 7, 9, 11, 13, 16, 18, 21, 24
        .byte   27, 30, 34, 37, 41, 45, 49, 53, 57, 61, 66, 70, 74, 79, 83, 88

| The 15 lines of each bar: red, orange, yellow, green, cyan, blue and
| magenta, dark at the edges and bright in the middle.
bar_colours:
        .word   0x100, 0x300, 0x500, 0x700, 0x900, 0xB00, 0xD00, 0xF00, 0xD00, 0xB00, 0x900, 0x700, 0x500, 0x300, 0x100
        .word   0x110, 0x320, 0x530, 0x740, 0x950, 0xB60, 0xD70, 0xF80, 0xD70, 0xB60, 0x950, 0x740, 0x530, 0x320, 0x110
        .word   0x110, 0x330, 0x550, 0x770, 0x990, 0xBB0, 0xDD0, 0xFF0, 0xDD0, 0xBB0, 0x990, 0x770, 0x550, 0x330, 0x110
        .word   0x010, 0x030, 0x050, 0x070, 0x090, 0x0B0, 0x0D0, 0x0F0, 0x0D0, 0x0B0, 0x090, 0x070, 0x050, 0x030, 0x010
        .word   0x011, 0x033, 0x055, 0x077, 0x099, 0x0BB, 0x0DD, 0x0FF, 0x0DD, 0x0BB, 0x099, 0x077, 0x055, 0x033, 0x011
        .word   0x001, 0x003, 0x005, 0x007, 0x009, 0x00B, 0x00D, 0x00F, 0x00D, 0x00B, 0x009, 0x007, 0x005, 0x003, 0x001
        .word   0x101, 0x303, 0x505, 0x707, 0x909, 0xB0B, 0xD0D, 0xF0F, 0xD0D, 0xB0B, 0x909, 0x707, 0x505, 0x303, 0x101

        .bss
        .even
| The colour of each line of the display, the bars drawn in.
line_colours:
        .space  LINES * 2
ntsc_wanted:
        .space  2
off_wanted:
        .space  2
wild_wanted:
        .space  2
