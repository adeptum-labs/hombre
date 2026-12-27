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

| Opens a window.class window with a speedbar.gadget, a listbrowser.gadget of
| 200 rows with a sorted column of names and one of numbers, and a
| scroller.gadget. SYS:Pics/Tile.png, when there is one and datatypes.library
| can read it, is a bitmap.image on the bar's first button and in the list. What
| is used is printed: a button of the bar, a row with the event the list
| tells of, and the scroller's place. The bar's Quit, the close gadget and
| Ctrl+C end the program.
|
| Returns 0, or 20 when a library, an object or the window fails.

        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    RawDoFmt, -522
        .set    Wait, -318

        .set    Write, -48
        .set    Output, -60

        .set    NewObjectA, -636
        .set    DisposeObject, -642
        .set    GetAttr, -654
        .set    LockPubScreen, -510
        .set    UnlockPubScreen, -516

        .set    GetClass, -30           | the first function of a class library
        .set    AllocListBrowserNodeA, -36
        .set    FreeListBrowserList, -90
        .set    AllocLBColumnInfoA, -96
        .set    FreeLBColumnInfo, -114
        .set    AllocSpeedButtonNodeA, -36
        .set    FreeSpeedButtonNode, -42

        .set    h_Entry, 8

        .set    TAG_DONE, 0
        .set    TAG_USER, 0x80000000
        .set    WA_Left, TAG_USER + 100
        .set    WA_Top, TAG_USER + 101
        .set    WA_Flags, TAG_USER + 107
        .set    WA_Title, TAG_USER + 110
        .set    WA_InnerWidth, TAG_USER + 118
        .set    WA_InnerHeight, TAG_USER + 119
        .set    WFLG_USUAL, 0x100F      | the four system gadgets and ACTIVATE

        .set    GA_ID, TAG_USER + 0x30010
        .set    GA_RelVerify, TAG_USER + 0x30016
        .set    GA_TabCycle, TAG_USER + 0x30024

        .set    REACTION, TAG_USER + 0x5000000
        .set    LISTBROWSER_Labels, REACTION + 0x3003
        .set    LISTBROWSER_ColumnInfo, REACTION + 0x3008
        .set    LISTBROWSER_ColumnTitles, REACTION + 0x3011
        .set    LISTBROWSER_RelEvent, REACTION + 0x3025
        .set    LISTBROWSER_SortColumn, REACTION + 0x303D
        .set    LISTBROWSER_Striping, REACTION + 0x303E
        .set    LBNA_Column, REACTION + 0x3504
        .set    LBNCA_Text, REACTION + 0x3505
        .set    LBNCA_Integer, REACTION + 0x3506
        .set    LBNCA_Image, REACTION + 0x3509
        .set    LBNCA_HorizJustify, REACTION + 0x350B
        .set    LBNCA_CopyText, REACTION + 0x350F
        .set    LBNCA_CopyInteger, REACTION + 0x351A
        .set    LBCIA_Column, REACTION + 0x3533
        .set    LBCIA_Title, REACTION + 0x3534
        .set    LBCIA_Weight, REACTION + 0x3535
        .set    LBCIA_AutoSort, REACTION + 0x353A
        .set    LBCIA_DraggableSeparator, REACTION + 0x353E
        .set    LBCIA_SortArrow, REACTION + 0x3540
        .set    SCROLLER_Top, REACTION + 0x5001
        .set    SCROLLER_Visible, REACTION + 0x5002
        .set    SCROLLER_Total, REACTION + 0x5003
        .set    SCROLLER_Orientation, REACTION + 0x5004
        .set    LAYOUT_Orientation, REACTION + 0x7001
        .set    LAYOUT_AddChild, REACTION + 0x7014
        .set    LAYOUT_SpaceInner, REACTION + 0x7025
        .set    LAYOUT_SpaceOuter, REACTION + 0x7026
        .set    CHILD_WeightedHeight, REACTION + 0x7106
        .set    SPEEDBAR_Buttons, REACTION + 0x13001
        .set    BITMAP_SourceFile, REACTION + 0x19001
        .set    BITMAP_Screen, REACTION + 0x19002
        .set    BITMAP_Masking, REACTION + 0x19004
        .set    IA_Width, TAG_USER + 0x20003
        .set    WINDOW_SigMask, REACTION + 0x25002
        .set    WINDOW_Layout, REACTION + 0x25005
        .set    SBNA_Image, TAG_USER + 0x10009
        .set    SBNA_Text, TAG_USER + 0x10010
        .set    SORIENT_HORIZ, 2
        .set    ORIENT_VERT, 1

        .set    WM_HANDLEINPUT, 0x570001
        .set    WM_OPEN, 0x570002
        .set    WM_CLOSE, 0x570003
        .set    WMHI_CLOSEWINDOW, 1
        .set    WMHI_GADGETUP, 2

        .set    ID_LIST, 1
        .set    ID_SCROLLER, 2
        .set    BUTTON_QUIT, 3
        .set    ROWS, 200

        .set    SIGBREAKB_CTRL_C, 12
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = the window object,
| D6 = the signals Wait is given, D2 = return code.
_start:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        moveq   #RETURN_FAIL,%d2
        suba.l  %a3,%a3
        suba.l  %a4,%a4
        movea.l 4.w,%a6
        lea     dosname(%pc),%a1
        moveq   #0,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a5
        tst.l   %d0
        beq     done
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     close_all

