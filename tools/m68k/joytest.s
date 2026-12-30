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

| Takes CIA-A's serial port, as games that take the machine over do, and
| prints each key's raw code down and up as the keyboard sends it, and the
| changes of the joysticks' directions and fire buttons in both game ports.
| It writes POTGO once and reads JOY0DAT, JOY1DAT, CIA-A PRA and POTGOR
| every turn until Esc is released or 30 seconds have gone by, then gives
| the keyboard back.
|
| With "os" it stays on the system: it takes no interrupt, opens a window
| that has the keys, prints the joysticks' changes and ends when port 2's
| second button goes down. "quiet" does the same without a window, so the
| shell it runs in has the keys. "busy" opens the window, spins on JOY1DAT
| under Forbid until the stick moves, and prints the move. "gameport" reads
| the stick in port 2 through gameport.device, with a window that has the
| keys, until its second button goes down. "lowlevel" reads port 2 through
| lowlevel.library's ReadJoyPort, from LIBS: or RAM:, until the second
| button goes down.
|
| Returns 0 when Esc was released, 5 after the 30 seconds, or 20 when the
| keyboard could not be taken.

        .set    OpenResource, -498
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    Delay, -198
        .set    Forbid, -132
        .set    Permit, -138
        .set    Write, -48
        .set    Output, -60
        .set    AddICRVector, -6
        .set    RemICRVector, -12
        .set    OpenWindow, -204
        .set    CloseWindow, -72
        .set    OpenDevice, -444
        .set    CloseDevice, -450
        .set    DoIO, -456
        .set    CreateIORequest, -654
        .set    DeleteIORequest, -660
        .set    CreateMsgPort, -666
        .set    DeleteMsgPort, -672
        .set    ReadJoyPort, -30

        .set    io_Command, 28
        .set    io_Error, 31
        .set    io_Length, 36
        .set    io_Data, 40
        .set    IOSTD_SIZE, 48

        .set    ie_Code, 6
        .set    ie_X, 10

        .set    ICRB_SP, 3
        .set    CIAA, 0xBFE001
        .set    CIASDR, 0xC00
        .set    CIACRA, 0xE00
        .set    CUSTOM, 0xDFF000
        .set    JOY0DAT, 0x00A
        .set    JOY1DAT, 0x00C
        .set    POTGOR, 0x016
        .set    POTGO, 0x034

        .set    UP, 1
        .set    DOWN, 2
        .set    LEFT, 4
        .set    RIGHT, 8
        .set    FIRE, 16
        .set    FIRE2, 32
        .set    DIRECTIONS, UP+DOWN+LEFT+RIGHT

        .set    KEY_ESC_UP, 0xC5
        .set    RING_SIZE, 64
        .set    RING_MASK, RING_SIZE-1
        .set    TURNS, 1500
        .set    RETURN_TIMEOUT, 5
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = ciaa.resource, A3 = the custom chips, A2 = CIA-A,
| D7 = the turns left, D6 = port 2's switches, D5 = port 1's, D4 = whether
| they have a baseline.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        move.b  (%a0),mode
        clr.b   taken
        clr.l   window
        clr.l   intuition
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     fail
        movea.l %d0,%a5
        cmpi.b  #'o',mode
        beq     os_mode
        cmpi.b  #'q',mode
        beq     quiet_mode
        cmpi.b  #'b',mode
        beq     busy_mode
        cmpi.b  #'g',mode
        beq     gameport_mode
        cmpi.b  #'l',mode
        beq     lowlevel_mode
        lea     ciaaname(%pc),%a1
        jsr     OpenResource(%a6)
        lea     noresource(%pc),%a0
        moveq   #noresource_end-noresource,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a4
        clr.w   head
        clr.w   tail
        clr.b   escaped
        movea.l %a4,%a6
        moveq   #ICRB_SP,%d0
        lea     interrupt(%pc),%a1
        jsr     AddICRVector(%a6)
        move.l  %d0,owner
        beq.s   1f
        | The system owns the bit: give it up and take it, as a program does.
        movea.l owner,%a1
        moveq   #ICRB_SP,%d0
        jsr     RemICRVector(%a6)
        moveq   #ICRB_SP,%d0
        lea     interrupt(%pc),%a1
        jsr     AddICRVector(%a6)
1:      lea     cannottake(%pc),%a0
        moveq   #cannottake_end-cannottake,%d3
        tst.l   %d0
        bne     say_fail
        move.b  #1,taken
        lea     CIAA,%a2
        lea     CUSTOM,%a3
        move.w  #0xFF00,POTGO(%a3)
