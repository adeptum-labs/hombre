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
|
| Returns 0, or 20 without battclock.resource.

        .set    OpenResource, -498
        .set    WriteBattClock, -18
        .set    SECONDS, 1684318830     | since 1 January 1978
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        move.l  %a6,-(%sp)
        movea.l 4.w,%a6
        lea     name(%pc),%a1
        jsr     OpenResource(%a6)
        tst.l   %d0
        beq.s   failed
        movea.l %d0,%a6
        move.l  #SECONDS,%d0
        jsr     WriteBattClock(%a6)
        moveq   #0,%d0
        bra.s   done
failed: moveq   #RETURN_FAIL,%d0
done:   movea.l (%sp)+,%a6
        rts

name:   .asciz  "battclock.resource"
        .even
