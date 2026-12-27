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

#include "integer.hpp"

#include <iterator>

namespace hombre::reaction {

bool Integer::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {
        {kLeaf, "gadgetclass", ndk::StringInfo_SIZEOF + ndk::StringExtend_SIZEOF, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "INTEGER_GetClass"}};
    begin(host.clip, true);
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Integer::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Integer>(ctx).get_class_body());
}

u32 Integer::INTEGER_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "INTEGER_GetClass", get_class_vector, 0,
                                      {},           false,             0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

}
