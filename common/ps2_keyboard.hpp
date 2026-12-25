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

#include "keymap_se.hpp"
#include "types.hpp"
#include "volume.hpp"

namespace hombre {

// Decodes what a PS/2 keyboard sends through the 8042's translation, which
// is scancode set 1, into the HID boot keyboard reports the USB keyboard
// path delivers: the modifiers in byte 0, a reserved byte and six key
// slots. Everything after that, the Amiga raw keys and the typed bytes,
// works on the reports and does not know where they came from.
//
// A key's make code adds it to the slots, its break code takes it out. The
// slots hold the keys in the order they went down. A make code of a key
// that is already down, the keyboard's own typematic repeat, changes
// nothing, as a USB keyboard does not repeat either. A seventh key while
// six are down is not tracked. Keys the Amiga has no counterpart to still
// get their usage, so the report is a faithful one.
class Ps2KeyDecoder {
public:
    static constexpr usize kReportBytes = 8;
    static constexpr usize kKeySlots = 6;

    // Takes one byte from the keyboard. Returns true when the keys held
    // changed: report then gives the new state. Replies of the keyboard to a
    // command (0xFA, 0xFE), self-test results of 0x00 and 0xFF, and codes
    // that name no key change nothing.
    bool feed(u8 byte);

    // The report of the keys held now.
    void report(u8 out[kReportBytes]) const;

    // Forgets the keys held and any half-read sequence, as a keyboard that
    // went away or sent a parity error leaves it. True when keys were held.
    bool reset();

    // A make code that went unheld: one that names no key, or a key that
    // came while six others were down. extended is set for an E0 code.
    struct Unheld {
        u8 code;
        bool extended;
        bool full;
    };

    // The last make code that went unheld since the last call, for a log.
    bool take_unheld(Unheld& out) {
        if (!unheld_pending_) {
            return false;
        }
        unheld_pending_ = false;
        out = unheld_;
        return true;
    }

    // The last press of a volume key since the last call. Down and up held
    // go on with the typematic repeat, a mute does not. The keys are in no
    // report, as the boot keyboard has none.
    VolumeKey take_volume_key() {
        const VolumeKey key = volume_key_;
        volume_key_ = VolumeKey::None;
        return key;
    }

private:
    enum class Prefix : u8 { None, E0, E1First, E1Second };

    struct Key {
        // A HID usage, or 0 for a code that names no key.
        u8 usage;
        // The modifier bit of a modifier key, with usage 0.
        u8 modifier;
    };

    static Key plain_key(u8 code);
    static Key extended_key(u8 code);
    static VolumeKey volume_key(u8 code);
    bool press(Key key);
    bool release(Key key);
    bool make_or_break(u8 byte, bool extended);

