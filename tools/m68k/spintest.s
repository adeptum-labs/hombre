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

| Keeps the processor to itself until something ends it: prints a line, takes
| Forbid unless its argument starts with n, and loops. With an argument that
| starts with t it holds Forbid for HOLD_TICKS only: it says so before it
| forbids, watches the clock, permits, says that too and loops on. With one
| that starts with s it runs "spintest n" through System(), which spins in a
| run nested in that call. With one that starts with f it does so under
| Forbid, and with d it first waits a second, so that it may go on on another
| processor, and then does as with f. With one that starts with i it takes
| Disable in place of Forbid, and with v it goes into supervisor mode
| through SuperState and masks every interrupt level there.

        .set    Disable, -120
        .set    Forbid, -132
        .set    SuperState, -150
        .set    Permit, -138
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    Write, -48
        .set    Output, -60
        .set    DateStamp, -192
        .set    Delay, -198
        .set    SystemTagList, -606

        .set    ds_Minute, 4
        .set    ds_Tick, 8
        .set    DATESTAMP_BYTES, 12
        .set    TICKS_PER_MINUTE, 3000
        .set    HOLD_TICKS, 400
        .set    DELAY_TICKS, 50
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d3/%a5-%a6,-(%sp)
        moveq   #0,%d3
        move.b  (%a0),%d3
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq.s   fail
        movea.l %d0,%a5
        lea     message(%pc),%a0
        moveq   #message_end-message,%d0
        bsr     print
        movea.l 4.w,%a6
        cmpi.b  #'n',%d3
        beq.s   spin
        cmpi.b  #'t',%d3
        beq.s   timed
        cmpi.b  #'s',%d3
        beq.s   nested
        cmpi.b  #'f',%d3
        beq.s   held
        cmpi.b  #'d',%d3
        beq.s   later
        cmpi.b  #'i',%d3
        beq.s   disabled
        cmpi.b  #'v',%d3
        beq.s   supervisor
        jsr     Forbid(%a6)
spin:   bra.s   spin

disabled:
        jsr     Disable(%a6)
        bra.s   spin

supervisor:
        jsr     SuperState(%a6)
        ori.w   #0x0700,%sr
        bra.s   spin

fail:   moveq   #RETURN_FAIL,%d0
        movem.l (%sp)+,%d2-%d3/%a5-%a6
        rts

| Waits, then forbids and goes on as nested does.
later:  moveq   #DELAY_TICKS,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        movea.l 4.w,%a6
held:   jsr     Forbid(%a6)

| Runs "spintest n" through System, so that it spins in a run inside a native.
nested: lea     inner(%pc),%a0
        move.l  %a0,%d1
        moveq   #0,%d2
        movea.l %a5,%a6
        jsr     SystemTagList(%a6)
        movea.l 4.w,%a6
        bra.s   spin

| D4 = the time Forbid was taken, in ticks since midnight.
timed:  lea     forbidding(%pc),%a0
        moveq   #forbidding_end-forbidding,%d0
        bsr.s   print
        movea.l 4.w,%a6
        jsr     Forbid(%a6)
        bsr.s   now
        move.l  %d0,%d4
1:      move.w  #20000,%d0
2:      dbra    %d0,2b
        bsr.s   now
        sub.l   %d4,%d0
        cmpi.l  #HOLD_TICKS,%d0
        blo.s   1b
        movea.l 4.w,%a6
        jsr     Permit(%a6)
        lea     permitted(%pc),%a0
        moveq   #permitted_end-permitted,%d0
        bsr.s   print
        bra.s   spin

| Writes the D0 bytes at A0 to the output.
print:  movem.l %d2-%d3/%a6,-(%sp)
        move.l  %a0,%d2
        move.l  %d0,%d3
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a6
        rts

| D0 = the clock's ticks since midnight.
now:    lea     -DATESTAMP_BYTES(%sp),%sp
        move.l  %sp,%d1
        movea.l %a5,%a6
        jsr     DateStamp(%a6)
        move.l  ds_Minute(%sp),%d0
        mulu    #TICKS_PER_MINUTE,%d0
        add.l   ds_Tick(%sp),%d0
        lea     DATESTAMP_BYTES(%sp),%sp
        rts

dosname:        .asciz  "dos.library"
message:        .ascii  "spintest: spinning\n"
message_end:
forbidding:     .ascii  "spintest: forbidding\n"
forbidding_end:
permitted:      .ascii  "spintest: permitted\n"
permitted_end:
inner:          .asciz  "spintest n"
        .even
