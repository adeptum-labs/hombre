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

#include "iwx_dma.hpp"

#include <cstddef>
#include <cstring>

namespace {

using namespace hombre;
using namespace hombre::net::iwx;

constexpr u32 kMaxFirmwarePages = 512;
constexpr u32 kMinFetchChunk = 64;
constexpr u32 kFetchChunkShift = 12;

}

namespace hombre::net::iwx {

FwLayout fw_layout(const FwInfo& info) {
    FwLayout layout{};
    if (info.lmac_count > 16 || info.umac_count > 16 || info.paging_count > 64) {
        return layout;
    }
    u32 pages = 0;
    const auto place = [&pages](u32 bytes, u32& offset) -> bool {
        offset = pages * kPageBytes;
        const u64 needed = (static_cast<u64>(bytes) + kPageBytes - 1) / kPageBytes;
        if (static_cast<u64>(pages) + needed > kMaxFirmwarePages) {
            return false;
        }
        pages += static_cast<u32>(needed);
        return true;
    };
    for (u32 i = 0; i < info.lmac_count; ++i) {
        if (!place(info.lmac[i].bytes, layout.lmac[i])) {
            return FwLayout{};
        }
    }
    for (u32 i = 0; i < info.umac_count; ++i) {
        if (!place(info.umac[i].bytes, layout.umac[i])) {
            return FwLayout{};
        }
    }
    for (u32 i = 0; i < info.paging_count; ++i) {
        if (!place(info.paging[i].bytes, layout.paging[i])) {
            return FwLayout{};
        }
    }
    layout.pages = pages;
    layout.valid = true;
    return layout;
}

u64 DmaBlock::phys_of(const void* p) const {
    if (virt == nullptr) {
        return 0;
    }
    const usize base = reinterpret_cast<usize>(virt);
    const usize at = reinterpret_cast<usize>(p);
    if (at < base || at - base > bytes) {
        return 0;
    }
    return phys + static_cast<u64>(at - base);
}

bool DmaBlock::contains(u64 address, u64 length) const {
    if (address < phys) {
        return false;
    }
    const u64 offset = address - phys;
    return offset <= bytes && length <= bytes - offset;
}

void fill_context_info(context_info& out, u16 hw_rev, const DmaBlock& rings,
                       const RingLayout& layout, const DmaBlock& fw,
                       const FwLayout& fw_sections, const FwInfo& info) {
    out = context_info{};
    out.version.version = 0;
    out.version.mac_id = hw_rev;
    out.version.size = static_cast<u16>(sizeof(context_info) / sizeof(u32));
    out.control.control_flags =
        kCtxtInfoTfdFormatLong |
        (rx_queue_cb_size(kMqRxTableSize) << kCtxtInfoRbCbSizePos) |
        (kCtxtInfoRbSize4k << kCtxtInfoRbSizePos);
    out.rbd_cfg.free_rbd_addr = rings.phys + layout.rx_free_ring;
    out.rbd_cfg.used_rbd_addr = rings.phys + layout.rx_used_ring;
    out.rbd_cfg.status_wr_ptr = rings.phys + layout.rx_used_ring + kRxStatusOffset;
    out.hcmd_cfg.cmd_queue_addr = rings.phys + layout.queue0_tfd;
    out.hcmd_cfg.cmd_queue_size = static_cast<u8>(tfd_queue_cb_size(kTxRingCount));
    if (!fw_sections.valid) {
        return;
    }
    for (u32 i = 0; i < info.lmac_count && i < 16; ++i) {
        out.dram.lmac_img[i] = fw.phys + fw_sections.lmac[i];
    }
    for (u32 i = 0; i < info.umac_count && i < 16; ++i) {
        out.dram.umac_img[i] = fw.phys + fw_sections.umac[i];
    }
    for (u32 i = 0; i < info.paging_count && i < 64; ++i) {
        out.dram.virtual_img[i] = fw.phys + fw_sections.paging[i];
    }
}

u32 copy_sections(const u8* file, const FwInfo& info, const FwLayout& layout,
                  u8* fw_virt, u32 first_byte, u32 max_bytes) {
    if (file == nullptr || fw_virt == nullptr || !layout.valid || max_bytes == 0) {
        return 0;
    }
    u64 logical = 0;
    u32 copied = 0;
    const auto visit = [&](const FwSection& section, u32 offset) {
        if (copied >= max_bytes) {
            return;
        }
        const u64 end = logical + section.bytes;
        if (first_byte < end) {
            const u32 local = first_byte > logical ? static_cast<u32>(first_byte - logical) : 0;
            u32 take = section.bytes - local;
            const u32 room = max_bytes - copied;
            if (take > room) {
                take = room;
            }
            if (take != 0) {
                std::memcpy(fw_virt + offset + local, file + section.file_offset + local, take);
                copied += take;
            }
        }
        logical = end;
    };
    for (u32 i = 0; i < info.lmac_count && i < 16; ++i) {
        visit(info.lmac[i], layout.lmac[i]);
    }
    for (u32 i = 0; i < info.umac_count && i < 16; ++i) {
        visit(info.umac[i], layout.umac[i]);
    }
    for (u32 i = 0; i < info.paging_count && i < 64; ++i) {
        visit(info.paging[i], layout.paging[i]);
    }
    return copied;
}

u64 free_rbd(u64 phys, u32 idx) {
    return phys | (idx & 0xfffu);
}

u16 bc_entry(u32 bytes, u32 num_tbs) {
    const u32 filled = static_cast<u32>(offsetof(tfh_tfd, tbs)) +
                       num_tbs * static_cast<u32>(sizeof(tfh_tb));
    const u32 chunks = (filled + kMinFetchChunk - 1) / kMinFetchChunk - 1;
    const u32 words = bytes / 4u + (bytes % 4u != 0 ? 1u : 0u);
    return static_cast<u16>(words | (chunks << kFetchChunkShift));
}

void set_tb(tfh_tfd& tfd, u32 n, u64 phys, u16 len) {
    if (n >= kTfhNumTbs) {
        return;
    }
    tfd.tbs[n].tb_len = len;
    tfd.tbs[n].addr = phys;
}

}