| The class of each library goes into its place in the table of classes.
        lea     libraries,%a2
open_class:
        move.l  (%a2),%d0
        beq.s   classes_open
        movea.l %d0,%a1
        moveq   #44,%d0
        movea.l 4.w,%a6
        jsr     OpenLibrary(%a6)
        move.l  %d0,4(%a2)
        beq     fail
        movea.l %d0,%a6
        jsr     GetClass(%a6)
        move.l  %d0,8(%a2)
        beq     fail
        lea     12(%a2),%a2
        bra.s   open_class
classes_open:

| The picture, which may be missing.
        suba.l  %a0,%a0
        movea.l %a4,%a6
        jsr     LockPubScreen(%a6)
        move.l  %d0,picture_screen
        beq     fail
        movea.l bitmap_class,%a0
        suba.l  %a1,%a1
        lea     tags_picture,%a2
        jsr     NewObjectA(%a6)
        move.l  %d0,%d4
        move.l  %d0,picture
        move.l  %d0,row_picture
        beq.s   1f
        movea.l %d0,%a0
        move.l  #IA_Width,%d0
        lea     value,%a1
        jsr     GetAttr(%a6)
        move.l  value,%d4
1:      lea     fmt_picture(%pc),%a0
        bsr     print_number

| The bar's nodes.
        lea     bar_list,%a0
        bsr     new_list
        lea     bar_tags,%a2
        moveq   #1,%d3
2:      move.l  (%a2)+,%d0
        beq.s   3f
        movea.l %d0,%a0
        move.w  %d3,%d0
        movea.l speedbar_base,%a6
        jsr     AllocSpeedButtonNodeA(%a6)
        tst.l   %d0
        beq     fail
        lea     bar_list,%a0
        bsr     add_tail
        addq.l  #1,%d3
        bra.s   2b
3:

| The rows, named from the last one down, so that sorting has work to do.
        lea     row_list,%a0
        bsr     new_list
        move.l  #ROWS-1,%d3
4:      move.l  %d3,row_number
        lea     fmt_row(%pc),%a0
        lea     row_number,%a1
        lea     row_text,%a3
        lea     putch(%pc),%a2
        movea.l 4.w,%a6
        jsr     RawDoFmt(%a6)
        suba.l  %a3,%a3
        moveq   #2,%d0
        lea     row_tags,%a0
        btst    #0,%d3
        beq.s   5f
        lea     odd_tags,%a0
