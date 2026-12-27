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

| requesttest: a file, a font and a screen mode, chosen or typed, and a
| program's own ARexx commands. It brings an asl.library of its own, whose
| requesters wait half a second and answer always the same, so it runs
| without a Workbench disk; a second host of the same name must fail, and
| a command of the program's runs without rexxsyslib.library. In the window
| each button opens its requester, and what the gadget has then, or after
| the Return key in the file's field, is printed.
|
| Returns 0, or 20 when something of it fails.

        .set    Remove, -252
        .set    CloseLibrary, -414
        .set    OpenLibrary, -552
        .set    MakeLibrary, -84
        .set    AddLibrary, -396
        .set    AllocVec, -684
        .set    FreeVec, -690
        .set    FreeMem, -210
        .set    RawDoFmt, -522
        .set    Wait, -318

        .set    Write, -48
        .set    Output, -60
        .set    Delay, -198

        .set    NewObjectA, -636
        .set    DisposeObject, -642
        .set    GetAttr, -654

        .set    GetClass, -30           | the first function of a class library
        .set    h_Entry, 8
        .set    LIB_NEGSIZE, 16
        .set    LIB_POSSIZE, 18
        .set    LIB_VERSION, 20
        .set    LIB_OPENCNT, 32
        .set    LN_TYPE, 8
        .set    LN_NAME, 10
        .set    NT_LIBRARY, 9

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
        .set    LABEL_Text, REACTION + 0x6001
        .set    LAYOUT_Orientation, REACTION + 0x7001
        .set    LAYOUT_AddChild, REACTION + 0x7014
        .set    LAYOUT_SpaceOuter, REACTION + 0x7026
        .set    CHILD_Label, REACTION + 0x710C
        .set    WINDOW_SigMask, REACTION + 0x25002
        .set    WINDOW_Layout, REACTION + 0x25005
        .set    AREXX_HostName, REACTION + 0x30001
        .set    AREXX_Commands, REACTION + 0x30003
        .set    AREXX_ErrorCode, REACTION + 0x30004
        .set    AREXX_NoSlot, REACTION + 0x30006
        .set    GETFONT_TextAttr, REACTION + 0x40001
        .set    GETSCREENMODE_DisplayID, REACTION + 0x41006
        .set    GETFILE_FullFile, REACTION + 0x60008
        .set    GETFILE_FullFileExpand, REACTION + 0x60009
        .set    ORIENT_VERT, 1

        .set    AM_EXECUTE, 0x590002
        .set    GFONT_REQUEST, 0x600001
        .set    GSM_REQUEST, 0x610001
        .set    GFILE_REQUEST, 0x620001
        .set    WM_HANDLEINPUT, 0x570001
        .set    WM_OPEN, 0x570002
        .set    WM_CLOSE, 0x570003
        .set    WMHI_CLOSEWINDOW, 1
        .set    WMHI_GADGETUP, 2

        .set    ID_FILE, 1
        .set    ID_FONT, 2
        .set    ID_MODE, 3

        .set    ASL_Window, TAG_USER + 0x80002
        .set    kType, 60               | in a requester, behind its struct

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
        moveq   #37,%d0
        jsr     OpenLibrary(%a6)
        move.l  %d0,dos_base
        beq     done
        movea.l %d0,%a5
        lea     intname(%pc),%a1
        moveq   #39,%d0
        jsr     OpenLibrary(%a6)
        movea.l %d0,%a4
        tst.l   %d0
        beq     close_all

        lea     asl_vectors(%pc),%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        moveq   #34,%d0
        moveq   #0,%d1
        jsr     MakeLibrary(%a6)
        move.l  %d0,asl_base
        beq     fail
        movea.l %d0,%a1
        move.b  #NT_LIBRARY,LN_TYPE(%a1)
        move.l  #aslname,LN_NAME(%a1)
        move.w  #40,LIB_VERSION(%a1)
        jsr     AddLibrary(%a6)

| The class of each library goes into its place in the table of classes.
        lea     libraries,%a2
open_class:
        move.l  (%a2),%d0
        beq.s   classes_open
        movea.l %d0,%a1
        moveq   #41,%d0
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

