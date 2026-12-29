// MySQL and MariaDB through libmariadb or libmysqlclient, loaded when first needed.
#include "dynlib.h"
#include "serverdb.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {

// The start of MYSQL_FIELD, identical in MySQL and MariaDB client libraries.
struct MyField {
    char* name;
    char* orgName;
    char* table;
    char* orgTable;
    char* db;
    char* catalog;
    char* def;
    unsigned long length;
    unsigned long maxLength;
    unsigned int nameLength, orgNameLength, tableLength, orgTableLength, dbLength, catalogLength, defLength;
    unsigned int flags, decimals, charsetnr;
    int type;
};

struct MyApi {
    void* lib = nullptr;
    void* (*init)(void*) = nullptr;
    void* (*realConnect)(void*, const char*, const char*, const char*, const char*, unsigned, const char*, unsigned long) = nullptr;
    void (*close)(void*) = nullptr;
    int (*options)(void*, int, const void*) = nullptr;
    int (*setCharset)(void*, const char*) = nullptr;
    int (*realQuery)(void*, const char*, unsigned long) = nullptr;
    void* (*useResult)(void*) = nullptr;
    unsigned (*fieldCount)(void*) = nullptr;
    unsigned (*numFields)(void*) = nullptr;
    MyField* (*fetchField)(void*) = nullptr;
    char** (*fetchRow)(void*) = nullptr;
    unsigned long* (*fetchLengths)(void*) = nullptr;
    void (*freeResult)(void*) = nullptr;
    const char* (*error)(void*) = nullptr;
    unsigned (*errNo)(void*) = nullptr;
    unsigned long long (*affectedRows)(void*) = nullptr;
    unsigned long (*escape)(void*, char*, const char*, unsigned long) = nullptr;
    const char* (*serverInfo)(void*) = nullptr;
    std::string failure;
};

template <class F>
bool bind(void* lib, F& fn, const char* name) {
    fn = reinterpret_cast<F>(dynSym(lib, name));
    return fn != nullptr;
}

MyApi& api() {
    static MyApi a = [] {
        MyApi p;
        p.lib = dynOpen({"libmariadb.dll", "libmysql.dll", "libmariadb.so.3", "libmysqlclient.so.24",
                         "libmysqlclient.so.23", "libmysqlclient.so.22", "libmysqlclient.so.21",
                         "libmysqlclient.so.20", "libmysqlclient.so", "libmariadb.so", "libmysqlclient.dylib"},
                        "DBMAN_LIBMYSQL");
        if (!p.lib) {
            p.failure = "The MySQL/MariaDB client library was not found.\n"
                        "Windows: put libmariadb.dll (or libmysql.dll) next to dbman.exe or on PATH.\n"
                        "Linux: install it (libmariadb3 on Ubuntu and Debian, mariadb-connector-c on AlmaLinux and Fedora). Or set DBMAN_LIBMYSQL to its full path.";
            return p;
        }
        const bool ok = bind(p.lib, p.init, "mysql_init") && bind(p.lib, p.realConnect, "mysql_real_connect") &&
                        bind(p.lib, p.close, "mysql_close") && bind(p.lib, p.options, "mysql_options") &&
                        bind(p.lib, p.setCharset, "mysql_set_character_set") &&
                        bind(p.lib, p.realQuery, "mysql_real_query") && bind(p.lib, p.useResult, "mysql_use_result") &&
                        bind(p.lib, p.fieldCount, "mysql_field_count") && bind(p.lib, p.numFields, "mysql_num_fields") &&
                        bind(p.lib, p.fetchField, "mysql_fetch_field") && bind(p.lib, p.fetchRow, "mysql_fetch_row") &&
                        bind(p.lib, p.fetchLengths, "mysql_fetch_lengths") &&
                        bind(p.lib, p.freeResult, "mysql_free_result") && bind(p.lib, p.error, "mysql_error") &&
                        bind(p.lib, p.errNo, "mysql_errno") && bind(p.lib, p.affectedRows, "mysql_affected_rows") &&
                        bind(p.lib, p.escape, "mysql_real_escape_string") &&
                        bind(p.lib, p.serverInfo, "mysql_get_server_info");
        if (!ok) {
            p.failure = "The MySQL client library that was found is missing functions dbman needs.";
        }
        return p;
    }();
    return a;
}

Value::Type typeOf(const MyField& f) {
    switch (f.type) {
    case 1: case 2: case 3: case 8: case 9: case 13:
        return Value::Type::Integer;
    case 0: case 4: case 5: case 246:
        return Value::Type::Real;
    case 249: case 250: case 251: case 252: case 253: case 254:
        return f.charsetnr == 63 ? Value::Type::Blob : Value::Type::Text;  // 63 = binary
    default:
        return Value::Type::Text;
    }
}

bool wholeNumber(const std::string& s, bool integer) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    if (integer) {
        std::strtoll(s.c_str(), &end, 10);
    } else {
        std::strtod(s.c_str(), &end);
    }
    return end && *end == '\0';
}

class MyDatabase : public ServerDb {
public:
    MyDatabase() : ServerDb(Kind::MySql) {}
    ~MyDatabase() override {
        if (conn_) {
            api().close(conn_);
        }
    }

