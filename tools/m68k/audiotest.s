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

| Takes AUD0's interrupt and plays two blocks of 100 words at period 358,
| about 20 ms each, from chip memory: the handler points AUD0LC at the
| other block each time, as a replayer that chains samples does. After a
| second it says whether the handler ran once a block.
|
| With an argument starting with v it puts its own handler at the level 4
| autovector instead, as a game does, and counts the blocks of 50 frames,
| waiting for the beam.
|
| With an argument starting with m it writes AUD0DAT by hand, 50 times, and
| says whether its level 4 handler had run a branch after the write: the
| request is due at once, and a tick later is too late for the next word.
| No loop waits for the handler, which would have the request looked for.

        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    SetIntVector, -162
        .set    OpenLibrary, -552
        .set    Delay, -198
        .set    Write, -48
        .set    Output, -60

        .set    MEMF_CHIP, 2
        .set    MEMF_CLEAR, 0x10000
        .set    CUSTOM, 0xDFF000
        .set    vposr, 0x04
        .set    dmacon, 0x96
        .set    intena, 0x9A
        .set    intreq, 0x9C
        .set    aud0lc, 0xA0
        .set    aud0len, 0xA4
        .set    aud0per, 0xA6
        .set    aud0vol, 0xA8
        .set    aud0dat, 0xAA
        .set    vhposr, 0x06
        .set    INTB_AUD0, 7
        .set    LEVEL4, 0x70
        .set    WORDS, 100
        .set    PERIOD, 358
        .set    FRAMES, 50
        .set    FEWEST, 35
        .set    MOST, 60
        .set    MANUAL_PERIOD, 400      | a word lasts about three lines
        .set    TRIES, 50
        .set    PROMPT, 45
        .set    STOP_LINES, 8
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

_start:
        movem.l %d2-%d6/%a2-%a6,-(%sp)
        move.b  (%a0),%d4
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     fail
        movea.l %d0,%a5
        move.l  #WORDS*4,%d0
        move.l  #MEMF_CHIP+MEMF_CLEAR,%d1
        jsr     AllocMem(%a6)
        lea     nochip(%pc),%a0
        moveq   #nochip_end-nochip,%d3
        tst.l   %d0
        beq     say_fail
        movea.l %d0,%a3
        lea     blocks(%pc),%a0
        move.l  %a3,(%a0)+              | the block that plays first
        lea     WORDS*2(%a3),%a1
        move.l  %a1,(%a0)               | and the other
        lea     CUSTOM,%a2
        move.l  %a3,aud0lc(%a2)
        move.w  #WORDS,aud0len(%a2)
        move.w  #PERIOD,aud0per(%a2)
        clr.w   aud0vol(%a2)
        cmpi.b  #'v',%d4
        beq     own
        cmpi.b  #'m',%d4
        beq     manual

        moveq   #INTB_AUD0,%d0
        lea     interrupt(%pc),%a1
        jsr     SetIntVector(%a6)
        move.l  %d0,%d5
        move.w  #0x8080,intena(%a2)     | SETCLR, AUD0
        move.w  #0x8201,dmacon(%a2)     | SETCLR, DMAEN, AUD0EN
        movea.l %a5,%a6
        moveq   #50,%d1
        jsr     Delay(%a6)
        bsr     quiet
        movea.l 4.w,%a6
        moveq   #INTB_AUD0,%d0
        movea.l %d5,%a1
        jsr     SetIntVector(%a6)
        lea     ran(%pc),%a4
        moveq   #ran_end-ran,%d6
        bra     judge

own:    move.l  LEVEL4,%d5
        lea     level4(%pc),%a0
        move.l  %a0,LEVEL4
        move.w  #0xC080,intena(%a2)     | SETCLR, INTEN, AUD0
        move.w  #0x8201,dmacon(%a2)
        moveq   #FRAMES-1,%d6
1:      move.l  vposr(%a2),%d0          | line 256
        andi.l  #0x1FF00,%d0
        cmpi.l  #0x10000,%d0
        bne.s   1b
2:      move.l  vposr(%a2),%d0          | and past it
        andi.l  #0x1FF00,%d0
        cmpi.l  #0x10000,%d0
        beq.s   2b
        dbra    %d6,1b
        bsr     quiet
        move.l  %d5,LEVEL4
        lea     entered(%pc),%a4
        moveq   #entered_end-entered,%d6
        bra     judge

manual: move.l  LEVEL4,%d5
        lea     manual4(%pc),%a0
        move.l  %a0,LEVEL4
        move.w  #MANUAL_PERIOD,aud0per(%a2)
        moveq   #TRIES-1,%d6
        moveq   #0,%d2                  | the writes answered at once
