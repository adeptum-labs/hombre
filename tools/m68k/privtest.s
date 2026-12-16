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

| Uses the private memory of exec 60.1. Without an argument it allocates
| 64 MiB and checks a pattern in them, copies through CopyMem, switches
| the banks of a store, has a task of its own write to the memory, and has
| dos write and read it. With an argument that starts with h it allocates
| 2 MiB, writes to them and waits five seconds, ending without freeing
| them. With one that starts with p it waits a second, allocates 2 MiB of
| its own at the same address, finds them clear, frees them and reads them
| again, which ends it with a bus error.
| With one that starts with m it starts 80 copies of itself with the
| argument k, which each keep 2 MiB for a minute, and waits until the pool
| shows all of them holding their memory at once.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AddTask, -282
        .set    FindTask, -294
        .set    Wait, -318
        .set    Signal, -324
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    CopyMem, -624
        .set    AllocPrivate, -3000
        .set    FreePrivate, -3006
        .set    CreatePrivateStore, -3012
        .set    DeletePrivateStore, -3018
        .set    MapPrivate, -3024
        .set    UnmapPrivate, -3030
        .set    PrivateInfo, -3036
        .set    Open, -30
        .set    Close, -36
        .set    Read, -42
        .set    Write, -48
        .set    DeleteFile, -72
        .set    Delay, -198
        .set    PutStr, -948
        .set    Input, -54
        .set    Output, -60
        .set    SystemTagList, -606

        .set    LIB_VERSION, 20
        .set    LIB_REVISION, 22
        .set    LIB_IDSTRING, 24
        .set    LN_TYPE, 8
        .set    LN_NAME, 10
        .set    TC_SPREG, 54
        .set    TC_SPLOWER, 58
        .set    TC_SPUPPER, 62
        .set    TC_SIZE, 92
        .set    NT_TASK, 1
        .set    MEMF_PUBLIC, 1
        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    STACK_BYTES, 4096
        .set    SIGBREAKF_CTRL_E, 0x4000
        .set    MODE_OLDFILE, 1005
        .set    MODE_NEWFILE, 1006
        .set    pi_Size, 0
        .set    INFO_BYTES, 36
        .set    pi_PoolUnits, 24
        .set    SYS_Input, 0x80000021
        .set    SYS_Output, 0x80000022
        .set    SYS_Asynch, 0x80000023
        .set    TAG_DONE, 0
        .set    PROGRAMS, 80
        .set    KEEP_TICKS, 3000

        .set    WINDOW, 0x80000000
        .set    UNIT, 0x200000
        .set    BIG, 0x4000000
        .set    FILE_BYTES, 0x100000
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A2 = the private memory, D6 = the argument's first
| character, D7 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        move.b  (%a0),%d6
        moveq   #RETURN_FAIL,%d7
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     nodos
        movea.l %d0,%a5
        bsr     has_private
        tst.l   %d0
        beq     wrong
        cmpi.b  #'k',%d6
        beq     keep
        cmpi.b  #'m',%d6
        beq     many
        cmpi.b  #'h',%d6
        beq     hold
        cmpi.b  #'p',%d6
        beq     peek
        lea     msg_has(%pc),%a0
        bsr     put
        movea.l 4.w,%a6
        lea     info,%a0
        move.l  #INFO_BYTES,pi_Size(%a0)
        jsr     PrivateInfo(%a6)
        tst.l   %d0
        beq     none
        cmpi.l  #INFO_BYTES,%d0
        bne     wrong

| 64 MiB at the start of the window, each long holding its address.
        move.l  #BIG,%d0
        moveq   #0,%d1
        jsr     AllocPrivate(%a6)
        cmpi.l  #WINDOW,%d0
        bne     wrong
        movea.l %d0,%a2
        move.l  %a2,priv_base
        movea.l %a2,%a0
        move.l  #BIG/4,%d2
1:      move.l  %a0,(%a0)+
        subq.l  #1,%d2
        bne.s   1b
        movea.l %a2,%a0
        move.l  #BIG/4,%d2