| The host, a second one of its name, and a command.
        lea     tags_host,%a2
        bsr     new_host
        move.l  %d0,host
        beq     fail
        lea     tags_host,%a2
        bsr     new_host
        tst.l   %d0
        bne     fail
        move.l  error,%d4
        lea     fmt_taken(%pc),%a0
        bsr     print_number
        lea     msg_execute,%a1
        movea.l host,%a2
        bsr     do_method
        move.l  rc,%d0
        bne     fail
        move.l  result,%d4
        beq     fail
        lea     fmt_result(%pc),%a0
        bsr     print_number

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
        movea.l %a3,%a2
        bsr     do_method
        move.l  %d0,%d7
        beq     fail
        move.l  %d0,window
        move.l  %d0,window2
        move.l  %d0,window3
        movea.l %a3,%a0
        move.l  #WINDOW_SigMask,%d0
        bsr     attribute
        move.l  %d0,%d6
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
        movea.l %a3,%a2
        bsr     do_method
        tst.l   %d0
        beq.s   wait_input
        move.l  %d0,%d3
        move.w  %d0,%d4
        clr.w   %d3
        swap    %d3                     | the kind, and in D4 the gadget
        cmpi.l  #WMHI_CLOSEWINDOW,%d3
        beq     quit
        cmpi.l  #WMHI_GADGETUP,%d3
        bne.s   next_input
        cmpi.w  #ID_FILE,%d4
        beq.s   the_file
        cmpi.w  #ID_FONT,%d4
        beq.s   the_font
        cmpi.w  #ID_MODE,%d4
        bne.s   next_input

        lea     msg_mode,%a1
        movea.l mode,%a2
        bsr     do_method
        tst.l   %d0
        beq     fail
        movea.l mode,%a0
        move.l  #GETSCREENMODE_DisplayID,%d0
        bsr     attribute
        move.l  %d0,%d4
        lea     fmt_mode(%pc),%a0
        bsr     print_number
        bra     next_input

the_font:
        lea     msg_font,%a1
        movea.l font,%a2
        bsr     do_method
        tst.l   %d0
        beq     fail
        movea.l font,%a0
        move.l  #GETFONT_TextAttr,%d0
        bsr     attribute
        movea.l %d0,%a0
        move.l  (%a0),%d4
        lea     fmt_font(%pc),%a0
        bsr     print_number
        bra     next_input

| The code tells the button from the field.
the_file:
        tst.w   code
        beq.s   1f
        lea     msg_file,%a1
        movea.l file,%a2
        bsr     do_method
        tst.l   %d0
        beq     fail
1:      movea.l file,%a0
        move.l  #GETFILE_FullFile,%d0
        bsr     attribute
        move.l  %d0,%d4
        lea     fmt_file(%pc),%a0
        bsr     print_number
        bra     next_input

quit:
        moveq   #0,%d2
        lea     msg_close,%a1
        movea.l %a3,%a2
        bsr     do_method
        bra.s   dispose

no_object:
        suba.l  %a3,%a3
fail:
        lea     txt_failed(%pc),%a0
        bsr     print
dispose:
        movea.l %a4,%a6
        movea.l %a3,%a0
        move.l  %a3,%d0
        beq.s   1f
        jsr     DisposeObject(%a6)
