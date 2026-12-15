#include "db.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cerrno>
#include <filesystem>
#include <sstream>

namespace {

std::string upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string columnText(sqlite3_stmt* stmt, int i) {
    const unsigned char* p = sqlite3_column_text(stmt, i);
    const int n = sqlite3_column_bytes(stmt, i);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n)) : std::string();
}

int bindValue(sqlite3_stmt* stmt, int index, const Value& v) {
    switch (v.type) {
    case Value::Type::Null:
        return sqlite3_bind_null(stmt, index);
    case Value::Type::Integer:
        return sqlite3_bind_int64(stmt, index, std::strtoll(v.data.c_str(), nullptr, 10));
    case Value::Type::Real:
        return sqlite3_bind_double(stmt, index, std::strtod(v.data.c_str(), nullptr));
    case Value::Type::Blob:
        return sqlite3_bind_blob(stmt, index, v.data.data(), static_cast<int>(v.data.size()), SQLITE_TRANSIENT);
    case Value::Type::Text:
        break;
    }
    return sqlite3_bind_text(stmt, index, v.data.data(), static_cast<int>(v.data.size()), SQLITE_TRANSIENT);
}

struct Deadline {
    std::chrono::steady_clock::time_point at;
};

int onProgress(void* arg) {
    return std::chrono::steady_clock::now() > static_cast<Deadline*>(arg)->at ? 1 : 0;
}

}  // namespace

// ---- Value ------------------------------------------------------------------

Value Value::guess(const std::string& s) {
    size_t i = (!s.empty() && (s[0] == '-' || s[0] == '+')) ? 1 : 0;
    bool digits = false;
    bool dot = false;
    bool exponent = false;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            digits = true;
        } else if (c == '.' && !dot && !exponent) {
            dot = true;
        } else if ((c == 'e' || c == 'E') && digits && !exponent && i + 1 < s.size()) {
            exponent = true;
            if (s[i + 1] == '+' || s[i + 1] == '-') {
                ++i;
            }
            digits = false;
        } else {
            return text(s);
        }
    }
    if (!digits) {
        return text(s);
    }
    if (!dot && !exponent) {
        errno = 0;
        std::strtoll(s.c_str(), nullptr, 10);
        if (errno != ERANGE) {
            return {Type::Integer, s};
        }
    }
    return {Type::Real, s};
}

std::string Value::display() const {
    if (type == Type::Null) {
        return "NULL";
    }
    if (type == Type::Blob) {
        return "⟨blob " + std::to_string(data.size()) + " B⟩";
    }
    return data;
}

std::string Value::literal() const {
    switch (type) {
    case Type::Null:
        return "NULL";
    case Type::Integer:
    case Type::Real:
        return data;
    case Type::Blob: {
        static const char* hex = "0123456789ABCDEF";
        std::string out = "X'";
        for (const char c : data) {
            const unsigned char b = static_cast<unsigned char>(c);
            out += hex[b >> 4];
            out += hex[b & 15];
        }
        return out + "'";
    }
    case Type::Text:
        break;
    }
    std::string out = "'";
    for (const char c : data) {
        out += c;
        if (c == '\'') {
            out += '\'';
        }
    }
    return out + "'";
}

bool ColumnInfo::numeric() const {
    static const char* const words[] = {
        "INT",     "INTEGER", "TINYINT", "SMALLINT", "MEDIUMINT", "BIGINT", "INT2",   "INT4",   "INT8",
        "SERIAL",  "BIGSERIAL", "SMALLSERIAL", "REAL", "FLOAT",  "FLOAT4", "FLOAT8", "DOUBLE", "DEC",
        "DECIMAL", "NUMERIC", "NUMBER",  "MONEY",    "SMALLMONEY", "UNSIGNED", "LONG", "BINARY_DOUBLE",
        "BINARY_FLOAT", "COUNTER", "CURRENCY", "BYTE", "SINGLE"};
    std::string word;
    auto matches = [&]() {
        for (const char* w : words) {
            if (word == w) {
                return true;
            }
        }
        return false;
    };
    const std::string t = upper(type) + " ";
    for (const char c : t) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            word += c;
        } else {
            if (matches()) {
                return true;
            }
            word.clear();
        }
    }
    return false;
}

