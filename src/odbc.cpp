#include "odbc.h"

#ifdef _WIN32
#include <windows.h>
#endif
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>

#include "odbcapi.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>

static_assert(sizeof(SQLWCHAR) == 2, "ODBC wide characters must be UTF-16");

namespace {

using Cell = std::optional<std::string>;
using Row = std::vector<Cell>;

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

// ---- UTF-8 <-> UTF-16 -------------------------------------------------------

std::vector<SQLWCHAR> wide(const std::string& s) {
    std::vector<SQLWCHAR> out;
    out.reserve(s.size() + 1);
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if (c >= 0xC2 && c < 0xE0) {
            len = 2;
            cp = c & 0x1F;
        } else if (c >= 0xE0 && c < 0xF0) {
            len = 3;
            cp = c & 0x0F;
        } else if (c >= 0xF0 && c < 0xF5) {
            len = 4;
            cp = c & 0x07;
        }
        if (len > 1) {
            bool good = i + len <= s.size();
            for (size_t k = 1; good && k < len; ++k) {
                const unsigned char n = static_cast<unsigned char>(s[i + k]);
                good = (n & 0xC0) == 0x80;
                cp = (cp << 6) | (n & 0x3F);
            }
            if (!good || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) {
                cp = 0xFFFD;
                len = 1;
            }
        }
        i += len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<SQLWCHAR>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<SQLWCHAR>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<SQLWCHAR>(cp));
        }
    }
    out.push_back(0);
    return out;
}

std::string narrow(const SQLWCHAR* p, size_t n) {
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        std::uint32_t cp = p[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && p[i + 1] >= 0xDC00 && p[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (p[i + 1] - 0xDC00);
            ++i;
        } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;
        }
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
    return out;
}

// ---- diagnostics and handles ------------------------------------------------

std::string diagnostics(SQLSMALLINT type, SQLHANDLE handle) {
    std::string out;
    for (SQLSMALLINT i = 1; i <= 3; ++i) {
        SQLWCHAR state[8];
        SQLWCHAR text[1024];
        SQLINTEGER native = 0;
        SQLSMALLINT len = 0;
        if (!SQL_SUCCEEDED(SQLGetDiagRecW(type, handle, i, state, &native, text, 1024, &len))) {
            break;
        }
        std::string m = narrow(text, static_cast<size_t>(std::clamp<int>(len, 0, 1023)));
        // "[Vendor][Driver] message": only the message is of interest.
        while (!m.empty() && m[0] == '[') {
            const size_t close = m.find(']');
            if (close == std::string::npos) {
                break;
            }
            m.erase(0, close + 1);
        }
        while (!m.empty() && (m[0] == ' ' || m[0] == '\n')) {
            m.erase(0, 1);
        }
        while (!m.empty() && (m.back() == '\n' || m.back() == '\r' || m.back() == ' ')) {
            m.pop_back();
        }
        if (!m.empty() && out.find(m) == std::string::npos) {
            out += (out.empty() ? "" : "\n") + m;
        }
    }
    return out.empty() ? "Unknown ODBC error" : out;
}

struct Stmt {
    SQLHSTMT h = nullptr;
    explicit Stmt(void* dbc) { SQLAllocHandle(SQL_HANDLE_STMT, static_cast<SQLHDBC>(dbc), &h); }
    ~Stmt() {
        if (h) {
            SQLFreeHandle(SQL_HANDLE_STMT, h);
        }
    }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    std::string error() const { return diagnostics(SQL_HANDLE_STMT, h); }
};

// One column of the current row as text (or bytes), reading in chunks.
// Returns false for NULL.
bool getData(SQLHSTMT h, SQLUSMALLINT col, bool binary, std::string& out) {
    out.clear();
    if (binary) {
        unsigned char buf[8192];
        bool any = false;
        while (true) {
            SQLLEN ind = 0;
            const SQLRETURN rc = SQLGetData(h, col, SQL_C_BINARY, buf, sizeof buf, &ind);
            if (rc == SQL_NO_DATA) {
                return any;
            }
            if (!SQL_SUCCEEDED(rc) || ind == SQL_NULL_DATA) {
                return false;
            }
            any = true;
            const bool more = ind == SQL_NO_TOTAL || ind > static_cast<SQLLEN>(sizeof buf);
            const size_t n = more ? sizeof buf : static_cast<size_t>(ind);
            out.append(reinterpret_cast<char*>(buf), n);
            if (!more) {
                return true;
            }
        }
    }
    SQLWCHAR buf[4096];
    std::vector<SQLWCHAR> all;
    bool any = false;
    while (true) {
        SQLLEN ind = 0;
        const SQLRETURN rc = SQLGetData(h, col, SQL_C_WCHAR, buf, sizeof buf, &ind);
        if (rc == SQL_NO_DATA) {
            break;
        }
        if (!SQL_SUCCEEDED(rc) || ind == SQL_NULL_DATA) {
            return false;
        }
        any = true;
        const SQLLEN capacity = static_cast<SQLLEN>(sizeof buf) - static_cast<SQLLEN>(sizeof(SQLWCHAR));
        const bool more = ind == SQL_NO_TOTAL || ind > capacity;
        const size_t chars = more ? static_cast<size_t>(capacity) / sizeof(SQLWCHAR) : static_cast<size_t>(ind) / sizeof(SQLWCHAR);
        all.insert(all.end(), buf, buf + chars);
        if (!more) {
            break;
        }
    }
    if (!any) {
        return false;
    }
    out = narrow(all.data(), all.size());
    return true;
}

