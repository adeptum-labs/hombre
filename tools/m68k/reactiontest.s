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

| Opens a window.class window whose layout holds a group of buttons in a
| frame, a page group of two pages with labels and a row of buttons, and
| prints the gadget number of each button used and each new size. The
| button Next page shows the other page, and Quit, the close gadget and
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
        .set    SetGadgetAttrsA, -660

        .set    GetClass, -30           | the first function of a class library
        .set    RethinkLayout, -48
        .set    PAGE_GetClass, -60

        .set    h_Entry, 8

        .set    TAG_DONE, 0
        .set    TAG_USER, 0x80000000
        .set    WA_Left, TAG_USER + 100
        .set    WA_Top, TAG_USER + 101
        .set    WA_IDCMP, TAG_USER + 106
        .set    WA_Flags, TAG_USER + 107
        .set    WA_Title, TAG_USER + 110
        .set    WA_InnerWidth, TAG_USER + 118
        .set    WA_InnerHeight, TAG_USER + 119
        .set    IDCMP_NEWSIZE, 0x2
        .set    WFLG_USUAL, 0x100F      | the four system gadgets and ACTIVATE

        .set    GA_Text, TAG_USER + 0x30009
        .set    GA_ID, TAG_USER + 0x30010
        .set    GA_RelVerify, TAG_USER + 0x30016
        .set    GA_TabCycle, TAG_USER + 0x30024

        .set    REACTION, TAG_USER + 0x5000000
        .set    LABEL_Text, REACTION + 0x6001
        .set    LAYOUT_Orientation, REACTION + 0x7001
        .set    LAYOUT_BevelStyle, REACTION + 0x700F
        .set    LAYOUT_Label, REACTION + 0x7010
        .set    LAYOUT_AddChild, REACTION + 0x7014
        .set    LAYOUT_AddImage, REACTION + 0x7015
        .set    LAYOUT_DeferLayout, REACTION + 0x701A
        .set    LAYOUT_SpaceInner, REACTION + 0x7025
        .set    LAYOUT_SpaceOuter, REACTION + 0x7026
        .set    CHILD_WeightedHeight, REACTION + 0x7106
        .set    CHILD_Label, REACTION + 0x710C
        .set    PAGE_Add, REACTION + 0x7201
        .set    PAGE_Current, REACTION + 0x7203
        .set    WINDOW_SigMask, REACTION + 0x25002
        .set    WINDOW_Layout, REACTION + 0x25005
        .set    BVS_GROUP, 2
        .set    ORIENT_VERT, 1

        .set    WM_HANDLEINPUT, 0x570001
        .set    WM_OPEN, 0x570002
        .set    WM_CLOSE, 0x570003
        .set    WMHI_CLOSEWINDOW, 1
        .set    WMHI_GADGETUP, 2
        .set    WMHI_NEWSIZE, 5

        .set    ID_NEXT, 5
        .set    ID_QUIT, 6

        .set    SIGBREAKB_CTRL_C, 12
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| A5 = dos.library, A4 = intuition.library, A3 = the window object,
| D7 = its Window, D6 = the signals Wait is given, D2 = return code.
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
        movea.l layout_base,%a6
        jsr     PAGE_GetClass(%a6)
        move.l  %d0,page_class
        beq     fail

| The objects, each with the address of its class, its tags and the place
| its own address goes to. When one fails the program ends and leaves the
| ones made before it behind.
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
        move.l  %d0,%d7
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
        move.w  %d0,%d4
        clr.w   %d3
        swap    %d3                     | the kind, and in D4 the gadget
        cmpi.l  #WMHI_CLOSEWINDOW,%d3
        beq     quit
        cmpi.l  #WMHI_NEWSIZE,%d3
        beq.s   new_size
        cmpi.l  #WMHI_GADGETUP,%d3
        bne.s   next_input
        ext.l   %d4
        lea     fmt_button(%pc),%a0
        bsr     print_number
        cmpi.w  #ID_QUIT,%d4
        beq.s   quit
        cmpi.w  #ID_NEXT,%d4
        bne.s   next_input

        bchg    #0,current+3
        movea.l pages,%a0
        movea.l %d7,%a1
        suba.l  %a2,%a2
        move.l  %a3,-(%sp)
        lea     current_tags,%a3
        movea.l %a4,%a6
        jsr     SetGadgetAttrsA(%a6)
        movea.l (%sp)+,%a3
        movea.l pages,%a0
        movea.l %d7,%a1
        suba.l  %a2,%a2
        moveq   #1,%d0
        movea.l layout_base,%a6
        jsr     RethinkLayout(%a6)
        move.l  current,%d4
        lea     fmt_page(%pc),%a0
        bsr     print_number
        bra     next_input

