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

#include "check.hpp"
#include "gfx/g80/g80_layout.hpp"

using namespace hombre;
using namespace hombre::gfx::g80;

namespace {

constexpr G80Probe probe(u32 chipset, u64 vram, u64 bar1, bool direct, u32 target,
                         u64 object_base, bool remapped, u64 vbios, u64 reserve, u64 fb,
                         u64 fb_bytes) {
    return G80Probe{chipset, vram, bar1, direct, target, object_base, remapped, vbios, reserve,
                    fb,      fb_bytes};
}

constexpr G80Probe kBig = probe(0x84, 512 * kMib, 256 * kMib, true, 1, 0, false, 0, 0, 0, 0);
constexpr G80Layout kBigLayout = g80_layout(kBig);

static_assert(kPageBytes == 2 * kMib);
static_assert(kChanOffset + kChannelBytes == kNotifierOffset);
static_assert(kNotifierOffset + 0x10 <= kPushBufferOffset);
static_assert(kPushBufferOffset + kPushBufferBytes == kScratchOffset);
static_assert(kScratchOffset + kScratchBytes == kPageBytes);
static_assert(kBigLayout.usable);
static_assert(kBigLayout.page == 254 * kMib);
static_assert(kBigLayout.cpu_limit == 256 * kMib);
static_assert(kBigLayout.window_end == 254 * kMib);
static_assert(kBigLayout.vram_dma_limit == 256 * kMib - 1);

static_assert(ramht_slot(0x00000000) == 0x000);
static_assert(ramht_slot(0x80000011) == 0x091);
static_assert(ramht_slot(0x80000012) == 0x092);
static_assert(ramht_slot(0x80000013) == 0x093);
static_assert(ramht_slot(0x80000014) == 0x094);
static_assert(ramht_slot(0xffffffff) == 0x0ff);

static_assert(ramht_context(1, kNullObjectOffset) == 0x00100700);
static_assert(ramht_context(0, kPushBufferObjectOffset) == 0x00000702);
static_assert(ramht_context(1, k2DObjectOffset) == 0x00100708);
static_assert(ramht_context(1, kVramObjectOffset) == 0x00100704);
static_assert(ramht_context(0, kNotifierObjectOffset) == 0x00000706);

void direct_layout() {
    CHECK(kBigLayout.usable);
    CHECK_EQ(static_cast<u32>(kBigLayout.refusal), static_cast<u32>(G80Refusal::None));
    CHECK_EQ(kBigLayout.page, 254 * kMib);
    CHECK_EQ(kBigLayout.window_start, 0u);
    CHECK_EQ(kBigLayout.window_end, 254 * kMib);
    CHECK_EQ(kBigLayout.vram_dma_limit, 256 * kMib - 1);
}

void firmware_and_bar1_clamp_the_page() {
    const G80Layout vram_clamped = g80_layout(probe(0x84, 64 * kMib, 128 * kMib, true, 1, 0,
                                                    false, 0, 0, 0, 0));
    CHECK(vram_clamped.usable);
    CHECK_EQ(vram_clamped.cpu_limit, 62 * kMib);
    CHECK_EQ(vram_clamped.page, 60 * kMib);

    const G80Layout vbios_clamped = g80_layout(probe(0x84, 64 * kMib, 128 * kMib, true, 1, 0,
                                                     false, 60 * kMib, 0, 0, 0));
    CHECK(vbios_clamped.usable);
    CHECK_EQ(vbios_clamped.cpu_limit, 60 * kMib);
    CHECK_EQ(vbios_clamped.page, 58 * kMib);

    const G80Layout indirect = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 1,
                                                16 * kMib, false, 0, 0, 0, 0));
    CHECK(indirect.usable);
    CHECK_EQ(indirect.cpu_limit, 48 * kMib);
    CHECK_EQ(indirect.page, 46 * kMib);

    const G80Layout reserved = g80_layout(probe(0x84, 512 * kMib, 256 * kMib, true, 1, 0,
                                                false, 0, 16 * kMib, 0, 0));
    CHECK(reserved.usable);
    CHECK_EQ(reserved.window_start, 16 * kMib);
    CHECK_EQ(reserved.window_end, 254 * kMib);

    const G80Layout clamped = g80_layout(probe(0x84, 512 * kMib, 1024 * kMib, true, 1, 0,
                                               false, 0, 0, 0, 0));
    CHECK(clamped.usable);
    CHECK_EQ(clamped.page, 254 * kMib);
}