    bool open(const NativeTarget& t, std::string& error) {
        target_ = t;
        MyApi& a = api();
        if (!a.failure.empty()) {
            error = a.failure;
            return false;
        }
        conn_ = a.init(nullptr);
        if (!conn_) {
            error = "Cannot create a connection";
            return false;
        }
        const unsigned timeout = 15;
        a.options(conn_, 0, &timeout);  // MYSQL_OPT_CONNECT_TIMEOUT
        const unsigned port = t.port.empty() ? 0 : static_cast<unsigned>(std::strtoul(t.port.c_str(), nullptr, 10));
        if (!a.realConnect(conn_, t.host.c_str(), t.user.empty() ? nullptr : t.user.c_str(),
                           t.password.empty() ? nullptr : t.password.c_str(), t.database.empty() ? nullptr : t.database.c_str(),
                           port, nullptr, 0)) {
            error = a.error(conn_);
            a.close(conn_);
            conn_ = nullptr;
            return false;
        }
        a.setCharset(conn_, "utf8mb4");
        std::string server = a.serverInfo(conn_);
        const bool maria = server.find("MariaDB") != std::string::npos;
        // MariaDB servers may report "5.5.5-10.11.5-MariaDB".
        if (server.rfind("5.5.5-", 0) == 0) {
            server.erase(0, 6);
        }
        const QueryResult db = run("SELECT DATABASE()", {}, 0, 0);
        const std::string current = db.ok && !db.rows.empty() && db.rows[0][0].type != Value::Type::Null ? db.rows[0][0].data : "";
        identify(maria ? "MariaDB" : "MySQL", server.substr(0, server.find_first_of("-+ ")), t.host, current, current);
        return true;
    }

protected:
    bool connected() const override { return conn_ != nullptr; }

    std::string literal(const Value& v) const {
        switch (v.type) {
        case Value::Type::Null:
            return "NULL";
        case Value::Type::Integer:
            if (wholeNumber(v.data, true)) {
                return std::to_string(std::strtoll(v.data.c_str(), nullptr, 10));
            }
            break;
        case Value::Type::Real:
            if (wholeNumber(v.data, false)) {
                char buf[40];
                std::snprintf(buf, sizeof buf, "%.17g", std::strtod(v.data.c_str(), nullptr));
                return buf;
            }
            break;
        case Value::Type::Blob: {
            static const char* digits = "0123456789abcdef";
            std::string out = "X'";
            for (const unsigned char c : v.data) {
                out += digits[c >> 4];
                out += digits[c & 15];
            }
            return out + "'";
        }
        case Value::Type::Text:
            break;
        }
        std::string buf(v.data.size() * 2 + 1, '\0');
        const unsigned long n = api().escape(conn_, buf.data(), v.data.data(), static_cast<unsigned long>(v.data.size()));
        buf.resize(n);
        return "'" + buf + "'";
    }

    QueryResult run(const std::string& sql, const std::vector<Value>& binds, int budgetMs, size_t skip) const override {
        QueryResult r;
        MyApi& a = api();
        if (!conn_) {
            r.error = "Not connected";
            return r;
        }
        const std::string text = binds.empty() ? sql : rewritePlaceholders(sql, [&](size_t i) {
            return i < binds.size() ? literal(binds[i]) : std::string("NULL");
        }, true);
        if (a.realQuery(conn_, text.c_str(), static_cast<unsigned long>(text.size())) != 0) {
            r.error = a.error(conn_);
            return r;
        }
        void* res = a.useResult(conn_);
        if (!res) {
            if (a.fieldCount(conn_) != 0) {
                r.error = a.error(conn_);
                return r;
            }
            r.changes = static_cast<std::int64_t>(a.affectedRows(conn_));
            r.ok = true;
            return r;
        }
        std::vector<Value::Type> types;
        const unsigned n = a.numFields(res);
        for (unsigned c = 0; c < n; ++c) {
            const MyField* f = a.fetchField(res);
            r.columns.push_back(f ? f->name : "");
            types.push_back(f ? typeOf(*f) : Value::Type::Text);
        }
        const auto started = std::chrono::steady_clock::now();
        while (char** row = a.fetchRow(res)) {
            if (skip > 0) {
                --skip;
                continue;
            }
            if (r.rows.size() >= kMaxRows ||
                (budgetMs > 0 && std::chrono::steady_clock::now() - started > std::chrono::milliseconds(budgetMs))) {
                r.truncated = true;
                break;
            }
            const unsigned long* lengths = a.fetchLengths(res);
            std::vector<Value> out;
            for (unsigned c = 0; c < n; ++c) {
                if (!row[c]) {
                    out.push_back(Value::null());
                    continue;
                }
                Value v;
                v.type = types[c];
                v.data.assign(row[c], lengths ? lengths[c] : std::char_traits<char>::length(row[c]));
                out.push_back(std::move(v));
            }
            r.rows.push_back(std::move(out));
        }
        const bool broken = !r.truncated && a.errNo(conn_) != 0;
        if (broken) {
            r.error = a.error(conn_);
            r.rows.clear();
        }
        a.freeResult(res);  // reads and drops whatever was not fetched
        r.ok = !broken;
        return r;
    }

private:
    void* conn_ = nullptr;
};

}  // namespace

std::unique_ptr<Db> openMySql(const NativeTarget& target, std::string& error) {
    auto db = std::make_unique<MyDatabase>();
    if (!db->open(target, error)) {
        return nullptr;
    }
    return db;
}
