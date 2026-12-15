#pragma once

// A small MongoDB client: BSON, extended JSON, the OP_MSG wire protocol and
// SCRAM-SHA-256 login. It has no TLS support, so it talks to servers that
// accept plain connections (a local server, a container, a trusted network).

#include "net.h"
#include "serverdb.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mongo {

// ---- hashing and encoding (public so they can be tested against known vectors)
std::string sha256(const std::string& data);  // 32 raw bytes
std::string hmacSha256(const std::string& key, const std::string& message);
std::string pbkdf2Sha256(const std::string& password, const std::string& salt, int iterations);  // 32 raw bytes
std::string base64Encode(const std::string& data);
bool base64Decode(const std::string& text, std::string& out);
std::string toHex(const std::string& data);

// What a SCRAM-SHA-256 client computes from the server's first message.
struct ScramProof {
    std::string finalMessage;      // the client-final message to send
    std::string serverSignature;   // base64 of what the server must answer with ("v=")
};
bool scramProof(const std::string& password, const std::string& clientFirstBare, const std::string& serverFirst,
                const std::string& clientNonce, ScramProof& out, std::string& error);

// ---- values
struct Value {
    enum Type : unsigned char {
        Double = 1,
        String = 2,
        Doc = 3,
        Array = 4,
        Binary = 5,
        Undefined = 6,
        ObjectId = 7,
        Bool = 8,
        Date = 9,
        Null = 10,
        Regex = 11,
        DbPointer = 12,
        Code = 13,
        Symbol = 14,
        CodeScope = 15,
        Int32 = 16,
        Timestamp = 17,
        Int64 = 18,
        Decimal = 19,
        MaxKey = 127,
        MinKey = 255,
    };

    Type type = Null;
    double d = 0;
    int64_t i = 0;           // Int32, Int64, Date (ms since 1970) and Timestamp (increment low, seconds high)
    bool b = false;
    std::string s;           // text, code, binary bytes, raw object id, regex pattern, db pointer namespace, raw decimal
    std::string s2;          // regex options, db pointer id
    unsigned char subtype = 0;
    std::vector<std::pair<std::string, Value>> kids;  // members of a document or array; the scope of CodeScope

    static Value text(const std::string& v);
    static Value int32(int32_t v);
    static Value int64(int64_t v);
    static Value boolean(bool v);
    static Value document();
    static Value array();
    static Value binary(unsigned char subtype, const std::string& bytes);

    Value& add(const std::string& key, Value v);  // appends to a document or array
    const Value* find(const std::string& key) const;
    bool isNumber() const { return type == Double || type == Int32 || type == Int64; }
    double number() const { return type == Double ? d : static_cast<double>(i); }
};

// BSON bytes. Decode checks every length and returns false with `error` instead of reading past the end.
std::string encode(const Value& document);
bool decode(const std::string& bytes, Value& out, std::string& error);

// Extended JSON as the MongoDB tools write it (canonical for numbers, ISO text for dates).
std::string toJson(const Value& v, bool pretty);
// Accepts plain JSON, extended JSON, and bare keys ({name: "x"}).
bool fromJson(const std::string& text, Value& out, std::string& error);

// ---- connection
class Client {
public:
    bool connect(const NativeTarget& target, const std::string& authDb, std::string& error);
    // Runs a command (a document whose first key is the command name) in a database.
    bool run(const std::string& db, Value command, Value& reply, std::string& error);
    bool connected() const { return socket_.isOpen(); }
    void close() { socket_.close(); }
    const std::string& label() const { return label_; }
    const std::string& version() const { return version_; }

private:
    bool exchange(const std::string& db, Value command, Value& reply, std::string& error);
    bool login(const NativeTarget& target, const std::string& authDb, std::string& error);

    Socket socket_;
    int32_t nextId_ = 1;
    std::string label_;
    std::string version_;
};

// Checks the codec, hashing and login maths against published values; returns false and prints on failure.
bool selfTest(std::string& report);

}  // namespace mongo
