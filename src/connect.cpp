#include "connect.h"
#include "nosqlui.h"

#include "odbc.h"
#include "serverdb.h"
#include "widgets.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iterator>

namespace {

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

struct Pair {
    std::string key;
    std::string value;
    std::string raw;  // as written, including braces
};

// "A=1;B={x;y};C=3" split into pairs; values in braces may contain semicolons.
std::vector<Pair> parse(const std::string& text) {
    std::vector<Pair> out;
    size_t i = 0;
    while (i < text.size()) {
        const size_t eq = text.find('=', i);
        const size_t semi = text.find(';', i);
        if (eq == std::string::npos || (semi != std::string::npos && semi < eq)) {
            i = semi == std::string::npos ? text.size() : semi + 1;
            continue;
        }
        Pair p;
        p.key = text.substr(i, eq - i);
        size_t end = eq + 1;
        if (end < text.size() && text[end] == '{') {
            const size_t close = text.find('}', end);
            end = close == std::string::npos ? text.size() : close + 1;
            p.raw = text.substr(eq + 1, end - eq - 1);
            p.value = p.raw.size() >= 2 ? p.raw.substr(1, p.raw.size() - (close == std::string::npos ? 1 : 2)) : p.raw;
            const size_t semi2 = text.find(';', end);
            end = semi2 == std::string::npos ? text.size() : semi2;
        } else {
            end = semi == std::string::npos || semi < eq ? text.size() : semi;
            p.raw = p.value = text.substr(eq + 1, end - eq - 1);
        }
        const size_t a = p.key.find_first_not_of(" \t");
        p.key = a == std::string::npos ? std::string() : p.key.substr(a);
        out.push_back(std::move(p));
        i = end + 1;
    }
    return out;
}

bool isPasswordKey(const std::string& key) {
    const std::string k = lower(key);
    return k == "pwd" || k == "password" || k == "passwd";
}

bool hasUser(const std::string& text) {
    for (const auto& p : parse(text)) {
        const std::string k = lower(p.key);
        if ((k == "uid" || k == "user" || k == "user id" || k == "username") && !p.value.empty()) {
            return true;
        }
    }
    return false;
}

bool hasPassword(const std::string& text) {
    for (const auto& p : parse(text)) {
        if (isPasswordKey(p.key)) {
            return true;
        }
    }
    return false;
}

// Braces protect values that contain semicolons or braces.
std::string braced(const std::string& value) {
    if (value.find_first_of(";{}") == std::string::npos) {
        return value;
    }
    std::string out = "{";
    for (const char c : value) {
        out += c;
        if (c == '}') {
            out += '}';
        }
    }
    return out + "}";
}

bool fileBased(const std::string& driver, std::string& key) {
    const std::string d = lower(driver);
    if (d.find("sqlite") != std::string::npos || d.find("duckdb") != std::string::npos) {
        key = "Database";
        return true;
    }
    for (const char* word : {"access", "excel", "dbase", "text driver", "csv", "paradox", "foxpro"}) {
        if (d.find(word) != std::string::npos) {
            key = "DBQ";
            return true;
        }
    }
    return false;
}

std::unique_ptr<Db> tryConnect(Tui& t, const std::string& connectionString, std::string& saved) {
    auto db = std::make_unique<OdbcDatabase>();
    std::string err;
    if (!db->open(connectionString, err)) {
        messageBox(t, "Cannot connect", err, true);
        return nullptr;
    }
    saved = "odbc:" + withoutPassword(connectionString);
    return db;
}

// ---- native PostgreSQL and MySQL/MariaDB ------------------------------------

std::string encodeValue(const std::string& v) {
    std::string out;
    for (const char c : v) {
        if (c == ';' || c == '%') {
            out += c == ';' ? "%3B" : "%25";
        } else {
            out += c;
        }
    }
    return out;
}

std::string decodeValue(const std::string& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '%' && i + 2 < v.size() + 0 && v.compare(i, 3, "%3B") == 0) {
            out += ';';
            i += 2;
        } else if (v[i] == '%' && v.compare(i, 3, "%25") == 0) {
            out += '%';
            i += 2;
        } else {
            out += v[i];
        }
    }
    return out;
}

