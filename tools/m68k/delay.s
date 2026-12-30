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

| Delay: waits five seconds through dos.library Delay, giving the slow
| test disk's startup script a moment to type into. Returns 0, or 20 when
| dos.library does not open.

        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    Delay, -198
        .set    TICKS, 250
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, D2 = the return code.
_start:
        movem.l %d2/%a5-%a6,-(%sp)
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq.s   failed
        move.w  #TICKS,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        moveq   #0,%d2
        bra.s   done
failed:
        moveq   #RETURN_FAIL,%d2
done:
        move.l  %d2,%d0
        movem.l (%sp)+,%d2/%a5-%a6
        rts

dosname:        .asciz  "dos.library"
        .even
