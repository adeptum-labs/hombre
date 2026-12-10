| The Hombre Operating System.
| Copyright © 2026 Adam Waldenberg and Adeptum AB.
|
| SPDX-License-Identifier: GPL-3.0-or-later
|
| This program is free software: you can redistribute it and/or modify
| it under the terms of the GNU General Public License as published by
| the Free Software Foundation, either version 3 of the License, or
| (at your option) any later version.
|
| This program is distributed in the hope that it will be useful,
| but WITHOUT ANY WARRANTY; without even the implied warranty of
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
| GNU General Public License for more details.
|
| You should have received a copy of the GNU General Public License
| along with this program.  If not, see <https://www.gnu.org/licenses/>.
|
| Website: https://www.adeptum.se
| Contact: info@adeptum.se

| Checks bsdsocket.library as a program uses it. With an argument starting
| with "e" it also talks to an echo peer on the network.
|
| Returns 0, or the number of the check that failed.

        .set    EXECBASE, 4
        .set    LVO_AllocMem, -198
        .set    LVO_FreeMem, -210
        .set    LVO_FindTask, -294
        .set    LVO_SetSignal, -306
        .set    LVO_Signal, -324
        .set    LVO_AllocSignal, -330
        .set    LVO_FreeSignal, -336
        .set    LVO_CloseLibrary, -414
        .set    LVO_OpenLibrary, -552
        .set    LVO_Delay, -198

        .set    LVO_socket, -30
        .set    LVO_bind, -36
        .set    LVO_listen, -42
        .set    LVO_accept, -48
        .set    LVO_connect, -54
        .set    LVO_sendto, -60
        .set    LVO_send, -66
        .set    LVO_recvfrom, -72
        .set    LVO_recv, -78
        .set    LVO_setsockopt, -90
        .set    LVO_getsockopt, -96
        .set    LVO_getsockname, -102
        .set    LVO_getpeername, -108
        .set    LVO_IoctlSocket, -114
        .set    LVO_CloseSocket, -120
        .set    LVO_WaitSelect, -126
        .set    LVO_getdtablesize, -138
        .set    LVO_ObtainSocket, -144
        .set    LVO_ReleaseCopyOfSocket, -156
        .set    LVO_Errno, -162
        .set    LVO_SetErrnoPtr, -168
        .set    LVO_Inet_NtoA, -174
        .set    LVO_inet_addr, -180
        .set    LVO_gethostbyname, -210
        .set    LVO_getservbyname, -234
        .set    LVO_getprotobyname, -246
        .set    LVO_gethostname, -282
        .set    LVO_gethostid, -288
        .set    LVO_SocketBaseTagList, -294
        .set    LVO_bpf_open, -366
        .set    LVO_inet_aton, -594
        .set    LVO_inet_pton, -606
        .set    LVO_freeaddrinfo, -804
        .set    LVO_getaddrinfo, -810

        .set    MEMF_PUBLIC_CLEAR, 0x10001
        .set    SCRATCH, 65536
        .set    ENOSYS, 78
        .set    EBADF, 9
        .set    EINTR, 4
        .set    EWOULDBLOCK, 35
        .set    AF_INET, 2
        .set    SOCK_STREAM, 1
        .set    SOCK_DGRAM, 2
        .set    SOL_SOCKET, 0xFFFF
        .set    SO_TYPE, 0x1008
        .set    IPPROTO_TCP, 6
        .set    TCP_NODELAY, 1
        .set    FIONBIO, 0x8004667E
        .set    MSG_WAITALL, 64
        .set    SBTM_GETVAL_BREAKMASK, 0x80000002
        .set    SIGBREAKF_CTRL_C, 0x1000
        .set    LOOPBACK, 0x7F000001
        .set    ECHO_PEER, 0x0A000264   | 10.0.2.100
        .set    EFAULT, 14
        .set    EACCES, 13
        .set    ECONNREFUSED, 61
        .set    HARDWARE, 0xA00000
        .set    NOWHERE, 0xFFFFFFF0
        .set    DEV_PORT, 7464          | kept for the machine's own use
        .set    ADDRESS_TRIES, 20       | of half a second each

        .macro  check n
        move.l  #\n,%d7
        .endm

        .text
        .globl  _start

