#pragma once

#include "db.h"
#include "query.h"
#include "tui.h"

#include <optional>
#include <string>
#include <vector>

// Visual query builder. The query is kept by the caller so it survives leaving
// the screen. Returns SQL when the user asked to continue in the SQL console.
std::optional<std::string> runQueryBuilder(Tui& t, Database& db, Query& q);

// Dialog that picks an operator and its value(s) for a column. False on cancel.
bool askCondition(Tui& t, const std::string& column, std::string& op, std::string& value, std::string& value2);
