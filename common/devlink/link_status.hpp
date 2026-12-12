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

namespace hombre::devlink {

// What the monitor shows of the dev link: plain data, with no secret in it.
struct DevLinkStatus {
    bool on = false;
    bool ready = false;  // a key exists and the listener is up
    bool port_busy = false;  // on, but another listener holds the port
    // The last save of the link's settings to the boot stick failed; it is
    // tried again every few seconds.
    bool not_saved = false;
    u8 fingerprint[8]{};

    bool pairing_open = false;
    bool pairing_asks = false;
    u32 pairing_code = 0;
    char pairing_name[32]{};

    bool connected = false;
    char peer_name[32]{};
    u32 peer_addr = 0;

    // The paired PCs, one row each in slot order, and the slot each row
    // came from, which DevLinkForget names.
    u32 peer_count = 0;
    char peer_names[4][32]{};
    u8 peer_fps[4][8]{};
    u8 peer_slots[4]{};

    char last_event[64]{};

    bool slot_valid = false;
    u32 slot_bytes = 0;
};

}
