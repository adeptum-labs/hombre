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

| Opens a window.class window with two strings, an integer, a checkbox,
| radio buttons, a chooser, a drop-down list, a gauge and a button Quit.
| Each gadget used is printed with its number and code, a string with its
| text too, and the gauge shows the integer. Quit, the close gadget and
| Ctrl+C end the program.
|
| Before the window opens the text Clipped is written to unit 0 of
| clipboard.device, and at the end the text of the clip there is printed.
| Without the device both are left out.
|
| Returns 0, or 20 when a library, an object or the window fails.

        .set    CloseLibrary, -414
        .set    OpenDevice, -444
        .set    CloseDevice, -450
        .set    DoIO, -456
        .set    OpenLibrary, -552
        .set    CreateIORequest, -654
        .set    DeleteIORequest, -660
        .set    CreateMsgPort, -666
        .set    DeleteMsgPort, -672
        .set    RawDoFmt, -522
        .set    Wait, -318

        .set    Write, -48
        .set    Output, -60

        .set    NewObjectA, -636
        .set    DisposeObject, -642
        .set    GetAttr, -654
        .set    SetGadgetAttrsA, -660

        .set    GetClass, -30           | the first function of a class library

        .set    h_Entry, 8

        .set    io_Command, 28
        .set    io_Actual, 32
        .set    io_Length, 36
        .set    io_Data, 40
        .set    io_Offset, 44
        .set    io_ClipID, 48
        .set    IOClipReq_SIZEOF, 52
        .set    CMD_READ, 2
        .set    CMD_WRITE, 3
        .set    CMD_UPDATE, 4
        .set    CLIP_HEAD, 20           | the bytes before the text of a clip

        .set    TAG_DONE, 0
        .set    TAG_USER, 0x80000000
        .set    WA_Left, TAG_USER + 100
        .set    WA_Top, TAG_USER + 101
        .set    WA_Flags, TAG_USER + 107
        .set    WA_Title, TAG_USER + 110
        .set    WA_InnerWidth, TAG_USER + 118
        .set    WFLG_USUAL, 0x100F      | the four system gadgets and ACTIVATE

        .set    GA_Text, TAG_USER + 0x30009
        .set    GA_ID, TAG_USER + 0x30010
        .set    GA_RelVerify, TAG_USER + 0x30016
        .set    GA_TabCycle, TAG_USER + 0x30024
        .set    STRINGA_MaxChars, TAG_USER + 0x32001
        .set    STRINGA_TextVal, TAG_USER + 0x32012

        .set    REACTION, TAG_USER + 0x5000000
        .set    CHOOSER_PopUp, REACTION + 0x1001
        .set    CHOOSER_DropDown, REACTION + 0x1002
        .set    CHOOSER_Title, REACTION + 0x1003
        .set    CHOOSER_LabelArray, REACTION + 0x100C
        .set    INTEGER_Number, REACTION + 0x2001
        .set    INTEGER_Minimum, REACTION + 0x2003
        .set    INTEGER_Maximum, REACTION + 0x2004
        .set    INTEGER_Arrows, REACTION + 0x2005
        .set    LABEL_Text, REACTION + 0x6001
        .set    LAYOUT_Orientation, REACTION + 0x7001
        .set    LAYOUT_AddChild, REACTION + 0x7014
        .set    LAYOUT_DeferLayout, REACTION + 0x701A
        .set    LAYOUT_SpaceOuter, REACTION + 0x7026
        .set    CHILD_WeightedHeight, REACTION + 0x7106
        .set    CHILD_Label, REACTION + 0x710C
        .set    FUELGAUGE_Level, REACTION + 0x12003
        .set    RADIOBUTTON_LabelArray, REACTION + 0x14006
        .set    WINDOW_SigMask, REACTION + 0x25002
        .set    WINDOW_Layout, REACTION + 0x25005
        .set    ORIENT_VERT, 1

        .set    WM_HANDLEINPUT, 0x570001
        .set    WM_OPEN, 0x570002
        .set    WM_CLOSE, 0x570003
        .set    WMHI_CLOSEWINDOW, 1
        .set    WMHI_GADGETUP, 2

        .set    ID_NAME, 1
        .set    ID_SECOND, 2
        .set    ID_LEVEL, 3
        .set    ID_QUIT, 8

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
        bsr     open_clipboard
        bsr     write_clip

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
        movea.l window_object_place,%a3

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
        moveq   #0,%d4
        move.w  %d0,%d4
        clr.w   %d3
        swap    %d3                     | the kind, and in D4 the gadget
        cmpi.l  #WMHI_CLOSEWINDOW,%d3
        beq     quit
        cmpi.l  #WMHI_GADGETUP,%d3
        bne.s   next_input
        moveq   #0,%d5
        move.w  code,%d5
        lea     fmt_gadget(%pc),%a0
        bsr     print_numbers
        cmpi.w  #ID_QUIT,%d4
        beq.s   quit
        cmpi.w  #ID_LEVEL,%d4
        beq.s   new_level
        movea.l name_place,%a0
        cmpi.w  #ID_NAME,%d4
        beq.s   show_text
        movea.l second_place,%a0
        cmpi.w  #ID_SECOND,%d4
        bne.s   next_input

