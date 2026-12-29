#include "mongo.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

namespace mongo {

// ===================================================================================
// SHA-256, HMAC, PBKDF2, Base64
// ===================================================================================

namespace {

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
    0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
    0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
    0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) {
    return (x >> n) | (x << (32 - n));
}

class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                         0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::copy(init, init + 8, h_);
        length_ = 0;
        used_ = 0;
    }

    void update(const unsigned char* data, size_t size) {
        length_ += size;
        while (size > 0) {
            const size_t take = std::min(size, sizeof block_ - used_);
            std::memcpy(block_ + used_, data, take);
            used_ += take;
            data += take;
            size -= take;
            if (used_ == sizeof block_) {
                compress(block_);
                used_ = 0;
            }
        }
    }
    void update(const std::string& s) { update(reinterpret_cast<const unsigned char*>(s.data()), s.size()); }

    std::string finish() {
        const uint64_t bits = length_ * 8;
        const unsigned char one = 0x80;
        update(&one, 1);
        const unsigned char zero = 0;
        while (used_ != 56) {
            update(&zero, 1);
        }
        unsigned char tail[8];
        for (int i = 0; i < 8; ++i) {
            tail[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        }
        update(tail, 8);
        std::string out(32, '\0');
        for (int i = 0; i < 8; ++i) {
            for (int j = 0; j < 4; ++j) {
                out[static_cast<size_t>(i * 4 + j)] = static_cast<char>(h_[i] >> (24 - 8 * j));
            }
        }
        return out;
    }

private:
    void compress(const unsigned char* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = static_cast<uint32_t>(p[i * 4]) << 24 | static_cast<uint32_t>(p[i * 4 + 1]) << 16 |
                   static_cast<uint32_t>(p[i * 4 + 2]) << 8 | static_cast<uint32_t>(p[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = h + s1 + ch + kK[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h_[0] += a;
        h_[1] += b;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
        h_[5] += f;
        h_[6] += g;
        h_[7] += h;
    }

    uint32_t h_[8];
    uint64_t length_ = 0;
    unsigned char block_[64];
    size_t used_ = 0;
};

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

}  // namespace

std::string sha256(const std::string& data) {
    Sha256 h;
    h.update(data);
    return h.finish();
}

std::string hmacSha256(const std::string& key, const std::string& message) {
    std::string k = key.size() > 64 ? sha256(key) : key;
    k.resize(64, '\0');
    std::string inner(64, '\0');
    std::string outer(64, '\0');
    for (size_t i = 0; i < 64; ++i) {
        inner[i] = static_cast<char>(k[i] ^ 0x36);
        outer[i] = static_cast<char>(k[i] ^ 0x5c);
    }
    return sha256(outer + sha256(inner + message));
}

std::string pbkdf2Sha256(const std::string& password, const std::string& salt, int iterations) {
    // One 32-byte block is all SCRAM needs.
    std::string u = hmacSha256(password, salt + std::string("\0\0\0\1", 4));
    std::string t = u;
    for (int i = 1; i < iterations; ++i) {
        u = hmacSha256(password, u);
        for (size_t j = 0; j < t.size(); ++j) {
            t[j] = static_cast<char>(t[j] ^ u[j]);
        }
    }
    return t;
}

std::string base64Encode(const std::string& data) {
    std::string out;
    size_t i = 0;
    while (i + 2 < data.size()) {
        const uint32_t n = static_cast<uint32_t>(static_cast<unsigned char>(data[i])) << 16 |
                           static_cast<uint32_t>(static_cast<unsigned char>(data[i + 1])) << 8 |
                           static_cast<unsigned char>(data[i + 2]);
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += kB64[(n >> 6) & 63];
        out += kB64[n & 63];
        i += 3;
    }
    if (i + 1 == data.size()) {
        const uint32_t n = static_cast<uint32_t>(static_cast<unsigned char>(data[i])) << 16;
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        const uint32_t n = static_cast<uint32_t>(static_cast<unsigned char>(data[i])) << 16 |
                           static_cast<uint32_t>(static_cast<unsigned char>(data[i + 1])) << 8;
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += kB64[(n >> 6) & 63];
        out += '=';
    }
    return out;
}

bool base64Decode(const std::string& text, std::string& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    size_t padding = 0;
    for (const char c : text) {
        if (c == '=') {
            ++padding;
            continue;
        }
        if (c == '\n' || c == '\r' || c == ' ') {
            continue;
        }
        if (padding > 0) {
            return false;
        }
        const char* p = std::strchr(kB64, c);
        if (!p || c == '\0') {
            return false;
        }
        acc = (acc << 6) | static_cast<uint32_t>(p - kB64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((acc >> bits) & 0xff);
        }
    }
    return padding <= 2;
}

std::string toHex(const std::string& data) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (const char c : data) {
        out += hex[(static_cast<unsigned char>(c) >> 4) & 15];
        out += hex[static_cast<unsigned char>(c) & 15];
    }
    return out;
}

namespace {

bool fromHex(const std::string& text, std::string& out) {
    out.clear();
    if (text.size() % 2 != 0) {
        return false;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < text.size(); i += 2) {
        const int a = nibble(text[i]);
        const int b = nibble(text[i + 1]);
        if (a < 0 || b < 0) {
            return false;
        }
        out += static_cast<char>(a * 16 + b);
    }
    return true;
}

}  // namespace

// ===================================================================================
// SCRAM-SHA-256 (RFC 5802 / 7677)
// ===================================================================================

bool scramProof(const std::string& password, const std::string& clientFirstBare, const std::string& serverFirst,
                const std::string& clientNonce, ScramProof& out, std::string& error) {
    std::string nonce;
    std::string salt64;
    int iterations = 0;
    size_t start = 0;
    while (start <= serverFirst.size()) {
        size_t end = serverFirst.find(',', start);
        if (end == std::string::npos) {
            end = serverFirst.size();
        }
        const std::string part = serverFirst.substr(start, end - start);
        if (part.rfind("r=", 0) == 0) {
            nonce = part.substr(2);
        } else if (part.rfind("s=", 0) == 0) {
            salt64 = part.substr(2);
        } else if (part.rfind("i=", 0) == 0) {
            iterations = std::atoi(part.c_str() + 2);
        }
        start = end + 1;
    }
    std::string salt;
    if (nonce.size() <= clientNonce.size() || nonce.compare(0, clientNonce.size(), clientNonce) != 0) {
        error = "The server's login reply does not continue our nonce.";
        return false;
    }
    if (!base64Decode(salt64, salt) || salt.empty()) {
        error = "The server's login reply has no valid salt.";
        return false;
    }
    if (iterations < 1 || iterations > 1000000) {
        error = "The server asked for an unreasonable number of login iterations.";
        return false;
    }
    const std::string salted = pbkdf2Sha256(password, salt, iterations);
    const std::string clientKey = hmacSha256(salted, "Client Key");
    const std::string storedKey = sha256(clientKey);
    const std::string withoutProof = "c=biws,r=" + nonce;
    const std::string authMessage = clientFirstBare + "," + serverFirst + "," + withoutProof;
    const std::string signature = hmacSha256(storedKey, authMessage);
    std::string proof(clientKey.size(), '\0');
    for (size_t i = 0; i < proof.size(); ++i) {
        proof[i] = static_cast<char>(clientKey[i] ^ signature[i]);
    }
    const std::string serverKey = hmacSha256(salted, "Server Key");
    out.finalMessage = withoutProof + ",p=" + base64Encode(proof);
    out.serverSignature = base64Encode(hmacSha256(serverKey, authMessage));
    return true;
}

// ===================================================================================
// Values and BSON
// ===================================================================================

Value Value::text(const std::string& v) {
    Value r;
    r.type = String;
    r.s = v;
    return r;
}
Value Value::int32(int32_t v) {
    Value r;
    r.type = Int32;
    r.i = v;
    return r;
}
Value Value::int64(int64_t v) {
    Value r;
    r.type = Int64;
    r.i = v;
    return r;
}
Value Value::boolean(bool v) {
    Value r;
    r.type = Bool;
    r.b = v;
    return r;
}
Value Value::document() {
    Value r;
    r.type = Doc;
    return r;
}
Value Value::array() {
    Value r;
    r.type = Array;
    return r;
}
Value Value::binary(unsigned char subtype, const std::string& bytes) {
    Value r;
    r.type = Binary;
    r.subtype = subtype;
    r.s = bytes;
    return r;
}

Value& Value::add(const std::string& key, Value v) {
    kids.emplace_back(type == Array ? std::to_string(kids.size()) : key, std::move(v));
    return *this;
}

const Value* Value::find(const std::string& key) const {
    for (const auto& k : kids) {
        if (k.first == key) {
            return &k.second;
        }
    }
    return nullptr;
}

namespace {

void put32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((v >> (8 * i)) & 0xff);
    }
}
void put64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out += static_cast<char>((v >> (8 * i)) & 0xff);
    }
}

