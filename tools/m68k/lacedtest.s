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

| Opens a 640x512 PAL High Res Laced screen with single-pixel horizontal
| lines on odd rows and a user copper list that writes INTREQ, shows it,
| prints "lacedtest: screen" and waits for a Return. It then closes the
| screen, makes the same lines as an own laced View with graphics.library,
| shows it with LoadView, prints "lacedtest: view" and waits for a Return,
| gives the display back and frees all it took.
|
| Returns 0, or 20 when a library, the screen, the View or memory fails.

        .set    AllocMem, -198
        .set    FreeMem, -210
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

        .set    LoadRGB4, -192
        .set    InitVPort, -204
        .set    MrgCop, -210
        .set    MakeVPort, -216
        .set    LoadView, -222
        .set    WaitTOF, -270
        .set    InitView, -360
        .set    CBump, -366
        .set    CMove, -372
        .set    CWait, -378
        .set    InitBitMap, -390
        .set    AllocRaster, -492
        .set    FreeRaster, -498
        .set    FreeVPortCopLists, -540
        .set    FreeCprList, -564
        .set    GetColorMap, -570
        .set    FreeColorMap, -576
        .set    UCopperListInit, -594

        .set    sc_ViewPort, 44
        .set    sc_BitMap, 184
        .set    v_ViewPort, 0
        .set    v_LOFCprList, 4
        .set    v_Modes, 16
        .set    vp_ColorMap, 4
        .set    vp_UCopIns, 20
        .set    vp_DWidth, 24
        .set    vp_DHeight, 26
        .set    vp_Modes, 32
        .set    vp_RasInfo, 36
        .set    ri_BitMap, 4
        .set    ri_RxOffset, 8
        .set    ri_RyOffset, 10
        .set    bm_BytesPerRow, 0
        .set    bm_Planes, 8
        .set    gb_ActiView, 34
        .set    UCopList_SIZEOF, 12
        .set    MEMF_PUBLIC_CLEAR, 0x10001

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_DisplayID, 0x80000032
        .set    SA_Quiet, 0x80000038
        .set    TAG_DONE, 0

        .set    INTREQ, 0x09C
        .set    HIRES, 0x8000
        .set    LACE, 0x0004
        .set    PAL_HIRES_LACE, 0x29004
        .set    BLACK, 0x000
        .set    WHITE, 0xFFF
        .set    LINES, 512
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the screen, D6 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d6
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
        beq.w   cleanup
| Input first gives the argument line: read it away, so that only a
| Return typed later ends a wait.
        bsr.w   wait_key
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq.w   fail
        lea     gfxname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq.w   fail

| The laced screen, with its user copper list that the table cannot hold.
        suba.l  %a0,%a0
        lea     screentags(%pc),%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.w   fail
        lea     sc_ViewPort(%a2),%a0
        lea     black_white(%pc),%a1
        moveq   #2,%d0
        movea.l %a3,%a6
        jsr     LoadRGB4(%a6)
        lea     sc_BitMap(%a2),%a0
        bsr.w   draw_lines
        bsr.w   build_user_list
        tst.l   %d0
        beq.w   fail
        movea.l %a4,%a6
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_screen(%pc),%a0
        bsr.w   print
        bsr.w   wait_key
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)

| The same picture as an own laced View, shown with LoadView.
        move.l  gb_ActiView(%a3),%d0
        lea     oldview(%pc),%a0
        move.l  %d0,(%a0)
        lea     view(%pc),%a1
        movea.l %a3,%a6
        jsr     InitView(%a6)
        lea     vp(%pc),%a0
        jsr     InitVPort(%a6)
        lea     bitmap(%pc),%a0
        moveq   #1,%d0
        move.l  #640,%d1
        move.l  #LINES,%d2
        jsr     InitBitMap(%a6)
        move.l  #640,%d0
        move.l  #LINES,%d1
        jsr     AllocRaster(%a6)
        tst.l   %d0
        beq.w   fail
        lea     bitmap(%pc),%a1
        move.l  %d0,bm_Planes(%a1)
        lea     bitmap(%pc),%a0
        bsr.w   draw_lines
        moveq   #2,%d0
        movea.l %a3,%a6
        jsr     GetColorMap(%a6)
        tst.l   %d0
        beq.w   fail
        lea     vp(%pc),%a1
        move.l  %d0,vp_ColorMap(%a1)

        lea     ras(%pc),%a0
        clr.l   (%a0)
        lea     bitmap(%pc),%a1
        move.l  %a1,ri_BitMap(%a0)
        clr.w   ri_RxOffset(%a0)
        clr.w   ri_RyOffset(%a0)
        lea     vp(%pc),%a1
        move.l  %a0,vp_RasInfo(%a1)
        move.w  #640,vp_DWidth(%a1)
        move.w  #LINES,vp_DHeight(%a1)
        move.w  #HIRES+LACE,vp_Modes(%a1)
        lea     view(%pc),%a0
        move.l  %a1,v_ViewPort(%a0)
        move.w  #HIRES+LACE,v_Modes(%a0)
        lea     vp(%pc),%a0
        lea     black_white(%pc),%a1
        moveq   #2,%d0
        jsr     LoadRGB4(%a6)
        lea     view(%pc),%a0
        lea     vp(%pc),%a1
        jsr     MakeVPort(%a6)
        tst.l   %d0
        bne.w   fail
        lea     view(%pc),%a1
        jsr     MrgCop(%a6)
        tst.l   %d0
        bne.w   fail
        lea     view(%pc),%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_view(%pc),%a0
        bsr.w   print
        bsr.w   wait_key

        movea.l %a3,%a6
        lea     oldview(%pc),%a0
        movea.l (%a0),%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        lea     vp(%pc),%a0
        jsr     FreeVPortCopLists(%a6)
        lea     view(%pc),%a0
        move.l  v_LOFCprList(%a0),%d0
        beq.s   no_cpr
        movea.l %d0,%a0
        jsr     FreeCprList(%a6)
