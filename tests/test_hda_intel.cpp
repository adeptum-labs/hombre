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
#include "hda_intel.hpp"

using namespace hombre;

namespace {

void intel_hda_gates_backbone_clock() {
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0xA2F0));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0xA170));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0x9D70));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0xA171));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0x9D71));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0xA348));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0x9DC8));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0x02C8));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0x06C8));
    CHECK(hombre::intel_hda_gates_backbone_clock(0x8086, 0xA3F0));
    CHECK(!hombre::intel_hda_gates_backbone_clock(0x8086, 0x293E));
    CHECK(!hombre::intel_hda_gates_backbone_clock(0x8086, 0x27D8));
    CHECK(!hombre::intel_hda_gates_backbone_clock(0x10DE, 0x0FB9));
    CHECK(!hombre::intel_hda_gates_backbone_clock(0x10DE, 0xA2F0));
}

}

int main() {
    intel_hda_gates_backbone_clock();
    return check::finish("test_hda_intel");
}
