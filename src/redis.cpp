#include "redis.h"

#include <cstdlib>

bool RedisClient::fill(std::string& error) {
    char buf[16384];
    const long n = socket_.receive(buf, sizeof buf, 15000);
    if (n <= 0) {
        error = n == 0 ? "The server closed the connection" : "The server did not answer in time";
        socket_.close();
        return false;
    }
    if (pos_ > 0 && pos_ == buffer_.size()) {
        buffer_.clear();
        pos_ = 0;
    }
    buffer_.append(buf, static_cast<size_t>(n));
    return true;
}

bool RedisClient::readLine(std::string& line) {
    while (true) {
        const size_t end = buffer_.find("\r\n", pos_);
        if (end != std::string::npos) {
            line = buffer_.substr(pos_, end - pos_);
            pos_ = end + 2;
            return true;
        }
        if (!fill(failure_)) {
            return false;
        }
    }
}

bool RedisClient::readBytes(size_t n, std::string& out) {
    while (buffer_.size() - pos_ < n + 2) {
        if (!fill(failure_)) {
            return false;
        }
    }
    out = buffer_.substr(pos_, n);
    pos_ += n + 2;
    return true;
}

bool RedisClient::readReply(RedisReply& out, int depth) {
    std::string line;
    if (depth > 32 || !readLine(line) || line.empty()) {
        return false;
    }
    const char kind = line[0];
    const std::string rest = line.substr(1);
    switch (kind) {
    case '+':
        out.type = RedisReply::Type::Status;
        out.str = rest;
        return true;
    case '-':
        out.type = RedisReply::Type::Error;
        out.str = rest;
        return true;
    case ':':
        out.type = RedisReply::Type::Integer;
        out.integer = std::strtoll(rest.c_str(), nullptr, 10);
        return true;
    case '$': {
        const long long n = std::strtoll(rest.c_str(), nullptr, 10);
        if (n < 0) {
            out.type = RedisReply::Type::Nil;
            return true;
        }
        out.type = RedisReply::Type::Bulk;
        return readBytes(static_cast<size_t>(n), out.str);
    }
    case '*': {
        const long long n = std::strtoll(rest.c_str(), nullptr, 10);
        if (n < 0) {
            out.type = RedisReply::Type::Nil;
            return true;
        }
        out.type = RedisReply::Type::Array;
        for (long long i = 0; i < n; ++i) {
            RedisReply item;
            if (!readReply(item, depth + 1)) {
                return false;
            }
            out.items.push_back(std::move(item));
        }
        return true;
    }
    default:
        failure_ = "Unexpected reply from the server";
        return false;
    }
}

RedisReply RedisClient::command(const std::vector<std::string>& args) {
    RedisReply reply;
    reply.type = RedisReply::Type::Error;
    if (!socket_.isOpen()) {
        reply.str = "Not connected";
        return reply;
    }
    std::string wire = "*" + std::to_string(args.size()) + "\r\n";
    for (const auto& a : args) {
        wire += "$" + std::to_string(a.size()) + "\r\n" + a + "\r\n";
    }
    failure_.clear();
    if (!socket_.sendAll(wire.data(), wire.size())) {
        socket_.close();
        reply.str = "The connection was lost";
        return reply;
    }
    RedisReply parsed;
    if (!readReply(parsed, 0)) {
        socket_.close();
        reply.str = failure_.empty() ? "The connection was lost" : failure_;
        return reply;
    }
    return parsed;
}

bool RedisClient::connect(const NativeTarget& target, std::string& error) {
    socket_.close();
    buffer_.clear();
    pos_ = 0;
    if (!socket_.connect(target.host, target.port.empty() ? "6379" : target.port, 8000, error)) {
        return false;
    }
    if (!target.password.empty()) {
        const RedisReply r = target.user.empty() ? command({"AUTH", target.password})
                                                 : command({"AUTH", target.user, target.password});
        if (r.isError()) {
            error = r.str;
            socket_.close();
            return false;
        }
    }
    const RedisReply ping = command({"PING"});
    if (ping.isError()) {
        error = ping.str.rfind("NOAUTH", 0) == 0 ? "The server requires a password" : ping.str;
        socket_.close();
        return false;
    }
    if (!target.database.empty() && target.database != "0") {
        const RedisReply sel = command({"SELECT", target.database});
        if (sel.isError()) {
            error = sel.str;
            socket_.close();
            return false;
        }
    }
    const RedisReply info = command({"INFO", "server"});
    const size_t at = info.str.find("redis_version:");
    if (at != std::string::npos) {
        version_ = info.str.substr(at + 14, info.str.find_first_of("\r\n", at) - at - 14);
    }
    label_ = "Redis " + version_ + " · " + target.host + ":" + (target.port.empty() ? "6379" : target.port);
    return true;
}

std::string redisEscapeGlob(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '*' || c == '?' || c == '[' || c == ']' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out;
}
