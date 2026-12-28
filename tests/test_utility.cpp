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

#include "libs/tags.hpp"
#include "libs/utility/utility.hpp"
#include "guest_rig.hpp"

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

constexpr u32 kCode = 0x1000;
constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;
constexpr u32 kTagUser = 0x80000000;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
Utility g_utility;

// The shared rig with exec and utility initialised over it.
class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_utility.init(m, g_exec));
        m.cpu.a[7] = kStack;
    }

    u32 base() const { return g_utility.utility_base(); }

    ExitReason call(u32 offset) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, base(), offset);
    }

    // Calls the vector, which must return; D0 is what it gave.
    u32 result(u32 offset) {
        CHECK_EQ(call(offset), ExitReason::Halt);
        return m.cpu.d[0];
    }

    u32 get_tag_data(u32 tag, u32 fallback, u32 list) {
        m.cpu.d[0] = tag;
        m.cpu.d[1] = fallback;
        m.cpu.a[0] = list;
        return result(utility_lvo::GetTagData);
    }

    u32 find_tag_item(u32 tag, u32 list) {
        m.cpu.d[0] = tag;
        m.cpu.a[0] = list;
        return result(utility_lvo::FindTagItem);
    }

    void clock(u32 at, u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s) {
        put16(at + cd_sec, s);
        put16(at + cd_min, mi);
        put16(at + cd_hour, h);
        put16(at + cd_mday, d);
        put16(at + cd_month, mo);
        put16(at + cd_year, y);
        put16(at + cd_wday, 0);
    }

    u32 date2amiga(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s) {
        clock(kData, y, mo, d, h, mi, s);
        m.cpu.a[0] = kData;
        return result(utility_lvo::Date2Amiga);
    }

    u32 check_date(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s, u32 wday = 0) {
        clock(kData, y, mo, d, h, mi, s);
        put16(kData + cd_wday, wday);
        m.cpu.a[0] = kData;
        return result(utility_lvo::CheckDate);
    }

    u32 compare(const char* a, const char* b, u32 lvo = utility_lvo::Stricmp, u32 count = 0) {
        m.cpu.a[0] = str(kData, a);
        m.cpu.a[1] = str(kData + 0x100, b);
        m.cpu.d[0] = count;
        return result(lvo);
    }
};

void utility_base_is_built() {
    Rig r;
    const u32 lib = r.base();
    CHECK(lib != 0);
    CHECK_EQ(lib % 2, 0u);
    CHECK(r.read_str(r.get32(lib + LN_NAME)) == "utility.library");
    CHECK_EQ(r.get8(lib + LN_TYPE), static_cast<u32>(NT_LIBRARY));
    CHECK_EQ(r.get16(lib + LIB_VERSION), kHombreLibVersion);
    CHECK_EQ(r.get16(lib + LIB_REVISION), kHombreLibRevision);
    CHECK(r.read_str(r.get32(lib + LIB_IDSTRING)) == "utility 60.0 (Hombre)\r\n");
    CHECK_EQ(r.get16(lib + LIB_POSSIZE), UtilityBase_SIZEOF);
    CHECK_EQ(r.get16(lib + LIB_NEGSIZE), (utility_lvo::GetUniqueID + 3) & ~3u);
    CHECK(g_lines.empty());

    // OpenLibrary finds it in exec's list.
    r.str(kData, "utility.library");
    r.cpu().a[1] = kData;
    r.cpu().d[0] = 37;
    CHECK_EQ(r.call_to_halt(kCall, g_exec.exec_base(), exec_lvo::OpenLibrary), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], lib);
    CHECK_EQ(r.get16(lib + LIB_OPENCNT), 1u);
}

void unimplemented_vectors_are_logged() {
    Rig r;
    CHECK_EQ(r.call(108), ExitReason::Unimplemented);  // private
    CHECK(logged("utility: unimplemented LVO -108"));
    CHECK_EQ(r.cpu().pc, r.base() - 108);
    g_lines.clear();
    CHECK_EQ(r.call(114), ExitReason::Unimplemented);  // private
    CHECK(logged("utility: unimplemented LVO -114"));
}

void get_tag_data_and_find_tag_item() {
    Rig r;
    const u32 more = r.tags(kData + 0x200, {{kTagUser + 7, 70}, {TAG_DONE, 0}});
    const u32 list = r.tags(kData, {{kTagUser + 1, 10},
                                    {TAG_IGNORE, kTagUser + 2},
                                    {TAG_SKIP, 1},
                                    {kTagUser + 3, 30},  // skipped
                                    {kTagUser + 4, 40},
                                    {TAG_MORE, more},
                                    {kTagUser + 9, 90}});  // never reached
    CHECK_EQ(r.get_tag_data(kTagUser + 1, 5, list), 10u);
    CHECK_EQ(r.get_tag_data(kTagUser + 4, 5, list), 40u);
    CHECK_EQ(r.get_tag_data(kTagUser + 7, 5, list), 70u);
    CHECK_EQ(r.get_tag_data(kTagUser + 3, 5, list), 5u);
    CHECK_EQ(r.get_tag_data(kTagUser + 9, 5, list), 5u);
    // The ti_Data of TAG_IGNORE is no tag; a control tag is never found.
    CHECK_EQ(r.get_tag_data(kTagUser + 2, 5, list), 5u);
    CHECK_EQ(r.get_tag_data(TAG_IGNORE, 5, list), 5u);
    // No list is not a list at address 0.
    r.put32(0, TAG_IGNORE);
    r.tags(8, {{kTagUser + 1, 10}});
    CHECK_EQ(r.get_tag_data(kTagUser + 1, 6, 0), 6u);
    r.tags(8, {{0, 0}});
    r.put32(0, 0);

    CHECK_EQ(r.find_tag_item(kTagUser + 4, list), list + 32);
    CHECK_EQ(r.find_tag_item(kTagUser + 7, list), more);
    CHECK_EQ(r.find_tag_item(kTagUser + 3, list), 0u);
    CHECK_EQ(r.find_tag_item(kTagUser + 1, 0), 0u);
    // A TAG_MORE to a null list ends the walk.
    const u32 cut = r.tags(kData + 0x300, {{kTagUser + 1, 11}, {TAG_MORE, 0}});
    CHECK_EQ(r.get_tag_data(kTagUser + 7, 5, cut), 5u);
    CHECK_EQ(r.get_tag_data(kTagUser + 1, 5, cut), 11u);
    CHECK(g_lines.empty());
}

