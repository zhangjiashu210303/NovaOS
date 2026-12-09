#pragma once

#include "types.h"

// Minimal wired network stack: PCI NIC detection, e1000/RTL8139 link setup,
// ARP, IPv4 and UDP.  This is a foundation (polled TX, no interrupt RX path)
// rather than a full TCP/IP implementation.
struct NetDevice {
    const char* name;
    u16 vendor, device;
    u8  bus, slot, func;
    u64 mmioBase;
    u16 irqLine;
    u8  mac[6];
    u8  ip[4];
    bool linkUp;
};

bool NetInit();
int  NetDeviceCount();
const NetDevice* NetDeviceAt(int index);
void NetStatus(char* out, usize cap);

// Frame helpers.  Dest/Source MACs are raw 6-byte arrays; IP addresses are
// raw 4-byte arrays in network byte order.
bool NetArpRequest(const u8* targetIp);
bool NetUdpSend(const u8* targetIp, u16 srcPort, u16 dstPort,
                const u8* data, usize len);
u16  NetChecksum(const u8* data, usize len);

// Resolve a hostname through UDP DNS (gateway 10.0.2.3 on QEMU user networking).
bool NetDnsResolve(const char* host, u8 ip[4]);

// A real TCP connection: three-way handshake, checksummed segments, ACK and
// retransmission, FIN teardown.  Ports and sequence numbers are per-connection
// instead of being hard-coded to 80 like the earlier HTTP prototype.
enum : u8 { TCP_CLOSED = 0, TCP_SYN_SENT = 1, TCP_ESTABLISHED = 2, TCP_CLOSING = 3 };
struct TcpConn {
    u8  rip[4];
    u8  rmac[6];
    u16 lport, rport;
    u32 sndNxt, sndUna, rcvNxt;
    u8  state;
    u8  reserved;
    u8  pending[512];                 // data that arrived with an ACK/FIN
    u16 pendingLen;
    u16 reserved2;
};
bool NetTcpConnect(const u8* ip, u16 port, TcpConn* conn);
usize NetTcpSend(TcpConn* conn, const u8* data, usize len);
usize NetTcpRecv(TcpConn* conn, u8* out, usize cap, u32 timeoutTicks);
void NetTcpClose(TcpConn* conn);
const char* NetTcpState(const TcpConn* conn);

bool NetHttpGet(const char* host, const char* path, char* out, usize cap);
