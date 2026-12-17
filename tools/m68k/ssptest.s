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

| Takes the machine's stacks over as a demo does. Its TRAP #0 handler
| points SP at a supervisor stack of the program's own and clears S, and
| the program goes on in user mode. Its level 3 handler takes the
| vertical blank while its code points SP at a table and reads it with
| (SP)+. Each frame must go on a supervisor stack and none below the
| user stack pointer, as on a 68000.
|
| Returns 0 when every check holds, or 20.

        .set    OpenLibrary, -552
        .set    Supervisor, -30
        .set    Write, -48
        .set    Output, -60

        .set    ATTNFLAGS, 296
        .set    CUSTOM, 0xDFF000
        .set    intenar, 0x1C
        .set    intena, 0x9A
        .set    intreq, 0x9C
        .set    GUARD, 0x5A5A5A5A
        .set    TABLE_GUARD, 0xA5A5A5A5
        .set    OWN_SSP_BYTES, 4096
        .set    GUARD_LONGS, 16
        .set    TABLE_LONGS, 64
        .set    TABLE_SUM, 2080        | 1 + 2 + ... + 64
        .set    VBLANKS, 50
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d6/%a2-%a6,-(%sp)
        move.l  %sp,user_sp
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     fail
        movea.l %d0,%a5
        movea.l 4.w,%a6
        move.w  ATTNFLAGS(%a6),%d5
        andi.l  #1,%d5

        | Supervisor(): the frame must go on a supervisor stack.
        move.l  %sp,user_sp
        bsr     fill_guard
        movea.l %a5,%a4
        lea     super(%pc),%a5
        movea.l 4.w,%a6
        jsr     Supervisor(%a6)
        movea.l %a4,%a5
        move.l  super_sp,%d0
        bsr     in_user_stack
        tst.l   %d0
        bne     bad_super
        bsr     check_guard
        bne     bad_super_guard
        tst.l   %d5
        bne.s   vbr_ok
        tst.l   vbr
        bne     bad_vbr
vbr_ok:
        lea     m_super(%pc),%a0
        moveq   #m_super_end-m_super,%d3
        bsr     say

        | TRAP #0 to a supervisor stack of the program's own: the handler
        | points SP at own_ssp_top and clears S.
        movea.l vbr,%a0
        move.l  0x80(%a0),%d0
        move.l  %d0,old_trap
        move.l  0x6C(%a0),%d0
        move.l  %d0,old_vbl
        move.l  #1,vectors_set
        lea     trap_own(%pc),%a1
        move.l  %a1,0x80(%a0)
        move.l  %sp,user_sp
        bsr     fill_guard
        trap    #0
after_own:
        move.l  %sp,%d0
        move.l  user_sp,%d1
        cmp.l   %d1,%d0
        bne     bad_user_sp
        bsr     check_guard
        bne     bad_trap_guard
        move.l  frame_sp,%d0
        bsr     in_user_stack
        tst.l   %d0
        bne     bad_trap_frame
        lea     m_trap(%pc),%a0
        moveq   #m_trap_end-m_trap,%d3
        bsr     say

        | The next TRAP #0 frame must go on the program's own stack.
        movea.l vbr,%a0
        lea     trap_next(%pc),%a1
        move.l  %a1,0x80(%a0)
        trap    #0
        move.l  #own_ssp_top,%d0
        tst.l   %d5
        beq.s   1f
        subq.l  #8,%d0
        bra.s   2f
1:      subq.l  #6,%d0
2:      move.l  frame_sp,%d1
        cmp.l   %d1,%d0
        bne     bad_next_frame
        tst.l   %d5
        beq.s   3f
        move.l  isp_seen,%d0
        cmp.l   %d1,%d0
        bne     bad_isp
3:      lea     m_next(%pc),%a0
        moveq   #m_next_end-m_next,%d3
        bsr     say

        | The vertical blank at level 3 while SP points at the table.
        move.w  CUSTOM+intenar,%d0
        move.w  %d0,old_intena
        movea.l vbr,%a0
        lea     level3(%pc),%a1
        move.l  %a1,0x6C(%a0)
        move.l  #1,intena_set
        move.w  #0x7FFF,CUSTOM+intena
        move.w  #0xC020,CUSTOM+intena
        move.l  %sp,saved_sp
loop:   lea     table(%pc),%sp
        moveq   #TABLE_LONGS-1,%d6
        moveq   #0,%d1