// All rows of a catalog result, columns 1..count, every value as text.
std::vector<Row> fetchRows(SQLHSTMT h, int count) {
    std::vector<Row> rows;
    while (SQL_SUCCEEDED(SQLFetch(h)) && rows.size() < 100000) {
        Row row;
        for (int c = 1; c <= count; ++c) {
            std::string text;
            if (getData(h, static_cast<SQLUSMALLINT>(c), false, text)) {
                row.emplace_back(std::move(text));
            } else {
                row.emplace_back(std::nullopt);
            }
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::string cellText(const Row& row, size_t i) {
    return i < row.size() && row[i] ? *row[i] : std::string();
}

long cellNumber(const Row& row, size_t i, long fallback = 0) {
    return i < row.size() && row[i] ? std::strtol(row[i]->c_str(), nullptr, 10) : fallback;
}

bool isSystemSchema(const std::string& schema) {
    static const std::set<std::string> names = {
        "information_schema", "pg_catalog", "pg_toast", "sys",      "guest",     "sysibm",   "syscat",
        "sysstat",            "sysibmadm",  "sysfun",   "sysproc",  "system",    "xdb",      "ctxsys",
        "mdsys",              "ordsys",     "outln",    "dbsnmp",   "appqossys", "audsys",   "lbacsys",
        "olapsys",            "wmsys",      "ordplugins", "ojvmsys", "orddata",   "dvsys",    "dvf",
        "gsmadmin_internal",  "si_informtn_schema"};
    const std::string s = lower(schema);
    return names.count(s) > 0 || s.rfind("pg_temp", 0) == 0 || s.rfind("pg_toast_temp", 0) == 0 || s.rfind("db_", 0) == 0;
}

std::string sqlLiteral(const std::string& s) {
    std::string out = "'";
    for (const char c : s) {
        out += c;
        if (c == '\'') {
            out += '\'';
        }
    }
    return out + "'";
}

bool integerLike(const std::string& type) {
    const std::string t = upper(type);
    return t.empty() || t == "INTEGER" || t == "INT" || t == "BIGINT" || t == "SMALLINT";
}

struct Param {
    std::vector<SQLWCHAR> text;
    std::string bytes;
    SQLBIGINT integer = 0;
    SQLINTEGER small = 0;
    double real = 0;
    SQLLEN indicator = 0;
    char dummy = 0;
};

bool bindParam(SQLHSTMT h, SQLUSMALLINT index, const Value& v, Param& p) {
    SQLRETURN rc = SQL_ERROR;
    switch (v.type) {
    case Value::Type::Null:
        p.indicator = SQL_NULL_DATA;
        rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 1, 0, &p.dummy, 1, &p.indicator);
        break;
    case Value::Type::Integer:
        p.integer = std::strtoll(v.data.c_str(), nullptr, 10);
        if (p.integer >= INT32_MIN && p.integer <= INT32_MAX) {
            // Not every driver accepts 64-bit parameters, and most columns are 32-bit.
            p.small = static_cast<SQLINTEGER>(p.integer);
            p.indicator = sizeof p.small;
            rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &p.small, 0, &p.indicator);
        } else {
            p.indicator = sizeof p.integer;
            rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0, &p.integer, 0, &p.indicator);
        }
        break;
    case Value::Type::Real:
        p.real = std::strtod(v.data.c_str(), nullptr);
        p.indicator = sizeof p.real;
        rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &p.real, 0, &p.indicator);
        break;
    case Value::Type::Text: {
        p.text = wide(v.data);
        const size_t chars = p.text.size() - 1;
        p.indicator = static_cast<SQLLEN>(chars * sizeof(SQLWCHAR));
        rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_WCHAR, chars > 4000 ? SQL_WLONGVARCHAR : SQL_WVARCHAR,
                              std::max<size_t>(chars, 1), 0, p.text.data(), static_cast<SQLLEN>(p.text.size() * sizeof(SQLWCHAR)),
                              &p.indicator);
        break;
    }
    case Value::Type::Blob:
        p.bytes = v.data;
        p.indicator = static_cast<SQLLEN>(p.bytes.size());
        rc = SQLBindParameter(h, index, SQL_PARAM_INPUT, SQL_C_BINARY,
                              p.bytes.size() > 8000 ? SQL_LONGVARBINARY : SQL_VARBINARY,
                              std::max<size_t>(p.bytes.size(), 1), 0, p.bytes.data(),
                              static_cast<SQLLEN>(p.bytes.size()), &p.indicator);
        break;
    }
    return SQL_SUCCEEDED(rc);
}

enum class Kind { Text, Integer, Real, Blob };

Kind kindOf(SQLSMALLINT type) {
    switch (type) {
    case SQL_INTEGER:
    case SQL_SMALLINT:
    case SQL_TINYINT:
    case SQL_BIGINT:
    case SQL_BIT:
        return Kind::Integer;
    case SQL_NUMERIC:
    case SQL_DECIMAL:
    case SQL_FLOAT:
    case SQL_REAL:
    case SQL_DOUBLE:
        return Kind::Real;
    case SQL_BINARY:
    case SQL_VARBINARY:
    case SQL_LONGVARBINARY:
        return Kind::Blob;
    default:
        return Kind::Text;
    }
}