new_size:
        lea     txt_size(%pc),%a0
        bsr     print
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
        move.l  %a3,%d0
        beq.s   close_all
        movea.l %a3,%a0
        movea.l %a4,%a6
        jsr     DisposeObject(%a6)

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
txt_ready:      .asciz  "reactiontest: ready\n"
txt_size:       .asciz  "reactiontest: new size\n"
txt_closed:     .asciz  "reactiontest: closed\n"
txt_failed:     .asciz  "reactiontest: failed\n"
fmt_button:     .asciz  "reactiontest: button %ld\n"
fmt_page:       .asciz  "reactiontest: page %ld\n"
        .even

        .data
        .even
| Name, base and class of each class library.
libraries:
        .long   name_window, 0
window_class:
        .long   0
        .long   name_layout
layout_base:
        .long   0
layout_class:
        .long   0
        .long   name_button, 0
button_class:
        .long   0
        .long   name_label, 0
label_class:
        .long   0
        .long   0
page_class:
        .long   0

objects:
        .long   button_class, tags_one, one
        .long   button_class, tags_two, two
        .long   layout_class, tags_group, group
        .long   button_class, tags_first, first
        .long   label_class, tags_name, name
        .long   layout_class, tags_page0, page0
        .long   label_class, tags_text, text
        .long   button_class, tags_other, other
        .long   layout_class, tags_page1, page1
        .long   page_class, tags_pages, pages
        .long   button_class, tags_next, next
        .long   button_class, tags_quit, quit_button
        .long   layout_class, tags_row, row
        .long   layout_class, tags_root, root
        .long   window_class, tags_window, window_object
        .long   0

| Each place an object goes to is the value of the tag that takes it.
tags_one:
        .long   GA_ID, 1, GA_Text, str_one, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_two:
        .long   GA_ID, 2, GA_Text, str_two, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_group:
        .long   LAYOUT_BevelStyle, BVS_GROUP, LAYOUT_Label, str_group
        .long   LAYOUT_SpaceOuter, 1, LAYOUT_AddChild
one:    .long   0, LAYOUT_AddChild
two:    .long   0, TAG_DONE
tags_first:
        .long   GA_ID, 3, GA_Text, str_first, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_name:
        .long   LABEL_Text, str_name, TAG_DONE
tags_page0:
        .long   LAYOUT_Orientation, ORIENT_VERT, LAYOUT_AddChild
first:  .long   0, CHILD_Label
name:   .long   0, TAG_DONE
tags_text:
        .long   LABEL_Text, str_text, TAG_DONE
tags_other:
        .long   GA_ID, 4, GA_Text, str_other, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_page1:
        .long   LAYOUT_Orientation, ORIENT_VERT, LAYOUT_AddImage
text:   .long   0, LAYOUT_AddChild
other:  .long   0, TAG_DONE
tags_pages:
        .long   PAGE_Add
page0:  .long   0, PAGE_Add
page1:  .long   0, TAG_DONE
tags_next:
        .long   GA_ID, ID_NEXT, GA_Text, str_next, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_quit:
        .long   GA_ID, ID_QUIT, GA_Text, str_quit, GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_row:
        .long   LAYOUT_AddChild
next:   .long   0, LAYOUT_AddChild
quit_button:
        .long   0, TAG_DONE
tags_root:
        .long   LAYOUT_Orientation, ORIENT_VERT, LAYOUT_DeferLayout, 1
        .long   LAYOUT_SpaceOuter, 1, LAYOUT_AddChild
group:  .long   0, LAYOUT_AddChild
pages:  .long   0, LAYOUT_AddChild
row:    .long   0, CHILD_WeightedHeight, 0, TAG_DONE
tags_window:
        .long   WA_Left, 150, WA_Top, 80, WA_InnerWidth, 300, WA_InnerHeight, 150
        .long   WA_Title, str_title, WA_Flags, WFLG_USUAL, WA_IDCMP, IDCMP_NEWSIZE
        .long   WINDOW_Layout
root:   .long   0, TAG_DONE

current_tags:
        .long   PAGE_Current
current:
        .long   0, TAG_DONE

msg_open:       .long   WM_OPEN
msg_close:      .long   WM_CLOSE
msg_input:      .long   WM_HANDLEINPUT, code
value:          .long   0
window_object:  .long   0
code:           .word   0

name_window:    .asciz  "window.class"
name_layout:    .asciz  "gadgets/layout.gadget"
name_button:    .asciz  "gadgets/button.gadget"
name_label:     .asciz  "images/label.image"
str_title:      .asciz  "Reaction test"
str_group:      .asciz  "Group"
str_one:        .asciz  "_One"
str_two:        .asciz  "_Two"
str_name:       .asciz  "Name"
str_first:      .asciz  "_First page"
str_text:       .asciz  "Text on the\nsecond page"
str_other:      .asciz  "_Second page"
str_next:       .asciz  "_Next page"
str_quit:       .asciz  "_Quit"
