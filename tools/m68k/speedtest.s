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

| Runs rounds of 20000 turns of add, xor, rotate and add, with D1 reloaded
| each round and the sum stored in a long of its own data. After each round
| it reads the left mouse button and the clock through dos.library's
| DateStamp, and stops when the button is pressed or 1500 ticks (30 seconds)
| have passed. It then prints "speedtest: done" and returns 0. The loop
| touches no custom chip and waits for nothing.
|
| Returns 20 when dos.library cannot be opened.

        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    Output, -60
        .set    Write, -48
        .set    DateStamp, -192

        .set    ds_Minute, 4
        .set    ds_Tick, 8
        .set    DATESTAMP_BYTES, 12
        .set    TICKS_PER_MINUTE, 3000

        .set    CIAA_PRA, 0xBFE001
        .set    CIAB_GAMEPORT0, 6

        .set    ROUND_TURNS, 20000
        .set    RUN_TICKS, 1500
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = DosBase, D4 = the clock's ticks since midnight when the run began,
| D5 = ticks since then, D0, D2 and D3 = the arithmetic state, D1 = the
| inner loop counter, D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #RETURN_FAIL,%d6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     done
        movea.l %d0,%a5
        bsr     now
        move.l  %d0,%d4
        moveq   #0,%d0
        moveq   #0,%d2
        moveq   #0,%d3

round:
        move.w  #ROUND_TURNS-1,%d1
loop:
        addq.l  #3,%d0
        eor.l   %d0,%d2
        rol.l   #1,%d2
        add.l   %d2,%d3
        dbf     %d1,loop
        move.l  %d3,result
        btst    #CIAB_GAMEPORT0,CIAA_PRA
        beq.s   finished
        bsr     elapsed
        cmpi.l  #RUN_TICKS,%d5
        blo.s   round

finished:
        lea     message(%pc),%a0
        moveq   #message_end-message,%d0
        bsr     print
        movea.l %a5,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)
        moveq   #0,%d6

done:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Writes the D0 bytes at A0 to the output.
print:
        movem.l %d2-%d3/%a6,-(%sp)
        move.l  %a0,%d2
        move.l  %d0,%d3
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a6
        rts

| D0 = the clock's ticks since midnight.
now:
        lea     -DATESTAMP_BYTES(%sp),%sp
        move.l  %sp,%d1
        movea.l %a5,%a6
        jsr     DateStamp(%a6)
        move.l  ds_Minute(%sp),%d0
        mulu    #TICKS_PER_MINUTE,%d0
        add.l   ds_Tick(%sp),%d0
        lea     DATESTAMP_BYTES(%sp),%sp
        rts

| D5 = the clock's ticks since the time in D4, leaving D0 as it was.
elapsed:
        move.l  %d0,-(%sp)
        bsr.s   now
        move.l  %d0,%d5
        move.l  (%sp)+,%d0
        sub.l   %d4,%d5
        rts

dosname:        .asciz  "dos.library"
message:        .ascii  "speedtest: done\n"
message_end:
        .even

        .data
        .even
result:         .long   0
