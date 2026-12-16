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


| Opens a quiet 320x200 screen of two planes, sets its four pens and opens
| a borderless backdrop window over it. The window's RastPort must draw
| into the screen's own BitMap; rows 40..159 of the first plane are then
| filled with red through the processor, and the screen is left showing
| for a moment.
|
| Returns 0, or 20 when a library, the screen or the window fails, or the
| window does not draw into the screen's bitmap.

        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198

        .set    CloseWindow, -72
        .set    CloseScreen, -66
        .set    OpenWindowTagList, -606
        .set    OpenScreenTagList, -612

        .set    SetRGB4, -288

        .set    sc_ViewPort, 44
        .set    sc_BitMap, 184
        .set    wd_RPort, 50
        .set    rp_BitMap, 4
        .set    bm_BytesPerRow, 0
        .set    bm_Planes, 8

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_Quiet, 0x80000038

        .set    WA_Left, 0x80000064
        .set    WA_Top, 0x80000065
        .set    WA_Width, 0x80000066
        .set    WA_Height, 0x80000067
        .set    WA_Flags, 0x8000006B
        .set    WA_CustomScreen, 0x80000070

        .set    TAG_DONE, 0
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the screen, D7 = the window, D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        moveq   #0,%d7
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        suba.l  %a4,%a4
        suba.l  %a5,%a5
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     cleanup
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     fail
        lea     gfxname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq     fail

        suba.l  %a0,%a0
        lea     screentags,%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     fail

        movea.l %a2,%a0
        moveq   #0,%d0
        move.l  #0x000,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #1,%d0
        move.l  #0xF00,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #2,%d0
        move.l  #0x0F0,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #3,%d0
        move.l  #0x00F,%d1
        bsr     set_pen

        move.l  %a2,screen_ptr
        suba.l  %a0,%a0
        lea     windowtags,%a1
        movea.l %a4,%a6
        jsr     OpenWindowTagList(%a6)
        move.l  %d0,%d7
        tst.l   %d0
        beq     fail

        movea.l %d7,%a0
        movea.l wd_RPort(%a0),%a0
        move.l  rp_BitMap(%a0),%d0
        lea     sc_BitMap(%a2),%a0
        cmp.l   %a0,%d0
        beq.s   draws_into_screen
        lea     err_wrong(%pc),%a0
        bsr     print
        bra     cleanup

draws_into_screen:
        lea     msg_draws(%pc),%a0
        bsr     print

| Rows 40..159 of plane 0, whole rows, set to 0xFF: pen 1, red.
        lea     sc_BitMap(%a2),%a0
        moveq   #0,%d0
        move.w  bm_BytesPerRow(%a0),%d0
        move.l  bm_Planes(%a0),%a0
        move.l  %d0,%d1
        mulu    #40,%d1
        adda.l  %d1,%a0
        moveq   #120,%d1
        mulu    %d0,%d1
1:      move.b  #0xFF,(%a0)+
        subq.l  #1,%d1
        bne.s   1b

        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_drawn(%pc),%a0
        bsr     print
        move.l  #150,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        moveq   #0,%d2
        bra     cleanup

fail:
        lea     err_fail(%pc),%a0
        bsr     print
cleanup:
        move.l  %d7,%d0
        beq.s   1f
        movea.l %d7,%a0
        movea.l %a4,%a6
        jsr     CloseWindow(%a6)
1:      move.l  %a2,%d0
        beq.s   2f
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
2:      movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.s   3f
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
3:      move.l  %a4,%d0
        beq.s   4f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
4:      move.l  %a5,%d0
        beq.s   5f
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
5:      move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Sets pen D0 of the screen at A0 to the colour 0xRGB in D1.
set_pen:
        movem.l %d2-%d3/%a6,-(%sp)
        lea     sc_ViewPort(%a0),%a0
        move.l  %d1,%d3
        andi.l  #15,%d3
        move.l  %d1,%d2
        lsr.l   #4,%d2
        andi.l  #15,%d2
        lsr.l   #8,%d1
        andi.l  #15,%d1
        movea.l %a3,%a6
        jsr     SetRGB4(%a6)
        movem.l (%sp)+,%d2-%d3/%a6
        rts

| Prints the NUL-terminated string at A0 through dos Write(Output()).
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

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
msg_draws:      .asciz  "directdraw: window draws into the screen's bitmap\n"
msg_drawn:      .asciz  "directdraw: drawn\n"
err_wrong:      .asciz  "directdraw: wrong bitmap\n"
err_fail:       .asciz  "directdraw: cannot open a library, a screen or a window\n"
        .even

        .data
        .even
screentags:
        .long   SA_Width
        .long   320
        .long   SA_Height
        .long   200
        .long   SA_Depth
        .long   2
        .long   SA_Quiet
        .long   1
        .long   TAG_DONE
        .long   0
windowtags:
        .long   WA_CustomScreen
screen_ptr:
        .long   0
        .long   WA_Left
        .long   0
        .long   WA_Top
        .long   0
        .long   WA_Width
        .long   320
        .long   WA_Height
        .long   200
        .long   WA_Flags
        .long   0x31940
        .long   TAG_DONE
        .long   0
