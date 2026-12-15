/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC AND BSD-3-Clause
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
 * Ported from OpenBSD sys/dev/pci/if_iwx.c 1.230, if_iwxreg.h 1.75 and
 * if_iwxvar.h 1.50.
 *
 * Copyright (c) 2014, 2016 genua gmbh <info@genua.de>
 *   Author: Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2014 Fixup Software Ltd.
 * Copyright (c) 2017, 2019, 2020 Stefan Sperling <stsp@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * Based on BSD-licensed source modules in the Linux iwlwifi driver,
 * which were used as the reference documentation for this implementation.
 *
 ******************************************************************************
 *
 * This file is provided under a dual BSD/GPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 *
 * GPL LICENSE SUMMARY
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of version 2 of the GNU General Public License as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * BSD LICENSE
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *  * Neither the name Intel Corporation nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *****************************************************************************
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#pragma once

#include "../types.hpp"
#include "iwx_fw.hpp"
#include "iwx_regs.hpp"

namespace hombre::net::iwx {

inline constexpr u32 kPageBytes = 4096;
inline constexpr u32 kRxStatusOffset = 2048;
inline constexpr u32 kTxPayloadBytes = 2400;
inline constexpr u32 kFrameQueueSlots = 32;

struct RingLayout {
    u32 context_info = 0;
    u32 rx_free_ring = 0;
    u32 rx_used_ring = 0;
    u32 rx_buffers = 0;
    u32 queue0_tfd = 0;
    u32 queue0_slots = 0;
    u32 large_command = 0;
    u32 queue1_tfd = 0;
    u32 queue1_bc = 0;
    u32 queue1_slots = 0;
    u32 queue1_payload = 0;
    u32 frame_queue = 0;
    u32 pages = 0;
};

constexpr u32 pages_for(u32 bytes) {
    return bytes == 0 ? 0 : (bytes - 1) / kPageBytes + 1;
}

constexpr RingLayout ring_layout() {
    RingLayout layout{};
    u32 page = 0;
    layout.context_info = page * kPageBytes;
    page += pages_for(static_cast<u32>(sizeof(context_info)));
    layout.rx_free_ring = page * kPageBytes;
    page += pages_for(kRxMqRingCount * static_cast<u32>(sizeof(u64)));
    layout.rx_used_ring = page * kPageBytes;
    page += pages_for(kRxStatusOffset + static_cast<u32>(sizeof(rb_status)));
    layout.rx_buffers = page * kPageBytes;
    page += kRxMqRingCount * pages_for(kRbufSize);
    layout.queue0_tfd = page * kPageBytes;
    page += pages_for(kTxRingCount * static_cast<u32>(sizeof(tfh_tfd)));
    layout.queue0_slots = page * kPageBytes;
    page += pages_for(kTxRingCount * static_cast<u32>(sizeof(device_cmd)));
    layout.large_command = page * kPageBytes;
    page += 1;
    layout.queue1_tfd = page * kPageBytes;
    page += pages_for(kTxRingCount * static_cast<u32>(sizeof(tfh_tfd)));
    layout.queue1_bc = page * kPageBytes;
    page += pages_for(static_cast<u32>(sizeof(agn_scd_bc_tbl)));
    layout.queue1_slots = page * kPageBytes;
    page += pages_for(kTxRingCount * static_cast<u32>(sizeof(device_cmd)));
    layout.queue1_payload = page * kPageBytes;
    page += pages_for(kTxRingCount * kTxPayloadBytes);
    layout.frame_queue = page * kPageBytes;
    page += pages_for(kFrameQueueSlots * kTxPayloadBytes);
    layout.pages = page;
    return layout;
}

struct FwLayout {
    u32 lmac[16]{};
    u32 umac[16]{};
    u32 paging[64]{};
    u32 pages = 0;
    bool valid = false;
};

// Places each firmware section on its own page run, or leaves it invalid
// when more than 512 pages are needed.
FwLayout fw_layout(const FwInfo& info);

struct DmaBlock {
    u8* virt;
    u64 phys;
    u64 bytes;

    u64 phys_of(const void* p) const;
    bool contains(u64 address, u64 length) const;
};

void fill_context_info(context_info& out, u16 hw_rev, const DmaBlock& rings,
                       const RingLayout& layout, const DmaBlock& fw,
                       const FwLayout& fw_sections, const FwInfo& info);
// Copies at most max_bytes of the section payloads, concatenated in layout
// order and starting at first_byte, into the runs the layout names.
u32 copy_sections(const u8* file, const FwInfo& info, const FwLayout& layout,
                  u8* fw_virt, u32 first_byte, u32 max_bytes);
u64 free_rbd(u64 phys, u32 idx);
u16 bc_entry(u32 bytes, u32 num_tbs);
void set_tb(tfh_tfd& tfd, u32 n, u64 phys, u16 len);

}
