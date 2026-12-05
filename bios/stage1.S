/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */


/* Stage 1 of the BIOS loader: the boot code of the MBR, at most 440 bytes,
 * which the BIOS loads at 0x7C00 with the boot drive in DL.
 *
 * It finds the active partition, checks from that partition's boot sector
 * that its reserved sectors hold stage 2, loads stage 2 to STAGE2_LOAD with
 * INT 13h extended reads, checks its magic and length, and jumps to it with
 * the boot drive in DL. Built with STAGE1_CHS it reads with INT 13h by
 * cylinder, head and sector instead, which is all a BIOS offers for the
 * disk an El Torito CD emulates. Each step prints one capital letter on the screen
 * and on COM1: H (running), E (INT 13h extensions present), P (active
 * partition found), F (its boot sector names enough reserved sectors) and
 * L (stage 2 loaded). A failure prints "!" and a small letter, then halts:
 * !x no INT 13h extensions, !p no active partition, !f the partition's boot
 * sector has no signature or too few reserved sectors, !r a disk read
 * failed three times, !m stage 2 has the wrong magic, !s stage 2's length
 * is zero or does not fit. */

#include "layout.h"

    .code16
    .section .text
    .globl start
start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $STACK_TOP, %sp
    ljmp $0, $normalized
normalized:
    sti
    cld
    movb %dl, drive

    /* COM1 at 115200 baud, 8N1, as the kernel sets it. */
    movw $0x3F9, %dx
    xorb %al, %al
    outb %al, %dx
    movb $0xFB, %dl
    movb $0x80, %al
    outb %al, %dx
    movb $0xF8, %dl
    movb $1, %al
    outb %al, %dx
    incw %dx
    xorb %al, %al
    outb %al, %dx
    movb $0xFB, %dl
    movb $3, %al
    outb %al, %dx
    movb $0xFA, %dl
    movb $0xC7, %al
    outb %al, %dx
    movb $0xFC, %dl
    movb $0x0B, %al
    outb %al, %dx

    movb $'H', %al
    call putc

#ifdef STAGE1_CHS
    movb $'x', %al
    pushw %ax
    movb $0x08, %ah
    movb drive, %dl
    int $0x13
    popw %ax
    jc fail
    andw $0x3F, %cx
    jz fail
    movw %cx, sectors_per_track
    movb %dh, last_head
    xorw %ax, %ax
    movw %ax, %es
#else
    movb $'x', %al
    pushw %ax
    movb $0x41, %ah
    movw $0x55AA, %bx
    movb drive, %dl
    int $0x13
    popw %ax
    jc fail
    cmpw $0xAA55, %bx
    jne fail
    testb $1, %cl
    jz fail
#endif
    movb $'E', %al
    call putc

    movw $0x7C00 + 446, %si
    movw $4, %cx
find_active:
    cmpb $0x80, (%si)
    je found_active
    addw $16, %si
    loop find_active
    movb $'p', %al
    jmp fail
found_active:
    movl 8(%si), %eax
    movl %eax, partition
    movb $'P', %al
    call putc

    /* The partition's boot sector: its reserved sector count must cover
     * stage 2, whose length is checked against it below. */
    movw $STAGE1_SECTOR >> 4, segment
    movl partition, %eax
    call read_sector
    movb $'f', %al
    cmpw $0xAA55, STAGE1_SECTOR + 510
    jne fail
    movw STAGE1_SECTOR + 14, %bx
    cmpw $STAGE2_SECTOR + 1, %bx
    jb fail
    movw %bx, reserved
    movb $'F', %al
    call putc

    movl partition, %eax
    addl $STAGE2_SECTOR, %eax
    movw $STAGE2_LOAD >> 4, segment
    call read_sector
    movb $'m', %al
    cmpl $STAGE2_MAGIC, STAGE2_LOAD
    jne fail
    movb $'s', %al
    movw STAGE2_LOAD + 4, %cx
#ifdef STAGE1_CHS
    /* fail lies beyond the reach of jcxz in this build. */
    testw %cx, %cx
    jz fail
#else
    jcxz fail
#endif
    cmpw $STAGE2_MAX_SECTORS, %cx
    ja fail
    movw %cx, %bx
    addw $STAGE2_SECTOR, %bx
    cmpw reserved, %bx
    ja fail
load_next:
    decw %cx
    jz loaded
    pushw %cx
    incl lba
    addw $512 >> 4, segment
    movl lba, %eax
    call read_sector
    popw %cx
    jmp load_next
loaded:
    movb $'L', %al
    call putc
    movb drive, %dl
    ljmp $0, $STAGE2_LOAD + STAGE2_HEADER_BYTES

/* Reads the sector at LBA EAX into segment:0, three tries with a reset
 * between them. */
read_sector:
    movl %eax, lba
    movw $3, %bp
read_try:
#ifdef STAGE1_CHS
    /* The stage and the sectors it reads lie in the first 65536. */
    movw lba, %ax
    xorw %dx, %dx
    divw sectors_per_track
    movw %dx, %cx
    incw %cx
    xorw %dx, %dx
    movzbw last_head, %bx
    incw %bx
    divw %bx
    movb %al, %ch
    shlb $6, %ah
    orb %ah, %cl
    movb %dl, %dh
    movb drive, %dl
    pushw %es
    movw segment, %es
    xorw %bx, %bx
    movw $0x0201, %ax
    int $0x13
    popw %es
#else
    movw $STAGE1_PACKET, %si
    movw $0x0010, (%si)
    movw $1, 2(%si)
    movw $0, 4(%si)
    movw segment, %ax
    movw %ax, 6(%si)
    movl lba, %eax
    movl %eax, 8(%si)
    movl $0, 12(%si)
    movb $0x42, %ah
    movb drive, %dl
    int $0x13
#endif
    jnc read_done
    xorb %ah, %ah
    movb drive, %dl
    int $0x13
    decw %bp
    jnz read_try
    movb $'r', %al
    jmp fail
read_done:
    ret

/* Prints "!" and the letter in AL, then waits for a reset. */
fail:
    pushw %ax
    movb $'!', %al
    call putc
    popw %ax
    call putc
halt:
    sti
    hlt
    jmp halt

/* Prints the character in AL on COM1 and the screen. */
putc:
    pushw %ax
    movw $0x3FD, %dx
putc_wait:
    inb %dx, %al
    testb $0x20, %al
    jz putc_wait
    movb $0xF8, %dl
    popw %ax
    pushw %ax
    outb %al, %dx
    popw %ax
    movb $0x0E, %ah
    movw $0x0007, %bx
    int $0x10
    ret

drive:
    .byte 0
#ifdef STAGE1_CHS
last_head:
    .byte 0
sectors_per_track:
    .word 0
#endif
reserved:
    .word 0
segment:
    .word 0
partition:
    .long 0
lba:
    .long 0

    .section .note.GNU-stack, "", @progbits
