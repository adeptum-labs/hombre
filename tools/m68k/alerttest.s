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

| Opens a 640x200 High Res screen of four colours and reads the pen at
| 400,4, inside its title bar. A borderless backdrop window over all of
| the screen, filled with pen 3, leaves the bar in front of it. Then
| ViewPortAddress must give the screen's ViewPort, ShowTitle FALSE must
| clear SHOWTITLE in the screen's flags and show pen 3 at 400,4, and
| ShowTitle TRUE must set the flag and show the bar's pen again; a line
| is printed for each check that passes. Last it closes the window and
| the screen, shows a recovery alert and prints the answer.
|
| Returns 0 when every check passed and the left button answered the
| alert, 20 otherwise.

        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    RawDoFmt, -522

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198

        .set    CloseScreen, -66
        .set    CloseWindow, -72
        .set    DisplayAlert, -90
        .set    ShowTitle, -282
        .set    ViewPortAddress, -300
        .set    OpenWindowTagList, -606
        .set    OpenScreenTagList, -612

        .set    SetRast, -234
        .set    ReadPixel, -318

        .set    sc_Flags, 20
        .set    sc_ViewPort, 44
        .set    sc_RastPort, 84
        .set    wd_RPort, 50

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_Title, 0x80000028
        .set    SA_DisplayID, 0x80000032
        .set    WA_Left, 0x80000064
        .set    WA_Top, 0x80000065
        .set    WA_Width, 0x80000066
        .set    WA_Height, 0x80000067
        .set    WA_CustomScreen, 0x80000070
        .set    WA_Backdrop, 0x80000085
        .set    WA_Borderless, 0x80000088
        .set    HIRES_KEY, 0x8000

| SHOWTITLE is 0x0010 of the flags word: bit 4 of its low byte.
        .set    SHOWTITLE_BIT, 4
        .set    RECOVERY_ALERT, 0
        .set    ALERT_HEIGHT, 40
        .set    PIXEL_X, 400
        .set    PIXEL_Y, 4
        .set    FILL_PEN, 3
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the screen, D7 = the window, D6 = the bar's pen at the pixel,
| D5 = the long print_long prints, D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        moveq   #0,%d7
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        suba.l  %a4,%a4
        movea.l 4.w,%a6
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

| The screen opens with SHOWTITLE set; the bar's pen at the pixel.
        suba.l  %a0,%a0
        lea     screentags,%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     fail
        btst    #SHOWTITLE_BIT,sc_Flags+1(%a2)
        beq     fail_check
        bsr     read_pixel
        move.l  %d0,%d6
        cmpi.l  #FILL_PEN,%d6
        beq     fail_check

| The backdrop window over all of the screen, filled with pen 3: the bar
| stays in front of it.
        move.l  %a2,custom_tag
        suba.l  %a0,%a0
        lea     windowtags,%a1
        movea.l %a4,%a6
        jsr     OpenWindowTagList(%a6)
        move.l  %d0,%d7
        beq     fail
        movea.l %d7,%a0
        movea.l wd_RPort(%a0),%a1
        moveq   #FILL_PEN,%d0
        movea.l %a3,%a6
        jsr     SetRast(%a6)
        bsr     settle
        bsr     read_pixel
        cmp.l   %d6,%d0
        bne     fail_check

| ViewPortAddress gives the screen's ViewPort.
        movea.l %d7,%a0
        movea.l %a4,%a6
        jsr     ViewPortAddress(%a6)
        lea     sc_ViewPort(%a2),%a0
        cmpa.l  %d0,%a0
        bne     fail_check
        lea     msg_viewport(%pc),%a0
        bsr     print

| The bar behind the backdrop window: the window's pen shows.
        movea.l %a2,%a0
        moveq   #0,%d0
        movea.l %a4,%a6
        jsr     ShowTitle(%a6)
        bsr     settle
        btst    #SHOWTITLE_BIT,sc_Flags+1(%a2)
        bne     fail_check
        bsr     read_pixel
        cmpi.l  #FILL_PEN,%d0
        bne     fail_check
        lea     msg_behind(%pc),%a0
        bsr     print

