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

| Exercises input.device: adds an input handler at priority 60 that turns
| X into Y and takes the presses of Q out, writes a Z with IND_WRITEEVENT,
| reports PeekQualifier, reads a line from its console through the handler,
| and takes the handler out again. With the argument "wait" it keeps the
| handler and waits until it is ended; with "spin" its handler never
| returns, and it waits the same way. With "copper" it shows a copper list
| of its own, as a game does, and its handler takes the presses of F1 to
| F10, a move of the mouse and a press and release of its left button out,
| until all came or 20 seconds went by; JOY0DAT, which the program reads
| itself, has to count the move too. With "release" it shows its copper
| list too, waits for the left Shift key and the left mouse button to be
| held, and then holds the interrupts off, with Disable for three seconds
| and with INTENA's master bit a little longer, while both are let go:
| PeekQualifier has to tell that they went up.

        .set    Disable, -120
        .set    Enable, -126
        .set    CloseLibrary, -414
        .set    OpenDevice, -444
        .set    CloseDevice, -450
        .set    DoIO, -456
        .set    OpenLibrary, -552
        .set    CreateIORequest, -654
        .set    DeleteIORequest, -660
        .set    CreateMsgPort, -666
        .set    DeleteMsgPort, -672

        .set    Read, -42
        .set    Input, -54
        .set    Delay, -198
        .set    PutStr, -948
        .set    VPrintf, -954

        .set    PeekQualifier, -42

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    LoadView, -222
        .set    WaitTOF, -270
        .set    gb_ActiView, 34
        .set    gb_copinit, 38
        .set    MEMF_CHIP, 2
        .set    CUSTOM, 0xDFF000
        .set    VPOSR, 0x004
        .set    JOY0DAT, 0x00A
        .set    INTENA, 0x09A
        .set    INTF_SETCLR, 0x8000
        .set    INTF_INTEN, 0x4000
        .set    COP1LC, 0x080
        .set    COPJMP1, 0x088
        .set    DMACON, 0x096
        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_COPPER, 0x0080

        .set    LN_PRI, 9
        .set    LN_NAME, 10
        .set    IS_DATA, 14
        .set    IS_CODE, 18
        .set    IS_SIZE, 22

        .set    io_Device, 20
        .set    io_Command, 28
        .set    io_Error, 31
        .set    io_Length, 36
        .set    io_Data, 40
        .set    IOSTD_SIZE, 48

        .set    ie_NextEvent, 0
        .set    ie_Class, 4
        .set    ie_SubClass, 5
        .set    ie_Code, 6
        .set    ie_Qualifier, 8
        .set    ie_SIZEOF, 22

        .set    IND_ADDHANDLER, 9
        .set    IND_REMHANDLER, 10
        .set    IND_WRITEEVENT, 11
        .set    IECLASS_RAWKEY, 1
        .set    IECLASS_RAWMOUSE, 2
        .set    IECODE_LBUTTON, 0x68
        .set    IECODE_NOBUTTON, 0xFF
        .set    KEY_Q, 0x10
        .set    KEY_Y, 0x15
        .set    KEY_Z, 0x31
        .set    KEY_X, 0x32
        .set    KEY_UP, 0x80
        .set    KEY_F1, 0x50
        .set    F_KEYS, 10
        .set    ALL_F_KEYS, 0x3FF
| What mseen notes of the mouse: a move, a press and a release of the left
| button.
        .set    MOUSE_MOVED, 1
        .set    MOUSE_PRESSED, 2
        .set    MOUSE_RELEASED, 4
        .set    ALL_MOUSE, 7
| How long the copper mode waits for the keys, in steps of a tenth of a
| second.
        .set    F_STEPS, 200
