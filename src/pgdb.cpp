// PostgreSQL through libpq, loaded when first needed.
#include "dynlib.h"
#include "serverdb.h"

#include <chrono>
#include <cstdlib>
#include <cstring>

namespace {

struct PgApi {
    void* lib = nullptr;
    void* (*connect)(const char*) = nullptr;
    int (*status)(const void*) = nullptr;
    const char* (*errorMessage)(const void*) = nullptr;
    void (*finish)(void*) = nullptr;
    int (*sendQueryParams)(void*, const char*, int, const unsigned*, const char* const*, const int*, const int*, int) = nullptr;
    int (*setSingleRowMode)(void*) = nullptr;
    void* (*getResult)(void*) = nullptr;
    int (*resultStatus)(const void*) = nullptr;
    const char* (*resultErrorMessage)(const void*) = nullptr;
    int (*nfields)(const void*) = nullptr;
    int (*ntuples)(const void*) = nullptr;
    const char* (*fname)(const void*, int) = nullptr;
    unsigned (*ftype)(const void*, int) = nullptr;
    const char* (*getvalue)(const void*, int, int) = nullptr;
    int (*getisnull)(const void*, int, int) = nullptr;
    int (*getlength)(const void*, int, int) = nullptr;
    void (*clear)(void*) = nullptr;
    const char* (*cmdTuples)(void*) = nullptr;
    int (*setClientEncoding)(void*, const char*) = nullptr;
    int (*serverVersion)(const void*) = nullptr;
    void* (*getCancel)(void*) = nullptr;
    int (*cancel)(void*, char*, int) = nullptr;
    void (*freeCancel)(void*) = nullptr;
    std::string error;
};

template <class F>
bool bind(void* lib, F& fn, const char* name) {
    fn = reinterpret_cast<F>(dynSym(lib, name));
    return fn != nullptr;
}

PgApi& api() {
    static PgApi a = [] {
        PgApi p;
        p.lib = dynOpen({"libpq.dll", "libpq.so.5", "libpq.so", "libpq.5.dylib", "libpq.dylib"}, "DBMAN_LIBPQ");
        if (!p.lib) {
            p.error = "The PostgreSQL client library (libpq) was not found.\n"
                      "Windows: put libpq.dll (with its libssl/libcrypto/libintl/libiconv) next to dbman.exe or on PATH.\n"
                      "Linux: install it (libpq5 on Ubuntu and Debian, libpq on AlmaLinux and Fedora). Or set DBMAN_LIBPQ to its full path.";
            return p;
        }
        const bool ok = bind(p.lib, p.connect, "PQconnectdb") && bind(p.lib, p.status, "PQstatus") &&
                        bind(p.lib, p.errorMessage, "PQerrorMessage") && bind(p.lib, p.finish, "PQfinish") &&
                        bind(p.lib, p.sendQueryParams, "PQsendQueryParams") &&
                        bind(p.lib, p.setSingleRowMode, "PQsetSingleRowMode") && bind(p.lib, p.getResult, "PQgetResult") &&
                        bind(p.lib, p.resultStatus, "PQresultStatus") &&
                        bind(p.lib, p.resultErrorMessage, "PQresultErrorMessage") && bind(p.lib, p.nfields, "PQnfields") &&
                        bind(p.lib, p.ntuples, "PQntuples") && bind(p.lib, p.fname, "PQfname") &&
                        bind(p.lib, p.ftype, "PQftype") && bind(p.lib, p.getvalue, "PQgetvalue") &&
                        bind(p.lib, p.getisnull, "PQgetisnull") && bind(p.lib, p.getlength, "PQgetlength") &&
                        bind(p.lib, p.clear, "PQclear") && bind(p.lib, p.cmdTuples, "PQcmdTuples") &&
                        bind(p.lib, p.setClientEncoding, "PQsetClientEncoding") &&
                        bind(p.lib, p.serverVersion, "PQserverVersion") && bind(p.lib, p.getCancel, "PQgetCancel") &&
                        bind(p.lib, p.cancel, "PQcancel") && bind(p.lib, p.freeCancel, "PQfreeCancel");
        if (!ok) {
            p.error = "The libpq that was found is missing functions dbman needs.";
        }
        return p;
    }();
    return a;
}

std::string conninfoValue(const std::string& v) {
    std::string out = "'";
    for (const char c : v) {
        if (c == '\'' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "'";
}

std::string firstLine(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
        s.pop_back();
    }
    if (s.rfind("ERROR:", 0) == 0 || s.rfind("FATAL:", 0) == 0) {
        s.erase(0, s.find(':') + 1);
        s.erase(0, s.find_first_not_of(' '));
    }
    return s;
}

std::string hexDecode(const char* p, size_t n) {
    std::string out;
    auto nib = [](char c) { return c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0'; };
    for (size_t i = 2; i + 1 < n; i += 2) {
        out += static_cast<char>((nib(p[i]) << 4) | nib(p[i + 1]));
    }
    return out;
}

constexpr int kCommandOk = 1;
constexpr int kTuplesOk = 2;
constexpr int kSingleTuple = 9;

Value::Type typeOf(unsigned oid) {
    switch (oid) {
    case 20: case 21: case 23: case 26: case 28:
        return Value::Type::Integer;
    case 700: case 701: case 790: case 1700:
        return Value::Type::Real;
    case 17:
        return Value::Type::Blob;
    default:
        return Value::Type::Text;
    }
}

class PgDatabase : public ServerDb {
public:
    PgDatabase() : ServerDb(Kind::Postgres) {}
    ~PgDatabase() override {
        if (conn_) {
            api().finish(conn_);
        }
    }

    bool open(const NativeTarget& t, std::string& error) {
        target_ = t;
        PgApi& a = api();
        if (!a.error.empty()) {
            error = a.error;
            return false;
        }
        std::string info = "host=" + conninfoValue(t.host) + " connect_timeout=15 client_encoding=UTF8";
        if (!t.port.empty()) {
            info += " port=" + conninfoValue(t.port);
        }
        if (!t.database.empty()) {
            info += " dbname=" + conninfoValue(t.database);
        }
        if (!t.user.empty()) {
            info += " user=" + conninfoValue(t.user);
        }
        if (!t.password.empty()) {
            info += " password=" + conninfoValue(t.password);
        }
        conn_ = a.connect(info.c_str());
        if (!conn_ || a.status(conn_) != 0) {
            error = conn_ ? firstLine(a.errorMessage(conn_)) : "Cannot create a connection";
            if (conn_) {
                a.finish(conn_);
                conn_ = nullptr;
            }
            return false;
        }
        a.setClientEncoding(conn_, "UTF8");
        const int v = a.serverVersion(conn_);
        std::string version = std::to_string(v / 10000) + "." + std::to_string(v >= 100000 ? v % 10000 : (v / 100) % 100);
        const QueryResult schema = run("SELECT current_schema(), current_database()", {}, 0, 0);
        const std::string db = schema.ok && !schema.rows.empty() ? schema.rows[0][1].data : t.database;
        identify("PostgreSQL", version, t.host, db,
                 schema.ok && !schema.rows.empty() && schema.rows[0][0].type != Value::Type::Null ? schema.rows[0][0].data
                                                                                                   : "public");
        return true;
    }

protected:
    bool connected() const override { return conn_ != nullptr; }

    QueryResult run(const std::string& sql, const std::vector<Value>& binds, int budgetMs, size_t skip) const override {
        QueryResult r;
        PgApi& a = api();
        if (!conn_) {
            r.error = "Not connected";
            return r;
        }
        const std::string numbered = rewritePlaceholders(sql, [](size_t i) { return "$" + std::to_string(i + 1); });
        std::vector<std::string> store(binds.size());
        std::vector<const char*> values(binds.size(), nullptr);
        for (size_t i = 0; i < binds.size(); ++i) {
            if (binds[i].type == Value::Type::Null) {
                continue;
            }
            if (binds[i].type == Value::Type::Blob) {
                static const char* digits = "0123456789abcdef";
                store[i] = "\\x";
                for (const unsigned char c : binds[i].data) {
                    store[i] += digits[c >> 4];
                    store[i] += digits[c & 15];
                }
            } else {
                store[i] = binds[i].data;
            }
            values[i] = store[i].c_str();
        }
        if (!a.sendQueryParams(conn_, numbered.c_str(), static_cast<int>(binds.size()), nullptr,
                               binds.empty() ? nullptr : values.data(), nullptr, nullptr, 0)) {
            r.error = firstLine(a.errorMessage(conn_));
            return r;
        }
        a.setSingleRowMode(conn_);

        const auto started = std::chrono::steady_clock::now();
        bool stopped = false;
        bool described = false;
        std::vector<Value::Type> types;
        std::string failure;
        while (void* res = a.getResult(conn_)) {
            const int status = a.resultStatus(res);
            if (status == kSingleTuple || status == kTuplesOk) {
                if (!described) {
                    described = true;
                    const int n = a.nfields(res);
                    for (int c = 0; c < n; ++c) {
                        r.columns.push_back(a.fname(res, c));
                        types.push_back(typeOf(a.ftype(res, c)));
                    }
                }
                for (int row = 0; status == kSingleTuple && row < a.ntuples(res) && !stopped; ++row) {
                    if (skip > 0) {
                        --skip;
                        continue;
                    }
                    if (r.rows.size() >= kMaxRows ||
                        (budgetMs > 0 && std::chrono::steady_clock::now() - started > std::chrono::milliseconds(budgetMs))) {
                        r.truncated = true;
                        stopped = true;
                        if (void* cancel = a.getCancel(conn_)) {
                            char buf[256];
                            a.cancel(cancel, buf, sizeof buf);
                            a.freeCancel(cancel);
                        }
                        break;
                    }
                    std::vector<Value> out;
                    for (int c = 0; c < static_cast<int>(types.size()); ++c) {
                        if (a.getisnull(res, row, c)) {
                            out.push_back(Value::null());
                            continue;
                        }
                        Value v;
                        v.type = types[static_cast<size_t>(c)];
                        const char* p = a.getvalue(res, row, c);
                        const size_t len = static_cast<size_t>(a.getlength(res, row, c));
                        v.data = v.type == Value::Type::Blob && len >= 2 && p[0] == '\\' ? hexDecode(p, len) : std::string(p, len);
                        out.push_back(std::move(v));
                    }
                    r.rows.push_back(std::move(out));
                }
                if (status == kTuplesOk) {
                    r.changes = std::strtoll(a.cmdTuples(res), nullptr, 10);
                }
            } else if (status == kCommandOk) {
                r.changes = std::strtoll(a.cmdTuples(res), nullptr, 10);
            } else if (!stopped && failure.empty()) {
                failure = firstLine(a.resultErrorMessage(res));
            }
            a.clear(res);
        }
        if (!failure.empty()) {
            r.rows.clear();
            r.error = failure;
            return r;
        }
        r.ok = true;
        return r;
    }

private:
    void* conn_ = nullptr;
};

}  // namespace

std::unique_ptr<Db> openPostgres(const NativeTarget& target, std::string& error) {
    auto db = std::make_unique<PgDatabase>();
    if (!db->open(target, error)) {
        return nullptr;
    }
    return db;
}
