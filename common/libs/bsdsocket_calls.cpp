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

// The socket calls: making, naming, connecting and closing sockets.
// TODO: write these; until then they answer ENOSYS.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

void BsdNatives::socket(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::socket);
}

void BsdNatives::bind(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::bind);
}

void BsdNatives::listen(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::listen);
}

void BsdNatives::accept(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::accept);
}

void BsdNatives::connect(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::connect);
}

void BsdNatives::shutdown(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::shutdown);
}

void BsdNatives::setsockopt(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::setsockopt);
}

void BsdNatives::getsockopt(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getsockopt);
}

void BsdNatives::getsockname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getsockname);
}

void BsdNatives::getpeername(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getpeername);
}

void BsdNatives::IoctlSocket(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::IoctlSocket);
}

void BsdNatives::CloseSocket(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::CloseSocket);
}

void BsdNatives::Dup2Socket(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::Dup2Socket);
}

}
