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

| Measures how fast a program that has taken the machine runs. Like
| copperbars it takes the display over with a copper list of its own in
| chip memory and gives it back when done.
|
| The delay loops run 31 rounds of 61441 DBF turns, 19,047,272 cycles of
| a 68000 at 7.09 MHz (2.69 s), and count the vertical sync ticks of
| CIA-A's time of day counter that pass. The fade pattern follows 50
| ticks: each frame it waits for the beam at line 100, runs a step of 2400
| 68000 cycles and counts the step, and the steps over before the beam
| left the line (more than 5 of them fail a paced machine: a step takes more
| than a line). It prints "pacetest: <ticks> ticks,
| <steps> steps" and returns 0 when the counts match the argument's
| machine, 20 otherwise.
|
| No argument or "a500" is a 68000 at 7.09 MHz: 121..147 ticks and 45..55
| steps. "a1200" is a 68020 at 14.19 MHz: 36..44 ticks and 45..55 steps.
| "max" is a processor ticked for maximum speed: at most 13 ticks, any
| number of steps.
|
| "chip" after the machine runs the delay loops from a copy in chip RAM
| under a four-plane display, "hires4" or "lores4" after it (hires4 when
| neither is given). "a500 chip hires4" is 284..347 ticks, "max chip
| hires4" 227..277 and "a1200 chip hires4" 36..44. "a500 chip lores4" is
| 122..148 ticks and "max chip lores4" 96..118; an "a1200" with chip is
| 36..44 ticks. In chip mode the steps are printed but not checked.

        .set    Forbid, -132
        .set    Permit, -138
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    FindTask, -294
        .set    GetMsg, -372
        .set    ReplyMsg, -378
        .set    WaitPort, -384
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    Output, -60
        .set    Write, -48

        .set    LoadView, -222
        .set    WaitTOF, -270

        .set    pr_MsgPort, 92
        .set    pr_CLI, 172
        .set    gb_ActiView, 34
        .set    gb_copinit, 38

        .set    MEMF_CHIP, 0x2
        .set    MEMF_CLEAR, 0x10000

        .set    CUSTOM, 0xDFF000
        .set    DMACONR, 0x002
        .set    VPOSR, 0x004
        .set    COP1LC, 0x080
        .set    COPJMP1, 0x088
        .set    DIWSTRT, 0x08E
        .set    DIWSTOP, 0x090
        .set    DDFSTRT, 0x092
        .set    DDFSTOP, 0x094
        .set    DMACON, 0x096
        .set    BPL1PTH, 0x0E0
        .set    BPLCON0, 0x100
        .set    BPL1MOD, 0x108
        .set    BPL2MOD, 0x10A
        .set    COLOR00, 0x180

        .set    DMAF_SETCLR, 0x8000
        .set    DMAF_MASTER, 0x0200
        .set    DMAF_RASTER, 0x0100
        .set    DMAF_COPPER, 0x0080
        .set    DMAF_SPRITE, 0x0020

        .set    CIAA, 0xBFE001
        .set    ciatodlo, 0x800
        .set    ciatodmid, 0x900
        .set    ciatodhi, 0xA00

        .set    PLANE_COUNT, 4
        .set    HIRES_ROW_BYTES, 80
        .set    LORES_ROW_BYTES, 40
        .set    HIRES_PLANE_BYTES, PLANE_COUNT*HIRES_ROW_BYTES
        .set    LORES_PLANE_BYTES, PLANE_COUNT*LORES_ROW_BYTES

