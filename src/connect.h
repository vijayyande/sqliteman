#pragma once

#include "db.h"
#include "tui.h"

#include <memory>
#include <string>

// Asks which database to connect to (a configured data source, an installed
// driver, or a connection string) and connects. `saved` receives a connection
// string without the password, safe to keep in the recent list.
std::unique_ptr<Db> connectDialog(Tui& t, std::string& saved);

// Connects again from a saved string, asking for the password when needed.
std::unique_ptr<Db> reconnect(Tui& t, const std::string& savedConnection, std::string& saved);

// The connection string with any password removed.
std::string withoutPassword(const std::string& connectionString);
