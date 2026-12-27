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

// gadgets/integer.gadget: a field for a whole number, with arrows beside it
// that step it by INTEGER_SkipVal for as long as they are held; the up and
// down keys do too. EditGadget tells how the number is edited.
//
// The number stays within INTEGER_Minimum and INTEGER_Maximum: what the
// program sets at once, what the user types when the editing ends. The
// targets hear of it by GA_ID and INTEGER_Number, and with OPUF_INTERIM
// while an arrow is held. The attributes of string.gadget work here too but
// for its text, its hook types and its MaxChars, for which there is
// INTEGER_MaxChars, without the closing NUL.

namespace hombre::reaction {

class Integer : public EditGadget {
public:
    static constexpr const char* kLeaf = "integer.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 INTEGER_GetClass();  // gate: INTEGER_GetClass

private:
    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
};

}