| BPLCON0, DDFSTRT, DDFSTOP, BPL1MOD, BPL2MOD, the four planes' high and low
| pointers, DIWSTRT, DIWSTOP, COLOR00 and the end.
        .set    LIST_ENTRIES, 17
        .set    LIST_BYTES, LIST_ENTRIES*4

        .set    BEAM_LINE, 100
        .set    FADE_TICKS, 50
        .set    STEP_TURNS, 92

        .set    A500_MIN_TICKS, 121
        .set    A500_MAX_TICKS, 147
        .set    A1200_MIN_TICKS, 36
        .set    A1200_MAX_TICKS, 44
        .set    MAX_MODE_TICKS, 13
        .set    A500_HIRES4_MIN_TICKS, 284
        .set    A500_HIRES4_MAX_TICKS, 347
        .set    MAX_HIRES4_MIN_TICKS, 227
        .set    MAX_HIRES4_MAX_TICKS, 277
        .set    A500_LORES4_MIN_TICKS, 122
        .set    A500_LORES4_MAX_TICKS, 148
        .set    MAX_LORES4_MIN_TICKS, 96
        .set    MAX_LORES4_MAX_TICKS, 118
        .set    MIN_STEPS, 45
        .set    MAX_STEPS, 55
        .set    MAX_QUICK_STEPS, 5

        .set    MODE_A500, 0
        .set    MODE_A1200, 1
        .set    MODE_MAX, 2

        .set    DISPLAY_NONE, 0
        .set    DISPLAY_HIRES4, 1
        .set    DISPLAY_LORES4, 2

        .set    DEC_DIGITS, 12
        .set    REPORT_BYTES, 48
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = GfxBase, A4 = the copper list, A3 = the View shown before, A2 = the
| custom chips, A1 = CIA-A, D4 = the ticks of the delay loops, D3 = the
| steps of the fade pattern, D5 = DMACONR as it was, D6 = the delay loop's
| rounds and then the return code, D7 = the Workbench's startup message.
| Chip mode keeps the delay loop's copy, the bitplanes and their size in
| chip_code, plane_buffer and plane_bytes.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d6
        moveq   #0,%d7
        moveq   #MODE_A500,%d2
        tst.l   %d0
        beq.s   store_mode
        move.b  (%a0),%d1
        andi.b  #0xDF,%d1
        cmpi.b  #'M',%d1
        beq.s   max_mode
        cmpi.b  #'A',%d1
        bne.s   store_mode
        cmpi.l  #2,%d0
        blt.s   store_mode
        cmpi.b  #'1',1(%a0)
        bne.s   store_mode
        moveq   #MODE_A1200,%d2
        bra.s   store_mode
max_mode:
        moveq   #MODE_MAX,%d2
store_mode:
        lea     mode(%pc),%a1
        move.b  %d2,(%a1)

        | The words after the mode: "chip" and then "hires4" or "lores4".
        moveq   #DISPLAY_NONE,%d2
        movea.l %a0,%a1
        adda.l  %d0,%a1
        bsr     next_word
        bsr     next_word
        cmpi.b  #'C',%d1
        bne.s   store_chip
        moveq   #DISPLAY_HIRES4,%d2
        bsr     next_word
        cmpi.b  #'L',%d1
        bne.s   store_chip
        moveq   #DISPLAY_LORES4,%d2
store_chip:
        lea     chip_display(%pc),%a1
        move.b  %d2,(%a1)

        movea.l 4.w,%a6
        suba.l  %a1,%a1
        jsr     FindTask(%a6)
        movea.l %d0,%a2
        tst.l   pr_CLI(%a2)
        bne.s   open_libraries
        lea     pr_MsgPort(%a2),%a0
        jsr     WaitPort(%a6)
        lea     pr_MsgPort(%a2),%a0
        jsr     GetMsg(%a6)
        move.l  %d0,%d7

open_libraries:
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     reply_message
        lea     dosbase(%pc),%a1
        move.l  %d0,(%a1)
        lea     gfxname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     no_graphics
        movea.l %d0,%a5
        move.l  #LIST_BYTES,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        movea.l %d0,%a4
        move.b  chip_display(%pc),%d0
        beq.s   plain_setup
        bsr     allocate_chip
        tst.l   %d0
        beq     no_chip_memory
