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

| Takes the blitter interrupt with SetIntVector, as games that drive the
| blitter from its interrupt do, enables it in INTENA and runs a few small
| blits, each followed by a tick's Delay, then says whether its handler ran
| for them. It says whether the Interrupt it replaced was graphics', and
| puts that one back, which SetIntVector must answer with its own.
|
| With an argument starting with k it ends holding the vector instead, as
| a game that never gives it back, for the system to put it back.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    SetIntVector, -162
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    Delay, -198
        .set    Write, -48
        .set    Output, -60
        .set    WaitBlit, -228
        .set    OwnBlitter, -456
        .set    DisownBlitter, -462

        .set    MEMF_CHIP, 2
        .set    MEMF_CLEAR, 0x10000
        .set    is_Data, 14
        .set    CUSTOM, 0xDFF000
        .set    INTENA, 0xDFF09A
        .set    bltcon0, 0x40
        .set    bltcon1, 0x42
        .set    bltafwm, 0x44
        .set    bltdpt, 0x54
        .set    bltsize, 0x58
        .set    bltdmod, 0x66
        .set    intreq, 0x9C
        .set    INTB_BLIT, 6
        .set    BUFFER, 16
        .set    BLITS, 8

        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d6/%a2-%a6,-(%sp)
        move.b  (%a0),%d4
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
        move.l  #BUFFER,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        lea     nochip(%pc),%a0
        moveq   #nochip_end-nochip,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a3

        moveq   #INTB_BLIT,%d0
        lea     interrupt(%pc),%a1
        jsr     SetIntVector(%a6)
        move.l  %d0,%d5
        beq     blit
        movea.l %d0,%a0
        cmpa.l  is_Data(%a0),%a4
        bne     blit
        lea     wasgfx(%pc),%a0
        moveq   #wasgfx_end-wasgfx,%d3
        bsr     say

blit:   movea.l %a4,%a6
        jsr     OwnBlitter(%a6)
        move.w  #0xC040,INTENA
        lea     CUSTOM,%a2
        moveq   #BLITS-1,%d6
1:      jsr     WaitBlit(%a6)
        move.w  #0x0100,bltcon0(%a2)
        clr.w   bltcon1(%a2)
        move.l  #-1,bltafwm(%a2)
        move.l  %a3,bltdpt(%a2)
        clr.w   bltdmod(%a2)
        move.w  #(1<<6)+1,bltsize(%a2)    | one line of one word
        movea.l %a5,%a6
        moveq   #1,%d1
        jsr     Delay(%a6)
        movea.l %a4,%a6
        dbra    %d6,1b
        jsr     WaitBlit(%a6)
        jsr     DisownBlitter(%a6)

        move.l  count(%pc),%d0
        lea     none(%pc),%a0
        moveq   #none_end-none,%d3
        cmpi.l  #BLITS,%d0
        blo     say_fail
        lea     ran(%pc),%a0
        moveq   #ran_end-ran,%d3
        bsr     say
        cmpi.b  #'k',%d4
        beq     keep

        move.w  #1<<INTB_BLIT,INTENA
        movea.l 4.w,%a6
        moveq   #INTB_BLIT,%d0
        movea.l %d5,%a1
        jsr     SetIntVector(%a6)
        lea     interrupt(%pc),%a0
        cmpa.l  %d0,%a0
        beq.s   2f
        lea     other(%pc),%a0
        moveq   #other_end-other,%d3
        bra     say_fail
2:      lea     back(%pc),%a0
        moveq   #back_end-back,%d3
        bsr     say
keep:   movea.l 4.w,%a6
        movea.l %a3,%a1
        move.l  #BUFFER,%d0
        jsr     FreeMem(%a6)
        moveq   #0,%d0
        bra     done

say_fail:
        bsr     say
fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d6/%a2-%a6
        rts

| Writes d3 bytes at a0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| The blitter's handler: A0 the chips, A1 is_Data, the count. It clears
| the request, as a handler of a chip's interrupt must.
handler:
        move.w  #1<<INTB_BLIT,intreq(%a0)
        addq.l  #1,(%a1)
        rts

        .even
count:          .long   0
interrupt:      .long   0, 0
                .byte   2, 0
                .long   blittestname
                .long   count
                .long   handler

dosname:        .asciz  "dos.library"
gfxname:        .asciz  "graphics.library"
blittestname:   .asciz  "blittest"
nogfx:          .ascii  "blittest: no graphics.library\n"
nogfx_end:
nochip:         .ascii  "blittest: no chip memory\n"
nochip_end:
wasgfx:         .ascii  "blittest: graphics had the blitter interrupt\n"
wasgfx_end:
none:           .ascii  "blittest: the blitter interrupt ran no handler\n"
none_end:
ran:            .ascii  "blittest: the blitter interrupt ran its handler\n"
ran_end:
other:          .ascii  "blittest: SetIntVector gave back another Interrupt\n"
other_end:
back:           .ascii  "blittest: graphics has the blitter interrupt again\n"
back_end:
        .even
