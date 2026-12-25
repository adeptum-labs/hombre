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

#include "types.hpp"

// The master volume, 0 to 100, and what a keyboard's volume keys do to it.
namespace hombre {

inline constexpr u32 kFullVolume = 100;
inline constexpr u32 kDefaultVolume = 40;

struct Volume {
    u32 level = kDefaultVolume;
    bool muted = false;
};

// The levels a step up and a step down stop at.
inline constexpr u32 kVolumeStep = 10;

constexpr u32 louder(u32 level) {
    const u32 next = (level / kVolumeStep + 1) * kVolumeStep;
    return next < kFullVolume ? next : kFullVolume;
}

constexpr u32 quieter(u32 level) {
    return level == 0 ? 0 : (level - 1) / kVolumeStep * kVolumeStep;
}

// The volume keys of a keyboard.
enum class VolumeKey : u8 { None, Down, Up, Mute };

// The volume after a press of the key. Down and up end a mute.
constexpr Volume volume_after(const Volume& volume, VolumeKey key) {
    switch (key) {
    case VolumeKey::Down: return {quieter(volume.level), false};
    case VolumeKey::Up: return {louder(volume.level), false};
    case VolumeKey::Mute: return {volume.level, !volume.muted};
    case VolumeKey::None: break;
    }
    return volume;
}

}
