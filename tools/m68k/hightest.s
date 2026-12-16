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

| Writes 512 MiB to a file in RAM:, one MiB at a time with its number in
| its first long, says whether fast memory paid for it, reads it back and
| deletes it.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AvailMem, -216
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    Open, -30
        .set    Close, -36
        .set    Read, -42
        .set    Write, -48
        .set    DeleteFile, -72
        .set    PutStr, -948
        .set    MEMF_ANY, 0
        .set    MEMF_PUBLIC, 1
        .set    MODE_OLDFILE, 1005
        .set    MODE_NEWFILE, 1006
        .set    MIB, 0x100000
        .set    COUNT, 512
        .set    SLACK, 0x1000000
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = the buffer, D7 = the file, D5 = AvailMem before,
| D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d6
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     nodos
        movea.l %d0,%a5
        move.l  #MIB,%d0
        moveq   #MEMF_PUBLIC,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     nobuffer
        movea.l %d0,%a4
        moveq   #MEMF_ANY,%d1
        jsr     AvailMem(%a6)
        move.l  %d0,%d5
        lea     ramname(%pc),%a0
        move.l  %a0,%d1
        move.l  #MODE_NEWFILE,%d2
        movea.l %a5,%a6
        jsr     Open(%a6)
        move.l  %d0,%d7
        beq     wrong
        moveq   #0,%d4
1:      move.l  %d4,(%a4)
        move.l  %d7,%d1
        move.l  %a4,%d2
        move.l  #MIB,%d3
        jsr     Write(%a6)
        cmp.l   #MIB,%d0
        bne     close_wrong
        addq.l  #1,%d4
        cmpi.l  #COUNT,%d4
        blo.s   1b
        move.l  %d7,%d1
        jsr     Close(%a6)
| What the file took from fast memory; less, as it may be, is none.
        movea.l 4.w,%a6
        moveq   #MEMF_ANY,%d1
        jsr     AvailMem(%a6)
        sub.l   %d0,%d5
        lea     alone(%pc),%a0
        cmpi.l  #SLACK,%d5
        blt.s   2f
        lea     took(%pc),%a0
2:      bsr     put
        lea     ramname(%pc),%a0
        move.l  %a0,%d1
        move.l  #MODE_OLDFILE,%d2
        jsr     Open(%a6)
        move.l  %d0,%d7
        beq     wrong
        moveq   #0,%d4
3:      move.l  %d7,%d1
        move.l  %a4,%d2
        move.l  #MIB,%d3
        jsr     Read(%a6)
        cmp.l   #MIB,%d0
        bne     close_wrong
        cmp.l   (%a4),%d4
        bne     close_wrong
        addq.l  #1,%d4
        cmpi.l  #COUNT,%d4
        blo.s   3b
        move.l  %d7,%d1
        jsr     Close(%a6)
        lea     back(%pc),%a0
        bsr     put
        moveq   #0,%d6
        bra.s   delete
close_wrong:
        move.l  %d7,%d1
        movea.l %a5,%a6
        jsr     Close(%a6)
wrong:  lea     bad(%pc),%a0
        bsr     put
        moveq   #RETURN_FAIL,%d6
delete: lea     ramname(%pc),%a0
        move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     DeleteFile(%a6)
        movea.l %a4,%a1
        move.l  #MIB,%d0
        movea.l 4.w,%a6
        jsr     FreeMem(%a6)
        bra.s   done
nobuffer:
        lea     bad(%pc),%a0
        bsr     put
done:   movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

nodos:  moveq   #RETURN_FAIL,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Writes the text at A0 to the output; A6 is dos.library afterwards.
put:    move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     PutStr(%a6)
        rts

dosname:        .asciz  "dos.library"
ramname:        .asciz  "RAM:hightest.dat"
alone:          .asciz  "hightest: RAM: left fast memory alone\n"
took:           .asciz  "hightest: RAM: took fast memory\n"
back:           .asciz  "hightest: 512 MiB read back\n"
bad:            .asciz  "hightest: wrong\n"
        .even
