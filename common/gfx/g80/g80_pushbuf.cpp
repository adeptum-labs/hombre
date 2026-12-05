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

#include "g80_pushbuf.hpp"

#include "../../log.hpp"
#include "g80_layout.hpp"
#include "g80_regs.hpp"

namespace hombre::gfx::g80 {

namespace {

constexpr u32 kGraphError = kPgraphIntrIllegalMethod | kPgraphIntrIllegalClass |
                            kPgraphIntrContextSwitch | kPgraphIntrDataError |
                            kPgraphIntrTrap;
constexpr u32 kFifoError = kPfifoIntrCacheError | kPfifoIntrDmaPusher;
constexpr const char* kFlushTimeout = "flush timeout";

}

const char* g80_fault(const G80Bus& bus) {
    if (bus.rd32 == nullptr) {
        return "no bus";
    }
    if (bus.rd32(bus.ctx, kPmcBoot0) == 0xffffffff) {
        return "device gone";
    }
    if ((bus.rd32(bus.ctx, kPgraphIntr) & kGraphError) != 0) {
        return "graphics error";
    }
    if ((bus.rd32(bus.ctx, kPfifoIntr) & kFifoError) != 0) {
        return "fifo error";
    }
    if ((bus.rd32(bus.ctx, kPfifoCacheDmaState) & kPfifoCacheDmaStateError) != 0) {
        return "dma error";
    }
    return nullptr;
}

void PushBuffer::reset(const G80Bus& bus, volatile u8* page_cpu) {
    bus_ = bus;
    ring_ = page_cpu == nullptr ? nullptr
                                : reinterpret_cast<volatile u32*>(page_cpu + kPushBufferOffset);
    cur_ = 0;
    put_ = 0;
    wraps_ = 0;
    flushing_ = true;
    fault_ = nullptr;
    if (ring_ == nullptr || bus_.rd32 == nullptr || bus_.wr32 == nullptr ||
        bus_.now_us == nullptr) {
        faulted("no ring");
    }
}

u32 PushBuffer::get() const {
    return bus_.rd32(bus_.ctx, kPfifoUserDmaGet) / 4;
}

u64 PushBuffer::now() const {
    return bus_.now_us == nullptr ? 0 : bus_.now_us(bus_.ctx);
}

bool PushBuffer::faulted(const char* reason) {
    if (fault_ == nullptr) {
        fault_ = reason;
    }
    return false;
}

bool PushBuffer::emit(u32 header, const u32* values, u32 count) {
    if (fault_ != nullptr) {
        return false;
    }
    if (count == 0 || count > kMaxMethodWords) {
        return faulted("method words");
    }
    if (!reserve(count + 1)) {
        return false;
    }
    ring_[cur_++] = header;
    for (u32 i = 0; i < count; ++i) {
        ring_[cur_++] = values[i];
    }
    return true;
}

bool PushBuffer::method(u32 method, u32 value) {
    if ((method & ~0x1fffu) != 0) {
        return faulted("method offset");
    }
    return emit(g80_header(method, 1), &value, 1);
}

bool PushBuffer::methods(u32 method, const u32* values, u32 count) {
    if ((method & ~0x1fffu) != 0 || count > kMaxMethodWords) {
        return faulted("method block");
    }
    return emit(g80_header(method, count), values, count);
}

bool PushBuffer::data(u32 method, const u32* values, u32 count) {
    if ((method & ~0x1fffu) != 0 || count > kMaxMethodWords) {
        return faulted("data block");
    }
    return emit(g80_noninc_header(method, count), values, count);
}

bool PushBuffer::reserve(u32 words) {
    if (fault_ != nullptr) {
        return false;
    }
    if (ring_ == nullptr) {
        return faulted("no ring");
    }
    if (words == 0 || words > kCapacity / 4) {
        return faulted("reserve size");
    }

    // The command and the jump that may follow it stay clear of the last
    // two words.
    if (cur_ + words + 1 <= kUsable) {
        const u32 at = get();
        if (at <= cur_ || at - cur_ - 1 >= words) {
            return true;
        }
        // The engine is behind cur in the ring. After a wrap it may sit at
        // the jump with nothing queued, so hand it the pending words first.
        if (cur_ != put_ && !kick()) {
            return false;
        }
        const u64 start = now();
        u32 polls = 0;
        for (;;) {
            const u32 again = get();
            if (again <= cur_ || again - cur_ - 1 >= words) {
                return true;
            }
            const char* why = poll(polls, start, "space timeout");
            if (why != nullptr) {
                return faulted(why);
            }
        }
    }

    if (!kick()) {
        return false;
    }
    const u64 start = now();
    u32 polls = 0;
    while (get() != put_) {
        const char* why = poll(polls, start, "drain timeout");
        if (why != nullptr) {
            return faulted(why);
        }
    }
    ring_[put_] = g80_jump(0);
    cur_ = 0;
    ++wraps_;
    return true;
}

const char* PushBuffer::poll(u32& polls, u64 start, const char* timeout) const {
    if ((++polls & 63) == 0) {
        const char* why = g80_fault(bus_);
        if (why != nullptr) {
            return why;
        }
    }
    if (polls >= kMaxPolls || now() - start >= kTimeoutUs) {
        return timeout;
    }
    return nullptr;
}

bool PushBuffer::kick() {
    if (fault_ != nullptr) {
        return false;
    }
    if (ring_ == nullptr || bus_.wr32 == nullptr) {
        return faulted("no ring");
    }
    if (bus_.wc_barrier != nullptr) {
        bus_.wc_barrier(bus_.ctx);
    }
    if (flushing_) {
        bus_.wr32(bus_.ctx, kPfifoFlush, kPfifoFlushTrigger);
        const u64 start = now();
        u32 polls = 0;
        while ((bus_.rd32(bus_.ctx, kPfifoFlush) & kPfifoFlushBusy) != 0) {
            const char* why = poll(polls, start, kFlushTimeout);
            if (why == kFlushTimeout) {
                flushing_ = false;
                LogLine line;
                line.text("g80: bar flush stays busy (").hex(bus_.rd32(bus_.ctx, kPfifoFlush));
                line.text("), no more flushes").send();
                break;
            }
            if (why != nullptr) {
                return faulted(why);
            }
        }
    }
    bus_.wr32(bus_.ctx, kPfifoUserDmaPut, cur_ * 4);
    put_ = cur_;
    return true;
}

}
