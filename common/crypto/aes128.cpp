/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND MIT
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

/*
 * Ported from OpenBSD sys/crypto/aes.c 1.2 and aes.h 1.4.
 *
 * Copyright (c) 2016 Thomas Pornin <pornin@bolet.org>
 * Copyright (c) 2016 Mike Belopuhov
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "aes128.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

constexpr unsigned kRounds = 10;

inline void enc32le(void* dst, u32 x) {
    auto* buf = static_cast<u8*>(dst);
    buf[0] = static_cast<u8>(x);
    buf[1] = static_cast<u8>(x >> 8);
    buf[2] = static_cast<u8>(x >> 16);
    buf[3] = static_cast<u8>(x >> 24);
}

inline u32 dec32le(const void* src) {
    const auto* buf = static_cast<const u8*>(src);
    return static_cast<u32>(buf[0])
        | (static_cast<u32>(buf[1]) << 8)
        | (static_cast<u32>(buf[2]) << 16)
        | (static_cast<u32>(buf[3]) << 24);
}

/*
 * This constant-time implementation is "bitsliced": the 128-bit state is
 * split over eight 32-bit words q* in the following way:
 *
 * -- Input block consists in 16 bytes:
 *    a00 a10 a20 a30 a01 a11 a21 a31 a02 a12 a22 a32 a03 a13 a23 a33
 * In the terminology of FIPS 197, this is a 4x4 matrix which is read
 * column by column.
 *
 * -- Each byte is split into eight bits which are distributed over the
 * eight words, at the same rank. Thus, for a byte x at rank k, bit 0
 * (least significant) of x will be at rank k in q0 (if that bit is b,
 * then it contributes "b << k" to the value of q0), bit 1 of x will be
 * at rank k in q1, and so on.
 *
 * -- Ranks given to bits are in "row order" and are either all even, or
 * all odd. Two independent AES states are thus interleaved, one using
 * the even ranks, the other the odd ranks. Row order means:
 *    a00 a01 a02 a03 a10 a11 a12 a13 a20 a21 a22 a23 a30 a31 a32 a33
 *
 * Converting input bytes from two AES blocks to bitslice representation
 * is done in the following way:
 * -- Decode first block into the four words q0 q2 q4 q6, in that order,
 * using little-endian convention.
 * -- Decode second block into the four words q1 q3 q5 q7, in that order,
 * using little-endian convention.
 * -- Call ortho().
 *
 * Converting back to bytes is done by using the reverse operations. Note
 * that ortho() is its own inverse.
 */