std::string nativeSpec(bool pg, const NativeTarget& t) {
    std::string out = pg ? "pg:" : "mysql:";
    out += "host=" + encodeValue(t.host) + ";port=" + encodeValue(t.port) + ";database=" + encodeValue(t.database) +
           ";user=" + encodeValue(t.user);
    return out;
}

bool parseNative(const std::string& spec, bool& pg, NativeTarget& t) {
    pg = spec.rfind("pg:", 0) == 0;
    if (!pg && spec.rfind("mysql:", 0) != 0) {
        return false;
    }
    const std::string rest = spec.substr(spec.find(':') + 1);
    size_t i = 0;
    while (i < rest.size()) {
        size_t end = rest.find(';', i);
        if (end == std::string::npos) {
            end = rest.size();
        }
        const std::string part = rest.substr(i, end - i);
        const size_t eq = part.find('=');
        if (eq != std::string::npos) {
            const std::string key = part.substr(0, eq);
            const std::string value = decodeValue(part.substr(eq + 1));
            if (key == "host") {
                t.host = value;
            } else if (key == "port") {
                t.port = value;
            } else if (key == "database") {
                t.database = value;
            } else if (key == "user") {
                t.user = value;
            }
        }
        i = end + 1;
    }
    return true;
}

// One screen for host, port, database, user and password, with a Test button. `focusPassword` is for a saved
// connection, whose password is not stored.
std::unique_ptr<Db> nativeForm(Tui& t, bool pg, NativeTarget target, std::string& saved, bool focusPassword,
                               std::string title = {}) {
    if (title.empty()) {
        title = pg ? "PostgreSQL" : "MySQL / MariaDB";
    }
    std::vector<ConnField> fields = {
        {"Server host", target.host.empty() ? "localhost" : target.host, false, "Name or address of the server"},
        {"Port", target.port.empty() ? (pg ? "5432" : "3306") : target.port, false, "Empty for the default"},
        {"Database", target.database, false, pg ? "The database to open. Ctrl+L lists those on the server"
                                                  : "Empty to show the tables of all. Ctrl+L lists those on the server"},
        {"User name", target.user.empty() ? (pg ? "postgres" : "root") : target.user, false, ""},
        {"Password", "", true, "Empty for none. Never saved"},
    };
    auto build = [](const std::vector<ConnField>& f) {
        NativeTarget n;
        n.host = f[0].value;
        n.port = f[1].value;
        n.database = f[2].value;
        n.user = f[3].value;
        n.password = f[4].value;
        return n;
    };
    const ConnTest test = [&](const std::vector<ConnField>& f, std::string& message) {
        auto db = pg ? openPostgres(build(f), message) : openMySql(build(f), message);
        if (!db) {
            return false;
        }
        message = "Connected to " + db->path();
        return true;
    };
    const ConnChoices choices = {2, [&](const std::vector<ConnField>& f, std::string& error) {
        NativeTarget n = build(f);
        // PostgreSQL needs some database to connect to: the one typed, else the usual one.
        std::vector<std::string> tries = {std::string()};
        if (pg) {
            tries = {"postgres"};
            if (!n.database.empty() && n.database != "postgres") {
                tries.insert(tries.begin(), n.database);
            }
        }
        for (const auto& name : tries) {
            n.database = name;
            error.clear();
            if (const auto db = pg ? openPostgres(n, error) : openMySql(n, error)) {
                return db->listDatabases(error);
            }
            if (error.find("does not exist") == std::string::npos) {
                break;  // a wrong password or address will not get better
            }
        }
        return std::vector<std::string>{};
    }};
    while (connectionForm(t, title, fields, test, focusPassword ? 4 : 0, choices)) {
        const NativeTarget chosen = build(fields);
        if (chosen.host.empty()) {
            messageBox(t, "Cannot connect", "Enter the server host.", true);
            continue;
        }
        std::string err;
        auto db = pg ? openPostgres(chosen, err) : openMySql(chosen, err);
        if (db) {
            NativeTarget keep = chosen;
            keep.password.clear();
            saved = nativeSpec(pg, keep);
            return db;
        }
        messageBox(t, "Cannot connect", err, true);
        focusPassword = false;
    }
    return nullptr;
}

