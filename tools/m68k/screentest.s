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


| Opens two screens, red behind and blue in front, moves the front one 200
| rows down and prints where it went. Then it swaps two buffers of the
| front screen 20 times, filling one yellow and the other green, waiting
| each time until the bitmap left may be drawn into, and prints the swaps
| made. Last it moves the screen back to the top, prints where it went
| and closes everything. With an argument starting with r both screens
| are 1280x800 in 24 bits, in the mode cybergraphics.library finds. An
| argument holding an h waits for a Return key after each of the two
| prints instead of a short delay.
|
| Returns 0, or 20 when a library, the mode, a screen or a buffer fails.

        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    RawDoFmt, -522
        .set    GetMsg, -372
        .set    WaitPort, -384
        .set    CreateMsgPort, -666
        .set    DeleteMsgPort, -672

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198
        .set    Input, -54
        .set    Read, -42

        .set    CloseScreen, -66
        .set    MoveScreen, -162
        .set    OpenScreenTagList, -612
        .set    AllocScreenBuffer, -768
        .set    FreeScreenBuffer, -774
        .set    ChangeScreenBuffer, -780
        .set    ScreenPosition, -792

        .set    InitRastPort, -198
        .set    SetRast, -234
        .set    SetRGB4, -288

        .set    BestCModeIDTagList, -60

        .set    sc_TopEdge, 10
        .set    sc_ViewPort, 44
        .set    sc_RastPort, 84
        .set    rp_BitMap, 4
        .set    sb_BitMap, 0
        .set    sb_DBufInfo, 4
        .set    dbi_SafeMessage, 8
        .set    mn_ReplyPort, 14

        .set    SB_SCREEN_BITMAP, 1
        .set    SB_COPY_BITMAP, 2
        .set    SPOS_ABSOLUTE, 1

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_Title, 0x80000028
        .set    SA_DisplayID, 0x80000032
        .set    TAG_IGNORE, 1
        .set    CYBRBIDTG_Depth, 0x80050000
        .set    CYBRBIDTG_NominalWidth, 0x80050001
        .set    CYBRBIDTG_NominalHeight, 0x80050002
        .set    INVALID_ID, 0xFFFFFFFF

        .set    FRAMES, 20
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the front screen, D7 = the screen behind, D5 = the frame,
| D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        moveq   #0,%d7
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        suba.l  %a4,%a4
        move.l  %d0,%d1
        beq.s   3f
        cmpi.b  #0x72,(%a0)
        bne.s   1f
        st      want_rtg
1:      movea.l %a0,%a1
2:      cmpi.b  #0x68,(%a1)+
        bne.s   4f
        st      hold
4:      subq.l  #1,%d1
        bne.s   2b
3:      movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done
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
| Input first gives the argument line: read it away, so that only a
| Return typed later ends a pause.
        tst.b   hold
        beq.s   5f
        bsr     pause
5:      tst.b   want_rtg
        beq.s   open_screens
        bsr     use_rtg_mode
        tst.l   %d0
        beq     fail

open_screens:
        lea     title_back(%pc),%a0
        bsr     open_screen
        move.l  %d0,%d7
        beq     fail
        movea.l %d7,%a0
        moveq   #0,%d0
        move.l  #0xF00,%d1
        bsr     set_pen
        movea.l %d7,%a1
        lea     sc_RastPort(%a1),%a1
        moveq   #0,%d0
        movea.l %a3,%a6
        jsr     SetRast(%a6)
        lea     title_front(%pc),%a0
        bsr     open_screen
        movea.l %d0,%a2
        tst.l   %d0
        beq     fail
        movea.l %a2,%a0
        moveq   #0,%d0
        move.l  #0x00F,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #1,%d0
        move.l  #0x0F0,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #2,%d0
        move.l  #0xFF0,%d1
        bsr     set_pen
        lea     sc_RastPort(%a2),%a1
        moveq   #0,%d0
        movea.l %a3,%a6
        jsr     SetRast(%a6)