// ---- Database ---------------------------------------------------------------

Database::~Database() {
    close();
}

bool Database::open(const std::string& path, std::string& error, bool readOnly) {
    sqlite3* handle = nullptr;
    const int flags = readOnly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    int rc = sqlite3_open_v2(path.c_str(), &handle, flags, nullptr);
    if (rc == SQLITE_OK) {
        sqlite3_busy_timeout(handle, readOnly ? 200 : 4000);
        // Opening is lazy: reading the schema is what rejects non-database files.
        rc = sqlite3_exec(handle, "SELECT count(*) FROM sqlite_master", nullptr, nullptr, nullptr);
    }
    if (rc != SQLITE_OK) {
        error = handle ? sqlite3_errmsg(handle) : "Unable to open database";
        sqlite3_close(handle);
        return false;
    }
    close();
    db_ = handle;
    path_ = path;
    sqlite3_exec(db_, "PRAGMA foreign_keys = ON", nullptr, nullptr, nullptr);
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    path_.clear();
}

std::string Db::quote(const std::string& ident) const {
    return Database::quoteIdent(ident);
}

std::string Database::quoteIdent(const std::string& ident) {
    std::string out = "\"";
    for (char c : ident) {
        out += c;
        if (c == '"') {
            out += '"';
        }
    }
    return out + "\"";
}

bool Db::validIdent(const std::string& ident) {
    if (ident.empty() || ident.size() > 128) {
        return false;
    }
    if (!(std::isalpha(static_cast<unsigned char>(ident[0])) || ident[0] == '_')) {
        return false;
    }
    return std::all_of(ident.begin(), ident.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    });
}

std::string Database::name() const {
    return path_ == ":memory:" ? path_ : std::filesystem::path(path_).filename().string();
}

std::string Database::keyExpr(const std::string& key) const {
    // Not quoted: a quoted unknown name would silently become a string.
    return key == "rowid" || key == "_rowid_" || key == "oid" ? key : quote(key);
}

std::vector<DbObject> Database::listObjects(std::string& error) const {
    std::vector<DbObject> out;
    const QueryResult r = execute(
        "SELECT name, type FROM sqlite_master WHERE type IN ('table','view') "
        "AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY type, name COLLATE NOCASE");
    if (!r.ok) {
        error = r.error;
        return out;
    }
    for (const auto& row : r.rows) {
        out.push_back({row[0].data, row[1].data == "view"});
    }
    return out;
}

std::vector<ColumnInfo> Database::tableInfo(const std::string& table, std::string& error) const {
    std::vector<ColumnInfo> cols;
    const QueryResult r = execute("PRAGMA table_xinfo(" + quoteIdent(table) + ")");
    if (!r.ok) {
        error = r.error;
        return cols;
    }
    // cid, name, type, notnull, dflt_value, pk, hidden
    for (const auto& row : r.rows) {
        if (row.size() < 7 || row[6].data == "1") {
            continue;
        }
        ColumnInfo c;
        c.name = row[1].data;
        c.type = row[2].data;
        c.notNull = row[3].data != "0";
        c.defaultValue = row[4].type == Value::Type::Null ? std::string() : row[4].data;
        c.primaryKey = std::atoi(row[5].data.c_str());
        c.generated = row[6].data != "0";
        cols.push_back(std::move(c));
    }
    return cols;
}

std::vector<ForeignKey> Database::foreignKeys(const std::string& table) const {
    std::vector<ForeignKey> out;
    const QueryResult r = execute("PRAGMA foreign_key_list(" + quoteIdent(table) + ")");
    // id, seq, table, from, to, ...
    for (const auto& row : r.rows) {
        if (row.size() >= 5) {
            out.push_back({row[3].data, row[2].data,
                           row[4].type == Value::Type::Null ? std::string() : row[4].data});
        }
    }
    return out;
}