trial:  move.w  #1<<INTB_AUD0,intreq(%a2)
        lea     count(%pc),%a0
        clr.l   (%a0)
        move.w  #0xC080,intena(%a2)
        jmp     1f(%pc)                 | what that write raised is taken first
1:      clr.w   aud0dat(%a2)
        jmp     2f(%pc)                 | the handler comes between blocks
2:      tst.l   (%a0)
        beq.s   5f
        addq.l  #1,%d2
5:      move.w  #1<<INTB_AUD0,intena(%a2)
        moveq   #STOP_LINES-1,%d3       | the word ends, and the channel stops
6:      move.b  vhposr(%a2),%d0
7:      cmp.b   vhposr(%a2),%d0
        beq.s   7b
        dbra    %d3,6b
        dbra    %d6,trial
        bsr     quiet
        move.l  %d5,LEVEL4
        lea     late(%pc),%a0
        moveq   #late_end-late,%d3
        cmpi.l  #PROMPT,%d2
        blo     free_fail
        lea     prompt(%pc),%a4
        moveq   #prompt_end-prompt,%d6
        bra     passed

| a4 and d6: what to say when the handler ran once a block.
judge:  move.l  count(%pc),%d0
        lea     none(%pc),%a0
        moveq   #none_end-none,%d3
        tst.l   %d0
        beq     free_fail
        lea     rate(%pc),%a0
        moveq   #rate_end-rate,%d3
        cmpi.l  #FEWEST,%d0
        blo     free_fail
        cmpi.l  #MOST,%d0
        bhi     free_fail
passed: movea.l %a4,%a0
        move.l  %d6,%d3
        bsr     say
        bsr     free
        moveq   #0,%d0
        bra     done

free_fail:
        bsr     say
        bsr     free
        bra     fail
say_fail:
        bsr     say
fail:   moveq   #RETURN_FAIL,%d0
done:   movem.l (%sp)+,%d2-%d6/%a2-%a6
        rts

| Stops the channel and its interrupt.
quiet:  move.w  #0x0001,dmacon(%a2)
        move.w  #1<<INTB_AUD0,intena(%a2)
        move.w  #1<<INTB_AUD0,intreq(%a2)
        rts

free:   movea.l 4.w,%a6
        movea.l %a3,%a1
        move.l  #WORDS*4,%d0
        jmp     FreeMem(%a6)

| Writes d3 bytes at a0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

| AUD0's handler: A0 the chips, A1 is_Data, the count and the blocks. The
| block that started repeats unless AUD0LC changes now: it points at the
| other one, for the DMA to take at the end of this one.
serve:  addq.l  #1,(%a1)+
        move.l  (%a1)+,%d0              | the block that plays
        move.l  (%a1),%d1               | the other
        move.l  %d0,(%a1)
        move.l  %d1,-(%a1)
        move.l  %d1,aud0lc(%a0)
        move.w  #1<<INTB_AUD0,intreq(%a0)
        rts

level4: movem.l %d0-%d1/%a0-%a1,-(%sp)
        lea     CUSTOM,%a0
        lea     count(%pc),%a1
        bsr.s   serve
        movem.l (%sp)+,%d0-%d1/%a0-%a1
        rte

| The handler for a word written by hand: it leaves the request standing,
| which stops the channel at the word's end.
manual4: move.l %a0,-(%sp)
        lea     count(%pc),%a0
        addq.l  #1,(%a0)
        move.w  #1<<INTB_AUD0,CUSTOM+intena
        movea.l (%sp)+,%a0
        rte

        .even
count:          .long   0
blocks:         .long   0, 0
interrupt:      .long   0, 0
                .byte   2, 0
                .long   audiotestname
                .long   count
                .long   serve

dosname:        .asciz  "dos.library"
audiotestname:  .asciz  "audiotest"
nochip:         .ascii  "audiotest: no chip memory\n"
nochip_end:
none:           .ascii  "audiotest: the audio interrupt never came\n"
none_end:
rate:           .ascii  "audiotest: the audio interrupt did not come once a block\n"
rate_end:
ran:            .ascii  "audiotest: the audio interrupt ran its handler once a block\n"
ran_end:
entered:        .ascii  "audiotest: the level 4 handler ran once a block\n"
entered_end:
prompt:         .ascii  "audiotest: the level 4 handler took each manual word at once\n"
prompt_end:
late:           .ascii  "audiotest: the level 4 handler took a manual word late\n"
late_end:
        .even