5:      movea.l listbrowser_base,%a6
        jsr     AllocListBrowserNodeA(%a6)
        tst.l   %d0
        beq     fail
        lea     row_list,%a0
        bsr     add_tail
        dbra    %d3,4b

        moveq   #2,%d0
        lea     column_tags,%a0
        movea.l listbrowser_base,%a6
        jsr     AllocLBColumnInfoA(%a6)
        move.l  %d0,columns
        beq     fail

| The objects, each with the address of its class, its tags and the place
| its own address goes to.
        lea     objects,%a3
make_object:
        move.l  (%a3),%d0
        beq.s   objects_made
        movea.l %d0,%a0
        movea.l (%a0),%a0
        suba.l  %a1,%a1
        movea.l 4(%a3),%a2
        movea.l %a4,%a6
        jsr     NewObjectA(%a6)
        movea.l 8(%a3),%a0
        move.l  %d0,(%a0)
        beq     no_object
        lea     12(%a3),%a3
        bra.s   make_object
objects_made:
        movea.l window_object,%a3

        lea     msg_open,%a1
        bsr     do_method
        tst.l   %d0
        beq     fail
        lea     value,%a1
        movea.l %a3,%a0
        move.l  #WINDOW_SigMask,%d0
        movea.l %a4,%a6
        jsr     GetAttr(%a6)
        move.l  value,%d6
        bset    #SIGBREAKB_CTRL_C,%d6
        lea     txt_ready(%pc),%a0
        bsr     print

wait_input:
        move.l  %d6,%d0
        movea.l 4.w,%a6
        jsr     Wait(%a6)
        btst    #SIGBREAKB_CTRL_C,%d0
        bne     quit
next_input:
        lea     msg_input,%a1
        bsr     do_method
        tst.l   %d0
        beq.s   wait_input
        move.l  %d0,%d3
        move.w  %d0,%d5
        clr.w   %d3
        swap    %d3                     | the kind, and in D5 the gadget
        cmpi.l  #WMHI_CLOSEWINDOW,%d3
        beq.s   quit
        cmpi.l  #WMHI_GADGETUP,%d3
        bne.s   next_input
        moveq   #0,%d4
        move.w  code,%d4
        cmpi.w  #ID_LIST,%d5
        beq.s   list_used
        lea     fmt_scroller(%pc),%a0
        cmpi.w  #ID_SCROLLER,%d5
        beq.s   1f
        lea     fmt_button(%pc),%a0
1:      bsr     print_number
        cmpi.w  #ID_SCROLLER,%d5
        beq.s   next_input
        cmpi.w  #BUTTON_QUIT,%d4
        bne.s   next_input
        bra.s   quit

list_used:
        lea     fmt_list(%pc),%a0
        bsr     print_number
        lea     value,%a1
        movea.l list_object,%a0
        move.l  #LISTBROWSER_RelEvent,%d0
        movea.l %a4,%a6
        jsr     GetAttr(%a6)
        move.l  value,%d4
        lea     fmt_event(%pc),%a0
        bsr     print_number
        bra     next_input

quit:
        moveq   #0,%d2
        lea     msg_close,%a1
        bsr     do_method
        lea     txt_closed(%pc),%a0
        bsr     print
        bra.s   dispose

no_object:
        suba.l  %a3,%a3
fail:
        lea     txt_failed(%pc),%a0
        bsr     print
dispose:
        movea.l %a4,%a6
        move.l  %a3,%d0
        beq.s   1f
        movea.l %a3,%a0
        jsr     DisposeObject(%a6)
| The nodes and the picture are the program's, once nothing shows them.
1:      movea.l listbrowser_base,%a6
        move.l  %a6,%d0
        beq.s   close_all
        lea     row_list,%a0
        tst.l   (%a0)
        beq.s   2f
        jsr     FreeListBrowserList(%a6)
2:      movea.l columns,%a0
        jsr     FreeLBColumnInfo(%a6)
        movea.l speedbar_base,%a6
        move.l  %a6,%d0
        beq.s   close_all
        move.l  bar_list,%d3
