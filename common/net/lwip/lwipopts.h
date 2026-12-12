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

// IPv4 only, without lwIP's own sockets. The kernel's network code and the
// socket layer call the stack one at a time, under the stack lock. Its heap is
// a buffer the caller gives it, and the loopback interface carries 127.0.0.1.

#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_ICMP 1
#define LWIP_RAW 1
#define LWIP_UDP 1
#define LWIP_TCP 1
#define LWIP_DHCP 1
#define LWIP_DHCP_DOES_ACD_CHECK 0
#define LWIP_ACD 0
#define LWIP_AUTOIP 0
#define LWIP_IGMP 0
#define LWIP_DNS 1
#define DNS_MAX_SERVERS 2
#define LWIP_NETIF_HOSTNAME 1
#define LWIP_NETIF_STATUS_CALLBACK 0
#define LWIP_NETIF_LINK_CALLBACK 0
#define LWIP_SINGLE_NETIF 0
#define LWIP_HAVE_LOOPIF 1
#define LWIP_NETIF_LOOPBACK 1
#define LWIP_LOOPBACK_MAX_PBUFS 64
#define LWIP_STATS 1
#define MEM_STATS 1
#define LINK_STATS 0
#define ETHARP_STATS 0
#define IP_STATS 0
#define IPFRAG_STATS 0
#define ICMP_STATS 0
#define UDP_STATS 0
#define TCP_STATS 0
#define MEMP_STATS 0
#define SYS_STATS 0
#define MIB2_STATS 0
#define LWIP_STATS_DISPLAY 0
#define LWIP_PROVIDE_ERRNO 1
#define LWIP_TCP_KEEPALIVE 1
#define SO_REUSE 1
#define TCP_LISTEN_BACKLOG 1
#define TCP_DEFAULT_LISTEN_BACKLOG 16
#define TCP_OOSEQ_MAX_PBUFS 4
#define DNS_TABLE_SIZE 32
#define LWIP_RANDOMIZE_INITIAL_LOCAL_PORTS 1
#define MEM_ALIGNMENT 8
#define MEM_SIZE (2048 * 1024)
#define MEM_LIBC_MALLOC 0
#define MEMP_MEM_MALLOC 1
#define LWIP_RAM_HEAP_POINTER hombre_lwip_heap
#define PBUF_POOL_SIZE 64
#define PBUF_POOL_BUFSIZE 1536
#define TCP_MSS 1460
#define TCP_WND (16 * TCP_MSS)
#define TCP_SND_BUF (16 * TCP_MSS)
#define TCP_SND_QUEUELEN (4 * TCP_SND_BUF / TCP_MSS)
#define TCP_OOSEQ_MAX_BYTES (4 * TCP_MSS)
#define TCP_MSL 15000UL

// With MEMP_MEM_MALLOC every pool comes from the heap, so these counts limit
// nothing; the socket layer keeps its own limits.
#define MEMP_NUM_TCP_SEG TCP_SND_QUEUELEN
#define MEMP_NUM_TCP_PCB 16
#define MEMP_NUM_TCP_PCB_LISTEN 8
#define MEMP_NUM_UDP_PCB 8
#define MEMP_NUM_SYS_TIMEOUT (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 8)
#define ETH_PAD_SIZE 0
#define LWIP_RAND() hombre_lwip_rand()
// RFC 6528 initial sequence numbers in place of lwIP's counter, which a peer
// could predict.
#define LWIP_HOOK_TCP_ISN(local_ip, local_port, remote_ip, remote_port) \
    hombre_lwip_tcp_isn((local_ip), (local_port), (remote_ip), (remote_port))
#define LWIP_ASSERT_CORE_LOCKED() hombre_lwip_check_core_locked()