| 200 rows down: the screen behind shows above.
        movea.l %a2,%a0
        moveq   #0,%d0
        move.l  #200,%d1
        movea.l %a4,%a6
        jsr     MoveScreen(%a6)
        move.w  sc_TopEdge(%a2),%d5
        ext.l   %d5
        lea     fmt_moved(%pc),%a0
        bsr     print_long
        bsr     pause

| The screen's own bitmap and a copy of it, both replying to one port.
        movea.l %a2,%a0
        suba.l  %a1,%a1
        moveq   #SB_SCREEN_BITMAP,%d0
        movea.l %a4,%a6
        jsr     AllocScreenBuffer(%a6)
        move.l  %d0,buffer_own
        beq     fail_buffers
        movea.l %a2,%a0
        suba.l  %a1,%a1
        moveq   #SB_COPY_BITMAP,%d0
        jsr     AllocScreenBuffer(%a6)
        move.l  %d0,buffer_copy
        beq     fail_buffers
        movea.l 4.w,%a6
        jsr     CreateMsgPort(%a6)
        move.l  %d0,port
        beq     fail_buffers
        movea.l buffer_own,%a0
        movea.l sb_DBufInfo(%a0),%a0
        move.l  %d0,dbi_SafeMessage+mn_ReplyPort(%a0)
        movea.l buffer_copy,%a0
        movea.l sb_DBufInfo(%a0),%a0
        move.l  %d0,dbi_SafeMessage+mn_ReplyPort(%a0)
        lea     rastport,%a1
        movea.l %a3,%a6
        jsr     InitRastPort(%a6)

| Even frames fill the copy yellow, odd ones the screen's own bitmap
| green; each is shown, then the program waits until the bitmap left may
| be drawn into. The last frame shows green.
        moveq   #0,%d5
frame:
        move.l  buffer_copy,%d0
        moveq   #2,%d6
        btst    #0,%d5
        beq.s   1f
        move.l  buffer_own,%d0
        moveq   #1,%d6
1:      move.l  %d0,current
        movea.l %d0,%a0
        lea     rastport,%a1
        move.l  sb_BitMap(%a0),rp_BitMap(%a1)
        move.l  %d6,%d0
        movea.l %a3,%a6
        jsr     SetRast(%a6)
        movea.l %a2,%a0
        movea.l current,%a1
        movea.l %a4,%a6
        jsr     ChangeScreenBuffer(%a6)
        tst.l   %d0
        beq.s   2f
        addq.l  #1,swaps
        movea.l port,%a0
        movea.l 4.w,%a6
        jsr     WaitPort(%a6)
        movea.l port,%a0
        jsr     GetMsg(%a6)
2:      addq.l  #1,%d5
        cmpi.l  #FRAMES,%d5
        bne     frame
        move.l  swaps,%d5
        lea     fmt_swaps(%pc),%a0
        bsr     print_long
        bsr     pause

| Back to the top.
        movea.l %a2,%a0
        moveq   #SPOS_ABSOLUTE,%d0
        moveq   #0,%d1
        moveq   #0,%d2
        moveq   #0,%d3
        moveq   #0,%d4
        movea.l %a4,%a6
        jsr     ScreenPosition(%a6)
        move.w  sc_TopEdge(%a2),%d5
        ext.l   %d5
        lea     fmt_top(%pc),%a0
        bsr     print_long
        moveq   #0,%d2
        bra.s   free_buffers

fail_buffers:
        lea     err_buffers(%pc),%a0
        bsr     print
free_buffers:
        movea.l %a2,%a0
        movea.l buffer_copy,%a1
        movea.l %a4,%a6
        jsr     FreeScreenBuffer(%a6)
        movea.l %a2,%a0
        movea.l buffer_own,%a1
        jsr     FreeScreenBuffer(%a6)
        move.l  port,%d0
        beq.s   close_screens
        movea.l %d0,%a0
        movea.l 4.w,%a6
        jsr     DeleteMsgPort(%a6)
        bra.s   close_screens

fail:
        lea     err_fail(%pc),%a0
        bsr     print
close_screens:
        move.l  %a2,%d0
        beq.s   1f
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
1:      tst.l   %d7
        beq.s   close_libs
        movea.l %d7,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