void next_tag_item_moves_the_walk_on() {
    Rig r;
    const u32 more = r.tags(kData + 0x200, {{kTagUser + 7, 70}, {TAG_DONE, 0}});
    const u32 list = r.tags(kData, {{TAG_IGNORE, 0},
                                    {kTagUser + 1, 10},
                                    {TAG_SKIP, 0},
                                    {TAG_MORE, more}});
    const u32 walk = kData + 0x400;
    r.put32(walk, list);
    r.cpu().a[0] = walk;
    CHECK_EQ(r.result(utility_lvo::NextTagItem), list + 8);
    CHECK_EQ(r.get32(walk), list + 16);
    r.cpu().a[0] = walk;
    CHECK_EQ(r.result(utility_lvo::NextTagItem), more);
    CHECK_EQ(r.get32(walk), more + 8);
    r.cpu().a[0] = walk;
    CHECK_EQ(r.result(utility_lvo::NextTagItem), 0u);
    CHECK_EQ(r.get32(walk), 0u);
    r.cpu().a[0] = walk;
    CHECK_EQ(r.result(utility_lvo::NextTagItem), 0u);
}

void tag_walks_are_bounded() {
    Rig r;
    // A TAG_MORE that points back at itself.
    const u32 loop = r.tags(kData, {{TAG_MORE, kData}});
    CHECK_EQ(r.get_tag_data(kTagUser + 1, 5, loop), 5u);
    CHECK(logged("utility: tag list at $9000 has no end"));
    g_lines.clear();
    r.put32(kData + 0x400, loop);
    r.cpu().a[0] = kData + 0x400;
    CHECK_EQ(r.result(utility_lvo::NextTagItem), 0u);
    CHECK_EQ(r.get32(kData + 0x400), 0u);
    CHECK(logged("utility: tag list at $9000 has no end"));

    // The whole walk of one search shares one budget: a loop of control
    // tags around a tag that does not match ends after kMaxTagItems items,
    // not after kMaxTagItems for every item found.
    const u32 kLong = g_exec.raw_alloc(1u << 20, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(kLong != 0);
    constexpr u32 kIgnores = 1000;
    u32 at = kLong;
    for (u32 i = 0; i < kIgnores; ++i, at += ti_SIZEOF) {
        r.put32(at + ti_Tag, TAG_IGNORE);
    }
    r.put32(at + ti_Tag, kTagUser + 1);
    r.put32(at + ti_SIZEOF + ti_Tag, TAG_MORE);
    r.put32(at + ti_SIZEOF + ti_Data, kLong);
    g_lines.clear();
    CHECK_EQ(r.find_tag_item(kTagUser + 5, kLong), 0u);
    CHECK(logged_containing("has no end"));
    // A tag past kMaxTagItems items in all is not found, though no part of
    // the list between two items is that long.
    const u32 half = tags::kMaxTagItems / 2 + 1;
    at = kLong;
    for (u32 part = 0; part < 2; ++part) {
        for (u32 i = 0; i < half; ++i, at += ti_SIZEOF) {
            r.put32(at + ti_Tag, TAG_IGNORE);
        }
        r.put32(at + ti_Tag, kTagUser + 1 + part);
        r.put32(at + ti_Data, 7);
        at += ti_SIZEOF;
    }
    r.put32(at + ti_Tag, TAG_DONE);
    g_lines.clear();
    CHECK_EQ(r.get_tag_data(kTagUser + 1, 5, kLong), 7u);
    CHECK(g_lines.empty());
    CHECK_EQ(r.get_tag_data(kTagUser + 2, 5, kLong), 5u);
    CHECK(logged_containing("has no end"));

    // A list that leaves guest memory ends the run.
    CHECK_EQ(r.find_tag_item(kTagUser + 1, kTestGuestBytes - 4), 0u);
    r.cpu().d[0] = kTagUser + 1;
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.call(utility_lvo::FindTagItem), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    r.cpu().d[0] = kTagUser + 1;
    r.cpu().a[0] = kData + 1;
    CHECK_EQ(r.call(utility_lvo::GetTagData), ExitReason::AddressError);
}

void dates() {
    Rig r;
    CHECK_EQ(r.date2amiga(1978, 1, 1, 0, 0, 0), 0u);
    CHECK_EQ(r.date2amiga(1978, 1, 1, 23, 59, 59), 86399u);
    CHECK_EQ(r.date2amiga(1979, 1, 1, 0, 0, 0), 365u * 86400);
    CHECK_EQ(r.date2amiga(2000, 1, 1, 0, 0, 0), 694224000u);
    CHECK_EQ(r.date2amiga(2000, 3, 1, 0, 0, 0), 694224000u + 60 * 86400);  // a leap year
    CHECK_EQ(r.date2amiga(2100, 3, 1, 0, 0, 0) - r.date2amiga(2100, 2, 28, 0, 0, 0),
             86400u);  // and a century that is not one
    CHECK_EQ(r.date2amiga(1977, 12, 31, 0, 0, 0), static_cast<u32>(-86400));

    const struct {
        u32 seconds, y, mo, d, h, mi, s, wday;
    } cases[] = {
        {0, 1978, 1, 1, 0, 0, 0, 0},
        {86399, 1978, 1, 1, 23, 59, 59, 0},
        {86400, 1978, 1, 2, 0, 0, 0, 1},
        {694224000, 2000, 1, 1, 0, 0, 0, 6},
        {694224000 + 59 * 86400 + 45296, 2000, 2, 29, 12, 34, 56, 2},
        {0xFFFFFFFF, 2114, 2, 7, 6, 28, 15, 3},
    };
    for (const auto& c : cases) {
        for (u32 i = 0; i < CD_SIZE; ++i) {
            r.put8(kData + i, 0xAA);
        }
        r.cpu().d[0] = c.seconds;
        r.cpu().a[0] = kData;
        CHECK_EQ(r.call(utility_lvo::Amiga2Date), ExitReason::Halt);
        CHECK_EQ(r.get16(kData + cd_year), c.y);
        CHECK_EQ(r.get16(kData + cd_month), c.mo);
        CHECK_EQ(r.get16(kData + cd_mday), c.d);
        CHECK_EQ(r.get16(kData + cd_hour), c.h);
        CHECK_EQ(r.get16(kData + cd_min), c.mi);
        CHECK_EQ(r.get16(kData + cd_sec), c.s);
        CHECK_EQ(r.get16(kData + cd_wday), c.wday);
        CHECK_EQ(r.date2amiga(c.y, c.mo, c.d, c.h, c.mi, c.s), c.seconds);
    }
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.call(utility_lvo::Date2Amiga), ExitReason::BusError);
}