1:      move.l  (%sp)+,%d0
        add.l   %d0,%d1
        dbra    %d6,1b
        cmpi.l  #TABLE_SUM,%d1
        bne     bad_sum
        move.l  vblanks,%d0
        cmpi.l  #VBLANKS,%d0
        blo     loop
        movea.l saved_sp,%sp
        move.w  #0x7FFF,CUSTOM+intena
        move.w  old_intena,%d0
        ori.w   #0x8000,%d0
        move.w  %d0,CUSTOM+intena
        lea     guard(%pc),%a0
        moveq   #GUARD_LONGS-1,%d0
        move.l  #TABLE_GUARD,%d1
1:      cmp.l   (%a0)+,%d1
        bne     bad_table_guard
        dbra    %d0,1b
        lea     m_kept(%pc),%a0
        moveq   #m_kept_end-m_kept,%d3
        bsr     say

        | Put the vectors back and end.
        movea.l vbr,%a0
        move.l  old_trap,%d0
        move.l  %d0,0x80(%a0)
        move.l  old_vbl,%d0
        move.l  %d0,0x6C(%a0)
        lea     m_done(%pc),%a0
        moveq   #m_done_end-m_done,%d3
        bsr     say
        moveq   #0,%d0
        bra     done

        | The function Supervisor() runs: its SP is the frame's. On a
        | 68020 the vector base register is stored for the checks.
super:  move.l  %sp,super_sp
        tst.l   %d5
        beq.s   1f
        .short  0x4E7A, 0x0801        | movec vbr,d0
        move.l  %d0,vbr
1:      rte

        | TRAP #0 handler that takes the program's own supervisor stack.
trap_own:
        move.l  %sp,frame_sp
        lea     own_ssp_top,%sp
        move.w  #0,%sr
        jmp     after_own

        | TRAP #0 handler that records where the frame went and, on a 68020,
        | the interrupt stack pointer MOVEC sees.
trap_next:
        move.l  %sp,frame_sp
        tst.l   %d5
        beq.s   1f
        .short  0x4E7A, 0x0804        | movec isp,d0
        move.l  %d0,isp_seen
1:      rte

        | Vertical blank: count it and clear its request.
level3: movem.l %d0-%d7/%a0-%a6,-(%sp)
        addq.l  #1,vblanks
        move.w  #0x0020,CUSTOM+intreq
        move.w  #0x0020,CUSTOM+intreq
        movem.l (%sp)+,%d0-%d7/%a0-%a6
        rte

        | Fills the 32 bytes below the slot a call uses on the user stack.
fill_guard:
        movea.l user_sp,%a0
        lea     -36(%a0),%a0
        moveq   #7,%d0
        move.l  #GUARD,%d1
1:      move.l  %d1,(%a0)+
        dbra    %d0,1b
        rts

        | Z set when the 32 bytes below the call slot still hold GUARD.
check_guard:
        movea.l user_sp,%a0
        lea     -36(%a0),%a0
        moveq   #7,%d0
        move.l  #GUARD,%d1
1:      cmp.l   (%a0)+,%d1
        bne.s   2f
        dbra    %d0,1b
2:      rts

        | 1 in D0 when the pointer in D0 lies in [user_sp-40, user_sp].
in_user_stack:
        move.l  %d0,%d3
        move.l  user_sp,%d1
        cmp.l   %d1,%d3
        bhi.s   1f
        moveq   #40,%d2
        sub.l   %d2,%d1
        cmp.l   %d1,%d3
        blo.s   1f
        moveq   #1,%d0
        rts
1:      moveq   #0,%d0
        rts

        | Writes d3 bytes at a0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

        | Puts vectors, INTENA and SP back, says a0's message and fails.
wrong:  movea.l user_sp,%sp
        tst.l   vectors_set
        beq.s   1f
        movea.l vbr,%a1
        move.l  old_trap,%d0
        move.l  %d0,0x80(%a1)
        move.l  old_vbl,%d0
        move.l  %d0,0x6C(%a1)
1:      tst.l   intena_set
        beq.s   2f
        move.w  #0x7FFF,CUSTOM+intena
        move.w  old_intena,%d0
        ori.w   #0x8000,%d0
        move.w  %d0,CUSTOM+intena
2:      bsr     say
        moveq   #RETURN_FAIL,%d0
        bra     done

bad_super:
        lea     w_super(%pc),%a0
        moveq   #w_super_end-w_super,%d3
        bra     wrong
bad_super_guard:
        lea     w_super_guard(%pc),%a0
        moveq   #w_super_guard_end-w_super_guard,%d3
        bra     wrong
