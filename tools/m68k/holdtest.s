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

| holdtest: Request and EndRequest wait while the mouse holds a gadget of
| the window. The window's gadget is pressed and Request called with it
| down, then the requester's gadget and EndRequest: each time the gadget's
| GADGETUP must be at the window's port before the REQSET or REQCLEAR.
|
| Returns 0, or 20 when a message is missing or comes out of order.

        .set    GetMsg, -372
        .set    ReplyMsg, -378
        .set    WaitPort, -384
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60

        .set    CloseWindow, -72
        .set    EndRequest, -120
        .set    OpenWindow, -204
        .set    Request, -240

        .set    wd_UserPort, 86
        .set    im_Class, 20

        .set    IDCMP_GADGETDOWN, 0x20
        .set    IDCMP_GADGETUP, 0x40
        .set    IDCMP_REQSET, 0x80
        .set    IDCMP_REQCLEAR, 0x1000

        .set    WFLG_DRAGBAR, 0x2
        .set    WFLG_ACTIVATE, 0x1000
        .set    WBENCHSCREEN, 1

        .set    GACT_RELVERIFY, 0x1
        .set    GACT_IMMEDIATE, 0x2
        .set    GTYP_BOOLGADGET, 0x1
        .set    GTYP_REQGADGET, 0x1000

        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = Window, D2 = return code.
_start:
        movem.l %d2-%d3/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        suba.l  %a4,%a4
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done
        lea     intname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     failed
        lea     newwindow,%a0
        movea.l %a4,%a6
        jsr     OpenWindow(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq     failed

        lea     msg_window(%pc),%a0
        bsr     print
        move.l  #IDCMP_GADGETDOWN,%d3
        bsr     expect
        bne     close
        lea     msg_down(%pc),%a0
        bsr     print
        lea     requester,%a0
        movea.l %a3,%a1
        movea.l %a4,%a6
        jsr     Request(%a6)
        tst.l   %d0
        beq     close
        move.l  #IDCMP_GADGETUP,%d3
        bsr     expect
        bne.s   end_requester
        move.l  #IDCMP_REQSET,%d3
        bsr     expect
        bne.s   end_requester
        lea     msg_opened(%pc),%a0
        bsr     print

        move.l  #IDCMP_GADGETDOWN,%d3
        bsr.s   expect
        bne.s   end_requester
        lea     msg_reqdown(%pc),%a0
        bsr     print
        bsr.s   end_request
        move.l  #IDCMP_GADGETUP,%d3
        bsr.s   expect
        bne.s   close
        move.l  #IDCMP_REQCLEAR,%d3
        bsr.s   expect
        bne.s   close
        lea     msg_ended(%pc),%a0
        bsr.s   print
        moveq   #0,%d2
        bra.s   close

end_requester:
        bsr.s   end_request
close:
        movea.l %a3,%a0
        movea.l %a4,%a6
        jsr     CloseWindow(%a6)
failed:
        tst.l   %d2
        beq.s   1f
        lea     msg_failed(%pc),%a0
        bsr.s   print
1:      movea.l 4.w,%a6
        move.l  %a4,%d0
        beq.s   2f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
2:      movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d3/%a2-%a6
        rts

end_request:
        lea     requester,%a0
        movea.l %a3,%a1
        movea.l %a4,%a6
        jmp     EndRequest(%a6)

| Waits for the window's next message. Z is set when its class is D3.
expect:
        movea.l 4.w,%a6
        movea.l wd_UserPort(%a3),%a0
        jsr     WaitPort(%a6)
        movea.l wd_UserPort(%a3),%a0
        jsr     GetMsg(%a6)
        movea.l %d0,%a1
        sub.l   im_Class(%a1),%d3
        jsr     ReplyMsg(%a6)
        tst.l   %d3
        rts

| Prints the NUL-terminated string at A0 through dos Write(Output()).
print:
        movem.l %d2-%d3/%a2,-(%sp)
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
        movem.l (%sp)+,%d2-%d3/%a2
        rts

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
title:          .asciz  "HoldTest"
msg_window:     .asciz  "holdtest: ready\n"
msg_down:       .asciz  "holdtest: window gadget down\n"
msg_opened:     .asciz  "holdtest: Request waited\n"
msg_reqdown:    .asciz  "holdtest: requester gadget down\n"
msg_ended:      .asciz  "holdtest: EndRequest waited\n"
msg_failed:     .asciz  "holdtest: failed\n"
        .even

        .data
        .even
newwindow:
        .word   200, 150, 240, 160
        .byte   0, 1
        .long   IDCMP_GADGETDOWN + IDCMP_GADGETUP + IDCMP_REQSET + IDCMP_REQCLEAR
        .long   WFLG_DRAGBAR + WFLG_ACTIVATE
        .long   window_gadget
        .long   0
        .long   title
        .long   0
        .long   0
        .word   0, 0, 0, 0
        .word   WBENCHSCREEN

| Both gadgets lie under the pointer, which starts in the middle of the
| screen.
window_gadget:
        .long   0
        .word   10, 20, 220, 130
        .word   0
        .word   GACT_RELVERIFY + GACT_IMMEDIATE
        .word   GTYP_BOOLGADGET
        .long   0, 0, 0, 0, 0
        .word   1
        .long   0

requester_gadget:
        .long   0
        .word   10, 10, 180, 100
        .word   0
        .word   GACT_RELVERIFY + GACT_IMMEDIATE
        .word   GTYP_BOOLGADGET + GTYP_REQGADGET
        .long   0, 0, 0, 0, 0
        .word   2
        .long   0

requester:
        .long   0
        .word   20, 30, 200, 120
        .word   0, 0
        .long   requester_gadget
        .long   0, 0
        .word   0
        .byte   1, 0
        .long   0
        .space  32
        .long   0, 0, 0
        .space  36