no_cpr:
        lea     vp(%pc),%a0
        move.l  vp_ColorMap(%a0),%d0
        beq.s   no_cmap
        movea.l %d0,%a0
        jsr     FreeColorMap(%a6)
no_cmap:
        lea     bitmap(%pc),%a0
        move.l  bm_Planes(%a0),%d0
        beq.s   no_plane
        movea.l %d0,%a0
        move.l  #640,%d0
        move.l  #LINES,%d1
        jsr     FreeRaster(%a6)
no_plane:
        moveq   #0,%d6
        bra.w   cleanup

fail:
        lea     err_fail(%pc),%a0
        bsr.w   print
cleanup:
        move.l  %a2,%d0
        beq.w   no_screen
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
no_screen:
        movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.w   no_graphics
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
no_graphics:
        move.l  %a4,%d0
        beq.w   no_intuition
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
no_intuition:
        move.l  %a5,%d0
        beq.w   no_dos
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
no_dos:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Fills the odd rows of the 640x512 bitmap at A0 with set bits and its even
| rows with clear ones: single-pixel horizontal lines.
draw_lines:
        movem.l %d2-%d4/%a0/%a2,-(%sp)
        movea.l %a0,%a2
        move.w  bm_BytesPerRow(%a2),%d1
        move.l  bm_Planes(%a2),%a0
        move.w  #LINES,%d2
        moveq   #0,%d3
row_loop:
        move.w  %d1,%d4
        lsr.w   #1,%d4
        subq.w  #1,%d4
        moveq   #0,%d0
        btst    #0,%d3
        beq.s   row_fill
        move.w  #0xFFFF,%d0
row_fill:
        move.w  %d0,(%a0)+
        dbra    %d4,row_fill
        addq.w  #1,%d3
        cmp.w   %d2,%d3
        bne.s   row_loop
        movem.l (%sp)+,%d2-%d4/%a0/%a2
        rts

| The screen's user copper list: wait for row 0, write INTREQ with 0, end.
| D0 is 1 on success and 0 on failure.
build_user_list:
        movem.l %d2/%a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #UCopList_SIZEOF,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        move.l  %d0,%d2
        tst.l   %d0
        beq.w   user_fail
        movea.l %a3,%a6
        movea.l %d2,%a0
        moveq   #4,%d0
        jsr     UCopperListInit(%a6)
        tst.l   %d0
        beq.w   user_free
        move.l  %d2,sc_ViewPort+vp_UCopIns(%a2)
        movea.l %d2,%a1
        moveq   #0,%d0
        moveq   #0,%d1
        jsr     CWait(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        movea.l %d2,%a1
        move.l  #INTREQ,%d0
        moveq   #0,%d1
        jsr     CMove(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        movea.l %d2,%a1
        move.l  #10000,%d0
        move.l  #255,%d1
        jsr     CWait(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        moveq   #1,%d0
        bra.w   user_done
user_free:
        movea.l 4.w,%a6
        movea.l %d2,%a1
        moveq   #UCopList_SIZEOF,%d0
        jsr     FreeMem(%a6)
user_fail:
        moveq   #0,%d0
user_done:
        movem.l (%sp)+,%d2/%a6
        rts

| Waits until a Return is read from the shell's input.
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

        .even
oldview:        .long   0
view:           .long   0, 0, 0, 0, 0
vp:             .long   0, 0, 0, 0, 0, 0, 0, 0, 0, 0
ras:            .long   0, 0, 0
bitmap:         .long   0, 0, 0, 0, 0, 0, 0, 0, 0, 0
black_white:    .word   BLACK, WHITE
key:            .byte   0
        .even
dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
msg_screen:     .asciz  "lacedtest: screen\n"
msg_view:       .asciz  "lacedtest: view\n"
err_fail:       .asciz  "lacedtest: failed\n"
        .even
screentags:
        .long   SA_DisplayID
        .long   PAL_HIRES_LACE
        .long   SA_Width
        .long   640
        .long   SA_Height
        .long   LINES
        .long   SA_Depth
        .long   1
        .long   SA_Quiet
        .long   1
        .long   TAG_DONE
        .long   0
