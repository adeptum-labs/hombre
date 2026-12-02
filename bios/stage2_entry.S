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


/* The start of stage 2: its header, the switch from real mode to 32-bit
 * protected mode, the thunk that drops back to real mode for one BIOS call,
 * and the jump into long mode and the kernel. Everything here lies in the
 * first 64 KiB, where real-mode code with segment 0 can reach it. */

#include "layout.h"

/* The thunk's copy of BiosRegs, laid out as bios_call.hpp declares it. */
#define REG_EAX 0
#define REG_EBX 4
#define REG_ECX 8
#define REG_EDX 12
#define REG_ESI 16
#define REG_EDI 20
#define REG_EBP 24
#define REG_EFLAGS 28
#define REG_DS 32
#define REG_ES 34
#define REG_DWORDS 9

    .section .entry, "awx"
    .code16
    .globl _start
_start:
    .long STAGE2_MAGIC
    .word __stage2_sectors
    .word 0

entry16:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $STACK_TOP, %sp
    cld
    movb %dl, boot_drive
    lgdtl gdt_descriptor
    movl %cr0, %eax
    orb $1, %al
    movl %eax, %cr0
    ljmpl $SEL_CODE32, $entry32

    .code32
entry32:
    movw $SEL_DATA32, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $STACK_TOP, %esp
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    rep stosb
    movzbl boot_drive, %eax
    pushl %eax
    call stage2_main
1:  cli
    hlt
    jmp 1b

/* void bios_call(u32 vector, BiosRegs* regs): runs INT vector in real mode
 * with the registers in *regs, interrupts enabled, and stores the registers
 * and flags it returns with back into *regs. */
    .globl bios_call
bios_call:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp), %eax
    movl 24(%esp), %esi
    movl %esi, thunk_caller_regs
    movzbl %al, %eax
    movl (,%eax,4), %eax
    movl %eax, thunk_target
    movl $thunk_regs, %edi
    movl $REG_DWORDS, %ecx
    rep movsl
    movl %esp, thunk_esp
    ljmpl $SEL_CODE16, $thunk16

    .code16
thunk16:
    movw $SEL_DATA16, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl %cr0, %eax
    andb $0xFE, %al
    movl %eax, %cr0
    ljmp $0, $thunk_real
thunk_real:
    xorw %ax, %ax
    movw %ax, %ss
    movw %ax, %ds
    lidtl real_idt
    movw thunk_regs + REG_ES, %ax
    movw %ax, %es
    movl thunk_regs + REG_EAX, %eax
    movl thunk_regs + REG_EBX, %ebx
    movl thunk_regs + REG_ECX, %ecx
    movl thunk_regs + REG_EDX, %edx
    movl thunk_regs + REG_ESI, %esi
    movl thunk_regs + REG_EDI, %edi
    movl thunk_regs + REG_EBP, %ebp
    pushw thunk_regs + REG_DS
    popw %ds
    sti
    /* What INT does: the flags, then the far call with interrupts off;
     * the handler's IRET takes the flags back. */
    pushfw
    cli
    lcallw *%cs:thunk_target
    movl %eax, %cs:thunk_regs + REG_EAX
    movl %ebx, %cs:thunk_regs + REG_EBX
    movl %ecx, %cs:thunk_regs + REG_ECX
    movl %edx, %cs:thunk_regs + REG_EDX
    movl %esi, %cs:thunk_regs + REG_ESI
    movl %edi, %cs:thunk_regs + REG_EDI
    movl %ebp, %cs:thunk_regs + REG_EBP
    pushfl
    popl %eax
    movl %eax, %cs:thunk_regs + REG_EFLAGS
    movw %ds, %ax
    movw %ax, %cs:thunk_regs + REG_DS
    movw %es, %ax
    movw %ax, %cs:thunk_regs + REG_ES
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    /* A BIOS may have loaded a GDT of its own. */
    lgdtl gdt_descriptor
    movl %cr0, %eax
    orb $1, %al
    movl %eax, %cr0
    ljmpl $SEL_CODE32, $thunk_back

    .code32
thunk_back:
    movw $SEL_DATA32, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl thunk_esp, %esp
    movl $thunk_regs, %esi
    movl thunk_caller_regs, %edi
    movl $REG_DWORDS, %ecx
    rep movsl
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

/* void bios_halt(): back to real mode for good, interrupts on, so that the
 * keyboard can still reset the machine. */
    .globl bios_halt
bios_halt:
    cli
    ljmpl $SEL_CODE16, $halt16
    .code16
halt16:
    movw $SEL_DATA16, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl %cr0, %eax
    andb $0xFE, %al
    movl %eax, %cr0
    ljmp $0, $halt_real
halt_real:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %ss
    movw $STACK_TOP, %sp
    lidtl real_idt
1:  sti
    hlt
    jmp 1b

    .code32
/* void enter_long_mode(u32 pml4, u32 cr4, const LongModeJump* jump): sets
 * CR0 and CR4 the way the UEFI firmware leaves them (with PAE and the CR4
 * bits given), initialises the FPU and SSE state, loads the PML4, sets
 * EFER.LME and paging, and in 64-bit mode jumps to jump->entry on
 * jump->stack with jump->info as its first argument and a zero return
 * address, as if called. Interrupts must be off. */
    .globl enter_long_mode
enter_long_mode:
    movl 4(%esp), %ebx
    movl 8(%esp), %edx
    movl 12(%esp), %esi
    /* WP, NE, MP and ET set; CD, NW, TS and EM clear. */
    movl %cr0, %eax
    andl $~0x6000000C, %eax
    orl $0x00010032, %eax
    movl %eax, %cr0
    orl $0x20, %edx
    movl %edx, %cr4
    fninit
    testl $0x200, %edx
    jz 1f
    ldmxcsr mxcsr_default
1:  movl %ebx, %cr3
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    ljmpl $SEL_CODE64, $long64

    .code64
long64:
    movw $SEL_DATA32, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl %esi, %esi
    movq 8(%rsi), %rsp
    movq 16(%rsi), %rdi
    movq (%rsi), %rax
    xorl %ebp, %ebp
    pushq $0
    jmp *%rax

    .code32
    .balign 8
gdt:
    .quad 0x0000000000000000
    .quad 0x00CF9A000000FFFF    /* SEL_CODE32 */
    .quad 0x00CF92000000FFFF    /* SEL_DATA32 */
    .quad 0x00009A000000FFFF    /* SEL_CODE16 */
    .quad 0x000092000000FFFF    /* SEL_DATA16 */
    .quad 0x00AF9A000000FFFF    /* SEL_CODE64 */
gdt_end:

gdt_descriptor:
    .word gdt_end - gdt - 1
    .long gdt

real_idt:
    .word 0x3FF
    .long 0

mxcsr_default:
    .long 0x1F80

    .globl boot_drive
boot_drive:
    .byte 0
    .balign 4
thunk_target:
    .long 0
thunk_esp:
    .long 0
thunk_caller_regs:
    .long 0
thunk_regs:
    .space REG_DWORDS * 4

    .section .note.GNU-stack, "", @progbits