// Opens `conn` for the Test button and for real; the message says what happened.
bool testOdbc(const std::string& conn, std::string& message) {
    OdbcDatabase db;
    if (!db.open(conn, message)) {
        return false;
    }
    message = "Connected to " + db.path();
    return true;
}

// The details of a driver on one screen, with a Test button.
// `driver` is a registered name or the path of a driver library; `title` names the database when the driver does not.
std::unique_ptr<Db> driverForm(Tui& t, const std::string& driver, std::string& saved, std::string title = {}) {
    if (title.empty()) {
        title = driver;
    }
    std::string fileKey;
    const bool file = fileBased(title + " " + driver, fileKey);
    const std::string d = lower(title + " " + driver);
    const bool freeTds = d.find("freetds") != std::string::npos || d.find("tdsodbc") != std::string::npos;
    const bool firebird = d.find("firebird") != std::string::npos;
    const bool db2 = d.find("db2") != std::string::npos;
    const bool oracle = d.find("oracle") != std::string::npos;
    const bool sqlServer = freeTds || d.find("sql server") != std::string::npos;
    std::string defaultPort;
    if (d.find("postgres") != std::string::npos) {
        defaultPort = "5432";
    } else if (d.find("mysql") != std::string::npos || d.find("mariadb") != std::string::npos) {
        defaultPort = "3306";
    } else if (sqlServer) {
        defaultPort = "1433";
    } else if (oracle) {
        defaultPort = "1521";
    } else if (db2) {
        defaultPort = "50000";
    } else if (firebird) {
        defaultPort = "3050";
    } else if (d.find("clickhouse") != std::string::npos) {
        defaultPort = "8123";
    } else if (d.find("snowflake") != std::string::npos) {
        defaultPort = "443";
    }
    std::vector<ConnField> fields;
    if (file) {
        fields = {{"Database file or folder", "", false, "The path of the file (or folder) to open"}};
    } else {
        fields = {{oracle ? "Host (or TNS name)" : "Server host", "localhost", false, ""},
                  {"Port", defaultPort, false, "Empty for the default"},
                  {oracle ? "Service name" : firebird ? "Database file or alias" : "Database", "", false,
                   firebird ? "The path on the server, or an alias" : "Empty for the default"},
                  {"User name", "", false, "Empty for a trusted / integrated login"},
                  {"Password", "", true, "Never saved"}};
        if (sqlServer && !freeTds) {
            fields.push_back({"Trust certificate", "no", false,
                              "yes accepts any server certificate, such as a self-signed one. Only for servers you trust"});
        }
    }
    auto build = [&](const std::vector<ConnField>& f) {
        std::string conn = "Driver={" + driver + "};";
        if (file) {
            return conn + fileKey + "=" + braced(f[0].value) + ";";
        }
        const std::string& host = f[0].value;
        const std::string& port = f[1].value;
        const std::string& database = f[2].value;
        const std::string& user = f[3].value;
        if (oracle) {
            conn += "DBQ=" + braced(host + (port.empty() ? "" : ":" + port) + (database.empty() ? "" : "/" + database)) + ";";
        } else if (firebird) {
            conn += "DBNAME=" + braced(host + (port.empty() ? "" : "/" + port) + ":" + database) + ";CHARSET=UTF8;";
        } else if (db2) {
            conn += "Hostname=" + braced(host) + ";" + (port.empty() ? "" : "Port=" + port + ";") + "Protocol=TCPIP;" +
                    (database.empty() ? "" : "Database=" + braced(database) + ";");
        } else if (freeTds) {
            conn += "Server=" + braced(host) + ";" + (port.empty() ? "" : "Port=" + port + ";") + "TDS_Version=7.4;ClientCharset=UTF-8;" +
                    (database.empty() ? "" : "Database=" + braced(database) + ";");
        } else if (sqlServer) {
            conn += "Server=" + braced(host + (port.empty() ? "" : "," + port)) + ";";
            if (!database.empty()) {
                conn += "Database=" + braced(database) + ";";
            }
            const std::string trust = lower(f[5].value);
            if (trust == "yes" || trust == "y") {
                conn += "TrustServerCertificate=yes;";
            }
        } else {
            conn += "Server=" + braced(host) + ";";
            if (!port.empty()) {
                conn += "Port=" + port + ";";
            }
            if (!database.empty()) {
                conn += "Database=" + braced(database) + ";";
            }
        }
        if (user.empty()) {
            return sqlServer && !freeTds ? conn + "Trusted_Connection=Yes;" : conn;
        }
        conn += "UID=" + braced(user) + ";";
        return f[4].value.empty() ? conn : conn + "PWD=" + braced(f[4].value) + ";";
    };
    const ConnTest test = [&](const std::vector<ConnField>& f, std::string& message) { return testOdbc(build(f), message); };
    ConnChoices choices;
    if (sqlServer) {
        fields[2].hint = "Empty for the default. Ctrl+L lists those on the server";
        choices = {2, [&](std::vector<ConnField> f, std::string& error) {
            f[2].value.clear();
            OdbcDatabase db;
            return db.open(build(f), error) ? db.listDatabases(error) : std::vector<std::string>{};
        }};
    }
    while (connectionForm(t, title, fields, test, 0, choices)) {
        const std::string conn = build(fields);
        auto db = std::make_unique<OdbcDatabase>();
        std::string err;
        if (db->open(conn, err)) {
            saved = "odbc:" + withoutPassword(conn);
            return db;
        }
        messageBox(t, "Cannot connect", err, true);
    }
    return nullptr;
}

