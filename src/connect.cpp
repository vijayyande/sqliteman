#include "connect.h"
#include "nosqlui.h"

#include "odbc.h"
#include "serverdb.h"
#include "widgets.h"

#include <algorithm>
#include <cctype>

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
    if (d.find("sqlite") != std::string::npos) {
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

std::unique_ptr<Db> openNative(Tui& t, bool pg, const NativeTarget& target, std::string& saved) {
    std::string err;
    auto db = pg ? openPostgres(target, err) : openMySql(target, err);
    if (!db) {
        messageBox(t, "Cannot connect", err, true);
        return nullptr;
    }
    saved = nativeSpec(pg, target);
    return db;
}

std::unique_ptr<Db> nativeDialog(Tui& t, bool pg, std::string& saved) {
    const std::string title = pg ? "PostgreSQL" : "MySQL / MariaDB";
    NativeTarget target;
    const auto host = inputBox(t, title, "Server host", "localhost");
    if (!host || host->empty()) {
        return nullptr;
    }
    target.host = *host;
    const auto port = inputBox(t, title, "Port", pg ? "5432" : "3306");
    if (!port) {
        return nullptr;
    }
    target.port = *port;
    const auto database = inputBox(t, title, pg ? "Database" : "Database (empty to list every database)");
    if (!database) {
        return nullptr;
    }
    target.database = *database;
    const auto user = inputBox(t, title, "User name", pg ? "postgres" : "root");
    if (!user) {
        return nullptr;
    }
    target.user = *user;
    const auto password = inputBox(t, title, "Password (empty for none)", {}, true);
    if (!password) {
        return nullptr;
    }
    target.password = *password;
    return openNative(t, pg, target, saved);
}

// Asks for the missing details of a driver and builds the connection string.
std::optional<std::string> driverDetails(Tui& t, const std::string& driver) {
    std::string conn = "Driver={" + driver + "};";
    std::string fileKey;
    if (fileBased(driver, fileKey)) {
        const auto file = inputBox(t, driver, "Database file or folder");
        if (!file || file->empty()) {
            return std::nullopt;
        }
        return conn + fileKey + "=" + braced(*file) + ";";
    }
    const std::string d = lower(driver);
    const bool oracle = d.find("oracle") != std::string::npos;
    const bool sqlServer = d.find("sql server") != std::string::npos;
    const auto host = inputBox(t, driver, oracle ? "Host (or TNS name)" : "Server host", "localhost");
    if (!host || host->empty()) {
        return std::nullopt;
    }
    std::string defaultPort;
    if (d.find("postgres") != std::string::npos) {
        defaultPort = "5432";
    } else if (d.find("mysql") != std::string::npos || d.find("mariadb") != std::string::npos) {
        defaultPort = "3306";
    } else if (sqlServer) {
        defaultPort = "1433";
    } else if (oracle) {
        defaultPort = "1521";
    } else if (d.find("db2") != std::string::npos) {
        defaultPort = "50000";
    }
    const auto port = inputBox(t, driver, "Port (empty for the default)", defaultPort);
    if (!port) {
        return std::nullopt;
    }
    const auto database = inputBox(t, driver, oracle ? "Service name" : "Database (empty for the default)");
    if (!database) {
        return std::nullopt;
    }
    const auto user = inputBox(t, driver, "User name (empty for a trusted/integrated login)");
    if (!user) {
        return std::nullopt;
    }
    if (oracle) {
        conn += "DBQ=" + braced(*host + (port->empty() ? "" : ":" + *port) + (database->empty() ? "" : "/" + *database)) + ";";
    } else if (sqlServer) {
        conn += "Server=" + braced(*host + (port->empty() ? "" : "," + *port)) + ";";
        if (!database->empty()) {
            conn += "Database=" + braced(*database) + ";";
        }
    } else {
        conn += "Server=" + braced(*host) + ";";
        if (!port->empty()) {
            conn += "Port=" + *port + ";";
        }
        if (!database->empty()) {
            conn += "Database=" + braced(*database) + ";";
        }
    }
    if (user->empty()) {
        if (sqlServer) {
            conn += "Trusted_Connection=Yes;";
        }
        return conn;
    }
    conn += "UID=" + braced(*user) + ";";
    const auto password = inputBox(t, driver, "Password for " + *user, {}, true);
    if (!password) {
        return std::nullopt;
    }
    return conn + "PWD=" + braced(*password) + ";";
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
                                     {"mysql://", false, "3306"},     {"mariadb://", false, "3306"}};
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

std::unique_ptr<Db> connectDialog(Tui& t, std::string& saved) {
    const std::vector<OdbcSource> sources = OdbcDatabase::dataSources();
    const std::vector<OdbcSource> drivers = OdbcDatabase::drivers();
    std::vector<std::string> items = {"PostgreSQL            (built in)", "MySQL / MariaDB      (built in)"};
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
        if (pick < 2) {
            if (auto db = nativeDialog(t, pick == 0, saved)) {
                return db;
            }
            continue;
        }
        const size_t odbcPick = pick - 2;
        std::string conn;
        if (odbcPick < sources.size()) {
            const std::string& dsn = sources[odbcPick].name;
            const auto user = inputBox(t, dsn, "User name (empty to use what the data source stores)");
            if (!user) {
                continue;
            }
            conn = "DSN=" + braced(dsn) + ";";
            if (!user->empty()) {
                const auto password = inputBox(t, dsn, "Password for " + *user, {}, true);
                if (!password) {
                    continue;
                }
                conn += "UID=" + braced(*user) + ";PWD=" + braced(*password) + ";";
            }
        } else if (odbcPick < sources.size() + drivers.size()) {
            const auto details = driverDetails(t, drivers[odbcPick - sources.size()].name);
            if (!details) {
                continue;
            }
            conn = *details;
        } else {
            const auto typed = inputBox(t, "Connection string", "For example  Driver={PostgreSQL Unicode};Server=host;Database=db;UID=me;PWD=…");
            if (!typed || typed->empty()) {
                continue;
            }
            conn = *typed;
        }
        if (auto db = tryConnect(t, conn, saved)) {
            return db;
        }
    }
}

std::unique_ptr<Db> reconnect(Tui& t, const std::string& spec, std::string& saved) {
    bool pg = false;
    NativeTarget target;
    if (parseNative(spec, pg, target)) {
        const auto password = inputBox(t, "Password", "Password for " + (target.user.empty() ? std::string("this connection") : target.user) + " (empty for none)", {}, true);
        if (!password) {
            return nullptr;
        }
        target.password = *password;
        return openNative(t, pg, target, saved);
    }
    std::string conn = spec.rfind("odbc:", 0) == 0 ? spec.substr(5) : spec;
    if (hasUser(conn) && !hasPassword(conn)) {
        const auto password = inputBox(t, "Password", "Password for this connection (empty for none)", {}, true);
        if (!password) {
            return nullptr;
        }
        if (!password->empty()) {
            conn += "PWD=" + braced(*password) + ";";
        }
    }
    return tryConnect(t, conn, saved);
}
