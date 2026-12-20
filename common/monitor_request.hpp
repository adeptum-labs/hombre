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

#include "crypto/wipe.hpp"
#include "net/net_types.hpp"
#include "net/wifi_types.hpp"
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
    JoinWifi,
    ForgetWifi,
    ScanWifi,
    SaveLog,
    // The dev link's panel: on (slot 1) or off (slot 0), open pairing, the
    // answer to a pairing code (slot 1 yes, 0 no), and remove the paired PC
    // in the given slot.
    DevLinkSet,
    DevLinkPair,
    DevLinkAnswer,
    DevLinkForget,
    // The processor, chip set, floppy speed and maximum speed ticks the next
    // start takes, and the keyboard joystick choice that applies at once
    // (cpu, chipset, floppy, joystick, max68000, max68020).
    SetHardware,
    // The Disks tab's archives: mount the archive file the path names, take
    // the archive whose device name the path holds ("LH0") away, and drop
    // the wait of an unmount that still waits for its files.
    MountArchive,
    UnmountArchive,
    CancelUnmount,
};

// What the browser lists besides directories: the floppy images an insert
// takes, or the archives a mount takes.
enum class MonitorFilter : u8 { Images, Archives };

struct MonitorRequest {
    MonitorOp op = MonitorOp::None;
    // A task's slot, or the dev link's value (see MonitorOp).
    u32 slot = 0;
    u32 task_addr = 0;
    u32 drive = 0;
    // The master volume SetVolume asks for.
    u32 volume = 0;
    bool muted = false;
    // The theme SetTheme asks for.
    u8 theme = 0;
    // The processor, chip set, floppy speed, joystick choice and maximum
    // speed ticks SetHardware picks, as monitor_prefs codes.
    u8 cpu = 0;
    u8 chipset = 0;
    u8 floppy = 0;
    u8 joystick = 1;
    u8 max68000 = 0;
    u8 max68020 = 0;
    char path[256]{};
    // What ListDirectory shows (a MonitorFilter).
    u8 filter = 0;
    // The interface SetNetwork asks for, and the settings to put in force;
    // interface 1 is WiFi, whose on/off and address it carries.
    u8 iface = 0;
    net::IfaceSettings net{};
    // The network JoinWifi asks for.
    net::wifi::Ssid ssid{};
    // Its passphrase: 8 to 63 printable characters, 64 hex digits, or empty
    // for an open network. Wiped once the request is handed on.
    char passphrase[net::wifi::kPassphraseMax + 1]{};
};

// The passphrase is held, from the key to the key derivation, by:
// - the keys MonitorUi::key_report decodes from each keyboard report,
//   wiped before it returns;
// - the Network tab's password field, NetworkPage::password_, wiped on Join
//   and on Esc, and the field's text in the view while Show is on, which
//   the next layout replaces or clears;
// - the MonitorRequest that Join fills: it is built in place through
//   NetworkPage::join, MonitorUi::handle_network and key_report, or
//   NetworkPage::click, MonitorUi::click_network and mouse, which wipes its
//   copy of a button's request, and kernel/monitor.cpp wipes it with this
//   once net_request has it;
// - pending_passphrase in kernel/net.cpp, wiped by the tick that hands it
//   to the station;
// - Station::choose, which keeps no text: a 64 digit key is parsed into a
//   buffer it wipes, and a passphrase keys the HMAC states of the key
//   derivation, which hmac_sha1_key builds in buffers it wipes.
// Copies the compiler makes on the interrupt stack cannot be named here.
// Later calls overwrite them, and 68k code never reads them: every access
// it makes is checked (common/m68k_jit.hpp).
inline void wipe_request(MonitorRequest& request) {
    crypto::secure_zero(request.passphrase, sizeof request.passphrase);
}

}
