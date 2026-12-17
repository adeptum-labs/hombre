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

| Checks that the chips and the processor are the ones the monitor's
| Hardware tab chose. The first character of the argument names the chip
| set: o for OCS, e for ECS, a for AGA, as Hombre's chip set also reads.
| The second names the processor: 0 for a 68000, 2 for a 68020. It also
| checks that the machine is a PAL one: VPOSR names a PAL Agnus or Alice,
| GfxBase's DisplayFlags say PAL and not NTSC, and ExecBase's
| VBlankFrequency is 50.
|
| Returns 0, or the number of the first check that failed.

        .set    EXECBASE, 4
        .set    ATTNFLAGS, 296
        .set    LVO_OPENLIBRARY, -552
        .set    LVO_CLOSELIBRARY, -414
        .set    LVO_SETCHIPREV, -888
        .set    CHIPREVBITS0, 236
        .set    VPOSR, 0x004
        .set    DENISEID, 0x07C
        .set    DISPLAYFLAGS, 206
        .set    DISPLAYFLAGS_NTSC, 0x01
        .set    DISPLAYFLAGS_PAL, 0x04
        .set    VBLANKFREQUENCY, 530

        .text
        .globl  _start

| D7 = the check running, D5 = the chip set letter, D4 = the processor
| digit, D6 = the ChipRevBits0 the chips have, A4 = GfxBase, A5 = the chips.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d5
        moveq   #0,%d4
        move.b  (%a0),%d5
        move.b  1(%a0),%d4
        movea.l #0xDFF000,%a5

        moveq   #1,%d7                  | the argument names chips and a processor
        cmpi.b  #'o',%d5
        beq.s   .Lchips_named
        cmpi.b  #'e',%d5
        beq.s   .Lchips_named
        cmpi.b  #'a',%d5
        bne     .Lfailed
.Lchips_named:
        cmpi.b  #'0',%d4
        beq.s   .Lcpu_named
        cmpi.b  #'2',%d4
        bne     .Lfailed
.Lcpu_named:

        moveq   #2,%d7                  | VPOSR's Agnus or Alice, PAL or NTSC
        move.w  VPOSR(%a5),%d0
        andi.w  #0x6F00,%d0
        move.w  #0x0000,%d1
        cmpi.b  #'o',%d5
        beq.s   .Lagnus
        move.w  #0x2000,%d1
        cmpi.b  #'e',%d5
        beq.s   .Lagnus
        move.w  #0x2300,%d1
.Lagnus:
        cmp.w   %d1,%d0
        bne     .Lfailed

        moveq   #3,%d7                  | DENISEID's Denise or Lisa
        move.w  DENISEID(%a5),%d0
        move.w  DENISEID(%a5),%d1
        cmpi.b  #'o',%d5
        bne.s   .Ldenise_id
        cmp.w   %d0,%d1                 | no register: steady, neither ECS nor AGA
        bne     .Lfailed
        andi.w  #0x0006,%d0
        cmpi.w  #0x0006,%d0
        bne     .Lfailed
        bra.s   .Ldenise_done
.Ldenise_id:
        andi.w  #0x00FF,%d0
        move.w  #0x00FC,%d1
        cmpi.b  #'e',%d5
        beq.s   .Ldenise_cmp
        move.w  #0x00F8,%d1
.Ldenise_cmp:
        cmp.w   %d1,%d0
        bne     .Lfailed
.Ldenise_done:

        moveq   #4,%d7                  | graphics.library opens
        move.l  EXECBASE.w,%a6
        lea     gfxname(%pc),%a1
        moveq   #0,%d0
        jsr     LVO_OPENLIBRARY(%a6)
        tst.l   %d0
        beq     .Lfailed
        movea.l %d0,%a4

        moveq   #0,%d6
        cmpi.b  #'o',%d5
        beq.s   .Lbits_known
        moveq   #3,%d6
        cmpi.b  #'e',%d5
        beq.s   .Lbits_known
        moveq   #15,%d6
.Lbits_known:

        moveq   #5,%d7                  | GfxBase ChipRevBits0
        moveq   #0,%d0
        move.b  CHIPREVBITS0(%a4),%d0
        cmp.l   %d6,%d0
        bne.s   .Lclose_failed

        moveq   #6,%d7                  | SetChipRev(SETCHIPREV_BEST) answers the same
        movea.l %a4,%a6
        moveq   #-1,%d0
        jsr     LVO_SETCHIPREV(%a6)
        cmp.l   %d6,%d0
        bne.s   .Lclose_failed

        moveq   #7,%d7                  | AttnFlags: 68010 and 68020 bits on a 68020 only
        move.l  EXECBASE.w,%a6
        move.w  ATTNFLAGS(%a6),%d0
        andi.w  #3,%d0
        moveq   #0,%d1
        cmpi.b  #'0',%d4
        beq.s   .Lattn
        moveq   #3,%d1
.Lattn:
        cmp.w   %d1,%d0
        bne.s   .Lclose_failed

        moveq   #8,%d7                  | VPOSR: a PAL Agnus or Alice, bit 12 clear
        move.w  VPOSR(%a5),%d0
        andi.w  #0x1000,%d0
        bne.s   .Lclose_failed

        moveq   #9,%d7                  | GfxBase DisplayFlags: PAL, not NTSC
        move.w  DISPLAYFLAGS(%a4),%d0
        andi.w  #DISPLAYFLAGS_PAL+DISPLAYFLAGS_NTSC,%d0
        cmpi.w  #DISPLAYFLAGS_PAL,%d0
        bne.s   .Lclose_failed

        moveq   #10,%d7                 | ExecBase VBlankFrequency: 50
        cmpi.b  #50,VBLANKFREQUENCY(%a6)
        bne.s   .Lclose_failed

        movea.l %a4,%a1
        jsr     LVO_CLOSELIBRARY(%a6)
        moveq   #0,%d0
        bra.s   .Ldone

.Lclose_failed:
        move.l  EXECBASE.w,%a6
        movea.l %a4,%a1
        jsr     LVO_CLOSELIBRARY(%a6)
.Lfailed:
        move.l  %d7,%d0
.Ldone:
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

gfxname:
        .asciz  "graphics.library"