2:      cmpa.l  (%a0),%a0
        bne     wrong
        addq.l  #4,%a0
        subq.l  #1,%d2
        bne.s   2b
        lea     msg_pattern(%pc),%a0
        bsr     put

| CopyMem from private memory into fast memory, and back.
        movea.l 4.w,%a6
        move.l  #4096,%d0
        moveq   #MEMF_PUBLIC,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     wrong
        movea.l %d0,%a3
        movea.l %a2,%a0
        adda.l  #0x3000000,%a0
        move.l  %a0,%d3
        movea.l %a3,%a1
        move.l  #4096,%d0
        jsr     CopyMem(%a6)
        cmp.l   (%a3),%d3
        bne     wrong
        move.l  #0x55555555,(%a3)
        movea.l %a3,%a0
        lea     4096(%a2),%a1
        move.l  #4096,%d0
        jsr     CopyMem(%a6)
        cmpi.l  #0x55555555,4096(%a2)
        bne     wrong
        movea.l %a3,%a1
        move.l  #4096,%d0
        jsr     FreeMem(%a6)
        lea     msg_copy(%pc),%a0
        bsr     put

| A store of two units, shown one at a time at the same address.
        movea.l 4.w,%a6
        move.l  #2*UNIT,%d0
        moveq   #0,%d1
        jsr     CreatePrivateStore(%a6)
        move.l  %d0,%d4
        beq     wrong
        movea.l %d4,%a0
        moveq   #0,%d0
        move.l  #UNIT,%d1
        suba.l  %a1,%a1
        jsr     MapPrivate(%a6)
        tst.l   %d0
        beq     wrong
        movea.l %d0,%a4
        move.l  #0x424E4B30,(%a4)
        bsr     unmap_a4
        movea.l %d4,%a0
        move.l  #UNIT,%d0
        move.l  #UNIT,%d1
        movea.l %a4,%a1
        jsr     MapPrivate(%a6)
        cmpa.l  %d0,%a4
        bne     wrong
        tst.l   (%a4)
        bne     wrong
        move.l  #0x424E4B31,(%a4)
        bsr     unmap_a4
        movea.l %d4,%a0
        moveq   #0,%d0
        move.l  #UNIT,%d1
        movea.l %a4,%a1
        jsr     MapPrivate(%a6)
        cmpa.l  %d0,%a4
        bne     wrong
        cmpi.l  #0x424E4B30,(%a4)
        bne     wrong
        movea.l %d4,%a0
        jsr     DeletePrivateStore(%a6)
        lea     msg_store(%pc),%a0
        bsr     put

| A task of the program writes to the memory. Its Task and stack stay
| allocated: it ends on its own after its signal, and freeing them here
| would race that end.
        movea.l 4.w,%a6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        move.l  %d0,parent_task
        move.l  #TC_SIZE,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     wrong
        movea.l %d0,%a4
        move.l  #STACK_BYTES,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     wrong
        movea.l %d0,%a3
        move.b  #NT_TASK,LN_TYPE(%a4)
        lea     childname(%pc),%a0
        move.l  %a0,LN_NAME(%a4)
        move.l  %a3,TC_SPLOWER(%a4)
        lea     STACK_BYTES(%a3),%a0
        move.l  %a0,TC_SPUPPER(%a4)
        move.l  %a0,TC_SPREG(%a4)
        movea.l %a4,%a1
        lea     child(%pc),%a2
        suba.l  %a3,%a3
        jsr     AddTask(%a6)
        movea.l priv_base,%a2
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Wait(%a6)
        cmpi.l  #0x4B494421,8(%a2)
        bne     wrong
        lea     msg_task(%pc),%a0
        bsr     put