bad_vbr:
        lea     w_vbr(%pc),%a0
        moveq   #w_vbr_end-w_vbr,%d3
        bra     wrong
bad_user_sp:
        lea     w_user_sp(%pc),%a0
        moveq   #w_user_sp_end-w_user_sp,%d3
        bra     wrong
bad_trap_guard:
        lea     w_trap_guard(%pc),%a0
        moveq   #w_trap_guard_end-w_trap_guard,%d3
        bra     wrong
bad_trap_frame:
        lea     w_trap_frame(%pc),%a0
        moveq   #w_trap_frame_end-w_trap_frame,%d3
        bra     wrong
bad_next_frame:
        lea     w_next_frame(%pc),%a0
        moveq   #w_next_frame_end-w_next_frame,%d3
        bra     wrong
bad_isp:
        lea     w_isp(%pc),%a0
        moveq   #w_isp_end-w_isp,%d3
        bra     wrong
bad_sum:
        lea     w_sum(%pc),%a0
        moveq   #w_sum_end-w_sum,%d3
        bra     wrong
bad_table_guard:
        lea     w_table_guard(%pc),%a0
        moveq   #w_table_guard_end-w_table_guard,%d3
        bra     wrong

fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d6/%a2-%a6
        rts

        | The table the user stack pointer aims at, with a guard below it.
        .balign 4
guard:  .long   TABLE_GUARD, TABLE_GUARD, TABLE_GUARD, TABLE_GUARD
        .long   TABLE_GUARD, TABLE_GUARD, TABLE_GUARD, TABLE_GUARD
        .long   TABLE_GUARD, TABLE_GUARD, TABLE_GUARD, TABLE_GUARD
        .long   TABLE_GUARD, TABLE_GUARD, TABLE_GUARD, TABLE_GUARD
table:  .long   1, 2, 3, 4, 5, 6, 7, 8
        .long   9, 10, 11, 12, 13, 14, 15, 16
        .long   17, 18, 19, 20, 21, 22, 23, 24
        .long   25, 26, 27, 28, 29, 30, 31, 32
        .long   33, 34, 35, 36, 37, 38, 39, 40
        .long   41, 42, 43, 44, 45, 46, 47, 48
        .long   49, 50, 51, 52, 53, 54, 55, 56
        .long   57, 58, 59, 60, 61, 62, 63, 64
        rts

dosname:        .asciz  "dos.library"
m_super:        .ascii  "ssptest: Supervisor ran on the supervisor stack\n"
m_super_end:
m_trap:         .ascii  "ssptest: TRAP went to the supervisor stack\n"
m_trap_end:
m_next:         .ascii  "ssptest: the program's supervisor stack took the next frame\n"
m_next_end:
m_kept:         .ascii  "ssptest: interrupts kept off the table SP pointed at\n"
m_kept_end:
m_done:         .ascii  "ssptest: done\n"
m_done_end:
w_super:        .ascii  "ssptest: wrong: Supervisor ran on the user stack\n"
w_super_end:
w_super_guard:  .ascii  "ssptest: wrong: Supervisor wrote below the user stack pointer\n"
w_super_guard_end:
w_vbr:          .ascii  "ssptest: wrong: VBR is not 0\n"
w_vbr_end:
w_user_sp:      .ascii  "ssptest: wrong: the user stack pointer changed\n"
w_user_sp_end:
w_trap_guard:   .ascii  "ssptest: wrong: TRAP wrote below the user stack pointer\n"
w_trap_guard_end:
w_trap_frame:   .ascii  "ssptest: wrong: the TRAP frame went on the user stack\n"
w_trap_frame_end:
w_next_frame:   .ascii  "ssptest: wrong: the next frame went to the wrong stack\n"
w_next_frame_end:
w_isp:          .ascii  "ssptest: wrong: ISP is not the frame's stack pointer\n"
w_isp_end:
w_sum:          .ascii  "ssptest: wrong: an interrupt changed the table\n"
w_sum_end:
w_table_guard:  .ascii  "ssptest: wrong: an interrupt wrote to the guard\n"
w_table_guard_end:
        .even

        .bss
        .balign 4
own_ssp:        .space  OWN_SSP_BYTES
own_ssp_top:
user_sp:        .space  4
super_sp:       .space  4
vbr:            .space  4
old_trap:       .space  4
old_vbl:        .space  4
frame_sp:       .space  4
isp_seen:       .space  4
saved_sp:       .space  4
vblanks:        .space  4
vectors_set:    .space  4
intena_set:     .space  4
old_intena:     .space  4
