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

| Reads the long at the top of the highest memory exec lists, which lies
| past every MemHeader, and so ends with a bus error. In the fault kernel,
| which leaves memory there unmapped inside the bounds translated code
| checks, the read takes a CPU exception in the translated code on the way.

        .set    PutStr, -948
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    MemList, 322
        .set    mh_Upper, 24
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %a5-%a6,-(%sp)
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq.s   fail
        movea.l %d0,%a5
        lea     message(%pc),%a0
        move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     PutStr(%a6)
        movea.l 4.w,%a6
| D0 = the highest mh_Upper of the list.
        moveq   #0,%d0
        movea.l MemList(%a6),%a0
1:      tst.l   (%a0)
        beq.s   2f
        cmp.l   mh_Upper(%a0),%d0
        bhs.s   3f
        move.l  mh_Upper(%a0),%d0
3:      movea.l (%a0),%a0
        bra.s   1b
2:      movea.l %d0,%a0
        move.l  (%a0),%d0
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        moveq   #0,%d0
        movem.l (%sp)+,%a5-%a6
        rts

fail:   moveq   #RETURN_FAIL,%d0
        movem.l (%sp)+,%a5-%a6
        rts

dosname:        .asciz  "dos.library"
message:        .asciz  "holetest: reading past the top of memory\n"
        .even
