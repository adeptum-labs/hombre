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

#include "../types.hpp"

namespace hombre {

// Where a saved choice, such as the theme or the master volume, was found as
// the machine started.
enum class ChoiceSource : u8 {
    Carried,  // a warm restart handed it on
    Store,    // the boot store has it
    File,     // a volume's prefs file names it
    Default,  // nowhere
};

// The first source that has the choice. in_store and in_file say whether
// theirs does, and are called only when no source before it has, as a file
// takes reading a disk.
template <typename InStore, typename InFile>
constexpr ChoiceSource choice_source(bool carried, InStore in_store, InFile in_file) {
    if (carried) {
        return ChoiceSource::Carried;
    }
    if (in_store()) {
        return ChoiceSource::Store;
    }
    return in_file() ? ChoiceSource::File : ChoiceSource::Default;
}

// Whether the disk the boot waited for at the sad disk may name the choice
// after all: the system starts from it, and neither a restart, the boot
// store nor the user's pick at the sad disk decided already.
constexpr bool waited_disk_names_choice(ChoiceSource source, bool picked, bool diskless) {
    return !diskless && !picked && source != ChoiceSource::Carried &&
           source != ChoiceSource::Store;
}

}
