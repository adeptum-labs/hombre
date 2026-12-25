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

| Sets the battery clock to 17 May 2031, 10:20:30, as SetClock SAVE does with
| the system's time, for the boot check that restarts and reads it back.
| Intuition's CurrentTime has to show the battery clock's time before that.
|
| Returns 0, 10 when the two clocks differ by more than two seconds, or 20
| without battclock.resource or intuition.library.

        .set    OpenResource, -498
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    ReadBattClock, -12
        .set    WriteBattClock, -18
        .set    CurrentTime, -84
        .set    SECONDS, 1684318830     | since 1 January 1978
        .set    RETURN_ERROR, 10
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = battclock.resource, D2 = the seconds CurrentTime gives, then the
| return code.
_start:
        movem.l %d2/%a5-%a6,-(%sp)
        movea.l 4.w,%a6
        lea     clockname(%pc),%a1
        jsr     OpenResource(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq.s   failed
        lea     intuiname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq.s   failed
        movea.l %d0,%a6
        subq.l  #8,%sp
        movea.l %sp,%a0
        lea     4(%sp),%a1
        jsr     CurrentTime(%a6)
        move.l  (%sp),%d2
        addq.l  #8,%sp
        movea.l %a6,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)

        movea.l %a5,%a6
        jsr     ReadBattClock(%a6)
        sub.l   %d2,%d0
        addq.l  #2,%d0
        moveq   #RETURN_ERROR,%d2
        cmpi.l  #4,%d0
        bhi.s   done                    | unsigned: outside -2 to 2
        move.l  #SECONDS,%d0
        jsr     WriteBattClock(%a6)
        moveq   #0,%d2
        bra.s   done
failed: moveq   #RETURN_FAIL,%d2
done:   move.l  %d2,%d0
        movem.l (%sp)+,%d2/%a5-%a6
        rts

clockname:
        .asciz  "battclock.resource"
intuiname:
        .asciz  "intuition.library"
        .even