std::string baseName(const std::string& path) {
    const size_t cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

}  // namespace

// ---- connection -------------------------------------------------------------

OdbcDatabase::~OdbcDatabase() {
    close();
}

void OdbcDatabase::close() {
    if (dbc_) {
        SQLDisconnect(static_cast<SQLHDBC>(dbc_));
        SQLFreeHandle(SQL_HANDLE_DBC, static_cast<SQLHDBC>(dbc_));
        dbc_ = nullptr;
    }
    if (env_) {
        SQLFreeHandle(SQL_HANDLE_ENV, static_cast<SQLHENV>(env_));
        env_ = nullptr;
    }
    tables_.clear();
    listed_ = false;
}

std::string OdbcDatabase::info(unsigned short what) const {
    SQLWCHAR buf[512];
    SQLSMALLINT len = 0;
    if (!dbc_ || !SQL_SUCCEEDED(SQLGetInfoW(static_cast<SQLHDBC>(dbc_), what, buf, sizeof buf, &len))) {
        return {};
    }
    return narrow(buf, std::min<size_t>(static_cast<size_t>(len) / sizeof(SQLWCHAR), 511));
}

bool OdbcDatabase::open(const std::string& connectionString, std::string& error) {
    close();
    SQLHENV env = nullptr;
    if (!odbcAvailable() || !SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
        error = "Cannot start ODBC. On Linux, install unixODBC, or set DBMAN_LIBODBC to the full path of libodbc.so.2.";
        return false;
    }
    SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(SQL_OV_ODBC3)), 0);
    SQLHDBC dbc = nullptr;
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc))) {
        error = diagnostics(SQL_HANDLE_ENV, env);
        SQLFreeHandle(SQL_HANDLE_ENV, env);
        return false;
    }
    SQLSetConnectAttr(dbc, SQL_LOGIN_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(15)), 0);
    const std::vector<SQLWCHAR> in = wide(connectionString);
    SQLWCHAR out[2048];
    SQLSMALLINT outLen = 0;
    const SQLRETURN rc = SQLDriverConnectW(dbc, nullptr, const_cast<SQLWCHAR*>(in.data()), SQL_NTS, out, 2048, &outLen,
                                           SQL_DRIVER_NOPROMPT);
    if (!SQL_SUCCEEDED(rc)) {
        error = diagnostics(SQL_HANDLE_DBC, dbc);
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        SQLFreeHandle(SQL_HANDLE_ENV, env);
        return false;
    }
    env_ = env;
    dbc_ = dbc;
    connection_ = connectionString;

    dbms_ = info(SQL_DBMS_NAME);
    version_ = info(SQL_DBMS_VER);
    version_ = version_.substr(0, version_.find_first_of(" ("));
    dbName_ = info(SQL_DATABASE_NAME);
    server_ = info(SQL_SERVER_NAME);
    const std::string q = info(SQL_IDENTIFIER_QUOTE_CHAR);
    quote_ = q.empty() || q == " " ? std::string() : q.substr(0, 1);
    const std::string esc = info(SQL_SEARCH_PATTERN_ESCAPE);
    escape_ = esc.empty() ? "\\" : esc.substr(0, 1);

    const std::string d = lower(dbms_);
    if (d.find("postgres") != std::string::npos) {
        dialect_ = Dialect::Postgres;
        defaultSchema_ = "public";
    } else if (d.find("mysql") != std::string::npos || d.find("mariadb") != std::string::npos) {
        dialect_ = Dialect::MySql;
    } else if (d.find("sql server") != std::string::npos) {
        dialect_ = Dialect::SqlServer;
        defaultSchema_ = "dbo";
    } else if (d.find("oracle") != std::string::npos) {
        dialect_ = Dialect::Oracle;
        defaultSchema_ = info(SQL_USER_NAME);
    } else if (d.find("db2") != std::string::npos) {
        dialect_ = Dialect::Db2;
        defaultSchema_ = info(SQL_USER_NAME);
    } else if (d.find("access") != std::string::npos) {
        dialect_ = Dialect::Access;
    } else if (d.find("firebird") != std::string::npos) {
        dialect_ = Dialect::Firebird;
    } else if (d.find("snowflake") != std::string::npos) {
        dialect_ = Dialect::Generic;
        defaultSchema_ = "public";
    } else if (d.find("duckdb") != std::string::npos) {
        dialect_ = Dialect::Generic;
        defaultSchema_ = "main";
    } else {
        dialect_ = Dialect::Generic;
    }

    label_ = dbms_;
    if (!server_.empty() && lower(server_) != lower(dbms_) && baseName(server_) != baseName(dbName_)) {
        label_ += " · " + server_;
    }
    if (!dbName_.empty()) {
        label_ += " · " + baseName(dbName_);
    }
    return true;
}

std::string OdbcDatabase::name() const {
    if (!dbName_.empty()) {
        return baseName(dbName_);
    }
    return server_.empty() ? dbms_ : server_;
}

