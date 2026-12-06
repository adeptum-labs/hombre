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

| Holds Exec to what programs rely on while tasks run side by side:
|
|  - WORKERS tasks each add to longs they share, ROUNDS times each, one long
|    under Forbid, one under Disable, one under a semaphore, one after the
|    inline FORBID macro, one under dos.library's LockDosList, one behind a
|    byte taken with BSET and given back with BCLR, and one with nothing at
|    all. Each addition takes a while between its load and its store. Every
|    long but the last must come out exact. Each round also allocates and
|    frees memory.
|  - Under LockDosList the workers also add one to two longs in turn, a
|    while apart, and under Forbid alone, by the call and inline, they look
|    whether the two are the same. A Forbid must never find them apart, as
|    on AmigaOS, where LockDosList forbids.
|  - A task and its parent wake each other with signals ECHOES times.
|  - A task that spins is removed, and must count no further.

        .set    Disable, -120
        .set    Enable, -126
        .set    Forbid, -132
        .set    Permit, -138
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    AddTask, -282
        .set    RemTask, -288
        .set    FindTask, -294
        .set    SetSignal, -306
        .set    Wait, -318
        .set    Signal, -324
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    InitSemaphore, -558
        .set    ObtainSemaphore, -564
        .set    ReleaseSemaphore, -570

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198
        .set    LockDosList, -654
        .set    UnLockDosList, -660

        .set    LDF_WRITE_DEVICES, 6
        .set    TDNestCnt, 295
        .set    LN_TYPE, 8
        .set    LN_NAME, 10
        .set    TC_SPREG, 54
        .set    TC_SPLOWER, 58
        .set    TC_SPUPPER, 62
        .set    TC_SIZE, 92
        .set    SS_SIZE, 46

        .set    NT_TASK, 1
        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    STACK_BYTES, 4096
        .set    TASK_BYTES, TC_SIZE+4+STACK_BYTES
        .set    SIGBREAKF_CTRL_E, 0x4000
        .set    SIGBREAKF_CTRL_F, 0x8000
        .set    RETURN_FAIL, 20

        .set    WORKERS, 4
        .set    ROUNDS, 2000
        .set    TOTAL, WORKERS*ROUNDS
        .set    ECHOES, 2000
        .set    WAITS, 500

| Adds one to a shared long with room for another task to come between.
        .macro  add_one counter
        move.l  \counter,%d0
        moveq   #99,%d1
9:      dbra    %d1,9b
        addq.l  #1,%d0
        move.l  %d0,\counter
        .endm

| Prints ok or wrong for a counter that must have come to TOTAL.
        .macro  check_total counter, ok, wrong
        lea     \ok(%pc),%a0
        cmpi.l  #TOTAL,\counter
        beq.s   8f
        lea     \wrong(%pc),%a0
        moveq   #RETURN_FAIL,%d7
8:      bsr     print
        .endm

        .text
        .globl  _start

| A5 = dos.library, D7 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d7
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        move.l  %d0,dos_base
        beq     done
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        move.l  %d0,parent
        lea     semaphore,%a0
        jsr     InitSemaphore(%a6)
        moveq   #0,%d7

| Part 1: the shared longs.
        lea     workers,%a2
        moveq   #WORKERS-1,%d2
1:      lea     worker_name,%a0
        lea     worker(%pc),%a1
        bsr     start_task
        move.l  %d0,(%a2)+
        beq     no_task
        dbra    %d2,1b
2:      cmpi.l  #WORKERS,finished
        beq.s   3f
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Wait(%a6)
        bra.s   2b
        | Each worker forbade before its last signal, so none is left here.
        | The last signal may still be pending.
3:      moveq   #0,%d0
        move.l  #SIGBREAKF_CTRL_E,%d1
        jsr     SetSignal(%a6)
        lea     workers,%a2
        moveq   #WORKERS-1,%d2
4:      move.l  (%a2)+,%d0
        bsr     free_task
        dbra    %d2,4b
        check_total count_forbid, msg_forbid_ok, msg_forbid_wrong
        check_total count_disable, msg_disable_ok, msg_disable_wrong
        check_total count_semaphore, msg_semaphore_ok, msg_semaphore_wrong
        check_total count_inline, msg_inline_ok, msg_inline_wrong
        check_total count_doslist, msg_doslist_ok, msg_doslist_wrong
        lea     msg_pair_ok(%pc),%a0
        tst.l   pair_apart
        beq.s   5f
        lea     msg_pair_wrong(%pc),%a0
        moveq   #RETURN_FAIL,%d7
