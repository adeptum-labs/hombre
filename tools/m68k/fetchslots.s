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

| A boot block that shows where the copper gets the bus while the planes
| fetch. The screen is a stack of bands, one for each display mode of the
| table below, and every band is a white line and then four groups of
| LINES_PER_PHASE lines. A line of the group waits for its colour clock,
| 0x58, 0x5A, 0x5C or 0x5E, and then makes 12 MOVEs to COLOR00, red and
| blue in turn, so that 12 edges show where the MOVEs landed. Every line
| fetches from DDFSTRT 0x60 to DDFSTOP 0x80 the planes of its band from a
| buffer of zeros, so only COLOR00 shows; a plane slot that holds the copper
| off the bus moves the edges after it on. The first band has no planes
| and shows the copper's own pace; the lines past the last band are black.
| tools/fetch_slots.py builds the disk and reads the edges off a picture.

        .equ    CUSTOM, 0xdff000
        .equ    COP1LC, 0x080
        .equ    COPJMP1, 0x088
        .equ    DMACON, 0x096
        .equ    INTENA, 0x09a
        .equ    INTREQ, 0x09c
        .equ    SPR0POS, 0x140

        .equ    ZERO_BYTES, 0x8000
        .equ    LIST_BYTES, 0x4000
        .equ    MEMF_CHIP_CLEAR, 0x10002
        .equ    FIRST_LINE, 0x30
        .equ    LINES_PER_PHASE, 2
        .equ    MOVES, 12

        .equ    AllocMem, -198
        .equ    Forbid, -132
        .equ    Supervisor, -30

| The boot block. A6 holds ExecBase.
        .text
        .ascii  "DOS\0"
        .long   0                       | the checksum, filled in by the tool
        .long   880
        move.l  #ZERO_BYTES+LIST_BYTES,%d0
        move.l  #MEMF_CHIP_CLEAR,%d1
        jsr     AllocMem(%a6)
        tst.l   %d0
        bne.s   1f
        moveq   #-1,%d0
        rts
1:      movea.l %d0,%a3                 | the copper list
        lea     LIST_BYTES(%a3),%a2     | the planes' zeros
        jsr     Forbid(%a6)
        bsr     build
        lea     CUSTOM,%a5
        move.w  #0x7fff,INTENA(%a5)
        move.w  #0x7fff,INTREQ(%a5)
        move.w  #0x7fff,DMACON(%a5)
        | No sprite shows: their DMA stays off and their registers are 0.
        lea     SPR0POS(%a5),%a0
        moveq   #0,%d1
        moveq   #15,%d0
2:      move.l  %d1,(%a0)+
        dbra    %d0,2b
        lea     registers(%pc),%a1
3:      move.w  (%a1)+,%d0
        bmi.s   4f
        move.w  (%a1)+,(%a5,%d0.w)
        bra.s   3b
4:      move.l  %a3,COP1LC(%a5)
        move.w  %d0,COPJMP1(%a5)
        move.w  #0x8380,DMACON(%a5)     | DMA, planes and copper on
        lea     halt(%pc),%a5
        jsr     Supervisor(%a6)
halt:   stop    #0x2700
        bra.s   halt

| Writes the copper list to A3 for the planes at A2.
build:
        movea.l %a3,%a0
        move.l  #0x2001fffe,(%a0)+      | line 0x20: every pointer to the zeros
        move.l  %a2,%d0
        move.w  #0x00e0,%d1
        moveq   #7,%d2
1:      move.w  %d1,(%a0)+
        swap    %d0
        move.w  %d0,(%a0)+
        addq.w  #2,%d1
        move.w  %d1,(%a0)+
        swap    %d0
        move.w  %d0,(%a0)+
        addq.w  #2,%d1
        dbra    %d2,1b
        lea     bands(%pc),%a1
        move.w  #FIRST_LINE,%d3
        moveq   #0,%d7                  | not past line 255 yet
band:
        move.w  (%a1)+,%d4              | BPLCON0, 0 after the last band
        beq.s   done
        move.w  (%a1)+,%d5              | FMODE
        moveq   #0x14,%d0
        bsr.s   wait_line
        move.l  #0x01800fff,(%a0)+      | white
        move.w  #0x0100,(%a0)+
        move.w  %d4,(%a0)+
        move.w  #0x01fc,(%a0)+
        move.w  %d5,(%a0)+
        addq.w  #1,%d3
        lea     phases(%pc),%a4
        moveq   #3,%d6
