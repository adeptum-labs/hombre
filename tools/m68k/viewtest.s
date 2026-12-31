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


| A View of two ViewPorts, made with graphics.library alone: a low
| resolution one of 320x100 in 8 colours, whose stripes scroll sideways, and
| below it a high resolution one of 640x90 in 4 with a line of text on a
| background that fades. The View is made anew for every frame, as a game
| scrolls. The left mouse button ends the program, which then loads the View
| it found and frees all it took. An argument starting with L or l has it
| leave after 50 frames with its View still shown.
|
| Returns 0, or 20 when it cannot open a library, has no memory or MakeVPort
| or MrgCop reports an error.

        .set    AllocMem, -198
        .set    FindTask, -294
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552

        .set    Text, -60
        .set    LoadRGB4, -192
        .set    InitRastPort, -198
        .set    InitVPort, -204
        .set    MrgCop, -210
        .set    MakeVPort, -216
        .set    LoadView, -222
        .set    Move, -240
        .set    WaitTOF, -270
        .set    SetRGB4, -288
        .set    RectFill, -306
        .set    SetAPen, -342
        .set    InitView, -360
        .set    CBump, -366
        .set    CMove, -372
        .set    CWait, -378
        .set    InitBitMap, -390
        .set    AllocRaster, -492
        .set    FreeRaster, -498
        .set    FreeVPortCopLists, -540
        .set    FreeCprList, -564
        .set    GetColorMap, -570
        .set    FreeColorMap, -576
        .set    UCopperListInit, -594

        .set    gb_ActiView, 34

        .set    v_ViewPort, 0
        .set    v_LOFCprList, 4
        .set    vp_Next, 0
        .set    vp_ColorMap, 4
        .set    vp_UCopIns, 20
        .set    vp_DWidth, 24
        .set    vp_DHeight, 26
        .set    vp_DyOffset, 30
        .set    vp_Modes, 32
        .set    vp_RasInfo, 36
        .set    ri_BitMap, 4
        .set    ri_RxOffset, 8
        .set    bm_Planes, 8
        .set    rp_BitMap, 4

        .set    COLOR00, 0x180
        .set    CIAA_PRA, 0xBFE001
        .set    CIAB_GAMEPORT0, 6
        .set    RETURN_FAIL, 20

        .set    TOP_WIDTH, 352
        .set    TOP_LINES, 100
        .set    LOW_WIDTH, 640
        .set    LOW_LINES, 90
        .set    LOW_TOP, 104
        .set    LEAVE_FRAMES, 50

| The gradient, below the text and inside the frame, is 30 lines of the
| user copper list: red then blue, or green then yellow, alternating.
        .set    RED, 0x0F00
        .set    BLUE, 0x000F
        .set    GREEN, 0x00F0
        .set    YELLOW, 0x0FF0
        .set    GRADIENT_TOP, 56
        .set    GRADIENT_LINES, 30
| Instructions of the list's first block, a quarter of what it needs.
        .set    GRADIENT_INS, GRADIENT_LINES
        .set    UCopList_SIZEOF, 12
        .set    MEMF_PUBLIC_CLEAR, 0x10001

        .text
        .globl  _start

| A6 = GfxBase, A5 = the variables, D7 = the frame, D6 = the return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        lea     vars,%a5
        sf      leave-vars(%a5)
        tst.l   %d0
        beq.s   1f
        move.b  (%a0),%d1
        andi.b  #0xDF,%d1
        cmpi.b  #'L',%d1
        bne.s   1f
        st      leave-vars(%a5)