// aes_ct_bitslice_Sbox
void bitslice_sbox(u32* q) {
    /*
     * This S-box implementation is a straightforward translation of
     * the circuit described by Boyar and Peralta in "A new
     * combinational logic minimization technique with applications
     * to cryptology" (https://eprint.iacr.org/2009/191.pdf).
     *
     * Note that variables x* (input) and s* (output) are numbered
     * in "reverse" order (x0 is the high bit, x7 is the low bit).
     */
    u32 x0, x1, x2, x3, x4, x5, x6, x7;
    u32 y1, y2, y3, y4, y5, y6, y7, y8, y9;
    u32 y10, y11, y12, y13, y14, y15, y16, y17, y18, y19;
    u32 y20, y21;
    u32 z0, z1, z2, z3, z4, z5, z6, z7, z8, z9;
    u32 z10, z11, z12, z13, z14, z15, z16, z17;
    u32 t0, t1, t2, t3, t4, t5, t6, t7, t8, t9;
    u32 t10, t11, t12, t13, t14, t15, t16, t17, t18, t19;
    u32 t20, t21, t22, t23, t24, t25, t26, t27, t28, t29;
    u32 t30, t31, t32, t33, t34, t35, t36, t37, t38, t39;
    u32 t40, t41, t42, t43, t44, t45, t46, t47, t48, t49;
    u32 t50, t51, t52, t53, t54, t55, t56, t57, t58, t59;
    u32 t60, t61, t62, t63, t64, t65, t66, t67;
    u32 s0, s1, s2, s3, s4, s5, s6, s7;

    x0 = q[7];
    x1 = q[6];
    x2 = q[5];
    x3 = q[4];
    x4 = q[3];
    x5 = q[2];
    x6 = q[1];
    x7 = q[0];

    /*
     * Top linear transformation.
     */
    y14 = x3 ^ x5;
    y13 = x0 ^ x6;
    y9 = x0 ^ x3;
    y8 = x0 ^ x5;
    t0 = x1 ^ x2;
    y1 = t0 ^ x7;
    y4 = y1 ^ x3;
    y12 = y13 ^ y14;
    y2 = y1 ^ x0;
    y5 = y1 ^ x6;
    y3 = y5 ^ y8;
    t1 = x4 ^ y12;
    y15 = t1 ^ x5;
    y20 = t1 ^ x1;
    y6 = y15 ^ x7;
    y10 = y15 ^ t0;
    y11 = y20 ^ y9;
    y7 = x7 ^ y11;
    y17 = y10 ^ y11;
    y19 = y10 ^ y8;
    y16 = t0 ^ y11;
    y21 = y13 ^ y16;
    y18 = x0 ^ y16;

    /*
     * Non-linear section.
     */
    t2 = y12 & y15;
    t3 = y3 & y6;
    t4 = t3 ^ t2;
    t5 = y4 & x7;
    t6 = t5 ^ t2;
    t7 = y13 & y16;
    t8 = y5 & y1;
    t9 = t8 ^ t7;
    t10 = y2 & y7;
    t11 = t10 ^ t7;
    t12 = y9 & y11;
    t13 = y14 & y17;
    t14 = t13 ^ t12;
    t15 = y8 & y10;
    t16 = t15 ^ t12;
    t17 = t4 ^ t14;
    t18 = t6 ^ t16;
    t19 = t9 ^ t14;
    t20 = t11 ^ t16;
    t21 = t17 ^ y20;
    t22 = t18 ^ y19;
    t23 = t19 ^ y21;
    t24 = t20 ^ y18;

    t25 = t21 ^ t22;
    t26 = t21 & t23;
    t27 = t24 ^ t26;
    t28 = t25 & t27;
    t29 = t28 ^ t22;
    t30 = t23 ^ t24;
    t31 = t22 ^ t26;
    t32 = t31 & t30;
    t33 = t32 ^ t24;
    t34 = t23 ^ t33;
    t35 = t27 ^ t33;
    t36 = t24 & t35;
    t37 = t36 ^ t34;
    t38 = t27 ^ t36;
    t39 = t29 & t38;
    t40 = t25 ^ t39;

    t41 = t40 ^ t37;
    t42 = t29 ^ t33;
    t43 = t29 ^ t40;
    t44 = t33 ^ t37;
    t45 = t42 ^ t41;
    z0 = t44 & y15;
    z1 = t37 & y6;
    z2 = t33 & x7;
    z3 = t43 & y16;
    z4 = t40 & y1;
    z5 = t29 & y7;
    z6 = t42 & y11;
    z7 = t45 & y17;
    z8 = t41 & y10;
    z9 = t44 & y12;
    z10 = t37 & y3;
    z11 = t33 & y4;
    z12 = t43 & y13;
    z13 = t40 & y5;
    z14 = t29 & y2;
    z15 = t42 & y9;
    z16 = t45 & y14;
    z17 = t41 & y8;

    /*
     * Bottom linear transformation.
     */
    t46 = z15 ^ z16;
    t47 = z10 ^ z11;
    t48 = z5 ^ z13;
    t49 = z9 ^ z10;
    t50 = z2 ^ z12;
    t51 = z2 ^ z5;
    t52 = z7 ^ z8;
    t53 = z0 ^ z3;
    t54 = z6 ^ z7;
    t55 = z16 ^ z17;
    t56 = z12 ^ t48;
    t57 = t50 ^ t53;
    t58 = z4 ^ t46;
    t59 = z3 ^ t54;
    t60 = t46 ^ t57;
    t61 = z14 ^ t57;
    t62 = t52 ^ t58;
    t63 = t49 ^ t58;
    t64 = z4 ^ t59;
    t65 = t61 ^ t62;
    t66 = z1 ^ t63;
    s0 = t59 ^ t63;
    s6 = t56 ^ ~t62;
    s7 = t48 ^ ~t60;
    t67 = t64 ^ t65;
    s3 = t53 ^ t66;
    s4 = t51 ^ t66;
    s5 = t47 ^ t65;
    s1 = t64 ^ ~s3;
    s2 = t55 ^ ~t67;

    q[7] = s0;
    q[6] = s1;
    q[5] = s2;
    q[4] = s3;
    q[3] = s4;
    q[2] = s5;
    q[1] = s6;
    q[0] = s7;
}