phase:
        move.w  (%a4)+,%d4
        moveq   #LINES_PER_PHASE-1,%d5
line:
        move.w  %d4,%d0
        bsr.s   wait_line
        moveq   #MOVES/2-1,%d2
2:      move.l  #0x01800f00,(%a0)+      | red
        move.l  #0x0180000f,(%a0)+      | blue
        dbra    %d2,2b
        addq.w  #1,%d3
        dbra    %d5,line
        dbra    %d6,phase
        bra.s   band
done:
        moveq   #0x14,%d0
        bsr.s   wait_line
        move.l  #0x01800000,(%a0)+      | black to the frame's end
        moveq   #-2,%d0
        move.l  %d0,(%a0)+              | WAIT 0xFFFE: the frame's end
        rts

| Writes a WAIT for line D3 at colour clock D0, after one for the end of
| line 255 when D3 is the first line past it.
wait_line:
        cmpi.w  #0x100,%d3
        blo.s   1f
        tst.b   %d7
        bne.s   1f
        move.l  #0xffdffffe,(%a0)+
        st      %d7
1:      move.w  %d3,%d1
        lsl.w   #8,%d1
        or.w    %d0,%d1
        ori.w   #1,%d1
        move.w  %d1,(%a0)+
        move.w  #0xfffe,(%a0)+
        rts

| Register and value pairs the processor writes before the copper starts.
registers:
        .word   0x08e, 0x2c81           | DIWSTRT
        .word   0x090, 0x2cc1           | DIWSTOP
        .word   0x092, 0x0060           | DDFSTRT
        .word   0x094, 0x0080           | DDFSTOP
        .word   0x102, 0x0000           | BPLCON1
        .word   0x104, 0x0000           | BPLCON2
        .word   0x106, 0x0c00           | BPLCON3
        .word   0x108, 0x0000           | BPL1MOD
        .word   0x10a, 0x0000           | BPL2MOD
        .word   0x10c, 0x0011           | BPLCON4
        .word   0x1fc, 0x0000           | FMODE
        .word   0x100, 0x0200           | BPLCON0
        .word   0x180, 0x0fff           | COLOR00
        .word   -1

| The colour clocks the lines of a band's four groups wait for.
phases:
        .word   0x58, 0x5a, 0x5c, 0x5e

| BPLCON0 and FMODE of each band, top to bottom; tools/fetch_slots.py
| names them in the same order.
bands:
        .word   0x0200, 0               | no planes
        .word   0x4200, 0               | low resolution, 4 planes
        .word   0x5200, 0               | low resolution, 5 planes
        .word   0x6200, 0               | low resolution, 6 planes
        .word   0xa200, 0               | high resolution, 2 planes
        .word   0xb200, 0               | high resolution, 3 planes
        .word   0xc200, 0               | high resolution, 4 planes
        .word   0x7200, 0               | low resolution, 7 planes
        .word   0x0210, 0               | low resolution, 8 planes
        .word   0x1240, 0               | super high resolution, 1 plane
        .word   0x2240, 0               | super high resolution, 2 planes
        .word   0x6200, 1               | low resolution, 6 planes, 2x
        .word   0x0210, 1               | low resolution, 8 planes, 2x
        .word   0xc200, 1               | high resolution, 4 planes, 2x
        .word   0xd200, 1               | high resolution, 5 planes, 2x
        .word   0xe200, 1               | high resolution, 6 planes, 2x
        .word   0x8210, 1               | high resolution, 8 planes, 2x
        .word   0x3240, 1               | super high resolution, 3 planes, 2x
        .word   0x4240, 1               | super high resolution, 4 planes, 2x
        .word   0x0210, 3               | low resolution, 8 planes, 4x
        .word   0x8210, 3               | high resolution, 8 planes, 4x
        .word   0x5240, 3               | super high resolution, 5 planes, 4x
        .word   0x0250, 3               | super high resolution, 8 planes, 4x
        .word   0x0200, 0               | no planes again
        .word   0
