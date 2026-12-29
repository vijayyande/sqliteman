#pragma once

#include "tui.h"

#include <string>

// Connects to a Redis or MongoDB server and runs its browser until the user
// leaves. `spec` is "redis:…" or "mongo:…" (empty: ask which). `saved` receives
// the spec without a password when a connection was made; it stays empty when
// the user gave up.
void browseNoSql(Tui& t, const std::string& spec, std::string& saved);

// Splits "scheme:key=value;key=value" (values may use %3B for ; and %25 for %).
struct NoSqlSpec {
    std::string scheme;
    std::string host = "localhost";
    std::string port;
    std::string database;
    std::string user;
    std::string authDb;
};
bool parseNoSqlSpec(const std::string& spec, NoSqlSpec& out);
std::string formatNoSqlSpec(const NoSqlSpec& s);
