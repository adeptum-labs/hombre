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
#include "fake_g80.hpp"
#include "gfx/g80/g80_accel.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::gfx::g80;

namespace {

constexpr u64 kPage = 30 * kMib;
constexpr u64 kVram = 32 * kMib;
constexpr u64 kSurfaceBase = 8 * kMib;
constexpr u64 kSurfaceBytes = 8 * kMib;
constexpr u32 kRamfc = static_cast<u32>((kPage + kRamfcOffset) >> 8);
constexpr u32 kPushSelector = kPushBufferObjectOffset >> 4;
constexpr u32 kCacheInst = static_cast<u32>((kPage + kCacheOffset) >> 10);
constexpr u32 kChanInst = static_cast<u32>(kPage >> 12);
constexpr u32 kPramin = static_cast<u32>(kPage >> 16);

G80Config config(FakeG80& fake) {
    return G80Config{fake.bus(), fake.page_cpu(), kPage, kSurfaceBase, kSurfaceBytes, kVram - 1};
}

struct Expected {
    u32 reg;
    u32 value;
};

const Expected kExpected[] = {
    {kPmcEnable, kPmcEnableReset},
    {kPmcEnable, kPmcEnableAll},
    {kPfifoIntr, kPfifoIntrAckAll},
    {kPfifoChswDebug1, kPfifoChswDebug1Value},
    {kPgraphTrapDispatch, kPgraphTrapValue},
    {kPgraphTrapM2mf, kPgraphTrapValue},
    {kPgraphTrapVfetch, kPgraphTrapValue},
    {kPgraphTrapStrmout, kPgraphTrapValue},
    {kPgraphTrapCcache, kPgraphTrapValue},
    {kPgraphTrapClipid, kPgraphTrapValue},
    {kPgraphTrap, kPgraphIntrAckAll},
    {kPgraphIntr, kPgraphIntrAckAll},
    {kPgraphIntrEn, 0},
    {kPfifoIntrEn, 0},
    {kPraminWindow, kPramin},
    {kPfifoChanTable1, kPfifoChanTableEnable | kRamfc},
    {kPfifoCacheDmaFetch, kPfifoCacheDmaFetchValue},
    {kPfifoCacheDmaInstance, kPushSelector},
    {kPfifoCacheDmaLimit, kPushBufferBytes - 1},
    {kPfifoCachePull1, kPfifoCachePullEnginePgraph},
    {kPfifoRamht, kPfifoRamhtValue},
    {kPfifoCacheCacheInst, kCacheInst},
    {kPfifoCacheChanInst, kChanInst},
    {kPfifoCacheDmaPut, 0},
    {kPfifoCacheDmaGet, 0},
    {kPgraphDispatchCtxctlFlags0, kPgraphDispatchXferEnable},
    {kPgraphCtxctlSwap, kPgraphCtxctlValid | kChanInst},
    {kPgraphCtxctlCmd, kPgraphCtxctlNewCtxDma},
    {kPgraphCtxctlCur, kPgraphCtxctlValid | kChanInst},
    {kPgraphFifoControl, kPgraphFifoPull},
    {kPfifoCachePull0, kPfifoCachePull0Access},
    {kPfifoCachePush0, kPfifoCachePush0Access},
    {kPfifoCacheDmaPush, kPfifoCacheDmaPushValue},
    {kPfifoCachePush1, kPfifoCachePush1Value},
};

bool beyond_the_sequence(const FakeG80::Write& write) {
    return (write.reg >= kPraminBase && write.reg < kPraminBase + kPraminBytes) ||
           write.reg == kPfifoFlush || write.reg == kPfifoUserDmaPut;
}

void golden_sequence() {
    FakeG80 fake{kPage, kVram};
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    CHECK(!accel.failed());
    CHECK(fake.preconditions_checked());
    CHECK(fake.preconditions_ok());
    CHECK_EQ(fake.ref(), 1u);
    CHECK(accel.completed() >= 1);

    std::vector<FakeG80::Write> sequence;
    for (const FakeG80::Write& write : fake.writes()) {
        if (!beyond_the_sequence(write)) {
            sequence.push_back(write);
        }
    }
    CHECK_EQ(sequence.size(), sizeof kExpected / sizeof kExpected[0]);
    for (usize i = 0; i < sequence.size() && i < sizeof kExpected / sizeof kExpected[0]; ++i) {
        CHECK_EQ(sequence[i].reg, kExpected[i].reg);
        CHECK_EQ(sequence[i].value, kExpected[i].value);
    }

    const std::vector<FakeG80::Write> puts = fake.writes_to(kPfifoUserDmaPut);
    CHECK_EQ(puts.size(), 2u);
    CHECK_EQ(puts[0].value, 20u * 4);
    CHECK_EQ(puts[1].value, 24u * 4);
    CHECK_EQ(fake.writes_to(kPfifoFlush).size(), 2u);
}

void instance_block() {
    FakeG80 fake{kPage, kVram};
    G80Accel accel;
    CHECK(accel.init(config(fake)));

    const u8* chan = fake.vram() + kPage;
    u32 word = 0;
    std::memcpy(&word, chan, sizeof word);
    CHECK_EQ(word, 1u);
    std::memcpy(&word, chan + 4, sizeof word);
    CHECK_EQ(word, static_cast<u32>((kPage + kRamfcOffset) >> 8));
    std::memcpy(&word, chan + 0x20, sizeof word);
    CHECK_EQ(word, 0x00190002u);
    std::memcpy(&word, chan + k2DObjectOffset, sizeof word);
    CHECK_EQ(word, kClass2D);
    std::memcpy(&word, chan + kRamhtOffset + ramht_slot(kHandle2D) * 8, sizeof word);
    CHECK_EQ(word, kHandle2D);
    std::memcpy(&word, chan + kRamhtOffset + ramht_slot(kHandle2D) * 8 + 4, sizeof word);
    CHECK_EQ(word, ramht_context(1, k2DObjectOffset));

    const std::vector<FakeG80::Write> context = fake.writes_to(kPraminBase + 0x0020);
    CHECK_EQ(context.size(), 2u);
    CHECK_EQ(context.back().value, 0x00190002u);
    const std::vector<FakeG80::Write> push =
        fake.writes_to(kPraminBase + kPushBufferObjectOffset);
    CHECK_EQ(push.size(), 2u);
    CHECK_EQ(push.back().value, 0x0019003du);
    const std::vector<FakeG80::Write> twod = fake.writes_to(kPraminBase + k2DObjectOffset);
    CHECK_EQ(twod.size(), 2u);
    CHECK_EQ(twod.back().value, kClass2D);
    const std::vector<FakeG80::Write> handle = fake.writes_to(
        kPraminBase + kRamhtOffset + ramht_slot(kHandle2D) * 8);
    CHECK_EQ(handle.size(), 2u);
    CHECK_EQ(handle.back().value, kHandle2D);
    const std::vector<FakeG80::Write> vram_limit =
        fake.writes_to(kPraminBase + kVramObjectOffset + 4);
    CHECK_EQ(vram_limit.size(), 2u);
    CHECK_EQ(vram_limit.back().value, static_cast<u32>(kVram - 1));
    CHECK_EQ(fake.writes_to(kPraminBase).front().value, 0u);
    CHECK_EQ(fake.writes_to(kPraminBase + kChannelBytes - 4).front().value, 0u);
}

void forbidden_writes() {
    FakeG80 fake{kPage, kVram};
    G80Accel accel;
    CHECK(accel.init(config(fake)));
    const u32 untouched[] = {0x40008c, 0x400324, 0x400328, 0x002500, 0x001704, 0x001708,
                             0x001900, 0x001904, 0x001908, 0x00190c, 0x001910, 0x001914,
                             0x001918, 0x00191c};
    for (u32 reg : untouched) {
        CHECK(fake.writes_to(reg).empty());
    }
}

}

int main() {
    golden_sequence();
    instance_block();
    forbidden_writes();
    return check::finish("test_g80_init");
}
