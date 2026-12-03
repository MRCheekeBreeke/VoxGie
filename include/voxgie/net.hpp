#pragma once
#include <cstddef>
// Small cross-platform socket shim; sockets are never exposed in the world model.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
using Socket = SOCKET;
using NetPoll = WSAPOLLFD;
using NetSockLen = int;
inline constexpr Socket invalid_socket = INVALID_SOCKET;
inline bool net_init() { WSADATA data; return WSAStartup(MAKEWORD(2,2), &data) == 0; }
inline void net_cleanup() { WSACleanup(); }
inline void net_close(Socket s) { closesocket(s); }
inline int net_error() { return WSAGetLastError(); }
inline bool net_retry(int e) { return e == WSAEWOULDBLOCK || e == WSAEINTR; }
inline bool net_nonblocking(Socket s) { u_long on=1; return ioctlsocket(s,FIONBIO,&on)==0; }
inline bool net_blocking(Socket s) { u_long off=0; return ioctlsocket(s,FIONBIO,&off)==0; }
inline bool net_connect_pending(int e) { return e==WSAEWOULDBLOCK || e==WSAEINPROGRESS || e==WSAEINVAL; }
inline int net_poll(NetPoll* p, std::size_t n, int ms) { return WSAPoll(p,static_cast<ULONG>(n),ms); }
inline void net_timeout(Socket s, int ms) { DWORD timeout=static_cast<DWORD>(ms); setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout)); setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout)); }
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
using Socket = int;
using NetPoll = pollfd;
using NetSockLen = socklen_t;
inline constexpr Socket invalid_socket = -1;
inline bool net_init() { signal(SIGPIPE,SIG_IGN); return true; }
inline void net_cleanup() {}
inline void net_close(Socket s) { close(s); }
inline int net_error() { return errno; }
inline bool net_retry(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINTR; }
inline bool net_nonblocking(Socket s) { int f=fcntl(s,F_GETFL,0); return f!=-1 && fcntl(s,F_SETFL,f|O_NONBLOCK)!=-1; }
inline bool net_blocking(Socket s) { int f=fcntl(s,F_GETFL,0); return f!=-1 && fcntl(s,F_SETFL,f&~O_NONBLOCK)!=-1; }
inline bool net_connect_pending(int e) { return e==EINPROGRESS || e==EWOULDBLOCK; }
inline int net_poll(NetPoll* p, std::size_t n, int ms) { return poll(p,n,ms); }
inline void net_timeout(Socket s, int ms) { timeval t{ms/1000,(ms%1000)*1000}; setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t)); setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t)); }
#endif
struct NetRuntime { bool ok = net_init(); ~NetRuntime() { if(ok) net_cleanup(); } };

// Short request/response exchanges benefit from avoiding Nagle/delayed-ACK stalls.
// TCP is still a byte stream: this neither creates packet boundaries nor reduces RTT.
inline bool net_low_latency(Socket s) {int on=1;return setsockopt(s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&on),sizeof(on))==0;}