std::vector<OdbcSource> OdbcDatabase::dataSources() {
    std::vector<OdbcSource> out;
    SQLHENV env = nullptr;
    if (!odbcAvailable() || !SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
        return out;
    }
    SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(SQL_OV_ODBC3)), 0);
    SQLUSMALLINT direction = SQL_FETCH_FIRST;
    while (true) {
        SQLWCHAR name[256];
        SQLWCHAR desc[512];
        SQLSMALLINT nameLen = 0;
        SQLSMALLINT descLen = 0;
        if (!SQL_SUCCEEDED(SQLDataSourcesW(env, direction, name, 256, &nameLen, desc, 512, &descLen))) {
            break;
        }
        direction = SQL_FETCH_NEXT;
        out.push_back({narrow(name, std::min<size_t>(static_cast<size_t>(nameLen), 255)),
                       narrow(desc, std::min<size_t>(static_cast<size_t>(descLen), 511))});
    }
    SQLFreeHandle(SQL_HANDLE_ENV, env);
    return out;
}

std::vector<OdbcSource> OdbcDatabase::drivers() {
    std::vector<OdbcSource> out;
    SQLHENV env = nullptr;
    if (!odbcAvailable() || !SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
        return out;
    }
    SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(SQL_OV_ODBC3)), 0);
    SQLUSMALLINT direction = SQL_FETCH_FIRST;
    while (true) {
        SQLWCHAR name[256];
        SQLWCHAR attrs[1024];
        SQLSMALLINT nameLen = 0;
        SQLSMALLINT attrLen = 0;
        if (!SQL_SUCCEEDED(SQLDriversW(env, direction, name, 256, &nameLen, attrs, 1024, &attrLen))) {
            break;
        }
        direction = SQL_FETCH_NEXT;
        out.push_back({narrow(name, std::min<size_t>(static_cast<size_t>(nameLen), 255)), {}});
    }
    SQLFreeHandle(SQL_HANDLE_ENV, env);
    return out;
}

// ---- names and dialect ------------------------------------------------------

std::string OdbcDatabase::quote(const std::string& ident) const {
    if (quote_.empty()) {
        return ident;
    }
    std::string out = quote_;
    for (const char c : ident) {
        out += c;
        if (c == quote_[0]) {
            out += c;
        }
    }
    return out + quote_;
}

OdbcDatabase::Source OdbcDatabase::lookup(const std::string& displayName) const {
    std::string ignored;
    if (!listed_) {
        listObjects(ignored);
    }
    const auto it = tables_.find(displayName);
    if (it != tables_.end()) {
        return it->second;
    }
    return {{}, displayName, false};
}

std::string OdbcDatabase::table(const std::string& name) const {
    const Source s = lookup(name);
    return s.schema.empty() ? quote(s.name) : quote(s.schema) + "." + quote(s.name);
}

std::string OdbcDatabase::displayFor(const std::string& schema, const std::string& name) const {
    if (schema.empty() || lower(schema) == lower(defaultSchema_)) {
        return name;
    }
    return schema + "." + name;
}

LimitStyle OdbcDatabase::limitStyle() const {
    switch (dialect_) {
    case Dialect::SqlServer:
    case Dialect::Access:
        return LimitStyle::Top;
    case Dialect::Oracle:
    case Dialect::Db2:
    case Dialect::Firebird:
        return LimitStyle::FetchFirst;
    default:
        return LimitStyle::LimitOffset;
    }
}

// ---- catalog ----------------------------------------------------------------

std::vector<std::string> OdbcDatabase::listDatabases(std::string& error) const {
    const QueryResult r = execute(dialect_ == Dialect::SqlServer ? "SELECT name FROM sys.databases WHERE state = 0 ORDER BY name"
                                  : dialect_ == Dialect::MySql   ? "SHOW DATABASES"
                                                                 : "SELECT datname FROM pg_database WHERE datallowconn AND NOT "
                                                                   "datistemplate ORDER BY datname");
    if (!r.ok) {
        error = r.error;
    }
    std::vector<std::string> out;
    for (const auto& row : r.rows) {
        out.push_back(row[0].data);
    }
    return out;
}

std::vector<DbObject> OdbcDatabase::listObjects(std::string& error) const {
    std::vector<DbObject> out;
    if (!dbc_) {
        error = "Not connected";
        return out;
    }
    Stmt st(dbc_);
    const std::vector<SQLWCHAR> catalog = wide(dbName_);
    const std::vector<SQLWCHAR> types = wide("TABLE,VIEW");
    const bool useCatalog = dialect_ == Dialect::MySql && !dbName_.empty();
    const SQLRETURN rc = SQLTablesW(st.h, useCatalog ? const_cast<SQLWCHAR*>(catalog.data()) : nullptr,
                                    useCatalog ? SQL_NTS : 0, nullptr, 0, nullptr, 0,
                                    const_cast<SQLWCHAR*>(types.data()), SQL_NTS);
    if (!SQL_SUCCEEDED(rc)) {
        error = st.error();
        return out;
    }
    tables_.clear();
    std::vector<std::pair<std::string, DbObject>> sorted;
    for (const Row& row : fetchRows(st.h, 4)) {
        const std::string schema = cellText(row, 1);
        const std::string name = cellText(row, 2);
        const std::string type = upper(cellText(row, 3));
        if (name.empty() || isSystemSchema(schema) || type.find("SYSTEM") != std::string::npos ||
            (dialect_ == Dialect::Access && name.rfind("MSys", 0) == 0)) {
            continue;
        }
        const std::string shown = displayFor(schema, name);
        if (tables_.count(shown)) {
            continue;
        }
        const bool view = type.find("VIEW") != std::string::npos;
        tables_[shown] = {schema, name, view};
        sorted.push_back({lower(shown), {shown, view}});
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& s : sorted) {
        out.push_back(std::move(s.second));
    }
    listed_ = true;
    return out;
}

