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

| Opens a quiet 320x256 PAL Low Res screen of one plane with vertical bars.
| Its user copper list scrolls the bars by 8 from line 64, repeats rows
| with BPL1MOD -40 from line 128, and changes colour 0 at mid-line from
| line 192. RethinkDisplay shows it through the chip set. Prints
| "ucopfull: shown", waits for a key, closes the screen and returns 0.

        .set    AllocMem, -198
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198
        .set    Input, -54
        .set    Read, -42

        .set    CloseScreen, -66
        .set    RethinkDisplay, -390
        .set    OpenScreenTagList, -612
        .set    SetRGB4, -288

        .set    CBump, -366
        .set    CMove, -372
        .set    CWait, -378
        .set    UCopperListInit, -594

        .set    sc_ViewPort, 44
        .set    sc_BitMap, 184
        .set    vp_UCopIns, 20
        .set    bm_BytesPerRow, 0
        .set    bm_Planes, 8
        .set    UCopList_SIZEOF, 12
        .set    MEMF_PUBLIC_CLEAR, 0x10001

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_DisplayID, 0x80000032
        .set    SA_Quiet, 0x80000038
        .set    TAG_DONE, 0

        .set    BPLCON1, 0x102
        .set    BPL1MOD, 0x108
        .set    COLOR00, 0x180
        .set    BLACK, 0x000
        .set    WHITE, 0xFFF
        .set    RED, 0xF00
        .set    LIST_INS, 8
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the screen, D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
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
| Input first gives the argument line: read it away, so that only a
| Return typed later ends the wait.
        bsr     wait_key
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
        lea     screentags(%pc),%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     fail

        movea.l %a2,%a0
        moveq   #0,%d0
        move.l  #BLACK,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #1,%d0
        move.l  #WHITE,%d1
        bsr     set_pen
        bsr     draw_bars
        bsr     build_list
        beq     fail

        movea.l %a4,%a6
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_shown(%pc),%a0
        bsr     print
        bsr     wait_key
        moveq   #0,%d2
        bra     cleanup

fail:
        lea     err_fail(%pc),%a0
        bsr     print
cleanup:
        move.l  %a2,%d0
        beq.s   1f
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
1:      movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.s   2f
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
2:      move.l  %a4,%d0
        beq.s   3f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
3:      move.l  %a5,%d0
        beq.s   4f
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
4:      move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Sets pen D0 of the screen A0 to the RGB4 value D1.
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

| Plane 0 of the screen: 16-pixel bars in the first 140 rows of 20 words,
| nothing in the rest, which only shows if the rows are not repeated.
draw_bars:
        movem.l %d2-%d4/%a1/%a3,-(%sp)
        lea     sc_BitMap(%a2),%a0
        moveq   #0,%d1
        move.w  bm_BytesPerRow(%a0),%d1
        move.l  bm_Planes(%a0),%a3
        move.w  #255,%d4
1:      movea.l %a3,%a1
        move.w  #0xFFFF,%d2
        cmpi.w  #255-140,%d4
        bhi.s   3f
        moveq   #0,%d2
3:      moveq   #9,%d3
2:      move.w  %d2,(%a1)+
        move.w  #0,(%a1)+
        dbra    %d3,2b
        adda.l  %d1,%a3
        dbra    %d4,1b
        movem.l (%sp)+,%d2-%d4/%a1/%a3
        rts

| Builds the screen's user copper list and points its UCopIns at it.
build_list:
        movem.l %d2-%d4/%a2/%a5,-(%sp)
        movea.l 4.w,%a6
        moveq   #UCopList_SIZEOF,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l %d0,%a5
        move.l  %a5,ucl_ptr
        tst.l   %d0
        beq.s   9f
        movea.l %a3,%a6
        movea.l %a5,%a0
        moveq   #LIST_INS,%d0
        jsr     UCopperListInit(%a6)
        tst.l   %d0
        beq.s   9f
        move.l  %a5,sc_ViewPort+vp_UCopIns(%a2)

        move.w  #64,%d0
        moveq   #0,%d1
        bsr     add_wait
        move.w  #BPLCON1,%d0
        move.w  #0x0088,%d1
        bsr     add_move

        move.w  #128,%d0
        moveq   #0,%d1
        bsr     add_wait
        move.w  #BPL1MOD,%d0
        move.w  #-40,%d1
        bsr     add_move

        move.w  #192,%d0
        move.w  #100,%d1
        bsr     add_wait
        move.w  #COLOR00,%d0
        move.w  #RED,%d1
        bsr     add_move

        move.w  #10000,%d0
        move.w  #255,%d1
        bsr     add_wait
        moveq   #1,%d0
9:      movem.l (%sp)+,%d2-%d4/%a2/%a5
        rts

add_wait:
        movea.l ucl_ptr,%a1
        jsr     CWait(%a6)
        movea.l ucl_ptr,%a1
        jmp     CBump(%a6)

add_move:
        movea.l ucl_ptr,%a1
        jsr     CMove(%a6)
        movea.l ucl_ptr,%a1
        jmp     CBump(%a6)

| Waits until a key is read from the shell's input.
wait_key:
        movem.l %d2-%d3/%a6,-(%sp)
        move.l  #key,%d2
        moveq   #1,%d3
1:      movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,%d1
        beq.s   2f
        jsr     Read(%a6)
        tst.l   %d0
        ble.s   2f
        cmpi.b  #10,key
        bne.s   1b
2:      movem.l (%sp)+,%d2-%d3/%a6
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
msg_shown:      .asciz  "ucopfull: shown\n"
err_fail:       .asciz  "ucopfull: failed\n"
        .even
ucl_ptr:        .long   0
key:            .byte   0
        .even
screentags:
        .long   SA_DisplayID
        .long   0x21000
        .long   SA_Width
        .long   320
        .long   SA_Height
        .long   256
        .long   SA_Depth
        .long   1
        .long   SA_Quiet
        .long   1
        .long   TAG_DONE
        .long   0