// A configured data source: only a login is needed.
std::unique_ptr<Db> dsnForm(Tui& t, const std::string& dsn, std::string& saved) {
    std::vector<ConnField> fields = {{"User name", "", false, "Empty to use what the data source stores"},
                                     {"Password", "", true, "Never saved"}};
    auto build = [&](const std::vector<ConnField>& f) {
        std::string conn = "DSN=" + braced(dsn) + ";";
        if (!f[0].value.empty()) {
            conn += "UID=" + braced(f[0].value) + ";";
            if (!f[1].value.empty()) {
                conn += "PWD=" + braced(f[1].value) + ";";
            }
        }
        return conn;
    };
    const ConnTest test = [&](const std::vector<ConnField>& f, std::string& message) { return testOdbc(build(f), message); };
    while (connectionForm(t, "Data source " + dsn, fields, test)) {
        const std::string conn = build(fields);
        auto db = std::make_unique<OdbcDatabase>();
        std::string err;
        if (db->open(conn, err)) {
            saved = "odbc:" + withoutPassword(conn);
            return db;
        }
        messageBox(t, "Cannot connect", err, true);
    }
    return nullptr;
}

// A connection string typed in full.
std::unique_ptr<Db> stringForm(Tui& t, std::string& saved) {
    std::vector<ConnField> fields = {
        {"Connection string", "", false, "For example  Driver={PostgreSQL Unicode};Server=host;Database=db;UID=me;PWD=…"}};
    const ConnTest test = [](const std::vector<ConnField>& f, std::string& message) { return testOdbc(f[0].value, message); };
    while (connectionForm(t, "ODBC connection string", fields, test)) {
        auto db = std::make_unique<OdbcDatabase>();
        std::string err;
        if (!fields[0].value.empty() && db->open(fields[0].value, err)) {
            saved = "odbc:" + withoutPassword(fields[0].value);
            return db;
        }
        messageBox(t, "Cannot connect", fields[0].value.empty() ? "Enter a connection string." : err, true);
    }
    return nullptr;
}

}  // namespace

bool parseNativeSpec(const std::string& spec, bool& pg, NativeTarget& target) {
    return parseNative(spec, pg, target);
}

std::string withoutPassword(const std::string& connectionString) {
    std::string out;
    for (const auto& p : parse(connectionString)) {
        if (!isPasswordKey(p.key)) {
            out += p.key + "=" + p.raw + ";";
        }
    }
    return out;
}