std::vector<ColumnInfo> OdbcDatabase::tableInfo(const std::string& tableName, std::string& error) const {
    std::vector<ColumnInfo> out;
    const Source src = lookup(tableName);
    auto escaped = [&](const std::string& s) {
        std::string r;
        for (const char c : s) {
            if (c == '_' || c == '%' || c == escape_[0]) {
                r += escape_;
            }
            r += c;
        }
        return r;
    };
    Stmt st(dbc_);
    const std::vector<SQLWCHAR> catalog = wide(dbName_);
    const std::vector<SQLWCHAR> schema = wide(escaped(src.schema));
    const std::vector<SQLWCHAR> name = wide(escaped(src.name));
    const bool useCatalog = dialect_ == Dialect::MySql && !dbName_.empty();
    const SQLRETURN rc = SQLColumnsW(st.h, useCatalog ? const_cast<SQLWCHAR*>(catalog.data()) : nullptr,
                                     useCatalog ? SQL_NTS : 0,
                                     src.schema.empty() ? nullptr : const_cast<SQLWCHAR*>(schema.data()),
                                     src.schema.empty() ? 0 : SQL_NTS, const_cast<SQLWCHAR*>(name.data()), SQL_NTS,
                                     nullptr, 0);
    if (!SQL_SUCCEEDED(rc)) {
        error = st.error();
        return out;
    }
    std::vector<std::pair<long, ColumnInfo>> found;
    for (const Row& row : fetchRows(st.h, 18)) {
        if (cellText(row, 2) != src.name || (!src.schema.empty() && cellText(row, 1) != src.schema)) {
            continue;
        }
        ColumnInfo c;
        c.name = cellText(row, 3);
        c.type = cellText(row, 5);
        const long dataType = cellNumber(row, 4);
        const long size = cellNumber(row, 6);
        const long digits = cellNumber(row, 8);
        if ((dataType == SQL_CHAR || dataType == SQL_VARCHAR || dataType == SQL_WCHAR || dataType == SQL_WVARCHAR) &&
            size > 0 && size < 100000) {
            c.type += "(" + std::to_string(size) + ")";
        } else if ((dataType == SQL_DECIMAL || dataType == SQL_NUMERIC) && size > 0 && size < 100) {
            c.type += "(" + std::to_string(size) + (digits > 0 ? "," + std::to_string(digits) : "") + ")";
        }
        c.notNull = cellNumber(row, 10, SQL_NULLABLE_UNKNOWN) == SQL_NO_NULLS || upper(cellText(row, 17)) == "NO";
        c.defaultValue = cellText(row, 12);
        found.push_back({cellNumber(row, 16), std::move(c)});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const std::vector<std::string> keys = keyColumns(tableName);
    for (auto& f : found) {
        const auto it = std::find(keys.begin(), keys.end(), f.second.name);
        if (it != keys.end()) {
            f.second.primaryKey = static_cast<int>(it - keys.begin()) + 1;
        }
        out.push_back(std::move(f.second));
    }
    if (out.empty()) {
        error = "The driver reports no columns for " + tableName;
    }
    return out;
}

std::vector<std::string> OdbcDatabase::keyColumns(const std::string& tableName) const {
    std::vector<std::string> out;
    const Source src = lookup(tableName);
    if (src.isView) {
        return out;
    }
    Stmt st(dbc_);
    const std::vector<SQLWCHAR> catalog = wide(dbName_);
    const std::vector<SQLWCHAR> schema = wide(src.schema);
    const std::vector<SQLWCHAR> name = wide(src.name);
    const bool useCatalog = dialect_ == Dialect::MySql && !dbName_.empty();
    const SQLRETURN rc = SQLPrimaryKeysW(st.h, useCatalog ? const_cast<SQLWCHAR*>(catalog.data()) : nullptr,
                                         useCatalog ? SQL_NTS : 0,
                                         src.schema.empty() ? nullptr : const_cast<SQLWCHAR*>(schema.data()),
                                         src.schema.empty() ? 0 : SQL_NTS, const_cast<SQLWCHAR*>(name.data()), SQL_NTS);
    std::vector<std::pair<long, std::string>> keys;
    if (SQL_SUCCEEDED(rc)) {
        for (const Row& row : fetchRows(st.h, 6)) {
            keys.push_back({cellNumber(row, 4), cellText(row, 3)});
        }
    } else {
        // Some drivers (Access, for one) have no primary key call but do list indexes.
        Stmt idx(dbc_);
        const SQLRETURN rc2 = SQLStatisticsW(idx.h, useCatalog ? const_cast<SQLWCHAR*>(catalog.data()) : nullptr,
                                             useCatalog ? SQL_NTS : 0,
                                             src.schema.empty() ? nullptr : const_cast<SQLWCHAR*>(schema.data()),
                                             src.schema.empty() ? 0 : SQL_NTS, const_cast<SQLWCHAR*>(name.data()),
                                             SQL_NTS, SQL_INDEX_UNIQUE, SQL_QUICK);
        if (!SQL_SUCCEEDED(rc2)) {
            return out;
        }
        // The index called "primary" if there is one, else the unique index with the
        // fewest columns (Access names its primary key index "Index_<guid>").
        std::map<std::string, std::vector<std::pair<long, std::string>>> indexes;
        for (const Row& row : fetchRows(idx.h, 9)) {
            if (cellNumber(row, 3, 1) == 0 && !cellText(row, 5).empty() && !cellText(row, 8).empty()) {
                indexes[cellText(row, 5)].push_back({cellNumber(row, 7), cellText(row, 8)});
            }
        }
        const std::vector<std::pair<long, std::string>>* best = nullptr;
        for (const auto& [indexName, columns] : indexes) {
            if (lower(indexName).find("primary") != std::string::npos) {
                best = &columns;
                break;
            }
            if (!best || columns.size() < best->size()) {
                best = &columns;
            }
        }
        if (best) {
            keys = *best;
        }
    }
    std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& k : keys) {
        if (!k.second.empty()) {
            out.push_back(std::move(k.second));
        }
    }
    return out;
}

