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

| Reads the boot block of the disk in DF0: by the drive hardware, as a game
| started from AmigaDOS does once it loads with its own track loader: it
| selects the drive with its motor on, steps in once and then out until the
| drive says it is at track 0, waits until the drive is ready, and reads the
| track by disk DMA from a sync word on. Sector 0 of track 0 must start with
| the "DOS" of the boot block.
|
| Returns 0 when it read the boot block, or 20.

        .set    OpenLibrary, -552
        .set    CloseLibrary, -414
        .set    AllocMem, -198
        .set    FreeMem, -210
        .set    Delay, -198
        .set    Write, -48
        .set    Output, -60

        .set    MEMF_CHIP, 2
        .set    RETURN_FAIL, 20

        .set    CUSTOM, 0xDFF000
        .set    DMACONR, 0x002
        .set    INTREQR, 0x01E
        .set    DSKPTH, 0x020
        .set    DSKLEN, 0x024
        .set    DSKSYNC, 0x07E
        .set    DMACON, 0x096
        .set    INTREQ, 0x09C
        .set    ADKCON, 0x09E
        .set    DSKBLK, 0x0002
        .set    DISK_DMA, 0x0210        | DMAEN and DSKEN
        .set    DISK_ADK, 0x1500        | MFMPREC, WORDSYNC and FAST
        .set    SYNC, 0x4489

        .set    CIAAPRA, 0xBFE001
        .set    TK0, 4                  | /TK0, low at track 0
        .set    RDY, 5                  | /RDY, low once the disk turns
        .set    CIABPRB, 0xBFD100
        .set    DESELECTED, 0xFF        | no drive selected, /MTR high
        .set    MOTOR, 0x7F             | /MTR low
        .set    OUTWARDS, 0x77          | DF0: selected, motor on, side 0
        .set    INWARDS, 0x75           | the same with /DIR low
        .set    MOTOR_OFF, 0xF7         | DF0: selected with /MTR high

        .set    CYLINDERS, 90
        .set    TICKS, 50               | a second of 50 Hz ticks
        .set    WORDS, 6400             | a track and some
        .set    BUFFER, 2 * WORDS
        .set    SECTOR, 1080            | the MFM bytes of a sector after its syncs
        .set    DATA, 56                | where its data's odd bits start

        .text
        .globl  _start

| A2 = CIA-B port B, A3 = the custom chips, A4 = the chip memory the track
| is read into, A5 = dos, D4 = the return code, D5 = port B's level while
| stepping, D7 = DMACON as it was.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d4
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq.s   done
        movea.l %d0,%a5
        move.l  #BUFFER,%d0
        moveq   #MEMF_CHIP,%d1
        jsr     AllocMem(%a6)
        lea     nomemory(%pc),%a0
        moveq   #nomemory_end-nomemory,%d3
        tst.l   %d0
        beq.s   report
        movea.l %d0,%a4
        bsr.s   read_boot_block
        movem.l %d3/%a0,-(%sp)
        movea.l 4.w,%a6
        movea.l %a4,%a1
        move.l  #BUFFER,%d0
        jsr     FreeMem(%a6)
        movem.l (%sp)+,%d3/%a0
report:
        bsr     say
        movea.l 4.w,%a6
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:   move.l  %d4,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Leaves the message to give in A0, its length in D3 and the return code in
| D4, with the drive stopped and disk DMA as it was.
read_boot_block:
        lea     CIABPRB,%a2
        lea     CUSTOM,%a3
        move.w  DMACONR(%a3),%d7
        move.b  #DESELECTED,(%a2)
        move.b  #MOTOR,(%a2)
        move.b  #OUTWARDS,(%a2)
        moveq   #INWARDS,%d5
        move.b  %d5,(%a2)
        bsr     step
        moveq   #OUTWARDS,%d5
        move.b  %d5,(%a2)
        moveq   #CYLINDERS-1,%d6
seek:   btst    #TK0,CIAAPRA
        beq.s   at_track0
        bsr     step
        dbf     %d6,seek
        lea     notrack0(%pc),%a0
        moveq   #notrack0_end-notrack0,%d3
        bra     stop_drive

at_track0:
        moveq   #TICKS-1,%d6