void check_dates() {
    Rig r;
    CHECK_EQ(r.check_date(2000, 2, 29, 12, 34, 56), 694224000u + 59 * 86400 + 45296);
    CHECK_EQ(r.check_date(1978, 1, 1, 0, 0, 1), 1u);
    CHECK_EQ(r.check_date(2114, 2, 7, 6, 28, 15), 0xFFFFFFFFu);
    CHECK_EQ(r.check_date(2114, 2, 7, 6, 28, 16), 0u);

    const struct {
        u32 y, mo, d, h, mi, s;
    } no_dates[] = {
        {1900, 2, 29, 0, 0, 0}, {2001, 2, 29, 0, 0, 0}, {2023, 4, 31, 0, 0, 0},
        {2000, 0, 1, 0, 0, 0},  {2000, 13, 1, 0, 0, 0}, {2000, 1, 0, 0, 0, 0},
        {2000, 1, 1, 24, 0, 0}, {2000, 1, 1, 0, 60, 0}, {2000, 1, 1, 0, 0, 60},
        {1977, 1, 1, 0, 0, 0},
    };
    for (const auto& c : no_dates) {
        CHECK_EQ(r.check_date(c.y, c.mo, c.d, c.h, c.mi, c.s), 0u);
    }
    CHECK_EQ(r.check_date(2000, 1, 1, 0, 0, 0, 9), 694224000u);
    r.cpu().a[0] = kTestGuestBytes;
    CHECK_EQ(r.call(utility_lvo::CheckDate), ExitReason::BusError);
}

void strings_without_regard_to_case() {
    Rig r;
    CHECK_EQ(r.compare("Hombre", "hOMBRE"), 0u);
    CHECK_EQ(r.compare("", ""), 0u);
    CHECK(static_cast<i64>(static_cast<__INT32_TYPE__>(r.compare("abc", "abd"))) < 0);
    CHECK(static_cast<i64>(static_cast<__INT32_TYPE__>(r.compare("abd", "ABC"))) > 0);
    CHECK(static_cast<i64>(static_cast<__INT32_TYPE__>(r.compare("ab", "abc"))) < 0);
    CHECK(static_cast<i64>(static_cast<__INT32_TYPE__>(r.compare("abc", "ab"))) > 0);
    CHECK_EQ(r.compare("\xE9t\xE9", "\xC9T\xC9"), 0u);
    CHECK(r.compare("\xF7", "\xD7") != 0);  // the division and multiplication signs

    CHECK_EQ(r.compare("abcX", "ABCy", utility_lvo::Strnicmp, 3), 0u);
    CHECK(r.compare("abcX", "ABCy", utility_lvo::Strnicmp, 4) != 0);
    CHECK_EQ(r.compare("abc", "xyz", utility_lvo::Strnicmp, 0), 0u);
    CHECK_EQ(r.compare("same", "SAME", utility_lvo::Strnicmp, 100), 0u);

    const struct {
        u32 in, up, low;
    } chars[] = {
        {'a', 'A', 'a'},   {'Z', 'Z', 'z'},   {'0', '0', '0'},   {0xE9, 0xC9, 0xE9},
        {0xC9, 0xC9, 0xE9}, {0xF7, 0xF7, 0xF7}, {0xD7, 0xD7, 0xD7}, {0xFF, 0xFF, 0xFF},
        {0xDF, 0xDF, 0xDF}, {0x1E0, 0xC0, 0xE0},
    };
    for (const auto& c : chars) {
        r.cpu().d[0] = c.in;
        CHECK_EQ(r.result(utility_lvo::ToUpper), c.up);
        r.cpu().d[0] = c.in;
        CHECK_EQ(r.result(utility_lvo::ToLower), c.low);
    }

    // A string that runs off the end of guest memory ends the run.
    r.put8(kTestGuestBytes - 1, 'x');
    r.cpu().a[0] = kTestGuestBytes - 1;
    r.cpu().a[1] = kTestGuestBytes - 1;
    CHECK_EQ(r.call(utility_lvo::Stricmp), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
}

}