namespace {

// redis://[:password@]host[:port][/db]   mongodb://[user[:password]@]host[:port][/db][?authSource=x]
// A password in the URL is ignored on purpose: it is asked for instead.
std::string noSqlSpecFromUrl(const std::string& url) {
    const bool redis = url.rfind("redis://", 0) == 0;
    if (!redis && url.rfind("mongodb://", 0) != 0) {
        return {};
    }
    NoSqlSpec s;
    s.scheme = redis ? "redis" : "mongo";
    s.port = redis ? "6379" : "27017";
    std::string rest = url.substr(url.find("//") + 2);
    const size_t query = rest.find('?');
    if (query != std::string::npos) {
        const std::string q = rest.substr(query + 1);
        const size_t at = q.find("authSource=");
        if (at != std::string::npos) {
            s.authDb = q.substr(at + 11, q.find('&', at) - at - 11);
        }
        rest.erase(query);
    }
    const size_t slash = rest.find('/');
    std::string authority = rest.substr(0, slash);
    if (slash != std::string::npos) {
        s.database = rest.substr(slash + 1);
    }
    const size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        const std::string userinfo = authority.substr(0, at);
        if (!redis) {
            s.user = userinfo.substr(0, userinfo.find(':'));
        }
        authority.erase(0, at + 1);
    }
    const size_t colon = authority.find(':');
    s.host = authority.substr(0, colon);
    if (colon != std::string::npos && colon + 1 < authority.size()) {
        s.port = authority.substr(colon + 1);
    }
    return s.host.empty() ? std::string() : formatNoSqlSpec(s);
}

}  // namespace

std::string specFromUrl(const std::string& url) {
    if (const std::string nosql = noSqlSpecFromUrl(url); !nosql.empty()) {
        return nosql;
    }
    struct Scheme {
        const char* prefix;
        bool pg;
        const char* port;
    };
    static const Scheme schemes[] = {{"postgresql://", true, "5432"}, {"postgres://", true, "5432"},
                                     {"mysql://", false, "3306"},     {"mariadb://", false, "3306"},
                                     {"cockroachdb://", true, "26257"}, {"yugabytedb://", true, "5433"},
                                     {"redshift://", true, "5439"},   {"tidb://", false, "4000"}};
    for (const auto& sc : schemes) {
        const std::string prefix = sc.prefix;
        if (url.rfind(prefix, 0) != 0) {
            continue;
        }
        std::string rest = url.substr(prefix.size());
        NativeTarget t;
        t.port = sc.port;
        const size_t slash = rest.find('/');
        std::string authority = rest.substr(0, slash);
        if (slash != std::string::npos) {
            t.database = rest.substr(slash + 1, rest.find('?', slash) - slash - 1);
        }
        const size_t at = authority.rfind('@');
        if (at != std::string::npos) {
            const std::string userinfo = authority.substr(0, at);
            t.user = userinfo.substr(0, userinfo.find(':'));  // a password in the URL is ignored on purpose
            authority.erase(0, at + 1);
        }
        const size_t colon = authority.find(':');
        t.host = authority.substr(0, colon);
        if (colon != std::string::npos && colon + 1 < authority.size()) {
            t.port = authority.substr(colon + 1);
        }
        return t.host.empty() ? std::string() : nativeSpec(sc.pg, t);
    }
    return {};
}

