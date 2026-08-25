#include "db.h"

#include <sqlite3.h>

#include <cctype>
#include <sstream>

namespace {

std::string sqliteErr(sqlite3* db, const char* fallback) {
    if (db && sqlite3_errmsg(db)) {
        return sqlite3_errmsg(db);
    }
    return fallback ? fallback : "SQLite error";
}

std::string joinIdents(const std::vector<std::string>& names) {
    std::ostringstream out;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) {
            out << ", ";
        }
        out << Database::quoteIdent(names[i]);
    }
    return out.str();
}

}  // namespace

Database::~Database() {
    close();
}

bool Database::open(const std::string& path, std::string& error) {
    close();
    sqlite3* handle = nullptr;
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    if (sqlite3_open_v2(path.c_str(), &handle, flags, nullptr) != SQLITE_OK) {
        error = sqliteErr(handle, "Unable to open database");
        if (handle) {
            sqlite3_close(handle);
        }
        return false;
    }
    db_ = handle;
    path_ = path;
    sqlite3_busy_timeout(db_, 4000);
    char* errMsg = nullptr;
    sqlite3_exec(db_, "PRAGMA foreign_keys = ON;", nullptr, nullptr, &errMsg);
    sqlite3_free(errMsg);
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    path_.clear();
}

std::string Database::quoteIdent(const std::string& ident) {
    std::string out = "\"";
    for (char c : ident) {
        if (c == '"') {
            out += "\"\"";
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

bool Database::validIdent(const std::string& ident) {
    if (ident.empty() || ident.size() > 128) {
        return false;
    }
    if (!(std::isalpha(static_cast<unsigned char>(ident[0])) || ident[0] == '_')) {
        return false;
    }
    for (char c : ident) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> Database::listTables(std::string& error) const {
    std::vector<std::string> tables;
    if (!db_) {
        error = "No database is open";
        return tables;
    }
    const QueryResult r = execute(
        "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' "
        "ORDER BY name COLLATE NOCASE");
    if (!r.ok) {
        error = r.error;
        return tables;
    }
    for (const auto& row : r.rows) {
        if (!row.empty()) {
            tables.push_back(row[0]);
        }
    }
    return tables;
}

std::vector<ColumnInfo> Database::tableInfo(const std::string& table, std::string& error) const {
    std::vector<ColumnInfo> cols;
    if (!db_) {
        error = "No database is open";
        return cols;
    }
    if (!validIdent(table)) {
        error = "Invalid table name";
        return cols;
    }
    const QueryResult r = execute("PRAGMA table_info(" + quoteIdent(table) + ")");
    if (!r.ok) {
        error = r.error;
        return cols;
    }
    for (const auto& row : r.rows) {
        if (row.size() < 6) {
            continue;
        }
        ColumnInfo c;
        try {
            c.cid = std::stoi(row[0]);
        } catch (...) {
            c.cid = 0;
        }
        c.name = row[1];
        c.type = row[2];
        c.notNull = row[3] == "1";
        c.defaultValue = row[4];
        c.primaryKey = row[5] != "0";
        cols.push_back(std::move(c));
    }
    return cols;
}

bool Database::hasRowId(const std::string& table, std::string& error) const {
    if (!validIdent(table)) {
        error = "Invalid table name";
        return true;
    }
    const QueryResult r = execute("SELECT sql FROM sqlite_master WHERE type='table' AND name=?", {table});
    if (!r.ok || r.rows.empty() || r.rows[0].empty()) {
        error = r.ok ? "Table not found" : r.error;
        return true;
    }
    std::string sql = r.rows[0][0];
    for (char& c : sql) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return sql.find("WITHOUT ROWID") == std::string::npos;
}

bool Database::createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                           std::string& error) {
    if (!validIdent(name)) {
        error = "Table name must start with a letter or underscore and contain only letters, digits, or _";
        return false;
    }
    if (columns.empty()) {
        error = "Add at least one column";
        return false;
    }
    std::ostringstream sql;
    sql << "CREATE TABLE " << quoteIdent(name) << " (";
    for (size_t i = 0; i < columns.size(); ++i) {
        const auto& col = columns[i];
        if (!validIdent(col.name)) {
            error = "Invalid column name: " + col.name;
            return false;
        }
        if (i) {
            sql << ", ";
        }
        sql << quoteIdent(col.name) << " " << (col.type.empty() ? "TEXT" : col.type);
        if (col.primaryKey) {
            sql << " PRIMARY KEY";
        }
        if (col.notNull) {
            sql << " NOT NULL";
        }
        if (col.unique) {
            sql << " UNIQUE";
        }
        if (!col.defaultValue.empty()) {
            sql << " DEFAULT " << col.defaultValue;
        }
    }
    sql << ")";
    const QueryResult r = execute(sql.str());
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

bool Database::dropTable(const std::string& name, std::string& error) {
    if (!validIdent(name)) {
        error = "Invalid table name";
        return false;
    }
    const QueryResult r = execute("DROP TABLE " + quoteIdent(name));
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

bool Database::renameTable(const std::string& from, const std::string& to, std::string& error) {
    if (!validIdent(from) || !validIdent(to)) {
        error = "Invalid table name";
        return false;
    }
    const QueryResult r = execute("ALTER TABLE " + quoteIdent(from) + " RENAME TO " + quoteIdent(to));
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

bool Database::addColumn(const std::string& table, const TableCreateColumn& column, std::string& error) {
    if (!validIdent(table) || !validIdent(column.name)) {
        error = "Invalid name";
        return false;
    }
    std::ostringstream sql;
    sql << "ALTER TABLE " << quoteIdent(table) << " ADD COLUMN " << quoteIdent(column.name) << " "
        << (column.type.empty() ? "TEXT" : column.type);
    if (column.notNull && !column.defaultValue.empty()) {
        sql << " NOT NULL DEFAULT " << column.defaultValue;
    } else if (column.notNull) {
        sql << " NOT NULL";
    } else if (!column.defaultValue.empty()) {
        sql << " DEFAULT " << column.defaultValue;
    }
    if (column.unique) {
        sql << " UNIQUE";
    }
    const QueryResult r = execute(sql.str());
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

bool Database::dropColumn(const std::string& table, const std::string& column, std::string& error) {
    if (!validIdent(table) || !validIdent(column)) {
        error = "Invalid name";
        return false;
    }
    const QueryResult r = execute("ALTER TABLE " + quoteIdent(table) + " DROP COLUMN " + quoteIdent(column));
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

bool Database::renameColumn(const std::string& table, const std::string& from, const std::string& to,
                            std::string& error) {
    if (!validIdent(table) || !validIdent(from) || !validIdent(to)) {
        error = "Invalid name";
        return false;
    }
    const QueryResult r =
        execute("ALTER TABLE " + quoteIdent(table) + " RENAME COLUMN " + quoteIdent(from) + " TO " +
                quoteIdent(to));
    if (!r.ok) {
        error = r.error;
        return false;
    }
    return true;
}

QueryResult Database::selectPaged(const std::string& table, const std::vector<std::string>& columns,
                                  const std::string& whereSql, const std::vector<std::string>& whereBinds,
                                  const std::string& orderSql, int limit, int offset) const {
    QueryResult fail;
    if (!validIdent(table)) {
        fail.error = "Invalid table name";
        return fail;
    }
    std::ostringstream sql;
    sql << "SELECT ";
    if (columns.empty()) {
        sql << "*";
    } else {
        sql << joinIdents(columns);
    }
    sql << " FROM " << quoteIdent(table);
    if (!whereSql.empty()) {
        sql << " WHERE " << whereSql;
    }
    if (!orderSql.empty()) {
        sql << " ORDER BY " << orderSql;
    }
    sql << " LIMIT " << limit << " OFFSET " << offset;
    return execute(sql.str(), whereBinds);
}

QueryResult Database::insertRow(const std::string& table, const std::vector<std::string>& columns,
                                const std::vector<std::optional<std::string>>& values) {
    QueryResult fail;
    if (!validIdent(table) || columns.empty() || columns.size() != values.size()) {
        fail.error = "Invalid insert";
        return fail;
    }
    std::ostringstream sql;
    sql << "INSERT INTO " << quoteIdent(table) << " (" << joinIdents(columns) << ") VALUES (";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) {
            sql << ", ";
        }
        sql << "?";
    }
    sql << ")";
    return run(sql.str(), values, true);
}

QueryResult Database::updateRow(const std::string& table, const std::string& whereSql,
                                const std::vector<std::string>& whereBinds,
                                const std::vector<std::string>& columns,
                                const std::vector<std::optional<std::string>>& values) {
    QueryResult fail;
    if (!validIdent(table) || columns.empty() || columns.size() != values.size() || whereSql.empty()) {
        fail.error = "Invalid update";
        return fail;
    }
    std::ostringstream sql;
    sql << "UPDATE " << quoteIdent(table) << " SET ";
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i) {
            sql << ", ";
        }
        sql << quoteIdent(columns[i]) << "=?";
    }
    sql << " WHERE " << whereSql;
    std::vector<std::optional<std::string>> binds = values;
    for (const auto& b : whereBinds) {
        binds.emplace_back(b);
    }
    return run(sql.str(), binds, true);
}

QueryResult Database::deleteRows(const std::string& table, const std::string& whereSql,
                                 const std::vector<std::string>& whereBinds) {
    QueryResult fail;
    if (!validIdent(table) || whereSql.empty()) {
        fail.error = "Invalid delete";
        return fail;
    }
    return execute("DELETE FROM " + quoteIdent(table) + " WHERE " + whereSql, whereBinds);
}

QueryResult Database::execute(const std::string& sql) const {
    return execute(sql, {});
}

QueryResult Database::execute(const std::string& sql, const std::vector<std::string>& binds) const {
    std::vector<std::optional<std::string>> opt;
    opt.reserve(binds.size());
    for (const auto& b : binds) {
        opt.emplace_back(b);
    }
    return run(sql, opt, false);
}

QueryResult Database::run(const std::string& sql, const std::vector<std::optional<std::string>>& binds,
                          bool bindNulls) const {
    QueryResult result;
    if (!db_) {
        result.error = "No database is open";
        return result;
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        result.error = sqliteErr(db_, "Failed to prepare statement");
        return result;
    }

    const int expected = sqlite3_bind_parameter_count(stmt);
    if (static_cast<int>(binds.size()) != expected) {
        sqlite3_finalize(stmt);
        result.error = "Bind count mismatch";
        return result;
    }

    for (int i = 0; i < expected; ++i) {
        const auto& v = binds[static_cast<size_t>(i)];
        int rc = SQLITE_OK;
        if (!v.has_value() && bindNulls) {
            rc = sqlite3_bind_null(stmt, i + 1);
        } else if (!v.has_value()) {
            rc = sqlite3_bind_text(stmt, i + 1, "", -1, SQLITE_TRANSIENT);
        } else {
            rc = sqlite3_bind_text(stmt, i + 1, v->c_str(), -1, SQLITE_TRANSIENT);
        }
        if (rc != SQLITE_OK) {
            result.error = sqliteErr(db_, "Bind failed");
            sqlite3_finalize(stmt);
            return result;
        }
    }

    const int nCols = sqlite3_column_count(stmt);
    result.columns.reserve(static_cast<size_t>(nCols));
    for (int i = 0; i < nCols; ++i) {
        const char* name = sqlite3_column_name(stmt, i);
        result.columns.emplace_back(name ? name : "");
    }

    while (true) {
        const int step = sqlite3_step(stmt);
        if (step == SQLITE_ROW) {
            std::vector<std::string> row;
            row.reserve(static_cast<size_t>(nCols));
            for (int i = 0; i < nCols; ++i) {
                if (sqlite3_column_type(stmt, i) == SQLITE_NULL) {
                    row.emplace_back("NULL");
                } else {
                    const unsigned char* text = sqlite3_column_text(stmt, i);
                    row.emplace_back(text ? reinterpret_cast<const char*>(text) : "");
                }
            }
            result.rows.push_back(std::move(row));
        } else if (step == SQLITE_DONE) {
            result.ok = true;
            result.changes = sqlite3_changes(db_);
            result.lastInsertId = sqlite3_last_insert_rowid(db_);
            break;
        } else {
            result.error = sqliteErr(db_, "Query failed");
            break;
        }
    }

    sqlite3_finalize(stmt);
    return result;
}