std::vector<ForeignKey> OdbcDatabase::foreignKeys(const std::string& tableName) const {
    std::vector<ForeignKey> out;
    const Source src = lookup(tableName);
    Stmt st(dbc_);
    const std::vector<SQLWCHAR> catalog = wide(dbName_);
    const std::vector<SQLWCHAR> schema = wide(src.schema);
    const std::vector<SQLWCHAR> name = wide(src.name);
    const bool useCatalog = dialect_ == Dialect::MySql && !dbName_.empty();
    const SQLRETURN rc = SQLForeignKeysW(st.h, nullptr, 0, nullptr, 0, nullptr, 0,
                                         useCatalog ? const_cast<SQLWCHAR*>(catalog.data()) : nullptr,
                                         useCatalog ? SQL_NTS : 0,
                                         src.schema.empty() ? nullptr : const_cast<SQLWCHAR*>(schema.data()),
                                         src.schema.empty() ? 0 : SQL_NTS, const_cast<SQLWCHAR*>(name.data()), SQL_NTS);
    if (!SQL_SUCCEEDED(rc)) {
        return out;
    }
    for (const Row& row : fetchRows(st.h, 8)) {
        ForeignKey fk;
        fk.refTable = displayFor(cellText(row, 1), cellText(row, 2));
        fk.refColumn = cellText(row, 3);
        fk.column = cellText(row, 7);
        if (!fk.column.empty() && !fk.refTable.empty()) {
            out.push_back(std::move(fk));
        }
    }
    return out;
}

std::string OdbcDatabase::createSql(const std::string& name) const {
    const Source src = lookup(name);
    if (src.isView) {
        return "-- The definition of a view is not available through ODBC.";
    }
    std::string err;
    const std::vector<ColumnInfo> cols = tableInfo(name, err);
    if (cols.empty()) {
        return "-- " + (err.empty() ? std::string("No definition available.") : err);
    }
    std::string sql = "-- Rebuilt from the catalog; the original statement is not available through ODBC.\n";
    sql += "CREATE TABLE " + table(name) + " (\n";
    std::vector<std::string> keys;
    for (size_t i = 0; i < cols.size(); ++i) {
        sql += "  " + quote(cols[i].name) + " " + cols[i].type;
        if (!cols[i].defaultValue.empty()) {
            sql += " DEFAULT " + cols[i].defaultValue;
        }
        if (cols[i].notNull) {
            sql += " NOT NULL";
        }
        if (cols[i].primaryKey) {
            keys.push_back(cols[i].name);
        }
        sql += (i + 1 < cols.size() || !keys.empty() ? "," : "") + std::string("\n");
    }
    if (!keys.empty()) {
        std::string list;
        for (const auto& k : keys) {
            list += (list.empty() ? "" : ", ") + quote(k);
        }
        sql += "  PRIMARY KEY (" + list + ")\n";
    }
    return sql + ");";
}

// ---- statements -------------------------------------------------------------

