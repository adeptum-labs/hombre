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

| Two of these, started with the arguments a and b, show whether they run at
| the same moment on two processors. They meet through the public port
| mpbusy, which a adds, and then each counts in a long of its own while it
| watches the other's. Taking turns on one processor, a program sees the
| other's count change about once a time slice; running beside it, nearly
| every time it looks. Each prints whether it saw ALONGSIDE changes.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    Forbid, -132
        .set    Permit, -138
        .set    AddPort, -354
        .set    RemPort, -360
        .set    FindPort, -390
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198

        .set    LN_TYPE, 8
        .set    LN_NAME, 10
        .set    mp_Flags, 14
        .set    NT_MSGPORT, 4
        .set    PA_IGNORE, 2
        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    RETURN_FAIL, 20

| The block both see: the port, then longs each far enough from the next that
| a processor's stores to one do not slow its looks at another.
        .set    COUNT_A, 64
        .set    COUNT_B, 128
        .set    PARTNER, 192            | b has found the block
        .set    GO, 196                 | a has seen that: both measure
        .set    MEASURED_A, 200         | each has done its looking
        .set    MEASURED_B, 204
        .set    GONE_B, 208             | b touches the block no more
        .set    NAME, 212
        .set    BLOCK_BYTES, 224

        .set    ALONGSIDE, 10000        | changes seen that show it
        .set    LOOKS, 20000000         | the most looks, taken in turns
        .set    WAITS, 500              | the most waits of two ticks
        .set    SPINS, 200000000

        .text
        .globl  _start

| A5 = dos.library, A2 = the block, A3 = own count, A4 = the other's,
| D6 = the argument, D7 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        move.b  (%a0),%d6
        moveq   #RETURN_FAIL,%d7
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done
        cmpi.b  #'b',%d6
        beq     second

| a: adds the port and waits for b to find it.
        move.l  #BLOCK_BYTES,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     close_dos
        move.l  #0x6d706275,NAME(%a2)   | "mpbu"
        move.w  #0x7379,NAME+4(%a2)     | "sy"
        move.b  #NT_MSGPORT,LN_TYPE(%a2)
        move.b  #PA_IGNORE,mp_Flags(%a2)
        lea     NAME(%a2),%a0
        move.l  %a0,LN_NAME(%a2)
        movea.l %a2,%a1
        jsr     AddPort(%a6)
        move.w  #WAITS,%d5
1:      tst.l   PARTNER(%a2)
        bne.s   2f
        bsr     wait_a_moment
        dbra    %d5,1b
        lea     msg_alone(%pc),%a0
        bsr     print
        bra     remove_port
2:      lea     COUNT_A(%a2),%a3
        lea     COUNT_B(%a2),%a4
        move.l  #1,GO(%a2)
        bsr     measure
        move.l  #1,MEASURED_A(%a2)
        move.l  #LOOKS,%d5
3:      addq.l  #1,(%a3)
        tst.l   MEASURED_B(%a2)
        bne.s   4f
        subq.l  #1,%d5
        bne.s   3b
4:      move.w  #WAITS,%d5
5:      tst.l   GONE_B(%a2)
        bne.s   6f
        bsr     wait_a_moment
        dbra    %d5,5b
        | b may still use the block: it stays allocated.
        lea     msg_lost(%pc),%a0
        bsr     print
        bra     close_dos
6:      lea     msg_a_ran(%pc),%a0
        cmpi.l  #ALONGSIDE,%d3
        bhs.s   7f
        lea     msg_a_never(%pc),%a0
7:      bsr     print
        moveq   #0,%d7
remove_port:
        movea.l 4.w,%a6
        movea.l %a2,%a1
        jsr     RemPort(%a6)
        movea.l %a2,%a1
        move.l  #BLOCK_BYTES,%d0
        jsr     FreeMem(%a6)
        bra     close_dos

| b: finds the port, says so and waits for the word to start.
second:
        move.w  #WAITS,%d5
1:      movea.l 4.w,%a6
        jsr     Forbid(%a6)
        lea     portname(%pc),%a1
        jsr     FindPort(%a6)
        movea.l %d0,%a2
        jsr     Permit(%a6)
        move.l  %a2,%d0
        bne.s   2f
        bsr     wait_a_moment
        dbra    %d5,1b
        lea     msg_alone(%pc),%a0
        bsr     print
        bra     close_dos
2:      lea     COUNT_B(%a2),%a3
        lea     COUNT_A(%a2),%a4
        move.l  #1,PARTNER(%a2)
        move.l  #SPINS,%d5
3:      tst.l   GO(%a2)
        bne.s   4f
        subq.l  #1,%d5
        bne.s   3b
        lea     msg_alone(%pc),%a0
        bsr     print
        bra     close_dos
4:      bsr     measure
        move.l  #1,MEASURED_B(%a2)
        move.l  #LOOKS,%d5
5:      addq.l  #1,(%a3)
        tst.l   MEASURED_A(%a2)
        bne.s   6f
        subq.l  #1,%d5
        bne.s   5b
6:      move.l  #1,GONE_B(%a2)
        lea     msg_b_ran(%pc),%a0
        cmpi.l  #ALONGSIDE,%d3
        bhs.s   7f
        lea     msg_b_never(%pc),%a0
7:      bsr     print
        moveq   #0,%d7

close_dos:
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d7,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Counts in (A3) and counts in D3 how often (A4) changed from one look to the
| next, until ALONGSIDE changes or LOOKS looks.
measure:
        moveq   #0,%d3
        move.l  (%a4),%d4
        move.l  #LOOKS,%d5
1:      addq.l  #1,(%a3)
        move.l  (%a4),%d0
        cmp.l   %d4,%d0
        beq.s   2f
        move.l  %d0,%d4
        addq.l  #1,%d3
        cmpi.l  #ALONGSIDE,%d3
        bhs.s   3f
2:      subq.l  #1,%d5
        bne.s   1b
3:      rts

| Delay(2).
wait_a_moment:
        movem.l %d1/%a6,-(%sp)
        movea.l %a5,%a6
        moveq   #2,%d1
        jsr     Delay(%a6)
        movem.l (%sp)+,%d1/%a6
        rts

| Prints NUL-terminated string at A0 through dos Write(Output()).
print:
        movem.l %d2-%d3/%a2/%a6,-(%sp)
        movea.l %a0,%a2
        moveq   #0,%d3
1:      tst.b   (%a0)+
        beq.s   2f
        addq.l  #1,%d3
        bra.s   1b
2:      movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        move.l  %a2,%d2
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a2/%a6
        rts

dosname:        .asciz  "dos.library"
portname:       .asciz  "mpbusy"
msg_a_ran:      .asciz  "mpbusy: A ran alongside B\n"
msg_a_never:    .asciz  "mpbusy: A never ran alongside B\n"
msg_b_ran:      .asciz  "mpbusy: B ran alongside A\n"
msg_b_never:    .asciz  "mpbusy: B never ran alongside A\n"
msg_alone:      .asciz  "mpbusy: no partner\n"
msg_lost:       .asciz  "mpbusy: the partner did not finish\n"
        .even