start_loop:
        lea     msg_ready(%pc),%a0
        moveq   #msg_ready_end-msg_ready,%d3
        bsr     say
        moveq   #0,%d4
        move.w  #TURNS-1,%d7
loop:
        moveq   #1,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        bsr     drain_keys
        tst.b   escaped
        bne     finish
        bsr     port2
        move.b  %d0,%d2
        bsr     port1
        move.b  %d0,%d3
        tst.b   %d4
        bne.s   changed
        move.b  %d2,%d6
        move.b  %d3,%d5
        moveq   #1,%d4
        bra.s   next_turn
changed:
        move.b  %d6,%d0
        move.b  %d2,%d1
        move.b  %d1,%d6
        moveq   #'2',%d2
        bsr     report_port
        move.b  %d5,%d0
        move.b  %d3,%d1
        move.b  %d1,%d5
        moveq   #'1',%d2
        bsr     report_port
next_turn:
        tst.b   taken
        bne.s   1f
        btst    #5,%d6
        bne     finish
1:      dbra    %d7,loop
        lea     msg_timeout(%pc),%a0
        moveq   #msg_timeout_end-msg_timeout,%d3
        moveq   #RETURN_TIMEOUT,%d4
        bra.s   give_back
finish:
        lea     msg_done(%pc),%a0
        moveq   #msg_done_end-msg_done,%d3
        moveq   #0,%d4
give_back:
        tst.b   taken
        beq.s   1f
        move.l  %a0,-(%sp)
        move.l  %d3,-(%sp)
        movea.l %a4,%a6
        moveq   #ICRB_SP,%d0
        lea     interrupt(%pc),%a1
        jsr     RemICRVector(%a6)
        move.l  owner,%d0
        beq.s   2f
        | The system owned the bit before: hand it back.
        movea.l owner,%a1
        moveq   #ICRB_SP,%d0
        jsr     AddICRVector(%a6)
2:      move.l  (%sp)+,%d3
        move.l  (%sp)+,%a0
1:      bsr     say
        bsr     close_window
        move.l  %d4,%d0
        bra.s   done
say_fail:
        bsr     say
fail:
        moveq   #RETURN_FAIL,%d0
done:
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| The modes that stay on the system.
os_mode:
        bsr     open_window
        tst.l   window
        beq     fail
quiet_mode:
        clr.w   head
        clr.w   tail
        clr.b   escaped
        lea     CIAA,%a2
        lea     CUSTOM,%a3
        bra     start_loop

busy_mode:
        bsr     open_window
        tst.l   window
        beq     fail
        lea     CIAA,%a2
        lea     CUSTOM,%a3
        moveq   #25,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_ready(%pc),%a0
        moveq   #msg_ready_end-msg_ready,%d3
        bsr     say
        movea.l 4.w,%a6
        jsr     Forbid(%a6)
1:      move.w  JOY1DAT(%a3),%d5
        beq.s   1b
        jsr     Permit(%a6)
        move.w  %d5,%d0
        bsr     stick_bits
        moveq   #0,%d0
        moveq   #'2',%d2
        bsr     report_port
        bra     finish

