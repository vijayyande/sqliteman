#pragma once

#include "net.h"
#include "serverdb.h"

#include <string>
#include <vector>

struct RedisReply {
    enum class Type { Nil, Status, Error, Integer, Bulk, Array };
    Type type = Type::Nil;
    std::string str;
    long long integer = 0;
    std::vector<RedisReply> items;

    bool isError() const { return type == Type::Error; }
    bool isNil() const { return type == Type::Nil; }
    // Strings and integers as text; empty otherwise.
    std::string text() const { return type == Type::Integer ? std::to_string(integer) : str; }
};

// Redis over RESP2. target.database is the database number.
class RedisClient {
public:
    bool connect(const NativeTarget& target, std::string& error);
    bool connected() const { return socket_.isOpen(); }
    // Sends one command; on a broken connection the reply is an Error.
    RedisReply command(const std::vector<std::string>& args);
    const std::string& label() const { return label_; }
    const std::string& version() const { return version_; }

private:
    bool fill(std::string& error);
    bool readReply(RedisReply& out, int depth);
    bool readLine(std::string& line);
    bool readBytes(size_t n, std::string& out);

    Socket socket_;
    std::string buffer_;
    size_t pos_ = 0;
    std::string label_;
    std::string version_;
    std::string failure_;
};

// Redis-style glob escaping for SCAN MATCH.
std::string redisEscapeGlob(const std::string& s);