show_text:
        lea     value,%a1
        move.l  #STRINGA_TextVal,%d0
        movea.l %a4,%a6
        jsr     GetAttr(%a6)
        lea     txt_text(%pc),%a0
        bsr     print
        movea.l value,%a0
        bsr     print
        lea     txt_newline(%pc),%a0
        bsr     print
        bra     next_input

new_level:
        move.l  %d5,level
        movea.l gauge_place,%a0
        movea.l %d7,%a1
        suba.l  %a2,%a2
        move.l  %a3,-(%sp)
        lea     level_tags,%a3
        movea.l %a4,%a6
        jsr     SetGadgetAttrsA(%a6)
        movea.l (%sp)+,%a3
        bra     next_input

quit:
        moveq   #0,%d2
        lea     msg_close,%a1
        bsr     do_method
        lea     txt_closed(%pc),%a0
        bsr     print
        bsr     read_clip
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
        bsr     close_clipboard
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

| Formats A0 with the longs D4 and D5 and prints it.
print_numbers:
        movem.l %a2-%a3/%a6,-(%sp)
        lea     -64(%sp),%sp
        movem.l %d4-%d5,-(%sp)
        movea.l %sp,%a1
        lea     putch(%pc),%a2
        lea     8(%sp),%a3
        movea.l 4.w,%a6
        jsr     RawDoFmt(%a6)
        addq.l  #8,%sp
        movea.l %sp,%a0
        bsr.s   print
        lea     64(%sp),%sp
        movem.l (%sp)+,%a2-%a3/%a6
        rts

putch:
        move.b  %d0,(%a3)+
        rts

| Opens unit 0 of clipboard.device, and leaves clipboard 0 without it.
open_clipboard:
        move.l  %a6,-(%sp)
        movea.l 4.w,%a6
        jsr     CreateMsgPort(%a6)
        move.l  %d0,clip_port
        beq.s   1f
        movea.l %d0,%a0
        moveq   #IOClipReq_SIZEOF,%d0
        jsr     CreateIORequest(%a6)
        move.l  %d0,clip_request
        beq.s   1f
        movea.l %d0,%a1
        lea     clipname(%pc),%a0
        moveq   #0,%d0
        moveq   #0,%d1
        jsr     OpenDevice(%a6)
        tst.l   %d0
        seq     clipboard
1:      movea.l (%sp)+,%a6
        rts

| Command D0 for the D1 bytes at A0, which gives what was done in D0.
clip_io:
        move.l  %a6,-(%sp)
        movea.l clip_request,%a1
        move.w  %d0,io_Command(%a1)
        move.l  %a0,io_Data(%a1)
        move.l  %d1,io_Length(%a1)
        movea.l 4.w,%a6
        jsr     DoIO(%a6)
        movea.l clip_request,%a1
        move.l  io_Actual(%a1),%d0
        movea.l (%sp)+,%a6
        rts

write_clip:
        tst.b   clipboard
        beq.s   1f
        moveq   #CMD_WRITE,%d0
        lea     clip(%pc),%a0
        moveq   #clip_end-clip,%d1
        bsr.s   clip_io
        moveq   #CMD_UPDATE,%d0
        suba.l  %a0,%a0
        moveq   #0,%d1
        bsr.s   clip_io
        lea     txt_written(%pc),%a0
        bsr     print
