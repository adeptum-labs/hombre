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

// Address text, the databases of services, protocols and networks, the host's own name and the log.
// TODO: write these; until then they answer ENOSYS.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

void BsdNatives::Inet_NtoA(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::Inet_NtoA);
}

void BsdNatives::inet_addr(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::inet_addr);
}

void BsdNatives::Inet_LnaOf(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::Inet_LnaOf);
}

void BsdNatives::Inet_NetOf(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::Inet_NetOf);
}

void BsdNatives::Inet_MakeAddr(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::Inet_MakeAddr);
}

void BsdNatives::inet_network(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::inet_network);
}

void BsdNatives::getnetbyname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getnetbyname);
}

void BsdNatives::getnetbyaddr(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getnetbyaddr);
}

void BsdNatives::getservbyname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getservbyname);
}

void BsdNatives::getservbyport(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getservbyport);
}

void BsdNatives::getprotobyname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getprotobyname);
}

void BsdNatives::getprotobynumber(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getprotobynumber);
}

void BsdNatives::vsyslog(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::vsyslog);
}

void BsdNatives::gethostname(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostname);
}

void BsdNatives::gethostid(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gethostid);
}

void BsdNatives::setnetent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::setnetent);
}

void BsdNatives::endnetent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::endnetent);
}

void BsdNatives::getnetent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getnetent);
}

void BsdNatives::setprotoent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::setprotoent);
}

void BsdNatives::endprotoent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::endprotoent);
}

void BsdNatives::getprotoent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getprotoent);
}

void BsdNatives::setservent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::setservent);
}

void BsdNatives::endservent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::endservent);
}

void BsdNatives::getservent(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::getservent);
}

void BsdNatives::inet_aton(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::inet_aton);
}

void BsdNatives::inet_ntop(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::inet_ntop);
}

void BsdNatives::inet_pton(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::inet_pton);
}

void BsdNatives::In_LocalAddr(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::In_LocalAddr);
}

void BsdNatives::In_CanForward(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::In_CanForward);
}

void BsdNatives::gai_strerror(void* ctx, m68k::Machine& m) {
    not_yet(ctx, m, bsdsocket_lvo::gai_strerror);
}

}
