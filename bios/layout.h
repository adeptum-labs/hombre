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


/* Where the BIOS loader's stages lie on the disk and in memory. Included by
 * the assembly sources and the C++ ones, so only #defines go here. */

#ifndef HOMBRE_BIOS_LAYOUT_H
#define HOMBRE_BIOS_LAYOUT_H

/* Stage 2 starts at this sector of the active FAT32 partition, inside its
 * reserved sectors: past the boot sector, the FSInfo sector and their
 * backups at sectors 6 to 8. */
#define STAGE2_SECTOR 32

/* "HBS2" at the start of stage 2, then its length in sectors as 16 bits,
 * 16 bits of padding, and the 16-bit entry point. */
#define STAGE2_MAGIC 0x32534248
#define STAGE2_HEADER_BYTES 8

/* Stage 1 loads stage 2 here; stage 2 with its zeroed data must end below
 * the bounce buffer that disk reads go through. */
#define STAGE2_LOAD 0x8000
#define BOUNCE_BUFFER 0x70000
#define BOUNCE_BYTES 0x10000
#define STAGE2_MAX_SECTORS ((BOUNCE_BUFFER - STAGE2_LOAD) / 512)

/* The stack both stages use, below stage 1 at 0x7C00. */
#define STACK_TOP 0x7C00

/* Stage 1's scratch: the disk address packet and one sector. */
#define STAGE1_PACKET 0x0500
#define STAGE1_SECTOR 0x0600

/* The selectors of stage 2's GDT. */
#define SEL_CODE32 0x08
#define SEL_DATA32 0x10
#define SEL_CODE16 0x18
#define SEL_DATA16 0x20
#define SEL_CODE64 0x28

#endif
