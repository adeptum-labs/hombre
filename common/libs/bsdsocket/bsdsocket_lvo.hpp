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

#include "../../types.hpp"

namespace hombre {

// Library vector offsets of bsdsocket.library, n of LVO -n.
namespace bsdsocket_lvo {

constexpr u32 socket = 30;
constexpr u32 bind = 36;
constexpr u32 listen = 42;
constexpr u32 accept = 48;
constexpr u32 connect = 54;
constexpr u32 sendto = 60;
constexpr u32 send = 66;
constexpr u32 recvfrom = 72;
constexpr u32 recv = 78;
constexpr u32 shutdown = 84;
constexpr u32 setsockopt = 90;
constexpr u32 getsockopt = 96;
constexpr u32 getsockname = 102;
constexpr u32 getpeername = 108;
constexpr u32 IoctlSocket = 114;
constexpr u32 CloseSocket = 120;
constexpr u32 WaitSelect = 126;
constexpr u32 SetSocketSignals = 132;
constexpr u32 getdtablesize = 138;
constexpr u32 ObtainSocket = 144;
constexpr u32 ReleaseSocket = 150;
constexpr u32 ReleaseCopyOfSocket = 156;
constexpr u32 Errno = 162;
constexpr u32 SetErrnoPtr = 168;
constexpr u32 Inet_NtoA = 174;
constexpr u32 inet_addr = 180;
constexpr u32 Inet_LnaOf = 186;
constexpr u32 Inet_NetOf = 192;
constexpr u32 Inet_MakeAddr = 198;
constexpr u32 inet_network = 204;
constexpr u32 gethostbyname = 210;
constexpr u32 gethostbyaddr = 216;
constexpr u32 getnetbyname = 222;
constexpr u32 getnetbyaddr = 228;
constexpr u32 getservbyname = 234;
constexpr u32 getservbyport = 240;
constexpr u32 getprotobyname = 246;
constexpr u32 getprotobynumber = 252;
constexpr u32 vsyslog = 258;
constexpr u32 Dup2Socket = 264;
constexpr u32 sendmsg = 270;
constexpr u32 recvmsg = 276;
constexpr u32 gethostname = 282;
constexpr u32 gethostid = 288;
constexpr u32 SocketBaseTagList = 294;
constexpr u32 GetSocketEvents = 300;
constexpr u32 bpf_open = 366;
constexpr u32 bpf_close = 372;
constexpr u32 bpf_read = 378;
constexpr u32 bpf_write = 384;
constexpr u32 bpf_set_notify_mask = 390;
constexpr u32 bpf_set_interrupt_mask = 396;
constexpr u32 bpf_ioctl = 402;
constexpr u32 bpf_data_waiting = 408;
constexpr u32 AddRouteTagList = 414;
constexpr u32 DeleteRouteTagList = 420;
constexpr u32 ChangeRouteTagList = 426;
constexpr u32 FreeRouteInfo = 432;
constexpr u32 GetRouteInfo = 438;
constexpr u32 AddInterfaceTagList = 444;
constexpr u32 ConfigureInterfaceTagList = 450;
constexpr u32 ReleaseInterfaceList = 456;
constexpr u32 ObtainInterfaceList = 462;
constexpr u32 QueryInterfaceTagList = 468;
constexpr u32 CreateAddrAllocMessageA = 474;
constexpr u32 DeleteAddrAllocMessage = 480;
constexpr u32 BeginInterfaceConfig = 486;
constexpr u32 AbortInterfaceConfig = 492;
constexpr u32 AddNetMonitorHookTagList = 498;
constexpr u32 RemoveNetMonitorHook = 504;
constexpr u32 GetNetworkStatistics = 510;
constexpr u32 AddDomainNameServer = 516;
constexpr u32 RemoveDomainNameServer = 522;
constexpr u32 ReleaseDomainNameServerList = 528;
constexpr u32 ObtainDomainNameServerList = 534;
constexpr u32 setnetent = 540;
constexpr u32 endnetent = 546;
constexpr u32 getnetent = 552;
constexpr u32 setprotoent = 558;
constexpr u32 endprotoent = 564;
constexpr u32 getprotoent = 570;
constexpr u32 setservent = 576;
constexpr u32 endservent = 582;
constexpr u32 getservent = 588;
constexpr u32 inet_aton = 594;
constexpr u32 inet_ntop = 600;
constexpr u32 inet_pton = 606;
constexpr u32 In_LocalAddr = 612;
constexpr u32 In_CanForward = 618;
constexpr u32 mbuf_copym = 624;
constexpr u32 mbuf_copyback = 630;
constexpr u32 mbuf_copydata = 636;
constexpr u32 mbuf_free = 642;
constexpr u32 mbuf_freem = 648;
constexpr u32 mbuf_get = 654;
constexpr u32 mbuf_gethdr = 660;
constexpr u32 mbuf_prepend = 666;
constexpr u32 mbuf_cat = 672;
constexpr u32 mbuf_adj = 678;
constexpr u32 mbuf_pullup = 684;
constexpr u32 ProcessIsServer = 690;
constexpr u32 ObtainServerSocket = 696;
constexpr u32 GetDefaultDomainName = 702;
constexpr u32 SetDefaultDomainName = 708;
constexpr u32 ObtainRoadshowData = 714;
constexpr u32 ReleaseRoadshowData = 720;
constexpr u32 ChangeRoadshowData = 726;
constexpr u32 RemoveInterface = 732;
constexpr u32 gethostbyname_r = 738;
constexpr u32 gethostbyaddr_r = 744;
constexpr u32 ipf_open = 762;
constexpr u32 ipf_close = 768;
constexpr u32 ipf_ioctl = 774;
constexpr u32 ipf_log_read = 780;
constexpr u32 ipf_log_data_waiting = 786;
constexpr u32 ipf_set_notify_mask = 792;
constexpr u32 ipf_set_interrupt_mask = 798;
constexpr u32 freeaddrinfo = 804;
constexpr u32 getaddrinfo = 810;
constexpr u32 gai_strerror = 816;
constexpr u32 getnameinfo = 822;

}

}