| D7 = the check running, D6 = 1 in echo mode, A5 = the bsdsocket base,
| A4 = 64 KiB of cleared memory.
_start:
        movem.l %d1-%d7/%a2-%a6,-(%sp)
        moveq   #0,%d6
        tst.l   %d0
        beq     1f
        cmp.b   #'e',(%a0)
        bne     1f
        moveq   #1,%d6
1:
        move.l  EXECBASE.w,%a6
        move.l  #SCRATCH,%d0
        move.l  #MEMF_PUBLIC_CLEAR,%d1
        jsr     LVO_AllocMem(%a6)
        tst.l   %d0
        beq     no_memory
        move.l  %d0,%a4

        check   1                       | the library opens
        bsr     open_bsdsocket
        move.l  %d0,%a5
        tst.l   %d0
        beq     free_scratch

        check   2                       | each open has a base of its own
        bsr     open_bsdsocket
        tst.l   %d0
        beq     failed
        cmp.l   %a5,%d0
        beq     failed
        move.l  %d0,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)

        check   3                       | 64 descriptors to start with
        move.l  %a5,%a6
        jsr     LVO_getdtablesize(%a6)
        cmp.l   #64,%d0
        bne     failed

        check   4                       | a function left out sets errno
        move.l  %a4,%a0
        moveq   #4,%d0
        jsr     LVO_SetErrnoPtr(%a6)
        moveq   #0,%d0
        jsr     LVO_bpf_open(%a6)
        cmp.l   #-1,%d0
        bne     failed
        cmp.l   #ENOSYS,(%a4)
        bne     failed

        check   5                       | which Errno() gives too
        jsr     LVO_Errno(%a6)
        cmp.l   #ENOSYS,%d0
        bne     failed

        check   6                       | the break mask is Ctrl+C
        lea     16(%a4),%a0
        move.l  #SBTM_GETVAL_BREAKMASK,(%a0)
        clr.l   4(%a0)
        clr.l   8(%a0)
        jsr     LVO_SocketBaseTagList(%a6)
        tst.l   %d0
        bne     failed
        cmp.l   #0x1000,20(%a4)
        bne     failed

