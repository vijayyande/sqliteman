#pragma once

#include <cstddef>
#include <string>

// A blocking TCP client socket for the Redis and MongoDB protocols.
class Socket {
public:
    Socket() = default;
    ~Socket() { close(); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    bool connect(const std::string& host, const std::string& port, int timeoutMs, std::string& error);
    bool sendAll(const char* data, size_t size);
    // Waits up to timeoutMs for data; returns the byte count, 0 when the peer closed, -1 on error or timeout.
    long receive(char* buffer, size_t size, int timeoutMs);
    void close();
    bool isOpen() const { return fd_ != -1; }

private:
    long long fd_ = -1;
};