| dos writes 1 MiB from private memory to RAM: and reads it back 32 MiB
| further on.
        lea     ramname(%pc),%a0
        move.l  %a0,%d1
        move.l  #MODE_NEWFILE,%d2
        movea.l %a5,%a6
        jsr     Open(%a6)
        move.l  %d0,%d5
        beq     wrong
        move.l  %d5,%d1
        move.l  %a2,%d2
        move.l  #FILE_BYTES,%d3
        jsr     Write(%a6)
        move.l  %d0,%d4
        move.l  %d5,%d1
        jsr     Close(%a6)
        cmpi.l  #FILE_BYTES,%d4
        bne     wrong
        lea     ramname(%pc),%a0
        move.l  %a0,%d1
        move.l  #MODE_OLDFILE,%d2
        jsr     Open(%a6)
        move.l  %d0,%d5
        beq     wrong
        move.l  %d5,%d1
        move.l  %a2,%d2
        addi.l  #0x2000000,%d2
        move.l  #FILE_BYTES,%d3
        jsr     Read(%a6)
        move.l  %d0,%d4
        move.l  %d5,%d1
        jsr     Close(%a6)
        cmpi.l  #FILE_BYTES,%d4
        bne     wrong
        movea.l %a2,%a0
        movea.l %a2,%a1
        adda.l  #0x2000000,%a1
        move.l  #FILE_BYTES/4,%d2
3:      cmpm.l  (%a0)+,(%a1)+
        bne     wrong
        subq.l  #1,%d2
        bne.s   3b
        lea     ramname(%pc),%a0
        move.l  %a0,%d1
        jsr     DeleteFile(%a6)
        lea     msg_dos(%pc),%a0
        bsr     put
        movea.l 4.w,%a6
        movea.l %a2,%a1
        jsr     FreePrivate(%a6)
        moveq   #0,%d7
        bra     done

| Holds 2 MiB for five seconds and ends without freeing them.
hold:
        movea.l 4.w,%a6
        move.l  #UNIT,%d0
        moveq   #0,%d1
        jsr     AllocPrivate(%a6)
        cmpi.l  #WINDOW,%d0
        bne     wrong
        movea.l %d0,%a2
        move.l  #0x484F4C44,(%a2)
        lea     msg_holding(%pc),%a0
        bsr     put
        move.l  #250,%d1
        jsr     Delay(%a6)
        moveq   #0,%d7
        bra     done

| Gets the same address as the holder, with memory of its own there.
peek:
        movea.l %a5,%a6
        moveq   #50,%d1
        jsr     Delay(%a6)
        movea.l 4.w,%a6
        move.l  #UNIT,%d0
        moveq   #0,%d1
        jsr     AllocPrivate(%a6)
        cmpi.l  #WINDOW,%d0
        bne     wrong
        movea.l %d0,%a2
        tst.l   (%a2)
        bne     wrong
        lea     msg_not_here(%pc),%a0
        bsr     put
        movea.l 4.w,%a6
        movea.l %a2,%a1
        jsr     FreePrivate(%a6)
        lea     msg_again(%pc),%a0
        bsr     put
| Gone from the window: this read ends the program with a bus error.
        move.l  (%a2),%d0
        bra     wrong

| Keeps 2 MiB for a minute, with its task's address in them, for the m
| mode; they must still hold it at the end.
keep:
        movea.l 4.w,%a6
        move.l  #UNIT,%d0
        moveq   #0,%d1
        jsr     AllocPrivate(%a6)
        cmpi.l  #WINDOW,%d0
        bne     wrong
        movea.l %d0,%a2
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        move.l  %d0,%d5
        move.l  %d0,(%a2)
        movea.l %a5,%a6
        move.l  #KEEP_TICKS,%d1
        jsr     Delay(%a6)
        cmp.l   (%a2),%d5
        bne     wrong
        moveq   #0,%d7
        bra     done

| Starts PROGRAMS copies of itself that keep memory, each a program of its
| own, and waits up to 50 seconds for the pool to show all of them
| holding it at once. D5 = the pool's units before them.
many:
        movea.l 4.w,%a6
        bsr     pool_units
        tst.l   %d0
        beq     none
        move.l  %d0,%d5
        movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,tags+4
        jsr     Output(%a6)
        move.l  %d0,tags+12
        moveq   #PROGRAMS-1,%d4
1:      lea     keepcmd(%pc),%a0
        move.l  %a0,%d1
        lea     tags,%a0
        move.l  %a0,%d2
        jsr     SystemTagList(%a6)
        tst.l   %d0
        bne     wrong
        dbra    %d4,1b
        move.l  #250,%d4
