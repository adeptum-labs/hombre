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

| Opens a low resolution PAL screen whose user copper list raises the
| copper interrupt on row 0, and adds a COPER server that signals the
| program. On every signal the program writes a copper list of its own to
| GfxBase's LOFlist: three flat bands of red, green and blue, as long as
| the left mouse button is not pressed. It writes the list again after a
| screen switch, so the bands return when its screen comes back to the
| front. On the left mouse button it writes the saved LOFlist value back
| and, once that shows, to COP2LC as well, as many programs do when they end:
| the screen has to stay, magenta and yellow from its user copper list. On
| the next one it removes the server, closes the screen and returns 0.
|
| Returns 20 when a library, the screen, the signal or chip memory fails.

        .set    AddIntServer, -168
        .set    RemIntServer, -174
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    FindTask, -294
        .set    Wait, -318
        .set    Signal, -324
        .set    AllocSignal, -330
        .set    FreeSignal, -336
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    CBump, -366
        .set    CMove, -372
        .set    CWait, -378
        .set    WaitTOF, -270
        .set    UCopperListInit, -594

        .set    CloseScreen, -66
        .set    RethinkDisplay, -390
        .set    OpenScreenTagList, -612

        .set    sc_ViewPort, 44
        .set    vp_UCopIns, 20
        .set    gb_LOFlist, 50
        .set    UCopList_SIZEOF, 12

        .set    MEMF_PUBLIC, 1
        .set    MEMF_CHIP, 2
        .set    MEMF_CLEAR, 0x10000

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_DisplayID, 0x80000032
        .set    SA_Quiet, 0x80000038
        .set    TAG_DONE, 0

        .set    BPLCON0, 0x100
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DIWHIGH, 0x1E4
        .set    COP2LC, 0x084
        .set    COLOR00, 0x180
        .set    INTREQ, 0x09C
        .set    INTF_SETCLR, 0x8000
        .set    INTF_COPER, 0x0010
        .set    INTB_COPER, 4
        .set    CIAA_PRA, 0xBFE001
        .set    CIAB_GAMEPORT0, 6
        .set    CUSTOM, 0xDFF000

        .set    RED, 0x0F00
        .set    GREEN, 0x00F0
        .set    BLUE, 0x000F
        .set    MAGENTA, 0x0F0F
        .set    YELLOW, 0x0FF0
        .set    BAND1_LINE, 0x2C+85
        .set    BAND2_LINE, 0x2C+170
        .set    BANDS_BYTES, 44
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = GfxBase, A4 = IntuitionBase, A2 = the screen, D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d6
        suba.l  %a2,%a2
        suba.l  %a4,%a4
        suba.l  %a5,%a5
        lea     list_ptr(%pc),%a0
        clr.l   (%a0)
        lea     task_ptr(%pc),%a0
        clr.l   (%a0)
        lea     sig_mask(%pc),%a0
        clr.l   (%a0)
        lea     sig_bit(%pc),%a0
        move.l  #-1,(%a0)

        movea.l 4.w,%a6
        lea     gfxname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq.w   fail

        movea.l 4.w,%a6
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq.w   fail

        movea.l 4.w,%a6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        lea     task_ptr(%pc),%a0
        move.l  %d0,(%a0)

        movea.l 4.w,%a6
        moveq   #-1,%d0
        jsr     AllocSignal(%a6)
        cmpi.l  #-1,%d0
        beq.w   fail
        lea     sig_bit(%pc),%a0
        move.l  %d0,(%a0)
        moveq   #1,%d1
        lsl.l   %d0,%d1
        lea     sig_mask(%pc),%a0
        move.l  %d1,(%a0)

        move.l  gb_LOFlist(%a5),%d0
        lea     saved_lof(%pc),%a0
        move.l  %d0,(%a0)

        movea.l 4.w,%a6
        moveq   #BANDS_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.w   fail
        lea     list_ptr(%pc),%a0
        move.l  %d0,(%a0)
        movea.l %d0,%a0
        bsr.w   build_bands

        movea.l %a4,%a6
        suba.l  %a0,%a0
        lea     screentags(%pc),%a1
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.w   fail
        bsr.w   build_user_list
        tst.l   %d0
        beq.w   fail

        lea     coper_interrupt(%pc),%a1
        lea     task_ptr(%pc),%a0
        move.l  (%a0),%d0
        move.l  %d0,14(%a1)
        movea.l 4.w,%a6
        moveq   #INTB_COPER,%d0
        lea     coper_interrupt(%pc),%a1
        jsr     AddIntServer(%a6)

        movea.l %a4,%a6
        jsr     RethinkDisplay(%a6)