// The 32-bit math vectors: products in D0 (64-bit ones high in D1, low in
// D0), quotient in D0 and remainder in D1.
void math_vectors() {
    Rig r;
    r.cpu().d[0] = 0xFFFFFFFE;  // -2
    r.cpu().d[1] = 7;
    CHECK_EQ(r.result(utility_lvo::SMult32), 0xFFFFFFF2u);
    r.cpu().d[0] = 0x10000;
    r.cpu().d[1] = 0x10001;
    CHECK_EQ(r.result(utility_lvo::UMult32), 0x10000u);
    r.cpu().d[0] = 0xFFFFFFF9;  // -7
    r.cpu().d[1] = 2;
    CHECK_EQ(r.result(utility_lvo::SDivMod32), 0xFFFFFFFDu);
    CHECK_EQ(r.cpu().d[1], 0xFFFFFFFFu);
    r.cpu().d[0] = 100;
    r.cpu().d[1] = 7;
    CHECK_EQ(r.result(utility_lvo::UDivMod32), 14u);
    CHECK_EQ(r.cpu().d[1], 2u);
    r.cpu().d[0] = 0xFFFFFFFF;
    r.cpu().d[1] = 0xFFFFFFFF;
    CHECK_EQ(r.result(utility_lvo::UMult64), 0x00000001u);
    CHECK_EQ(r.cpu().d[1], 0xFFFFFFFEu);
    r.cpu().d[0] = 0xFFFFFFFF;  // -1
    r.cpu().d[1] = 3;
    CHECK_EQ(r.result(utility_lvo::SMult64), 0xFFFFFFFDu);
    CHECK_EQ(r.cpu().d[1], 0xFFFFFFFFu);
    // Division by zero gives 0 and leaves the dividend as the remainder.
    r.cpu().d[0] = 5;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.result(utility_lvo::UDivMod32), 0u);
    CHECK_EQ(r.cpu().d[1], 5u);
}

// struct Hook
constexpr u32 h_Entry = 8;
constexpr u32 kHook = kData + 0x300;
constexpr u32 kSeen = kData + 0x400;  // where a test hook stores what it got

u32 make_hook(Rig& r, u32 at, u32 entry) {
    for (u32 i = 0; i < 20; ++i) {
        r.put8(at + i, 0);
    }
    r.put32(at + h_Entry, entry);
    return at;
}

void call_hook_pkt_runs_the_entry_with_hook_object_and_message() {
    Rig r;
    CHECK_EQ(utility_lvo::CallHookPkt, 102u);
    // The entry stores A0, A2 and A1, spoils D1, D7, A1 and A3 and returns
    // $12345678.
    r.code(kCode,
           {0x23C8, kSeen >> 16, kSeen & 0xFFFF,              // move.l a0,kSeen
            0x23CA, kSeen >> 16, (kSeen + 4) & 0xFFFF,        // move.l a2,kSeen+4
            0x23C9, kSeen >> 16, (kSeen + 8) & 0xFFFF,        // move.l a1,kSeen+8
            0x72FF,                                           // moveq #-1,d1
            0x7EFF,                                           // moveq #-1,d7
            0x93C9,                                           // suba.l a1,a1
            0x97CB,                                           // suba.l a3,a3
            0x203C, 0x1234, 0x5678,                           // move.l #$12345678,d0
            0x4E75});                                         // rts
    const u32 hook = make_hook(r, kHook, kCode);
    r.cpu().a[0] = hook;
    r.cpu().a[2] = 0x00AB0000;
    r.cpu().a[1] = 0x00CD0000;
    r.cpu().d[0] = 0x0D0D0D0D;
    r.cpu().d[1] = 0x11111111;
    r.cpu().d[7] = 0x77777777;
    r.cpu().a[3] = 0x33333333;
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), 0x12345678u);
    CHECK_EQ(r.get32(kSeen), hook);
    CHECK_EQ(r.get32(kSeen + 4), 0x00AB0000u);
    CHECK_EQ(r.get32(kSeen + 8), 0x00CD0000u);
    // Only D0 comes back changed.
    CHECK_EQ(r.cpu().d[1], 0x11111111u);
    CHECK_EQ(r.cpu().d[7], 0x77777777u);
    CHECK_EQ(r.cpu().a[0], hook);
    CHECK_EQ(r.cpu().a[1], 0x00CD0000u);
    CHECK_EQ(r.cpu().a[2], 0x00AB0000u);
    CHECK_EQ(r.cpu().a[3], 0x33333333u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void call_hook_pkt_without_a_hook_or_an_entry_returns_zero() {
    Rig r;
    r.cpu().d[0] = 0x55555555;
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kData;
    r.cpu().a[2] = kData;
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), 0u);

    r.cpu().d[0] = 0x55555555;
    r.cpu().a[0] = make_hook(r, kHook, 0);
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), 0u);
}

void a_hook_may_call_another_hook() {
    Rig r;
    constexpr u32 kInner = kCode + 0x100;
    constexpr u32 kInnerHook = kHook + 0x40;
    // The outer entry calls the inner hook through A6 and adds one to what
    // it returned; the inner one returns 41.
    r.code(kCode,
           {0x41F9, kInnerHook >> 16, kInnerHook & 0xFFFF,   // lea kInnerHook,a0
            0x4EAE, 0x10000 - utility_lvo::CallHookPkt,     // jsr CallHookPkt(a6)
            0x5280,                                          // addq.l #1,d0
            0x4E75});                                        // rts
    r.code(kInner, {0x7029, 0x4E75});                        // moveq #41,d0 ; rts
    make_hook(r, kInnerHook, kInner);
    r.cpu().a[0] = make_hook(r, kHook, kCode);
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), 42u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void a_hook_that_calls_itself_stops_at_the_nesting_limit() {
    Rig r;
    // The entry calls its own hook again and counts the levels on the way
    // back; the call exec refuses returns 0.
    r.code(kCode,
           {0x4EAE, 0x10000 - utility_lvo::CallHookPkt,     // jsr CallHookPkt(a6)
            0x5280,                                          // addq.l #1,d0
            0x4E75});                                        // rts
    r.cpu().a[0] = make_hook(r, kHook, kCode);
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0;
    const u32 levels = r.result(utility_lvo::CallHookPkt);
    CHECK(levels >= 1);
    CHECK(levels < 64);
    CHECK(logged("exec: calls into 68000 code nested too deep"));
    CHECK_EQ(r.cpu().a[7], kStack);

    // The levels were all given back: the same call nests as deep again.
    g_lines.clear();
    r.cpu().a[0] = kHook;
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), levels);
}