| Reads the stick in port 2 through gameport.device, unit 1, until its second
| button goes down. A4 is the request, A3 its message port and D5 the last
| event's code.
gameport_mode:
        bsr     open_window
        tst.l   window
        beq     fail
        movea.l 4.w,%a6
        jsr     CreateMsgPort(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq     gameport_fail
        movea.l %d0,%a0
        moveq   #IOSTD_SIZE,%d0
        jsr     CreateIORequest(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     gameport_fail
        lea     gameportname(%pc),%a0
        moveq   #1,%d0
        movea.l %a4,%a1
        moveq   #0,%d1
        jsr     OpenDevice(%a6)
        tst.l   %d0
        bne     gameport_fail
        moveq   #11,%d0                 | GPD_SETCTYPE
        moveq   #1,%d1
        lea     stick_type,%a0
        bsr     gameport_io
        moveq   #13,%d0                 | GPD_SETTRIGGER
        moveq   #8,%d1
        lea     stick_trigger,%a0
        bsr     gameport_io
        lea     msg_ready(%pc),%a0
        moveq   #msg_ready_end-msg_ready,%d3
        bsr     say
1:      moveq   #9,%d0                  | GPD_READEVENT
        moveq   #22,%d1
        lea     event,%a0
        bsr     gameport_io
        move.w  event+ie_Code,%d5
        cmpi.w  #0x69,%d5
        beq.s   3f
        lea     msg_gpfire(%pc),%a0
        moveq   #msg_gpfire_end-msg_gpfire,%d3
        cmpi.w  #0x68,%d5
        beq.s   2f
        cmpi.w  #-1,event+ie_X
        bne.s   1b
        lea     msg_gpleft(%pc),%a0
        moveq   #msg_gpleft_end-msg_gpleft,%d3
2:      bsr     say
        bra.s   1b
3:      movea.l 4.w,%a6
        movea.l %a4,%a1
        jsr     CloseDevice(%a6)
        movea.l %a4,%a0
        jsr     DeleteIORequest(%a6)
        movea.l %a3,%a0
        jsr     DeleteMsgPort(%a6)
        bra     finish

| DoIO of the request with command D0, D1 bytes at A0.
gameport_io:
        move.w  %d0,io_Command(%a4)
        move.l  %d1,io_Length(%a4)
        move.l  %a0,io_Data(%a4)
        movea.l %a4,%a1
        movea.l 4.w,%a6
        jmp     DoIO(%a6)

gameport_fail:
        bsr     close_window
        lea     msg_nogp(%pc),%a0
        moveq   #msg_nogp_end-msg_nogp,%d3
        bra     say_fail

| Reads the stick in port 2 through lowlevel.library, from LIBS: and then
| from RAM:, with a window that has the keys, until its second button goes
| down. A4 is the library.
lowlevel_mode:
        bsr     open_window
        tst.l   window
        beq     fail
        movea.l 4.w,%a6
        lea     lowlevelname(%pc),%a1
        moveq   #40,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        bne.s   1f
        lea     lowlevelram(%pc),%a1
        moveq   #40,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        bne.s   1f
        bsr     close_window
        lea     msg_nolow(%pc),%a0
        moveq   #msg_nolow_end-msg_nolow,%d3
        bra     say_fail
1:      movea.l %d0,%a4
        lea     msg_ready(%pc),%a0
        moveq   #msg_ready_end-msg_ready,%d3
        bsr     say
        moveq   #0,%d6
        move.w  #TURNS-1,%d7
2:      moveq   #1,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        moveq   #1,%d0
        movea.l %a4,%a6
        jsr     ReadJoyPort(%a6)
        bsr     lowlevel_bits
        move.b  %d6,%d0
        move.b  %d1,%d6
        moveq   #'2',%d2
        bsr     report_port
        btst    #5,%d6
        bne.s   3f
        dbra    %d7,2b
3:      movea.l %a4,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)
        bra     finish

| D0 is what ReadJoyPort gave: D1 holds its directions and buttons as the
| UP, DOWN, LEFT, RIGHT, FIRE and FIRE2 bits, and nothing when its top four
| bits do not say a joystick. D2 is the type on the way.
lowlevel_bits:
        moveq   #0,%d1
        move.l  %d0,%d2
        swap    %d2
        andi.w  #0xF000,%d2
        cmpi.w  #0x3000,%d2
        bne.s   1f
        btst    #3,%d0
        beq.s   2f
        ori.b   #UP,%d1
2:      btst    #2,%d0
        beq.s   3f
        ori.b   #DOWN,%d1
3:      btst    #1,%d0
        beq.s   4f
        ori.b   #LEFT,%d1
4:      btst    #0,%d0
        beq.s   5f
        ori.b   #RIGHT,%d1
5:      btst    #22,%d0
        beq.s   6f
        ori.b   #FIRE,%d1
6:      btst    #23,%d0
        beq.s   1f
        ori.b   #FIRE2,%d1
1:      rts

| Opens the window that has the keys; window holds it, 0 when it failed.
open_window:
        movea.l 4.w,%a6
        lea     intuitionname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        move.l  %d0,intuition
        beq.s   1f
        movea.l %d0,%a6
        lea     newwindow,%a0
        jsr     OpenWindow(%a6)
        move.l  %d0,window
1:      rts

close_window:
        move.l  window,%d0
        beq.s   1f
        movea.l %d0,%a0
        movea.l intuition,%a6
        jsr     CloseWindow(%a6)
1:      move.l  intuition,%d0
        beq.s   2f
        movea.l %d0,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)
2:      rts