5:      bsr     print
        check_total count_bset, msg_bset_ok, msg_bset_wrong
        lea     msg_unguarded_whole(%pc),%a0
        cmpi.l  #TOTAL,count_unguarded
        beq.s   5f
        lea     msg_unguarded_lost(%pc),%a0
5:      bsr     print

| Part 2: signals to and fro.
        lea     echo_name,%a0
        lea     echo(%pc),%a1
        bsr     start_task
        movea.l %d0,%a3
        tst.l   %d0
        beq     no_task
        move.l  #ECHOES,%d2
6:      movea.l %a3,%a1
        move.l  #SIGBREAKF_CTRL_F,%d0
        jsr     Signal(%a6)
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Wait(%a6)
        subq.l  #1,%d2
        bne.s   6b
        move.l  %a3,%d0
        bsr     free_task
        lea     msg_echo_ok(%pc),%a0
        cmpi.l  #ECHOES,echoed
        beq.s   7f
        lea     msg_echo_wrong(%pc),%a0
        moveq   #RETURN_FAIL,%d7
7:      bsr     print

| Part 3: a spinning task removed while it runs.
        lea     spinner_name,%a0
        lea     spinner(%pc),%a1
        bsr     start_task
        movea.l %d0,%a3
        tst.l   %d0
        beq     no_task
        move.w  #WAITS,%d2
1:      tst.l   spins
        bne.s   2f
        bsr     wait_a_moment
        dbra    %d2,1b
2:      bsr     wait_a_moment
        movea.l %a3,%a1
        jsr     RemTask(%a6)
        move.l  spins,%d3
        move.l  %a3,%d0
        bsr     free_task
        bsr     wait_a_moment
        bsr     wait_a_moment
        lea     msg_removed_ok(%pc),%a0
        tst.l   %d3
        beq.s   3f
        cmp.l   spins,%d3
        beq.s   4f
3:      lea     msg_removed_wrong(%pc),%a0
        moveq   #RETURN_FAIL,%d7
4:      bsr     print
        lea     msg_done(%pc),%a0
        bsr     print
        bra.s   close_dos

no_task:
        moveq   #RETURN_FAIL,%d7
        lea     msg_no_task(%pc),%a0
        bsr     print
close_dos:
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d7,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Starts a task of priority 0 named by A0 that runs the code at A1. D0 gets
| it, or 0.
start_task:
        movem.l %a2-%a4,-(%sp)
        movea.l %a0,%a3
        movea.l %a1,%a4
        move.l  #TASK_BYTES,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq.s   1f
        move.b  #NT_TASK,LN_TYPE(%a2)
        move.l  %a3,LN_NAME(%a2)
        lea     TC_SIZE+4(%a2),%a0
        move.l  %a0,TC_SPLOWER(%a2)
        lea     STACK_BYTES(%a0),%a0
        move.l  %a0,TC_SPUPPER(%a2)
        move.l  %a0,TC_SPREG(%a2)
        movea.l %a2,%a1
        movea.l %a4,%a2
        suba.l  %a3,%a3
        jsr     AddTask(%a6)
1:      movem.l (%sp)+,%a2-%a4
        rts

| Frees the task at D0, which runs no more.
free_task:
        movea.l %d0,%a1
        move.l  #TASK_BYTES,%d0
        jsr     FreeMem(%a6)
        rts

| Delay(2).
wait_a_moment:
        movea.l %a5,%a6
        moveq   #2,%d1
        jsr     Delay(%a6)
        movea.l 4.w,%a6
        rts

worker:
        movea.l 4.w,%a6
        move.l  #ROUNDS,%d2
1:      jsr     Forbid(%a6)
        add_one count_forbid
        bsr     look_at_pair
        jsr     Permit(%a6)

        jsr     Disable(%a6)
        add_one count_disable
        jsr     Enable(%a6)

        lea     semaphore,%a0
        jsr     ObtainSemaphore(%a6)
        add_one count_semaphore
        lea     semaphore,%a0
        jsr     ReleaseSemaphore(%a6)

        addq.b  #1,TDNestCnt(%a6)
        add_one count_inline
        bsr     look_at_pair
        jsr     Permit(%a6)

        movea.l dos_base,%a6
        moveq   #LDF_WRITE_DEVICES,%d1
        jsr     LockDosList(%a6)
        add_one count_doslist
        addq.l  #1,pair_first
        moveq   #99,%d1
