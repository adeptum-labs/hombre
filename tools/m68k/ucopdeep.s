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

| Opens a quiet screen chosen by its argument: 8, 16 or 24 for a
| 800x600 HOMBRE screen in that depth, or l for a 640x512 PAL High Res
| Laced screen of two planes. It draws black, white bars and a white line
| on row 21, then gives the screen a user copper list that changes colour
| 1 at line 100, scrolls the picture from line 200, repeats rows with the
| modulo from line 250 and changes colour 0 at mid-line on line 400.
| After a Return it gives it the same list with colour 1 blue and waits
| for another Return. Prints "ucopdeep: shown" and "ucopdeep: changed".
| Returns 0, or 20 on failure.

        .set    AllocMem, -198
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198
        .set    Input, -54
        .set    Read, -42

        .set    CloseScreen, -66
        .set    RethinkDisplay, -390
        .set    OpenScreenTagList, -612
        .set    SetRGB4, -288
        .set    RectFill, -306
        .set    SetAPen, -342
        .set    SetDrMd, -354

        .set    CBump, -366
        .set    CMove, -372
        .set    CWait, -378
        .set    FreeVPortCopLists, -540
        .set    UCopperListInit, -594

        .set    sc_ViewPort, 44
        .set    sc_RastPort, 84
        .set    vp_UCopIns, 20
        .set    UCopList_SIZEOF, 12
        .set    MEMF_PUBLIC_CLEAR, 0x10001

        .set    SA_Width, 0x80000023
        .set    SA_Height, 0x80000024
        .set    SA_Depth, 0x80000025
        .set    SA_DisplayID, 0x80000032
        .set    SA_Quiet, 0x80000038
        .set    TAG_DONE, 0

        .set    BPLCON1, 0x102
        .set    BPL1MOD, 0x108
        .set    BPL2MOD, 0x10A
        .set    COLOR00, 0x180
        .set    COLOR01, 0x182
        .set    BLACK, 0x000
        .set    WHITE, 0xFFF
        .set    GREEN, 0x0F0
        .set    BLUE, 0x00F
        .set    RED, 0xF00
        .set    JAM1, 0
        .set    LIST_INS, 10
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = graphics.library,
| A2 = the screen, D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        suba.l  %a4,%a4
        suba.l  %a5,%a5
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     cleanup
| Read the argument line away first, so that only a Return typed later
| ends a wait.
        bsr     read_args
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     fail
        lea     gfxname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a3
        tst.l   %d0
        beq     fail
        bsr     choose_mode
        beq     fail

        suba.l  %a0,%a0
        lea     screentags(%pc),%a1
        movea.l %a4,%a6
        jsr     OpenScreenTagList(%a6)
        movea.l %d0,%a2
        tst.l   %d0
        beq     fail

        movea.l %a2,%a0
        moveq   #0,%d0
        move.l  #BLACK,%d1
        bsr     set_pen
        movea.l %a2,%a0
        moveq   #1,%d0
        move.l  #WHITE,%d1
        bsr     set_pen
        bsr     draw_picture
        bsr     build_list
        beq     fail

        movea.l %a4,%a6
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_shown(%pc),%a0
        bsr     print
        bsr     wait_key

        lea     sc_ViewPort(%a2),%a0
        movea.l %a3,%a6
        jsr     FreeVPortCopLists(%a6)
        move.w  #BLUE,colour1_val
        bsr     build_list
        beq     fail
        movea.l %a4,%a6
        jsr     RethinkDisplay(%a6)
        move.l  #50,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
        lea     msg_changed(%pc),%a0
        bsr     print
        bsr     wait_key
        moveq   #0,%d2
        bra     cleanup

fail:
        lea     err_fail(%pc),%a0
        bsr     print
cleanup:
        move.l  %a2,%d0
        beq.s   1f
        movea.l %a2,%a0
        movea.l %a4,%a6
        jsr     CloseScreen(%a6)
        suba.l  %a2,%a2
        move.l  #20,%d1
        movea.l %a5,%a6
        jsr     Delay(%a6)
1:      movea.l 4.w,%a6
        move.l  %a3,%d0
        beq.s   2f
        movea.l %a3,%a1
        jsr     CloseLibrary(%a6)