void encodeBody(const Value& doc, std::string& out) {
    const size_t start = out.size();
    put32(out, 0);
    for (const auto& kid : doc.kids) {
        const Value& v = kid.second;
        out += static_cast<char>(v.type);
        out += kid.first.substr(0, kid.first.find('\0'));
        out += '\0';
        switch (v.type) {
        case Value::Double: {
            uint64_t bits;
            std::memcpy(&bits, &v.d, 8);
            put64(out, bits);
            break;
        }
        case Value::String:
        case Value::Code:
        case Value::Symbol:
            put32(out, static_cast<uint32_t>(v.s.size() + 1));
            out += v.s;
            out += '\0';
            break;
        case Value::Doc:
        case Value::Array:
            encodeBody(v, out);
            break;
        case Value::Binary:
            put32(out, static_cast<uint32_t>(v.s.size()));
            out += static_cast<char>(v.subtype);
            out += v.s;
            break;
        case Value::ObjectId: {
            std::string raw = v.s;
            raw.resize(12, '\0');
            out += raw;
            break;
        }
        case Value::Bool:
            out += static_cast<char>(v.b ? 1 : 0);
            break;
        case Value::Date:
        case Value::Timestamp:
        case Value::Int64:
            put64(out, static_cast<uint64_t>(v.i));
            break;
        case Value::Regex:
            out += v.s.substr(0, v.s.find('\0'));
            out += '\0';
            out += v.s2.substr(0, v.s2.find('\0'));
            out += '\0';
            break;
        case Value::DbPointer: {
            put32(out, static_cast<uint32_t>(v.s.size() + 1));
            out += v.s;
            out += '\0';
            std::string raw = v.s2;
            raw.resize(12, '\0');
            out += raw;
            break;
        }
        case Value::CodeScope: {
            const size_t at = out.size();
            put32(out, 0);
            put32(out, static_cast<uint32_t>(v.s.size() + 1));
            out += v.s;
            out += '\0';
            Value scope = Value::document();
            scope.kids = v.kids;
            encodeBody(scope, out);
            const uint32_t total = static_cast<uint32_t>(out.size() - at);
            for (int i = 0; i < 4; ++i) {
                out[at + static_cast<size_t>(i)] = static_cast<char>((total >> (8 * i)) & 0xff);
            }
            break;
        }
        case Value::Int32:
            put32(out, static_cast<uint32_t>(static_cast<int32_t>(v.i)));
            break;
        case Value::Decimal: {
            std::string raw = v.s;
            raw.resize(16, '\0');
            out += raw;
            break;
        }
        case Value::Undefined:
        case Value::Null:
        case Value::MaxKey:
        case Value::MinKey:
            break;
        }
    }
    out += '\0';
    const uint32_t total = static_cast<uint32_t>(out.size() - start);
    for (int i = 0; i < 4; ++i) {
        out[start + static_cast<size_t>(i)] = static_cast<char>((total >> (8 * i)) & 0xff);
    }
}

class Reader {
public:
    Reader(const std::string& bytes) : p_(reinterpret_cast<const unsigned char*>(bytes.data())), n_(bytes.size()) {}

    size_t pos() const { return pos_; }
    size_t size() const { return n_; }
    bool need(size_t k) const { return k <= n_ - pos_; }

