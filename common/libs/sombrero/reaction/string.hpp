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

#include "edit_gadget.hpp"

// gadgets/string.gadget: a field for a line of text. EditGadget tells how it
// is edited.
//
// The targets hear of a text by GA_ID and STRINGA_TextVal, or
// STRINGA_LongVal once that attribute was set, when the editing ends and
// with STRINGA_InterimUpdates at each change. STRINGA_MaxChars counts the
// closing NUL, as strgclass does. Of STRINGA_HookType the postal code and
// the amount of money, which no rule is given for, allow any text. A
// program's own STRINGA_EditHook works beside a hook type. STRINGA_AltKeyMap
// is kept but not used, and GA_BackFill is not used: the theme gives the
// ground. STRINGA_Pens and STRINGA_ActivePens take their pens in place of
// it.
//
// Not there: the attributes only AmigaOS 4 has, STRINGA_RelVerifySpecial,
// _ASLTags, _MarkActive, _DisablePopup, _MinVal and _MaxVal. The NDK gives
// _ASLTags the number of STRINGA_InterimUpdates, 0x85055013, which it is
// taken for here, as on AmigaOS 3.2: a tag list turns the updates on.

namespace hombre::reaction {

class String : public EditGadget {
public:
    static constexpr const char* kLeaf = "string.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 STRING_GetClass();  // gate: STRING_GetClass

private:
    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
};

}