| Writes D3 bytes at A0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| The serial port's handler: reads the keyboard's byte, pulses CRA's serial
| mode bit to let the next byte in and puts the raw code in the ring, or
| drops it when the ring is full.
handler:
        lea     CIAA,%a0
        move.b  CIASDR(%a0),%d0
        not.b   %d0
        ror.b   #1,%d0
        move.b  CIACRA(%a0),%d1
        bset    #6,%d1
        move.b  %d1,CIACRA(%a0)
        move.b  CIACRA(%a0),%d1
        move.b  CIACRA(%a0),%d1
        move.b  CIACRA(%a0),%d1
        bclr    #6,%d1
        move.b  %d1,CIACRA(%a0)
        move.w  head,%d1
        sub.w   tail,%d1
        cmpi.w  #RING_SIZE,%d1
        bhs.s   1f
        move.w  head,%d1
        andi.w  #RING_MASK,%d1
        lea     ring,%a0
        adda.w  %d1,%a0
        move.b  %d0,(%a0)
        move.w  head,%d1
        addq.w  #1,%d1
        move.w  %d1,head
1:      moveq   #0,%d0
        rts

| Prints every code waiting in the ring and notes Esc's release.
drain_keys:
        move.l  %d4,-(%sp)
1:      move.w  tail,%d4
        cmp.w   head,%d4
        beq.s   2f
        move.w  %d4,%d1
        andi.w  #RING_MASK,%d1
        lea     ring,%a0
        adda.w  %d1,%a0
        moveq   #0,%d0
        move.b  (%a0),%d0
        addq.w  #1,%d4
        move.w  %d4,tail
        cmpi.w  #KEY_ESC_UP,%d0
        bne.s   3f
        move.b  #1,escaped
3:      bsr     say_key
        bra.s   1b
2:      move.l  (%sp)+,%d4
        rts

| Prints the key line of the raw code in D0: bit 7 is the release and the
| other seven bits are two lower-case hex digits.
say_key:
        move.l  %d0,%d2
        andi.w  #0x7F,%d2
        lea     key_down,%a0
        moveq   #key_down_end-key_down,%d3
        btst    #7,%d0
        beq.s   1f
        lea     key_up,%a0
        moveq   #key_up_end-key_up,%d3
1:      move.b  %d2,%d0
        lsr.b   #4,%d0
        bsr.s   hex_digit
        move.b  %d0,13(%a0)
        move.b  %d2,%d0
        andi.b  #0x0F,%d0
        bsr.s   hex_digit
        move.b  %d0,14(%a0)
        bra     say

| D0's lower nibble as the ASCII lower-case hex digit for it, in D0.
hex_digit:
        addi.b  #'0',%d0
        cmpi.b  #'9',%d0
        bls.s   1f
        addi.b  #39,%d0
1:      rts

| D0 is a JOY word: D1 holds its directions as the UP, DOWN, LEFT and RIGHT
| bits.
stick_bits:
        moveq   #0,%d1
        btst    #1,%d0
        beq.s   1f
        ori.b   #RIGHT,%d1
1:      btst    #9,%d0
        beq.s   2f
        ori.b   #LEFT,%d1
2:      move.w  %d0,%d2
        andi.w  #3,%d2
        cmpi.w  #1,%d2
        beq.s   3f
        cmpi.w  #2,%d2
        bne.s   4f
3:      ori.b   #DOWN,%d1
4:      move.w  %d0,%d2
        andi.w  #0x300,%d2
        cmpi.w  #0x100,%d2
        beq.s   5f
        cmpi.w  #0x200,%d2
        bne.s   6f
5:      ori.b   #UP,%d1
6:      rts

| Reads port 2: D0 = its switches as UP, DOWN, LEFT, RIGHT, FIRE and FIRE2.
port2:
        move.l  %d2,-(%sp)
        moveq   #0,%d0
        move.w  JOY1DAT(%a3),%d0
        bsr     stick_bits
        move.b  %d1,%d2
        move.b  (%a2),%d1
        btst    #7,%d1
        bne.s   1f
        ori.b   #FIRE,%d2
1:      move.w  POTGOR(%a3),%d1
        btst    #14,%d1
        bne.s   2f
        ori.b   #FIRE2,%d2
2:      move.b  %d2,%d0
        move.l  (%sp)+,%d2
        rts

| Reads port 1: D0 = its switches as UP, DOWN, LEFT, RIGHT, FIRE and FIRE2.
port1:
        move.l  %d2,-(%sp)
        moveq   #0,%d0
        move.w  JOY0DAT(%a3),%d0
        bsr     stick_bits
        move.b  %d1,%d2
        move.b  (%a2),%d1
        btst    #6,%d1
        bne.s   1f
        ori.b   #FIRE,%d2
1:      move.w  POTGOR(%a3),%d1
        btst    #10,%d1
        bne.s   2f
        ori.b   #FIRE2,%d2
2:      move.b  %d2,%d0
        move.l  (%sp)+,%d2
        rts