1:      moveq   #RETURN_FAIL,%d6
        movea.l 4.w,%a6
        lea     gfxname(%pc),%a1
        moveq   #33,%d0
        jsr     OpenLibrary(%a6)
        tst.l   %d0
        beq     no_graphics
        movea.l %d0,%a6
        move.l  gb_ActiView(%a6),oldview-vars(%a5)

        lea     view-vars(%a5),%a1
        jsr     InitView(%a6)
        lea     topvp-vars(%a5),%a0
        jsr     InitVPort(%a6)
        lea     lowvp-vars(%a5),%a0
        jsr     InitVPort(%a6)

        lea     topmap-vars(%a5),%a0
        moveq   #3,%d0
        move.l  #TOP_WIDTH,%d1
        moveq   #TOP_LINES,%d2
        bsr     make_bitmap
        beq     failed
        lea     lowmap-vars(%a5),%a0
        moveq   #2,%d0
        move.l  #LOW_WIDTH,%d1
        moveq   #LOW_LINES,%d2
        bsr     make_bitmap
        beq     failed

        lea     view-vars(%a5),%a0
        lea     topvp-vars(%a5),%a1
        lea     lowvp-vars(%a5),%a2
        move.l  %a1,v_ViewPort(%a0)
        move.l  %a2,vp_Next(%a1)
        move.w  #320,vp_DWidth(%a1)
        move.w  #TOP_LINES,vp_DHeight(%a1)
        move.w  #640,vp_DWidth(%a2)
        move.w  #LOW_LINES,vp_DHeight(%a2)
        move.w  #LOW_TOP,vp_DyOffset(%a2)
        move.w  #0x8000,vp_Modes(%a2)
        lea     topras-vars(%a5),%a0
        lea     topmap-vars(%a5),%a3
        move.l  %a3,ri_BitMap(%a0)
        move.l  %a0,vp_RasInfo(%a1)
        lea     lowras-vars(%a5),%a0
        lea     lowmap-vars(%a5),%a3
        move.l  %a3,ri_BitMap(%a0)
        move.l  %a0,vp_RasInfo(%a2)

        moveq   #8,%d0
        jsr     GetColorMap(%a6)
        move.l  %d0,topvp+vp_ColorMap-vars(%a5)
        beq     failed
        moveq   #4,%d0
        jsr     GetColorMap(%a6)
        move.l  %d0,lowvp+vp_ColorMap-vars(%a5)
        beq     failed
        lea     topvp-vars(%a5),%a0
        lea     topcolours(%pc),%a1
        moveq   #8,%d0
        jsr     LoadRGB4(%a6)
        lea     lowvp-vars(%a5),%a0
        lea     lowcolours(%pc),%a1
        moveq   #4,%d0
        jsr     LoadRGB4(%a6)

        bsr     build_gradient
        beq     failed
        bsr     draw

        moveq   #0,%d7
frame:
| The stripes repeat every 128 pixels, but the bitmap has 32 to spare: the
| scroll runs over those and back to the start.
        move.w  %d7,%d0
        andi.w  #31,%d0
        move.w  %d0,topras+ri_RxOffset-vars(%a5)
        lea     view-vars(%a5),%a0
        lea     topvp-vars(%a5),%a1
        jsr     MakeVPort(%a6)
        tst.l   %d0
        bne     failed
        lea     view-vars(%a5),%a0
        lea     lowvp-vars(%a5),%a1
        jsr     MakeVPort(%a6)
        tst.l   %d0
        bne     failed
        lea     view-vars(%a5),%a1
        jsr     MrgCop(%a6)
        tst.l   %d0
        bne     failed
        lea     view-vars(%a5),%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
| The lower background's blue goes up and down.
        move.l  %d7,%d3
        lsr.l   #2,%d3
        andi.l  #31,%d3
        cmpi.w  #16,%d3
        bcs.s   2f
        eori.w  #31,%d3
2:      lea     lowvp-vars(%a5),%a0
        moveq   #0,%d0
        moveq   #0,%d1
        moveq   #0,%d2
        jsr     SetRGB4(%a6)
        addq.l  #1,%d7
        tst.b   leave-vars(%a5)
        beq.s   3f
        cmpi.w  #LEAVE_FRAMES,%d7
        bcs.s   frame
        moveq   #0,%d6
        bra.s   close