plain_setup:
        bsr     build_list

        | Take the display over as copperbars does.
        movea.l gb_ActiView(%a5),%a3
        movea.l %a5,%a6
        suba.l  %a1,%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        jsr     Forbid(%a6)

        lea     CUSTOM,%a2
        move.w  DMACONR(%a2),%d5
        move.w  #DMAF_SPRITE,DMACON(%a2)
        move.l  %a4,COP1LC(%a2)
        move.w  #0,COPJMP1(%a2)
        move.w  #DMAF_SETCLR+DMAF_MASTER+DMAF_COPPER,%d0
        move.b  chip_display(%pc),%d1
        beq.s   1f
        ori.w   #DMAF_RASTER,%d0
1:      move.w  %d0,DMACON(%a2)
        lea     CIAA,%a1

        | The delay loops, from just after a time of day tick.
        bsr     wait_tod_change
        bsr     tod_ticks
        move.l  %d0,%d4
        move.l  %d7,-(%sp)
        moveq   #30,%d6
        move.b  chip_display(%pc),%d0
        beq.s   local_delay
        movea.l chip_code(%pc),%a0
        jsr     (%a0)
        bra.s   delay_done
local_delay:
1:      move.w  #0xF000,%d7
2:      dbf     %d7,2b
        dbf     %d6,1b
delay_done:
        move.l  (%sp)+,%d7
        bsr     tod_ticks
        sub.l   %d4,%d0
        andi.l  #0xFFFFFF,%d0
        move.l  %d0,%d4

        | The fade pattern: 50 ticks of waiting for the beam at line 100 and
        | a step. The line is bits 8 to 16 of VPOSR and VHPOSR read as one
        | long; masking it and comparing with 100 << 8 leaves out the shift,
        | so the wait is one the chain can halt in.
        bsr     tod_ticks
        move.l  %d0,%d6
        moveq   #0,%d3
1:      move.l  VPOSR(%a2),%d0
        andi.l  #0x1FF00,%d0
        cmpi.l  #(BEAM_LINE << 8),%d0
        bne.s   1b
        bsr     step
        addq.l  #1,%d3

        | A step that is over inside the line took less than a line: that is
        | counted, and the beam is waited out so a frame still gives one step.
        move.l  VPOSR(%a2),%d0
        andi.l  #0x1FF00,%d0
        cmpi.l  #(BEAM_LINE << 8),%d0
        bne.s   3f
        lea     quick_steps(%pc),%a0
        addq.l  #1,(%a0)
2:      move.l  VPOSR(%a2),%d0
        andi.l  #0x1FF00,%d0
        cmpi.l  #(BEAM_LINE << 8),%d0
        beq.s   2b
3:      bsr     tod_ticks
        sub.l   %d6,%d0
        andi.l  #0xFFFFFF,%d0
        cmpi.l  #FADE_TICKS,%d0
        blt.s   1b

        | The counts against the argument's machine.
        moveq   #0,%d6
        move.b  chip_display(%pc),%d0
        bne     check_chip
        move.b  mode(%pc),%d0
        cmpi.b  #MODE_MAX,%d0
        beq.s   check_max
        lea     quick_steps(%pc),%a0
        cmpi.l  #MAX_QUICK_STEPS,(%a0)
        bhi.s   out_of_range
        cmpi.l  #MIN_STEPS,%d3
        blo.s   out_of_range
        cmpi.l  #MAX_STEPS,%d3
        bhi.s   out_of_range
        cmpi.b  #MODE_A1200,%d0
        beq.s   check_a1200
        cmpi.l  #A500_MIN_TICKS,%d4
        blo.s   out_of_range
        cmpi.l  #A500_MAX_TICKS,%d4
        bhi.s   out_of_range
        bra.s   report
check_a1200:
        cmpi.l  #A1200_MIN_TICKS,%d4
        blo.s   out_of_range
        cmpi.l  #A1200_MAX_TICKS,%d4
        bhi.s   out_of_range
        bra.s   report
check_max:
        cmpi.l  #MAX_MODE_TICKS,%d4
        bhi.s   out_of_range
        bra.s   report
out_of_range:
        moveq   #RETURN_FAIL,%d6
