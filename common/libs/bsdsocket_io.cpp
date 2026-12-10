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

// Sending and receiving.
// TODO: write these; until then they answer ENOSYS.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

void BsdNatives::sendto(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::sendto);
}

void BsdNatives::send(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::send);
}

void BsdNatives::recvfrom(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::recvfrom);
}

void BsdNatives::recv(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::recv);
}

void BsdNatives::sendmsg(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::sendmsg);
}

void BsdNatives::recvmsg(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::recvmsg);
}

}