1:      move.l  host,%d0
        beq.s   close_all
        movea.l %d0,%a0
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
2:      move.l  asl_base,%d0
        beq.s   3f
        movea.l %d0,%a2
        movea.l %d0,%a1
        jsr     Remove(%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        move.w  LIB_NEGSIZE(%a2),%d1
        move.w  LIB_POSSIZE(%a2),%d0
        add.l   %d1,%d0
        suba.l  %d1,%a2
        movea.l %a2,%a1
        jsr     FreeMem(%a6)
3:      move.l  %a4,%d0
        beq.s   4f
        movea.l %a4,%a1
        jsr     CloseLibrary(%a6)
4:      movea.l %a5,%a1
        jsr     CloseLibrary(%a6)
done:
        move.l  %d2,%d0
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| An object of arexx.class with the tags at A2.
new_host:
        movea.l arexx_class,%a0
        suba.l  %a1,%a1
        movea.l %a4,%a6
        jmp     NewObjectA(%a6)

| The attribute D0 of the object A0, 0 when it has none.
attribute:
        lea     value,%a1
        clr.l   (%a1)
        movea.l %a4,%a6
        jsr     GetAttr(%a6)
        move.l  value,%d0
        rts

| Sends the message at A1 to the object A2 through the hook its class
| starts with.
do_method:
        move.l  %a6,-(%sp)
        movea.l -4(%a2),%a0
        movea.l h_Entry(%a0),%a6
        jsr     (%a6)
        movea.l (%sp)+,%a6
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
2:      movea.l dos_base,%a6
        jsr     Output(%a6)
        move.l  %d0,%d1
        move.l  %a2,%d2
        jsr     Write(%a6)
        movem.l (%sp)+,%d2-%d3/%a2/%a6
        rts

| Formats A0 with the long D4, a number or a string, and prints it.
print_number:
        movem.l %a2-%a3/%a6,-(%sp)
        lea     -160(%sp),%sp
        move.l  %d4,-(%sp)
        movea.l %sp,%a1
        lea     putch(%pc),%a2
        lea     4(%sp),%a3
        movea.l 4.w,%a6
        jsr     RawDoFmt(%a6)
        addq.l  #4,%sp
        movea.l %sp,%a0
        bsr.s   print
        lea     160(%sp),%sp
        movem.l (%sp)+,%a2-%a3/%a6
        rts

putch:
        move.b  %d0,(%a3)+
        rts

| The command GO: A0 = its struct ARexxCmd. It gives its text back.
command_go:
        movem.l %d4/%a2,-(%sp)
        movea.l %a0,%a2
        movea.l 18(%a2),%a0             | ac_ArgList
        move.l  (%a0),%a0               | its number
        move.l  (%a0),%d4
        lea     fmt_go(%pc),%a0
        bsr     print_number
        move.l  #str_done,30(%a2)       | ac_Result
        movem.l (%sp)+,%d4/%a2
        rts

| --- asl.library -------------------------------------------------------------

asl_vectors:
        .long   asl_open, asl_close, asl_none, asl_none
        .long   asl_none, asl_none, asl_none
        .long   asl_alloc, asl_free, asl_request, -1

asl_open:
        addq.w  #1,LIB_OPENCNT(%a6)
        move.l  %a6,%d0
        rts
asl_close:
        subq.w  #1,LIB_OPENCNT(%a6)
asl_none:
        moveq   #0,%d0
        rts

asl_alloc:
        movem.l %d2/%a6,-(%sp)
        move.l  %d0,%d2
        moveq   #64,%d0
        move.l  #0x10001,%d1
        movea.l 4.w,%a6
        jsr     AllocVec(%a6)
        tst.l   %d0
        beq.s   1f
        movea.l %d0,%a0
        move.l  %d2,kType(%a0)
1:      movem.l (%sp)+,%d2/%a6
        rts

asl_free:
        move.l  %a6,-(%sp)
        movea.l %a0,%a1
        movea.l 4.w,%a6
        jsr     FreeVec(%a6)
        movea.l (%sp)+,%a6
        rts

| The first tag must be the program's window. The program waits here, as
| for a user.
asl_request:
        movem.l %a2/%a6,-(%sp)
        movea.l %a0,%a2
        moveq   #0,%d0
        cmpi.l  #ASL_Window,(%a1)+
        bne.s   3f
        move.l  (%a1),%d1
        cmp.l   window,%d1
        bne.s   3f
        moveq   #25,%d1
        movea.l dos_base,%a6
        jsr     Delay(%a6)
        move.l  kType(%a2),%d0
        beq.s   1f
        subq.l  #1,%d0
        beq.s   2f
        move.l  #0x29000,(%a2)          | the mode, 640 by 256
        move.l  #640,4(%a2)
        move.l  #256,8(%a2)
        moveq   #1,%d0
        bra.s   3f
1:      move.l  #str_picked,4(%a2)
        move.l  #str_ram,8(%a2)
        moveq   #1,%d0
        bra.s   3f
2:      move.l  #str_topaz,8(%a2)
        move.w  #11,12(%a2)
        moveq   #1,%d0
3:      movem.l (%sp)+,%a2/%a6
        rts

dosname:        .asciz  "dos.library"
intname:        .asciz  "intuition.library"
aslname:        .asciz  "asl.library"
txt_ready:      .asciz  "requesttest: ready\n"
txt_failed:     .asciz  "requesttest: failed\n"
fmt_taken:      .asciz  "requesttest: name taken, error %ld\n"
fmt_go:         .asciz  "requesttest: command with %ld\n"
fmt_result:     .asciz  "requesttest: command says %s\n"
fmt_file:       .asciz  "requesttest: file %s\n"
fmt_font:       .asciz  "requesttest: font %s\n"
fmt_mode:       .asciz  "requesttest: mode %lx\n"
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
        .long   name_label, 0
label_class:
        .long   0
        .long   name_arexx, 0
arexx_class:
        .long   0
        .long   name_getfile, 0
file_class:
        .long   0
        .long   name_getfont, 0
font_class:
        .long   0
        .long   name_getmode, 0
mode_class:
        .long   0
        .long   0

objects:
        .long   file_class, tags_file, file
        .long   label_class, tags_l1, label1
        .long   font_class, tags_font, font
        .long   label_class, tags_l2, label2
        .long   mode_class, tags_mode, mode
        .long   label_class, tags_l3, label3
        .long   layout_class, tags_root, root
        .long   window_class, tags_window, window_object
        .long   0

| Each place an object goes to is the value of the tag that takes it.
tags_file:
        .long   GA_ID, ID_FILE, GA_RelVerify, 1, GA_TabCycle, 1
        .long   GETFILE_FullFile, str_first, GETFILE_FullFileExpand, 0, TAG_DONE
tags_font:
        .long   GA_ID, ID_FONT, GA_RelVerify, 1, GA_TabCycle, 1
        .long   GETFONT_TextAttr, attr, TAG_DONE
tags_mode:
        .long   GA_ID, ID_MODE, GA_RelVerify, 1, GA_TabCycle, 1
        .long   GETSCREENMODE_DisplayID, 0x8000, TAG_DONE
tags_l1:
        .long   LABEL_Text, str_l1, TAG_DONE
tags_l2:
        .long   LABEL_Text, str_l2, TAG_DONE
tags_l3:
        .long   LABEL_Text, str_l3, TAG_DONE
tags_root:
        .long   LAYOUT_Orientation, ORIENT_VERT, LAYOUT_SpaceOuter, 1, LAYOUT_AddChild
file:   .long   0, CHILD_Label
label1: .long   0, LAYOUT_AddChild
font:   .long   0, CHILD_Label
label2: .long   0, LAYOUT_AddChild
mode:   .long   0, CHILD_Label
label3: .long   0, TAG_DONE
tags_window:
        .long   WA_Left, 150, WA_Top, 80, WA_InnerWidth, 300, WA_InnerHeight, 80
        .long   WA_Title, str_title, WA_Flags, WFLG_USUAL
        .long   WINDOW_Layout
root:   .long   0, TAG_DONE

tags_host:
        .long   AREXX_HostName, str_host, AREXX_NoSlot, 1, AREXX_Commands, commands
        .long   AREXX_ErrorCode, error, TAG_DONE

| struct ARexxCmd: name, ID, function, template, flags, arguments, results.
commands:
        .long   str_go
        .word   1
        .long   command_go, str_template, 0, 0, 0, 0, 0
        .long   0
        .word   0
        .long   0, 0, 0, 0, 0, 0, 0

msg_execute:    .long   AM_EXECUTE, str_line, 0, rc, 0, result, 0
msg_open:       .long   WM_OPEN
msg_close:      .long   WM_CLOSE
msg_input:      .long   WM_HANDLEINPUT, code
msg_file:       .long   GFILE_REQUEST
window:         .long   0
msg_font:       .long   GFONT_REQUEST
window2:        .long   0
msg_mode:       .long   GSM_REQUEST
window3:        .long   0
attr:           .long   str_topaz
                .word   8, 0
dos_base:       .long   0
asl_base:       .long   0
host:           .long   0
error:          .long   0
rc:             .long   0
result:         .long   0
value:          .long   0
window_object:  .long   0
code:           .word   0

name_window:    .asciz  "window.class"
name_layout:    .asciz  "gadgets/layout.gadget"
name_label:     .asciz  "images/label.image"
name_arexx:     .asciz  "arexx.class"
name_getfile:   .asciz  "gadgets/getfile.gadget"
name_getfont:   .asciz  "gadgets/getfont.gadget"
name_getmode:   .asciz  "gadgets/getscreenmode.gadget"
str_title:      .asciz  "Request test"
str_l1:         .asciz  "_File"
str_l2:         .asciz  "F_ont"
str_l3:         .asciz  "_Mode"
str_first:      .asciz  "RAM:first"
str_picked:     .asciz  "picked"
str_ram:        .asciz  "RAM:"
str_topaz:      .asciz  "topaz.font"
str_host:       .asciz  "RequestTest"
str_go:         .asciz  "GO"
str_template:   .asciz  "NUMBER/N/A"
str_line:       .asciz  "go 42"
str_done:       .asciz  "done"