| The listener, the client and the accepted socket live at 112, 116 and
| 120 of the scratch area; 64 holds a sockaddr_in and 84 its peer.

        check   20                      | a stream socket for the listener
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,112(%a4)

        check   21                      | bound to 127.0.0.1, any port
        move.b  #16,64(%a4)
        move.b  #AF_INET,65(%a4)
        clr.b   66(%a4)
        clr.b   67(%a4)
        move.l  #LOOPBACK,68(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_bind(%a6)
        tst.l   %d0
        bne     failed

        check   22                      | listening with a backlog of five
        move.l  112(%a4),%d0
        moveq   #5,%d1
        jsr     LVO_listen(%a6)
        tst.l   %d0
        bne     failed

        check   23                      | which has a port of its own now
        move.l  #16,80(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        lea     80(%a4),%a1
        jsr     LVO_getsockname(%a6)
        tst.l   %d0
        bne     failed
        move.w  66(%a4),%d0
        tst.l   %d0
        beq     failed

        check   24                      | a client socket
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,116(%a4)

        check   25                      | connecting to the listener
        move.l  116(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_connect(%a6)
        tst.l   %d0
        bne     failed

        check   26                      | the connection is accepted
        move.l  112(%a4),%d0
        lea     84(%a4),%a0
        lea     100(%a4),%a1
        move.l  #16,100(%a4)
        jsr     LVO_accept(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,120(%a4)
        cmp.l   112(%a4),%d0
        beq     failed
        cmp.l   116(%a4),%d0
        beq     failed

        check   27                      | the peer is the client on 127.0.0.1
        move.l  120(%a4),%d0
        lea     84(%a4),%a0
        lea     100(%a4),%a1
        move.l  #16,100(%a4)
        jsr     LVO_getpeername(%a6)
        tst.l   %d0
        bne     failed
        cmp.l   #LOOPBACK,88(%a4)
        bne     failed

        check   28                      | TCP_NODELAY on the accepted socket
        move.l  #1,104(%a4)
        move.l  120(%a4),%d0
        moveq   #IPPROTO_TCP,%d1
        moveq   #TCP_NODELAY,%d2
        lea     104(%a4),%a0
        moveq   #4,%d3
        jsr     LVO_setsockopt(%a6)
        tst.l   %d0
        bne     failed

        check   29                      | which is a stream socket
        move.l  #4,108(%a4)
        move.l  120(%a4),%d0
        move.l  #SOL_SOCKET,%d1
        move.l  #SO_TYPE,%d2
        lea     104(%a4),%a0
        lea     108(%a4),%a1
        jsr     LVO_getsockopt(%a6)
        tst.l   %d0
        bne     failed
        cmp.l   #SOCK_STREAM,104(%a4)
        bne     failed

        check   30                      | all three close
        move.l  120(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  116(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  112(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

        check   31                      | and closing a closed socket is EBADF
        move.l  120(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #EBADF,%d0
        bne     failed

| A fresh loopback pair and a datagram socket for the I/O checks. The
| listener, the client and the accepted socket are at 112, 116 and 120
| again, the datagram socket at 124, a socklen at 128 and a sockaddr_in
| at 132. The bytes sent and received lie at 200 and beyond.

        check   40                      | sending five bytes gives five
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,112(%a4)

        move.b  #16,64(%a4)
        move.b  #AF_INET,65(%a4)
        clr.b   66(%a4)
        clr.b   67(%a4)
        move.l  #LOOPBACK,68(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_bind(%a6)
        tst.l   %d0
        bne     failed

        move.l  112(%a4),%d0
        moveq   #5,%d1
        jsr     LVO_listen(%a6)
        tst.l   %d0
        bne     failed

        move.l  #16,80(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        lea     80(%a4),%a1
        jsr     LVO_getsockname(%a6)
        tst.l   %d0
        bne     failed

        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,116(%a4)

        move.l  116(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_connect(%a6)
        tst.l   %d0
        bne     failed

        move.l  112(%a4),%d0
        lea     84(%a4),%a0
        lea     100(%a4),%a1
        move.l  #16,100(%a4)
        jsr     LVO_accept(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,120(%a4)

        move.l  #0x68656C6C,200(%a4)    | "hell"
        move.b  #0x6F,204(%a4)          | "o"
        move.l  116(%a4),%d0
        lea     200(%a4),%a0
        moveq   #5,%d1
        moveq   #0,%d2
        jsr     LVO_send(%a6)
        cmp.l   #5,%d0
        bne     failed

        check   41                      | the five bytes come back and match
        move.l  120(%a4),%d0
        lea     208(%a4),%a0
        moveq   #8,%d1
        moveq   #0,%d2
        jsr     LVO_recv(%a6)
        cmp.l   #5,%d0
        bne     failed
        cmp.l   #0x68656C6C,208(%a4)
        bne     failed
        cmp.b   #0x6F,212(%a4)
        bne     failed

        check   42                      | the receiver turns non-blocking
        move.l  #1,216(%a4)
        move.l  120(%a4),%d0
        move.l  #FIONBIO,%d1
        lea     216(%a4),%a0
        jsr     LVO_IoctlSocket(%a6)
        tst.l   %d0
        bne     failed

        check   43                      | which makes an empty recv would-block
        move.l  120(%a4),%d0
        lea     208(%a4),%a0
        moveq   #8,%d1
        moveq   #0,%d2
        jsr     LVO_recv(%a6)
        cmp.l   #-1,%d0
        bne     failed
        cmp.l   #EWOULDBLOCK,(%a4)
        bne     failed

        check   44                      | a datagram socket on 127.0.0.1
        moveq   #AF_INET,%d0
        moveq   #SOCK_DGRAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,124(%a4)

        move.b  #16,64(%a4)
        move.b  #AF_INET,65(%a4)
        clr.b   66(%a4)
        clr.b   67(%a4)
        move.l  #LOOPBACK,68(%a4)
        move.l  124(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_bind(%a6)
        tst.l   %d0
        bne     failed

        move.l  #16,80(%a4)
        move.l  124(%a4),%d0
        lea     64(%a4),%a0
        lea     80(%a4),%a1
        jsr     LVO_getsockname(%a6)
        tst.l   %d0
        bne     failed

        check   45                      | a datagram sent to itself goes
        move.l  #0x73656C66,220(%a4)    | "self"
        move.l  124(%a4),%d0
        lea     220(%a4),%a0
        moveq   #4,%d1
        moveq   #0,%d2
        lea     64(%a4),%a1
        moveq   #16,%d3
        jsr     LVO_sendto(%a6)
        cmp.l   #4,%d0
        bne     failed

        check   46                      | and comes back from its own port
        move.l  #16,128(%a4)
        move.l  124(%a4),%d0
        lea     228(%a4),%a0
        moveq   #8,%d1
        moveq   #0,%d2
        lea     132(%a4),%a1
        lea     128(%a4),%a2
        jsr     LVO_recvfrom(%a6)
        cmp.l   #4,%d0
        bne     failed
        cmp.l   #0x73656C66,228(%a4)
        bne     failed
        move.w  134(%a4),%d0
        cmp.w   66(%a4),%d0
        bne     failed

        move.l  120(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  116(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  112(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  124(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

| WaitSelect's timevals lie at 240 and 280, its sets at 248 and 252, and its
| signal mask at 260, with a copy at 264 and the allocated bit at 268.
| Checks 60 to 63 watch a loopback pair again at 112, 116 and 120.

        check   60                      | a zero timeval and nothing ready
        bsr     make_pair
        tst.l   %d0
        bne     failed
        clr.l   240(%a4)                | secs
        clr.l   244(%a4)                | micro
        clr.l   248(%a4)                | read set
        moveq   #4,%d0                  | fd 2, the accepted socket
        move.l  %d0,248(%a4)
        moveq   #32,%d0
        lea     248(%a4),%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        lea     240(%a4),%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        tst.l   %d0
        bne     failed
        tst.l   248(%a4)
        bne     failed

        check   61                      | data ready ends a select with no timeout
        move.l  #0x68656C6C,200(%a4)    | "hell"
        move.b  #0x6F,204(%a4)          | "o"
        move.l  116(%a4),%d0
        lea     200(%a4),%a0
        moveq   #5,%d1
        moveq   #0,%d2
        jsr     LVO_send(%a6)
        cmp.l   #5,%d0
        bne     failed
        clr.l   248(%a4)
        moveq   #4,%d0                  | fd 2, the accepted socket
        move.l  %d0,248(%a4)
        moveq   #32,%d0
        lea     248(%a4),%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        cmp.l   #1,%d0
        bne     failed
        cmp.l   #4,248(%a4)
        bne     failed
        move.l  120(%a4),%d0            | the five bytes are read out
        lea     208(%a4),%a0
        moveq   #8,%d1
        moveq   #0,%d2
        jsr     LVO_recv(%a6)
        cmp.l   #5,%d0
        bne     failed

        check   62                      | the client is ready to write
        clr.l   252(%a4)
        moveq   #2,%d0                  | fd 1, the client
        move.l  %d0,252(%a4)
        clr.l   240(%a4)
        clr.l   244(%a4)
        moveq   #32,%d0
        suba.l  %a0,%a0
        lea     252(%a4),%a1
        suba.l  %a2,%a2
        lea     240(%a4),%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        cmp.l   #1,%d0
        bne     failed
        cmp.l   #2,252(%a4)
        bne     failed

        check   63                      | a tenth of a second with nothing ready
        clr.l   248(%a4)
        moveq   #4,%d0                  | fd 2, the accepted socket
        move.l  %d0,248(%a4)
        clr.l   280(%a4)                | secs
        move.l  #100000,284(%a4)        | micro
        moveq   #32,%d0
        lea     248(%a4),%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        lea     280(%a4),%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        tst.l   %d0
        bne     failed
        tst.l   248(%a4)
        bne     failed
        move.l  120(%a4),%d0            | the pair goes
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  116(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  112(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

        check   64                      | a signal of the caller's ends the select
        move.l  EXECBASE.w,%a6
        moveq   #-1,%d0
        jsr     LVO_AllocSignal(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,268(%a4)            | the bit
        moveq   #1,%d1
        lsl.l   %d0,%d1
        move.l  %d1,264(%a4)            | the mask
        move.l  %d1,260(%a4)            | and what the select waits on
        suba.l  %a1,%a1
        jsr     LVO_FindTask(%a6)
        move.l  %d0,%a1
        move.l  264(%a4),%d0
        jsr     LVO_Signal(%a6)
        move.l  %a5,%a6
        moveq   #0,%d0
        suba.l  %a0,%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        move.l  %a4,%d1
        add.l   #260,%d1
        jsr     LVO_WaitSelect(%a6)
        tst.l   %d0
        bne     failed
        move.l  260(%a4),%d0
        cmp.l   264(%a4),%d0
        bne     failed
        move.l  EXECBASE.w,%a6
        moveq   #0,%d0
        moveq   #0,%d1
        jsr     LVO_SetSignal(%a6)
        and.l   264(%a4),%d0
        bne     failed
        move.l  268(%a4),%d0
        jsr     LVO_FreeSignal(%a6)
        move.l  %a5,%a6

        check   70                      | the break ends the select with EINTR
        move.l  EXECBASE.w,%a6
        suba.l  %a1,%a1
        jsr     LVO_FindTask(%a6)
        move.l  %d0,%a1
        move.l  #SIGBREAKF_CTRL_C,%d0
        jsr     LVO_Signal(%a6)
        move.l  %a5,%a6
        moveq   #0,%d0
        suba.l  %a0,%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        suba.l  %a3,%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #EINTR,%d0
        bne     failed

        check   71                      | which the break mask still holds
        move.l  EXECBASE.w,%a6
        moveq   #0,%d0
        moveq   #0,%d1
        jsr     LVO_SetSignal(%a6)
        andi.l  #SIGBREAKF_CTRL_C,%d0
        beq     failed
        moveq   #0,%d0
        move.l  #SIGBREAKF_CTRL_C,%d1
        jsr     LVO_SetSignal(%a6)
        move.l  %a5,%a6

| Checks 80 to 83 release a copy of a socket through one base and obtain it
| through another. The id lies at 300, the descriptors at 304 and 312, and
| the second base at 308.

        check   80                      | a copy is released under a fresh id
        move.l  %a5,%a6
        bsr     open_bsdsocket
        tst.l   %d0
        beq     failed
        move.l  %d0,308(%a4)

        move.l  %a5,%a6
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,304(%a4)
        moveq   #-1,%d1
        jsr     LVO_ReleaseCopyOfSocket(%a6)
        cmp.l   #65535,%d0
        ble     failed
        move.l  %d0,300(%a4)

        check   81                      | which the other base obtains
        move.l  308(%a4),%a6
        move.l  300(%a4),%d0
        moveq   #AF_INET,%d1
        moveq   #SOCK_STREAM,%d2
        moveq   #0,%d3
        jsr     LVO_ObtainSocket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,312(%a4)

        check   82                      | both descriptors close
        move.l  312(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  %a5,%a6
        move.l  304(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

        check   83                      | the id is spent
        move.l  308(%a4),%a6
        move.l  300(%a4),%d0
        moveq   #AF_INET,%d1
        moveq   #SOCK_STREAM,%d2
        moveq   #0,%d3
        jsr     LVO_ObtainSocket(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #EBADF,%d0
        bne     failed

        move.l  308(%a4),%a1            | the second base goes
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)
        move.l  %a5,%a6

| Checks 90 to 97 convert addresses, read the service and protocol
| databases and give the machine's own name and address. An address is
| stored at 400 and the host name at 420.

        check   90                      | inet_addr reads a dotted address
        lea     addr_text(%pc),%a0
        jsr     LVO_inet_addr(%a6)
        cmp.l   #0x0A00020F,%d0
        bne     failed

        check   91                      | which Inet_NtoA gives back as text
        move.l  #0xC0A80101,%d0
        jsr     LVO_Inet_NtoA(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a0
        cmp.l   #0x3139322E,(%a0)       | "192."
        bne     failed
        cmp.l   #0x3136382E,4(%a0)      | "168."
        bne     failed
        cmp.l   #0x312E3100,8(%a0)      | "1.1"
        bne     failed

        check   92                      | inet_aton takes a short form
        lea     short_text(%pc),%a0
        lea     400(%a4),%a1
        jsr     LVO_inet_aton(%a6)
        cmp.l   #1,%d0
        bne     failed
        cmp.l   #0x7F000001,400(%a4)
        bne     failed

        check   93                      | inet_pton takes four octets
        moveq   #AF_INET,%d0
        lea     quad_text(%pc),%a0
        lea     400(%a4),%a1
        jsr     LVO_inet_pton(%a6)
        cmp.l   #1,%d0
        bne     failed
        cmp.l   #0x01020304,400(%a4)
        bne     failed

        check   94                      | http is port 80 over tcp
        lea     http_text(%pc),%a0
        lea     tcp_text(%pc),%a1
        jsr     LVO_getservbyname(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a0
        cmp.l   #80,8(%a0)
        bne     failed

        check   95                      | udp is protocol 17
        lea     udp_text(%pc),%a0
        jsr     LVO_getprotobyname(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a0
        cmp.l   #17,8(%a0)
        bne     failed

        check   96                      | the machine is called hombre
        lea     420(%a4),%a0
        moveq   #64,%d0
        jsr     LVO_gethostname(%a6)
        tst.l   %d0
        bne     failed
        cmp.l   #0x686F6D62,420(%a4)    | "hombr"
        bne     failed
        cmp.w   #0x7265,424(%a4)        | "re"
        bne     failed
        tst.b   426(%a4)
        bne     failed

        check   97                      | which has an address of its own
        jsr     LVO_gethostid(%a6)
        tst.l   %d0
        beq     failed

| Checks 110 to 113 resolve local names and free an address list.

        check   110                     | localhost resolves to 127.0.0.1
        lea     localhost_text(%pc),%a0
        jsr     LVO_gethostbyname(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a0
        move.l  16(%a0),%a0             | h_addr_list
        move.l  (%a0),%a1               | h_addr_list[0]
        cmp.l   #LOOPBACK,(%a1)
        bne     failed

        check   111                     | a dotted address needs no lookup
        lea     addr_text(%pc),%a0
        jsr     LVO_gethostbyname(%a6)
        tst.l   %d0
        beq     failed
        move.l  %d0,%a0
        move.l  16(%a0),%a0
        move.l  (%a0),%a1
        cmp.l   #0x0A00020F,(%a1)
        bne     failed

        check   112                     | getaddrinfo names port 80
        lea     loopback_text(%pc),%a0
        lea     port_text(%pc),%a1
        suba.l  %a2,%a2
        lea     440(%a4),%a3
        jsr     LVO_getaddrinfo(%a6)
        tst.l   %d0
        bne     failed
        move.l  440(%a4),%a0            | the first addrinfo
        tst.l   %a0
        beq     failed
        move.l  20(%a0),%a0             | ai_addr
        cmp.w   #80,2(%a0)              | sin_port
        bne     failed

        check   113                     | and frees the list
        move.l  440(%a4),%a0
        jsr     LVO_freeaddrinfo(%a6)

| Arguments no sound program passes. A datagram socket is at 600 of the
| scratch area, a stream socket at 604, a sockaddr_in at 608, a zero timeval
| at 624, and getsockopt's length and value at 632 and 636.

        check   140                     | a buffer in the hardware is EFAULT
        moveq   #AF_INET,%d0
        moveq   #SOCK_DGRAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,600(%a4)
        move.l  #HARDWARE,%a0
        moveq   #4,%d1
        moveq   #0,%d2
        jsr     LVO_recv(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #EFAULT,%d0
        bne     failed

        check   141                     | the reserved port is nobody's
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,604(%a4)
        move.w  #0x1002,608(%a4)        | length 16, AF_INET
        move.w  #DEV_PORT,610(%a4)
        move.l  #LOOPBACK,612(%a4)
        clr.l   616(%a4)
        clr.l   620(%a4)
        lea     608(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_bind(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #EACCES,%d0
        bne     failed
        move.l  604(%a4),%d0
        lea     608(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_connect(%a6)
        cmp.l   #-1,%d0
        bne     failed
        jsr     LVO_Errno(%a6)
        cmp.l   #ECONNREFUSED,%d0
        bne     failed

        check   142                     | a huge descriptor count is cut
        clr.l   (%a4)
        clr.l   4(%a4)
        clr.l   624(%a4)
        clr.l   628(%a4)
        move.l  #0x7FFFFFFF,%d0
        move.l  %a4,%a0
        suba.l  %a1,%a1
        suba.l  %a2,%a2
        lea     624(%a4),%a3
        moveq   #0,%d1
        jsr     LVO_WaitSelect(%a6)
        tst.l   %d0
        bmi     failed

        check   143                     | a tag list outside memory
        move.l  #NOWHERE,%a0
        jsr     LVO_SocketBaseTagList(%a6)
        cmp.l   #1,%d0
        bne     failed

        check   144                     | an address text outside memory
        move.l  #NOWHERE,%a0
        jsr     LVO_inet_addr(%a6)
        cmp.l   #-1,%d0
        bne     failed

        check   145                     | getsockopt keeps to the length given
        moveq   #2,%d0
        move.l  %d0,632(%a4)
        move.w  #0xA55A,638(%a4)
        move.l  600(%a4),%d0
        move.l  #SOL_SOCKET,%d1
        move.l  #SO_TYPE,%d2
        lea     636(%a4),%a0
        lea     632(%a4),%a1
        jsr     LVO_getsockopt(%a6)
        tst.l   %d0
        bne     failed
        cmp.w   #0xA55A,638(%a4)
        bne     failed
        move.l  600(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed
        move.l  604(%a4),%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

        tst.l   %d6
        beq     passed

| Echo mode: 64 KiB out to the peer at 10.0.2.100 port 7 and back. The
| socket stays in A2, as the send buffer at A4 overwrites the scratch.

        check   130                     | echo mode waits for an address
        bsr     wait_for_address

        check   131                     | and connects to the echo peer
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     failed
        move.l  %d0,%a2
        move.l  %d0,112(%a4)

        move.b  #16,64(%a4)
        move.b  #AF_INET,65(%a4)
        move.w  #7,66(%a4)
        move.l  #ECHO_PEER,68(%a4)
        move.l  %a2,%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_connect(%a6)
        tst.l   %d0
        bne     failed

        check   132                     | 64 KiB go out in a loop
        move.l  %a4,%a0
        move.l  #0,%d0
1:      move.b  %d0,(%a0)+
        addq.l  #1,%d0
        cmp.l   #65536,%d0
        bne     1b

        moveq   #0,%d3                  | the bytes sent so far
2:      move.l  %a2,%d0
        move.l  %a4,%a0
        add.l   %d3,%a0
        move.l  #65536,%d1
        sub.l   %d3,%d1
        moveq   #0,%d2
        jsr     LVO_send(%a6)
        cmp.l   #0,%d0
        ble     failed
        add.l   %d0,%d3
        cmp.l   #65536,%d3
        bne     2b

        check   133                     | and come back with MSG_WAITALL
        move.l  %a2,%d0
        move.l  %a4,%a0
        move.l  #65536,%d1
        move.l  #MSG_WAITALL,%d2
        jsr     LVO_recv(%a6)
        cmp.l   #65536,%d0
        bne     failed

        check   134                     | and match the counter
        move.l  #0,%d0
        move.l  %a4,%a1
1:      move.b  (%a1)+,%d1
        move.b  %d0,%d2
        cmp.b   %d2,%d1
        bne     failed
        addq.l  #1,%d0
        cmp.l   #65536,%d0
        bne     1b

        check   135                     | which closes the socket
        move.l  %a2,%d0
        jsr     LVO_CloseSocket(%a6)
        tst.l   %d0
        bne     failed

passed:
        moveq   #0,%d7
failed:
        move.l  %a5,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)
free_scratch:
        move.l  %a4,%a1
        move.l  #SCRATCH,%d0
        move.l  EXECBASE.w,%a6
        jsr     LVO_FreeMem(%a6)
out:
        move.l  %d7,%d0
        movem.l (%sp)+,%d1-%d7/%a2-%a6
        rts
no_memory:
        moveq   #1,%d7
        bra     out

| D0 = a new bsdsocket base of version 4, or 0.
open_bsdsocket:
        move.l  EXECBASE.w,%a6
        lea     socket_name(%pc),%a1
        moveq   #4,%d0
        jsr     LVO_OpenLibrary(%a6)
        rts

| Opens a loopback listener, a client and the accepted socket into 112, 116
| and 120; D0 is 0, or 1 if any of them failed.
make_pair:
        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     make_pair_failed
        move.l  %d0,112(%a4)

        move.b  #16,64(%a4)
        move.b  #AF_INET,65(%a4)
        clr.b   66(%a4)
        clr.b   67(%a4)
        move.l  #LOOPBACK,68(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_bind(%a6)
        tst.l   %d0
        bne     make_pair_failed

        move.l  112(%a4),%d0
        moveq   #5,%d1
        jsr     LVO_listen(%a6)
        tst.l   %d0
        bne     make_pair_failed

        move.l  #16,80(%a4)
        move.l  112(%a4),%d0
        lea     64(%a4),%a0
        lea     80(%a4),%a1
        jsr     LVO_getsockname(%a6)
        tst.l   %d0
        bne     make_pair_failed

        moveq   #AF_INET,%d0
        moveq   #SOCK_STREAM,%d1
        moveq   #0,%d2
        jsr     LVO_socket(%a6)
        tst.l   %d0
        bmi     make_pair_failed
        move.l  %d0,116(%a4)

        move.l  116(%a4),%d0
        lea     64(%a4),%a0
        moveq   #16,%d1
        jsr     LVO_connect(%a6)
        tst.l   %d0
        bne     make_pair_failed

        move.l  112(%a4),%d0
        lea     84(%a4),%a0
        lea     100(%a4),%a1
        move.l  #16,100(%a4)
        jsr     LVO_accept(%a6)
        tst.l   %d0
        bmi     make_pair_failed
        move.l  %d0,120(%a4)
        moveq   #0,%d0
        rts
make_pair_failed:
        moveq   #1,%d0
        rts

| Waits until the network has given the machine an address, 10 s at most.
| What follows fails by itself if none comes.
wait_for_address:
        movem.l %d2/%a6,-(%sp)
        move.l  EXECBASE.w,%a6
        lea     dos_name(%pc),%a1
        moveq   #0,%d0
        jsr     LVO_OpenLibrary(%a6)
        tst.l   %d0
        beq     3f
        move.l  %d0,%a3
        moveq   #ADDRESS_TRIES-1,%d2
1:      move.l  %a5,%a6
        jsr     LVO_gethostid(%a6)
        cmp.l   #LOOPBACK,%d0
        bne     2f
        moveq   #25,%d1
        move.l  %a3,%a6
        jsr     LVO_Delay(%a6)
        dbra    %d2,1b
2:      move.l  %a3,%a1
        move.l  EXECBASE.w,%a6
        jsr     LVO_CloseLibrary(%a6)
3:      movem.l (%sp)+,%d2/%a6
        rts

socket_name:
        .asciz  "bsdsocket.library"
dos_name:
        .asciz  "dos.library"
addr_text:
        .asciz  "10.0.2.15"
loopback_text:
        .asciz  "127.0.0.1"
short_text:
        .asciz  "127.1"
quad_text:
        .asciz  "1.2.3.4"
port_text:
        .asciz  "80"
localhost_text:
        .asciz  "localhost"
http_text:
        .asciz  "http"
tcp_text:
        .asciz  "tcp"
udp_text:
        .asciz  "udp"
        .even
