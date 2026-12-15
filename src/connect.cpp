#include "connect.h"

#include "odbc.h"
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
    saved = withoutPassword(connectionString);
    return db;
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

std::string withoutPassword(const std::string& connectionString) {
    std::string out;
    for (const auto& p : parse(connectionString)) {
        if (!isPasswordKey(p.key)) {
            out += p.key + "=" + p.raw + ";";
        }
    }
    return out;
}

std::unique_ptr<Db> connectDialog(Tui& t, std::string& saved) {
    const std::vector<OdbcSource> sources = OdbcDatabase::dataSources();
    const std::vector<OdbcSource> drivers = OdbcDatabase::drivers();
    std::vector<std::string> items;
    for (const auto& s : sources) {
        items.push_back("Data source   " + s.name + (s.description.empty() ? "" : "  (" + s.description + ")"));
    }
    for (const auto& d : drivers) {
        items.push_back("Driver        " + d.name);
    }
    items.emplace_back("Type a connection string…");
    if (drivers.empty() && sources.empty()) {
        messageBox(t, "No ODBC drivers",
                   "No ODBC data sources or drivers were found.\n\n"
                   "Install the ODBC driver of your database (PostgreSQL, MySQL/MariaDB, SQL Server, Oracle, …),\n"
                   "or type a connection string.");
    }
    int selected = 0;
    while (true) {
        selected = popupMenu(t, "Connect to a database", items, selected);
        if (selected < 0) {
            return nullptr;
        }
        const size_t pick = static_cast<size_t>(selected);
        std::string conn;
        if (pick < sources.size()) {
            const std::string& dsn = sources[pick].name;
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
        } else if (pick < sources.size() + drivers.size()) {
            const auto details = driverDetails(t, drivers[pick - sources.size()].name);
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

std::unique_ptr<Db> reconnect(Tui& t, const std::string& savedConnection, std::string& saved) {
    std::string conn = savedConnection;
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
