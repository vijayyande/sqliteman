#pragma once

#include "db.h"
#include "tui.h"

#include <string>
#include <vector>

struct TableDialogOptions {
    std::string title;
    bool askName = true;          // false when adding a column to an existing table
    bool forNewTable = true;      // primary key and unique only exist when creating a table
    size_t maxColumns = 0;        // 0 = any number
    std::vector<std::string> types;
};

// The whole definition on one screen: the table name and a row per column with name, type, PK, NOT NULL,
// UNIQUE and default. Tab moves between cells, Ctrl+S accepts, Esc cancels. `defaultValue` comes back as
// typed (the caller turns it into SQL). `name` and `columns` hold the starting values and the result.
bool tableDialog(Tui& t, const TableDialogOptions& options, std::string& name, std::vector<TableCreateColumn>& columns);