report:
        lea     report_buffer(%pc),%a0
        lea     prefix(%pc),%a1
        bsr     append_text
        move.l  %d4,%d0
        bsr     append_dec
        lea     ticks_word(%pc),%a1
        bsr     append_text
        move.l  %d3,%d0
        bsr     append_dec
        lea     steps_word(%pc),%a1
        bsr     append_text
        lea     report_buffer(%pc),%a1
        move.l  %a0,%d3
        move.l  %a1,%d1
        sub.l   %d1,%d3
        movea.l %a1,%a0
        bsr     say

        | Give the display and the copper back as they were.
        move.l  gb_copinit(%a5),COP1LC(%a2)
        move.w  #0,COPJMP1(%a2)
        move.w  #DMAF_MASTER+DMAF_COPPER,%d1
        move.w  #DMAF_MASTER+DMAF_COPPER+DMAF_SPRITE,%d2
        move.b  chip_display(%pc),%d0
        beq.s   1f
        ori.w   #DMAF_RASTER,%d1
        ori.w   #DMAF_RASTER,%d2
1:      move.w  %d5,%d0
        not.w   %d0
        and.w   %d1,%d0
        move.w  %d0,DMACON(%a2)
        move.w  %d5,%d0
        and.w   %d2,%d0
        ori.w   #DMAF_SETCLR,%d0
        move.w  %d0,DMACON(%a2)

        movea.l %a5,%a6
        movea.l %a3,%a1
        jsr     LoadView(%a6)
        movea.l 4.w,%a6
        jsr     Permit(%a6)
        movea.l %a5,%a6
        jsr     WaitTOF(%a6)
        movea.l 4.w,%a6
        bsr     free_memory
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        move.l  dosbase(%pc),%d0
        movea.l %d0,%a1
        jsr     CloseLibrary(%a6)
        bra     reply_message

        | In chip mode only the ticks are checked.
check_chip:
        move.b  mode(%pc),%d0
        cmpi.b  #MODE_A1200,%d0
        beq     check_a1200
        move.b  chip_display(%pc),%d1
        cmpi.b  #DISPLAY_LORES4,%d1
        beq.s   check_chip_lores
        cmpi.b  #MODE_MAX,%d0
        beq.s   check_chip_max_hires4
        cmpi.l  #A500_HIRES4_MIN_TICKS,%d4
        blo     out_of_range
        cmpi.l  #A500_HIRES4_MAX_TICKS,%d4
        bhi     out_of_range
        bra     report
check_chip_max_hires4:
        cmpi.l  #MAX_HIRES4_MIN_TICKS,%d4
        blo     out_of_range
        cmpi.l  #MAX_HIRES4_MAX_TICKS,%d4
        bhi     out_of_range
        bra     report
check_chip_lores:
        cmpi.b  #MODE_MAX,%d0
        beq.s   check_chip_max_lores4
        cmpi.l  #A500_LORES4_MIN_TICKS,%d4
        blo     out_of_range
        cmpi.l  #A500_LORES4_MAX_TICKS,%d4
        bhi     out_of_range
        bra     report
check_chip_max_lores4:
        cmpi.l  #MAX_LORES4_MIN_TICKS,%d4
        blo     out_of_range
        cmpi.l  #MAX_LORES4_MAX_TICKS,%d4
        bhi     out_of_range
        bra     report

no_graphics:
        movea.l 4.w,%a6
        move.l  dosbase(%pc),%d0
        movea.l %d0,%a1
        jsr     CloseLibrary(%a6)
        bra     reply_message
no_chip_memory:
        bsr     free_memory
        bra     no_memory
no_memory:
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
        move.l  dosbase(%pc),%d0
        movea.l %d0,%a1
        jsr     CloseLibrary(%a6)
reply_message:
        tst.l   %d7
        beq.s   done
        movea.l 4.w,%a6
        jsr     Forbid(%a6)
        movea.l %d7,%a1
        jsr     ReplyMsg(%a6)
done:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Reads the next word of the D0-byte line at A0, ending at A1, into D1 as
| its first letter in upper case, and leaves A0 after the word; D1 is zero
| at the end of the line.
next_word:
        moveq   #0,%d1
