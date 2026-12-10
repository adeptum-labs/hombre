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

// mem.c includes stdio.h for the snprintf of its overflow check, which lwIP
// only compiles in when the check is enabled, as it is not here.

#ifndef HOMBRE_NET_LWIP_KERNEL_STDIO_H
#define HOMBRE_NET_LWIP_KERNEL_STDIO_H

#include <stddef.h>

int snprintf(char* buffer, size_t size, const char* format, ...);

#endif
