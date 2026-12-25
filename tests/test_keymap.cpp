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

#include "libs/exec/exec.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "guest_rig.hpp"

#include <string>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace hombre::keymap_ndk;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kEvent = kData;
constexpr u32 kText = kData + 0x100;
constexpr u32 kOther = kData + 0x400;
constexpr u32 kOut = 0x9800;
constexpr u32 kFreeStart = 0x10000;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
KeymapLibrary g_keymap;

// The shared rig with exec and keymap.library initialised over it.
class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_keymap.init(m, g_exec));
        m.cpu.a[7] = kStack;
    }

    ExitReason call(u32 base, u32 lvo) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, base, lvo);
    }

    // Calls the vector, which must return; D0 is what it gave.
    u32 result(u32 base, u32 lvo) {
        CHECK_EQ(call(base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

    // MapRawKey of the raw key with the qualifier, into kOut. The previous key
    // down is the one the InputEvent carries, none by default.
    u32 map_raw(u32 code, u32 qualifier, u32 length = 8, u32 prev_code = 0xFF,
                u32 prev_qualifier = 0) {
        put16(kEvent + ie_Code, code);
        put16(kEvent + ie_Qualifier, qualifier);
        put8(kEvent + ie_Prev1DownCode, prev_code);
        put8(kEvent + ie_Prev1DownQual, prev_qualifier);
        m.cpu.a[0] = kEvent;
        m.cpu.a[1] = kOut;
        m.cpu.d[1] = length;
        m.cpu.a[2] = 0;
        return result(g_keymap.base(), keymap_lvo::MapRawKey);
    }

    // MapANSI of text into kOut.
    u32 map_ansi(const std::string& text, u32 length = 16) {
        for (usize i = 0; i < text.size(); ++i) {
            put8(kText + static_cast<u32>(i), static_cast<u8>(text[i]));
        }
        m.cpu.a[0] = kText;
        m.cpu.d[0] = static_cast<u32>(text.size());
        m.cpu.a[1] = kOut;
        m.cpu.d[1] = length;
        m.cpu.a[2] = 0;
        return result(g_keymap.base(), keymap_lvo::MapANSI);
    }
};

void resource_holds_the_usa_keymap() {
    Rig r;
    r.str(kData, "keymap.resource");
    r.m.cpu.a[1] = kData;
    const u32 resource = r.result(g_exec.exec_base(), exec_lvo::OpenResource);
    CHECK(resource != 0);
    CHECK_EQ(r.get8(resource + LN_TYPE), NT_RESOURCE);
    CHECK(r.read_str(r.get32(resource + LN_NAME)) == "keymap.resource");

    const u32 list = resource + kr_List;
    const u32 node = r.get32(list + LH_HEAD);
    CHECK(node != 0);
    CHECK_EQ(r.get8(node + LN_TYPE), NT_KEYMAP);
    CHECK(r.read_str(r.get32(node + LN_NAME)) == "usa");
    // "usa1", as Input prefs names the built-in keymap, has the same tables.
    const u32 usa1 = r.get32(node + LN_SUCC);
    CHECK_EQ(r.get32(usa1 + LN_SUCC), list + LH_TAIL);
    CHECK_EQ(r.get8(usa1 + LN_TYPE), NT_KEYMAP);
    CHECK(r.read_str(r.get32(usa1 + LN_NAME)) == "usa1");
    for (u32 i = 0; i < 32; i += 4) {
        CHECK_EQ(r.get32(usa1 + 14 + i), r.get32(node + 14 + i));
    }
    CHECK_EQ(r.get8(list + LH_TYPE), NT_KEYMAP);

    const u32 keymap = node + kn_KeyMap;
    CHECK(r.get32(keymap + km_LoKeyMapTypes) != 0);
    CHECK(r.get32(keymap + km_LoKeyMap) != 0);
    CHECK(r.get32(keymap + km_HiKeyMapTypes) != 0);
    CHECK(r.get32(keymap + km_HiKeyMap) != 0);
    CHECK_EQ(g_keymap.keymap(), keymap);
}

void keymap_library_opens_and_answers_its_default() {
    Rig r;
    r.str(kData, "keymap.library");
    r.m.cpu.a[1] = kData;
    r.m.cpu.d[0] = 0;
    CHECK_EQ(r.result(g_exec.exec_base(), exec_lvo::OpenLibrary), g_keymap.base());
    CHECK_EQ(r.result(g_keymap.base(), keymap_lvo::AskKeyMapDefault), g_keymap.keymap());
}

void raw_keys_type_their_characters() {
    Rig r;
    CHECK_EQ(r.map_raw(0x20, 0), 1u);
    CHECK_EQ(r.get8(kOut), u32{'a'});
    CHECK_EQ(r.map_raw(0x20, IEQUALIFIER_LSHIFT), 1u);
    CHECK_EQ(r.get8(kOut), u32{'A'});
    CHECK_EQ(r.map_raw(0x01, IEQUALIFIER_LSHIFT), 1u);
    CHECK_EQ(r.get8(kOut), u32{'!'});
    CHECK_EQ(r.map_raw(0x44, 0), 1u);
    CHECK_EQ(r.get8(kOut), 0x0Du);
    CHECK_EQ(r.map_raw(0x4C, 0), 2u);
    CHECK_EQ(r.get8(kOut), 0x9Bu);
    CHECK_EQ(r.get8(kOut + 1), u32{'A'});
    CHECK_EQ(r.map_raw(0x42, 0), 1u);
    CHECK_EQ(r.get8(kOut), 0x09u);
    CHECK_EQ(r.map_raw(0x42, IEQUALIFIER_CONTROL), 1u);
    CHECK_EQ(r.get8(kOut), 0x09u);
    CHECK_EQ(r.map_raw(0x42, IEQUALIFIER_LSHIFT), 2u);  // the back tab, CSI Z
    CHECK_EQ(r.get8(kOut), 0x9Bu);
    CHECK_EQ(r.get8(kOut + 1), u32{'Z'});
    CHECK_EQ(r.map_raw(0xA0, 0), 0u);
    CHECK_EQ(r.map_raw(0x20, IEQUALIFIER_CAPSLOCK), 1u);
    CHECK_EQ(r.get8(kOut), u32{'A'});
    CHECK_EQ(r.map_raw(0x20, IEQUALIFIER_CAPSLOCK | IEQUALIFIER_LSHIFT), 1u);
    CHECK_EQ(r.get8(kOut), u32{'A'});  // Shift does not turn Caps Lock over
    CHECK_EQ(r.map_raw(0x4C, 0, 1), 0xFFFFFFFFu);
}

void alt_characters_match_the_rom_map() {
    Rig r;
    const struct {
        u32 code;
        u32 qualifier;
        u32 expected;
    } cases[] = {
        {0x01, IEQUALIFIER_LALT, 0xB9},
        {0x20, IEQUALIFIER_LALT, 0xE6},
        {0x20, IEQUALIFIER_LALT | IEQUALIFIER_LSHIFT, 0xC6},
        {0x21, IEQUALIFIER_LALT, 0xDF},
        {0x12, IEQUALIFIER_CONTROL | IEQUALIFIER_LALT, 0x85},
        {0x12, IEQUALIFIER_RALT, 0xA9},
        {0x20, IEQUALIFIER_CONTROL, 0x01},
        {0x44, IEQUALIFIER_CONTROL, 0x0A},
        {0x45, 0, 0x1B},
        {0x45, IEQUALIFIER_LALT, 0x9B},
        {0x40, IEQUALIFIER_LALT, 0xA0},
    };
    for (const auto& c : cases) {
        CHECK_EQ(r.map_raw(c.code, c.qualifier), 1u);
        CHECK_EQ(r.get8(kOut), c.expected);
    }
}

// The keys later keyboards added, as AmigaOS 3.1 has them in its map.
void the_later_keys_type_their_sequences() {
    Rig r;
    const struct {
        u32 code;
        const char* normal;
        const char* shifted;
    } keys[] = {
        {0x47, "\x9B" "40~", "\x9B" "50~"}, {0x48, "\x9B" "41~", "\x9B" "51~"},
        {0x49, "\x9B" "42~", "\x9B" "52~"}, {0x4B, "\x9B" "20~", "\x9B" "30~"},
        {0x6E, "\x9B" "43~", "\x9B" "53~"}, {0x6F, "\x9B" "21~", "\x9B" "31~"},
        {0x70, "\x9B" "44~", "\x9B" "54~"}, {0x71, "\x9B" "45~", "\x9B" "55~"},
    };
    for (const auto& key : keys) {
        for (const bool shift : {false, true}) {
            const std::string expected = shift ? key.shifted : key.normal;
            CHECK_EQ(r.map_raw(key.code, shift ? IEQUALIFIER_LSHIFT : 0), 4u);
            for (u32 i = 0; i < 4; ++i) {
                CHECK_EQ(r.get8(kOut + i), static_cast<u8>(expected[i]));
            }
        }
    }
    for (const u32 code : {0x68u, 0x6Du, 0x72u, 0x77u}) {
        CHECK_EQ(r.map_raw(code, 0), 0u);
    }
}

// What the keys type with Control on AmigaOS 3.1, whichever of a key's
// characters stands for it.
void control_characters_match_the_rom_map() {
    Rig r;
    constexpr u32 kCtrl = IEQUALIFIER_CONTROL;
    constexpr u32 kCtrlShift = kCtrl | IEQUALIFIER_LSHIFT;
    constexpr u32 kCtrlAlt = kCtrl | IEQUALIFIER_LALT;
    constexpr u32 kCtrlShiftAlt = kCtrlAlt | IEQUALIFIER_LSHIFT;
    const struct {
        u32 code;
        u32 qualifier;
        u32 expected;
    } cases[] = {
        {0x00, kCtrl, 0x00}, {0x00, kCtrlShift, 0x1E}, {0x00, kCtrlAlt, 0x80},  // `
        {0x02, kCtrl, 0x00}, {0x02, kCtrlAlt, 0x80}, {0x02, kCtrlShiftAlt, 0x80},  // 2 @
        {0x06, kCtrl, 0x1E}, {0x06, kCtrlAlt, 0x9E},                            // 6 ^
        {0x0B, kCtrl, 0x1F}, {0x0B, kCtrlShift, 0x1F}, {0x0B, kCtrlAlt, 0x9F},  // - _
        {0x0D, kCtrl, 0x1C}, {0x0D, kCtrlAlt, 0x9C},                            // backslash
        {0x10, kCtrl, 0x11}, {0x10, kCtrlShift, 0x11}, {0x10, kCtrlAlt, 0x91},  // q
        {0x21, kCtrl, 0x13}, {0x21, kCtrlAlt, 0x93}, {0x21, kCtrlShiftAlt, 0x93},  // s
        {0x01, kCtrl, u32{'1'}},  // no vanilla key: Control changes nothing
    };
    for (const auto& c : cases) {
        CHECK_EQ(r.map_raw(c.code, c.qualifier), 1u);
        CHECK_EQ(r.get8(kOut), c.expected);
    }
}

void dead_keys_make_nothing_and_accent_the_next_key() {
    Rig r;
    const u32 acute = 0x23;
    const u32 circumflex = 0x25;
    const u32 diaeresis = 0x27;
    CHECK_EQ(r.map_raw(acute, IEQUALIFIER_LALT), 0u);
    CHECK_EQ(r.map_raw(0x12, 0, 8, acute, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), 0xE9u);
    CHECK_EQ(r.map_raw(0x12, IEQUALIFIER_LSHIFT, 8, acute, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), 0xC9u);
    CHECK_EQ(r.map_raw(0x12, IEQUALIFIER_CAPSLOCK, 8, 0x24, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), 0xC8u);  // grave, capital by Caps Lock
    CHECK_EQ(r.map_raw(0x16, 0, 8, diaeresis, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), 0xFCu);
    CHECK_EQ(r.map_raw(0x40, 0, 8, circumflex, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), u32{'^'});
    CHECK_EQ(r.map_raw(0x36, 0, 8, 0x26, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.get8(kOut), 0xF1u);  // tilde
    CHECK_EQ(r.map_raw(0x12, 0, 1, acute, IEQUALIFIER_LALT), 1u);
    CHECK_EQ(r.map_raw(0x12, 0, 0, acute, IEQUALIFIER_LALT), 0xFFFFFFFFu);
}

void keys_without_a_dead_key_before_them_type_themselves() {
    Rig r;
    CHECK_EQ(r.map_raw(0x12, 0), 1u);
    CHECK_EQ(r.get8(kOut), u32{'e'});
    CHECK_EQ(r.map_raw(0x12, 0, 8, 0x20, 0), 1u);  // after a plain a
    CHECK_EQ(r.get8(kOut), u32{'e'});
    CHECK_EQ(r.map_raw(0x12, 0, 8, 0x23, 0), 1u);  // f without Alt is no dead key
    CHECK_EQ(r.get8(kOut), u32{'e'});
    CHECK_EQ(r.map_raw(0x40, 0), 1u);
    CHECK_EQ(r.get8(kOut), u32{' '});
    CHECK_EQ(r.map_raw(0x23, 0), 1u);
    CHECK_EQ(r.get8(kOut), u32{'f'});
}

void usa_capsable_and_repeatable_bits_match_the_rom() {
    Rig r;
    const u8 lo_caps[] = {0x00, 0x00, 0xFF, 0x03, 0xFF, 0x01, 0xFE, 0x00};
    const u8 lo_repeat[] = {0xFF, 0xBF, 0xFF, 0xEF, 0xFF, 0xEF, 0xFF, 0xF7};
    const u8 hi_repeat[] = {0x47, 0xFF, 0xFF, 0x7F, 0x00, 0x80, 0x00};
    const u32 keymap = g_keymap.keymap();
    for (u32 i = 0; i < sizeof lo_caps; ++i) {
        CHECK_EQ(r.get8(r.get32(keymap + km_LoCapsable) + i), lo_caps[i]);
        CHECK_EQ(r.get8(r.get32(keymap + km_LoRepeatable) + i), lo_repeat[i]);
    }
    for (u32 i = 0; i < sizeof hi_repeat; ++i) {
        CHECK_EQ(r.get8(r.get32(keymap + km_HiCapsable) + i), 0u);
        CHECK_EQ(r.get8(r.get32(keymap + km_HiRepeatable) + i), hi_repeat[i]);
    }
}

void vanilla_mapping_copies_the_characters_out() {
    Rig r;
    u8 out[4] = {};
    CHECK_EQ(g_keymap.map_vanilla(0x20, 0, out, 1), 1u);
    CHECK_EQ(out[0], 'a');
    CHECK_EQ(g_keymap.map_vanilla(0x20, IEQUALIFIER_LSHIFT, out, 1), 1u);
    CHECK_EQ(out[0], 'A');
    CHECK_EQ(g_keymap.map_vanilla(0x4C, 0, out, 4), 2u);
    CHECK_EQ(out[0], 0x9B);
    CHECK_EQ(out[1], 'A');
    CHECK_EQ(g_keymap.map_vanilla(0x4C, 0, out, 1), 0u);     // too small
    CHECK_EQ(g_keymap.map_vanilla(0xA0, 0, out, 1), 0u);     // a release
    CHECK_EQ(g_keymap.map_vanilla(0x60, 0, out, 1), 0u);     // a qualifier key
    CHECK_EQ(g_keymap.map_vanilla(0x20, 0, out, 99), 0u);    // beyond the scratch buffer
}

void vanilla_mapping_remembers_the_dead_key() {
    Rig r;
    u8 out[4] = {};
    CHECK_EQ(g_keymap.map_vanilla(0x23, IEQUALIFIER_LALT, out, 1), 0u);  // acute
    CHECK_EQ(g_keymap.map_vanilla(0x12, 0, out, 1), 1u);
    CHECK_EQ(out[0], 0xE9);
    CHECK_EQ(g_keymap.map_vanilla(0x12, 0, out, 1), 1u);  // the pair is used up
    CHECK_EQ(out[0], 'e');
    CHECK_EQ(g_keymap.map_vanilla(0x27, IEQUALIFIER_LALT, out, 1), 0u);  // diaeresis
    CHECK_EQ(g_keymap.map_vanilla(0x64, 0, out, 1), 0u);  // Alt going down in between
    CHECK_EQ(g_keymap.map_vanilla(0x16, 0, out, 1), 1u);
    CHECK_EQ(out[0], 0xFC);
}

void ansi_maps_back_to_raw_keys() {
    Rig r;
    CHECK_EQ(r.map_ansi("A"), 1u);
    CHECK_EQ(r.get8(kOut), 0x20u);
    CHECK_EQ(r.get8(kOut + 1), IEQUALIFIER_LSHIFT);
    CHECK_EQ(r.map_ansi("a"), 1u);
    CHECK_EQ(r.get8(kOut), 0x20u);
    CHECK_EQ(r.get8(kOut + 1), 0u);
    CHECK_EQ(r.map_ansi("e"), 1u);  // a dead-capable key types its plain letter
    CHECK_EQ(r.get8(kOut), 0x12u);
    CHECK_EQ(r.get8(kOut + 1), 0u);
    CHECK_EQ(r.map_ansi("E"), 1u);
    CHECK_EQ(r.get8(kOut), 0x12u);
    CHECK_EQ(r.get8(kOut + 1), IEQUALIFIER_LSHIFT);
}

void set_default_changes_the_asked_keymap() {
    Rig r;
    r.m.cpu.a[0] = kOther;
    r.result(g_keymap.base(), keymap_lvo::SetKeyMapDefault);
    CHECK_EQ(r.result(g_keymap.base(), keymap_lvo::AskKeyMapDefault), kOther);
    r.m.cpu.a[0] = g_keymap.keymap();
    r.result(g_keymap.base(), keymap_lvo::SetKeyMapDefault);
    CHECK_EQ(r.result(g_keymap.base(), keymap_lvo::AskKeyMapDefault), g_keymap.keymap());
}

}

int main() {
    resource_holds_the_usa_keymap();
    keymap_library_opens_and_answers_its_default();
    raw_keys_type_their_characters();
    alt_characters_match_the_rom_map();
    the_later_keys_type_their_sequences();
    control_characters_match_the_rom_map();
    dead_keys_make_nothing_and_accent_the_next_key();
    keys_without_a_dead_key_before_them_type_themselves();
    usa_capsable_and_repeatable_bits_match_the_rom();
    vanilla_mapping_copies_the_characters_out();
    vanilla_mapping_remembers_the_dead_key();
    ansi_maps_back_to_raw_keys();
    set_default_changes_the_asked_keymap();
    return check::finish("test_keymap");
}
