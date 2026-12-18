#pragma once
// Minimal blocking TCP client, Windows (Winsock) and POSIX.

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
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
#include <arpa/inet.h>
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
    explicit Socket(socket_t s) : s_(s) {}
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

    // Reads exactly `len` bytes. False if the connection closed or failed first.
    bool recvAll(void* buf, size_t len) {
        char* p = (char*)buf;
        while (len > 0) {
            int n = (int)::recv(s_, p, (int)(len > (1u << 20) ? (1u << 20) : len), 0);
            if (n <= 0) return false;
            p += n;
            len -= size_t(n);
        }
        return true;
    }

    void close() {
        if (s_ != kBadSocket) closeSocket(s_);
        s_ = kBadSocket;
    }

private:
    socket_t s_ = kBadSocket;
};

// TCP server socket that waits for the phone.
class Listener {
public:
    ~Listener() { if (s_ != kBadSocket) closeSocket(s_); }

    bool listen(int port) {
        s_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s_ == kBadSocket) return false;
        int one = 1;
#ifndef _WIN32
        setsockopt(s_, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
#endif
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(s_, (const sockaddr*)&a, sizeof a) != 0) return false;
        return ::listen(s_, 1) == 0;
    }

    // Blocks until a phone connects. Fills `peerIp`.
    socket_t accept(std::string& peerIp) {
        sockaddr_in a{};
        socklen_t len = sizeof a;
        socket_t c = ::accept(s_, (sockaddr*)&a, &len);
        if (c == kBadSocket) return c;
        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
        peerIp = ip;
        int one = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
        int rcv = 1 << 20;
        setsockopt(c, SOL_SOCKET, SO_RCVBUF, (const char*)&rcv, sizeof rcv);
        return c;
    }

private:
    socket_t s_ = kBadSocket;
};

// The PC's LAN address: the source address the OS would use to reach the internet.
// No packet is sent (connect() on UDP only picks a route).
inline std::string primaryLanIp() {
    socket_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kBadSocket) return "";
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &a.sin_addr);
    std::string ip;
    if (::connect(s, (const sockaddr*)&a, sizeof a) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof me;
        if (getsockname(s, (sockaddr*)&me, &len) == 0) {
            char buf[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &me.sin_addr, buf, sizeof buf);
            ip = buf;
        }
    }
    closeSocket(s);
    return ip;
}