5:      dbra    %d1,5b
        addq.l  #1,pair_second
        moveq   #LDF_WRITE_DEVICES,%d1
        jsr     UnLockDosList(%a6)
        movea.l 4.w,%a6

3:      bset    #7,bset_lock
        bne.s   3b
        add_one count_bset
        bclr    #7,bset_lock

        add_one count_unguarded

        moveq   #64,%d0
        moveq   #0,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.s   2f
        movea.l %d0,%a1
        moveq   #64,%d0
        jsr     FreeMem(%a6)
2:      subq.l  #1,%d2
        bne     1b
        | Forbidding until the task is gone, so that the parent may free it.
        jsr     Forbid(%a6)
        addq.l  #1,finished
        movea.l parent,%a1
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Signal(%a6)
        rts

| Counts it when the two longs a DOS list writer changes are apart.
look_at_pair:
        move.l  pair_first,%d0
        cmp.l   pair_second,%d0
        beq.s   1f
        addq.l  #1,pair_apart
1:      rts

echo:
        movea.l 4.w,%a6
        move.l  #ECHOES,%d2
1:      move.l  #SIGBREAKF_CTRL_F,%d0
        jsr     Wait(%a6)
        addq.l  #1,echoed
        cmpi.l  #1,%d2
        bne.s   2f
        jsr     Forbid(%a6)
2:      movea.l parent,%a1
        move.l  #SIGBREAKF_CTRL_E,%d0
        jsr     Signal(%a6)
        subq.l  #1,%d2
        bne.s   1b
        rts

spinner:
        addq.l  #1,spins
        bra.s   spinner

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

dosname:                .asciz  "dos.library"
msg_forbid_ok:          .asciz  "mpstress: forbid total ok\n"
msg_forbid_wrong:       .asciz  "mpstress: forbid total wrong\n"
msg_disable_ok:         .asciz  "mpstress: disable total ok\n"
msg_disable_wrong:      .asciz  "mpstress: disable total wrong\n"
msg_semaphore_ok:       .asciz  "mpstress: semaphore total ok\n"
msg_semaphore_wrong:    .asciz  "mpstress: semaphore total wrong\n"
msg_inline_ok:          .asciz  "mpstress: inline forbid total ok\n"
msg_inline_wrong:       .asciz  "mpstress: inline forbid total wrong\n"
msg_doslist_ok:         .asciz  "mpstress: dos list total ok\n"
msg_doslist_wrong:      .asciz  "mpstress: dos list total wrong\n"
msg_pair_ok:            .asciz  "mpstress: dos list under forbid total ok\n"
msg_pair_wrong:         .asciz  "mpstress: dos list under forbid total wrong\n"
msg_bset_ok:            .asciz  "mpstress: bset lock total ok\n"
msg_bset_wrong:         .asciz  "mpstress: bset lock total wrong\n"
msg_unguarded_whole:    .asciz  "mpstress: unguarded total whole\n"
msg_unguarded_lost:     .asciz  "mpstress: unguarded total lost updates\n"
msg_echo_ok:            .asciz  "mpstress: signals ok\n"
msg_echo_wrong:         .asciz  "mpstress: signals wrong\n"
msg_removed_ok:         .asciz  "mpstress: removed task stopped\n"
msg_removed_wrong:      .asciz  "mpstress: removed task wrong\n"
msg_no_task:            .asciz  "mpstress: no task\n"
msg_done:               .asciz  "mpstress: done\n"
        .even

        .data
        .even
worker_name:    .asciz  "mpstress.worker"
echo_name:      .asciz  "mpstress.echo"
spinner_name:   .asciz  "mpstress.spinner"
        .balign 4
dos_base:       .long   0
parent:         .long   0
workers:        .space  4*WORKERS
semaphore:      .space  SS_SIZE
        .balign 4
finished:       .long   0
count_forbid:   .long   0
count_disable:  .long   0
count_semaphore: .long  0
count_inline:   .long   0
count_doslist:  .long   0
count_bset:     .long   0
pair_first:     .long   0
pair_second:    .long   0
pair_apart:     .long   0
count_unguarded: .long  0
echoed:         .long   0
spins:          .long   0
bset_lock:      .byte   0
