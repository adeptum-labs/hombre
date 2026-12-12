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

namespace hombre::bsdsocket_lvo {

inline constexpr u32 socket = 30;
inline constexpr u32 bind = 36;
inline constexpr u32 listen = 42;
inline constexpr u32 accept = 48;
inline constexpr u32 connect = 54;
inline constexpr u32 sendto = 60;
inline constexpr u32 send = 66;
inline constexpr u32 recvfrom = 72;
inline constexpr u32 recv = 78;
inline constexpr u32 shutdown = 84;
inline constexpr u32 setsockopt = 90;
inline constexpr u32 getsockopt = 96;
inline constexpr u32 getsockname = 102;
inline constexpr u32 getpeername = 108;
inline constexpr u32 IoctlSocket = 114;
inline constexpr u32 CloseSocket = 120;
inline constexpr u32 WaitSelect = 126;
inline constexpr u32 SetSocketSignals = 132;
inline constexpr u32 getdtablesize = 138;
inline constexpr u32 ObtainSocket = 144;
inline constexpr u32 ReleaseSocket = 150;
inline constexpr u32 ReleaseCopyOfSocket = 156;
inline constexpr u32 Errno = 162;
inline constexpr u32 SetErrnoPtr = 168;
inline constexpr u32 Inet_NtoA = 174;
inline constexpr u32 inet_addr = 180;
inline constexpr u32 Inet_LnaOf = 186;
inline constexpr u32 Inet_NetOf = 192;
inline constexpr u32 Inet_MakeAddr = 198;
inline constexpr u32 inet_network = 204;
inline constexpr u32 gethostbyname = 210;
inline constexpr u32 gethostbyaddr = 216;
inline constexpr u32 getnetbyname = 222;
inline constexpr u32 getnetbyaddr = 228;
inline constexpr u32 getservbyname = 234;
inline constexpr u32 getservbyport = 240;
inline constexpr u32 getprotobyname = 246;
inline constexpr u32 getprotobynumber = 252;
inline constexpr u32 vsyslog = 258;
inline constexpr u32 Dup2Socket = 264;
inline constexpr u32 sendmsg = 270;
inline constexpr u32 recvmsg = 276;
inline constexpr u32 gethostname = 282;
inline constexpr u32 gethostid = 288;
inline constexpr u32 SocketBaseTagList = 294;
inline constexpr u32 GetSocketEvents = 300;
inline constexpr u32 bpf_open = 366;
inline constexpr u32 bpf_close = 372;
inline constexpr u32 bpf_read = 378;
inline constexpr u32 bpf_write = 384;
inline constexpr u32 bpf_set_notify_mask = 390;
inline constexpr u32 bpf_set_interrupt_mask = 396;
inline constexpr u32 bpf_ioctl = 402;
inline constexpr u32 bpf_data_waiting = 408;
inline constexpr u32 AddRouteTagList = 414;
inline constexpr u32 DeleteRouteTagList = 420;
inline constexpr u32 ChangeRouteTagList = 426;
inline constexpr u32 FreeRouteInfo = 432;
inline constexpr u32 GetRouteInfo = 438;
inline constexpr u32 AddInterfaceTagList = 444;
inline constexpr u32 ConfigureInterfaceTagList = 450;
inline constexpr u32 ReleaseInterfaceList = 456;
inline constexpr u32 ObtainInterfaceList = 462;
inline constexpr u32 QueryInterfaceTagList = 468;
inline constexpr u32 CreateAddrAllocMessageA = 474;
inline constexpr u32 DeleteAddrAllocMessage = 480;
inline constexpr u32 BeginInterfaceConfig = 486;
inline constexpr u32 AbortInterfaceConfig = 492;
inline constexpr u32 AddNetMonitorHookTagList = 498;
inline constexpr u32 RemoveNetMonitorHook = 504;
inline constexpr u32 GetNetworkStatistics = 510;
inline constexpr u32 AddDomainNameServer = 516;
inline constexpr u32 RemoveDomainNameServer = 522;
inline constexpr u32 ReleaseDomainNameServerList = 528;
inline constexpr u32 ObtainDomainNameServerList = 534;
inline constexpr u32 setnetent = 540;
inline constexpr u32 endnetent = 546;
inline constexpr u32 getnetent = 552;
inline constexpr u32 setprotoent = 558;
inline constexpr u32 endprotoent = 564;
inline constexpr u32 getprotoent = 570;
inline constexpr u32 setservent = 576;
inline constexpr u32 endservent = 582;
inline constexpr u32 getservent = 588;
inline constexpr u32 inet_aton = 594;
inline constexpr u32 inet_ntop = 600;
inline constexpr u32 inet_pton = 606;
inline constexpr u32 In_LocalAddr = 612;
inline constexpr u32 In_CanForward = 618;
inline constexpr u32 mbuf_copym = 624;
inline constexpr u32 mbuf_copyback = 630;
inline constexpr u32 mbuf_copydata = 636;
inline constexpr u32 mbuf_free = 642;
inline constexpr u32 mbuf_freem = 648;
inline constexpr u32 mbuf_get = 654;
inline constexpr u32 mbuf_gethdr = 660;
inline constexpr u32 mbuf_prepend = 666;
inline constexpr u32 mbuf_cat = 672;
inline constexpr u32 mbuf_adj = 678;
inline constexpr u32 mbuf_pullup = 684;
inline constexpr u32 ProcessIsServer = 690;
inline constexpr u32 ObtainServerSocket = 696;
inline constexpr u32 GetDefaultDomainName = 702;
inline constexpr u32 SetDefaultDomainName = 708;
inline constexpr u32 ObtainRoadshowData = 714;
inline constexpr u32 ReleaseRoadshowData = 720;
inline constexpr u32 ChangeRoadshowData = 726;
inline constexpr u32 RemoveInterface = 732;
inline constexpr u32 gethostbyname_r = 738;
inline constexpr u32 gethostbyaddr_r = 744;
inline constexpr u32 ipf_open = 762;
inline constexpr u32 ipf_close = 768;
inline constexpr u32 ipf_ioctl = 774;
inline constexpr u32 ipf_log_read = 780;
inline constexpr u32 ipf_log_data_waiting = 786;
inline constexpr u32 ipf_set_notify_mask = 792;
inline constexpr u32 ipf_set_interrupt_mask = 798;
inline constexpr u32 freeaddrinfo = 804;
inline constexpr u32 getaddrinfo = 810;
inline constexpr u32 gai_strerror = 816;
inline constexpr u32 getnameinfo = 822;

}
