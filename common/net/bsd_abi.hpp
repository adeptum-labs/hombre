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

#include "../types.hpp"

// The values and layouts the bsdsocket.library interface fixes, as 68000
// programs see them, big-endian.

namespace hombre::bsd {

inline constexpr i32 kEPERM = 1;
inline constexpr i32 kEINTR = 4;
inline constexpr i32 kEBADF = 9;
inline constexpr i32 kENOMEM = 12;
inline constexpr i32 kEACCES = 13;
inline constexpr i32 kEFAULT = 14;
inline constexpr i32 kEINVAL = 22;
inline constexpr i32 kENFILE = 23;
inline constexpr i32 kEMFILE = 24;
inline constexpr i32 kENOSPC = 28;
inline constexpr i32 kEPIPE = 32;
inline constexpr i32 kERANGE = 34;
inline constexpr i32 kEAGAIN = 35;
inline constexpr i32 kEWOULDBLOCK = 35;
inline constexpr i32 kEINPROGRESS = 36;
inline constexpr i32 kEALREADY = 37;
inline constexpr i32 kENOTSOCK = 38;
inline constexpr i32 kEDESTADDRREQ = 39;
inline constexpr i32 kEMSGSIZE = 40;
inline constexpr i32 kEPROTOTYPE = 41;
inline constexpr i32 kENOPROTOOPT = 42;
inline constexpr i32 kEPROTONOSUPPORT = 43;
inline constexpr i32 kESOCKTNOSUPPORT = 44;
inline constexpr i32 kEOPNOTSUPP = 45;
inline constexpr i32 kEPFNOSUPPORT = 46;
inline constexpr i32 kEAFNOSUPPORT = 47;
inline constexpr i32 kEADDRINUSE = 48;
inline constexpr i32 kEADDRNOTAVAIL = 49;
inline constexpr i32 kENETDOWN = 50;
inline constexpr i32 kENETUNREACH = 51;
inline constexpr i32 kENETRESET = 52;
inline constexpr i32 kECONNABORTED = 53;
inline constexpr i32 kECONNRESET = 54;
inline constexpr i32 kENOBUFS = 55;
inline constexpr i32 kEISCONN = 56;
inline constexpr i32 kENOTCONN = 57;
inline constexpr i32 kESHUTDOWN = 58;
inline constexpr i32 kETIMEDOUT = 60;
inline constexpr i32 kECONNREFUSED = 61;
inline constexpr i32 kENAMETOOLONG = 63;
inline constexpr i32 kEHOSTDOWN = 64;
inline constexpr i32 kEHOSTUNREACH = 65;
inline constexpr i32 kENOSYS = 78;

inline constexpr i32 kNetdbInternal = -1;
inline constexpr i32 kNetdbSuccess = 0;
inline constexpr i32 kHostNotFound = 1;
inline constexpr i32 kTryAgain = 2;
inline constexpr i32 kNoRecovery = 3;
inline constexpr i32 kNoData = 4;

inline constexpr i32 kEaiBadflags = -1;
inline constexpr i32 kEaiNoname = -2;
inline constexpr i32 kEaiAgain = -3;
inline constexpr i32 kEaiFail = -4;
inline constexpr i32 kEaiNodata = -5;
inline constexpr i32 kEaiFamily = -6;
inline constexpr i32 kEaiSocktype = -7;
inline constexpr i32 kEaiService = -8;
inline constexpr i32 kEaiAddrfamily = -9;
inline constexpr i32 kEaiMemory = -10;
inline constexpr i32 kEaiSystem = -11;
inline constexpr i32 kEaiBadhints = -12;
inline constexpr i32 kEaiProtocol = -13;

inline constexpr u32 kAfUnspec = 0;
inline constexpr u32 kAfInet = 2;
inline constexpr u32 kSockStream = 1;
inline constexpr u32 kSockDgram = 2;
inline constexpr u32 kSockRaw = 3;

inline constexpr u32 kIpprotoIp = 0;
inline constexpr u32 kIpprotoIcmp = 1;
inline constexpr u32 kIpprotoTcp = 6;
inline constexpr u32 kIpprotoUdp = 17;
inline constexpr u32 kIpprotoRaw = 255;

inline constexpr u32 kSolSocket = 0xFFFF;
inline constexpr u32 kSoDebug = 0x1;
inline constexpr u32 kSoAcceptconn = 0x2;
inline constexpr u32 kSoReuseaddr = 0x4;
inline constexpr u32 kSoKeepalive = 0x8;
inline constexpr u32 kSoDontroute = 0x10;
inline constexpr u32 kSoBroadcast = 0x20;
inline constexpr u32 kSoUseloopback = 0x40;
inline constexpr u32 kSoLinger = 0x80;
inline constexpr u32 kSoOobinline = 0x100;
inline constexpr u32 kSoReuseport = 0x200;
inline constexpr u32 kSoSndbuf = 0x1001;
inline constexpr u32 kSoRcvbuf = 0x1002;
inline constexpr u32 kSoSndlowat = 0x1003;
inline constexpr u32 kSoRcvlowat = 0x1004;
inline constexpr u32 kSoSndtimeo = 0x1005;
inline constexpr u32 kSoRcvtimeo = 0x1006;
inline constexpr u32 kSoError = 0x1007;
inline constexpr u32 kSoType = 0x1008;
inline constexpr u32 kSoEventmask = 0x2001;

inline constexpr u32 kTcpNodelay = 1;
inline constexpr u32 kTcpMaxseg = 2;
inline constexpr u32 kIpTos = 3;
inline constexpr u32 kIpTtl = 4;

inline constexpr u32 kMsgOob = 0x1;
inline constexpr u32 kMsgPeek = 0x2;
inline constexpr u32 kMsgDontroute = 0x4;
inline constexpr u32 kMsgEor = 0x8;
inline constexpr u32 kMsgTrunc = 0x10;
inline constexpr u32 kMsgCtrunc = 0x20;
inline constexpr u32 kMsgWaitall = 0x40;
inline constexpr u32 kMsgDontwait = 0x80;

inline constexpr u32 kSomaxconn = 5;
inline constexpr u32 kFdSetSize = 256;
inline constexpr u32 kInaddrAny = 0;
inline constexpr u32 kInaddrNone = 0xFFFFFFFF;
inline constexpr u32 kInaddrLoopback = 0x7F000001;
inline constexpr u32 kMaxHostNameLen = 256;
inline constexpr u32 kNiMaxHost = 1025;
inline constexpr u32 kNiMaxServ = 32;

inline constexpr u32 kFionbio = 0x8004667E;
inline constexpr u32 kFionread = 0x4004667F;
inline constexpr u32 kFioasync = 0x8004667D;
inline constexpr u32 kFiosetown = 0x8004667C;
inline constexpr u32 kFiogetown = 0x4004667B;
inline constexpr u32 kSiocatmark = 0x40047307;
inline constexpr u32 kSiocspgrp = 0x80047308;
inline constexpr u32 kSiocgpgrp = 0x40047309;

inline constexpr u32 kFdAccept = 0x1;
inline constexpr u32 kFdConnect = 0x2;
inline constexpr u32 kFdOob = 0x4;
inline constexpr u32 kFdRead = 0x8;
inline constexpr u32 kFdWrite = 0x10;
inline constexpr u32 kFdError = 0x20;
inline constexpr u32 kFdClose = 0x40;
inline constexpr i32 kUniqueId = -1;

inline constexpr u32 kAiPassive = 1;
inline constexpr u32 kAiCanonname = 2;
inline constexpr u32 kAiNumerichost = 4;
inline constexpr u32 kAiNumericserv = 16;
inline constexpr u32 kNiNumerichost = 1;
inline constexpr u32 kNiNumericserv = 2;
inline constexpr u32 kNiNofqdn = 4;
inline constexpr u32 kNiNamereqd = 8;
inline constexpr u32 kNiDgram = 16;

inline constexpr u32 kLogUser = 1 << 3;
inline constexpr u32 log_mask(u32 priority) { return 1u << priority; }
inline constexpr u32 kLogPrimask = 7;

namespace sin {
inline constexpr u32 kLen = 0;
inline constexpr u32 kFamily = 1;
inline constexpr u32 kPort = 2;
inline constexpr u32 kAddr = 4;
inline constexpr u32 kSize = 16;
}

namespace hostent {
inline constexpr u32 kName = 0;
inline constexpr u32 kAliases = 4;
inline constexpr u32 kAddrtype = 8;
inline constexpr u32 kLength = 12;
inline constexpr u32 kAddrList = 16;
inline constexpr u32 kSize = 20;
}

namespace servent {
inline constexpr u32 kName = 0;
inline constexpr u32 kAliases = 4;
inline constexpr u32 kPort = 8;
inline constexpr u32 kProto = 12;
inline constexpr u32 kSize = 16;
}

namespace protoent {
inline constexpr u32 kName = 0;
inline constexpr u32 kAliases = 4;
inline constexpr u32 kProto = 8;
inline constexpr u32 kSize = 12;
}

namespace netent {
inline constexpr u32 kName = 0;
inline constexpr u32 kAliases = 4;
inline constexpr u32 kAddrtype = 8;
inline constexpr u32 kNet = 12;
inline constexpr u32 kSize = 16;
}

namespace addrinfo {
inline constexpr u32 kFlags = 0;
inline constexpr u32 kFamily = 4;
inline constexpr u32 kSocktype = 8;
inline constexpr u32 kProtocol = 12;
inline constexpr u32 kAddrlen = 16;
inline constexpr u32 kAddr = 20;
inline constexpr u32 kCanonname = 24;
inline constexpr u32 kNext = 28;
inline constexpr u32 kSize = 32;
}

namespace msghdr {
inline constexpr u32 kName = 0;
inline constexpr u32 kNamelen = 4;
inline constexpr u32 kIov = 8;
inline constexpr u32 kIovlen = 12;
inline constexpr u32 kControl = 16;
inline constexpr u32 kControllen = 20;
inline constexpr u32 kFlags = 24;
inline constexpr u32 kSize = 28;
}

namespace iovec {
inline constexpr u32 kBase = 0;
inline constexpr u32 kLen = 4;
inline constexpr u32 kSize = 8;
}

namespace linger {
inline constexpr u32 kOnoff = 0;
inline constexpr u32 kLinger = 4;
inline constexpr u32 kSize = 8;
}

namespace timeval {
inline constexpr u32 kSecs = 0;
inline constexpr u32 kMicro = 4;
inline constexpr u32 kSize = 8;
}

inline constexpr u32 kTagUser = 0x80000000;

inline constexpr u32 sbtm_code(u32 tag) { return (tag >> 1) & 0x3FFF; }
inline constexpr bool sbtm_set(u32 tag) { return (tag & 1) != 0; }
inline constexpr bool sbtm_ref(u32 tag) { return (tag & 0x8000) != 0; }
inline constexpr u32 sbtm_getval(u32 code) {
    return kTagUser | ((code & 0x3FFF) << 1);
}
inline constexpr u32 sbtm_getref(u32 code) {
    return kTagUser | 0x8000 | ((code & 0x3FFF) << 1);
}
inline constexpr u32 sbtm_setval(u32 code) {
    return kTagUser | ((code & 0x3FFF) << 1) | 1;
}
inline constexpr u32 sbtm_setref(u32 code) {
    return kTagUser | 0x8000 | ((code & 0x3FFF) << 1) | 1;
}

inline constexpr u32 kSbtcBreakmask = 1;
inline constexpr u32 kSbtcSigiomask = 2;
inline constexpr u32 kSbtcSigurgmask = 3;
inline constexpr u32 kSbtcSigeventmask = 4;
inline constexpr u32 kSbtcErrno = 6;
inline constexpr u32 kSbtcHerrno = 7;
inline constexpr u32 kSbtcDtablesize = 8;
inline constexpr u32 kSbtcFdcallback = 9;
inline constexpr u32 kSbtcLogstat = 10;
inline constexpr u32 kSbtcLogtagptr = 11;
inline constexpr u32 kSbtcLogfacility = 12;
inline constexpr u32 kSbtcLogmask = 13;
inline constexpr u32 kSbtcErrnostrptr = 14;
inline constexpr u32 kSbtcHerrnostrptr = 15;
inline constexpr u32 kSbtcIoerrnostrptr = 16;
inline constexpr u32 kSbtcS2errnostrptr = 17;
inline constexpr u32 kSbtcS2werrnostrptr = 18;
inline constexpr u32 kSbtcErrnobyteptr = 21;
inline constexpr u32 kSbtcErrnowordptr = 22;
inline constexpr u32 kSbtcErrnolongptr = 24;
inline constexpr u32 kSbtcHerrnolongptr = 25;
inline constexpr u32 kSbtcReleasestrptr = 29;
inline constexpr u32 kSbtcNumPacketFilterChannels = 40;
inline constexpr u32 kSbtcHaveRoutingApi = 41;
inline constexpr u32 kSbtcUdpChecksum = 42;
inline constexpr u32 kSbtcIpForwarding = 43;
inline constexpr u32 kSbtcIpDefaultTtl = 44;
inline constexpr u32 kSbtcIcmpMaskReply = 45;
inline constexpr u32 kSbtcIcmpSendRedirects = 46;
inline constexpr u32 kSbtcHaveInterfaceApi = 47;
inline constexpr u32 kSbtcIcmpProcessEcho = 48;
inline constexpr u32 kSbtcIcmpProcessTstamp = 49;
inline constexpr u32 kSbtcHaveMonitoringApi = 50;
inline constexpr u32 kSbtcCanShareLibraryBases = 51;
inline constexpr u32 kSbtcLogFileName = 52;
inline constexpr u32 kSbtcHaveStatusApi = 53;
inline constexpr u32 kSbtcHaveDnsApi = 54;
inline constexpr u32 kSbtcLogHook = 55;
inline constexpr u32 kSbtcSystemStatus = 56;
inline constexpr u32 kSbtcSigAddressChangeMask = 57;
inline constexpr u32 kSbtcIpfApiVersion = 58;
inline constexpr u32 kSbtcHaveLocalDatabaseApi = 59;
inline constexpr u32 kSbtcHaveAddressConversionApi = 60;
inline constexpr u32 kSbtcHaveKernelMemoryApi = 61;
inline constexpr u32 kSbtcIpFilterHook = 62;
inline constexpr u32 kSbtcHaveServerApi = 63;
inline constexpr u32 kSbtcGetBytesReceived = 64;
inline constexpr u32 kSbtcGetBytesSent = 65;
inline constexpr u32 kSbtcIdnDefaultCharacterSet = 66;
inline constexpr u32 kSbtcHaveRoadshowdataApi = 67;
inline constexpr u32 kSbtcErrorHook = 68;
inline constexpr u32 kSbtcHaveGethostaddrRApi = 69;

inline constexpr u32 kSbsysstatInterfaces = 0x1;
inline constexpr u32 kSbsysstatPtp = 0x2;
inline constexpr u32 kSbsysstatBcast = 0x4;
inline constexpr u32 kSbsysstatResolver = 0x8;
inline constexpr u32 kSbsysstatRoutes = 0x10;
inline constexpr u32 kSbsysstatDefaultRoute = 0x20;

struct FunctionInfo {
    u32 lvo;
    const char* name;
    const char* registers;
};

inline constexpr FunctionInfo kFunctions[133] = {
    {30, "socket", "d0,d1,d2"},
    {36, "bind", "d0,a0,d1"},
    {42, "listen", "d0,d1"},
    {48, "accept", "d0,a0,a1"},
    {54, "connect", "d0,a0,d1"},
    {60, "sendto", "d0,a0,d1,d2,a1,d3"},
    {66, "send", "d0,a0,d1,d2"},
    {72, "recvfrom", "d0,a0,d1,d2,a1,a2"},
    {78, "recv", "d0,a0,d1,d2"},
    {84, "shutdown", "d0,d1"},
    {90, "setsockopt", "d0,d1,d2,a0,d3"},
    {96, "getsockopt", "d0,d1,d2,a0,a1"},
    {102, "getsockname", "d0,a0,a1"},
    {108, "getpeername", "d0,a0,a1"},
    {114, "IoctlSocket", "d0,d1,a0"},
    {120, "CloseSocket", "d0"},
    {126, "WaitSelect", "d0,a0,a1,a2,a3,d1"},
    {132, "SetSocketSignals", "d0,d1,d2"},
    {138, "getdtablesize", ""},
    {144, "ObtainSocket", "d0,d1,d2,d3"},
    {150, "ReleaseSocket", "d0,d1"},
    {156, "ReleaseCopyOfSocket", "d0,d1"},
    {162, "Errno", ""},
    {168, "SetErrnoPtr", "a0,d0"},
    {174, "Inet_NtoA", "d0"},
    {180, "inet_addr", "a0"},
    {186, "Inet_LnaOf", "d0"},
    {192, "Inet_NetOf", "d0"},
    {198, "Inet_MakeAddr", "d0,d1"},
    {204, "inet_network", "a0"},
    {210, "gethostbyname", "a0"},
    {216, "gethostbyaddr", "a0,d0,d1"},
    {222, "getnetbyname", "a0"},
    {228, "getnetbyaddr", "d0,d1"},
    {234, "getservbyname", "a0,a1"},
    {240, "getservbyport", "d0,a0"},
    {246, "getprotobyname", "a0"},
    {252, "getprotobynumber", "d0"},
    {258, "vsyslog", "d0,a0,a1"},
    {264, "Dup2Socket", "d0,d1"},
    {270, "sendmsg", "d0,a0,d1"},
    {276, "recvmsg", "d0,a0,d1"},
    {282, "gethostname", "a0,d0"},
    {288, "gethostid", ""},
    {294, "SocketBaseTagList", "a0"},
    {300, "GetSocketEvents", "a0"},
    {306, "", ""},
    {312, "", ""},
    {318, "", ""},
    {324, "", ""},
    {330, "", ""},
    {336, "", ""},
    {342, "", ""},
    {348, "", ""},
    {354, "", ""},
    {360, "", ""},
    {366, "bpf_open", "d0"},
    {372, "bpf_close", "d0"},
    {378, "bpf_read", "d0,a0,d1"},
    {384, "bpf_write", "d0,a0,d1"},
    {390, "bpf_set_notify_mask", "d1,d0"},
    {396, "bpf_set_interrupt_mask", "d0,d1"},
    {402, "bpf_ioctl", "d0,d1,a0"},
    {408, "bpf_data_waiting", "d0"},
    {414, "AddRouteTagList", "a0"},
    {420, "DeleteRouteTagList", "a0"},
    {426, "ChangeRouteTagList", "a0"},
    {432, "FreeRouteInfo", "a0"},
    {438, "GetRouteInfo", "d0,d1"},
    {444, "AddInterfaceTagList", "a0,a1,d0,a2"},
    {450, "ConfigureInterfaceTagList", "a0,a1"},
    {456, "ReleaseInterfaceList", "a0"},
    {462, "ObtainInterfaceList", ""},
    {468, "QueryInterfaceTagList", "a0,a1"},
    {474, "CreateAddrAllocMessageA", "d0,d1,a0,a1,a2"},
    {480, "DeleteAddrAllocMessage", "a0"},
    {486, "BeginInterfaceConfig", "a0"},
    {492, "AbortInterfaceConfig", "a0"},
    {498, "AddNetMonitorHookTagList", "d0,a0,a1"},
    {504, "RemoveNetMonitorHook", "a0"},
    {510, "GetNetworkStatistics", "d0,d1,a0,d2"},
    {516, "AddDomainNameServer", "a0"},
    {522, "RemoveDomainNameServer", "a0"},
    {528, "ReleaseDomainNameServerList", "a0"},
    {534, "ObtainDomainNameServerList", ""},
    {540, "setnetent", "d0"},
    {546, "endnetent", ""},
    {552, "getnetent", ""},
    {558, "setprotoent", "d0"},
    {564, "endprotoent", ""},
    {570, "getprotoent", ""},
    {576, "setservent", "d0"},
    {582, "endservent", ""},
    {588, "getservent", ""},
    {594, "inet_aton", "a0,a1"},
    {600, "inet_ntop", "d0,a0,a1,d1"},
    {606, "inet_pton", "d0,a0,a1"},
    {612, "In_LocalAddr", "d0"},
    {618, "In_CanForward", "d0"},
    {624, "mbuf_copym", "a0,d0,d1"},
    {630, "mbuf_copyback", "a0,d0,d1,a1"},
    {636, "mbuf_copydata", "a0,d0,d1,a1"},
    {642, "mbuf_free", "a0"},
    {648, "mbuf_freem", "a0"},
    {654, "mbuf_get", ""},
    {660, "mbuf_gethdr", ""},
    {666, "mbuf_prepend", "a0,d0"},
    {672, "mbuf_cat", "a0,a1"},
    {678, "mbuf_adj", "a0,d0"},
    {684, "mbuf_pullup", "a0,d0"},
    {690, "ProcessIsServer", "a0"},
    {696, "ObtainServerSocket", ""},
    {702, "GetDefaultDomainName", "a0,d0"},
    {708, "SetDefaultDomainName", "a0"},
    {714, "ObtainRoadshowData", "d0"},
    {720, "ReleaseRoadshowData", "a0"},
    {726, "ChangeRoadshowData", "a0,a1,d0,a2"},
    {732, "RemoveInterface", "a0,d0"},
    {738, "gethostbyname_r", "a0,a1,a2,d0,a3"},
    {744, "gethostbyaddr_r", "a0,d0,d1,a1,a2,d2,a3"},
    {750, "", ""},
    {756, "", ""},
    {762, "ipf_open", "d0"},
    {768, "ipf_close", "d0"},
    {774, "ipf_ioctl", "d0,d1,a0"},
    {780, "ipf_log_read", "d0,a0,d1"},
    {786, "ipf_log_data_waiting", "d0"},
    {792, "ipf_set_notify_mask", "d0,d1"},
    {798, "ipf_set_interrupt_mask", "d0,d1"},
    {804, "freeaddrinfo", "a0"},
    {810, "getaddrinfo", "a0,a1,a2,a3"},
    {816, "gai_strerror", "a0"},
    {822, "getnameinfo", "a0,d0,a1,d1,a2,d2,d3"},
};

}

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