/*
 * Perform bytewise orthogonalization of eight 32-bit words. Bytes
 * of q0..q7 are spread over all words: for a byte x that occurs
 * at rank i in q[j] (byte x uses bits 8*i to 8*i+7 in q[j]), the bit
 * of rank k in x (0 <= k <= 7) goes to q[k] at rank 8*i+j.
 *
 * This operation is an involution.
 */
// aes_ct_ortho
void ortho(u32* q) {
#define SWAPN(cl, ch, s, x, y)   do { \
        u32 a, b; \
        a = (x); \
        b = (y); \
        (x) = (a & (u32)cl) | ((b & (u32)cl) << (s)); \
        (y) = ((a & (u32)ch) >> (s)) | (b & (u32)ch); \
    } while (0)

#define SWAP2(x, y)   SWAPN(0x55555555, 0xAAAAAAAA, 1, x, y)
#define SWAP4(x, y)   SWAPN(0x33333333, 0xCCCCCCCC, 2, x, y)
#define SWAP8(x, y)   SWAPN(0x0F0F0F0F, 0xF0F0F0F0, 4, x, y)

    SWAP2(q[0], q[1]);
    SWAP2(q[2], q[3]);
    SWAP2(q[4], q[5]);
    SWAP2(q[6], q[7]);

    SWAP4(q[0], q[2]);
    SWAP4(q[1], q[3]);
    SWAP4(q[4], q[6]);
    SWAP4(q[5], q[7]);

    SWAP8(q[0], q[4]);
    SWAP8(q[1], q[5]);
    SWAP8(q[2], q[6]);
    SWAP8(q[3], q[7]);

#undef SWAP8
#undef SWAP4
#undef SWAP2
#undef SWAPN
}

u32 sub_word(u32 x) {
    u32 q[8];
    for (u32 i = 0; i < 8; ++i) {
        q[i] = x;
    }
    ortho(q);
    bitslice_sbox(q);
    ortho(q);
    return q[0];
}

const u8 Rcon[] = {
    0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36
};

/*
 * Base key schedule code. Subkeys are produced in little-endian convention
 * (but not bitsliced). Key length is expressed in bytes.
 */
unsigned aes_keysched_base(u32* skey, const u8* key, usize key_len) {
    unsigned num_rounds;
    int i, j, k, nk, nkf;
    u32 tmp;

    switch (key_len) {
    case 16:
        num_rounds = 10;
        break;
    case 24:
        num_rounds = 12;
        break;
    case 32:
        num_rounds = 14;
        break;
    default:
        return 0;
    }
    nk = static_cast<int>(key_len >> 2);
    nkf = static_cast<int>((num_rounds + 1) << 2);
    for (i = 0; i < nk; ++i) {
        tmp = dec32le(key + (i << 2));
        skey[i] = tmp;
    }
    tmp = skey[(key_len >> 2) - 1];
    for (i = nk, j = 0, k = 0; i < nkf; ++i) {
        if (j == 0) {
            tmp = (tmp << 24) | (tmp >> 8);
            tmp = sub_word(tmp) ^ Rcon[k];
        } else if (nk > 6 && j == 4) {
            tmp = sub_word(tmp);
        }
        tmp ^= skey[i - nk];
        skey[i] = tmp;
        if (++j == nk) {
            j = 0;
            ++k;
        }
    }
    return num_rounds;
}

/*
 * AES key schedule, constant-time version. comp_skey[] is filled with n+1
 * 128-bit subkeys, where n is the number of rounds (10 to 14, depending
 * on key size). The number of rounds is returned. If the key size is
 * invalid (not 16, 24 or 32), then 0 is returned.
 */
// aes_ct_keysched
unsigned ct_keysched(u32* comp_skey, const u8* key, usize key_len) {
    u32 skey[60];
    const unsigned num_rounds = aes_keysched_base(skey, key, key_len);
    if (num_rounds == 0) {
        crypto::secure_zero(skey, sizeof skey);
        return 0;
    }
    for (unsigned u = 0; u <= num_rounds; ++u) {
        u32 q[8];

        q[0] = q[1] = skey[(u << 2) + 0];
        q[2] = q[3] = skey[(u << 2) + 1];
        q[4] = q[5] = skey[(u << 2) + 2];
        q[6] = q[7] = skey[(u << 2) + 3];
        ortho(q);
        comp_skey[(u << 2) + 0] = (q[0] & 0x55555555) | (q[1] & 0xAAAAAAAA);
        comp_skey[(u << 2) + 1] = (q[2] & 0x55555555) | (q[3] & 0xAAAAAAAA);
        comp_skey[(u << 2) + 2] = (q[4] & 0x55555555) | (q[5] & 0xAAAAAAAA);
        comp_skey[(u << 2) + 3] = (q[6] & 0x55555555) | (q[7] & 0xAAAAAAAA);
    }
    crypto::secure_zero(skey, sizeof skey);
    return num_rounds;
}