1:      rts

| Prints the text of a clip of one CHRS chunk, up to 63 characters.
read_clip:
        tst.b   clipboard
        beq     1f
        movea.l clip_request,%a1
        clr.l   io_Offset(%a1)
        clr.l   io_ClipID(%a1)
        moveq   #CMD_READ,%d0
        lea     clip_room,%a0
        moveq   #CLIP_HEAD+63,%d1
        bsr     clip_io
        lea     clip_room,%a0
        clr.b   (%a0,%d0.l)
        moveq   #CMD_READ,%d0           | past the end, which ends reading
        suba.l  %a0,%a0
        move.l  #0x7FFFFFFF,%d1
        bsr     clip_io
        moveq   #CMD_READ,%d0
        lea     value,%a0
        moveq   #1,%d1
        bsr     clip_io
        lea     txt_clip(%pc),%a0
        bsr     print
        lea     clip_room+CLIP_HEAD,%a0
        bsr     print
        lea     txt_newline(%pc),%a0
        bsr     print
1:      rts

close_clipboard:
        move.l  %a6,-(%sp)
        movea.l 4.w,%a6
        tst.b   clipboard
        beq.s   1f
        movea.l clip_request,%a1
        jsr     CloseDevice(%a6)
1:      movea.l clip_request,%a0
        jsr     DeleteIORequest(%a6)
        movea.l clip_port,%a0
        jsr     DeleteMsgPort(%a6)
        movea.l (%sp)+,%a6
        rts

clip:   .ascii  "FORM"
        .long   clip_end-clip-8
        .ascii  "FTXTCHRS"
        .long   7
        .asciz  "Clipped"
clip_end:

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
clipname:       .asciz  "clipboard.device"
txt_ready:      .asciz  "formtest: ready\n"
txt_closed:     .asciz  "formtest: closed\n"
txt_failed:     .asciz  "formtest: failed\n"
txt_written:    .asciz  "formtest: clip written\n"
txt_text:       .asciz  "formtest: text "
txt_clip:       .asciz  "formtest: clip "
txt_newline:    .asciz  "\n"
fmt_gadget:     .asciz  "formtest: gadget %ld code %ld\n"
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
        .long   name_button, 0
button_class:
        .long   0
        .long   name_label, 0
label_class:
        .long   0
        .long   name_string, 0
string_class:
        .long   0
        .long   name_integer, 0
integer_class:
        .long   0
        .long   name_checkbox, 0
checkbox_class:
        .long   0
        .long   name_radio, 0
radio_class:
        .long   0
        .long   name_chooser, 0
chooser_class:
        .long   0
        .long   name_gauge, 0
gauge_class:
        .long   0
        .long   0

objects:
        .long   label_class, tags_name_label, name_label_place
        .long   label_class, tags_second_label, second_label_place
        .long   label_class, tags_level_label, level_label_place
        .long   label_class, tags_mode_label, mode_label_place
        .long   label_class, tags_done_label, done_label_place
        .long   string_class, tags_name, name_place
        .long   string_class, tags_second, second_place
        .long   integer_class, tags_number, number_place
        .long   checkbox_class, tags_tick, tick_place
        .long   radio_class, tags_marks, marks_place
        .long   chooser_class, tags_mode, mode_place
        .long   chooser_class, tags_action, action_place
        .long   gauge_class, tags_gauge, gauge_place
        .long   button_class, tags_quit, quit_button_place
        .long   layout_class, tags_row, row_place
        .long   layout_class, tags_root, root_place
        .long   window_class, tags_window, window_object_place
        .long   0

tags_name_label:
        .long   LABEL_Text, str_name_label, TAG_DONE
tags_second_label:
        .long   LABEL_Text, str_second_label, TAG_DONE
tags_level_label:
        .long   LABEL_Text, str_level_label, TAG_DONE
tags_mode_label:
        .long   LABEL_Text, str_mode_label, TAG_DONE
tags_done_label:
        .long   LABEL_Text, str_done_label, TAG_DONE