ready:  btst    #RDY,CIAAPRA
        beq.s   turning
        bsr     tick
        dbf     %d6,ready
        lea     notready(%pc),%a0
        moveq   #notready_end-notready,%d3
        bra     stop_drive

turning:
        move.w  #0x7F00,ADKCON(%a3)
        move.w  #0x8000+DISK_ADK,ADKCON(%a3)
        move.w  #SYNC,DSKSYNC(%a3)
        move.l  %a4,DSKPTH(%a3)
        move.w  #0x8000+DISK_DMA,DMACON(%a3)
        move.w  #DSKBLK,INTREQ(%a3)
        move.w  #0x4000,DSKLEN(%a3)
        move.w  #0x8000+WORDS,DSKLEN(%a3)
        move.w  #0x8000+WORDS,DSKLEN(%a3)
        moveq   #TICKS-1,%d6
transfer:
        btst    #1,INTREQR+1(%a3)
        bne.s   transferred
        bsr     tick
        dbf     %d6,transfer
        lea     notread(%pc),%a0
        moveq   #notread_end-notread,%d3
        bra     stop_dma
transferred:
        bsr     find_boot_block
stop_dma:
        move.w  #0x4000,DSKLEN(%a3)
        move.w  #DSKBLK,INTREQ(%a3)
        move.w  #DISK_ADK,ADKCON(%a3)
        not.w   %d7
        andi.w  #DISK_DMA,%d7           | what was off before is turned off again
        move.w  %d7,DMACON(%a3)
stop_drive:
        move.b  #DESELECTED,(%a2)
        move.b  #MOTOR_OFF,(%a2)
        move.b  #DESELECTED,(%a2)
        rts

| One step of the head in the direction D5 holds.
step:   move.b  %d5,%d0
        bclr    #0,%d0
        move.b  %d0,(%a2)
        move.b  %d5,(%a2)
        rts

tick:   movea.l %a5,%a6
        moveq   #1,%d1
        jmp     Delay(%a6)

| Looks for sector 0 of track 0 in the track read: its header's info long
| holds the format byte 0xFF, track 0 and sector 0. The read began just
| after a sync word, so the track may start with the second sync word of a
| sector or with its header.
find_boot_block:
        move.l  #0x55555555,%d2
        movea.l %a4,%a0
        lea     BUFFER-SECTOR(%a4),%a1
skip:   cmpi.w  #SYNC,(%a0)
        bne.s   header
        addq.l  #2,%a0
        bra.s   skip
header: cmpa.l  %a1,%a0
        bhs.s   missing
        move.l  (%a0),%d0
        move.l  4(%a0),%d1
        bsr.s   decode
        clr.b   %d0
        cmpi.l  #0xFF000000,%d0
        bne.s   next
        move.l  DATA(%a0),%d0
        move.l  DATA+512(%a0),%d1
        bsr.s   decode
        clr.b   %d0
        cmpi.l  #0x444F5300,%d0         | "DOS"
        bne.s   missing
        lea     found(%pc),%a0
        moveq   #found_end-found,%d3
        moveq   #0,%d4
        rts
next:   cmpa.l  %a1,%a0
        bhs.s   missing
        cmpi.w  #SYNC,(%a0)+
        bne.s   next
        bra.s   skip
missing:
        lea     noboot(%pc),%a0
        moveq   #noboot_end-noboot,%d3
        rts

| The long whose odd bits are in D0 and whose even bits are in D1, in D0.
decode: and.l   %d2,%d0
        add.l   %d0,%d0
        and.l   %d2,%d1
        or.l    %d1,%d0
        rts

| Writes D3 bytes at A0 to the output.
say:    move.l  %a0,%d2
        movea.l %a5,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        jmp     Write(%a6)

dosname:        .asciz  "dos.library"
nomemory:       .ascii  "tracktest: no chip memory\n"
nomemory_end:
notrack0:       .ascii  "tracktest: track 0 never came\n"
notrack0_end:
notready:       .ascii  "tracktest: the drive never got ready\n"
notready_end:
notread:        .ascii  "tracktest: the read never ended\n"
notread_end:
noboot:         .ascii  "tracktest: no boot block on track 0\n"
noboot_end:
found:          .ascii  "tracktest: read the boot block from track 0\n"
found_end:
        .even
