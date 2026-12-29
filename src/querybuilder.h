#pragma once

#include "db.h"
#include "query.h"
#include "tui.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

// Cursor positions and panes of the query builder.
struct QueryBuilderView {
    int pane = 0;
    int table = 0;
    std::vector<int> column;  // cursor per table
    int firstTable = 0;
    int item = 0;  // fields first, then filters
    int fieldScroll = 0;
    int filterScroll = 0;
};

// Everything one builder tab remembers while another tab is shown.
struct QueryBuilderState {
    Query query;
    QueryBuilderView view;
    std::vector<std::string> undo;  // serialized queries
    std::vector<std::string> redo;
    bool started = false;           // the first table has been asked for
};

// Visual query builder. Returns SQL when the user asked to continue in the SQL
// console. `leave` sees every key first; when it returns true the builder
// returns at once without touching `state`, which may no longer exist.
std::optional<std::string> runQueryBuilder(Tui& t, Db& db, QueryBuilderState& state,
                                           const std::function<bool(const KeyEvent&)>& leave);

// Dialog that picks an operator and its value(s) for a column. False on cancel.
bool askCondition(Tui& t, const std::string& column, std::string& op, std::string& value, std::string& value2);