/*
 * Expand AES subkeys as produced by ct_keysched(), into a larger array
 * suitable for bitslice_encrypt() and bitslice_decrypt().
 */
// aes_ct_skey_expand
void ct_skey_expand(u32* skey, unsigned num_rounds, const u32* comp_skey) {
    const unsigned n = (num_rounds + 1) << 2;
    for (unsigned u = 0, v = 0; u < n; ++u, v += 2) {
        u32 x, y;

        x = y = comp_skey[u];
        x &= 0x55555555;
        skey[v + 0] = x | (x << 1);
        y &= 0xAAAAAAAA;
        skey[v + 1] = y | (y >> 1);
    }
}

inline void add_round_key(u32* q, const u32* sk) {
    q[0] ^= sk[0];
    q[1] ^= sk[1];
    q[2] ^= sk[2];
    q[3] ^= sk[3];
    q[4] ^= sk[4];
    q[5] ^= sk[5];
    q[6] ^= sk[6];
    q[7] ^= sk[7];
}

inline void shift_rows(u32* q) {
    for (u32 i = 0; i < 8; ++i) {
        u32 x;

        x = q[i];
        q[i] = (x & 0x000000FF)
            | ((x & 0x0000FC00) >> 2) | ((x & 0x00000300) << 6)
            | ((x & 0x00F00000) >> 4) | ((x & 0x000F0000) << 4)
            | ((x & 0xC0000000) >> 6) | ((x & 0x3F000000) << 2);
    }
}

inline u32 rotr16(u32 x) {
    return (x << 16) | (x >> 16);
}

inline void mix_columns(u32* q) {
    u32 q0, q1, q2, q3, q4, q5, q6, q7;
    u32 r0, r1, r2, r3, r4, r5, r6, r7;

    q0 = q[0];
    q1 = q[1];
    q2 = q[2];
    q3 = q[3];
    q4 = q[4];
    q5 = q[5];
    q6 = q[6];
    q7 = q[7];
    r0 = (q0 >> 8) | (q0 << 24);
    r1 = (q1 >> 8) | (q1 << 24);
    r2 = (q2 >> 8) | (q2 << 24);
    r3 = (q3 >> 8) | (q3 << 24);
    r4 = (q4 >> 8) | (q4 << 24);
    r5 = (q5 >> 8) | (q5 << 24);
    r6 = (q6 >> 8) | (q6 << 24);
    r7 = (q7 >> 8) | (q7 << 24);

    q[0] = q7 ^ r7 ^ r0 ^ rotr16(q0 ^ r0);
    q[1] = q0 ^ r0 ^ q7 ^ r7 ^ r1 ^ rotr16(q1 ^ r1);
    q[2] = q1 ^ r1 ^ r2 ^ rotr16(q2 ^ r2);
    q[3] = q2 ^ r2 ^ q7 ^ r7 ^ r3 ^ rotr16(q3 ^ r3);
    q[4] = q3 ^ r3 ^ q7 ^ r7 ^ r4 ^ rotr16(q4 ^ r4);
    q[5] = q4 ^ r4 ^ r5 ^ rotr16(q5 ^ r5);
    q[6] = q5 ^ r5 ^ r6 ^ rotr16(q6 ^ r6);
    q[7] = q6 ^ r6 ^ r7 ^ rotr16(q7 ^ r7);
}

/*
 * Compute AES encryption on bitsliced data. Since input is stored on
 * eight 32-bit words, two block encryptions are actually performed
 * in parallel.
 */
// aes_ct_bitslice_encrypt
void bitslice_encrypt(unsigned num_rounds, const u32* skey, u32* q) {
    add_round_key(q, skey);
    for (unsigned u = 1; u < num_rounds; ++u) {
        bitslice_sbox(q);
        shift_rows(q);
        mix_columns(q);
        add_round_key(q, skey + (u << 3));
    }
    bitslice_sbox(q);
    shift_rows(q);
    add_round_key(q, skey + (num_rounds << 3));
}

