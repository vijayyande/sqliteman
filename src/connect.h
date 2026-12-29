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

// Opens database `name` on the server `current` is connected to, with the same login. An empty name means no
// particular database (MySQL). Null, with `error` set, when that fails; `current` stays connected either way.
std::unique_ptr<Db> openOnSameServer(const Db& current, const std::string& name, std::string& saved, std::string& error);

// Lists the databases on the server of `current` and opens the chosen one; null when nothing was opened.
std::unique_ptr<Db> chooseServerDatabase(Tui& t, const Db& current, std::string& saved);

// Connects again from a saved spec ("odbc:…", "pg:…", "mysql:…"), asking for the password when needed.
std::unique_ptr<Db> reconnect(Tui& t, const std::string& spec, std::string& saved);

// "postgresql://user@host:5432/db" and "mysql://…" (also mariadb://) as a spec; empty if it is not such a URL.
std::string specFromUrl(const std::string& url);

// Splits a "pg:…" / "mysql:…" spec; false for anything else.
bool parseNativeSpec(const std::string& spec, bool& pg, NativeTarget& target);

// The connection string with any password removed.
std::string withoutPassword(const std::string& connectionString);