    Prefix prefix_ = Prefix::None;
    // The make code the second byte of a Pause sequence must carry, as the
    // sequence is E1 1D 45 to go down and E1 9D C5 to come up.
    bool pause_down_ = false;
    u8 modifiers_ = 0;
    u8 held_[kKeySlots] = {};
    Unheld unheld_{};
    bool unheld_pending_ = false;
    VolumeKey volume_key_ = VolumeKey::None;
    bool mute_down_ = false;
};

// The usage Pause and Break give.
inline constexpr u8 kUsagePause = 0x48;

inline Ps2KeyDecoder::Key Ps2KeyDecoder::plain_key(u8 code) {
    // Set 1 make codes 0x01 to 0x58 to usages; 0 for none. The modifiers
    // are handled below.
    static constexpr u8 kUsages[0x59] = {
        0x00, 0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23,  // 00 Esc 1 2 3 4 5 6
        0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A, 0x2B,  // 08 7 8 9 0 - = Bksp Tab
        0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C,  // 10 q w e r t y u i
        0x12, 0x13, 0x2F, 0x30, 0x28, 0x00, 0x04, 0x16,  // 18 o p [ ] Ret Ctrl a s
        0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33,  // 20 d f g h j k l ;
        0x34, 0x35, 0x00, 0x31, 0x1D, 0x1B, 0x06, 0x19,  // 28 ' ` LShift \ z x c v
        0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0x00, 0x55,  // 30 b n m , . / RShift kp*
        0x00, 0x2C, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E,  // 38 Alt Space Caps F1-F5
        0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F,  // 40 F6-F10 Num Scroll kp7
        0x60, 0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, 0x59,  // 48 kp8 kp9 kp- kp4 kp5 kp6 kp+ kp1
        0x5A, 0x5B, 0x62, 0x63, 0x00, 0x00, 0x64, 0x44,  // 50 kp2 kp3 kp0 kp. . . ISO\ F11
        0x45,                                            // 58 F12
    };
    switch (code) {
    case 0x1D: return Key{0, kModLCtrl};
    case 0x2A: return Key{0, kModLShift};
    case 0x36: return Key{0, kModRShift};
    case 0x38: return Key{0, kModLAlt};
    default: break;
    }
    return Key{code < sizeof(kUsages) ? kUsages[code] : u8{0}, 0};
}

inline Ps2KeyDecoder::Key Ps2KeyDecoder::extended_key(u8 code) {
    switch (code) {
    case 0x1C: return Key{0x58, 0};  // keypad Enter
    case 0x1D: return Key{0, kModRCtrl};
    case 0x35: return Key{0x54, 0};  // keypad /
    case 0x37: return Key{0x46, 0};  // Print Screen
    case 0x38: return Key{0, kModAltGr};
    case 0x46: return Key{kUsagePause, 0};  // Ctrl+Pause, Break
    case 0x47: return Key{0x4A, 0};  // Home
    case 0x48: return Key{0x52, 0};  // up
    case 0x49: return Key{0x4B, 0};  // Page Up
    case 0x4B: return Key{0x50, 0};  // left
    case 0x4D: return Key{0x4F, 0};  // right
    case 0x4F: return Key{0x4D, 0};  // End
    case 0x50: return Key{0x51, 0};  // down
    case 0x51: return Key{0x4E, 0};  // Page Down
    case 0x52: return Key{0x49, 0};  // Insert
    case 0x53: return Key{0x4C, 0};  // Delete
    case 0x5B: return Key{0, kModLGui};
    case 0x5C: return Key{0, kModRGui};
    case 0x5D: return Key{0x65, 0};  // Application
    // 0x2A and 0x36 are the fake shifts that come with Insert, Delete and
    // the cursor block while Num Lock is on; the others have no key here.
    default: return Key{0, 0};
    }
}

// The volume keys, by the code that follows E0.
inline VolumeKey Ps2KeyDecoder::volume_key(u8 code) {
    switch (code) {
    case 0x20: return VolumeKey::Mute;
    case 0x2E: return VolumeKey::Down;
    case 0x30: return VolumeKey::Up;
    default: return VolumeKey::None;
    }
}

inline bool Ps2KeyDecoder::press(Key key) {
    if (key.modifier != 0) {
        const bool changed = (modifiers_ & key.modifier) == 0;
        modifiers_ = static_cast<u8>(modifiers_ | key.modifier);
        return changed;
    }
    if (key.usage == 0) {
        return false;
    }
    usize free_slot = kKeySlots;
    for (usize i = 0; i < kKeySlots; ++i) {
        if (held_[i] == key.usage) {
            return false;
        }
        if (held_[i] == 0 && free_slot == kKeySlots) {
            free_slot = i;
        }
    }
    if (free_slot == kKeySlots) {
        return false;
    }
    held_[free_slot] = key.usage;
    return true;
}

inline bool Ps2KeyDecoder::release(Key key) {
    if (key.modifier != 0) {
        const bool changed = (modifiers_ & key.modifier) != 0;
        modifiers_ = static_cast<u8>(modifiers_ & ~key.modifier);
        return changed;
    }
    if (key.usage == 0) {
        return false;
    }
    for (usize i = 0; i < kKeySlots; ++i) {
        if (held_[i] == key.usage) {
            // The keys after it move up, so the slots stay in press order.
            for (usize j = i; j + 1 < kKeySlots; ++j) {
                held_[j] = held_[j + 1];
            }
            held_[kKeySlots - 1] = 0;
            return true;
        }
    }
    return false;
}

inline bool Ps2KeyDecoder::feed(u8 byte) {
    switch (prefix_) {
    case Prefix::E1First:
        // The Pause sequence: E1 1D 45 and E1 9D C5, a make and a break
        // that follow each other with nothing in between.
        pause_down_ = byte == 0x1D;
        prefix_ = (byte == 0x1D || byte == 0x9D) ? Prefix::E1Second : Prefix::None;
        return false;
    case Prefix::E1Second:
        prefix_ = Prefix::None;
        if (pause_down_ && byte == 0x45) {
            return press(Key{kUsagePause, 0});
        }
        if (!pause_down_ && byte == 0xC5) {
            return release(Key{kUsagePause, 0});
        }
        return false;
    case Prefix::E0: {
        prefix_ = Prefix::None;
        if (byte == 0xE0 || byte == 0xE1) {
            prefix_ = byte == 0xE0 ? Prefix::E0 : Prefix::E1First;
            return false;
        }
        return make_or_break(byte, true);
    }
    case Prefix::None:
        break;
    }
    if (byte == 0xE0) {
        prefix_ = Prefix::E0;
        return false;
    }
    if (byte == 0xE1) {
        prefix_ = Prefix::E1First;
        return false;
    }
    // 0xFA and 0xFE answer a command, 0x00 and 0xFF are the overrun codes of
    // the keyboard and the controller: none of them is a key.
    if (byte == 0x00 || byte == 0xFA || byte == 0xFE || byte == 0xFF) {
        return false;
    }
    return make_or_break(byte, false);
}

inline bool Ps2KeyDecoder::make_or_break(u8 byte, bool extended) {
    const u8 code = static_cast<u8>(byte & 0x7F);
    if (extended) {
        const VolumeKey volume = volume_key(code);
        if (volume != VolumeKey::None) {
            const bool down = (byte & 0x80) == 0;
            const bool mute = volume == VolumeKey::Mute;
            if (down && !(mute && mute_down_)) {
                volume_key_ = volume;
            }
            mute_down_ = mute ? down : mute_down_;
            return false;
        }
    }
    const Key key = extended ? extended_key(code) : plain_key(code);
    if ((byte & 0x80) != 0) {
        return release(key);
    }
    if (press(key)) {
        return true;
    }
    // A key already down repeats; anything else that changed nothing is
    // a key that went unheld. The fake shifts of the cursor block name no
    // key on purpose.
    bool repeat = key.modifier != 0;
    for (usize i = 0; i < kKeySlots && !repeat; ++i) {
        repeat = key.usage != 0 && held_[i] == key.usage;
    }
    const bool fake_shift = extended && (code == 0x2A || code == 0x36);
    if (!repeat && !fake_shift) {
        unheld_ = Unheld{code, extended, key.usage != 0};
        unheld_pending_ = true;
    }
    return false;
}

inline void Ps2KeyDecoder::report(u8 out[kReportBytes]) const {
    out[0] = modifiers_;
    out[1] = 0;
    for (usize i = 0; i < kKeySlots; ++i) {
        out[2 + i] = held_[i];
    }
}

inline bool Ps2KeyDecoder::reset() {
    bool held = modifiers_ != 0;
    for (usize i = 0; i < kKeySlots; ++i) {
        held = held || held_[i] != 0;
        held_[i] = 0;
    }
    modifiers_ = 0;
    prefix_ = Prefix::None;
    return held;
}

}