| The qualifiers of the left Shift key and the left mouse button, how long
| the release mode waits for them to be held, in steps of a fiftieth of a
| second, and the frames it holds the interrupts off for then.
        .set    HELD, 0x4001
        .set    HOLD_STEPS, 1000
        .set    HOLD_FRAMES, 150
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A3 = IOStdReq, A2 = arguments, D7 = MsgPort,
| D6 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l %a0,%a2
        moveq   #RETURN_FAIL,%d6
        suba.l  %a5,%a5
        suba.l  %a3,%a3
        moveq   #0,%d7

        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done

        jsr     CreateMsgPort(%a6)
        move.l  %d0,%d7
        beq     close_dos

        movea.l %d7,%a0
        moveq   #IOSTD_SIZE,%d0
        jsr     CreateIORequest(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq     del_port

        lea     inputname(%pc),%a0
        moveq   #0,%d0
        movea.l %a3,%a1
        moveq   #0,%d1
        jsr     OpenDevice(%a6)
        tst.l   %d0
        bne     del_req

        lea     interrupt,%a0
        move.b  #60,LN_PRI(%a0)
        lea     handlername(%pc),%a1
        move.l  %a1,LN_NAME(%a0)
        clr.l   IS_DATA(%a0)
        lea     handler(%pc),%a1
        cmpi.b  #'s',(%a2)
        bne.s   1f
        lea     spin(%pc),%a1
1:      cmpi.b  #'c',(%a2)
        bne.s   2f
        lea     fkeys(%pc),%a1
2:      move.l  %a1,IS_CODE(%a0)
        move.w  #IND_ADDHANDLER,io_Command(%a3)
        move.l  %a0,io_Data(%a3)
        movea.l %a3,%a1
        jsr     DoIO(%a6)
        tst.l   %d0
        bne     close_dev

        cmpi.b  #'w',(%a2)
        beq     wait_forever
        cmpi.b  #'s',(%a2)
        beq     wait_forever
        move.b  (%a2),mode
        cmpi.b  #'c',(%a2)
        beq     copper
        cmpi.b  #'r',(%a2)
        beq     copper

        | A Z typed by the program, its press and its release.
        moveq   #KEY_Z,%d0
        bsr     write_key
        bne     remove
        move.w  #KEY_Z+KEY_UP,%d0
        bsr     write_key
        bne     remove

        movea.l io_Device(%a3),%a6
        jsr     PeekQualifier(%a6)
        andi.l  #0xFFFF,%d0
        move.l  %d0,-(%sp)
        lea     fmt_qualifier(%pc),%a0
        bsr     printf
        addq.l  #4,%sp

        lea     msg_ready(%pc),%a0
        bsr     put_str

        | One line from the console, whose keys pass the handler. The
        | argument line, empty, comes first.
        moveq   #1,%d4
read_line:
        movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,%d1
        move.l  #line,%d2
        moveq   #79,%d3
        jsr     Read(%a6)
        tst.l   %d0
        bmi     remove
        lea     line,%a0
        clr.b   (%a0,%d0.l)
        subq.l  #1,%d0
        bmi.s   1f
        cmpi.b  #10,(%a0,%d0.l)
        bne.s   1f
        clr.b   (%a0,%d0.l)
1:      tst.b   (%a0)
        dbne    %d4,read_line
        pea     line
        lea     fmt_read(%pc),%a0
        bsr     printf
        addq.l  #4,%sp
        moveq   #0,%d6

remove:
        movea.l 4.w,%a6
        move.w  #IND_REMHANDLER,io_Command(%a3)
        move.l  #interrupt,io_Data(%a3)
        movea.l %a3,%a1
        jsr     DoIO(%a6)
        lea     msg_done(%pc),%a0
        bsr     put_str

close_dev:
        movea.l 4.w,%a6
        movea.l %a3,%a1
        jsr     CloseDevice(%a6)
del_req:
        movea.l 4.w,%a6
        movea.l %a3,%a0
        jsr     DeleteIORequest(%a6)
del_port:
        movea.l 4.w,%a6
        movea.l %d7,%a0
        jsr     DeleteMsgPort(%a6)
close_dos:
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Shows an empty copper list of its own and waits for the handler to see
| F1 to F10 and the mouse, then gives the display back; the release mode
| goes on at release once the list shows. A4 =
| graphics.library, A2 = the custom chips, D5 = the copper list, D4 = the
| View shown before, D3 = the steps left, D2 = JOY0DAT as the list came.
copper:
        movea.l 4.w,%a6
        lea     gfxname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     remove
        movea.l %d0,%a4
        moveq   #4,%d0
        moveq   #MEMF_CHIP,%d1
        jsr     AllocMem(%a6)
        move.l  %d0,%d5
        beq     close_gfx
        movea.l %d0,%a0
        move.l  #0xFFFFFFFE,(%a0)
        move.l  gb_ActiView(%a4),%d4
        movea.l %a4,%a6
        suba.l  %a1,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        lea     CUSTOM,%a2
        move.l  %d5,COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_COPPER,DMACON(%a2)
        move.w  JOY0DAT(%a2),joy0
        lea     msg_copper(%pc),%a0
        bsr     put_str
        cmpi.b  #'r',mode
        beq     release
        move.w  #F_STEPS-1,%d3
1:      cmpi.w  #ALL_F_KEYS,fseen
        bne.s   4f
        cmpi.b  #ALL_MOUSE,mseen
        beq.s   2f
4:      moveq   #5,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        dbra    %d3,1b
2:      move.w  JOY0DAT(%a2),%d0
        cmp.w   joy0,%d0
        sne     joymoved
        bsr     hide_copper
        moveq   #0,%d6
        moveq   #0,%d0
        move.w  fseen,%d0
        cmpi.w  #ALL_F_KEYS,%d0
        bne.s   3f
        lea     msg_fkeys(%pc),%a0
        bsr     put_str
        bra.s   5f
3:      move.l  %d0,-(%sp)
        lea     fmt_fkeys(%pc),%a0
        bsr     printf
        addq.l  #4,%sp
        moveq   #RETURN_FAIL,%d6
5:      moveq   #0,%d0
        move.b  mseen,%d0
        cmpi.b  #ALL_MOUSE,%d0
        bne.s   6f
        lea     msg_mouse(%pc),%a0
        bsr     put_str
        bra.s   7f
6:      move.l  %d0,-(%sp)
        lea     fmt_mouse(%pc),%a0
        bsr     printf
        addq.l  #4,%sp
        moveq   #RETURN_FAIL,%d6
7:      lea     msg_joy_moved(%pc),%a0
        tst.b   joymoved
        bne.s   8f
        lea     msg_joy_still(%pc),%a0
        moveq   #RETURN_FAIL,%d6
8:      bsr     put_str
close_gfx:
        movea.l 4.w,%a6
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
        bra     remove

| Gives the display back: the system's copper list and the View shown
| before, and frees the program's list.
hide_copper:
        move.l  gb_copinit(%a4),COP1LC(%a2)
        move.w  %d0,COPJMP1(%a2)
        movea.l %a4,%a6
        movea.l %d4,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        movea.l %d5,%a1
        moveq   #4,%d0
        jsr     FreeMem(%a6)
        rts

| The release mode, with the copper list shown: waits for the left Shift
| key and the left mouse button to be held, then holds the interrupts off
| for HOLD_FRAMES frames with Disable and INTENA's master bit, and half a
| second more with the master bit alone, while they are let go, and
| reports whether PeekQualifier still has them. D3 = the steps or frames
| left, D2 = the qualifiers after.
release:
        lea     msg_hold(%pc),%a0
        bsr     put_str
        move.w  #HOLD_STEPS-1,%d3
1:      movea.l io_Device(%a3),%a6
        jsr     PeekQualifier(%a6)
        andi.w  #HELD,%d0
        cmpi.w  #HELD,%d0
        beq.s   2f
        moveq   #1,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        dbra    %d3,1b
        bsr     hide_copper
        lea     msg_never_held(%pc),%a0
        bsr     put_str
        bra     close_gfx
2:      movea.l 4.w,%a6
        jsr     Disable(%a6)
        move.w  #INTF_INTEN,INTENA(%a2)
        move.w  #HOLD_FRAMES-1,%d3
        bsr     beam_line
        move.l  %d0,%d1
3:      bsr     beam_line
        cmp.l   %d1,%d0
        exg     %d0,%d1
        bcc.s   3b
        dbra    %d3,3b
        jsr     Enable(%a6)
        moveq   #25,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        move.w  #INTF_SETCLR+INTF_INTEN,INTENA(%a2)
        moveq   #25,%d1
        jsr     Delay(%a6)
        movea.l io_Device(%a3),%a6
        jsr     PeekQualifier(%a6)
        move.l  #HELD,%d2
        and.l   %d0,%d2
        bsr     hide_copper
        tst.l   %d2
        bne.s   4f
        lea     msg_let_go(%pc),%a0
        bsr     put_str
        moveq   #0,%d6
        bra     close_gfx
4:      move.l  %d2,-(%sp)
        lea     fmt_still_held(%pc),%a0
        bsr     printf
        addq.l  #4,%sp
        bra     close_gfx

| The beam's line in D0, V8 included.
beam_line:
        move.l  VPOSR(%a2),%d0
        lsr.l   #8,%d0
        andi.l  #0x1FF,%d0
        rts

wait_forever:
        lea     msg_waiting(%pc),%a0
        bsr     put_str
1:      moveq   #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        bra.s   1b

| Writes a RAWKEY event with the code in D0; Z set when io_Error is 0.
write_key:
        lea     event,%a0
        clr.l   ie_NextEvent(%a0)
        move.b  #IECLASS_RAWKEY,ie_Class(%a0)
        clr.b   ie_SubClass(%a0)
        move.w  %d0,ie_Code(%a0)
        clr.w   ie_Qualifier(%a0)
        move.w  #IND_WRITEEVENT,io_Command(%a3)
        move.l  %a0,io_Data(%a3)
        moveq   #ie_SIZEOF,%d0
        move.l  %d0,io_Length(%a3)
        movea.l 4.w,%a6
        movea.l %a3,%a1
        jsr     DoIO(%a6)
        tst.b   io_Error(%a3)
        rts

| The handler: called with the events in A0, it returns them in D0, the
| presses of Q taken out and every X a Y.
handler:
        move.l  %a0,-(%sp)
        movea.l %sp,%a1
1:      movea.l (%a1),%a0
        move.l  %a0,%d0
        beq.s   4f
        cmpi.b  #IECLASS_RAWKEY,ie_Class(%a0)
        bne.s   3f
        cmpi.w  #KEY_Q,ie_Code(%a0)
        bne.s   2f
        move.l  (%a0),(%a1)
        bra.s   1b
2:      cmpi.w  #KEY_X,ie_Code(%a0)
        bne.s   3f
        move.w  #KEY_Y,ie_Code(%a0)
3:      movea.l %a0,%a1
        bra.s   1b
4:      move.l  (%sp)+,%d0
        rts

| The copper mode's handler: it notes the presses of F1 to F10 in fseen,
| and the mouse's moves and left button in mseen, and takes them out, and
| leaves the other events as they are.
fkeys:
        move.l  %a0,-(%sp)
        movea.l %sp,%a1
1:      movea.l (%a1),%a0
        move.l  %a0,%d0
        beq.s   3f
        cmpi.b  #IECLASS_RAWMOUSE,ie_Class(%a0)
        beq.s   4f
        cmpi.b  #IECLASS_RAWKEY,ie_Class(%a0)
        bne.s   2f
        move.w  ie_Code(%a0),%d0
        subi.w  #KEY_F1,%d0
        bcs.s   2f
        cmpi.w  #F_KEYS,%d0
        bhs.s   2f
        move.w  fseen,%d1
        bset    %d0,%d1
        move.w  %d1,fseen
5:      move.l  (%a0),(%a1)
        bra.s   1b
2:      movea.l %a0,%a1
        bra.s   1b
3:      move.l  (%sp)+,%d0
        rts
4:      move.w  ie_Code(%a0),%d0
        moveq   #MOUSE_MOVED,%d1
        cmpi.w  #IECODE_NOBUTTON,%d0
        beq.s   6f
        moveq   #MOUSE_PRESSED,%d1
        cmpi.w  #IECODE_LBUTTON,%d0
        beq.s   6f
        moveq   #MOUSE_RELEASED,%d1
        cmpi.w  #IECODE_LBUTTON+KEY_UP,%d0
        bne.s   5b
6:      or.b    %d1,mseen
        bra.s   5b

| A handler that never returns.
spin:
        bra.s   spin

| VPrintf of the format at A0 with the arguments above the return address.
printf:
        move.l  %a0,%d1
        lea     4(%sp),%a0
        move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     VPrintf(%a6)
        rts

put_str:
        move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     PutStr(%a6)
        rts

dosname:        .asciz  "dos.library"
gfxname:        .asciz  "graphics.library"
inputname:      .asciz  "input.device"
handlername:    .asciz  "inputtest"
fmt_qualifier:  .asciz  "inputtest: qualifier %ld\n"
fmt_read:       .asciz  "inputtest: read %s\n"
msg_ready:      .asciz  "inputtest: ready\n"
msg_waiting:    .asciz  "inputtest: waiting\n"
msg_done:       .asciz  "inputtest: done\n"
msg_copper:     .asciz  "inputtest: copper list shown\n"
msg_fkeys:      .asciz  "inputtest: F1 to F10 came\n"
fmt_fkeys:      .asciz  "inputtest: F keys seen %lx\n"
msg_mouse:      .asciz  "inputtest: the mouse came\n"
fmt_mouse:      .asciz  "inputtest: mouse seen %lx\n"
msg_joy_moved:  .asciz  "inputtest: JOY0DAT moved\n"
msg_joy_still:  .asciz  "inputtest: JOY0DAT still\n"
msg_hold:       .asciz  "inputtest: hold Shift and the button\n"
msg_never_held: .asciz  "inputtest: Shift and the button never held\n"
msg_let_go:     .asciz  "inputtest: let go while away\n"
fmt_still_held: .asciz  "inputtest: still held %lx\n"
        .even
        .bss
        .even
interrupt:      .skip   IS_SIZE
        .even
event:          .skip   ie_SIZEOF
        .even
line:           .skip   80
        .even
fseen:          .skip   2
joy0:           .skip   2
mseen:          .skip   1
joymoved:       .skip   1
mode:           .skip   1