| Prints what changed in the port whose digit is D2: D0 is the switches
| before and D1 those now, one bit each for UP, DOWN, LEFT, RIGHT, FIRE and
| FIRE2, and centre when the stick went from a direction to none.
report_port:
        movem.l %d2-%d7/%a2,-(%sp)
        move.b  %d0,%d5
        move.b  %d1,%d6
        move.l  %d2,%d4
        move.b  %d5,%d7
        not.b   %d7
        and.b   %d6,%d7
        lea     port_lines,%a2
1:      tst.b   %d7
        beq.s   3f
        btst    #0,%d7
        beq.s   2f
        move.l  (%a2),%a0
        move.b  %d4,14(%a0)
        move.l  4(%a2),%d3
        bsr     say
2:      addq.l  #8,%a2
        lsr.b   #1,%d7
        bra.s   1b
3:      move.b  %d6,%d0
        andi.b  #DIRECTIONS,%d0
        bne.s   4f
        move.b  %d5,%d0
        andi.b  #DIRECTIONS,%d0
        beq.s   4f
        lea     line_centre,%a0
        move.b  %d4,14(%a0)
        moveq   #line_centre_end-line_centre,%d3
        bsr     say
4:      movem.l (%sp)+,%d2-%d7/%a2
        rts

        .even
interrupt:      .long   0, 0
                .byte   2, 0
                .long   interruptname
                .long   0
                .long   handler

dosname:        .asciz  "dos.library"
ciaaname:       .asciz  "ciaa.resource"
intuitionname:  .asciz  "intuition.library"
interruptname:  .asciz  "joytest"
gameportname:   .asciz  "gameport.device"
lowlevelname:   .asciz  "lowlevel.library"
lowlevelram:    .asciz  "RAM:lowlevel.library"
noresource:     .ascii  "joytest: no ciaa.resource\n"
noresource_end:
cannottake:     .ascii  "joytest: cannot take the keyboard\n"
cannottake_end:
msg_ready:      .ascii  "joytest: ready\n"
msg_ready_end:
msg_done:       .ascii  "joytest: done\n"
msg_done_end:
msg_timeout:    .ascii  "joytest: timed out\n"
msg_timeout_end:
msg_gpfire:     .ascii  "joytest: gameport fire\n"
msg_gpfire_end:
msg_gpleft:     .ascii  "joytest: gameport left\n"
msg_gpleft_end:
msg_nogp:       .ascii  "joytest: no gameport.device\n"
msg_nogp_end:
msg_nolow:      .ascii  "joytest: no lowlevel.library\n"
msg_nolow_end:
        .even

        .data
        .even
port_lines:     .long   line_up, line_up_end-line_up
                .long   line_down, line_down_end-line_down
                .long   line_left, line_left_end-line_left
                .long   line_right, line_right_end-line_right
                .long   line_fire, line_fire_end-line_fire
                .long   line_fire2, line_fire2_end-line_fire2
key_down:       .ascii  "joytest: key 00 down\n"
key_down_end:
key_up:         .ascii  "joytest: key 00 up\n"
key_up_end:
line_up:        .ascii  "joytest: port 0 up\n"
line_up_end:
line_down:      .ascii  "joytest: port 0 down\n"
line_down_end:
line_left:      .ascii  "joytest: port 0 left\n"
line_left_end:
line_right:     .ascii  "joytest: port 0 right\n"
line_right_end:
line_fire:      .ascii  "joytest: port 0 fire\n"
line_fire_end:
line_fire2:     .ascii  "joytest: port 0 fire2\n"
line_fire2_end:
line_centre:    .ascii  "joytest: port 0 centre\n"
line_centre_end:
                .even
newwindow:      .word   100, 60, 200, 50
                .byte   0, 1
                .long   0x400           | IDCMP_RAWKEY: the window has the keys
                .long   0x1000          | WFLG_ACTIVATE
                .long   0, 0, windowtitle, 0, 0
                .word   50, 20, 0xFFFF, 0xFFFF
                .word   1               | WBENCHSCREEN
windowtitle:    .asciz  "joytest"
                .even
stick_type:     .byte   3               | an absolute stick
                .even
stick_trigger:  .word   1, 0, 1, 1      | a button down, every change
                .even

        .bss
        .even
ring:           .skip   RING_SIZE
head:           .skip   2
tail:           .skip   2
escaped:        .skip   1
mode:           .skip   1
taken:          .skip   1
                .even
owner:          .skip   4               | the system's owner of the bit
intuition:      .skip   4
window:         .skip   4
event:          .skip   22              | one InputEvent