3:      tst.l   %d3
        beq.s   4f
        movea.l %d3,%a0
        move.l  (%a0),%d3
        beq.s   4f
        jsr     FreeSpeedButtonNode(%a6)
        bra.s   3b
4:      movea.l %a4,%a6
        move.l  picture,%d0
        beq.s   5f
        movea.l %d0,%a0
        jsr     DisposeObject(%a6)
5:      move.l  picture_screen,%d0
        beq.s   close_all
        movea.l %d0,%a1
        suba.l  %a0,%a0
        jsr     UnlockPubScreen(%a6)

close_all:
        movea.l 4.w,%a6
        lea     libraries,%a2
1:      tst.l   (%a2)
        beq.s   2f
        move.l  4(%a2),%d0
        beq.s   2f
        movea.l %d0,%a1
        jsr     CloseLibrary(%a6)
        lea     12(%a2),%a2
        bra.s   1b
2:      move.l  %a4,%d0
        beq.s   3f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
3:      movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| Makes the list at A0 an empty one.
new_list:
        lea     4(%a0),%a1
        move.l  %a1,(%a0)
        clr.l   (%a1)
        move.l  %a0,8(%a0)
        rts

| Puts the node D0 at the end of the list A0.
add_tail:
        movea.l %d0,%a1
        lea     4(%a0),%a0              | lh_Tail
        move.l  4(%a0),%d0              | the last node
        move.l  %a1,4(%a0)
        move.l  %a0,(%a1)
        move.l  %d0,4(%a1)
        movea.l %d0,%a0
        move.l  %a1,(%a0)
        rts

| Sends the message at A1 to the window object A3 through the hook its
| class starts with.
do_method:
        movem.l %a2/%a6,-(%sp)
        movea.l %a3,%a2
        movea.l -4(%a2),%a0
        movea.l h_Entry(%a0),%a6
        jsr     (%a6)
        movem.l (%sp)+,%a2/%a6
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

| Formats A0 with the long D4 and prints it.
print_number:
        movem.l %a2-%a3/%a6,-(%sp)
        lea     -64(%sp),%sp
        move.l  %d4,-(%sp)
        movea.l %sp,%a1
        lea     putch(%pc),%a2
        lea     4(%sp),%a3
        movea.l 4.w,%a6
        jsr     RawDoFmt(%a6)
        addq.l  #4,%sp
        movea.l %sp,%a0
        bsr.s   print
        lea     64(%sp),%sp
        movem.l (%sp)+,%a2-%a3/%a6
        rts

putch:
        move.b  %d0,(%a3)+
        rts

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
txt_ready:      .asciz  "listtest: ready\n"
txt_closed:     .asciz  "listtest: closed\n"
txt_failed:     .asciz  "listtest: failed\n"
fmt_picture:    .asciz  "listtest: picture %ld wide\n"
fmt_button:     .asciz  "listtest: button %ld\n"
fmt_scroller:   .asciz  "listtest: scroller at %ld\n"
fmt_list:       .asciz  "listtest: row %ld\n"
fmt_event:      .asciz  "listtest: event %ld\n"
fmt_row:        .asciz  "Row %03ld"
        .even

        .data
        .even
| Name, base and class of each class library.
libraries:
        .long   name_window, 0
window_class:
        .long   0
        .long   name_layout, 0
layout_class:
        .long   0
        .long   name_listbrowser
listbrowser_base:
        .long   0
listbrowser_class:
        .long   0
        .long   name_speedbar
speedbar_base:
        .long   0
speedbar_class:
        .long   0
        .long   name_scroller, 0
scroller_class:
        .long   0
        .long   name_bitmap, 0
bitmap_class:
        .long   0
        .long   0

objects:
        .long   speedbar_class, tags_bar, bar
        .long   listbrowser_class, tags_list, list_object
        .long   scroller_class, tags_scroller, scroller
        .long   layout_class, tags_root, root
        .long   window_class, tags_window, window_object
        .long   0

tags_picture:
        .long   BITMAP_SourceFile, str_picture, BITMAP_Masking, 1, BITMAP_Screen