3:      btst    #CIAB_GAMEPORT0,CIAA_PRA
        bne     frame
        moveq   #0,%d6

failed:
        movea.l oldview-vars(%a5),%a1
        jsr     LoadView(%a6)
        jsr     WaitTOF(%a6)
        lea     topvp-vars(%a5),%a0
        jsr     FreeVPortCopLists(%a6)
        lea     lowvp-vars(%a5),%a0
        jsr     FreeVPortCopLists(%a6)
        move.l  view+v_LOFCprList-vars(%a5),%d0
        beq.s   4f
        movea.l %d0,%a0
        jsr     FreeCprList(%a6)
4:      move.l  topvp+vp_ColorMap-vars(%a5),%d0
        beq.s   5f
        movea.l %d0,%a0
        jsr     FreeColorMap(%a6)
5:      move.l  lowvp+vp_ColorMap-vars(%a5),%d0
        beq.s   6f
        movea.l %d0,%a0
        jsr     FreeColorMap(%a6)
6:      lea     topmap-vars(%a5),%a2
        moveq   #3,%d2
        move.l  #TOP_WIDTH,%d3
        moveq   #TOP_LINES,%d4
        bsr     free_planes
        lea     lowmap-vars(%a5),%a2
        moveq   #2,%d2
        move.l  #LOW_WIDTH,%d3
        moveq   #LOW_LINES,%d4
        bsr     free_planes
close:
        movea.l %a6,%a1
        movea.l 4.w,%a6
        jsr     CloseLibrary(%a6)
no_graphics:
        move.l  %d6,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| The BitMap at A0 with D0 planes, D1 pixels wide and D2 lines high. Z set
| when a plane has no memory.
make_bitmap:
        movem.l %d2-%d5/%a2,-(%sp)
        movea.l %a0,%a2
        move.l  %d0,%d3
        move.l  %d1,%d4
        jsr     InitBitMap(%a6)
        lea     bm_Planes(%a2),%a2
        subq.w  #1,%d3
1:      move.l  %d4,%d0
        move.l  %d2,%d1
        jsr     AllocRaster(%a6)
        move.l  %d0,(%a2)+
        beq.s   2f
        dbra    %d3,1b
        moveq   #1,%d0
2:      movem.l (%sp)+,%d2-%d5/%a2
        rts

| Frees the D2 planes of the BitMap at A2, D3 pixels wide and D4 lines high.
free_planes:
        lea     bm_Planes(%a2),%a2
        subq.w  #1,%d2
1:      move.l  (%a2)+,%d0
        beq.s   2f
        movea.l %d0,%a0
        move.l  %d3,%d0
        move.l  %d4,%d1
        jsr     FreeRaster(%a6)
2:      dbra    %d2,1b
        rts

| The user copper list of the lower ViewPort: line by line in the gradient
| band, wait for the start of the line and set the left colour, wait for
| the middle and set the right colour. Every line alternates between the
| red and blue pair and the green and yellow pair, and a CEND wait ends it.
| FreeVPortCopLists frees the UCopList with the rest. Z is set when there is
| no memory.
build_gradient:
        move.l  %a6,-(%sp)
        movea.l 4.w,%a6
        moveq   #UCopList_SIZEOF,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     AllocMem(%a6)
        movea.l (%sp)+,%a6
        move.l  %d0,ucl-vars(%a5)
        beq     9f
        movea.l %d0,%a0
        moveq   #GRADIENT_INS,%d0
        jsr     UCopperListInit(%a6)
        tst.l   %d0
        beq.s   9f
        move.l  ucl-vars(%a5),lowvp+vp_UCopIns-vars(%a5)
        moveq   #GRADIENT_TOP,%d4
1:      moveq   #0,%d1
        bsr.s   gradient_wait
        move.w  #RED,%d1
        btst    #0,%d4
        beq.s   2f
        move.w  #GREEN,%d1