void refusals() {
    CHECK(!g80_layout(probe(0x50, 64 * kMib, 64 * kMib, true, 1, 0, false, 0, 0, 0, 0)).usable);
    CHECK_EQ(static_cast<u32>(
                 g80_layout(probe(0x83, 64 * kMib, 64 * kMib, true, 1, 0, false, 0, 0, 0, 0))
                     .refusal),
             static_cast<u32>(G80Refusal::Chipset));

    const G80Layout paged = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 0, 0, false, 0,
                                             0, 0, 0));
    CHECK(!paged.usable);
    CHECK_EQ(static_cast<u32>(paged.refusal), static_cast<u32>(G80Refusal::Bar1));

    const G80Layout not_vram = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 2, 0, false,
                                                0, 0, 0, 0));
    CHECK(!not_vram.usable);
    CHECK_EQ(static_cast<u32>(not_vram.refusal), static_cast<u32>(G80Refusal::Bar1));

    const G80Layout remapped = g80_layout(probe(0x84, 64 * kMib, 64 * kMib, true, 1, 0, true, 0,
                                                0, 0, 0));
    CHECK(!remapped.usable);
    CHECK_EQ(static_cast<u32>(remapped.refusal), static_cast<u32>(G80Refusal::Remap));

    const G80Layout overlapping = g80_layout(probe(0x84, 64 * kMib, 64 * kMib, true, 1, 0,
                                                   false, 0, 0, 60 * kMib, kMib));
    CHECK(!overlapping.usable);
    CHECK_EQ(static_cast<u32>(overlapping.refusal),
             static_cast<u32>(G80Refusal::Framebuffer));

    const G80Layout tiny =
        g80_layout(probe(0x84, 2 * kMib, 2 * kMib, true, 1, 0, false, 0, 0, 0, 0));
    CHECK(!tiny.usable);
    CHECK_EQ(static_cast<u32>(tiny.refusal), static_cast<u32>(G80Refusal::Memory));
}

void dma_object_base_bounds_the_page() {
    const G80Layout above = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 1, 62 * kMib,
                                             false, 0, 0, 0, 0));
    CHECK(!above.usable);
    CHECK_EQ(static_cast<u32>(above.refusal), static_cast<u32>(G80Refusal::Memory));

    const G80Layout just = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 1, 60 * kMib,
                                            false, 0, 0, 0, 0));
    CHECK(just.usable);
    CHECK_EQ(just.page, 60 * kMib);
    CHECK_EQ(just.window_start, 60 * kMib);
    CHECK_EQ(just.window_end, 60 * kMib);

    const G80Layout window = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 1, 16 * kMib,
                                              false, 0, 0, 0, 0));
    CHECK(window.usable);
    CHECK_EQ(window.window_start, 16 * kMib);
    CHECK_EQ(window.window_end, 46 * kMib);

    const G80Layout reserved = g80_layout(probe(0x84, 64 * kMib, 32 * kMib, false, 1, 16 * kMib,
                                                false, 0, 20 * kMib, 0, 0));
    CHECK(reserved.usable);
    CHECK_EQ(reserved.window_start, 20 * kMib);
}

void dma_object_words() {
    constexpr u64 kChan = 0x0fe00000;  // 254 MiB
    constexpr u64 kLimit = 0x0fffffff;  // 256 MiB - 1

    const G80DmaObject context = g80_context_object(kChan);
    CHECK_EQ(context.word[0], 0x00190002u);
    CHECK_EQ(context.word[1], static_cast<u32>(kChan + 0x7ffff));
    CHECK_EQ(context.word[2], static_cast<u32>(kChan + kContextOffset));
    CHECK_EQ(context.word[3], 0u);
    CHECK_EQ(context.word[4], 0u);
    CHECK_EQ(context.word[5], 0x00010000u);

    const G80DmaObject null = g80_null_object();
    CHECK_EQ(null.word[0], 0x00190030u);
    CHECK_EQ(null.word[1], 0u);
    CHECK_EQ(null.word[2], 0u);
    CHECK_EQ(null.word[5], 0x00010000u);

    const G80DmaObject push = g80_push_buffer_object(kChan);
    CHECK_EQ(push.word[0], 0x0019003du);
    CHECK_EQ(push.word[1], static_cast<u32>(kChan + kPushBufferOffset + kPushBufferBytes - 1));
    CHECK_EQ(push.word[2], static_cast<u32>(kChan + kPushBufferOffset));
    CHECK_EQ(push.word[5], 0x00010000u);

    const G80DmaObject vram = g80_vram_object(kLimit);
    CHECK_EQ(vram.word[0], 0x0019003du);
    CHECK_EQ(vram.word[1], static_cast<u32>(kLimit));
    CHECK_EQ(vram.word[2], 0u);

    const G80DmaObject notifier = g80_notifier_object(kChan);
    CHECK_EQ(notifier.word[0], 0x0019003du);
    CHECK_EQ(notifier.word[1], static_cast<u32>(kChan + kNotifierOffset + 0xf));
    CHECK_EQ(notifier.word[2], static_cast<u32>(kChan + kNotifierOffset));

    const G80DmaObject twod = g80_2d_object();
    CHECK_EQ(twod.word[0], 0x0000502du);
    CHECK_EQ(twod.word[1], 0u);
    CHECK_EQ(twod.word[2], 0u);
    CHECK_EQ(twod.word[3], 0u);
    CHECK_EQ(twod.word[4], 0u);
    CHECK_EQ(twod.word[5], 0x00010000u);
}

void handle_slots() {
    CHECK_EQ(ramht_slot(0x00000000), 0x000u);
    CHECK_EQ(ramht_slot(0x80000011), 0x091u);
    CHECK_EQ(ramht_slot(0x80000012), 0x092u);
    CHECK_EQ(ramht_slot(0x80000013), 0x093u);
    CHECK_EQ(ramht_slot(0x80000014), 0x094u);
    for (u32 handle = 0; handle < 4096; handle += 97) {
        CHECK_EQ(ramht_slot(handle) & ~0xfffu, 0u);
    }
}

}

int main() {
    direct_layout();
    firmware_and_bar1_clamp_the_page();
    refusals();
    dma_object_base_bounds_the_page();
    dma_object_words();
    handle_slots();
    return check::finish("test_g80_layout");
}
