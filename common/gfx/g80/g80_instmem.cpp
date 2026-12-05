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

#include "g80_instmem.hpp"

namespace hombre::gfx::g80 {

u32 InstanceWriter::get(u32 offset) const {
    return bus_.rd32(bus_.ctx, kPraminBase + offset);
}

void InstanceWriter::put(u32 offset, u32 value) const {
    bus_.wr32(bus_.ctx, kPraminBase + offset, value);
}

void InstanceWriter::put_object(u32 offset, const G80DmaObject& object) const {
    for (u32 i = 0; i < kDmaObjectWords; ++i) {
        put(offset + i * 4, object.word[i]);
    }
}

void InstanceWriter::put_handle(u32 slot, u32 handle, u32 context) const {
    put(kRamhtOffset + slot * 8, handle);
    put(kRamhtOffset + slot * 8 + 4, context);
}

void InstanceWriter::clear() const {
    for (u32 offset = 0; offset < kChannelBytes; offset += 4) {
        put(offset, 0);
    }
}

void InstanceWriter::write() const {
    put(0x0000, 1);
    put(0x0004, static_cast<u32>((page_ + kRamfcOffset) >> 8));
    put_object(0x0020, g80_context_object(page_));
    put_object(kNullObjectOffset, g80_null_object());
    put_object(kPushBufferObjectOffset, g80_push_buffer_object(page_));
    put_object(kVramObjectOffset, g80_vram_object(vram_dma_limit_));
    put_object(kNotifierObjectOffset, g80_notifier_object(page_));
    put_object(k2DObjectOffset, g80_2d_object());

    struct Entry {
        u32 handle;
        u32 engine;
        u32 object;
    };
    const Entry entries[] = {
        {kHandleNull, 1, kNullObjectOffset},
        {kHandlePushBuffer, 0, kPushBufferObjectOffset},
        {kHandle2D, 1, k2DObjectOffset},
        {kHandleVram, 1, kVramObjectOffset},
        {kHandleNotifier, 0, kNotifierObjectOffset},
    };
    constexpr u32 kEntryCount = sizeof entries / sizeof entries[0];
    u32 used[kEntryCount] = {};
    u32 written = 0;
    for (const Entry& entry : entries) {
        u32 slot = ramht_slot(entry.handle);
        for (;;) {
            bool taken = false;
            for (u32 i = 0; i < written; ++i) {
                taken = taken || used[i] == slot;
            }
            if (!taken) {
                break;
            }
            slot = (slot + 1) & (kRamhtEntries - 1);
        }
        used[written++] = slot;
        put_handle(slot, entry.handle, ramht_context(entry.engine, entry.object));
    }
}

bool InstanceWriter::verify() const {
    if (get(0x0020) != g80_context_object(page_).word[0]) {
        return false;
    }
    if (get(k2DObjectOffset) != g80_2d_object().word[0]) {
        return false;
    }
    return get(kRamhtOffset + ramht_slot(kHandle2D) * 8) == kHandle2D;
}

}