void a_hook_that_faults_ends_the_run_and_frees_its_nesting_level() {
    Rig r;
    r.code(kCode, {0x4AFC});  // illegal
    r.cpu().a[0] = make_hook(r, kHook, kCode);
    CHECK_EQ(r.call(utility_lvo::CallHookPkt), ExitReason::Illegal);

    // A hook that returns runs as before afterwards, as deep as before.
    r.cpu() = CpuState{};
    r.code(kCode, {0x4EAE, 0x10000 - utility_lvo::CallHookPkt, 0x5280, 0x4E75});
    r.cpu().a[0] = kHook;
    const u32 levels = r.result(utility_lvo::CallHookPkt);
    r.code(kCode, {0x4AFC});
    r.cpu().a[0] = kHook;
    CHECK_EQ(r.call(utility_lvo::CallHookPkt), ExitReason::Illegal);
    r.cpu() = CpuState{};
    r.code(kCode, {0x4EAE, 0x10000 - utility_lvo::CallHookPkt, 0x5280, 0x4E75});
    r.cpu().a[0] = kHook;
    CHECK_EQ(r.result(utility_lvo::CallHookPkt), levels);
}

void named_objects_live_in_name_spaces() {
    Rig r;
    auto alloc = [&](const char* name, u32 tags) {
        r.cpu().a[0] = r.str(kData + 0x400, name);
        r.cpu().a[1] = tags;
        return r.result(utility_lvo::AllocNamedObjectA);
    };
    auto add = [&](u32 space, u32 object) {
        r.cpu().a[0] = space;
        r.cpu().a[1] = object;
        return r.result(utility_lvo::AddNamedObject);
    };
    auto find = [&](u32 space, const char* name, u32 last) {
        r.cpu().a[0] = space;
        r.cpu().a[1] = name != nullptr ? r.str(kData + 0x500, name) : 0;
        r.cpu().a[2] = last;
        return r.result(utility_lvo::FindNamedObject);
    };
    auto one = [&](u32 lvo, u32 object) {
        r.cpu().a[0] = object;
        return r.result(lvo);
    };

    // Nothing is in the system's name space yet.
    CHECK_EQ(find(0, "Pattern", 0), 0u);

    // An object with user space, added to the system's name space and
    // found there without regard to case.
    const u32 user = r.tags(kData + 0x200, {{ANO_UserSpace, 64}, {TAG_DONE, 0}});
    const u32 pattern = alloc("Pattern", user);
    CHECK(pattern != 0);
    const u32 space = r.get32(pattern + no_Object);
    CHECK(space != 0);
    CHECK_EQ(r.get32(space), 0u);
    CHECK(r.read_str(one(utility_lvo::NamedObjectName, pattern)) == "Pattern");
    CHECK_EQ(add(0, pattern), 1u);
    CHECK_EQ(add(0, pattern), 0u);  // already in one
    CHECK_EQ(find(0, "PATTERN", 0), pattern);
    CHECK_EQ(find(0, "Other", 0), 0u);

    // Held by the find, it cannot be removed by another; once let go, it can.
    CHECK_EQ(find(0, "pattern", 0), pattern);
    CHECK_EQ(one(utility_lvo::AttemptRemNamedObject, pattern), 0u);
    one(utility_lvo::ReleaseNamedObject, pattern);
    CHECK_EQ(one(utility_lvo::AttemptRemNamedObject, pattern), 1u);
    CHECK_EQ(find(0, "Pattern", 0), 0u);

    // An object with a name space of its own that takes no duplicates and
    // minds case; its objects go in by priority.
    const u32 ns_tags = r.tags(kData + 0x240, {{ANO_NameSpace, 1},
                                               {ANO_Flags, NSF_NODUPS | NSF_CASE},
                                               {TAG_DONE, 0}});
    const u32 holder = alloc("Holder", ns_tags);
    const u32 low = alloc("Low", r.tags(kData + 0x280, {{ANO_Priority, 0xFFFFFFFB},
                                                       {TAG_DONE, 0}}));
    const u32 high = alloc("High", r.tags(kData + 0x2C0, {{ANO_Priority, 5}, {TAG_DONE, 0}}));
    const u32 twin = alloc("High", 0);
    CHECK_EQ(add(holder, low), 1u);
    CHECK_EQ(add(holder, high), 1u);
    CHECK_EQ(add(holder, twin), 0u);  // a duplicate name
    CHECK_EQ(add(pattern, twin), 0u);  // no name space there
    CHECK_EQ(find(holder, "high", 0), 0u);
    CHECK_EQ(find(holder, nullptr, 0), high);
    CHECK_EQ(find(holder, nullptr, high), low);
    CHECK_EQ(find(holder, nullptr, low), 0u);

    // RemNamedObject waits for the last holder and replies the message.
    // A port that only queues: PA_IGNORE and an empty message list.
    const u32 port = kData + 0x600;
    r.put8(port + 8, NT_MSGPORT);
    r.put8(port + mp_Flags, PA_IGNORE);
    r.put32(port + mp_MsgList, port + mp_MsgList + 4);
    r.put32(port + mp_MsgList + 4, 0);
    r.put32(port + mp_MsgList + 8, port + mp_MsgList);
    const u32 message = kData + 0x640;
    r.put32(message + mn_ReplyPort, port);
    auto queued = [&]() {
        const u32 head = r.get32(port + mp_MsgList);
        return head == port + mp_MsgList + 4 ? 0u : head;
    };
    CHECK_EQ(find(holder, "High", 0), high);  // held twice now
    r.cpu().a[0] = high;
    r.cpu().a[1] = message;
    r.result(utility_lvo::RemNamedObject);
    CHECK_EQ(queued(), 0u);
    CHECK_EQ(find(holder, "High", 0), 0u);  // being removed
    one(utility_lvo::ReleaseNamedObject, high);
    CHECK_EQ(queued(), message);
    CHECK_EQ(find(holder, nullptr, 0), low);

    const u32 before = g_exec.free_bytes();
    one(utility_lvo::FreeNamedObject, twin);
    CHECK(g_exec.free_bytes() > before);

    // GetUniqueID counts up.
    const u32 first = r.result(utility_lvo::GetUniqueID);
    CHECK_EQ(r.result(utility_lvo::GetUniqueID), first + 1);
    CHECK(g_lines.empty());
}