namespace {

// Databases that speak the PostgreSQL or MySQL protocol, so the built-in drivers reach them.
struct NativeServer {
    const char* name;
    bool pg;
    const char* port;
    const char* user;
    const char* database;
};
const NativeServer kNativeServers[] = {
    {"PostgreSQL", true, "5432", "postgres", ""},
    {"MySQL / MariaDB", false, "3306", "root", ""},
    {"CockroachDB", true, "26257", "root", "defaultdb"},
    {"YugabyteDB", true, "5433", "yugabyte", "yugabyte"},
    {"Amazon Redshift", true, "5439", "awsuser", "dev"},
    {"TiDB", false, "4000", "root", ""},
    {"SingleStore", false, "3306", "root", ""},
};

// Databases reached through their own ODBC driver.
struct OdbcServer {
    const char* name;
    std::vector<std::string> words;      // any of these in a registered driver's name
    std::vector<std::string> libraries;  // looked for on Linux when no driver is registered
    const char* install;
};
const std::vector<OdbcServer>& odbcServers() {
    static const std::vector<OdbcServer> list = {
        {"SQL Server / Azure SQL", {"sql server", "freetds"}, {"libtdsodbc.so", "libtdsodbc.so.0"},
         "Install Microsoft's \"ODBC Driver 18 for SQL Server\", or FreeTDS (tdsodbc on Ubuntu and Debian, "
         "freetds from EPEL on AlmaLinux)."},
        {"Oracle", {"oracle"}, {}, "Install Oracle Instant Client with its ODBC package, then run its odbc_update_ini.sh (Linux) "
                                   "or odbc_install.exe (Windows)."},
        {"IBM Db2", {"db2"}, {}, "Install the IBM Data Server Driver for ODBC and CLI and register it."},
        {"Firebird", {"firebird"}, {"libOdbcFb.so"}, "Install the Firebird ODBC driver from firebirdsql.org."},
        {"Snowflake", {"snowflake"}, {}, "Install the Snowflake ODBC driver from snowflake.com."},
        {"ClickHouse", {"clickhouse"}, {"libclickhouseodbcw.so"}, "Install clickhouse-odbc from its GitHub releases."},
        {"DuckDB (file)", {"duckdb"}, {"libduckdb_odbc.so"}, "Install the DuckDB ODBC driver from duckdb.org."},
    };
    return list;
}

// The best registered driver for `server`, else the path of an unregistered library, else empty.
std::string findDriver(const OdbcServer& server, const std::vector<OdbcSource>& drivers) {
    std::string found;
    int best = -1;
    for (const auto& d : drivers) {
        const std::string name = lower(d.name);
        for (const auto& word : server.words) {
            if (name.find(word) == std::string::npos) {
                continue;
            }
            // Windows always has an outdated "SQL Server"; a versioned "ODBC Driver NN" is better, the newest best.
            const size_t digits = name.find("odbc driver ");
            const int score = digits == std::string::npos ? 0 : std::atoi(name.c_str() + digits + 12);
            if (score > best) {
                best = score;
                found = d.name;
            }
        }
    }
#ifndef _WIN32
    if (found.empty()) {
        static const char* const folders[] = {
            "/usr/lib64", "/usr/lib/x86_64-linux-gnu/odbc", "/usr/lib/aarch64-linux-gnu/odbc", "/usr/lib/x86_64-linux-gnu",
            "/usr/lib/aarch64-linux-gnu", "/usr/lib", "/usr/lib/odbc", "/usr/local/lib64", "/usr/local/lib"};
        for (const auto& library : server.libraries) {
            for (const char* folder : folders) {
                const std::string path = std::string(folder) + "/" + library;
                std::error_code ec;
                if (std::filesystem::exists(path, ec)) {
                    return path;
                }
            }
        }
    }
#endif
    return found;
}

std::string padded(const std::string& name) {
    return name + std::string(name.size() < 26 ? 26 - name.size() : 1, ' ');
}

}  // namespace

std::unique_ptr<Db> connectDialog(Tui& t, std::string& saved) {
    const std::vector<OdbcSource> sources = OdbcDatabase::dataSources();
    const std::vector<OdbcSource> drivers = OdbcDatabase::drivers();
    std::vector<std::string> items;
    for (const auto& n : kNativeServers) {
        items.push_back(padded(n.name) + "built in");
    }
    const std::vector<OdbcServer>& servers = odbcServers();
    std::vector<std::string> found;
    for (const auto& s : servers) {
        found.push_back(findDriver(s, drivers));
        items.push_back(padded(s.name) + (found.back().empty() ? "driver not installed" : found.back()));
    }
    const size_t natives = std::size(kNativeServers);
    const size_t known = natives + servers.size();
    for (const auto& s : sources) {
        items.push_back("ODBC data source   " + s.name + (s.description.empty() ? "" : "  (" + s.description + ")"));
    }
    for (const auto& d : drivers) {
        items.push_back("ODBC driver        " + d.name);
    }
    items.emplace_back("ODBC connection string…");
    int selected = 0;
    while (true) {
        selected = popupMenu(t, "Connect to a database", items, selected);
        if (selected < 0) {
            return nullptr;
        }
        const size_t pick = static_cast<size_t>(selected);
        std::unique_ptr<Db> db;
        if (pick < natives) {
            const NativeServer& n = kNativeServers[pick];
            NativeTarget target;
            target.port = n.port;
            target.user = n.user;
            target.database = n.database;
            db = nativeForm(t, n.pg, target, saved, false, n.name);
        } else if (pick < known) {
            const std::string& driver = found[pick - natives];
            if (driver.empty()) {
                const OdbcServer& s = servers[pick - natives];
                messageBox(t, std::string(s.name) + " needs an ODBC driver",
                           std::string(s.install) + "\n\nThen open this list again.");
            } else {
                db = driverForm(t, driver, saved, servers[pick - natives].name);
            }
        } else if (pick - known < sources.size()) {
            db = dsnForm(t, sources[pick - known].name, saved);
        } else if (pick - known < sources.size() + drivers.size()) {
            db = driverForm(t, drivers[pick - known - sources.size()].name, saved);
        } else {
            db = stringForm(t, saved);
        }
        if (db) {
            return db;
        }
    }
}

