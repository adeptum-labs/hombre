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
#include "watch_round.hpp"

#include <algorithm>
#include <vector>

using namespace hombre;

namespace {

std::vector<WatchRound> rounds_of(u32 cpus) {
    std::vector<WatchRound> rounds(cpus);
    for (u32 cpu = 0; cpu < cpus; ++cpu) {
        rounds[cpu].start(cpu);
    }
    return rounds;
}

void a_few_are_all_looked_at_on_every_tick() {
    for (u32 cpus = 1; cpus <= WatchRound::kLooks + 1; ++cpus) {
        std::vector<WatchRound> rounds = rounds_of(cpus);
        for (u32 self = 0; self < cpus; ++self) {
            for (u32 tick = 0; tick < 3; ++tick) {
                std::vector<u32> looks(cpus);
                rounds[self].tick(self, cpus, [&](u32 cpu) { ++looks.at(cpu); });
                for (u32 cpu = 0; cpu < cpus; ++cpu) {
                    CHECK_EQ(looks[cpu], cpu == self ? 0u : 1u);
                }
            }
        }
    }
}

void one_alone_comes_round_to_all_the_others() {
    for (const u32 cpus : {10u, 32u, 65u, 150u, 288u}) {
        for (const u32 self : {0u, 7u, cpus - 1}) {
            WatchRound round;
            round.start(self);
            std::vector<u32> looks(cpus);
            const u32 ticks = (cpus - 1 + WatchRound::kLooks - 1) / WatchRound::kLooks;
            for (u32 tick = 0; tick < ticks; ++tick) {
                round.tick(self, cpus, [&](u32 cpu) { ++looks.at(cpu); });
            }
            CHECK_EQ(looks[self], 0u);
            looks[self] = 1;
            CHECK(*std::min_element(looks.begin(), looks.end()) >= 1);
        }
    }
}

// However long one round takes, none waits for it while the others tick
// alike.
void ticking_alike_they_look_at_every_one_each_time() {
    for (const u32 cpus : {10u, 32u, 65u, 150u, 288u}) {
        std::vector<WatchRound> rounds = rounds_of(cpus);
        for (u32 tick = 0; tick < 2 * cpus; ++tick) {
            std::vector<u32> looks(cpus);
            for (u32 self = 0; self < cpus; ++self) {
                rounds[self].tick(self, cpus, [&](u32 cpu) { ++looks.at(cpu); });
            }
            const auto [fewest, most] = std::minmax_element(looks.begin(), looks.end());
            CHECK_EQ(*fewest, WatchRound::kLooks);
            CHECK_EQ(*most, WatchRound::kLooks);
        }
    }
}

}  // namespace

int main() {
    a_few_are_all_looked_at_on_every_tick();
    one_alone_comes_round_to_all_the_others();
    ticking_alike_they_look_at_every_one_each_time();
    return check::finish("test_watch_round");
}
