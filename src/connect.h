#pragma once

#include "db.h"
#include "serverdb.h"
#include "tui.h"

#include <memory>
#include <string>

// Asks which database to connect to (a configured data source, an installed
// driver, or a connection string) and connects. `saved` receives a connection
// spec without the password, safe to keep in the recent list.
std::unique_ptr<Db> connectDialog(Tui& t, std::string& saved);

// Connects again from a saved spec ("odbc:…", "pg:…", "mysql:…"), asking for the password when needed.
std::unique_ptr<Db> reconnect(Tui& t, const std::string& spec, std::string& saved);

// "postgresql://user@host:5432/db" and "mysql://…" (also mariadb://) as a spec; empty if it is not such a URL.
std::string specFromUrl(const std::string& url);

// Splits a "pg:…" / "mysql:…" spec; false for anything else.
bool parseNativeSpec(const std::string& spec, bool& pg, NativeTarget& target);

// The connection string with any password removed.
std::string withoutPassword(const std::string& connectionString);