1:      cmpa.l  %a1,%a0
        bhs.s   3f
        cmpi.b  #' ',(%a0)
        bne.s   2f
        addq.l  #1,%a0
        bra.s   1b
2:      move.b  (%a0),%d1
        andi.b  #0xDF,%d1
3:      cmpa.l  %a1,%a0
        bhs.s   4f
        cmpi.b  #' ',(%a0)
        beq.s   4f
        addq.l  #1,%a0
        bra.s   3b
4:      rts

| Waits for the time of day counter's low byte to change, which happens
| with every vertical sync tick.
wait_tod_change:
        move.b  ciatodlo(%a1),%d0
        move.b  %d0,%d2
1:      move.b  ciatodlo(%a1),%d0
        cmp.b   %d2,%d0
        beq.s   1b
        rts

| D0.l = the time of day counter. The high byte read takes the whole
| counter and the low byte read releases the latch.
tod_ticks:
        moveq   #0,%d0
        move.b  ciatodhi(%a1),%d0
        lsl.l   #8,%d0
        moveq   #0,%d1
        move.b  ciatodmid(%a1),%d1
        or.l    %d1,%d0
        lsl.l   #8,%d0
        moveq   #0,%d1
        move.b  ciatodlo(%a1),%d1
        or.l    %d1,%d0
        rts

| A step of 2400 cycles of a 68000: the counter's moveq 4, 92 turns of
| 16 (a moveq of 4 and three adds of 4 each), 91 DBF at 10 and the last
| at 14: 4 + 92 * 16 + 91 * 10 + 14 = 2400.
step:
        moveq   #STEP_TURNS-1,%d0
1:      moveq   #1,%d1
        add.w   %d1,%d2
        add.w   %d1,%d2
        add.w   %d1,%d2
        dbf     %d0,1b
        rts

| The delay loops as they run from chip RAM: the 31 rounds of 61441 DBF
| turns and the rts. D6 = 30 on entry and D7 is loaded each round.
delay_template:
        move.w  #0xF000,%d7
1:      dbf     %d7,1b
        dbf     %d6,delay_template
        rts
delay_template_end:

| The list at A4: no bitplanes, the PAL display window, black, and the
| end. With chip mode it shows four zeroed bitplanes in high or low
| resolution instead.
build_list:
        movea.l %a4,%a0
        move.b  chip_display(%pc),%d0
        bne     build_chip_list
        move.l  #(BPLCON0 << 16) + 0x0200,(%a0)+
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.l  #(DIWSTOP << 16) + 0x2CC1,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

build_chip_list:
        move.b  chip_display(%pc),%d0
        cmpi.b  #DISPLAY_LORES4,%d0
        beq.s   lores_list
        move.l  #(BPLCON0 << 16) + 0xC200,(%a0)+
        move.l  #(DDFSTRT << 16) + 0x003C,(%a0)+
        move.l  #(DDFSTOP << 16) + 0x00D4,(%a0)+
        move.l  #(BPL1MOD << 16) + 0xFFB0,(%a0)+
        move.l  #(BPL2MOD << 16) + 0xFFB0,(%a0)+
        moveq   #HIRES_ROW_BYTES,%d1
        bra.s   chip_pointers
lores_list:
        move.l  #(BPLCON0 << 16) + 0x4200,(%a0)+
        move.l  #(DDFSTRT << 16) + 0x0038,(%a0)+
        move.l  #(DDFSTOP << 16) + 0x00D0,(%a0)+
        move.l  #(BPL1MOD << 16) + 0xFFD8,(%a0)+
        move.l  #(BPL2MOD << 16) + 0xFFD8,(%a0)+
        moveq   #LORES_ROW_BYTES,%d1
chip_pointers:
        movea.l plane_buffer(%pc),%a1
        move.w  #BPL1PTH,%d0
        moveq   #PLANE_COUNT-1,%d3