    bool u8(unsigned char& v) {
        if (!need(1)) return false;
        v = p_[pos_++];
        return true;
    }
    bool u32(uint32_t& v) {
        if (!need(4)) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(p_[pos_ + static_cast<size_t>(i)]) << (8 * i);
        }
        pos_ += 4;
        return true;
    }
    bool u64(uint64_t& v) {
        if (!need(8)) return false;
        v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(p_[pos_ + static_cast<size_t>(i)]) << (8 * i);
        }
        pos_ += 8;
        return true;
    }
    bool bytes(size_t k, std::string& out) {
        if (!need(k)) return false;
        out.assign(reinterpret_cast<const char*>(p_ + pos_), k);
        pos_ += k;
        return true;
    }
    bool cstring(size_t limit, std::string& out) {
        out.clear();
        while (pos_ < limit && pos_ < n_) {
            const unsigned char c = p_[pos_++];
            if (c == 0) return true;
            out += static_cast<char>(c);
        }
        return false;
    }
    bool string32(std::string& out) {
        uint32_t len = 0;
        if (!u32(len) || len < 1 || !need(len)) return false;
        std::string raw;
        bytes(len, raw);
        if (raw.back() != '\0') return false;
        raw.pop_back();
        out = raw;
        return true;
    }

private:
    const unsigned char* p_;
    size_t n_;
    size_t pos_ = 0;
};

bool decodeBody(Reader& r, Value& out, bool isArray, int depth, std::string& error) {
    if (depth > 100) {
        error = "The document is nested too deeply.";
        return false;
    }
    const size_t start = r.pos();
    uint32_t total = 0;
    if (!r.u32(total) || total < 5 || total > r.size() - start) {
        error = "Damaged document length.";
        return false;
    }
    const size_t end = start + total;
    out = isArray ? Value::array() : Value::document();
    while (true) {
        unsigned char type = 0;
        if (r.pos() >= end || !r.u8(type)) {
            error = "A document ends without its closing byte.";
            return false;
        }
        if (type == 0) {
            if (r.pos() != end) {
                error = "A document's length does not match its content.";
                return false;
            }
            return true;
        }
        std::string name;
        if (!r.cstring(end, name)) {
            error = "Damaged element name.";
            return false;
        }
        Value v;
        v.type = static_cast<Value::Type>(type);
        bool ok = true;
        switch (type) {
        case Value::Double: {
            uint64_t bits = 0;
            ok = r.u64(bits);
            std::memcpy(&v.d, &bits, 8);
            break;
        }
        case Value::String:
        case Value::Code:
        case Value::Symbol:
            ok = r.string32(v.s);
            break;
        case Value::Doc:
        case Value::Array:
            if (!decodeBody(r, v, type == Value::Array, depth + 1, error)) {
                return false;
            }
            break;
        case Value::Binary: {
            uint32_t len = 0;
            unsigned char sub = 0;
            ok = r.u32(len) && r.u8(sub) && r.bytes(len, v.s);
            v.subtype = sub;
            break;
        }
        case Value::ObjectId:
            ok = r.bytes(12, v.s);
            break;
        case Value::Bool: {
            unsigned char b = 0;
            ok = r.u8(b);
            v.b = b != 0;
            break;
        }
        case Value::Date:
        case Value::Timestamp:
        case Value::Int64: {
            uint64_t n = 0;
            ok = r.u64(n);
            v.i = static_cast<int64_t>(n);
            break;
        }
        case Value::Regex:
            ok = r.cstring(end, v.s) && r.cstring(end, v.s2);
            break;
        case Value::DbPointer:
            ok = r.string32(v.s) && r.bytes(12, v.s2);
            break;
        case Value::CodeScope: {
            uint32_t whole = 0;
            Value scope;
            ok = r.u32(whole) && r.string32(v.s);
            if (ok && !decodeBody(r, scope, false, depth + 1, error)) {
                return false;
            }
            v.kids = scope.kids;
            break;
        }
        case Value::Int32: {
            uint32_t n = 0;
            ok = r.u32(n);
            v.i = static_cast<int32_t>(n);
            break;
        }
        case Value::Decimal:
            ok = r.bytes(16, v.s);
            break;
        case Value::Undefined:
        case Value::Null:
        case Value::MaxKey:
        case Value::MinKey:
            break;
        default:
            error = "The document has a value type (" + std::to_string(type) + ") that is not supported.";
            return false;
        }
        if (!ok || r.pos() > end) {
            error = "A value runs past the end of its document.";
            return false;
        }
        out.kids.emplace_back(name, std::move(v));
    }
}

}  // namespace

std::string encode(const Value& document) {
    std::string out;
    encodeBody(document, out);
    return out;
}

bool decode(const std::string& bytes, Value& out, std::string& error) {
    Reader r(bytes);
    return decodeBody(r, out, false, 0, error);
}

}  // namespace mongo

// ===================================================================================
// Extended JSON
// ===================================================================================