picture_screen:
        .long   0, TAG_DONE

bar_tags:
        .long   bar_first, bar_second, bar_quit, 0
bar_first:
        .long   SBNA_Text, str_icon, SBNA_Image
picture:
        .long   0, TAG_DONE
bar_second:
        .long   SBNA_Text, str_text, TAG_DONE
bar_quit:
        .long   SBNA_Text, str_quit, TAG_DONE

row_tags:
        .long   LBNCA_CopyText, 1, LBNCA_Text, row_text, LBNA_Column, 1
        .long   LBNCA_CopyInteger, 1, LBNCA_Integer, row_number, LBNCA_HorizJustify, 2
        .long   TAG_DONE
odd_tags:
        .long   LBNCA_CopyText, 1, LBNCA_Text, row_text, LBNA_Column, 1
        .long   LBNCA_Image
row_picture:
        .long   0, TAG_DONE
column_tags:
        .long   LBCIA_Column, 0, LBCIA_Title, str_name, LBCIA_Weight, 60
        .long   LBCIA_AutoSort, 1, LBCIA_SortArrow, 1, LBCIA_DraggableSeparator, 1
        .long   LBCIA_Column, 1, LBCIA_Title, str_number, LBCIA_Weight, 40, TAG_DONE

tags_bar:
        .long   GA_ID, 3, GA_RelVerify, 1, SPEEDBAR_Buttons, bar_list, TAG_DONE
tags_list:
        .long   GA_ID, ID_LIST, GA_RelVerify, 1, GA_TabCycle, 1
        .long   LISTBROWSER_Labels, row_list, LISTBROWSER_ColumnTitles, 1
        .long   LISTBROWSER_SortColumn, 0, LISTBROWSER_Striping, 1
        .long   LISTBROWSER_ColumnInfo
columns:
        .long   0, TAG_DONE
tags_scroller:
        .long   GA_ID, ID_SCROLLER, GA_RelVerify, 1, SCROLLER_Orientation, SORIENT_HORIZ
        .long   SCROLLER_Total, 100, SCROLLER_Visible, 20, SCROLLER_Top, 40, TAG_DONE
| Each place an object goes to is the value of the tag that takes it.
tags_root:
        .long   LAYOUT_Orientation, ORIENT_VERT
        .long   LAYOUT_SpaceOuter, 1, LAYOUT_SpaceInner, 1, LAYOUT_AddChild
bar:    .long   0, CHILD_WeightedHeight, 0, LAYOUT_AddChild
list_object:
        .long   0, LAYOUT_AddChild
scroller:
        .long   0, CHILD_WeightedHeight, 0, TAG_DONE
tags_window:
        .long   WA_Left, 150, WA_Top, 80, WA_InnerWidth, 300, WA_InnerHeight, 220
        .long   WA_Title, str_title, WA_Flags, WFLG_USUAL
        .long   WINDOW_Layout
root:   .long   0, TAG_DONE

msg_open:       .long   WM_OPEN
msg_close:      .long   WM_CLOSE
msg_input:      .long   WM_HANDLEINPUT, code
value:          .long   0
window_object:  .long   0
row_list:       .long   0, 0, 0, 0
bar_list:       .long   0, 0, 0, 0
row_number:     .long   0
row_text:       .space  16
code:           .word   0

name_window:    .asciz  "window.class"
name_layout:    .asciz  "gadgets/layout.gadget"
name_listbrowser: .asciz "gadgets/listbrowser.gadget"
name_speedbar:  .asciz  "gadgets/speedbar.gadget"
name_scroller:  .asciz  "gadgets/scroller.gadget"
name_bitmap:    .asciz  "images/bitmap.image"
str_picture:    .asciz  "SYS:Pics/Tile.png"
str_title:      .asciz  "List test"
str_name:       .asciz  "Name"
str_number:     .asciz  "Number"
str_icon:       .asciz  "Icon"
str_text:       .asciz  "Text"
str_quit:       .asciz  "Quit"
