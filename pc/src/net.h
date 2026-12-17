#pragma once
// Minimal blocking TCP client, Windows (Winsock) and POSIX.

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kBadSocket = INVALID_SOCKET;
inline void closeSocket(socket_t s) { closesocket(s); }
struct NetInit {
    NetInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
    ~NetInit() { WSACleanup(); }
};
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kBadSocket = -1;
inline void closeSocket(socket_t s) { ::close(s); }
struct NetInit {};
#endif

class Socket {
public:
    Socket() = default;
    ~Socket() { close(); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    bool connect(const std::string& host, int port) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0)
            return false;
        for (addrinfo* a = res; a; a = a->ai_next) {
            socket_t s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == kBadSocket) continue;
            if (::connect(s, a->ai_addr, (int)a->ai_addrlen) == 0) {
                int one = 1;
                setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
                int rcv = 1 << 20;
                setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&rcv, sizeof rcv);
                s_ = s;
                break;
            }
            closeSocket(s);
        }
        freeaddrinfo(res);
        return s_ != kBadSocket;
    }

    // Returns bytes read, 0 on orderly close, <0 on error.
    int recv(void* buf, int len) { return (int)::recv(s_, (char*)buf, len, 0); }

    void close() {
        if (s_ != kBadSocket) closeSocket(s_);
        s_ = kBadSocket;
    }

private:
    socket_t s_ = kBadSocket;
};