2:      move.l  %a4,%d0
        beq.s   3f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
3:      move.l  %a5,%d0
        beq.s   4f
        movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
4:      move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Reads the shell's argument line, keeping its first two characters in
| arg0 and arg1.
read_args:
        movem.l %d2-%d4/%a6,-(%sp)
        move.l  #key,%d2
        moveq   #1,%d3
        moveq   #0,%d4
1:      movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,%d1
        beq.s   2f
        jsr     Read(%a6)
        tst.l   %d0
        ble.s   2f
        tst.l   %d4
        bne.s   3f
        move.b  key,%d1
        move.b  %d1,arg0
        bra.s   5f
3:      cmpi.l  #1,%d4
        bne.s   5f
        move.b  key,%d1
        move.b  %d1,arg1
5:      addq.l  #1,%d4
        cmpi.b  #10,key
        bne.s   1b
2:      movem.l (%sp)+,%d2-%d4/%a6
        rts

| Picks the screen's mode, size, depth and modulo from arg0 and arg1.
| Z is clear when the argument names none.
choose_mode:
        cmpi.b  #'8',arg0
        bne.w   try16
        cmpi.b  #10,arg1
        bne.w   choose_bad
        move.l  #0x51001000,tag_mode
        move.l  #800,tag_width
        move.l  #600,tag_height
        move.l  #8,tag_depth
        move.w  #0xFF9C,modulo_val
        bra.w   choose_good
try16:
        cmpi.b  #'1',arg0
        bne.w   try24
        cmpi.b  #'6',arg1
        bne.w   choose_bad
        move.l  #0x51001001,tag_mode
        move.l  #800,tag_width
        move.l  #600,tag_height
        move.l  #16,tag_depth
        move.w  #0xFF9C,modulo_val
        bra.w   choose_good
try24:
        cmpi.b  #'2',arg0
        bne.w   trylace
        cmpi.b  #'4',arg1
        bne.w   choose_bad
        move.l  #0x51001002,tag_mode
        move.l  #800,tag_width
        move.l  #600,tag_height
        move.l  #24,tag_depth
        move.w  #0xFF9C,modulo_val
        bra.w   choose_good
trylace:
        cmpi.b  #'l',arg0
        bne.w   choose_bad
        cmpi.b  #10,arg1
        bne.w   choose_bad
        move.l  #0x29004,tag_mode
        move.l  #640,tag_width
        move.l  #512,tag_height
        move.l  #2,tag_depth
        move.w  #0xFFB0,modulo_val
choose_good:
        moveq   #1,%d0
        rts
choose_bad:
        moveq   #0,%d0
        rts

| Sets pen D0 of the screen A0 to the RGB4 value D1.
set_pen:
        movem.l %d2-%d3/%a6,-(%sp)
        lea     sc_ViewPort(%a0),%a0
        move.l  %d1,%d3
        andi.l  #15,%d3
        move.l  %d1,%d2
        lsr.l   #4,%d2
        andi.l  #15,%d2
        lsr.l   #8,%d1
        andi.l  #15,%d1
        movea.l %a3,%a6
        jsr     SetRGB4(%a6)
        movem.l (%sp)+,%d2-%d3/%a6
        rts

| Fills the screen black, its white bars and the white line on row 21.
draw_picture:
        movem.l %d2-%d4/%a1/%a6,-(%sp)
        movea.l %a3,%a6
        lea     sc_RastPort(%a2),%a1
        moveq   #JAM1,%d0
        jsr     SetDrMd(%a6)
        lea     sc_RastPort(%a2),%a1
        moveq   #0,%d0
        jsr     SetAPen(%a6)
        lea     sc_RastPort(%a2),%a1
        moveq   #0,%d0
        moveq   #0,%d1
        move.l  tag_width,%d2
        subq.w  #1,%d2
        move.l  tag_height,%d3
        subq.w  #1,%d3
        jsr     RectFill(%a6)
        lea     sc_RastPort(%a2),%a1
        moveq   #1,%d0
        jsr     SetAPen(%a6)
        moveq   #0,%d4