std::unique_ptr<Db> reconnect(Tui& t, const std::string& spec, std::string& saved) {
    bool pg = false;
    NativeTarget target;
    if (parseNative(spec, pg, target)) {
        return nativeForm(t, pg, target, saved, true);  // the form is filled in; only the password is missing
    }
    std::string conn = spec.rfind("odbc:", 0) == 0 ? spec.substr(5) : spec;
    if (hasUser(conn) && !hasPassword(conn)) {
        std::vector<ConnField> fields = {{"Connection", withoutPassword(conn), false, "Edit it if it changed"},
                                         {"Password", "", true, "Empty for none. Never saved"}};
        auto build = [](const std::vector<ConnField>& f) {
            return f[1].value.empty() ? f[0].value : f[0].value + (f[0].value.empty() || f[0].value.back() == ';' ? "" : ";") +
                                                         "PWD=" + braced(f[1].value) + ";";
        };
        const ConnTest test = [&](const std::vector<ConnField>& f, std::string& message) { return testOdbc(build(f), message); };
        while (connectionForm(t, "Connect", fields, test, 1)) {
            const std::string full = build(fields);
            auto db = std::make_unique<OdbcDatabase>();
            std::string err;
            if (db->open(full, err)) {
                saved = "odbc:" + withoutPassword(full);
                return db;
            }
            messageBox(t, "Cannot connect", err, true);
        }
        return nullptr;
    }
    return tryConnect(t, conn, saved);
}

std::unique_ptr<Db> openOnSameServer(const Db& current, const std::string& name, std::string& saved, std::string& error) {
    if (const auto* server = dynamic_cast<const ServerDb*>(&current)) {
        const bool pg = server->kind() == ServerDb::Kind::Postgres;
        NativeTarget target = server->target();
        target.database = name;
        auto db = pg ? openPostgres(target, error) : openMySql(target, error);
        if (db) {
            saved = nativeSpec(pg, target);  // holds no password
        }
        return db;
    }
    if (const auto* odbc = dynamic_cast<const OdbcDatabase*>(&current)) {
        std::string conn;
        for (const auto& p : parse(odbc->connectionString())) {
            const std::string key = lower(p.key);
            if (key != "database" && key != "initial catalog" && key != "db") {
                conn += p.key + "=" + p.raw + ";";
            }
        }
        if (!name.empty()) {
            conn += "Database=" + braced(name) + ";";
        }
        auto db = std::make_unique<OdbcDatabase>();
        if (db->open(conn, error)) {
            saved = "odbc:" + withoutPassword(conn);
            return db;
        }
        return nullptr;
    }
    error = "This is not a server connection.";
    return nullptr;
}

std::unique_ptr<Db> chooseServerDatabase(Tui& t, const Db& current, std::string& saved) {
    std::string error;
    std::vector<std::string> names = current.listDatabases(error);
    if (names.empty()) {
        messageBox(t, "Databases", error.empty() ? "The server lists no databases." : error, true);
        return nullptr;
    }
    std::vector<std::string> items = names;
    const auto* server = dynamic_cast<const ServerDb*>(&current);
    if (server && server->kind() == ServerDb::Kind::MySql) {
        names.insert(names.begin(), std::string());
        items.insert(items.begin(), "(tables of all databases)");
    }
    const auto it = std::find(names.begin(), names.end(), current.name());
    int selected = it == names.end() ? 0 : static_cast<int>(it - names.begin());
    if (it != names.end()) {
        items[static_cast<size_t>(selected)] += "   (open)";
    }
    while ((selected = popupMenu(t, "Databases on the server", items, selected)) >= 0) {
        auto db = openOnSameServer(current, names[static_cast<size_t>(selected)], saved, error);
        if (db) {
            return db;
        }
        messageBox(t, "Cannot open " + names[static_cast<size_t>(selected)], error, true);
    }
    return nullptr;
}
