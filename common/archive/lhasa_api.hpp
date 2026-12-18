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

#pragma once

#include "../types.hpp"

struct _LHADecoder;
struct _LHADecoderType;

using LhaDecoderCallback = hombre::usize (*)(void* buf, hombre::usize len, void* user);

extern "C" {

const _LHADecoderType* lha_decoder_for_name(const char* name);
_LHADecoder* lha_decoder_new64(const _LHADecoderType* dtype, LhaDecoderCallback callback,
                               void* callback_data, hombre::u64 stream_length);
void lha_decoder_free(_LHADecoder* decoder);
hombre::usize lha_decoder_read(_LHADecoder* decoder, hombre::u8* buf, hombre::usize len);
hombre::u16 lha_decoder_get_crc(_LHADecoder* decoder);
void lha_crc16_buf(hombre::u16* crc, hombre::u8* buf, hombre::usize len);
hombre::usize archive_lhasa_block_bytes(const _LHADecoder* decoder);
// Puts a saved decoder block into a decoder just made over the input pointer
// user, which stays the input pointer of the restored decoder.
void archive_lhasa_restore(_LHADecoder* decoder, const void* image, hombre::usize bytes,
                           void* user);

}