std::string Database::createSql(const std::string& name) const {
    const QueryResult r = execute("SELECT sql FROM sqlite_master WHERE name=?", {Value::text(name)});
    return r.ok && !r.rows.empty() ? r.rows[0][0].data : std::string();
}

std::vector<std::string> Database::keyColumns(const std::string& table) const {
    const QueryResult type = execute("SELECT type FROM sqlite_master WHERE name=?", {Value::text(table)});
    if (!type.ok || type.rows.empty() || type.rows[0][0].data != "table") {
        return {};
    }
    std::string err;
    const std::vector<ColumnInfo> cols = tableInfo(table, err);
    // A declared column can shadow "rowid", so pick an alias that is still free.
    for (const char* alias : {"rowid", "_rowid_", "oid"}) {
        const bool taken = std::any_of(cols.begin(), cols.end(),
                                       [&](const ColumnInfo& c) { return upper(c.name) == upper(alias); });
        if (taken) {
            continue;
        }
        // Not quoted: a quoted unknown name would silently become a string.
        if (execute(std::string("SELECT ") + alias + " FROM " + quoteIdent(table) + " LIMIT 0").ok) {
            return {alias};
        }
        break;  // WITHOUT ROWID
    }
    std::vector<std::pair<int, std::string>> pk;
    for (const auto& c : cols) {
        if (c.primaryKey > 0) {
            pk.emplace_back(c.primaryKey, c.name);
        }
    }
    std::sort(pk.begin(), pk.end());
    std::vector<std::string> out;
    for (const auto& p : pk) {
        out.push_back(p.second);
    }
    return out;
}

bool Database::ddl(const std::string& sql, std::string& error) const {
    const QueryResult r = execute(sql);
    if (!r.ok) {
        error = r.error;
    }
    return r.ok;
}

