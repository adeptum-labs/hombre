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

// Looking hosts up.
// TODO: write these; until then they answer ENOSYS.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

void BsdNatives::gethostbyname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostbyname);
}

void BsdNatives::gethostbyaddr(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostbyaddr);
}

void BsdNatives::gethostbyname_r(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostbyname_r);
}

void BsdNatives::gethostbyaddr_r(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostbyaddr_r);
}

void BsdNatives::freeaddrinfo(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::freeaddrinfo);
}

void BsdNatives::getaddrinfo(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getaddrinfo);
}

void BsdNatives::getnameinfo(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getnameinfo);
}

}