draw_bars:
        move.l  tag_width,%d0
        cmp.w   %d0,%d4
        bge.s   bars_done
        lea     sc_RastPort(%a2),%a1
        move.w  %d4,%d0
        moveq   #0,%d1
        move.w  %d4,%d2
        add.w   #39,%d2
        move.w  #299,%d3
        jsr     RectFill(%a6)
        add.w   #80,%d4
        bra.s   draw_bars
bars_done:
        lea     sc_RastPort(%a2),%a1
        moveq   #0,%d0
        moveq   #21,%d1
        move.l  tag_width,%d2
        subq.w  #1,%d2
        moveq   #21,%d3
        jsr     RectFill(%a6)
        movem.l (%sp)+,%d2-%d4/%a1/%a6
        rts

| Builds the screen's user copper list and points its UCopIns at it.
build_list:
        movem.l %d2-%d4/%a2/%a5,-(%sp)
        movea.l 4.w,%a6
        moveq   #UCopList_SIZEOF,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l %d0,%a5
        move.l  %a5,ucl_ptr
        tst.l   %d0
        beq.w   9f
        movea.l %a3,%a6
        movea.l %a5,%a0
        moveq   #LIST_INS,%d0
        jsr     UCopperListInit(%a6)
        tst.l   %d0
        beq.w   9f
        move.l  %a5,sc_ViewPort+vp_UCopIns(%a2)

        move.w  #100,%d0
        moveq   #0,%d1
        bsr     add_wait
        move.w  #COLOR01,%d0
        move.w  colour1_val,%d1
        bsr     add_move

        move.w  #200,%d0
        moveq   #0,%d1
        bsr     add_wait
        move.w  #BPLCON1,%d0
        move.w  #0x0088,%d1
        bsr     add_move

        move.w  #250,%d0
        moveq   #0,%d1
        bsr     add_wait
        move.w  #BPL1MOD,%d0
        move.w  modulo_val,%d1
        bsr     add_move
        move.w  #BPL2MOD,%d0
        move.w  modulo_val,%d1
        bsr     add_move

        move.w  #400,%d0
        move.w  #100,%d1
        bsr     add_wait
        move.w  #COLOR00,%d0
        move.w  #RED,%d1
        bsr     add_move

        move.w  #10000,%d0
        move.w  #255,%d1
        bsr     add_wait
        moveq   #1,%d0
9:      movem.l (%sp)+,%d2-%d4/%a2/%a5
        rts

add_wait:
        movea.l ucl_ptr,%a1
        jsr     CWait(%a6)
        movea.l ucl_ptr,%a1
        jmp     CBump(%a6)

add_move:
        movea.l ucl_ptr,%a1
        jsr     CMove(%a6)
        movea.l ucl_ptr,%a1
        jmp     CBump(%a6)

| Waits until a key is read from the shell's input.
wait_key:
        movem.l %d2-%d3/%a6,-(%sp)
        move.l  #key,%d2
        moveq   #1,%d3
1:      movea.l %a5,%a6
        jsr     Input(%a6)
        move.l  %d0,%d1
        beq.s   2f
        jsr     Read(%a6)
        tst.l   %d0
        ble.s   2f
        cmpi.b  #10,key
        bne.s   1b
2:      movem.l (%sp)+,%d2-%d3/%a6
        rts

| Prints the NUL-terminated string at A0 through dos Write(Output()).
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
intname:        .asciz  "intuition.library"
gfxname:        .asciz  "graphics.library"
msg_shown:      .asciz  "ucopdeep: shown\n"
msg_changed:    .asciz  "ucopdeep: changed\n"
err_fail:       .asciz  "ucopdeep: failed\n"
        .even
ucl_ptr:        .long   0
colour1_val:    .word   GREEN
modulo_val:     .word   0xFF9C
key:            .byte   0
arg0:           .byte   0
arg1:           .byte   0
        .even
screentags:
        .long   SA_DisplayID
tag_mode:
        .long   0
        .long   SA_Width
tag_width:
        .long   0
        .long   SA_Height
tag_height:
        .long   0
        .long   SA_Depth
tag_depth:
        .long   0
        .long   SA_Quiet
        .long   1
        .long   TAG_DONE
        .long   0