namespace mongo {
namespace {

void civilFromDays(int64_t z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t yy = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int>(yy + (m <= 2));
}

int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

constexpr int64_t kMaxIsoMs = 253402300800000LL;  // 10000-01-01

bool formatIso(int64_t ms, std::string& out) {
    if (ms < 0 || ms >= kMaxIsoMs) {
        return false;
    }
    int y;
    unsigned mo, d;
    civilFromDays(ms / 86400000, y, mo, d);
    const int64_t rest = ms % 86400000;
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ", y, mo, d, static_cast<int>(rest / 3600000),
                  static_cast<int>(rest / 60000 % 60), static_cast<int>(rest / 1000 % 60), static_cast<int>(rest % 1000));
    out = buf;
    return true;
}

bool parseIso(const std::string& s, int64_t& ms) {
    size_t p = 0;
    auto num = [&](size_t digits, int& v) {
        if (p + digits > s.size()) return false;
        v = 0;
        for (size_t i = 0; i < digits; ++i) {
            const char c = s[p + i];
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        p += digits;
        return true;
    };
    auto eat = [&](char c) {
        if (p < s.size() && s[p] == c) {
            ++p;
            return true;
        }
        return false;
    };
    int y, mo, d, h = 0, mi = 0, sec = 0, frac = 0;
    if (!num(4, y) || !eat('-') || !num(2, mo) || !eat('-') || !num(2, d)) return false;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    if (eat('T') || eat(' ')) {
        if (!num(2, h) || !eat(':') || !num(2, mi)) return false;
        if (eat(':') && !num(2, sec)) return false;
        if (eat('.')) {
            int digits = 0;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
                if (digits < 3) {
                    frac = frac * 10 + (s[p] - '0');
                    ++digits;
                }
                ++p;
            }
            if (digits == 0) return false;
            while (digits++ < 3) frac *= 10;
        }
    }
    int offsetMin = 0;
    if (eat('Z')) {
    } else if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
        const int sign = s[p++] == '-' ? -1 : 1;
        int oh, om = 0;
        if (!num(2, oh)) return false;
        eat(':');
        if (p < s.size() && !num(2, om)) return false;
        offsetMin = sign * (oh * 60 + om);
    }
    if (p != s.size() || h > 23 || mi > 59 || sec > 60) return false;
    ms = ((daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 24 + h) * 60 + mi - offsetMin) * 60000 +
         static_cast<int64_t>(sec) * 1000 + frac;
    return true;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

std::string formatDouble(double d) {
    char buf[40];
    for (int precision = 15; precision <= 17; ++precision) {
        std::snprintf(buf, sizeof buf, "%.*g", precision, d);
        if (std::strtod(buf, nullptr) == d) {
            break;
        }
    }
    std::string s = buf;
    if (s.find_first_of(".eE") == std::string::npos) {
        s += ".0";
    }
    return s;
}

bool isScalar(const Value& v) {
    return v.type != Value::Doc && v.type != Value::Array && v.type != Value::CodeScope;
}

void writeValue(const Value& v, bool pretty, int level, std::string& out);

// A wrapper such as {"$oid":"…"} always stays on one line.
std::string wrap(const std::string& key, const std::string& inner) {
    return "{" + quote(key) + ":" + inner + "}";
}

void writeMembers(const Value& v, bool pretty, int level, std::string& out) {
    const bool isArray = v.type == Value::Array;
    const char open = isArray ? '[' : '{';
    const char close = isArray ? ']' : '}';
    if (v.kids.empty()) {
        out += open;
        out += close;
        return;
    }
    bool inlineIt = !pretty;
    if (pretty && isArray) {
        size_t total = 0;
        inlineIt = true;
        for (const auto& k : v.kids) {
            std::string one;
            writeValue(k.second, false, 0, one);
            total += one.size() + 2;
            if (!isScalar(k.second) || total > 70) {
                inlineIt = false;
                break;
            }
        }
    }
    out += open;
    for (size_t i = 0; i < v.kids.size(); ++i) {
        if (i > 0) {
            out += inlineIt && pretty ? ", " : ",";
        }
        if (!inlineIt) {
            out += '\n';
            out.append(static_cast<size_t>(level + 1) * 2, ' ');
        }
        if (!isArray) {
            out += quote(v.kids[i].first);
            out += pretty ? ": " : ":";
        }
        writeValue(v.kids[i].second, pretty, level + 1, out);
    }
    if (!inlineIt) {
        out += '\n';
        out.append(static_cast<size_t>(level) * 2, ' ');
    }
    out += close;
}

void writeValue(const Value& v, bool pretty, int level, std::string& out) {
    switch (v.type) {
    case Value::Double:
        if (std::isnan(v.d)) {
            out += wrap("$numberDouble", "\"NaN\"");
        } else if (std::isinf(v.d)) {
            out += wrap("$numberDouble", v.d > 0 ? "\"Infinity\"" : "\"-Infinity\"");
        } else {
            out += formatDouble(v.d);
        }
        break;
    case Value::String:
        out += quote(v.s);
        break;
    case Value::Doc:
    case Value::Array:
        writeMembers(v, pretty, level, out);
        break;
    case Value::Binary: {
        char sub[8];
        std::snprintf(sub, sizeof sub, "%02x", static_cast<unsigned>(v.subtype));
        out += wrap("$binary", "{\"base64\":" + quote(base64Encode(v.s)) + ",\"subType\":\"" + sub + "\"}");
        break;
    }
    case Value::Undefined:
        out += wrap("$undefined", "true");
        break;
    case Value::ObjectId:
        out += wrap("$oid", quote(toHex(v.s)));
        break;
    case Value::Bool:
        out += v.b ? "true" : "false";
        break;
    case Value::Date: {
        std::string iso;
        if (formatIso(v.i, iso)) {
            out += wrap("$date", quote(iso));
        } else {
            out += wrap("$date", wrap("$numberLong", quote(std::to_string(v.i))));
        }
        break;
    }
    case Value::Null:
        out += "null";
        break;
    case Value::Regex:
        out += wrap("$regularExpression", "{\"pattern\":" + quote(v.s) + ",\"options\":" + quote(v.s2) + "}");
        break;
    case Value::DbPointer:
        out += wrap("$dbPointer", "{\"$ref\":" + quote(v.s) + ",\"$id\":" + wrap("$oid", quote(toHex(v.s2))) + "}");
        break;
    case Value::Code:
        out += wrap("$code", quote(v.s));
        break;
    case Value::Symbol:
        out += wrap("$symbol", quote(v.s));
        break;
    case Value::CodeScope: {
        Value scope = Value::document();
        scope.kids = v.kids;
        std::string text;
        writeMembers(scope, pretty, level + 1, text);
        out += std::string("{") + (pretty ? "\"$code\": " : "\"$code\":") + quote(v.s) + (pretty ? ", " : ",") +
               (pretty ? "\"$scope\": " : "\"$scope\":") + text + "}";
        break;
    }
    case Value::Int32:
        out += std::to_string(v.i);
        break;
    case Value::Timestamp:
        out += wrap("$timestamp", "{\"t\":" + std::to_string(static_cast<uint64_t>(v.i) >> 32) +
                                      ",\"i\":" + std::to_string(static_cast<uint64_t>(v.i) & 0xffffffffULL) + "}");
        break;
    case Value::Int64:
        out += wrap("$numberLong", quote(std::to_string(v.i)));
        break;
    case Value::Decimal:
        out += wrap("$numberDecimal128Raw", quote(toHex(v.s)));
        break;
    case Value::MaxKey:
        out += wrap("$maxKey", "1");
        break;
    case Value::MinKey:
        out += wrap("$minKey", "1");
        break;
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : s_(text) {}

    bool parse(Value& out, std::string& error) {
        skip();
        if (!value(out)) {
            error = error_;
            return false;
        }
        skip();
        if (pos_ != s_.size()) {
            fail("Unexpected text after the end of the value");
            error = error_;
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    int depth_ = 0;
    std::string error_;

    bool fail(const std::string& what) {
        if (error_.empty()) {
            int line = 1, col = 1;
            for (size_t i = 0; i < pos_ && i < s_.size(); ++i) {
                if (s_[i] == '\n') {
                    ++line;
                    col = 1;
                } else {
                    ++col;
                }
            }
            error_ = what + " at line " + std::to_string(line) + ", column " + std::to_string(col) + ".";
        }
        return false;
    }

    void skip() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool eat(char c) {
        skip();
        if (pos_ < s_.size() && s_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(uint32_t& v) {
        if (pos_ + 4 > s_.size()) return fail("Incomplete \\u escape");
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("Bad \\u escape");
        }
        return true;
    }

    bool str(std::string& out) {
        out.clear();
        ++pos_;  // opening quote
        while (true) {
            if (pos_ >= s_.size()) return fail("The text is not closed by a quote");
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) return fail("Unfinished escape");
            const char e = s_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && pos_ + 1 < s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                    pos_ += 2;
                    uint32_t low = 0;
                    if (!hex4(low)) return false;
                    if (low >= 0xDC00 && low < 0xE000) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else {
                        return fail("Bad surrogate pair");
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                --pos_;
                return fail(std::string("Unknown escape \\") + e);
            }
        }
    }

    bool key(std::string& out) {
        skip();
        if (pos_ < s_.size() && s_[pos_] == '"') {
            return str(out);
        }
        const size_t start = pos_;
        while (pos_ < s_.size() &&
               (std::isalnum(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '_' || s_[pos_] == '$' || s_[pos_] == '.')) {
            ++pos_;
        }
        if (pos_ == start) return fail("Expected a field name");
        out = s_.substr(start, pos_ - start);
        return true;
    }

    bool value(Value& out) {
        skip();
        if (pos_ >= s_.size()) return fail("The text ends too early");
        if (++depth_ > 200) return fail("Nested too deeply");
        const bool ok = valueInner(out);
        --depth_;
        return ok;
    }

    bool valueInner(Value& out) {
        const char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            out = Value::document();
            if (eat('}')) return true;
            while (true) {
                std::string k;
                if (!key(k)) return false;
                if (!eat(':')) return fail("Expected ':' after the field name");
                Value v;
                if (!value(v)) return false;
                out.kids.emplace_back(k, std::move(v));
                if (eat(',')) {
                    skip();
                    if (pos_ < s_.size() && s_[pos_] == '}') {  // a trailing comma is forgiven
                        ++pos_;
                        break;
                    }
                    continue;
                }
                if (eat('}')) break;
                return fail("Expected ',' or '}'");
            }
            return convertExtended(out);
        }
        if (c == '[') {
            ++pos_;
            out = Value::array();
            if (eat(']')) return true;
            while (true) {
                Value v;
                if (!value(v)) return false;
                out.add("", std::move(v));
                if (eat(',')) {
                    skip();
                    if (pos_ < s_.size() && s_[pos_] == ']') {
                        ++pos_;
                        return true;
                    }
                    continue;
                }
                if (eat(']')) return true;
                return fail("Expected ',' or ']'");
            }
        }
        if (c == '"') {
            out = Value();
            out.type = Value::String;
            return str(out.s);
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = Value::boolean(true);
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = Value::boolean(false);
            return true;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = Value();
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t start = pos_;
            bool real = false;
            while (pos_ < s_.size() &&
                   (std::isdigit(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '-' || s_[pos_] == '+' || s_[pos_] == '.' ||
                    s_[pos_] == 'e' || s_[pos_] == 'E')) {
                if (s_[pos_] == '.' || s_[pos_] == 'e' || s_[pos_] == 'E') real = true;
                ++pos_;
            }
            const std::string token = s_.substr(start, pos_ - start);
            char* end = nullptr;
            errno = 0;
            if (!real) {
                const long long n = std::strtoll(token.c_str(), &end, 10);
                if (end == token.c_str() + token.size() && errno == 0) {
                    out = (n >= INT32_MIN && n <= INT32_MAX) ? Value::int32(static_cast<int32_t>(n)) : Value::int64(n);
                    return true;
                }
            }
            errno = 0;
            const double d = std::strtod(token.c_str(), &end);
            if (end != token.c_str() + token.size()) {
                pos_ = start;
                return fail("Not a valid number");
            }
            out = Value();
            out.type = Value::Double;
            out.d = d;
            return true;
        }
        return fail(std::string("Unexpected '") + c + "'");
    }

    // {"$oid": …} and the other one-key wrappers become real typed values.
    bool convertExtended(Value& v) {
        if (v.kids.empty() || v.kids[0].first.empty() || v.kids[0].first[0] != '$') {
            return true;
        }
        // Copies: `v` is overwritten by the result, which would leave references into it dangling.
        const std::string k = v.kids[0].first;
        const Value a = v.kids[0].second;
        const auto members = v.kids;
        const size_t n = members.size();
        auto badWrapper = [&]() { return fail("The " + k + " value is not in the expected form"); };

        if (k == "$oid" && n == 1) {
            std::string raw;
            if (a.type != Value::String || a.s.size() != 24 || !fromHex(a.s, raw)) return badWrapper();
            v = Value();
            v.type = Value::ObjectId;
            v.s = raw;
        } else if (k == "$numberLong" && n == 1) {
            if (a.type != Value::String) return badWrapper();
            char* end = nullptr;
            errno = 0;
            const long long x = std::strtoll(a.s.c_str(), &end, 10);
            if (a.s.empty() || *end != '\0' || errno != 0) return badWrapper();
            v = Value::int64(x);
        } else if (k == "$numberInt" && n == 1) {
            if (a.type != Value::String) return badWrapper();
            char* end = nullptr;
            const long x = std::strtol(a.s.c_str(), &end, 10);
            if (a.s.empty() || *end != '\0') return badWrapper();
            v = Value::int32(static_cast<int32_t>(x));
        } else if (k == "$numberDouble" && n == 1) {
            if (a.type != Value::String) return badWrapper();
            Value d;
            d.type = Value::Double;
            if (a.s == "NaN") d.d = std::nan("");
            else if (a.s == "Infinity") d.d = HUGE_VAL;
            else if (a.s == "-Infinity") d.d = -HUGE_VAL;
            else {
                char* end = nullptr;
                d.d = std::strtod(a.s.c_str(), &end);
                if (a.s.empty() || *end != '\0') return badWrapper();
            }
            v = d;
        } else if (k == "$numberDecimal128Raw" && n == 1) {
            std::string raw;
            if (a.type != Value::String || !fromHex(a.s, raw) || raw.size() != 16) return badWrapper();
            v = Value();
            v.type = Value::Decimal;
            v.s = raw;
        } else if (k == "$date" && n == 1) {
            int64_t ms = 0;
            if (a.type == Value::String) {
                if (!parseIso(a.s, ms)) return fail("The $date text is not an ISO date such as 2024-01-31T10:00:00Z");
            } else if (a.type == Value::Int32 || a.type == Value::Int64) {
                ms = a.i;  // {"$numberLong": …} inside has already become an Int64
            } else {
                return badWrapper();
            }
            v = Value();
            v.type = Value::Date;
            v.i = ms;
        } else if (k == "$binary" && n == 1) {
            const Value* b64 = a.find("base64");
            const Value* sub = a.find("subType");
            std::string raw;
            if (a.type != Value::Doc || !b64 || b64->type != Value::String || !base64Decode(b64->s, raw)) return badWrapper();
            unsigned long subtype = 0;
            if (sub && sub->type == Value::String) subtype = std::strtoul(sub->s.c_str(), nullptr, 16);
            v = Value::binary(static_cast<unsigned char>(subtype), raw);
        } else if (k == "$regularExpression" && n == 1) {
            const Value* p = a.find("pattern");
            const Value* o = a.find("options");
            if (a.type != Value::Doc || !p || p->type != Value::String) return badWrapper();
            v = Value();
            v.type = Value::Regex;
            v.s = p->s;
            v.s2 = o && o->type == Value::String ? o->s : std::string();
        } else if (k == "$timestamp" && n == 1) {
            const Value* t = a.find("t");
            const Value* i = a.find("i");
            if (a.type != Value::Doc || !t || !i || !t->isNumber() || !i->isNumber()) return badWrapper();
            v = Value();
            v.type = Value::Timestamp;
            v.i = static_cast<int64_t>((static_cast<uint64_t>(t->number()) << 32) | (static_cast<uint64_t>(i->number()) & 0xffffffffULL));
        } else if ((k == "$minKey" || k == "$maxKey") && n == 1) {
            v = Value();
            v.type = k == "$minKey" ? Value::MinKey : Value::MaxKey;
        } else if (k == "$undefined" && n == 1) {
            v = Value();
            v.type = Value::Undefined;
        } else if (k == "$symbol" && n == 1) {
            if (a.type != Value::String) return badWrapper();
            v = Value();
            v.type = Value::Symbol;
            v.s = a.s;
        } else if (k == "$code" && (n == 1 || (n == 2 && members[1].first == "$scope"))) {
            if (a.type != Value::String) return badWrapper();
            Value code;
            code.type = n == 1 ? Value::Code : Value::CodeScope;
            code.s = a.s;
            if (n == 2) {
                if (members[1].second.type != Value::Doc) return badWrapper();
                code.kids = members[1].second.kids;
            }
            v = code;
        } else if (k == "$dbPointer" && n == 1) {
            const Value* ref = a.find("$ref");
            const Value* id = a.find("$id");
            if (a.type != Value::Doc || !ref || ref->type != Value::String || !id || id->type != Value::ObjectId) {
                return badWrapper();
            }
            v = Value();
            v.type = Value::DbPointer;
            v.s = ref->s;
            v.s2 = id->s;
        }
        return true;
    }
};

}  // namespace

std::string toJson(const Value& v, bool pretty) {
    std::string out;
    writeValue(v, pretty, 0, out);
    return out;
}

bool fromJson(const std::string& text, Value& out, std::string& error) {
    JsonParser p(text);
    return p.parse(out, error);
}

}  // namespace mongo

// ===================================================================================
// Connection
// ===================================================================================

namespace mongo {
namespace {

constexpr uint32_t kOpMsg = 2013;
constexpr size_t kMaxMessage = 64u * 1024u * 1024u;

std::string randomNonce() {
    std::random_device rd;
    std::mt19937_64 mix(static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()) ^
                        (static_cast<uint64_t>(rd()) << 32) ^ rd());
    std::string raw;
    for (int i = 0; i < 24; ++i) {
        raw += static_cast<char>((rd() ^ mix()) & 0xff);
    }
    return base64Encode(raw);
}

std::string saslName(const std::string& user) {
    std::string out;
    for (const char c : user) {
        if (c == '=') out += "=3D";
        else if (c == ',') out += "=2C";
        else out += c;
    }
    return out;
}

bool readExact(Socket& socket, char* buffer, size_t size, std::string& error) {
    size_t got = 0;
    while (got < size) {
        const long n = socket.receive(buffer + got, size - got, 60000);
        if (n == 0) {
            error = "The server closed the connection.";
            socket.close();
            return false;
        }
        if (n < 0) {
            error = "The server did not answer in time.";
            socket.close();
            return false;
        }
        got += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

bool Client::exchange(const std::string& db, Value command, Value& reply, std::string& error) {
    if (!socket_.isOpen()) {
        error = "Not connected.";
        return false;
    }
    command.add("$db", Value::text(db));
    const std::string body = encode(command);
    std::string msg;
    put32(msg, static_cast<uint32_t>(16 + 4 + 1 + body.size()));
    put32(msg, static_cast<uint32_t>(nextId_++));
    put32(msg, 0);
    put32(msg, kOpMsg);
    put32(msg, 0);
    msg += '\0';
    msg += body;
    if (!socket_.sendAll(msg.data(), msg.size())) {
        error = "Sending to the server failed.";
        socket_.close();
        return false;
    }
    char header[16];
    if (!readExact(socket_, header, sizeof header, error)) {
        return false;
    }
    auto at = [&](size_t off) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(static_cast<unsigned char>(header[off + static_cast<size_t>(i)])) << (8 * i);
        }
        return v;
    };
    const uint32_t length = at(0);
    if (length < 16 + 4 + 5 || length > kMaxMessage || at(12) != kOpMsg) {
        error = "The server sent a reply this program does not understand.";
        socket_.close();
        return false;
    }
    std::string rest(length - 16, '\0');
    if (!readExact(socket_, &rest[0], rest.size(), error)) {
        return false;
    }
    Reader r(rest);
    uint32_t flags = 0;
    r.u32(flags);
    const size_t limit = rest.size() - ((flags & 1u) ? 4 : 0);
    bool found = false;
    while (r.pos() < limit) {
        unsigned char kind = 0;
        r.u8(kind);
        if (kind == 0) {
            if (!decodeBody(r, reply, false, 0, error)) {
                return false;
            }
            found = true;
        } else if (kind == 1) {
            uint32_t size = 0;
            const size_t start = r.pos();
            if (!r.u32(size) || size < 4 || size > limit - start) {
                error = "Damaged reply.";
                return false;
            }
            std::string skipped;
            r.bytes(size - 4, skipped);
        } else {
            error = "Damaged reply.";
            return false;
        }
    }
    if (!found) {
        error = "The reply had no document.";
        return false;
    }
    return true;
}

bool Client::run(const std::string& db, Value command, Value& reply, std::string& error) {
    if (!exchange(db, std::move(command), reply, error)) {
        return false;
    }
    const Value* ok = reply.find("ok");
    if (ok && ok->isNumber() && ok->number() == 1.0) {
        return true;
    }
    const Value* msg = reply.find("errmsg");
    const Value* code = reply.find("codeName");
    error = msg && msg->type == Value::String ? msg->s : std::string("The command failed.");
    if (code && code->type == Value::String) {
        error += " (" + code->s + ")";
    }
    return false;
}

bool Client::login(const NativeTarget& target, const std::string& authDb, std::string& error) {
    const std::string nonce = randomNonce();
    const std::string bare = "n=" + saslName(target.user) + ",r=" + nonce;
    Value start = Value::document();
    start.add("saslStart", Value::int32(1));
    start.add("mechanism", Value::text("SCRAM-SHA-256"));
    start.add("payload", Value::binary(0, "n,," + bare));
    start.add("autoAuthorize", Value::int32(1));
    Value options = Value::document();
    options.add("skipEmptyExchange", Value::boolean(true));
    start.add("options", options);
    Value reply;
    if (!run(authDb, start, reply, error)) {
        if (error.find("Authentication failed") != std::string::npos || error.find("AuthenticationFailed") != std::string::npos) {
            error = "Authentication failed: check the user name, password and authentication database.";
        }
        return false;
    }
    const Value* payload = reply.find("payload");
    const Value* id = reply.find("conversationId");
    if (!payload || payload->type != Value::Binary || !id || !id->isNumber()) {
        error = "The server's login reply is incomplete.";
        return false;
    }
    ScramProof proof;
    if (!scramProof(target.password, bare, payload->s, nonce, proof, error)) {
        return false;
    }
    Value next = Value::document();
    next.add("saslContinue", Value::int32(1));
    next.add("conversationId", Value::int32(static_cast<int32_t>(id->number())));
    next.add("payload", Value::binary(0, proof.finalMessage));
    if (!run(authDb, next, reply, error)) {
        error = "Authentication failed: check the user name, password and authentication database.";
        return false;
    }
    const Value* final = reply.find("payload");
    if (!final || final->type != Value::Binary || final->s != "v=" + proof.serverSignature) {
        error = "The server did not prove that it knows the password. The connection was dropped.";
        socket_.close();
        return false;
    }
    for (int round = 0; round < 3; ++round) {
        const Value* done = reply.find("done");
        if (done && done->type == Value::Bool && done->b) {
            return true;
        }
        Value last = Value::document();
        last.add("saslContinue", Value::int32(1));
        last.add("conversationId", Value::int32(static_cast<int32_t>(id->number())));
        last.add("payload", Value::binary(0, ""));
        if (!run(authDb, last, reply, error)) {
            return false;
        }
    }
    error = "The login did not finish.";
    return false;
}

bool Client::connect(const NativeTarget& target, const std::string& authDb, std::string& error) {
    socket_.close();
    const std::string port = target.port.empty() ? "27017" : target.port;
    if (!socket_.connect(target.host, port, 8000, error)) {
        return false;
    }
    const std::string auth = authDb.empty() ? "admin" : authDb;
    Value hello = Value::document();
    hello.add("isMaster", Value::int32(1));
    if (!target.user.empty()) {
        hello.add("saslSupportedMechs", Value::text(auth + "." + target.user));
    }
    Value client = Value::document();
    Value app = Value::document();
    app.add("name", Value::text("dbman"));
    client.add("application", app);
    hello.add("client", client);
    Value reply;
    if (!run("admin", hello, reply, error)) {
        socket_.close();
        return false;
    }
    const Value* wire = reply.find("maxWireVersion");
    if (!wire || !wire->isNumber() || wire->number() < 6) {
        error = "This server is too old: MongoDB 3.6 or newer is required.";
        socket_.close();
        return false;
    }
    if (!target.user.empty()) {
        const Value* mechs = reply.find("saslSupportedMechs");
        if (mechs && mechs->type == Value::Array) {
            bool has = false;
            for (const auto& m : mechs->kids) {
                has = has || (m.second.type == Value::String && m.second.s == "SCRAM-SHA-256");
            }
            if (!has) {
                error = "This user cannot log in with SCRAM-SHA-256, the only method supported here "
                        "(it probably uses SCRAM-SHA-1, X.509 or LDAP).";
                socket_.close();
                return false;
            }
        }
        if (!login(target, auth, error)) {
            socket_.close();
            return false;
        }
    }
    Value build = Value::document();
    build.add("buildInfo", Value::int32(1));
    std::string ignored;
    if (run("admin", build, reply, ignored)) {
        const Value* v = reply.find("version");
        if (v && v->type == Value::String) {
            version_ = v->s;
        }
    }
    label_ = "MongoDB " + (version_.empty() ? std::string("server") : version_) + " · " + target.host + ":" + port;
    return true;
}

// ===================================================================================
// Self test
// ===================================================================================

bool selfTest(std::string& report) {
    int failures = 0;
    auto check = [&](bool ok, const std::string& what) {
        if (!ok) {
            ++failures;
            report += "FAILED: " + what + "\n";
        }
    };
    auto hex = [](const std::string& s) { return toHex(s); };

    check(hex(sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc");
    check(hex(sha256(std::string(1000, 'a'))) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3",
          "SHA-256 of 1000 a");
    check(hex(hmacSha256("Jefe", "what do ya want for nothing?")) ==
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
          "HMAC-SHA-256 (RFC 4231)");
    check(hex(pbkdf2Sha256("password", "salt", 1)) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b",
          "PBKDF2 1 iteration");
    check(hex(pbkdf2Sha256("password", "salt", 4096)) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a",
          "PBKDF2 4096 iterations");
    std::string decoded;
    check(base64Encode("Man") == "TWFu" && base64Encode("Ma") == "TWE=" && base64Encode("M") == "TQ==", "Base64 encode");
    check(base64Decode("TWE=", decoded) && decoded == "Ma" && !base64Decode("T*E=", decoded), "Base64 decode");

    // RFC 7677 section 3.
    {
        ScramProof p;
        std::string err;
        const std::string nonce = "rOprNGfwEbeRWgbNEkqO";
        const bool ok = scramProof("pencil", "n=user,r=" + nonce,
                                   "r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096",
                                   nonce, p, err);
        check(ok, "SCRAM proof computed");
        check(p.finalMessage == "c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                                "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=",
              "SCRAM client proof (RFC 7677)");
        check(p.serverSignature == "6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=", "SCRAM server signature (RFC 7677)");
        check(!scramProof("pencil", "n=user,r=other", "r=rOprNGfwEbeRWgbNEkqO,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096",
                          "other", p, err),
              "SCRAM rejects a server nonce that does not extend ours");
    }

    // The BSON spec's own example.
    {
        Value v;
        std::string err;
        check(fromJson("{\"hello\": \"world\"}", v, err), "parse hello world");
        check(hex(encode(v)) == "160000000268656c6c6f0006000000776f726c640000", "BSON bytes of {hello: world}");
    }

    // Every type survives JSON -> BSON -> JSON.
    {
        const std::string text =
            R"J({"_id":{"$oid":"507f1f77bcf86cd799439011"},"n":5,"neg":-7,"big":{"$numberLong":"9007199254740993"},)J"
            R"J("pi":3.14,"whole":2.0,"ok":true,"none":null,"when":{"$date":"2024-03-01T12:30:45.123Z"},)J"
            R"J("tags":["a","b"],"nested":{"x":{"y":[1,2,{"z":null}]}},"bin":{"$binary":{"base64":"AQID","subType":"00"}},)J"
            R"J("re":{"$regularExpression":{"pattern":"^a","options":"i"}},"ts":{"$timestamp":{"t":10,"i":2}},)J"
            R"J("min":{"$minKey":1},"max":{"$maxKey":1},"code":{"$code":"x"},"scoped":{"$code":"x+y","$scope":{"y":1}},)J"
            R"J("sym":{"$symbol":"s"},"undef":{"$undefined":true},"text":"line\nbreak \"q\" \\ é \u0001",)J"
            R"J("dec":{"$numberDecimal128Raw":"000102030405060708090a0b0c0d0e0f"},"early":{"$date":{"$numberLong":"-1000"}},)J"
            R"J("nan":{"$numberDouble":"NaN"},"inf":{"$numberDouble":"-Infinity"},"empty":{},"list":[]})J";
        Value v;
        std::string err;
        check(fromJson(text, v, err), "parse the all-types document: " + err);
        const std::string bytes = encode(v);
        Value back;
        check(decode(bytes, back, err), "decode the all-types document: " + err);
        check(toJson(back, false) == text, "all types survive a round trip\n  want " + text + "\n  got  " + toJson(back, false));
        Value again;
        check(fromJson(toJson(back, true), again, err) && toJson(again, false) == text, "pretty output parses back: " + err);
        check(encode(back) == bytes, "re-encoding gives the same bytes");
    }

    // Relaxed input.
    {
        Value v;
        std::string err;
        check(fromJson("{ name: 'x' }", v, err) == false, "single quotes are not JSON");
        check(fromJson("{ name: \"x\", age: {$gt: 5}, list: [1, 2,], }", v, err) &&
                  toJson(v, false) == "{\"name\":\"x\",\"age\":{\"$gt\":5},\"list\":[1,2]}",
              "bare keys and trailing commas: " + err);
        check(fromJson("{\"a\": \"\\ud83d\\ude00\"}", v, err) && v.kids[0].second.s == "\xF0\x9F\x98\x80", "surrogate pairs");
        check(fromJson("{\"a\": 1} x", v, err) == false && err.find("line 1") != std::string::npos, "trailing text is reported");
        check(fromJson("{\"a\": ", v, err) == false, "an unfinished document is refused");
        check(fromJson("{\"$date\": \"yesterday\"}", v, err) == false, "a bad date is refused");
        check(fromJson("{\"d\": {\"$date\": \"2020-01-01T00:00:00+02:00\"}}", v, err) &&
                  toJson(v, false) == "{\"d\":{\"$date\":\"2019-12-31T22:00:00.000Z\"}}",
              "dates with an offset: " + err);
    }

    // Damaged BSON must be refused, never read past the end.
    {
        Value v;
        std::string err;
        fromJson("{\"a\":\"hello\",\"b\":[1,2,3],\"c\":{\"d\":1}}", v, err);
        const std::string good = encode(v);
        Value out;
        check(decode(good, out, err), "intact BSON decodes");
        bool allRefused = true;
        for (size_t cut = 0; cut < good.size(); ++cut) {
            allRefused = allRefused && !decode(good.substr(0, cut), out, err);
        }
        check(allRefused, "every truncation is refused");
        std::string bad = good;
        for (size_t i = 4; i < bad.size(); ++i) {
            const char keep = bad[i];
            bad[i] = static_cast<char>(0xff);
            decode(bad, out, err);  // must not crash; the result does not matter
            bad[i] = keep;
        }
        std::string deep;
        for (int i = 0; i < 300; ++i) {
            deep += "[";
        }
        check(!fromJson(deep, out, err), "absurd nesting is refused");
    }

    report += failures == 0 ? "mongo self-test ok\n" : "";
    return failures == 0;
}

}  // namespace mongo
