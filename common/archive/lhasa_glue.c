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

// The allocator lhasa's decoders call, and the one thing the decoders' own
// interface lacks: putting a saved decoder block back.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lha_decoder.h"

void* archive_arena_c_take(size_t bytes);
void archive_arena_c_give(void* block);

// lhasa asks for a block of its own and expects it cleared.
void* archive_lhasa_calloc(size_t count, size_t bytes) {
    if (bytes != 0 && count > SIZE_MAX / bytes) {
        return NULL;
    }
    return archive_arena_c_take(count * bytes);
}

void archive_lhasa_free(void* block) {
    archive_arena_c_give(block);
}

size_t archive_lhasa_block_bytes(const LHADecoder* d) {
    return sizeof(LHADecoder) + d->dtype->extra_size + d->dtype->max_read;
}

// image is a decoder block saved earlier, of the same size as d's block. The
// output buffer pointer points into the block itself, and the input pointer
// the saving decoder was given belongs to the stream that saved it: d is
// new, so wherever it holds the input pointer user, which is where the
// image's lies, that is put back after the copy.
void archive_lhasa_restore(LHADecoder* d, const void* image, size_t bytes, void* user) {
    enum { kMaxInputPointers = 4 };
    size_t at[kMaxInputPointers];
    size_t found = 0;
    uint8_t* extra = (uint8_t*)(d + 1);
    for (size_t off = 0; off + sizeof(void*) <= d->dtype->extra_size; off += sizeof(void*)) {
        void* word;
        memcpy(&word, extra + off, sizeof word);
        if (word == user && found < kMaxInputPointers) {
            at[found++] = off;
        }
    }
    memcpy(d, image, bytes);
    d->outbuf = extra + d->dtype->extra_size;
    for (size_t i = 0; i < found; ++i) {
        memcpy(extra + at[i], &user, sizeof user);
    }
}