QueryResult OdbcDatabase::execute(const std::string& sql, const std::vector<Value>& binds, int budgetMs,
                                  size_t skip) const {
    QueryResult r;
    if (!dbc_) {
        r.error = "Not connected";
        return r;
    }
    Stmt st(dbc_);
    if (!st.h) {
        r.error = "Cannot allocate a statement";
        return r;
    }
    if (budgetMs > 0) {
        SQLSetStmtAttr(st.h, SQL_ATTR_QUERY_TIMEOUT,
                       reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>((budgetMs + 999) / 1000)), 0);
    }
    const std::vector<SQLWCHAR> text = wide(sql);
    std::vector<Param> params(binds.size());
    SQLRETURN rc;
    if (binds.empty()) {
        rc = SQLExecDirectW(st.h, const_cast<SQLWCHAR*>(text.data()), SQL_NTS);
    } else {
        rc = SQLPrepareW(st.h, const_cast<SQLWCHAR*>(text.data()), SQL_NTS);
        for (size_t i = 0; SQL_SUCCEEDED(rc) && i < binds.size(); ++i) {
            if (!bindParam(st.h, static_cast<SQLUSMALLINT>(i + 1), binds[i], params[i])) {
                r.error = st.error();
                return r;
            }
        }
        if (SQL_SUCCEEDED(rc)) {
            rc = SQLExecute(st.h);
        }
    }
    if (rc == SQL_NO_DATA) {
        r.ok = true;  // a statement that matched no rows
        return r;
    }
    if (!SQL_SUCCEEDED(rc)) {
        r.error = st.error();
        return r;
    }

    SQLSMALLINT columns = 0;
    SQLNumResultCols(st.h, &columns);
    if (columns == 0) {
        SQLLEN rows = 0;
        if (SQL_SUCCEEDED(SQLRowCount(st.h, &rows)) && rows > 0) {
            r.changes = rows;
        }
        r.ok = true;
        return r;
    }

    std::vector<Kind> kinds;
    for (SQLSMALLINT c = 1; c <= columns; ++c) {
        SQLWCHAR name[256];
        SQLSMALLINT nameLen = 0;
        SQLSMALLINT type = 0;
        SQLULEN size = 0;
        SQLSMALLINT digits = 0;
        SQLSMALLINT nullable = 0;
        SQLDescribeColW(st.h, static_cast<SQLUSMALLINT>(c), name, 256, &nameLen, &type, &size, &digits, &nullable);
        r.columns.push_back(narrow(name, std::min<size_t>(static_cast<size_t>(std::max<SQLSMALLINT>(nameLen, 0)), 255)));
        kinds.push_back(kindOf(type));
    }

    const auto started = std::chrono::steady_clock::now();
    while (true) {
        rc = SQLFetch(st.h);
        if (rc == SQL_NO_DATA) {
            break;
        }
        if (!SQL_SUCCEEDED(rc)) {
            r.error = st.error();
            r.rows.clear();
            return r;
        }
        if (skip > 0) {
            --skip;
            continue;
        }
        if (r.rows.size() >= kMaxRows) {
            r.truncated = true;
            break;
        }
        if (budgetMs > 0 && std::chrono::steady_clock::now() - started > std::chrono::milliseconds(budgetMs)) {
            r.truncated = true;
            break;
        }
        std::vector<Value> row;
        row.reserve(kinds.size());
        for (size_t c = 0; c < kinds.size(); ++c) {
            std::string data;
            if (!getData(st.h, static_cast<SQLUSMALLINT>(c + 1), kinds[c] == Kind::Blob, data)) {
                row.push_back(Value::null());
                continue;
            }
            Value v;
            v.data = std::move(data);
            v.type = kinds[c] == Kind::Integer ? Value::Type::Integer
                     : kinds[c] == Kind::Real  ? Value::Type::Real
                     : kinds[c] == Kind::Blob  ? Value::Type::Blob
                                               : Value::Type::Text;
            row.push_back(std::move(v));
        }
        r.rows.push_back(std::move(row));
    }
    r.ok = true;
    return r;
}

