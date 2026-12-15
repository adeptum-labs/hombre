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

| Takes the largest block of fast memory, writes its own address into the
| first long of each 2 MiB step of it and into its last long, and reads
| them all back: guest memory laid over several runs of the PC's memory
| keeps every step apart. Says how large the block is.

        .set    PutStr, -948
        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AvailMem, -216
        .set    MEMF_FAST, 4
        .set    MEMF_LARGEST, 0x20000
        .set    STEP, 0x200000
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     nodos
        movea.l %d0,%a5
        moveq   #RETURN_FAIL,%d6
        move.l  #MEMF_FAST+MEMF_LARGEST,%d1
        jsr     AvailMem(%a6)
        move.l  %d0,%d7
        lea     small(%pc),%a0
        cmpi.l  #0x20000000,%d7
        bls.s   1f
        lea     large(%pc),%a0
        cmpi.l  #0x40000000,%d7
        bls.s   1f
        lea     huge(%pc),%a0
1:      bsr     put
        cmpi.l  #STEP,%d7
        blo     done
        move.l  %d7,%d0
        moveq   #MEMF_FAST,%d1
        movea.l 4.w,%a6
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     noblock
        movea.l %d0,%a2
        move.l  %d0,%d5
        add.l   %d7,%d5
        movea.l %d5,%a1
        subq.l  #4,%a1
| Each step gets its own address, and the last long too.
        movea.l %a2,%a0
2:      move.l  %a0,(%a0)
        adda.l  #STEP,%a0
        cmpa.l  %d5,%a0
        blo.s   2b
        move.l  %a1,(%a1)
| Each still holds it.
        movea.l %a2,%a0
3:      cmpa.l  (%a0),%a0
        bne.s   wrong
        adda.l  #STEP,%a0
        cmpa.l  %d5,%a0
        blo.s   3b
        cmpa.l  (%a1),%a1
        bne.s   wrong
        lea     good(%pc),%a0
        bsr     put
        moveq   #0,%d6
        bra.s   release
wrong:  lea     bad(%pc),%a0
        bsr     put
release:
        movea.l %a2,%a1
        move.l  %d7,%d0
        movea.l 4.w,%a6
        jsr     FreeMem(%a6)
        bra.s   done
noblock:
        lea     none(%pc),%a0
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

| Writes the text at A0 to the output.
put:    move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     PutStr(%a6)
        rts

dosname:        .asciz  "dos.library"
small:          .asciz  "fasttest: largest block at most 512 MiB\n"
large:          .asciz  "fasttest: largest block over 512 MiB\n"
huge:           .asciz  "fasttest: largest block over 1 GiB\n"
good:           .asciz  "fasttest: every 2 MiB step holds its own address\n"
bad:            .asciz  "fasttest: a step holds another address\n"
none:           .asciz  "fasttest: no block\n"
        .even
