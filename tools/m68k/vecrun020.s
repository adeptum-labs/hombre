|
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
|

| A boot disk that runs single instructions on a 68020 and sends what each
| left behind over the serial port. tools/m68k020_vectors.py puts the table
| of cases right after this program.
|
| A case is: u16 count of code words, 11 code words, 16 longs for D0-D7 and
| A0-A7, u16 SR, u16 count of windows, then for each window its address
| (long), its length (word) and that many bytes. The table starts with the
| number of cases (long).
|
| The code goes to CODE in a stretch filled with TRAP #15, so wherever the
| instruction goes next, an exception records the state. For each case one
| line is sent: "R", then in hex the case number (word), D0-D7 and A0-A7,
| the vector (word), the frame's length (word), the frame and the bytes of
| each window.

        .equ    CODE, 0x10000
        .equ    FILL_FROM, 0x0F000
        .equ    FILL_TO, 0x11000
        .equ    LOAD, 0x100000
        .equ    CODE_WORDS, 11

        .equ    DMACON, 0xdff096
        .equ    INTENA, 0xdff09a
        .equ    SERDATR, 0xdff018
        .equ    SERDAT, 0xdff030
        .equ    SERPER, 0xdff032

| The boot block. A1 holds the trackdisk request it was read with and A6
| ExecBase. PAYLOAD_BYTES comes from the command line.
        .section .boot, "ax"
        .ascii  "DOS\0"
        .long   0                       | the checksum, filled in by the tool
        .long   880
        move.w  #2,28(%a1)              | CMD_READ
        move.l  #PAYLOAD_BYTES,36(%a1)
        move.l  #LOAD,40(%a1)
        move.l  #1024,44(%a1)
        jsr     -456(%a6)               | DoIO
        jmp     LOAD

        .text
start:
        lea     super(%pc),%a5
        jsr     -30(%a6)                | Supervisor
super:
        move.w  #0x2700,%sr
        move.w  #0x7fff,INTENA
        move.w  #0x7fff,DMACON
        move.w  #3,SERPER
        lea     runner_stack,%sp
        lea     vectors,%a0
        move.w  #255,%d0
1:      move.l  #handler,(%a0)+
        dbra    %d0,1b
        lea     vectors,%a0
        movec   %a0,%vbr
        lea     table,%a4
        move.l  (%a4)+,remaining
        clr.w   number

next_case:
        tst.l   remaining
        beq     done
        moveq   #8,%d0                  | cache off and emptied
        movec   %d0,%cacr
        moveq   #0,%d0
        movec   %d0,%sfc
        movec   %d0,%dfc
        movec   %d0,%usp

        lea     FILL_FROM,%a0
        move.w  #(FILL_TO-FILL_FROM)/2-1,%d0
1:      move.w  #0x4e4f,(%a0)+          | TRAP #15
        dbra    %d0,1b

        move.w  (%a4)+,%d1
        subq.w  #1,%d1
        lea     CODE,%a0
        move.l  %a4,%a1
2:      move.w  (%a1)+,(%a0)+
        dbra    %d1,2b
        lea     2*CODE_WORDS(%a4),%a4

        lea     regs,%a0
        moveq   #15,%d0
3:      move.l  (%a4)+,(%a0)+
        dbra    %d0,3b
        move.w  (%a4)+,case_sr
        move.w  (%a4)+,windows
        move.l  %a4,window_list

        move.w  windows,%d2
        bra     6f
4:      movea.l (%a4)+,%a0
        move.w  (%a4)+,%d1
        subq.w  #1,%d1
5:      move.b  (%a4)+,(%a0)+
        dbra    %d1,5b
6:      dbra    %d2,4b
        move.l  %a4,next_entry

| The case is entered through RTE, which sets SR and the pc at once. A7 is
| the supervisor stack or the user one, as the case's S bit says.
        movea.l regs+60,%a0
        move.w  case_sr,%d0
        btst    #13,%d0
        beq     7f
        lea     -8(%a0),%sp
        bra     8f
7:      move.l  %a0,%usp
        lea     case_stack-8,%sp
8:      move.w  case_sr,(%sp)
        move.l  #CODE,2(%sp)
        clr.w   6(%sp)
        movem.l regs,%d0-%d7/%a0-%a6
        rte

| Every vector comes here.
handler:
        movem.l %d0-%d7/%a0-%a6,regs
        move.w  #0x2700,%sr
        movea.l %sp,%a0
        move.w  6(%a0),%d0
        move.w  %d0,%d1
        and.w   #0x0fff,%d1
        lsr.w   #2,%d1
        move.w  %d1,vector
        moveq   #8,%d2                  | format 0
        rol.w   #4,%d0
        and.w   #15,%d0
        cmp.w   #2,%d0
        bne     1f
        moveq   #12,%d2                 | format 2 adds the instruction
1:      move.w  %d2,frame_length
        lea     frame,%a1
        movea.l %a0,%a2
        move.w  %d2,%d3
        subq.w  #1,%d3
2:      move.b  (%a2)+,(%a1)+
        dbra    %d3,2b
        btst    #5,(%a0)                | S of the stacked SR
        beq     3f
        lea     0(%a0,%d2.w),%a1
        bra     4f
3:      move.l  %usp,%a1
4:      move.l  %a1,regs+60
        lea     runner_stack,%sp

        moveq   #'R',%d0
        bsr     put
        lea     number,%a0
        moveq   #2,%d4
        bsr     send
        lea     regs,%a0
        moveq   #64,%d4
        bsr     send
        lea     vector,%a0
        moveq   #2,%d4
        bsr     send
        lea     frame_length,%a0
        moveq   #2,%d4
        bsr     send
        lea     frame,%a0
        move.w  frame_length,%d4
        bsr     send

        movea.l window_list,%a4
        move.w  windows,%d2
        bra     6f
5:      movea.l (%a4)+,%a0
        move.w  (%a4)+,%d4
        adda.w  %d4,%a4
        bsr     send
6:      dbra    %d2,5b
        moveq   #10,%d0
        bsr     put

        addq.w  #1,number
        subq.l  #1,remaining
        movea.l next_entry,%a4
        bra     next_case

done:
        lea     done_text,%a0
1:      move.b  (%a0)+,%d0
        beq     2f
        bsr     put
        bra     1b
2:      stop    #0x2700
        bra     2b

| D4.W bytes from A0 as hex. Changes D0, D4, D5 and A0.
send:
1:      move.b  (%a0)+,%d5
        move.b  %d5,%d0
        lsr.b   #4,%d0
        bsr     digit
        move.b  %d5,%d0
        bsr     digit
        subq.w  #1,%d4
        bne     1b
        rts

digit:
        and.w   #15,%d0
        move.b  digits(%pc,%d0.w),%d0
        bra     put
digits:
        .ascii  "0123456789ABCDEF"

| The byte in D0 to the serial port, once it has room.
put:
1:      btst    #5,SERDATR              | the transmit buffer is empty
        beq     1b
        and.w   #0x00ff,%d0
        or.w    #0x0100,%d0             | one stop bit
        move.w  %d0,SERDAT
        rts

done_text:
        .asciz  "DONE\n"

        .balign 4
regs:           .space  64
frame:          .space  32
window_list:    .space  4
next_entry:     .space  4
remaining:      .space  4
case_sr:        .space  2
windows:        .space  2
number:         .space  2
vector:         .space  2
frame_length:   .space  2
        .balign 4
vectors:        .space  1024
                .space  1024
runner_stack:
                .space  1024
case_stack:
        .balign 4
table:
