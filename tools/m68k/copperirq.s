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

| A copper list that loops once per line and asks the chip set for the
| level 5 interrupt on every line, the program answering it with a handler
| of its own at the autovector, not through exec. The loop is made of two
| copies of a pass, A and B, in chip memory: line K of the loop runs in
| copy A when K - FIRST_LINE is even, in copy B when odd. Each pass waits
| at the start of its line and sets one colour, waits at its middle and
| sets another, raises the interrupt, waits for the next line, loads
| COP2LC with the other copy's address and jumps to it.
|
| The handler clears the request and prepares the pass for the line after
| the one that raised it in the other copy, never in the copy the copper
| is reading, then moves current_line on; after the last line it writes an
| end WAIT in the copy the next pass would have used. Lines alternate red
| then blue and green then yellow, the colour changing at the middle of
| the line.
|
| The first list sets no bitplanes, the window and black, then jumps to
| the loop at copy A.
|
| Like copperbars it takes the display over, runs under Forbid until the
| left mouse button is pressed, then gives the system's copper list, DMA,
| display, interrupt and vector back, calls Permit and returns 0. It runs
| from the Shell.
|
| Returns 20 when graphics.library cannot be opened or there is no chip
| memory for the lists.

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
        .set    INTENAR, 0x01C
        .set    COP1LC, 0x080
        .set    COP2LC, 0x084
        .set    COP2LCL, 0x086
        .set    COPJMP1, 0x088
        .set    COPJMP2, 0x08A
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DMACON, 0x096
        .set    INTENA, 0x09A
        .set    INTREQ, 0x09C
        .set    BPLCON0, 0x100
        .set    COLOR00, 0x180
        .set    CIAA_PRA, 0xBFE001

        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_COPPER, 0x0080
        .set    DMAF_SPRITE, 0x0020
        .set    CIAB_GAMEPORT0, 6

        .set    INTF_SETCLR, 0x8000
        .set    INTF_INTEN, 0x4000
        .set    INTF_RBF, 0x0800
        .set    INTB_INTEN, 14

        .set    RETURN_FAIL, 20

| The lines drawn: 0x50 to 0x50+99, in the NTSC display window.
        .set    FIRST_LINE, 0x50
        .set    LINES, 100

        .set    RED, 0x0F00
        .set    BLUE, 0x000F
        .set    GREEN, 0x00F0
        .set    YELLOW, 0x0FF0

| The fixed list: BPLCON0, DIWSTRT, DIWSTOP, COLOR00, MOVE COPJMP2 and the
| end, six longwords; and a pass copy's instructions L0 to L8, a longword
| each, two copies of it after the fixed list.
        .set    LIST1_BYTES, 24
        .set    L0, 0
        .set    L1, 4
        .set    L2, 8
        .set    L3, 12
        .set    L4, 16
        .set    L5, 20
        .set    L6, 24
        .set    L7, 28
        .set    L8, 32
        .set    PASS_BYTES, 36
        .set    CHIP_BYTES, LIST1_BYTES + 2 * PASS_BYTES

        .text
        .globl  _start

| A5 = GfxBase, A4 = the fixed list and both pass copies in chip memory,
| A3 = the View shown before, A2 = the custom chips, D7 = the Workbench's
| startup message, D6 = the return code, D5 = DMACONR as it was, D4 =
| INTENAR as it was, D3 = the level 5 autovector's handler as it was.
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
        move.l  #CHIP_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        movea.l %d0,%a4
        lea     pass_a_ptr,%a0
        lea     LIST1_BYTES(%a4),%a1
        move.l  %a1,(%a0)
        lea     pass_b_ptr,%a0
        lea     LIST1_BYTES+PASS_BYTES(%a4),%a1
        move.l  %a1,(%a0)
        bsr     build_list1
        bsr     build_tails
        bsr     reset_list2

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
        move.w  INTENAR(%a2),%d4
        move.l  0x74,%d3
        move.l  #copper_interrupt,0x74
        move.w  #INTF_RBF,INTREQ(%a2)
        move.w  #INTF_SETCLR+INTF_INTEN+INTF_RBF,INTENA(%a2)
        move.w  #DMAF_SPRITE,DMACON(%a2)
        move.l  %a4,COP1LC(%a2)
        lea     pass_a_ptr,%a0
        movea.l (%a0),%a0
        move.l  %a0,COP2LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_COPPER,DMACON(%a2)

frame:
        bsr     wait_vertical_blank
        bsr     reset_list2
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        bne.s   frame

        | INTENA and the level 5 vector as they were: the copper's request
        | off, then the saved interrupt enables back.
        move.w  #INTF_RBF,INTENA(%a2)
        move.w  %d4,%d0
        btst    #INTB_INTEN,%d0
        beq.s   1f
        ori.w   #INTF_SETCLR,%d0
        move.w  %d0,INTENA(%a2)
        bra.s   2f
