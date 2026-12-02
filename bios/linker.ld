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


/* Stage 2 of the BIOS loader: one flat binary that stage 1 loads at
 * STAGE2_LOAD (0x8000) and enters at its fifth word. The real-mode code of
 * stage2_entry.S comes first, inside the first 64 KiB. Only the bytes up to
 * the end of .data are on the disk; .bss is zeroed by the entry code. */

OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(_start)

SECTIONS
{
    . = 0x8000;
    .entry : { KEEP(*(.entry)) }
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    . = ALIGN(512);
    __stage2_end = .;
    __stage2_sectors = (__stage2_end - 0x8000) / 512;
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        __bss_end = .;
    }
    /* Stage 2 runs no constructors, so it must have none. */
    .ctors_check (NOLOAD) : { *(.init_array .init_array.* .ctors .ctors.*) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

ASSERT(SIZEOF(.entry) < 0x8000, "the real-mode code must stay in the first 64 KiB")
ASSERT(SIZEOF(.ctors_check) == 0, "stage 2 has static constructors")
ASSERT(__bss_end <= 0x70000, "stage 2 runs into the bounce buffer at 0x70000")