std::vector<std::string> OdbcDatabase::splitStatements(const std::string& script) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    auto flush = [&]() {
        const size_t a = cur.find_first_not_of(" \t\r\n");
        if (a != std::string::npos) {
            out.push_back(cur.substr(a, cur.find_last_not_of(" \t\r\n") - a + 1));
        }
        cur.clear();
    };
    for (size_t i = 0; i < script.size(); ++i) {
        const char c = script[i];
        if (quote) {
            cur += c;
            if (c == quote) {
                quote = 0;  // a doubled quote reopens on the next character
            }
        } else if (c == '\'' || c == '"' || c == '`') {
            quote = c;
            cur += c;
        } else if (c == '-' && i + 1 < script.size() && script[i + 1] == '-') {
            while (i < script.size() && script[i] != '\n') {
                ++i;
            }
            cur += '\n';
        } else if (c == '/' && i + 1 < script.size() && script[i + 1] == '*') {
            const size_t end = script.find("*/", i + 2);
            i = end == std::string::npos ? script.size() : end + 1;
            cur += ' ';
        } else if (c == ';') {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    return out;
}

QueryResult OdbcDatabase::runScript(const std::string& sql) const {
    QueryResult last;
    last.ok = true;
    for (const std::string& statement : splitStatements(sql)) {
        QueryResult r = execute(statement);
        if (!r.ok) {
            return r;
        }
        last = std::move(r);
    }
    return last;
}

// ---- definitions ------------------------------------------------------------

std::string OdbcDatabase::sqlType(const std::string& type, bool key) const {
    const std::string t = upper(type);
    const Dialect d = dialect_;
    if (t == "INTEGER" || t == "INT") {
        return d == Dialect::Oracle ? "NUMBER(10)" : d == Dialect::Access ? "LONG" : d == Dialect::MySql || d == Dialect::SqlServer ? "INT" : "INTEGER";
    }
    if (t == "TEXT") {
        switch (d) {
        case Dialect::Postgres:
            return "TEXT";
        case Dialect::MySql:
            return key ? "VARCHAR(255)" : "TEXT";
        case Dialect::SqlServer:
            return key ? "NVARCHAR(255)" : "NVARCHAR(MAX)";
        case Dialect::Oracle:
            return "VARCHAR2(" + std::string(key ? "255" : "4000") + ")";
        case Dialect::Firebird:
            return key ? "VARCHAR(255)" : "BLOB SUB_TYPE TEXT";
        case Dialect::Access:
            return key ? "TEXT(255)" : "MEMO";
        default:
            return key ? "VARCHAR(255)" : "VARCHAR(4000)";
        }
    }
    if (t == "REAL") {
        return d == Dialect::Postgres || d == Dialect::Generic || d == Dialect::Firebird ? "DOUBLE PRECISION"
               : d == Dialect::SqlServer                        ? "FLOAT"
               : d == Dialect::Oracle                           ? "BINARY_DOUBLE"
                                                                : "DOUBLE";
    }
    if (t == "BLOB") {
        return d == Dialect::Postgres ? "BYTEA" : d == Dialect::SqlServer ? "VARBINARY(MAX)" : d == Dialect::Access ? "LONGBINARY" : "BLOB";
    }
    if (t == "NUMERIC") {
        return d == Dialect::Oracle ? "NUMBER" : d == Dialect::Access ? "DOUBLE" : "NUMERIC(18,4)";
    }
    return type;
}

std::string OdbcDatabase::columnDefinition(const TableCreateColumn& c, bool) const {
    std::string type = sqlType(c.type.empty() ? "TEXT" : c.type, c.primaryKey || c.unique);
    const bool counter = c.autoIncrement && integerLike(c.type);
    std::string tail;
    switch (dialect_) {
    case Dialect::Postgres:
        if (counter) {
            type = "SERIAL";
        }
        break;
    case Dialect::MySql:
        tail = counter ? " AUTO_INCREMENT" : "";
        break;
    case Dialect::SqlServer:
        tail = counter ? " IDENTITY(1,1)" : "";
        break;
    case Dialect::Oracle:
    case Dialect::Db2:
    case Dialect::Firebird:
        tail = counter ? " GENERATED BY DEFAULT AS IDENTITY" : "";
        break;
    case Dialect::Access:
        if (counter) {
            type = "COUNTER";
        }
        break;
    default:
        break;
    }
    std::string out = quote(c.name) + " " + type + tail;
    if (!c.defaultValue.empty() && !counter) {
        out += " DEFAULT " + c.defaultValue;
    }
    if (c.notNull || c.primaryKey) {
        out += " NOT NULL";
    }
    if (c.unique && !c.primaryKey) {
        out += " UNIQUE";
    }
    return out;
}

bool OdbcDatabase::ddl(const std::string& sql, std::string& error) const {
    const QueryResult r = execute(sql);
    listed_ = false;
    if (!r.ok) {
        error = r.error;
    }
    return r.ok;
}

bool OdbcDatabase::createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                               std::string& error) {
    if (!validIdent(name)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    if (columns.empty()) {
        error = "A table needs at least one column.";
        return false;
    }
    std::string sql = "CREATE TABLE " + quote(name) + " (\n";
    std::string keys;
    for (const auto& c : columns) {
        if (!validIdent(c.name)) {
            error = "Invalid column name \"" + c.name + "\".";
            return false;
        }
        sql += "  " + columnDefinition(c, true) + ",\n";
        if (c.primaryKey) {
            keys += (keys.empty() ? "" : ", ") + quote(c.name);
        }
    }
    if (!keys.empty()) {
        sql += "  PRIMARY KEY (" + keys + ")\n";
    } else {
        sql.erase(sql.size() - 2, 1);  // the comma after the last column
    }
    return ddl(sql + ")", error);
}

bool OdbcDatabase::dropTable(const std::string& name, std::string& error) {
    return ddl(std::string(lookup(name).isView ? "DROP VIEW " : "DROP TABLE ") + table(name), error);
}

bool OdbcDatabase::renameTable(const std::string& from, const std::string& to, std::string& error) {
    if (!validIdent(to)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    switch (dialect_) {
    case Dialect::Access:
        error = "Access cannot rename tables with SQL.";
        return false;
    case Dialect::Firebird:
        error = "Firebird cannot rename tables.";
        return false;
    case Dialect::SqlServer:
        return ddl("EXEC sp_rename " + sqlLiteral(table(from)) + ", " + sqlLiteral(to), error);
    case Dialect::Db2:
        return ddl("RENAME TABLE " + table(from) + " TO " + quote(to), error);
    default:
        return ddl("ALTER TABLE " + table(from) + " RENAME TO " + quote(to), error);
    }
}

bool OdbcDatabase::addColumn(const std::string& tableName, const TableCreateColumn& column, std::string& error) {
    if (!validIdent(column.name)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    const bool bare = dialect_ == Dialect::SqlServer || dialect_ == Dialect::Oracle ||
                      dialect_ == Dialect::Firebird;
    return ddl("ALTER TABLE " + table(tableName) + (bare ? " ADD " : " ADD COLUMN ") + columnDefinition(column, false),
               error);
}

bool OdbcDatabase::dropColumn(const std::string& tableName, const std::string& column, std::string& error) {
    return ddl("ALTER TABLE " + table(tableName) + (dialect_ == Dialect::Firebird ? " DROP " : " DROP COLUMN ") + quote(column), error);
}

bool OdbcDatabase::renameColumn(const std::string& tableName, const std::string& from, const std::string& to,
                                std::string& error) {
    if (!validIdent(to)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    if (dialect_ == Dialect::Access) {
        error = "Access cannot rename columns with SQL.";
        return false;
    }
    if (dialect_ == Dialect::Firebird) {
        return ddl("ALTER TABLE " + table(tableName) + " ALTER COLUMN " + quote(from) + " TO " + quote(to), error);
    }
    if (dialect_ == Dialect::SqlServer) {
        return ddl("EXEC sp_rename " + sqlLiteral(table(tableName) + "." + quote(from)) + ", " + sqlLiteral(to) +
                       ", 'COLUMN'",
                   error);
    }
    return ddl("ALTER TABLE " + table(tableName) + " RENAME COLUMN " + quote(from) + " TO " + quote(to), error);
}
