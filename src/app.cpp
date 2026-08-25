#include "app.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace {

const std::vector<std::string> kTypes = {"INTEGER", "TEXT", "REAL", "BLOB", "NUMERIC", "Custom..."};

const std::vector<std::string> kOps = {"=", "!=", "<", ">", "<=", ">=", "LIKE", "NOT LIKE",
                                       "IS NULL", "IS NOT NULL"};

std::string pad(const std::string& s, int w) {
    const std::string clipped = Tui::clip(s, w);
    const int dw = Tui::displayWidth(clipped);
    if (dw >= w) {
        return clipped;
    }
    return clipped + std::string(static_cast<size_t>(w - dw), ' ');
}

std::string formatDefault(const std::string& raw) {
    if (raw.empty()) {
        return {};
    }
    const char first = raw.front();
    if (first == '\'' || first == '"' || first == '(') {
        return raw;
    }
    bool numeric = true;
    size_t i = (raw[0] == '+' || raw[0] == '-') ? 1 : 0;
    bool dot = false;
    if (i >= raw.size()) {
        numeric = false;
    }
    for (; i < raw.size(); ++i) {
        if (raw[i] == '.' && !dot) {
            dot = true;
        } else if (!std::isdigit(static_cast<unsigned char>(raw[i]))) {
            numeric = false;
            break;
        }
    }
    if (numeric) {
        return raw;
    }
    std::string out = "'";
    for (char c : raw) {
        if (c == '\'') {
            out += "''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

bool looksNull(const std::string& v) {
    std::string t = v;
    for (char& c : t) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return t == "NULL" || t == "<NULL>";
}

std::optional<std::string> parseCell(const std::string& v) {
    if (looksNull(v) || v.empty()) {
        return std::nullopt;
    }
    return v;
}

}  // namespace

App::App(std::string initialPath) : pendingPath_(std::move(initialPath)) {}

int App::run() {
    if (!pendingPath_.empty()) {
        std::string err;
        if (!db_.open(pendingPath_, err)) {
            tui_.message("Open failed", err);
        }
        pendingPath_.clear();
    }
    mainMenu();
    return 0;
}

void App::mainMenu() {
    int sel = 0;
    while (true) {
        std::vector<std::string> items = {
            "Open / create database",
            "Browse tables",
            "Create table",
            "Visual query builder",
            "SQL console",
            "Exit",
        };
        const std::string sub = db_.isOpen() ? db_.path() : "no database open";
        sel = tui_.menu("Main menu — " + sub, items, sel);
        if (sel < 0 || sel == 5) {
            if (db_.isOpen() && !tui_.confirm("Exit", "Close SQLite Manager?")) {
                continue;
            }
            return;
        }
        switch (sel) {
        case 0:
            openDatabase();
            break;
        case 1:
            tableList();
            break;
        case 2:
            createTableWizard();
            break;
        case 3:
            queryBuilder();
            break;
        case 4:
            sqlConsole();
            break;
        default:
            break;
        }
    }
}

void App::openDatabase() {
    const std::string path = tui_.prompt("Open database", "File path (created if missing):",
                                         db_.isOpen() ? db_.path() : "data.sqlite", false);
    if (path.empty()) {
        return;
    }
    std::string err;
    if (!db_.open(path, err)) {
        tui_.message("Open failed", err);
        return;
    }
    tui_.message("Opened", "Using " + db_.path());
}

void App::tableList() {
    if (!db_.isOpen()) {
        tui_.message("No database", "Open or create a database first.");
        return;
    }
    int sel = 0;
    while (true) {
        std::string err;
        auto tables = db_.listTables(err);
        if (!err.empty()) {
            tui_.message("Error", err);
            return;
        }
        std::vector<std::string> items;
        items.reserve(tables.size() + 2);
        for (const auto& t : tables) {
            items.push_back(t);
        }
        items.emplace_back("＋ Create table…");
        items.emplace_back("← Back");
        sel = tui_.menu("Tables", items, std::min(sel, static_cast<int>(items.size()) - 1),
                        "↑↓ choose table  Enter open  Esc back");
        if (sel < 0 || sel == static_cast<int>(items.size()) - 1) {
            return;
        }
        if (sel == static_cast<int>(items.size()) - 2) {
            createTableWizard();
            continue;
        }
        tableActions(tables[static_cast<size_t>(sel)]);
    }
}

void App::tableActions(const std::string& table) {
    int sel = 0;
    while (true) {
        const std::vector<std::string> items = {
            "Browse / edit rows",
            "Insert row",
            "Edit table structure",
            "Rename table",
            "Drop table",
            "Back",
        };
        sel = tui_.menu("Table: " + table, items, sel);
        if (sel < 0 || sel == 5) {
            return;
        }
        switch (sel) {
        case 0:
            browseRows(table);
            break;
        case 1:
            insertRow(table);
            break;
        case 2:
            editTable(table);
            return;
        case 3: {
            const std::string neu = tui_.prompt("Rename table", "New name:", table, false);
            if (neu.empty()) {
                break;
            }
            std::string err;
            if (!db_.renameTable(table, neu, err)) {
                tui_.message("Rename failed", err);
            } else {
                tui_.message("Renamed", table + " → " + neu);
                tableActions(neu);
                return;
            }
            break;
        }
        case 4:
            if (tui_.confirm("Drop table", "Permanently delete table '" + table + "'?")) {
                std::string err;
                if (!db_.dropTable(table, err)) {
                    tui_.message("Drop failed", err);
                } else {
                    tui_.message("Dropped", table);
                    return;
                }
            }
            break;
        default:
            break;
        }
    }
}

void App::createTableWizard() {
    if (!db_.isOpen()) {
        tui_.message("No database", "Open or create a database first.");
        return;
    }
    const std::string name = tui_.prompt("Create table", "Table name:", {}, false);
    if (name.empty()) {
        return;
    }
    std::vector<TableCreateColumn> cols;
    while (true) {
        std::vector<std::string> items;
        for (const auto& c : cols) {
            std::string line = c.name + "  " + c.type;
            if (c.primaryKey) {
                line += "  PK";
            }
            if (c.notNull) {
                line += "  NOT NULL";
            }
            if (c.unique) {
                line += "  UNIQUE";
            }
            items.push_back(line);
        }
        items.emplace_back("＋ Add column");
        items.emplace_back("✓ Create table");
        items.emplace_back("Cancel");
        const int sel = tui_.menu("Columns for " + name, items, static_cast<int>(items.size()) - 3);
        if (sel < 0 || sel == static_cast<int>(items.size()) - 1) {
            return;
        }
        if (sel == static_cast<int>(items.size()) - 2) {
            std::string err;
            if (!db_.createTable(name, cols, err)) {
                tui_.message("Create failed", err);
            } else {
                tui_.message("Created", "Table " + name);
            }
            return;
        }
        if (sel < static_cast<int>(cols.size())) {
            if (tui_.confirm("Remove column", "Remove " + cols[static_cast<size_t>(sel)].name + "?")) {
                cols.erase(cols.begin() + sel);
            }
            continue;
        }
        TableCreateColumn col;
        col.name = tui_.prompt("Add column", "Column name:", {}, false);
        if (col.name.empty()) {
            continue;
        }
        const int tsel = tui_.menu("Column type", kTypes, 1);
        if (tsel < 0) {
            continue;
        }
        if (tsel == static_cast<int>(kTypes.size()) - 1) {
            col.type = tui_.prompt("Custom type", "SQLite type affinity:", "TEXT", false);
            if (col.type.empty()) {
                continue;
            }
        } else {
            col.type = kTypes[static_cast<size_t>(tsel)];
        }
        col.primaryKey = tui_.confirm("Primary key", "Make " + col.name + " a PRIMARY KEY?");
        col.notNull = tui_.confirm("NOT NULL", "Disallow NULL in " + col.name + "?");
        col.unique = !col.primaryKey && tui_.confirm("UNIQUE", "Require unique values?");
        col.defaultValue =
            formatDefault(tui_.prompt("Default", "Default value (empty = none):", {}, true));
        cols.push_back(std::move(col));
    }
}

void App::editTable(const std::string& table) {
    int sel = 0;
    while (true) {
        std::string err;
        auto cols = db_.tableInfo(table, err);
        if (!err.empty()) {
            tui_.message("Error", err);
            return;
        }
        std::vector<std::string> items;
        for (const auto& c : cols) {
            std::string line = c.name + "  " + (c.type.empty() ? "?" : c.type);
            if (c.primaryKey) {
                line += "  PK";
            }
            if (c.notNull) {
                line += "  NOT NULL";
            }
            items.push_back(line);
        }
        items.emplace_back("＋ Add column");
        items.emplace_back("Back");
        sel = tui_.menu("Structure: " + table, items, sel,
                        "Enter a column to rename/drop  Esc back");
        if (sel < 0 || sel == static_cast<int>(items.size()) - 1) {
            return;
        }
        if (sel == static_cast<int>(items.size()) - 2) {
            TableCreateColumn col;
            col.name = tui_.prompt("Add column", "Column name:", {}, false);
            if (col.name.empty()) {
                continue;
            }
            const int tsel = tui_.menu("Column type", kTypes, 1);
            if (tsel < 0) {
                continue;
            }
            if (tsel == static_cast<int>(kTypes.size()) - 1) {
                col.type = tui_.prompt("Custom type", "Type:", "TEXT", false);
            } else {
                col.type = kTypes[static_cast<size_t>(tsel)];
            }
            col.defaultValue =
                formatDefault(tui_.prompt("Default", "Default value (recommended for NOT NULL):", {}, true));
            col.notNull = tui_.confirm("NOT NULL", "Disallow NULL?");
            if (!db_.addColumn(table, col, err)) {
                tui_.message("Add column failed", err);
            }
            continue;
        }
        const std::string colName = cols[static_cast<size_t>(sel)].name;
        const int act = tui_.menu("Column " + colName, {"Rename column", "Drop column", "Back"}, 0);
        if (act == 0) {
            const std::string neu = tui_.prompt("Rename column", "New name:", colName, false);
            if (!neu.empty() && !db_.renameColumn(table, colName, neu, err)) {
                tui_.message("Rename failed", err);
            }
        } else if (act == 1) {
            if (tui_.confirm("Drop column", "Delete column '" + colName + "'?")) {
                if (!db_.dropColumn(table, colName, err)) {
                    tui_.message("Drop failed", err);
                }
            }
        }
    }
}

void App::browseRows(const std::string& table) {
    std::string err;
    auto cols = db_.tableInfo(table, err);
    if (!err.empty()) {
        tui_.message("Error", err);
        return;
    }
    const bool usesRowId = db_.hasRowId(table, err);
    int offset = 0;
    const int pageSize = std::max(5, tui_.rows() - 8);
    int selected = 0;
    int colScroll = 0;
    QueryResult page;

    auto reload = [&]() {
        std::vector<std::string> selectCols;
        if (usesRowId) {
            selectCols.emplace_back("rowid");
        }
        for (const auto& c : cols) {
            selectCols.push_back(c.name);
        }
        page = db_.selectPaged(table, selectCols, {}, {}, usesRowId ? "rowid" : "", pageSize, offset);
    };
    reload();
    if (!page.ok) {
        tui_.message("Select failed", page.error);
        return;
    }

    while (true) {
        tui_.refreshSize();
        tui_.clear();
        tui_.header("Browse " + table, db_.path());
        const int gridTop = 2;
        const int gridH = tui_.rows() - 4;
        tui_.box(gridTop, 0, gridH, tui_.cols(), table);

        if (!page.ok) {
            tui_.put(4, 2, page.error, Tui::FgRed);
        } else if (page.rows.empty()) {
            tui_.put(4, 2, "No rows. Press i to insert.", Tui::FgYellow);
        } else {
            selected = std::clamp(selected, 0, static_cast<int>(page.rows.size()) - 1);
            const int nCols = static_cast<int>(page.columns.size());
            const int colW = std::max(8, std::min(24, (tui_.cols() - 4) / std::max(1, std::min(nCols, 5))));
            const int visibleCols = std::max(1, (tui_.cols() - 4) / colW);
            colScroll = std::clamp(colScroll, 0, std::max(0, nCols - visibleCols));

            int x = 2;
            for (int c = colScroll; c < nCols && x + colW < tui_.cols() - 1; ++c) {
                tui_.put(gridTop + 1, x, pad(page.columns[static_cast<size_t>(c)], colW - 1),
                         std::string(Tui::Bold) + Tui::FgCyan);
                x += colW;
            }
            tui_.hline(gridTop + 2, 1, tui_.cols() - 2);

            for (int r = 0; r < static_cast<int>(page.rows.size()); ++r) {
                x = 2;
                const bool hi = r == selected;
                for (int c = colScroll; c < nCols && x + colW < tui_.cols() - 1; ++c) {
                    const std::string cell =
                        pad(page.rows[static_cast<size_t>(r)][static_cast<size_t>(c)], colW - 1);
                    tui_.put(gridTop + 3 + r, x, cell,
                             hi ? (std::string(Tui::BgCyan) + Tui::FgBlack) : std::string(Tui::FgWhite));
                    x += colW;
                }
            }
        }

        tui_.status("↑↓ row  ←→ cols  PgUp/PgDn page  i insert  e edit  d delete  r refresh  Esc back",
                    "off=" + std::to_string(offset));
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        if (k.key == Key::Esc || k.key == Key::CtrlC) {
            return;
        }
        if (k.key == Key::Up) {
            selected = std::max(0, selected - 1);
        } else if (k.key == Key::Down) {
            selected = std::min(static_cast<int>(page.rows.size()) - 1, selected + 1);
        } else if (k.key == Key::Left) {
            colScroll = std::max(0, colScroll - 1);
        } else if (k.key == Key::Right) {
            ++colScroll;
        } else if (k.key == Key::PageDown) {
            offset += pageSize;
            selected = 0;
            reload();
            if (page.ok && page.rows.empty() && offset > 0) {
                offset = std::max(0, offset - pageSize);
                reload();
            }
        } else if (k.key == Key::PageUp) {
            offset = std::max(0, offset - pageSize);
            selected = 0;
            reload();
        } else if (k.key == Key::Char && k.ch == 'i') {
            insertRow(table);
            reload();
        } else if (k.key == Key::Char && k.ch == 'e' && !page.rows.empty()) {
            editSelectedRow(table, page, selected, usesRowId);
            reload();
        } else if (k.key == Key::Char && k.ch == 'd' && !page.rows.empty()) {
            deleteSelectedRow(table, page, selected, usesRowId);
            reload();
        } else if (k.key == Key::Char && k.ch == 'r') {
            cols = db_.tableInfo(table, err);
            reload();
        } else if (k.key == Key::Enter && !page.rows.empty()) {
            editSelectedRow(table, page, selected, usesRowId);
            reload();
        }
    }
}

std::string App::rowWhere(const std::string& table, const QueryResult& page, int rowIndex,
                          bool usesRowId, std::vector<std::string>& binds) const {
    binds.clear();
    if (usesRowId) {
        binds.push_back(page.rows[static_cast<size_t>(rowIndex)][0]);
        return "rowid=?";
    }
    std::string err;
    auto cols = db_.tableInfo(table, err);
    std::ostringstream where;
    bool first = true;
    for (size_t i = 0; i < cols.size(); ++i) {
        if (!cols[i].primaryKey) {
            continue;
        }
        if (!first) {
            where << " AND ";
        }
        first = false;
        where << Database::quoteIdent(cols[i].name) << "=?";
        binds.push_back(page.rows[static_cast<size_t>(rowIndex)][i]);
    }
    if (first) {
        return {};
    }
    return where.str();
}

void App::insertRow(const std::string& table) {
    std::string err;
    auto cols = db_.tableInfo(table, err);
    if (cols.empty()) {
        tui_.message("Insert", err.empty() ? "No columns" : err);
        return;
    }
    std::vector<FormField> fields;
    fields.reserve(cols.size());
    for (const auto& c : cols) {
        std::string hint = c.type.empty() ? "TEXT" : c.type;
        if (c.primaryKey) {
            hint += "  PK  (empty = auto)";
        }
        if (c.notNull) {
            hint += "  NOT NULL";
        }
        hint += "  empty=NULL";
        fields.push_back({c.name, hint, {}});
    }
    if (!tui_.form("Insert row — " + table, fields)) {
        return;
    }
    std::vector<std::string> names;
    std::vector<std::optional<std::string>> values;
    for (size_t i = 0; i < cols.size(); ++i) {
        const std::string& v = fields[i].value;
        if (v.empty() && cols[i].primaryKey) {
            continue;
        }
        names.push_back(cols[i].name);
        values.push_back(parseCell(v));
    }
    if (names.empty()) {
        tui_.message("Insert", "No values provided");
        return;
    }
    const QueryResult r = db_.insertRow(table, names, values);
    if (!r.ok) {
        tui_.message("Insert failed", r.error);
    } else {
        tui_.message("Inserted", "rowid " + std::to_string(r.lastInsertId));
    }
}

void App::editSelectedRow(const std::string& table, const QueryResult& page, int rowIndex,
                          bool usesRowId) {
    std::vector<std::string> binds;
    const std::string where = rowWhere(table, page, rowIndex, usesRowId, binds);
    if (where.empty()) {
        tui_.message("Edit", "Need rowid or a primary key to update this table.");
        return;
    }
    std::string err;
    auto cols = db_.tableInfo(table, err);
    const int dataOff = usesRowId ? 1 : 0;
    std::vector<FormField> fields;
    fields.reserve(cols.size());
    for (size_t i = 0; i < cols.size(); ++i) {
        const std::string current =
            page.rows[static_cast<size_t>(rowIndex)][i + static_cast<size_t>(dataOff)];
        std::string hint = cols[i].type.empty() ? "TEXT" : cols[i].type;
        if (cols[i].primaryKey) {
            hint += "  PK";
        }
        if (cols[i].notNull) {
            hint += "  NOT NULL";
        }
        hint += "  empty/NULL=NULL";
        fields.push_back({cols[i].name, hint, current});
    }
    if (!tui_.form("Edit row — " + table, fields)) {
        return;
    }
    std::vector<std::string> names;
    std::vector<std::optional<std::string>> values;
    for (size_t i = 0; i < cols.size(); ++i) {
        names.push_back(cols[i].name);
        values.push_back(parseCell(fields[i].value));
    }
    const QueryResult r = db_.updateRow(table, where, binds, names, values);
    if (!r.ok) {
        tui_.message("Update failed", r.error);
    } else {
        tui_.message("Updated", std::to_string(r.changes) + " row(s)");
    }
}

void App::deleteSelectedRow(const std::string& table, const QueryResult& page, int rowIndex,
                            bool usesRowId) {
    if (!tui_.confirm("Delete row", "Delete the highlighted row?")) {
        return;
    }
    std::vector<std::string> binds;
    const std::string where = rowWhere(table, page, rowIndex, usesRowId, binds);
    if (where.empty()) {
        tui_.message("Delete", "Need rowid or a primary key.");
        return;
    }
    const QueryResult r = db_.deleteRows(table, where, binds);
    if (!r.ok) {
        tui_.message("Delete failed", r.error);
    }
}

void App::queryBuilder() {
    if (!db_.isOpen()) {
        tui_.message("No database", "Open or create a database first.");
        return;
    }
    std::string err;
    auto tables = db_.listTables(err);
    if (tables.empty()) {
        tui_.message("Query builder", err.empty() ? "No tables yet." : err);
        return;
    }

    struct Cond {
        std::string column;
        std::string op = "=";
        std::string value;
    };

    int tableSel = tui_.menu("Query builder — pick table", tables, 0);
    if (tableSel < 0) {
        return;
    }
    std::string table = tables[static_cast<size_t>(tableSel)];
    auto cols = db_.tableInfo(table, err);
    if (cols.empty()) {
        tui_.message("Error", err.empty() ? "No columns" : err);
        return;
    }
    std::vector<bool> included(cols.size(), true);
    std::vector<Cond> conds;
    int orderCol = -1;
    bool orderAsc = true;
    int limit = 100;
    int focus = 0;

    auto buildSql = [&](std::string& whereSql, std::vector<std::string>& binds) {
        whereSql.clear();
        binds.clear();
        std::ostringstream sql;
        sql << "SELECT ";
        bool any = false;
        for (size_t i = 0; i < cols.size(); ++i) {
            if (!included[i]) {
                continue;
            }
            if (any) {
                sql << ", ";
            }
            any = true;
            sql << Database::quoteIdent(cols[i].name);
        }
        if (!any) {
            sql << "*";
        }
        sql << " FROM " << Database::quoteIdent(table);
        for (size_t i = 0; i < conds.size(); ++i) {
            const auto& c = conds[i];
            if (c.column.empty()) {
                continue;
            }
            whereSql += (whereSql.empty() ? "" : " AND ");
            whereSql += Database::quoteIdent(c.column) + " " + c.op;
            if (c.op != "IS NULL" && c.op != "IS NOT NULL") {
                whereSql += " ?";
                binds.push_back(c.value);
            }
        }
        if (!whereSql.empty()) {
            sql << " WHERE " << whereSql;
        }
        if (orderCol >= 0 && orderCol < static_cast<int>(cols.size())) {
            sql << " ORDER BY " << Database::quoteIdent(cols[static_cast<size_t>(orderCol)].name)
                << (orderAsc ? " ASC" : " DESC");
        }
        sql << " LIMIT " << std::max(1, limit);
        return sql.str();
    };

    while (true) {
        tui_.refreshSize();
        tui_.clear();
        tui_.header("Visual query builder", table);

        std::vector<std::string> lines;
        lines.push_back("Table: " + table + "   (t change)");
        std::string colLine = "Columns: ";
        for (size_t i = 0; i < cols.size(); ++i) {
            colLine += included[i] ? "[x] " : "[ ] ";
            colLine += cols[i].name + "  ";
        }
        lines.push_back(colLine);
        lines.push_back("WHERE conditions:");
        if (conds.empty()) {
            lines.push_back("  (none)");
        } else {
            for (size_t i = 0; i < conds.size(); ++i) {
                lines.push_back("  " + std::to_string(i + 1) + ") " + conds[i].column + " " + conds[i].op +
                                " " + conds[i].value);
            }
        }
        std::string orderName = orderCol < 0 ? "(none)" : cols[static_cast<size_t>(orderCol)].name;
        lines.push_back("ORDER BY: " + orderName + (orderCol < 0 ? "" : (orderAsc ? " ASC" : " DESC")));
        lines.push_back("LIMIT: " + std::to_string(limit));

        std::string whereSql;
        std::vector<std::string> binds;
        const std::string preview = buildSql(whereSql, binds);
        lines.push_back("SQL: " + preview);

        const std::vector<std::string> actions = {
            "Toggle columns",
            "Add WHERE condition",
            "Remove WHERE condition",
            "Set ORDER BY",
            "Set LIMIT",
            "Change table",
            "Run query",
            "Back",
        };

        tui_.box(2, 0, tui_.rows() - 8, tui_.cols(), "Query");
        for (size_t i = 0; i < lines.size() && static_cast<int>(i) < tui_.rows() - 11; ++i) {
            tui_.put(3 + static_cast<int>(i), 2, Tui::clip(lines[i], tui_.cols() - 4),
                     i == 0 ? Tui::FgCyan : Tui::FgWhite);
        }

        const int menuTop = tui_.rows() - 9;
        tui_.box(menuTop, 0, 7, tui_.cols(), "Actions");
        for (size_t i = 0; i < actions.size(); ++i) {
            const bool hi = static_cast<int>(i) == focus;
            tui_.put(menuTop + 1 + static_cast<int>(i) / 4, 2 + static_cast<int>(i % 4) * 18,
                     hi ? ("▸ " + actions[i]) : ("  " + actions[i]),
                     hi ? (std::string(Tui::BgCyan) + Tui::FgBlack) : std::string(Tui::FgWhite));
        }
        tui_.status("←→↑↓ actions  Enter  Esc back", "space/enter run from Run query");
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        if (k.key == Key::Esc || k.key == Key::CtrlC) {
            return;
        }
        if (k.key == Key::Left) {
            focus = (focus + static_cast<int>(actions.size()) - 1) % static_cast<int>(actions.size());
        } else if (k.key == Key::Right || k.key == Key::Tab) {
            focus = (focus + 1) % static_cast<int>(actions.size());
        } else if (k.key == Key::Up) {
            focus = (focus + static_cast<int>(actions.size()) - 4) % static_cast<int>(actions.size());
        } else if (k.key == Key::Down) {
            focus = (focus + 4) % static_cast<int>(actions.size());
        } else if (k.key == Key::Enter || (k.key == Key::Char && k.ch == ' ')) {
            switch (focus) {
            case 0: {
                std::vector<std::string> names;
                for (size_t i = 0; i < cols.size(); ++i) {
                    names.push_back(std::string(included[i] ? "[x] " : "[ ] ") + cols[i].name);
                }
                names.emplace_back("Done");
                while (true) {
                    const int csel = tui_.menu("Toggle columns (space via Enter)", names, 0);
                    if (csel < 0 || csel == static_cast<int>(names.size()) - 1) {
                        break;
                    }
                    included[static_cast<size_t>(csel)] = !included[static_cast<size_t>(csel)];
                    names[static_cast<size_t>(csel)] =
                        std::string(included[static_cast<size_t>(csel)] ? "[x] " : "[ ] ") +
                        cols[static_cast<size_t>(csel)].name;
                }
                break;
            }
            case 1: {
                std::vector<std::string> names;
                for (const auto& c : cols) {
                    names.push_back(c.name);
                }
                const int csel = tui_.menu("WHERE column", names, 0);
                if (csel < 0) {
                    break;
                }
                const int osel = tui_.menu("Operator", kOps, 0);
                if (osel < 0) {
                    break;
                }
                Cond c;
                c.column = cols[static_cast<size_t>(csel)].name;
                c.op = kOps[static_cast<size_t>(osel)];
                if (c.op != "IS NULL" && c.op != "IS NOT NULL") {
                    c.value = tui_.prompt("Value", c.column + " " + c.op, {}, true);
                }
                conds.push_back(std::move(c));
                break;
            }
            case 2:
                if (!conds.empty()) {
                    std::vector<std::string> labels;
                    for (size_t i = 0; i < conds.size(); ++i) {
                        labels.push_back(conds[i].column + " " + conds[i].op + " " + conds[i].value);
                    }
                    const int rsel = tui_.menu("Remove condition", labels, 0);
                    if (rsel >= 0) {
                        conds.erase(conds.begin() + rsel);
                    }
                }
                break;
            case 3: {
                std::vector<std::string> names = {"(none)"};
                for (const auto& c : cols) {
                    names.push_back(c.name);
                }
                const int osel = tui_.menu("ORDER BY column", names, orderCol + 1);
                if (osel < 0) {
                    break;
                }
                orderCol = osel - 1;
                if (orderCol >= 0) {
                    orderAsc = tui_.confirm("Direction", "Ascending? (No = DESC)");
                }
                break;
            }
            case 4: {
                const std::string v = tui_.prompt("LIMIT", "Max rows:", std::to_string(limit), false);
                if (!v.empty()) {
                    try {
                        limit = std::max(1, std::stoi(v));
                    } catch (...) {
                    }
                }
                break;
            }
            case 5: {
                const int tsel = tui_.menu("Table", tables, tableSel);
                if (tsel >= 0) {
                    tableSel = tsel;
                    table = tables[static_cast<size_t>(tsel)];
                    cols = db_.tableInfo(table, err);
                    included.assign(cols.size(), true);
                    conds.clear();
                    orderCol = -1;
                }
                break;
            }
            case 6: {
                std::string w;
                std::vector<std::string> b;
                const std::string sql = buildSql(w, b);
                const QueryResult r = db_.execute(sql, b);
                showResult(r, "Query result");
                break;
            }
            case 7:
                return;
            default:
                break;
            }
        }
    }
}

void App::sqlConsole() {
    if (!db_.isOpen()) {
        tui_.message("No database", "Open a database first.");
        return;
    }
    const std::string sql = tui_.prompt("SQL console", "Statement:", "SELECT name FROM sqlite_master;", false);
    if (sql.empty()) {
        return;
    }
    showResult(db_.execute(sql), "SQL result");
}

void App::showResult(const QueryResult& result, const std::string& title) {
    if (!result.ok) {
        tui_.message(title, result.error);
        return;
    }
    if (result.columns.empty()) {
        tui_.message(title, "OK — " + std::to_string(result.changes) + " change(s), last id " +
                                std::to_string(result.lastInsertId));
        return;
    }

    int offset = 0;
    int colScroll = 0;
    const int pageSize = std::max(5, tui_.rows() - 8);
    while (true) {
        tui_.refreshSize();
        tui_.clear();
        tui_.header(title, std::to_string(result.rows.size()) + " row(s)");
        tui_.box(2, 0, tui_.rows() - 4, tui_.cols(), title);
        const int nCols = static_cast<int>(result.columns.size());
        const int colW = std::max(8, std::min(24, (tui_.cols() - 4) / std::max(1, std::min(nCols, 5))));
        const int visibleCols = std::max(1, (tui_.cols() - 4) / colW);
        colScroll = std::clamp(colScroll, 0, std::max(0, nCols - visibleCols));

        int x = 2;
        for (int c = colScroll; c < nCols && x + colW < tui_.cols() - 1; ++c) {
            tui_.put(3, x, pad(result.columns[static_cast<size_t>(c)], colW - 1),
                     std::string(Tui::Bold) + Tui::FgCyan);
            x += colW;
        }
        tui_.hline(4, 1, tui_.cols() - 2);
        const int maxR = std::min(pageSize, static_cast<int>(result.rows.size()) - offset);
        for (int r = 0; r < maxR; ++r) {
            x = 2;
            const auto& row = result.rows[static_cast<size_t>(offset + r)];
            for (int c = colScroll; c < nCols && x + colW < tui_.cols() - 1; ++c) {
                const std::string cell = c < static_cast<int>(row.size()) ? row[static_cast<size_t>(c)] : "";
                tui_.put(5 + r, x, pad(cell, colW - 1));
                x += colW;
            }
        }
        tui_.status("←→ columns  PgUp/PgDn  Esc back",
                    std::to_string(offset) + "+" + std::to_string(std::max(0, maxR)));
        tui_.flush();
        const KeyEvent k = tui_.readKey();
        if (k.key == Key::Esc || k.key == Key::Enter || k.key == Key::CtrlC) {
            return;
        }
        if (k.key == Key::Left) {
            colScroll = std::max(0, colScroll - 1);
        } else if (k.key == Key::Right) {
            ++colScroll;
        } else if (k.key == Key::PageDown) {
            if (offset + pageSize < static_cast<int>(result.rows.size())) {
                offset += pageSize;
            }
        } else if (k.key == Key::PageUp) {
            offset = std::max(0, offset - pageSize);
        }
    }
}