tags_name:
        .long   GA_ID, ID_NAME, STRINGA_MaxChars, 64
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_second:
        .long   GA_ID, ID_SECOND, STRINGA_MaxChars, 64
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_number:
        .long   GA_ID, ID_LEVEL, INTEGER_Number, 40, INTEGER_Arrows, 1
        .long   INTEGER_Minimum, 0, INTEGER_Maximum, 100
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_tick:
        .long   GA_ID, 4, GA_Text, str_tick
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_marks:
        .long   GA_ID, 5, RADIOBUTTON_LabelArray, sizes
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_mode:
        .long   GA_ID, 6, CHOOSER_PopUp, 1, CHOOSER_LabelArray, modes
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_action:
        .long   GA_ID, 7, CHOOSER_DropDown, 1, CHOOSER_LabelArray, actions
        .long   CHOOSER_Title, str_action
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
tags_gauge:
        .long   FUELGAUGE_Level, 40, TAG_DONE
tags_quit:
        .long   GA_ID, ID_QUIT, GA_Text, str_quit
        .long   GA_RelVerify, 1, GA_TabCycle, 1, TAG_DONE
| Each place an object goes to is the value of the tag that takes it.
tags_row:
        .long   LAYOUT_AddChild
tick_place:
        .long   0
        .long   LAYOUT_AddChild
marks_place:
        .long   0
        .long   LAYOUT_AddChild
action_place:
        .long   0
        .long   TAG_DONE
tags_root:
        .long   LAYOUT_Orientation, ORIENT_VERT, LAYOUT_DeferLayout, 1
        .long   LAYOUT_SpaceOuter, 1
        .long   LAYOUT_AddChild
name_place:
        .long   0, CHILD_Label
name_label_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   LAYOUT_AddChild
second_place:
        .long   0, CHILD_Label
second_label_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   LAYOUT_AddChild
number_place:
        .long   0, CHILD_Label
level_label_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   LAYOUT_AddChild
row_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   LAYOUT_AddChild
mode_place:
        .long   0, CHILD_Label
mode_label_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   LAYOUT_AddChild
gauge_place:
        .long   0, CHILD_Label
done_label_place:
        .long   0
        .long   LAYOUT_AddChild
quit_button_place:
        .long   0, CHILD_WeightedHeight, 0
        .long   TAG_DONE
tags_window:
        .long   WA_Left, 150, WA_Top, 60, WA_InnerWidth, 300
        .long   WA_Title, str_title, WA_Flags, WFLG_USUAL, WINDOW_Layout
root_place:
        .long   0, TAG_DONE

level_tags:
        .long   FUELGAUGE_Level
level:  .long   0, TAG_DONE

sizes:  .long   str_small, str_large, 0
modes:  .long   str_fast, str_exact, 0xFFFFFFFF, str_quiet, 0
actions:
        .long   str_load, str_save, 0

msg_open:       .long   WM_OPEN
msg_close:      .long   WM_CLOSE
msg_input:      .long   WM_HANDLEINPUT, code
value:          .long   0
clip_port:      .long   0
clip_request:   .long   0
window_object_place:
        .long   0
code:           .word   0
clipboard:      .byte   0
clip_room:      .space  CLIP_HEAD+64

name_window:    .asciz  "window.class"
name_layout:    .asciz  "gadgets/layout.gadget"
name_button:    .asciz  "gadgets/button.gadget"
name_label:     .asciz  "images/label.image"
name_string:    .asciz  "gadgets/string.gadget"
name_integer:   .asciz  "gadgets/integer.gadget"
name_checkbox:  .asciz  "gadgets/checkbox.gadget"
name_radio:     .asciz  "gadgets/radiobutton.gadget"
name_chooser:   .asciz  "gadgets/chooser.gadget"
name_gauge:     .asciz  "gadgets/fuelgauge.gadget"
str_name_label:   .asciz  "_Name"
str_second_label: .asciz  "_Second"
str_level_label:  .asciz  "_Level"
str_mode_label:   .asciz  "_Mode"
str_done_label:   .asciz  "Done"
str_title:      .asciz  "Form test"
str_tick:       .asciz  "_Tick"
str_small:      .asciz  "Small"
str_large:      .asciz  "Large"
str_fast:       .asciz  "Fast"
str_exact:      .asciz  "Exact"
str_quiet:      .asciz  "Quiet"
str_action:     .asciz  "_Action"
str_load:       .asciz  "Load"
str_save:       .asciz  "Save"
str_quit:       .asciz  "_Quit"