2:      bsr.s   gradient_colour
        move.w  #0x90,%d1
        bsr.s   gradient_wait
        move.w  #BLUE,%d1
        btst    #0,%d4
        beq.s   3f
        move.w  #YELLOW,%d1
3:      bsr.s   gradient_colour
        addq.w  #1,%d4
        cmpi.w  #GRADIENT_TOP+GRADIENT_LINES,%d4
        bne.s   1b
        move.w  #10000,%d4
        move.w  #255,%d1
        bsr.s   gradient_wait
        moveq   #1,%d0
9:      rts

| A wait for line D4 at the position D1.
gradient_wait:
        move.w  %d4,%d0
        movea.l ucl-vars(%a5),%a1
        jsr     CWait(%a6)
        bra.s   gradient_next

| A move of D1 to colour 0.
gradient_colour:
        move.w  #COLOR00,%d0
        movea.l ucl-vars(%a5),%a1
        jsr     CMove(%a6)
gradient_next:
        movea.l ucl-vars(%a5),%a1
        jmp     CBump(%a6)

| Stripes 16 pixels wide in the eight pens, and in the lower bitmap a frame
| around a line of text. The rasters may hold anything before.
draw:
        lea     rastport-vars(%a5),%a1
        jsr     InitRastPort(%a6)
        lea     topmap-vars(%a5),%a0
        move.l  %a0,rastport+rp_BitMap-vars(%a5)
        moveq   #0,%d4
1:      lea     rastport-vars(%a5),%a1
        move.w  %d4,%d0
        lsr.w   #4,%d0
        andi.l  #7,%d0
        jsr     SetAPen(%a6)
        lea     rastport-vars(%a5),%a1
        move.l  %d4,%d0
        moveq   #0,%d1
        moveq   #15,%d2
        add.l   %d4,%d2
        moveq   #TOP_LINES-1,%d3
        jsr     RectFill(%a6)
        addi.w  #16,%d4
        cmpi.w  #TOP_WIDTH,%d4
        bcs.s   1b

        lea     lowmap-vars(%a5),%a0
        move.l  %a0,rastport+rp_BitMap-vars(%a5)
        lea     boxes(%pc),%a2
        moveq   #2,%d5
2:      lea     rastport-vars(%a5),%a1
        moveq   #0,%d0
        move.w  (%a2)+,%d0
        jsr     SetAPen(%a6)
        lea     rastport-vars(%a5),%a1
        movem.w (%a2)+,%d0-%d3
        jsr     RectFill(%a6)
        dbra    %d5,2b
        lea     rastport-vars(%a5),%a1
        moveq   #1,%d0
        jsr     SetAPen(%a6)
        lea     rastport-vars(%a5),%a1
        move.w  #40,%d0
        moveq   #48,%d1
        jsr     Move(%a6)
        lea     rastport-vars(%a5),%a1
        lea     words(%pc),%a0
        moveq   #words_end-words,%d0
        jmp     Text(%a6)

gfxname:
        .asciz  "graphics.library"
words:
        .ascii  "A View made with graphics.library"
words_end:
        .even
| A pen and a box: everything, the frame, and what is inside the frame.
boxes:
        .word   0, 0, 0, LOW_WIDTH-1, LOW_LINES-1
        .word   3, 0, 0, LOW_WIDTH-1, LOW_LINES-1
        .word   0, 4, 4, LOW_WIDTH-5, LOW_LINES-5
topcolours:
        .word   0x000, 0xF00, 0x0F0, 0x00F, 0xFF0, 0x0FF, 0xF0F, 0xFFF
lowcolours:
        .word   0x000, 0xFFF, 0x888, 0xF80

        .bss
        .even
vars:
view:           .space  18
topvp:          .space  40
lowvp:          .space  40
topras:         .space  12
lowras:         .space  12
topmap:         .space  40
lowmap:         .space  40
rastport:       .space  100
oldview:        .space  4
leave:          .space  2
ucl:            .space  4