close_libs:
        movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.s   1f
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
1:      move.l  %a4,%d0
        beq.s   2f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
2:      movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Opens a screen titled by the string at A0 with screentags. D0 = the
| screen, 0 when it does not open.
open_screen:
        move.l  %a6,-(%sp)
        move.l  %a0,title_tag
        suba.l  %a0,%a0
        lea     screentags,%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l (%sp)+,%a6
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

| Asks cybergraphics.library for the 24-bit mode nearest 1280x800 and has
| screentags open both screens in it at that size. D0 = the mode, 0 for
| none.
use_rtg_mode:
        movem.l %a2/%a6,-(%sp)
        movea.l 4.w,%a6
        lea     cgxname(%pc),%a1
        moveq   #41,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.s   2f
        lea     modetags,%a0
        movea.l %a2,%a6
        jsr     BestCModeIDTagList(%a6)
        move.l  %d0,-(%sp)
        movea.l %a2,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)
        move.l  (%sp)+,%d0
        cmpi.l  #INVALID_ID,%d0
        beq.s   2f
        move.l  #SA_DisplayID,mode_tag
        move.l  %d0,mode_tag+4
        move.l  #1280,width_tag
        move.l  #800,height_tag
        move.l  #24,depth_tag
        bra.s   3f
2:      moveq   #0,%d0
3:      movem.l (%sp)+,%a2/%a6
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

| Formats A0 with the long in D5 through exec RawDoFmt and prints it.
print_long:
        movem.l %a2-%a3/%a6,-(%sp)
        lea     -64(%sp),%sp
        move.l  %d5,-(%sp)
        movea.l %sp,%a1
        lea     putch(%pc),%a2
        lea     4(%sp),%a3
        movea.l 4.w,%a6
        jsr     RawDoFmt(%a6)
        lea     4(%sp),%sp
        movea.l %sp,%a0
        bsr     print
        lea     64(%sp),%sp
        movem.l (%sp)+,%a2-%a3/%a6
        rts

putch:
        move.b  %d0,(%a3)+
        rts

| Waits two seconds, or with hold for a Return key read from the input
| of the shell that started this program.
pause:
        movea.l %a5,%a6
        tst.b   hold
        bne.s   1f
        move.l  #100,%d1
        jsr     Delay(%a6)
        rts
1:      movem.l %d2-%d3,-(%sp)
2:      jsr     Input(%a6)
        move.l  %d0,%d1
        beq.s   3f
        move.l  #key,%d2
        moveq   #1,%d3
        jsr     Read(%a6)
        tst.l   %d0
        ble.s   3f
        cmpi.b  #10,key
        bne.s   2b
3:      movem.l (%sp)+,%d2-%d3
        rts

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
cgxname:        .asciz  "cybergraphics.library"
title_back:     .asciz  "screentest behind"
title_front:    .asciz  "screentest"
fmt_moved:      .asciz  "screentest: moved to %ld\n"
fmt_swaps:      .asciz  "screentest: swapped %ld\n"
fmt_top:        .asciz  "screentest: back to %ld\n"
err_fail:       .asciz  "screentest: cannot open a library, the mode or a screen\n"
err_buffers:    .asciz  "screentest: cannot make the buffers\n"
        .even

        .data
        .even
modetags:
        .long   CYBRBIDTG_Depth, 24
        .long   CYBRBIDTG_NominalWidth, 1280
        .long   CYBRBIDTG_NominalHeight, 800
        .long   0, 0
screentags:
        .long   SA_Title
title_tag:
        .long   0
        .long   SA_Width
width_tag:
        .long   640
        .long   SA_Height
height_tag:
        .long   400
        .long   SA_Depth
depth_tag:
        .long   2
mode_tag:
        .long   TAG_IGNORE, 0
        .long   0, 0
buffer_own:     .long   0
buffer_copy:    .long   0
port:           .long   0
current:        .long   0
swaps:          .long   0
rastport:       .space  100
want_rtg:       .byte   0
hold:           .byte   0
key:            .byte   0
        .even
