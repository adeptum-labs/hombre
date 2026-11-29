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

#ifndef HOMBRE_PATCH_H
#define HOMBRE_PATCH_H

#include <stdint.h>

/*
 * Patching a library function with x86-64 code. Plain C, so that it stays
 * the same across the language and across versions of Hombre: no C++ types
 * and no host pointers of Hombre's cross it.
 *
 * A patch runs in ring 0 on the caller's stack, with at most 8 KiB of it,
 * and must not use SSE, MMX or x87 (build with -mgeneral-regs-only). All
 * addresses in the registers are guest addresses, and guest memory is
 * big-endian.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define HOMBRE_PATCH_ABI 1u

typedef struct HombreRegs {
    uint32_t d[8], a[8]; /* a[6] library base; a[7] guest SP, read only */
    uint32_t ccr;        /* X N Z V C in bits 4..0, in and out */
    uint32_t reserved[3];
} HombreRegs;

typedef struct HombreCall HombreCall; /* opaque, valid for one call */

typedef void (*HombrePatchFn)(HombreCall* call, HombreRegs* regs, void* user);

typedef struct HombrePatchDesc {
    uint32_t size;    /* sizeof(HombrePatchDesc) */
    uint32_t library; /* guest base */
    int32_t offset;   /* negative, as SetFunction takes it */
    uint32_t flags;   /* 0 in version 1 */
    HombrePatchFn fn;
    void* user;
    const char* name; /* copied, for the log */
} HombrePatchDesc;

enum {
    HOMBRE_OK = 0,
    HOMBRE_RAN_ORIGINAL = 1,
    HOMBRE_E_VERSION = -1,
    HOMBRE_E_ARGS = -2,
    HOMBRE_E_FULL = -3,
    HOMBRE_E_VECTOR = -4,
    HOMBRE_E_HANDLE = -5,
    HOMBRE_E_FAILED = -6
};

typedef struct HombrePatchApi {
    uint32_t version, size;
    /* Puts a patch on a function. *old_fn is the function it replaced, as
     * SetFunction would return it. */
    int32_t (*install)(const HombrePatchDesc* d, uint32_t* handle, uint32_t* old_fn);
    /* Takes the patch off. */
    int32_t (*remove)(uint32_t handle);
    /* Calls the function the patch replaced. */
    int32_t (*call_old)(HombreCall* call, HombreRegs* regs);
    /* Calls any library function through its vector. */
    int32_t (*call)(HombreCall* call, uint32_t library, int32_t offset, HombreRegs* regs);
    /* The length bytes of guest memory at addr, until the patch returns;
     * NULL outside guest memory. */
    uint8_t* (*guest_bytes)(HombreCall* call, uint32_t addr, uint32_t length);
    /* The base of an open library of the name, 0 without one. */
    uint32_t (*find_library)(const char* name);
} HombrePatchApi;

/* The interface of the version, NULL when Hombre does not have it. */
const HombrePatchApi* hombre_patch_api(uint32_t version);

/* Guest memory, through the pointers guest_bytes gives. */
static inline uint16_t hombre_r16(const uint8_t* p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}
static inline uint32_t hombre_r32(const uint8_t* p) {
    return ((uint32_t)hombre_r16(p) << 16) | hombre_r16(p + 2);
}
static inline void hombre_w16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void hombre_w32(uint8_t* p, uint32_t v) {
    hombre_w16(p, (uint16_t)(v >> 16));
    hombre_w16(p + 2, (uint16_t)v);
}

#ifdef __cplusplus
}
#endif

#endif