void tag_lists_are_edited_cloned_and_freed() {
    Rig r;
    const u32 before = g_exec.free_bytes();
    // PackBoolTags: tag 1 sets bit 0, tag 2 clears bit 2, tag 3 is absent.
    const u32 map = r.tags(kData + 0x300, {{kTagUser + 1, 1}, {kTagUser + 2, 4},
                                          {kTagUser + 3, 8}, {TAG_DONE, 0}});
    const u32 list = r.tags(kData, {{kTagUser + 1, 9}, {kTagUser + 2, 0}, {TAG_DONE, 0}});
    r.cpu().d[0] = 0x0C;
    r.cpu().a[0] = list;
    r.cpu().a[1] = map;
    CHECK_EQ(r.result(utility_lvo::PackBoolTags), 0x09u);

    // TagInArray and FilterTagItems.
    const u32 array = kData + 0x400;
    r.put32(array, kTagUser + 2);
    r.put32(array + 4, TAG_DONE);
    r.cpu().d[0] = kTagUser + 2;
    r.cpu().a[0] = array;
    CHECK_EQ(r.result(utility_lvo::TagInArray), 1u);
    r.cpu().d[0] = kTagUser + 1;
    r.cpu().a[0] = array;
    CHECK_EQ(r.result(utility_lvo::TagInArray), 0u);
    r.cpu().a[0] = list;
    r.cpu().a[1] = array;
    r.cpu().d[0] = TAGFILTER_NOT;
    CHECK_EQ(r.result(utility_lvo::FilterTagItems), 1u);
    CHECK_EQ(r.get32(list + 8), TAG_IGNORE);
    CHECK_EQ(r.get32(list), kTagUser + 1);

    // MapTags renames tag 1 to tag 7 and drops what the map lacks.
    const u32 mapped = r.tags(kData + 0x500, {{kTagUser + 1, 1}, {kTagUser + 5, 5},
                                             {TAG_DONE, 0}});
    const u32 renames = r.tags(kData + 0x540, {{kTagUser + 1, kTagUser + 7}, {TAG_DONE, 0}});
    r.cpu().a[0] = mapped;
    r.cpu().a[1] = renames;
    r.cpu().d[0] = MAP_REMOVE_NOT_FOUND;
    r.call(utility_lvo::MapTags);
    CHECK_EQ(r.get32(mapped), kTagUser + 7);
    CHECK_EQ(r.get32(mapped + 8), TAG_IGNORE);

    // CloneTagItems follows TAG_MORE and passes control tags over;
    // RefreshTagItemClones copies the data again; FreeTagItems frees.
    const u32 more = r.tags(kData + 0x600, {{kTagUser + 4, 40}, {TAG_DONE, 0}});
    const u32 source = r.tags(kData + 0x640, {{kTagUser + 3, 30}, {TAG_IGNORE, 0},
                                             {TAG_MORE, more}});
    r.cpu().a[0] = source;
    const u32 clone = r.result(utility_lvo::CloneTagItems);
    CHECK(clone != 0);
    CHECK_EQ(r.get32(clone), kTagUser + 3);
    CHECK_EQ(r.get32(clone + 8), kTagUser + 4);
    CHECK_EQ(r.get32(clone + 12), 40u);
    CHECK_EQ(r.get32(clone + 16), TAG_DONE);
    r.put32(more + 4, 41);
    r.cpu().a[0] = clone;
    r.cpu().a[1] = source;
    r.call(utility_lvo::RefreshTagItemClones);
    CHECK_EQ(r.get32(clone + 12), 41u);
    r.cpu().a[0] = clone;
    r.call(utility_lvo::FreeTagItems);
    r.cpu().d[0] = 3;
    const u32 fresh = r.result(utility_lvo::AllocateTagItems);
    CHECK(fresh != 0);
    CHECK_EQ(r.get32(fresh + 16), 0u);
    r.cpu().a[0] = fresh;
    r.call(utility_lvo::FreeTagItems);
    CHECK_EQ(g_exec.free_bytes(), before);
}