1:      move.w  %d0,(%a0)+
        move.l  %a1,%d2
        swap    %d2
        move.w  %d2,(%a0)+
        addq.w  #2,%d0
        move.w  %d0,(%a0)+
        swap    %d2
        move.w  %d2,(%a0)+
        addq.w  #2,%d0
        adda.l  %d1,%a1
        dbf     %d3,1b
        move.l  #(DIWSTRT << 16) + 0x2C81,(%a0)+
        move.l  #(DIWSTOP << 16) + 0x2CC1,(%a0)+
        move.l  #(COLOR00 << 16),(%a0)+
        move.l  #0xFFFFFFFE,(%a0)
        rts

| Allocates the chip RAM of the delay loop's copy and the zeroed
| bitplanes, and copies the loop. Returns D0.l = 0 when memory was short.
allocate_chip:
        move.l  #(delay_template_end-delay_template),%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.s   1f
        lea     chip_code(%pc),%a1
        move.l  %d0,(%a1)
        movea.l %d0,%a1
        lea     delay_template(%pc),%a0
        moveq   #(delay_template_end-delay_template)/2-1,%d0
2:      move.w  (%a0)+,(%a1)+
        dbf     %d0,2b
        move.l  #HIRES_PLANE_BYTES,%d0
        move.b  chip_display(%pc),%d1
        cmpi.b  #DISPLAY_LORES4,%d1
        bne.s   3f
        move.l  #LORES_PLANE_BYTES,%d0
3:      lea     plane_bytes(%pc),%a1
        move.l  %d0,(%a1)
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        beq.s   1f
        lea     plane_buffer(%pc),%a1
        move.l  %d0,(%a1)
1:      rts

| Frees the bitplanes, the delay loop's copy and the copper list at A4.
| A6 = ExecBase.
free_memory:
        move.l  plane_buffer(%pc),%d0
        beq.s   1f
        movea.l %d0,%a1
        move.l  plane_bytes(%pc),%d0
        jsr     FreeMem(%a6)
1:      move.l  chip_code(%pc),%d0
        beq.s   2f
        movea.l %d0,%a1
        move.l  #(delay_template_end-delay_template),%d0
        jsr     FreeMem(%a6)
2:      movea.l %a4,%a1
        move.l  #LIST_BYTES,%d0
        jsr     FreeMem(%a6)
        rts

| Writes the D3 bytes at A0 to the output.
say:
        move.l  %a0,%d2
        move.l  dosbase(%pc),%d0
        movea.l %d0,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        move.l  %d2,%a0
        jmp     Write(%a6)

| Appends the text at A1 up to its zero to the text at A0.
append_text:
        move.b  (%a1)+,%d1
        beq.s   1f
        move.b  %d1,(%a0)+
        bra.s   append_text
1:      rts

| Appends D0.l in decimal to the text at A0.
append_dec:
        lea     dec_end(%pc),%a1
        clr.b   (%a1)
1:      bsr     div10
        addi.b  #'0',%d1
        move.b  %d1,-(%a1)
        tst.l   %d0
        bne.s   1b
2:      move.b  (%a1)+,%d1
        beq.s   3f
        move.b  %d1,(%a0)+
        bra.s   2b
3:      rts

| Divides D0.l by 10: D0.l becomes the quotient and D1.w the remainder.
div10:
        move.l  %d0,%d1
        swap    %d1
        andi.l  #0xFFFF,%d1
        divu.w  #10,%d1
        move.w  %d1,%d2
        clr.w   %d1
        move.w  %d0,%d1
        divu.w  #10,%d1
        andi.l  #0xFFFF,%d2
        swap    %d2
        move.l  %d2,%d0
        move.w  %d1,%d0
        swap    %d1
        rts

        .even
mode:           .byte   0
chip_display:   .byte   0
        .even
quick_steps:    .long   0
dosbase:        .long   0
chip_code:      .long   0
plane_buffer:   .long   0
plane_bytes:    .long   0
report_buffer:  .space  REPORT_BYTES
dec_digits:     .space  DEC_DIGITS
dec_end:        .byte   0
        .even
dosname:        .asciz  "dos.library"
gfxname:        .asciz  "graphics.library"
prefix:         .asciz  "pacetest: "
ticks_word:     .asciz  " ticks, "
steps_word:     .asciz  " steps\n"
        .even
