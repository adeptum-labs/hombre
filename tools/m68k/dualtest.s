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

| Opens a quiet 320x256 PAL Low Res screen of depth 2 over a larger bitmap
| of playfield 1 with transparent areas. A larger bitmap of playfield 2
| hangs off the ViewPort's RasInfo, DUALPF is set, and colours 0-3 and
| 9-11 are loaded. It shows the two patterns, scrolls both playfields by
| different amounts, and then shows the same pair as an own View. Each
| picture prints a line and waits for a Return. It restores the screen and
| frees everything before returning 0.
|
| Returns 0, or 20 when a library, memory, the screen or the View fails.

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
        .set    MakeScreen, -378
        .set    RethinkDisplay, -390
        .set    OpenScreenTagList, -612

        .set    LoadRGB4, -192
        .set    InitVPort, -204
        .set    MrgCop, -210
        .set    MakeVPort, -216
        .set    LoadView, -222
        .set    WaitTOF, -270
        .set    InitView, -360
        .set    InitBitMap, -390
        .set    FreeVPortCopLists, -540
        .set    FreeCprList, -564
        .set    GetColorMap, -570
        .set    FreeColorMap, -576

        .set    sc_ViewPort, 44
        .set    v_ViewPort, 0
        .set    v_LOFCprList, 4
        .set    v_Modes, 16
        .set    vp_ColorMap, 4
        .set    vp_DWidth, 24
        .set    vp_DHeight, 26
        .set    vp_Modes, 32
        .set    vp_RasInfo, 36
        .set    ri_Next, 0
        .set    ri_BitMap, 4
        .set    ri_RxOffset, 8
        .set    ri_RyOffset, 10
        .set    bm_Planes, 8
        .set    gb_ActiView, 34
        .set    BitMap_SIZEOF, 40
        .set    RASINFO_SIZE, 12

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_DisplayID, 0x80000032
        .set    SA_Quiet, 0x80000038
        .set    SA_BitMap, 0x8000002E
        .set    TAG_DONE, 0

        .set    PAL_LORES, 0x21000
        .set    DUALPF, 0x0400
        .set    DUALPF_CLEAR_MASK, 0xFBFF
        .set    SCREEN_WIDTH, 320
        .set    SCREEN_HEIGHT, 256
        .set    BITMAP_WIDTH, 352
        .set    BITMAP_HEIGHT, 288
        .set    ROW_BYTES, 44
        .set    PLANE_BYTES, 12672
        .set    PLANES_BYTES, 25344
        .set    BITMAP_ALLOC, 25384
        .set    CELLS_PER_ROW, 44
        .set    PF1_RX, 16
        .set    PF1_RY, 8
        .set    PF2_RX, 8
        .set    PF2_RY, 16
        .set    COLOUR_COUNT, 12

        .set    BLACK, 0x000
        .set    RED, 0xF00
        .set    GREEN, 0x0F0
        .set    BLUE, 0x00F
        .set    YELLOW, 0xFF0
        .set    MAGENTA, 0xF0F
        .set    CYAN, 0x0FF

        .set    MEMF_CHIP, 2
        .set    MEMF_PUBLIC, 1
        .set    MEMF_CHIP_CLEAR, 0x10002
        .set    MEMF_PUBLIC_CLEAR, 0x10001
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