bool Database::createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                           std::string& error) {
    if (!validIdent(name)) {
        error = "Table name must start with a letter or _ and contain only letters, digits, or _";
        return false;
    }
    if (columns.empty()) {
        error = "Add at least one column";
        return false;
    }
    const auto pkCount = std::count_if(columns.begin(), columns.end(),
                                       [](const TableCreateColumn& c) { return c.primaryKey; });
    std::ostringstream sql;
    std::string pkList;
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
        if (col.primaryKey && pkCount == 1) {
            sql << " PRIMARY KEY";
        } else if (col.primaryKey) {
            pkList += (pkList.empty() ? "" : ", ") + quoteIdent(col.name);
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
    if (!pkList.empty()) {
        sql << ", PRIMARY KEY (" << pkList << ")";
    }
    sql << ")";
    return ddl(sql.str(), error);
}

bool Database::dropTable(const std::string& name, std::string& error) {
    return ddl("DROP TABLE " + quoteIdent(name), error);
}

bool Database::renameTable(const std::string& from, const std::string& to, std::string& error) {
    if (!validIdent(to)) {
        error = "Invalid table name";
        return false;
    }
    return ddl("ALTER TABLE " + quoteIdent(from) + " RENAME TO " + quoteIdent(to), error);
}

bool Database::addColumn(const std::string& table, const TableCreateColumn& column, std::string& error) {
    if (!validIdent(column.name)) {
        error = "Invalid column name";
        return false;
    }
    std::string sql = "ALTER TABLE " + quoteIdent(table) + " ADD COLUMN " + quoteIdent(column.name) + " " +
                      (column.type.empty() ? "TEXT" : column.type);
    if (column.notNull) {
        sql += " NOT NULL";
    }
    if (!column.defaultValue.empty()) {
        sql += " DEFAULT " + column.defaultValue;
    }
    return ddl(sql, error);
}

bool Database::dropColumn(const std::string& table, const std::string& column, std::string& error) {
    return ddl("ALTER TABLE " + quoteIdent(table) + " DROP COLUMN " + quoteIdent(column), error);
}

bool Database::renameColumn(const std::string& table, const std::string& from, const std::string& to,
                            std::string& error) {
    if (!validIdent(to)) {
        error = "Invalid column name";
        return false;
    }
    return ddl("ALTER TABLE " + quoteIdent(table) + " RENAME COLUMN " + quoteIdent(from) + " TO " +
                   quoteIdent(to),
               error);
}

std::int64_t Db::countRows(const std::string& tbl, const std::string& whereSql,
                           const std::vector<Value>& binds) const {
    std::string sql = "SELECT count(*) FROM " + table(tbl);
    if (!whereSql.empty()) {
        sql += " WHERE " + whereSql;
    }
    const QueryResult r = execute(sql, binds, 1500);
    return r.ok && !r.rows.empty() ? std::strtoll(r.rows[0][0].data.c_str(), nullptr, 10) : -1;
}

QueryResult Db::insertRow(const std::string& tbl, const std::vector<std::string>& columns,
                          const std::vector<Value>& values) {
    std::string sql = "INSERT INTO " + table(tbl);
    if (columns.empty()) {
        sql += " DEFAULT VALUES";
    } else {
        std::string names;
        std::string marks;
        for (const auto& c : columns) {
            names += (names.empty() ? "" : ", ") + quote(c);
            marks += marks.empty() ? "?" : ", ?";
        }
        sql += " (" + names + ") VALUES (" + marks + ")";
    }
    return execute(sql, values);
}

QueryResult Db::updateRow(const std::string& tbl, const std::vector<std::string>& columns,
                          const std::vector<Value>& values, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues) {
    if (columns.empty() || keys.empty()) {
        QueryResult fail;
        fail.error = "Nothing to update";
        return fail;
    }
    std::string set;
    for (const auto& c : columns) {
        set += (set.empty() ? "" : ", ") + quote(c) + "=?";
    }
    std::string where;
    for (const auto& k : keys) {
        where += (where.empty() ? "" : " AND ") + keyEquals(k);
    }
    std::vector<Value> binds = values;
    binds.insert(binds.end(), keyValues.begin(), keyValues.end());
    return execute("UPDATE " + table(tbl) + " SET " + set + " WHERE " + where, binds);
}

QueryResult Db::deleteRow(const std::string& tbl, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues) {
    if (keys.empty()) {
        QueryResult fail;
        fail.error = "No key to identify the row";
        return fail;
    }
    std::string where;
    for (const auto& k : keys) {
        where += (where.empty() ? "" : " AND ") + keyEquals(k);
    }
    return execute("DELETE FROM " + table(tbl) + " WHERE " + where, keyValues);
}

Window selectWindow(const Db& db, const std::string& columns, const std::string& from,
                    const std::string& where, const std::string& order, int limit, int offset) {
    Window w;
    std::string tail;
    if (!where.empty()) {
        tail += " WHERE " + where;
    }
    if (!order.empty()) {
        tail += " ORDER BY " + order;
    }
    const std::string rest = " FROM " + from + tail;
    switch (db.limitStyle()) {
    case LimitStyle::LimitOffset:
        w.sql = "SELECT " + columns + rest + " LIMIT " + std::to_string(limit) + " OFFSET " + std::to_string(offset);
        break;
    case LimitStyle::Top:
        w.sql = "SELECT TOP " + std::to_string(offset + limit) + " " + columns + rest;
        w.skip = static_cast<size_t>(offset);
        break;
    case LimitStyle::FetchFirst:
        w.sql = "SELECT " + columns + rest + " FETCH FIRST " + std::to_string(offset + limit) + " ROWS ONLY";
        w.skip = static_cast<size_t>(offset);
        break;
    }
    return w;
}

void Database::stepAll(sqlite3_stmt* stmt, QueryResult& result, size_t skip) const {
    const int nCols = sqlite3_column_count(stmt);
    result.columns.clear();
    result.rows.clear();
    result.truncated = false;
    for (int i = 0; i < nCols; ++i) {
        const char* name = sqlite3_column_name(stmt, i);
        result.columns.emplace_back(name ? name : "");
    }
    const int before = sqlite3_total_changes(db_);
    while (true) {
        const int step = sqlite3_step(stmt);
        if (step == SQLITE_ROW) {
            if (skip > 0) {
                --skip;
                continue;
            }
            // Writing statements (RETURNING) must run to completion.
            if (result.rows.size() >= kMaxRows) {
                result.truncated = true;
                if (sqlite3_stmt_readonly(stmt)) {
                    result.ok = true;
                    break;
                }
                continue;
            }
            std::vector<Value> row;
            row.reserve(static_cast<size_t>(nCols));
            for (int i = 0; i < nCols; ++i) {
                Value v;
                switch (sqlite3_column_type(stmt, i)) {
                case SQLITE_NULL: break;
                case SQLITE_INTEGER: v = {Value::Type::Integer, columnText(stmt, i)}; break;
                case SQLITE_FLOAT: v = {Value::Type::Real, columnText(stmt, i)}; break;
                case SQLITE_BLOB: {
                    const void* p = sqlite3_column_blob(stmt, i);
                    const int n = sqlite3_column_bytes(stmt, i);
                    v.type = Value::Type::Blob;
                    if (p) {
                        v.data.assign(static_cast<const char*>(p), static_cast<size_t>(n));
                    }
                    break;
                }
                default: v = {Value::Type::Text, columnText(stmt, i)}; break;
                }
                row.push_back(std::move(v));
            }
            result.rows.push_back(std::move(row));
        } else if (step == SQLITE_DONE) {
            result.ok = true;
            break;
        } else {
            result.error = step == SQLITE_INTERRUPT ? "Query took too long and was stopped" : sqlite3_errmsg(db_);
            break;
        }
    }
    // sqlite3_changes() keeps the previous statement's count after a SELECT or DDL.
    result.changes = sqlite3_total_changes(db_) != before ? sqlite3_changes(db_) : 0;
    result.lastInsertId = sqlite3_last_insert_rowid(db_);
}

QueryResult Database::execute(const std::string& sql, const std::vector<Value>& binds, int budgetMs,
                              size_t skip) const {
    QueryResult result;
    if (!db_) {
        result.error = "No database is open";
        return result;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK || !stmt) {
        result.error = sqlite3_errmsg(db_);
        sqlite3_finalize(stmt);
        return result;
    }
    if (sqlite3_bind_parameter_count(stmt) != static_cast<int>(binds.size())) {
        sqlite3_finalize(stmt);
        result.error = "Bind count mismatch";
        return result;
    }
    for (size_t i = 0; i < binds.size(); ++i) {
        if (bindValue(stmt, static_cast<int>(i) + 1, binds[i]) != SQLITE_OK) {
            result.error = sqlite3_errmsg(db_);
            sqlite3_finalize(stmt);
            return result;
        }
    }
    Deadline deadline{std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMs)};
    if (budgetMs > 0) {
        sqlite3_progress_handler(db_, 10000, onProgress, &deadline);
    }
    stepAll(stmt, result, skip);
    if (budgetMs > 0) {
        sqlite3_progress_handler(db_, 0, nullptr, nullptr);
    }
    sqlite3_finalize(stmt);
    return result;
}

QueryResult Database::runScript(const std::string& sql) const {
    QueryResult result;
    if (!db_) {
        result.error = "No database is open";
        return result;
    }
    const char* next = sql.c_str();
    std::int64_t changes = 0;
    bool ran = false;
    while (*next) {
        sqlite3_stmt* stmt = nullptr;
        const char* tail = nullptr;
        if (sqlite3_prepare_v2(db_, next, -1, &stmt, &tail) != SQLITE_OK) {
            result.ok = false;
            result.error = sqlite3_errmsg(db_);
            sqlite3_finalize(stmt);
            return result;
        }
        next = tail;
        if (!stmt) {
            continue;  // blank space or a comment
        }
        result.ok = false;
        stepAll(stmt, result, 0);
        sqlite3_finalize(stmt);
        if (!result.ok) {
            return result;
        }
        changes += result.changes;
        ran = true;
    }
    if (!ran) {
        result.error = "Nothing to run";
        return result;
    }
    result.changes = changes;
    return result;
}