void structures_are_packed_and_unpacked_by_tags() {
    Rig r;
    constexpr u32 kWord = 0x08000000;
    constexpr u32 kLong = 0x10000000;
    constexpr u32 kBit = 0x18000000;
    constexpr u32 kSigned = 0x80000000;
    constexpr u32 kPackOnly = 0x40000000;
    constexpr u32 kUnpackOnly = 0x20000000;
    constexpr u32 kExists = 0x04000000;
    const auto entry = [](u32 flags, u32 tag, u32 bit, u32 offset) {
        return flags | (tag << 16) | (bit << 13) | offset;
    };
    const u32 base = kTagUser + 100;
    const u32 table = kData + 0x700;
    const u32 pack = kData + 0x800;
    const u32 list = kData + 0x900;
    const u32 results = kData + 0xA00;

    // Tags 1 to 9 of the first base and tags 1 to 3 of the second, over a
    // structure of 28 bytes.
    r.put32(table, base);
    r.put32(table + 4, entry(kLong, 1, 0, 0));
    r.put32(table + 8, entry(kWord, 2, 0, 4));
    r.put32(table + 12, entry(0, 3, 0, 6));
    r.put32(table + 16, entry(kWord | kSigned, 4, 0, 8));
    r.put32(table + 20, entry(kSigned, 5, 0, 10));
    r.put32(table + 24, entry(kBit, 6, 3, 11));
    r.put32(table + 28, entry(kBit | kSigned, 7, 4, 11));
    r.put32(table + 32, entry(kBit | kExists, 8, 0, 12));
    r.put32(table + 36, entry(kBit | kExists | kSigned, 9, 1, 12));
    r.put32(table + 40, 0xFFFFFFFF);
    r.put32(table + 44, kTagUser + 500);
    r.put32(table + 48, entry(kWord, 1, 0, 16));
    r.put32(table + 52, entry(kWord, 1, 0, 18));
    r.put32(table + 56, entry(kLong | kUnpackOnly, 2, 0, 20));
    r.put32(table + 60, entry(kLong | kPackOnly, 3, 0, 24));
    r.put32(table + 64, 0);

    r.tags(list, {{base + 1, 0x11223344},
                  {base + 2, 0xAAAABBBB},
                  {base + 3, 0xCCCCCCDD},
                  {base + 4, 0xFFFFFFFE},
                  {base + 5, 0xFFFFFFFD},
                  {base + 6, 5},
                  {base + 7, 5},
                  {base + 8, 0},
                  {base + 9, 0},
                  {kTagUser + 501, 0x7777},
                  {kTagUser + 502, 0x1234},
                  {kTagUser + 503, 0x4321},
                  {base + 1, 0x55},  // the first of its tag is the one
                  {TAG_DONE, 0}});
    auto packed = [&](u32 tags_at) {
        r.cpu().a[0] = pack;
        r.cpu().a[1] = table;
        r.cpu().a[2] = tags_at;
        return r.result(utility_lvo::PackStructureTags);
    };
    auto filled = [&](u32 v) {
        for (u32 i = 0; i < 28; ++i) {
            r.put8(pack + i, v);
        }
    };

    // A bit is set or cleared in what is there, and a tag with EXISTS counts
    // as true whatever its data.
    filled(0xFF);
    CHECK_EQ(packed(list), 12u);
    CHECK_EQ(r.get32(pack), 0x11223344u);
    CHECK_EQ(r.get32(pack + 4), 0xBBBBDDFFu);
    CHECK_EQ(r.get32(pack + 8), 0xFFFEFDEFu);
    CHECK_EQ(r.get32(pack + 12), 0xFDFFFFFFu);
    CHECK_EQ(r.get32(pack + 16), 0x77777777u);
    CHECK_EQ(r.get32(pack + 20), 0xFFFFFFFFu);  // unpack only
    CHECK_EQ(r.get32(pack + 24), 0x00004321u);  // pack only, of the second base

    filled(0);
    CHECK_EQ(packed(list), 12u);
    CHECK_EQ(r.get32(pack), 0x11223344u);
    CHECK_EQ(r.get32(pack + 4), 0xBBBBDD00u);
    CHECK_EQ(r.get32(pack + 8), 0xFFFEFD08u);
    CHECK_EQ(r.get32(pack + 12), 0x01000000u);
    CHECK_EQ(r.get32(pack + 16), 0x77777777u);
    CHECK_EQ(r.get32(pack + 20), 0u);
    CHECK_EQ(r.get32(pack + 24), 0x00004321u);

    // A tag the list lacks changes nothing and is not counted.
    const u32 few = r.tags(kData + 0x980, {{base + 6, 0}, {base + 7, 0}, {TAG_DONE, 0}});
    filled(0xFF);
    CHECK_EQ(packed(few), 2u);
    CHECK_EQ(r.get8(pack + 11), 0xF7u);
    CHECK_EQ(r.get32(pack), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(pack + 24), 0xFFFFFFFFu);

    // No list at all.
    CHECK_EQ(packed(0), 0u);

    // Unpack writes a long of its own at the address in ti_Data.
    r.put32(pack, 0x89ABCDEF);
    r.put32(pack + 4, 0x8001F0FF);
    r.put32(pack + 8, 0x8002FE18);
    r.put32(pack + 12, 0x03000000);
    r.put32(pack + 16, 0x11112222);
    r.put32(pack + 20, 0xDEADBEEF);
    r.put32(pack + 24, 0xCAFEBABE);
    for (u32 i = 0; i < 13; ++i) {
        r.put32(results + i * 4, 0x5A5A5A5A);
    }
    r.tags(list, {{base + 1, results},
                  {base + 2, results + 4},
                  {base + 3, results + 8},
                  {base + 4, results + 12},
                  {base + 5, results + 16},
                  {base + 6, results + 20},
                  {base + 7, results + 24},
                  {base + 8, results + 28},
                  {base + 9, results + 32},
                  {kTagUser + 501, results + 36},
                  {kTagUser + 502, results + 40},
                  {kTagUser + 503, results + 44},
                  {base + 1, results + 48},  // the first of its tag is the one
                  {TAG_DONE, 0}});
    r.cpu().a[0] = pack;
    r.cpu().a[1] = table;
    r.cpu().a[2] = list;
    CHECK_EQ(r.result(utility_lvo::UnpackStructureTags), 12u);
    CHECK_EQ(r.get32(results), 0x89ABCDEFu);
    CHECK_EQ(r.get32(results + 4), 0x00008001u);
    CHECK_EQ(r.get32(results + 8), 0x000000F0u);
    CHECK_EQ(r.get32(results + 12), 0xFFFF8002u);
    CHECK_EQ(r.get32(results + 16), 0xFFFFFFFEu);
    CHECK_EQ(r.get32(results + 20), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(results + 24), 0u);
    CHECK_EQ(r.get32(results + 28), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(results + 32), 0u);
    CHECK_EQ(r.get32(results + 36), 0x00002222u);  // the word at 18, the last of its tag
    CHECK_EQ(r.get32(results + 40), 0xDEADBEEFu);  // unpack only
    CHECK_EQ(r.get32(results + 44), 0x5A5A5A5Au);  // no entry has its tag
    CHECK_EQ(r.get32(results + 48), 0x5A5A5A5Au);  // the second item of its tag
    CHECK(g_lines.empty());
}