wait_loop:
        movea.l 4.w,%a6
        lea     sig_mask(%pc),%a0
        move.l  (%a0),%d0
        jsr     Wait(%a6)
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        beq.w   clicked
        lea     list_ptr(%pc),%a0
        movea.l (%a0),%a0
        move.l  %a0,gb_LOFlist(%a5)
        bra.w   wait_loop

clicked:
        lea     saved_lof(%pc),%a0
        move.l  (%a0),%d0
        move.l  %d0,gb_LOFlist(%a5)
        movea.l %a5,%a6
        moveq   #3-1,%d7
settle_loop:
        jsr     WaitTOF(%a6)
        dbf     %d7,settle_loop
        lea     CUSTOM,%a0
        move.l  saved_lof(%pc),COP2LC(%a0)
release_loop:
        jsr     WaitTOF(%a6)
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        beq.w   release_loop
press_loop:
        jsr     WaitTOF(%a6)
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        bne.w   press_loop
        movea.l 4.w,%a6
        moveq   #INTB_COPER,%d0
        lea     coper_interrupt(%pc),%a1
        jsr     RemIntServer(%a6)
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        lea     CUSTOM,%a0
        move.w  #INTF_COPER,INTREQ(%a0)
        movea.l %a5,%a6
        jsr     WaitTOF(%a6)
        moveq   #0,%d6
        bra.w   cleanup

fail:
cleanup:
        move.l  %a2,%d0
        beq.w   no_screen
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
no_screen:
        movea.l 4.w,%a6
        lea     list_ptr(%pc),%a0
        movea.l (%a0),%a1
        move.l  %a1,%d0
        beq.w   no_list
        moveq   #BANDS_BYTES,%d0
        jsr     FreeMem(%a6)
        lea     list_ptr(%pc),%a0
        clr.l   (%a0)
no_list:
        movea.l 4.w,%a6
        lea     sig_bit(%pc),%a0
        move.l  (%a0),%d0
        cmpi.l  #-1,%d0
        beq.w   no_signal
        jsr     FreeSignal(%a6)
        lea     sig_bit(%pc),%a0
        move.l  #-1,(%a0)
no_signal:
        movea.l 4.w,%a6
        move.l  %a4,%d0
        beq.w   no_intuition
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
no_intuition:
        movea.l 4.w,%a6
        move.l  %a5,%d0
        beq.w   no_graphics
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
no_graphics:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Writes the three-band copper list at A0.
build_bands:
        move.l  #(BPLCON0<<16)+0x0200,(%a0)+
        move.l  #(DIWSTRT<<16)+0x2C81,(%a0)+
        move.l  #(DIWSTOP<<16)+0x2CC1,(%a0)+
        move.l  #(DIWHIGH<<16)+0x2100,(%a0)+
        move.l  #(INTREQ<<16)+INTF_SETCLR+INTF_COPER,(%a0)+
        move.l  #(COLOR00<<16)+RED,(%a0)+
        move.l  #(BAND1_LINE<<24)+0x01FFFE,(%a0)+
        move.l  #(COLOR00<<16)+GREEN,(%a0)+
        move.l  #(BAND2_LINE<<24)+0x01FFFE,(%a0)+
        move.l  #(COLOR00<<16)+BLUE,(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

| Builds the screen's user copper list: wait for row 0, raise COPER, turn
| the background magenta, and yellow from row 128, end.
| D0 is 1 on success and 0 on failure.
build_user_list:
        movem.l %d2/%a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #UCopList_SIZEOF,%d0
        move.l  #MEMF_PUBLIC+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.w   user_fail
        move.l  %d0,%d2
        movea.l %a5,%a6
        movea.l %d0,%a0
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
        move.l  #INTF_SETCLR+INTF_COPER,%d1
        jsr     CMove(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        movea.l %d2,%a1
        move.l  #COLOR00,%d0
        move.l  #MAGENTA,%d1
        jsr     CMove(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        movea.l %d2,%a1
        move.l  #128,%d0
        moveq   #0,%d1
        jsr     CWait(%a6)
        movea.l %d2,%a1
        jsr     CBump(%a6)
        movea.l %d2,%a1
        move.l  #COLOR00,%d0
        move.l  #YELLOW,%d1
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

| The copper interrupt server: signals the task and returns with Z set.
coper_server:
        move.l  sig_mask(%pc),%d0
        jsr     Signal(%a6)
        moveq   #0,%d0
        rts

        .even
saved_lof:      .long   0
list_ptr:       .long   0
task_ptr:       .long   0
sig_mask:       .long   0
sig_bit:        .long   -1

        .even
coper_interrupt:
        .long   0, 0
        .byte   2, 0
        .long   copername
        .long   0
        .long   coper_server
copername:      .asciz  "loftest"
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

gfxname:        .asciz  "graphics.library"
        .even
intname:        .asciz  "intuition.library"
        .even