| A larger first bitmap, which the screen's ViewPort shows.
        move.l  #BITMAP_ALLOC,%d0
        move.l  #MEMF_CHIP_CLEAR,%d1
        movea.l 4.w,%a6
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.w   fail
        lea     first_mem(%pc),%a0
        move.l  %d0,(%a0)
        addi.l  #PLANES_BYTES,%d0
        lea     first_bitmap(%pc),%a0
        move.l  %d0,(%a0)
        movea.l %d0,%a0
        moveq   #2,%d0
        move.l  #BITMAP_WIDTH,%d1
        move.l  #BITMAP_HEIGHT,%d2
        movea.l %a3,%a6
        jsr     InitBitMap(%a6)
        lea     first_bitmap(%pc),%a0
        movea.l (%a0),%a0
        lea     first_mem(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,bm_Planes(%a0)
        lea     PLANE_BYTES(%a1),%a1
        move.l  %a1,bm_Planes+4(%a0)

| The quiet PAL Low Res screen, over that bitmap.
        lea     screentags_bitmap(%pc),%a0
        lea     first_bitmap(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,(%a0)
        suba.l  %a0,%a0
        lea     screentags(%pc),%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.w   fail
        move.l  sc_ViewPort+vp_ColorMap(%a2),%d0
        lea     screen_map_old(%pc),%a0
        move.l  %d0,(%a0)

| Playfield 1: value 0 is transparent, 1, 2 and 3 show.
        lea     first_bitmap(%pc),%a0
        movea.l (%a0),%a0
        lea     grid1(%pc),%a1
        bsr.w   fill_bitmap

| The second bitmap and its RasInfo.
        move.l  #BITMAP_ALLOC,%d0
        move.l  #MEMF_CHIP_CLEAR,%d1
        movea.l 4.w,%a6
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.w   fail
        lea     second_mem(%pc),%a0
        move.l  %d0,(%a0)
        addi.l  #PLANES_BYTES,%d0
        lea     second_bitmap(%pc),%a0
        move.l  %d0,(%a0)
        movea.l %d0,%a0
        moveq   #2,%d0
        move.l  #BITMAP_WIDTH,%d1
        move.l  #BITMAP_HEIGHT,%d2
        movea.l %a3,%a6
        jsr     InitBitMap(%a6)
        lea     second_bitmap(%pc),%a0
        movea.l (%a0),%a0
        lea     second_mem(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,bm_Planes(%a0)
        lea     PLANE_BYTES(%a1),%a1
        move.l  %a1,bm_Planes+4(%a0)
        lea     grid2(%pc),%a1
        bsr.w   fill_bitmap
        moveq   #RASINFO_SIZE,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        movea.l 4.w,%a6
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.w   fail
        lea     second_ras(%pc),%a0
        move.l  %d0,(%a0)
        movea.l %d0,%a0
        clr.l   ri_Next(%a0)
        lea     second_bitmap(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,ri_BitMap(%a0)
        clr.w   ri_RxOffset(%a0)
        clr.w   ri_RyOffset(%a0)

| The screen shows both playfields, unscrolled at first.
        move.l  sc_ViewPort+vp_RasInfo(%a2),%a0
        clr.w   ri_RxOffset(%a0)
        clr.w   ri_RyOffset(%a0)
        lea     second_ras(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,ri_Next(%a0)
        ori.w   #DUALPF,sc_ViewPort+vp_Modes(%a2)

| A ColorMap large enough for playfield 2's colours at 9-11.
        moveq   #16,%d0
        movea.l %a3,%a6
        jsr     GetColorMap(%a6)
        tst.l   %d0
        beq.w   fail
        lea     screen_map_new(%pc),%a0
        move.l  %d0,(%a0)
        move.l  %d0,sc_ViewPort+vp_ColorMap(%a2)
        lea     sc_ViewPort(%a2),%a0
        lea     colours(%pc),%a1
        moveq   #COLOUR_COUNT,%d0
        movea.l %a3,%a6
        jsr     LoadRGB4(%a6)

        movea.l %a4,%a6
        movea.l %a2,%a0
        jsr     MakeScreen(%a6)
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_first(%pc),%a0
        bsr.w   print
        bsr.w   wait_key

| Each playfield scrolls differently; playfield 2's 8 is not a multiple
| of 16.
        move.l  sc_ViewPort+vp_RasInfo(%a2),%a0
        move.w  #PF1_RX,ri_RxOffset(%a0)
        move.w  #PF1_RY,ri_RyOffset(%a0)
        lea     second_ras(%pc),%a1
        movea.l (%a1),%a1
        move.w  #PF2_RX,ri_RxOffset(%a1)
        move.w  #PF2_RY,ri_RyOffset(%a1)
        movea.l %a4,%a6
        movea.l %a2,%a0
        jsr     MakeScreen(%a6)
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_scroll(%pc),%a0
        bsr.w   print
        bsr.w   wait_key

| The same scrolled pair as an own View.
        move.l  gb_ActiView(%a3),%d0
        lea     oldview(%pc),%a0
        move.l  %d0,(%a0)
        lea     view(%pc),%a1
        movea.l %a3,%a6
        jsr     InitView(%a6)
        lea     vp(%pc),%a0
        jsr     InitVPort(%a6)
        lea     own_ras(%pc),%a0
        lea     second_ras(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,ri_Next(%a0)
        lea     first_bitmap(%pc),%a1
        movea.l (%a1),%a1
        move.l  %a1,ri_BitMap(%a0)
        move.w  #PF1_RX,ri_RxOffset(%a0)
        move.w  #PF1_RY,ri_RyOffset(%a0)
        lea     view(%pc),%a1
        lea     vp(%pc),%a0
        move.l  %a0,v_ViewPort(%a1)
        clr.w   v_Modes(%a1)
        move.w  #SCREEN_WIDTH,vp_DWidth(%a0)
        move.w  #SCREEN_HEIGHT,vp_DHeight(%a0)
        move.w  #DUALPF,vp_Modes(%a0)
        lea     own_ras(%pc),%a1
        move.l  %a1,vp_RasInfo(%a0)
        moveq   #16,%d0
        movea.l %a3,%a6
        jsr     GetColorMap(%a6)
        tst.l   %d0
        beq.w   fail
        lea     own_map(%pc),%a0
        move.l  %d0,(%a0)
        lea     vp(%pc),%a1
        move.l  %d0,vp_ColorMap(%a1)
        lea     vp(%pc),%a0
        lea     colours(%pc),%a1
        moveq   #COLOUR_COUNT,%d0
        movea.l %a3,%a6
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
        lea     own_shown(%pc),%a0
        move.l  #1,(%a0)
        jsr     WaitTOF(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_view(%pc),%a0
        bsr.w   print
        bsr.w   wait_key
        moveq   #0,%d6
        bra.w   cleanup

fail:
        lea     err_fail(%pc),%a0
        bsr.w   print

cleanup:
| Put the View that was active before the own View back first.
        lea     own_shown(%pc),%a0
        move.l  (%a0),%d0
        beq.w   no_own_shown
        move.l  %a3,%d0
        beq.w   no_own_shown
        movea.l %a3,%a6
        lea     oldview(%pc),%a0
        move.l  (%a0),%d0
        beq.w   no_old_view
        movea.l %d0,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
no_old_view:
        lea     own_shown(%pc),%a0
        clr.l   (%a0)
no_own_shown:
        move.l  %a3,%d0
        beq.w   no_own_resources
        movea.l %a3,%a6
        lea     vp(%pc),%a0
        jsr     FreeVPortCopLists(%a6)
        lea     view(%pc),%a0
        move.l  v_LOFCprList(%a0),%d0
        beq.w   no_own_cpr
        movea.l %d0,%a0
        jsr     FreeCprList(%a6)
no_own_cpr:
        lea     own_map(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_own_map
        movea.l %a1,%a0
        jsr     FreeColorMap(%a6)
        lea     own_map(%pc),%a0
        clr.l   (%a0)
no_own_map:
        lea     vp(%pc),%a0
        clr.l   vp_ColorMap(%a0)
no_own_resources:
        lea     own_ras(%pc),%a0
        clr.l   ri_Next(%a0)
        clr.l   ri_BitMap(%a0)

| Restore the screen before closing it: no next playfield, no DUALPF, its
| own ColorMap and unscrolled offsets again.
        move.l  %a2,%d0
        beq.w   no_screen
        move.l  sc_ViewPort+vp_RasInfo(%a2),%a0
        move.l  %a0,%d0
        beq.w   no_screen_ras
        clr.l   ri_Next(%a0)
        clr.w   ri_RxOffset(%a0)
        clr.w   ri_RyOffset(%a0)
no_screen_ras:
        andi.w  #DUALPF_CLEAR_MASK,sc_ViewPort+vp_Modes(%a2)
        lea     screen_map_old(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_old_screen_map
        move.l  %a1,sc_ViewPort+vp_ColorMap(%a2)
no_old_screen_map:
        move.l  %a4,%d0
        beq.w   no_screen_rethink
        movea.l %a4,%a6
        movea.l %a2,%a0
        jsr     MakeScreen(%a6)
        jsr     RethinkDisplay(%a6)
        move.l  %a5,%d0
        beq.w   no_screen_delay
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
no_screen_delay:
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        move.l  %a5,%d0
        beq.w   no_screen_rethink
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
no_screen_rethink:
no_screen:
        move.l  %a3,%d0
        beq.w   no_graphics_free
        movea.l %a3,%a6
        lea     screen_map_new(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_new_screen_map
        movea.l %a1,%a0
        jsr     FreeColorMap(%a6)
        lea     screen_map_new(%pc),%a0
        clr.l   (%a0)
no_new_screen_map:
no_graphics_free:
        movea.l 4.w,%a6
        lea     second_ras(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_second_ras
        moveq   #RASINFO_SIZE,%d0
        jsr     FreeMem(%a6)
        lea     second_ras(%pc),%a0
        clr.l   (%a0)
no_second_ras:
        lea     second_mem(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_second_bitmap
        move.l  #BITMAP_ALLOC,%d0
        jsr     FreeMem(%a6)
        lea     second_mem(%pc),%a0
        clr.l   (%a0)
        lea     second_bitmap(%pc),%a0
        clr.l   (%a0)
no_second_bitmap:
        lea     first_mem(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_first_bitmap
        move.l  #BITMAP_ALLOC,%d0
        jsr     FreeMem(%a6)
        lea     first_mem(%pc),%a0
        clr.l   (%a0)
        lea     first_bitmap(%pc),%a0
        clr.l   (%a0)
no_first_bitmap:
        movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.w   no_graphics_lib
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
no_graphics_lib:
        move.l  %a4,%d0
        beq.w   no_intuition_lib
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
no_intuition_lib:
        move.l  %a5,%d0
        beq.w   no_dos_lib
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
no_dos_lib:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Fills the 352x288 depth 2 bitmap at A0 with 8x8 cells of the 4x4 grid
| of two-bit values at A1, repeated over the bitmap.
fill_bitmap:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        move.l  bm_Planes(%a0),%a3
        move.l  bm_Planes+4(%a0),%a4
        lea     masks0(%pc),%a5
        lea     masks1(%pc),%a6
        moveq   #0,%d2
        move.w  #BITMAP_HEIGHT,%d7
row_loop:
        move.l  %d2,%d4
        lsr.l   #3,%d4
        andi.l  #3,%d4
        lsl.l   #2,%d4
        lea     (%a1,%d4.w),%a0
        moveq   #0,%d3
cell_loop:
        move.l  %d3,%d6
        andi.l  #3,%d6
        moveq   #0,%d5
        move.b  (%a0,%d6.w),%d5
        moveq   #0,%d6
        move.b  (%a5,%d5.w),%d6
        move.b  %d6,(%a3)+
        moveq   #0,%d6
        move.b  (%a6,%d5.w),%d6
        move.b  %d6,(%a4)+
        addq.l  #1,%d3
        cmpi.l  #CELLS_PER_ROW,%d3
        bne.w   cell_loop
        addq.l  #1,%d2
        cmp.w   %d7,%d2
        bne.w   row_loop
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Waits until a Return is read from the shell's input.
wait_key:
        movem.l %d2-%d3/%a6,-(%sp)
        move.l  #key,%d2
        moveq   #1,%d3
1:      movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,%d1
        beq.w   2f
        jsr     Read(%a6)
        tst.l   %d0
        ble.w   2f
        cmpi.b  #10,key
        bne.w   1b
2:      movem.l (%sp)+,%d2-%d3/%a6
        rts

| Prints the NUL-terminated string at A0 through dos Write(Output()).
print:
        movem.l %d2-%d3/%a2/%a6,-(%sp)
        movea.l %a0,%a2
        moveq   #0,%d3
1:      tst.b   (%a0)+
        beq.w   2f
        addq.l  #1,%d3
        bra.w   1b
2:      movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        move.l  %a2,%d2
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a2/%a6
        rts

        .even
colours:
        .word   BLACK, RED, GREEN, BLUE, BLACK, BLACK, BLACK, BLACK, BLACK
        .word   YELLOW, MAGENTA, CYAN
grid1:
        .byte   1, 0, 2, 3
        .byte   3, 0, 0, 0
        .byte   2, 1, 2, 3
        .byte   0, 3, 1, 0
grid2:
        .byte   0, 2, 1, 3
        .byte   1, 0, 3, 1
        .byte   0, 1, 0, 2
        .byte   2, 0, 3, 1
masks0:
        .byte   0x00, 0xFF, 0x00, 0xFF
masks1:
        .byte   0x00, 0x00, 0xFF, 0xFF
        .even
oldview:        .long   0
first_mem:      .long   0
first_bitmap:   .long   0
second_mem:     .long   0
second_bitmap:  .long   0
second_ras:     .long   0
screen_map_old: .long   0
screen_map_new: .long   0
own_map:        .long   0
own_shown:      .long   0
view:           .long   0, 0, 0, 0, 0
vp:             .long   0, 0, 0, 0, 0, 0, 0, 0, 0, 0
own_ras:        .long   0, 0, 0
key:            .byte   0
        .even
dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
msg_first:      .asciz  "dualtest: first\n"
msg_scroll:     .asciz  "dualtest: scrolled\n"
msg_view:       .asciz  "dualtest: view\n"
err_fail:       .asciz  "dualtest: failed\n"
        .even
screentags:
        .long   SA_DisplayID
        .long   PAL_LORES
        .long   SA_Width
        .long   SCREEN_WIDTH
        .long   SA_Height
        .long   SCREEN_HEIGHT
        .long   SA_Depth
        .long   2
        .long   SA_Quiet
        .long   1
        .long   SA_BitMap
screentags_bitmap:
        .long   0
        .long   TAG_DONE
        .long   0