void tag_changes_are_filtered_and_applied() {
    Rig r;
    // FilterTagChanges: a change that gives a tag the data the original has
    // becomes TAG_IGNORE.
    const u32 change = r.tags(kData, {{kTagUser + 1, 10},
                                      {kTagUser + 2, 20},
                                      {kTagUser + 3, 30},
                                      {kTagUser + 1, 11},
                                      {TAG_DONE, 0}});
    const u32 original = r.tags(kData + 0x100, {{kTagUser + 1, 10},
                                                 {kTagUser + 2, 99},
                                                 {TAG_IGNORE, 5},
                                                 {kTagUser + 4, 40},
                                                 {TAG_DONE, 0}});
    r.cpu().a[0] = change;
    r.cpu().a[1] = original;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.call(utility_lvo::FilterTagChanges), ExitReason::Halt);
    CHECK_EQ(r.get32(change), TAG_IGNORE);
    CHECK_EQ(r.get32(change + 8), kTagUser + 2);
    CHECK_EQ(r.get32(change + 12), 20u);
    CHECK_EQ(r.get32(change + 16), kTagUser + 3);
    CHECK_EQ(r.get32(change + 24), kTagUser + 1);
    CHECK_EQ(r.get32(change + 28), 11u);
    CHECK_EQ(r.get32(change + 32), TAG_DONE);
    // Without apply the original is left as it was.
    CHECK_EQ(r.get32(original), kTagUser + 1);
    CHECK_EQ(r.get32(original + 4), 10u);
    CHECK_EQ(r.get32(original + 12), 99u);
    CHECK_EQ(r.get32(original + 24), kTagUser + 4);
    CHECK_EQ(r.get32(original + 28), 40u);

    // With apply the changes the original does not have go into it.
    r.tags(kData, {{kTagUser + 1, 10}, {kTagUser + 2, 20}, {kTagUser + 3, 30},
                   {kTagUser + 1, 11}, {TAG_DONE, 0}});
    r.tags(kData + 0x100, {{kTagUser + 1, 10}, {kTagUser + 2, 99}, {TAG_IGNORE, 5},
                           {kTagUser + 4, 40}, {TAG_DONE, 0}});
    r.cpu().a[0] = change;
    r.cpu().a[1] = original;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(utility_lvo::FilterTagChanges), ExitReason::Halt);
    CHECK_EQ(r.get32(change), TAG_IGNORE);
    CHECK_EQ(r.get32(change + 28), 11u);
    CHECK_EQ(r.get32(original), kTagUser + 1);
    CHECK_EQ(r.get32(original + 4), 11u);
    CHECK_EQ(r.get32(original + 12), 20u);
    CHECK_EQ(r.get32(original + 28), 40u);

    // A null list on either side changes nothing and does not fault.
    r.cpu().a[0] = 0;
    r.cpu().a[1] = original;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(utility_lvo::FilterTagChanges), ExitReason::Halt);
    r.cpu().a[0] = change;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.call(utility_lvo::FilterTagChanges), ExitReason::Halt);
    CHECK_EQ(r.get32(change), TAG_IGNORE);

    // ApplyTagChanges: every item of the list takes the data of the first
    // change with its tag.
    const u32 list = r.tags(kData + 0x200, {{kTagUser + 1, 1},
                                            {kTagUser + 2, 2},
                                            {kTagUser + 1, 3},
                                            {kTagUser + 9, 9},
                                            {TAG_DONE, 0}});
    const u32 changes = r.tags(kData + 0x300, {{kTagUser + 1, 10},
                                               {kTagUser + 2, 20},
                                               {kTagUser + 1, 33},
                                               {TAG_DONE, 0}});
    r.cpu().a[0] = list;
    r.cpu().a[1] = changes;
    CHECK_EQ(r.call(utility_lvo::ApplyTagChanges), ExitReason::Halt);
    CHECK_EQ(r.get32(list), kTagUser + 1);
    CHECK_EQ(r.get32(list + 4), 10u);
    CHECK_EQ(r.get32(list + 12), 20u);
    CHECK_EQ(r.get32(list + 20), 10u);
    CHECK_EQ(r.get32(list + 28), 9u);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(utility_lvo::ApplyTagChanges), ExitReason::Halt);
    r.cpu().a[0] = list;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.call(utility_lvo::ApplyTagChanges), ExitReason::Halt);
    CHECK_EQ(r.get32(list + 4), 10u);
    CHECK(g_lines.empty());
}

int main() {
    tag_lists_are_edited_cloned_and_freed();
    structures_are_packed_and_unpacked_by_tags();
    tag_changes_are_filtered_and_applied();
    named_objects_live_in_name_spaces();
    utility_base_is_built();
    unimplemented_vectors_are_logged();
    math_vectors();
    get_tag_data_and_find_tag_item();
    next_tag_item_moves_the_walk_on();
    tag_walks_are_bounded();
    dates();
    check_dates();
    strings_without_regard_to_case();
    call_hook_pkt_runs_the_entry_with_hook_object_and_message();
    call_hook_pkt_without_a_hook_or_an_entry_returns_zero();
    a_hook_may_call_another_hook();
    a_hook_that_calls_itself_stops_at_the_nesting_limit();
    a_hook_that_faults_ends_the_run_and_frees_its_nesting_level();
    return check::finish("test_utility");
}
