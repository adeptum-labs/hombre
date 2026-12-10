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

#include "net/net_types.hpp"
#include "types.hpp"

namespace hombre {

enum class MonitorOp : u8 {
    None,
    Close,
    Suspend,
    Resume,
    End,
    Inspect,
    Reboot,
    ListDirectory,
    Insert,
    Eject,
    OneCore,
    AllCores,
    SetVolume,
    SetTheme,
    // The previews show another page; the theme is the same.
    PreviewPage,
    // Reboot restarts Hombre without a machine reset where it can (see
    // kernel/warm_boot.hpp); Reset always resets the machine.
    Reset,
    SetNetwork,
};

struct MonitorRequest {
    MonitorOp op = MonitorOp::None;
    u32 slot = 0;
    u32 task_addr = 0;
    u32 drive = 0;
    // The master volume SetVolume asks for.
    u32 volume = 0;
    bool muted = false;
    // The theme SetTheme asks for.
    u8 theme = 0;
    char path[256]{};
    // The interface SetNetwork asks for, and the settings to put in force.
    u8 iface = 0;
    net::IfaceSettings net{};
};

}