/*
 * Like bitslice_sbox(), but for the inverse S-box.
 */
// aes_ct_bitslice_invSbox
void bitslice_inv_sbox(u32* q) {
    /*
     * AES S-box is:
     *   S(x) = A(I(x)) ^ 0x63
     * where I() is inversion in GF(256), and A() is a linear
     * transform (0 is formally defined to be its own inverse).
     * Since inversion is an involution, the inverse S-box can be
     * computed from the S-box as:
     *   iS(x) = B(S(B(x ^ 0x63)) ^ 0x63)
     * where B() is the inverse of A().
     */
    u32 q0, q1, q2, q3, q4, q5, q6, q7;

    q0 = ~q[0];
    q1 = ~q[1];
    q2 = q[2];
    q3 = q[3];
    q4 = q[4];
    q5 = ~q[5];
    q6 = ~q[6];
    q7 = q[7];
    q[7] = q1 ^ q4 ^ q6;
    q[6] = q0 ^ q3 ^ q5;
    q[5] = q7 ^ q2 ^ q4;
    q[4] = q6 ^ q1 ^ q3;
    q[3] = q5 ^ q0 ^ q2;
    q[2] = q4 ^ q7 ^ q1;
    q[1] = q3 ^ q6 ^ q0;
    q[0] = q2 ^ q5 ^ q7;

    bitslice_sbox(q);

    q0 = ~q[0];
    q1 = ~q[1];
    q2 = q[2];
    q3 = q[3];
    q4 = q[4];
    q5 = ~q[5];
    q6 = ~q[6];
    q7 = q[7];
    q[7] = q1 ^ q4 ^ q6;
    q[6] = q0 ^ q3 ^ q5;
    q[5] = q7 ^ q2 ^ q4;
    q[4] = q6 ^ q1 ^ q3;
    q[3] = q5 ^ q0 ^ q2;
    q[2] = q4 ^ q7 ^ q1;
    q[1] = q3 ^ q6 ^ q0;
    q[0] = q2 ^ q5 ^ q7;
}

inline void inv_shift_rows(u32* q) {
    for (u32 i = 0; i < 8; ++i) {
        u32 x;

        x = q[i];
        q[i] = (x & 0x000000FF)
            | ((x & 0x00003F00) << 2) | ((x & 0x0000C000) >> 6)
            | ((x & 0x000F0000) << 4) | ((x & 0x00F00000) >> 4)
            | ((x & 0x03000000) << 6) | ((x & 0xFC000000) >> 2);
    }
}

inline void inv_mix_columns(u32* q) {
    u32 q0, q1, q2, q3, q4, q5, q6, q7;
    u32 r0, r1, r2, r3, r4, r5, r6, r7;

    q0 = q[0];
    q1 = q[1];
    q2 = q[2];
    q3 = q[3];
    q4 = q[4];
    q5 = q[5];
    q6 = q[6];
    q7 = q[7];
    r0 = (q0 >> 8) | (q0 << 24);
    r1 = (q1 >> 8) | (q1 << 24);
    r2 = (q2 >> 8) | (q2 << 24);
    r3 = (q3 >> 8) | (q3 << 24);
    r4 = (q4 >> 8) | (q4 << 24);
    r5 = (q5 >> 8) | (q5 << 24);
    r6 = (q6 >> 8) | (q6 << 24);
    r7 = (q7 >> 8) | (q7 << 24);

    q[0] = q5 ^ q6 ^ q7 ^ r0 ^ r5 ^ r7 ^ rotr16(q0 ^ q5 ^ q6 ^ r0 ^ r5);
    q[1] = q0 ^ q5 ^ r0 ^ r1 ^ r5 ^ r6 ^ r7 ^ rotr16(q1 ^ q5 ^ q7 ^ r1 ^ r5 ^ r6);
    q[2] = q0 ^ q1 ^ q6 ^ r1 ^ r2 ^ r6 ^ r7 ^ rotr16(q0 ^ q2 ^ q6 ^ r2 ^ r6 ^ r7);
    q[3] = q0 ^ q1 ^ q2 ^ q5 ^ q6 ^ r0 ^ r2 ^ r3 ^ r5 ^
           rotr16(q0 ^ q1 ^ q3 ^ q5 ^ q6 ^ q7 ^ r0 ^ r3 ^ r5 ^ r7);
    q[4] = q1 ^ q2 ^ q3 ^ q5 ^ r1 ^ r3 ^ r4 ^ r5 ^ r6 ^ r7 ^
           rotr16(q1 ^ q2 ^ q4 ^ q5 ^ q7 ^ r1 ^ r4 ^ r5 ^ r6);
    q[5] = q2 ^ q3 ^ q4 ^ q6 ^ r2 ^ r4 ^ r5 ^ r6 ^ r7 ^
           rotr16(q2 ^ q3 ^ q5 ^ q6 ^ r2 ^ r5 ^ r6 ^ r7);
    q[6] = q3 ^ q4 ^ q5 ^ q7 ^ r3 ^ r5 ^ r6 ^ r7 ^
           rotr16(q3 ^ q4 ^ q6 ^ q7 ^ r3 ^ r6 ^ r7);
    q[7] = q4 ^ q5 ^ q6 ^ r4 ^ r6 ^ r7 ^ rotr16(q4 ^ q5 ^ q7 ^ r4 ^ r7);
}