1:      move.w  #INTF_INTEN,INTENA(%a2)
2:      move.w  #INTF_RBF,INTREQ(%a2)
        move.l  %d3,0x74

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

        movea.l 4.w,%a6
        movea.l %a4,%a1
        move.l  #CHIP_BYTES,%d0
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

| The fixed list at A4, ending in MOVE COPJMP2 to the loop's copy A at
| COP2LC and an end WAIT.
build_list1:
        movea.l %a4,%a0
        move.l  #(BPLCON0 << 16) + 0x0200,(%a0)+
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.l  #(DIWSTOP << 16) + 0xF4C1,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.l  #(COPJMP2 << 16),(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

| Writes L6 to L8 of the copy at A0, which load COP2LC with the address of
| the other copy at A1 and jump to it.
write_tail:
        move.l  %a1,%d0
        swap    %d0
        move.w  #COP2LC,L6(%a0)
        move.w  %d0,L6+2(%a0)
        swap    %d0
        move.w  #COP2LCL,L7(%a0)
        move.w  %d0,L7+2(%a0)
        move.l  #(COPJMP2 << 16),L8(%a0)
        rts

| Writes the fixed tails of copies A and B once, each pointing at the
| other.
build_tails:
        lea     pass_a_ptr,%a0
        movea.l (%a0),%a0
        lea     pass_b_ptr,%a1
        movea.l (%a1),%a1
        bsr.s   write_tail
        exg     %a0,%a1
        bsr.s   write_tail
        rts

| Writes L0 to L5 of the copy at A0 as the pass for line K in D0, or an end
| WAIT when K is past the last line.
prepare_pass:
        cmpi.w  #FIRST_LINE+LINES,%d0
        bne.s   pass_words
        move.l  #0xFFFFFFFE,L0(%a0)
        rts
pass_words:
        move.w  %d0,%d1
        lsl.w   #8,%d1
        ori.w   #0x01,%d1
        move.w  %d1,L0(%a0)
        move.w  #0xFFFE,L0+2(%a0)
        ori.w   #0x90,%d1
        move.w  %d1,L2(%a0)
        move.w  #0xFFFE,L2+2(%a0)
        move.w  %d0,%d1
        addq.w  #1,%d1
        lsl.w   #8,%d1
        ori.w   #0x01,%d1
        move.w  %d1,L5(%a0)
        move.w  #0xFFFE,L5+2(%a0)
        move.l  #(INTREQ << 16) + INTF_SETCLR + INTF_RBF,L4(%a0)
        move.w  %d0,%d1
        subi.w  #FIRST_LINE,%d1
        btst    #0,%d1
        bne.s   odd_pass
        move.l  #(COLOR00 << 16) + RED,L1(%a0)
        move.l  #(COLOR00 << 16) + BLUE,L3(%a0)
        rts
odd_pass:
        move.l  #(COLOR00 << 16) + GREEN,L1(%a0)
        move.l  #(COLOR00 << 16) + YELLOW,L3(%a0)
        rts

| Puts copy A to line FIRST_LINE and copy B to line FIRST_LINE+1, while
| the interrupt stays enabled.
reset_list2:
        lea     pass_a_ptr,%a0
        movea.l (%a0),%a0
        move.w  #FIRST_LINE,%d0
        bsr     prepare_pass
        lea     pass_b_ptr,%a0
        movea.l (%a0),%a0
        move.w  #FIRST_LINE+1,%d0
        bsr     prepare_pass
        lea     current_line,%a0
        move.w  #FIRST_LINE,(%a0)
        rts

| The level 5 handler: clears the request, prepares the pass for the next
| line in the copy that line belongs to, then moves current_line on.
| Saves the registers it uses and returns with RTE.
copper_interrupt:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        lea     CUSTOM,%a0
        move.w  #INTF_RBF,INTREQ(%a0)
        lea     current_line,%a1
        move.w  (%a1),%d0
        addq.w  #1,%d0
        move.w  %d0,%d1
        subi.w  #FIRST_LINE,%d1
        btst    #0,%d1
        bne.s   odd_next
        lea     pass_a_ptr,%a0
        bra.s   prepare_next
odd_next:
        lea     pass_b_ptr,%a0
prepare_next:
        movea.l (%a0),%a0
        bsr     prepare_pass
        move.w  %d0,(%a1)
        movem.l (%sp)+,%d0-%d1/%a0-%a1
        rte

gfxname:
        .asciz  "graphics.library"
        .even

        .bss
        .even
| Where copies A and B of the pass are in chip memory, and the line of the
| pass the copper is running.
pass_a_ptr:
        .space  4
pass_b_ptr:
        .space  4
current_line:
        .space  2