| The bar in front again: its own pen shows.
        movea.l %a2,%a0
        moveq   #1,%d0
        movea.l %a4,%a6
        jsr     ShowTitle(%a6)
        bsr     settle
        btst    #SHOWTITLE_BIT,sc_Flags+1(%a2)
        beq     fail_check
        bsr     read_pixel
        cmp.l   %d6,%d0
        bne     fail_check
        lea     msg_front(%pc),%a0
        bsr     print

| With the window and the screen gone, a recovery alert, which the left
| button answers with TRUE.
        movea.l %d7,%a0
        movea.l %a4,%a6
        jsr     CloseWindow(%a6)
        moveq   #0,%d7
        movea.l %a2,%a0
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        lea     msg_posting(%pc),%a0
        bsr     print
        moveq   #RECOVERY_ALERT,%d0
        lea     alert_text(%pc),%a0
        moveq   #ALERT_HEIGHT,%d1
        movea.l %a4,%a6
        jsr     DisplayAlert(%a6)
        move.l  %d0,%d5
        lea     fmt_answer(%pc),%a0
        bsr     print_long
        cmpi.l  #1,%d5
        bne.s   close_all
        moveq   #0,%d2
        bra.s   close_all

fail_check:
        lea     err_check(%pc),%a0
        bsr     print
        bra.s   close_all
fail:
        lea     err_fail(%pc),%a0
        bsr     print
close_all:
        tst.l   %d7
        beq.s   1f
        movea.l %d7,%a0
        movea.l %a4,%a6
        jsr     CloseWindow(%a6)
1:      move.l  %a2,%d0
        beq.s   close_libs
        movea.l %a2,%a0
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

| D0 = the pen at PIXEL_X,PIXEL_Y in the RastPort of the screen at A2.
read_pixel:
        move.l  %a6,-(%sp)
        lea     sc_RastPort(%a2),%a1
        move.l  #PIXEL_X,%d0
        moveq   #PIXEL_Y,%d1
        movea.l %a3,%a6
        jsr     ReadPixel(%a6)
        movea.l (%sp)+,%a6
        rts

| A tenth of a second, for a change Intuition may make on its own task.
settle:
        move.l  %a6,-(%sp)
        moveq   #5,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        movea.l (%sp)+,%a6
        rts

| Writes the string at A0 to the shell.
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

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
title:          .asciz  "alerttest"
msg_viewport:   .asciz  "alerttest: viewport ok\n"
msg_behind:     .asciz  "alerttest: title behind\n"
msg_front:      .asciz  "alerttest: title in front\n"
msg_posting:    .asciz  "alerttest: posting an alert\n"
fmt_answer:     .asciz  "alerttest: alert answered %ld\n"
err_fail:       .asciz  "alerttest: cannot open a library, the screen or the window\n"
err_check:      .asciz  "alerttest: a check failed\n"

| The alert's message: two lines, x a word and the baseline a byte, each
| text ending in a zero and followed by a byte that says whether another
| line comes. The second line starts at an odd address.
        .even
alert_text:
        .byte   0, 32, 16
        .asciz  "alerttest: a recovery alert."
        .byte   1
        .byte   0, 32, 28
        .asciz  "Press the left mouse button to go on."
        .byte   0
        .even

        .data
        .even
screentags:
        .long   SA_Width, 640
        .long   SA_Height, 200
        .long   SA_Depth, 2
        .long   SA_DisplayID, HIRES_KEY
        .long   SA_Title, title
        .long   0, 0
windowtags:
        .long   WA_CustomScreen
custom_tag:
        .long   0
        .long   WA_Left, 0
        .long   WA_Top, 0
        .long   WA_Width, 640
        .long   WA_Height, 200
        .long   WA_Backdrop, 1
        .long   WA_Borderless, 1
        .long   0, 0