/*
 * Compute AES decryption on bitsliced data. Since input is stored on
 * eight 32-bit words, two block decryptions are actually performed
 * in parallel.
 */
// aes_ct_bitslice_decrypt
void bitslice_decrypt(unsigned num_rounds, const u32* skey, u32* q) {
    add_round_key(q, skey + (num_rounds << 3));
    for (unsigned u = num_rounds - 1; u > 0; --u) {
        inv_shift_rows(q);
        bitslice_inv_sbox(q);
        add_round_key(q, skey + (u << 3));
        inv_mix_columns(q);
    }
    inv_shift_rows(q);
    bitslice_inv_sbox(q);
    add_round_key(q, skey);
}

}

namespace hombre::crypto {

void Aes128::set_key(const u8 (&key)[16]) {
    wipe();
    u32 comp[60] = {};
    ct_keysched(comp, key, sizeof key);
    ct_skey_expand(skey_, kRounds, comp);
    crypto::secure_zero(comp, sizeof comp);
}

void Aes128::encrypt(const u8* in16, u8* out16) const {
    u32 q[8];

    q[0] = dec32le(in16);
    q[2] = dec32le(in16 + 4);
    q[4] = dec32le(in16 + 8);
    q[6] = dec32le(in16 + 12);
    q[1] = 0;
    q[3] = 0;
    q[5] = 0;
    q[7] = 0;
    ortho(q);
    bitslice_encrypt(kRounds, skey_, q);
    ortho(q);
    enc32le(out16, q[0]);
    enc32le(out16 + 4, q[2]);
    enc32le(out16 + 8, q[4]);
    enc32le(out16 + 12, q[6]);
}

void Aes128::encrypt2(const u8* in_a, const u8* in_b, u8* out_a, u8* out_b) const {
    u32 q[8];

    q[0] = dec32le(in_a);
    q[1] = dec32le(in_b);
    q[2] = dec32le(in_a + 4);
    q[3] = dec32le(in_b + 4);
    q[4] = dec32le(in_a + 8);
    q[5] = dec32le(in_b + 8);
    q[6] = dec32le(in_a + 12);
    q[7] = dec32le(in_b + 12);
    ortho(q);
    bitslice_encrypt(kRounds, skey_, q);
    ortho(q);
    enc32le(out_a, q[0]);
    enc32le(out_b, q[1]);
    enc32le(out_a + 4, q[2]);
    enc32le(out_b + 4, q[3]);
    enc32le(out_a + 8, q[4]);
    enc32le(out_b + 8, q[5]);
    enc32le(out_a + 12, q[6]);
    enc32le(out_b + 12, q[7]);
}

void Aes128::decrypt(const u8* in16, u8* out16) const {
    u32 q[8];

    q[0] = dec32le(in16);
    q[2] = dec32le(in16 + 4);
    q[4] = dec32le(in16 + 8);
    q[6] = dec32le(in16 + 12);
    q[1] = 0;
    q[3] = 0;
    q[5] = 0;
    q[7] = 0;
    ortho(q);
    bitslice_decrypt(kRounds, skey_, q);
    ortho(q);
    enc32le(out16, q[0]);
    enc32le(out16 + 4, q[2]);
    enc32le(out16 + 8, q[4]);
    enc32le(out16 + 12, q[6]);
}

void Aes128::wipe() {
    crypto::secure_zero(skey_, sizeof skey_);
}

}