2:      moveq   #10,%d1
        jsr     Delay(%a6)
        movea.l 4.w,%a6
        bsr     pool_units
        movea.l %a5,%a6
        move.l  %d5,%d1
        sub.l   %d0,%d1
        cmpi.l  #PROGRAMS,%d1
        bge.s   3f
        subq.l  #1,%d4
        bne.s   2b
        bra     wrong
3:      lea     msg_many(%pc),%a0
        bsr     put
        moveq   #0,%d7
        bra     done

none:   lea     msg_none(%pc),%a0
        bsr     put
        moveq   #0,%d7
        bra     done

wrong:  lea     msg_wrong(%pc),%a0
        bsr     put
        moveq   #RETURN_FAIL,%d7
done:   movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        move.l  %d7,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

nodos:  moveq   #RETURN_FAIL,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Hides the unit at A4. A6 = exec.
unmap_a4:
        movea.l %a4,%a1
        move.l  #UNIT,%d0
        jsr     UnmapPrivate(%a6)
        rts

| D0 = the units left in the pool, 0 on a machine without private memory.
| A6 = exec.
pool_units:
        lea     info,%a0
        move.l  #INFO_BYTES,pi_Size(%a0)
        jsr     PrivateInfo(%a6)
        tst.l   %d0
        beq.s   1f
        move.l  info+pi_PoolUnits,%d0
1:      rts

| D0 = 1 when exec is Hombre's, 60.1 or later; 0 otherwise. A6 = exec.
has_private:
        movem.l %d2/%a2,-(%sp)
        moveq   #0,%d0
        cmpi.w  #60,LIB_VERSION(%a6)
        blo.s   9f
        bhi.s   1f
        tst.w   LIB_REVISION(%a6)
        beq.s   9f
1:      movea.l LIB_IDSTRING(%a6),%a0
2:      tst.b   (%a0)
        beq.s   9f
        movea.l %a0,%a1
        lea     hombre(%pc),%a2
3:      move.b  (%a2)+,%d2
        beq.s   4f
        cmp.b   (%a1)+,%d2
        beq.s   3b
        addq.l  #1,%a0
        bra.s   2b
4:      moveq   #1,%d0
9:      movem.l (%sp)+,%d2/%a2
        rts

| The task of the program: writes to its private memory and tells the
| program.
child:
        movea.l 4.w,%a6
        movea.l priv_base,%a0
        move.l  #0x4B494421,8(%a0)
        movea.l parent_task,%a1
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Signal(%a6)
        rts

| Writes the text at A0 to the output; A6 is dos.library afterwards.
put:    move.l  %a0,%d1
        movea.l %a5,%a6
        jsr     PutStr(%a6)
        rts

dosname:        .asciz  "dos.library"
hombre:         .asciz  "(Hombre)"
ramname:        .asciz  "RAM:privtest.dat"
childname:      .asciz  "privtest.child"
keepcmd:        .asciz  "C:privtest k"
msg_has:        .asciz  "privtest: exec offers private memory\n"
msg_none:       .asciz  "privtest: no private memory on this machine\n"
msg_pattern:    .asciz  "privtest: 64 MiB of private memory hold their pattern\n"
msg_copy:       .asciz  "privtest: CopyMem reaches private memory\n"
msg_store:      .asciz  "privtest: a store keeps its contents across maps\n"
msg_task:       .asciz  "privtest: a task of the program shares it\n"
msg_dos:        .asciz  "privtest: dos reads and writes private memory\n"
msg_holding:    .asciz  "privtest: holding\n"
msg_not_here:   .asciz  "privtest: another program's memory is not here\n"
msg_again:      .asciz  "privtest: freed, reading it again\n"
msg_many:       .asciz  "privtest: 80 programs hold private memory at once\n"
msg_wrong:      .asciz  "privtest: wrong\n"
        .even
        .data
        .even
priv_base:      .long   0
parent_task:    .long   0
info:           .space  INFO_BYTES
| SystemTagList's tags; the handles go in at run time.
tags:           .long   SYS_Input, 0, SYS_Output, 0, SYS_Asynch, 1, TAG_DONE
