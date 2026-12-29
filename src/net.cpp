#include "net.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SockHandle = SOCKET;
static const SockHandle kBad = INVALID_SOCKET;
static const int kSendFlags = 0;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
using SockHandle = int;
static const SockHandle kBad = -1;
static const int kSendFlags = MSG_NOSIGNAL;  // a closed connection is an error, not a fatal SIGPIPE
#endif

namespace {

#ifdef _WIN32
void startup() {
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)ok;
}
void closeHandle(SockHandle s) { closesocket(s); }
void setBlocking(SockHandle s, bool blocking) {
    u_long mode = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &mode);
}
#else
void startup() {}
void closeHandle(SockHandle s) { ::close(s); }
void setBlocking(SockHandle s, bool blocking) {
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
}
#endif

bool waitFor(SockHandle s, bool write, int timeoutMs) {
    fd_set set;
    fd_set failed;
    FD_ZERO(&set);
    FD_ZERO(&failed);
    FD_SET(s, &set);
    FD_SET(s, &failed);
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    // Windows reports a refused connection in the exception set, not the write set.
#ifdef _WIN32
    const int n = select(0, write ? nullptr : &set, write ? &set : nullptr, write ? &failed : nullptr, &tv);
#else
    const int n = select(static_cast<int>(s) + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv);
#endif
    return n > 0;
}

}  // namespace

bool Socket::connect(const std::string& host, const std::string& port, int timeoutMs, std::string& error) {
    close();
    startup();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &list) != 0 || !list) {
        error = "Cannot resolve host \"" + host + "\"";
        return false;
    }
    for (addrinfo* a = list; a; a = a->ai_next) {
        SockHandle s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == kBad) {
            continue;
        }
        setBlocking(s, false);
        const int rc = ::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen));
        bool ok = rc == 0;
        if (!ok) {
#ifdef _WIN32
            const bool pending = WSAGetLastError() == WSAEWOULDBLOCK;
#else
            const bool pending = errno == EINPROGRESS;
#endif
            if (pending && waitFor(s, true, timeoutMs)) {
                int err = 0;
#ifdef _WIN32
                int len = sizeof err;
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
#else
                socklen_t len = sizeof err;
                getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len);
#endif
                ok = err == 0;
            }
        }
        if (ok) {
            setBlocking(s, true);
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
            fd_ = static_cast<long long>(s);
            freeaddrinfo(list);
            return true;
        }
        closeHandle(s);
    }
    freeaddrinfo(list);
    error = "Cannot connect to " + host + ":" + port + " (connection refused or timed out)";
    return false;
}

bool Socket::sendAll(const char* data, size_t size) {
    if (fd_ == -1) {
        return false;
    }
    size_t sent = 0;
    while (sent < size) {
        const int n = ::send(static_cast<SockHandle>(fd_), data + sent, static_cast<int>(size - sent), kSendFlags);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

long Socket::receive(char* buffer, size_t size, int timeoutMs) {
    if (fd_ == -1 || !waitFor(static_cast<SockHandle>(fd_), false, timeoutMs)) {
        return -1;
    }
    return ::recv(static_cast<SockHandle>(fd_), buffer, static_cast<int>(size), 0);
}

void Socket::close() {
    if (fd_ != -1) {
        closeHandle(static_cast<SockHandle>(fd_));
        fd_ = -1;
    }
}
