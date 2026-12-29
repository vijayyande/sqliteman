#include "serverdb.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace {

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string text(const QueryResult& r, size_t row, size_t col) {
    return row < r.rows.size() && col < r.rows[row].size() ? r.rows[row][col].data : std::string();
}

bool integerLike(const std::string& type) {
    const std::string t = upper(type);
    return t.empty() || t == "INTEGER" || t == "INT" || t == "BIGINT" || t == "SMALLINT";
}

}  // namespace

std::string rewritePlaceholders(const std::string& sql, const std::function<std::string(size_t)>& replacement,
                                bool backslashEscapes) {
    std::string out;
    size_t index = 0;
    for (size_t i = 0; i < sql.size(); ++i) {
        const char c = sql[i];
        if (c == '\'' || c == '"' || c == '`') {
            out += c;
            for (++i; i < sql.size(); ++i) {
                out += sql[i];
                if (backslashEscapes && sql[i] == '\\' && c != '`' && i + 1 < sql.size()) {
                    out += sql[++i];
                } else if (sql[i] == c) {
                    break;
                }
            }
        } else if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
            while (i < sql.size() && sql[i] != '\n') {
                out += sql[i++];
            }
            if (i < sql.size()) {
                out += sql[i];
            }
        } else if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
            const size_t end = sql.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? sql.size() : end + 2;
            out.append(sql, i, stop - i);
            i = stop - 1;
        } else if (c == '?') {
            out += replacement(index++);
        } else {
            out += c;
        }
    }
    return out;
}

std::vector<std::string> splitSqlScript(const std::string& script, bool backslashEscapes) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    auto flush = [&]() {
        const size_t a = cur.find_first_not_of(" \t\r\n");
        if (a != std::string::npos) {
            out.push_back(cur.substr(a, cur.find_last_not_of(" \t\r\n") - a + 1));
        }
        cur.clear();
    };
    for (size_t i = 0; i < script.size(); ++i) {
        const char c = script[i];
        if (quote) {
            cur += c;
            if (backslashEscapes && c == '\\' && quote != '`' && i + 1 < script.size()) {
                cur += script[++i];
            } else if (c == quote) {
                quote = 0;  // a doubled quote reopens on the next character
            }
        } else if (c == '\'' || c == '"' || c == '`') {
            quote = c;
            cur += c;
        } else if (c == '-' && i + 1 < script.size() && script[i + 1] == '-') {
            while (i < script.size() && script[i] != '\n') {
                ++i;
            }
            cur += '\n';
        } else if (c == '/' && i + 1 < script.size() && script[i + 1] == '*') {
            const size_t end = script.find("*/", i + 2);
            i = end == std::string::npos ? script.size() : end + 1;
            cur += ' ';
        } else if (c == ';') {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    return out;
}

// ---- names ------------------------------------------------------------------

void ServerDb::identify(const std::string& dbms, const std::string& version, const std::string& host,
                        const std::string& database, const std::string& defaultSchema) {
    dbms_ = dbms;
    version_ = version;
    databaseName_ = database;
    defaultSchema_ = defaultSchema;
    label_ = dbms + (version.empty() ? "" : " " + version) + " · " + host + (database.empty() ? "" : " · " + database);
    tables_.clear();
    listed_ = false;
}

std::string ServerDb::quote(const std::string& ident) const {
    const char q = kind_ == Kind::MySql ? '`' : '"';
    std::string out(1, q);
    for (const char c : ident) {
        out += c;
        if (c == q) {
            out += c;
        }
    }
    return out + q;
}

ServerDb::Source ServerDb::lookup(const std::string& displayName) const {
    std::string ignored;
    if (!listed_) {
        listObjects(ignored);
    }
    const auto it = tables_.find(displayName);
    return it != tables_.end() ? it->second : Source{defaultSchema_, displayName, false};
}

std::string ServerDb::table(const std::string& name) const {
    const Source s = lookup(name);
    return s.schema.empty() ? quote(s.name) : quote(s.schema) + "." + quote(s.name);
}

// ---- catalog ----------------------------------------------------------------

std::vector<std::string> ServerDb::listDatabases(std::string& error) const {
    const QueryResult r = run(kind_ == Kind::Postgres
                                  ? "SELECT datname FROM pg_database WHERE datallowconn AND NOT datistemplate ORDER BY datname"
                                  : "SHOW DATABASES",
                              {}, 0, 0);
    if (!r.ok) {
        error = r.error;
        return {};
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < r.rows.size(); ++i) {
        out.push_back(text(r, i, 0));
    }
    // The server's own databases come last.
    std::stable_partition(out.begin(), out.end(), [&](const std::string& name) {
        return kind_ == Kind::Postgres || (name != "mysql" && name != "sys" && name != "information_schema" &&
                                           name != "performance_schema" && name != "INFORMATION_SCHEMA" &&
                                           name != "PERFORMANCE_SCHEMA");
    });
    return out;
}

std::vector<DbObject> ServerDb::listObjects(std::string& error) const {
    std::vector<DbObject> out;
    const std::string pgTables =
        "SELECT table_schema, table_name, table_type FROM information_schema.tables "
        "WHERE table_schema NOT IN ('information_schema', 'pg_catalog', 'crdb_internal') AND table_schema NOT LIKE 'pg\\_%' ";
    const std::string sql =
        kind_ == Kind::Postgres
            ? pgTables + "UNION ALL SELECT schemaname, matviewname, 'VIEW' FROM pg_matviews "
                         "WHERE schemaname NOT IN ('information_schema', 'pg_catalog') ORDER BY 1, 2"
            : "SELECT table_schema, table_name, table_type FROM information_schema.tables "
              "WHERE table_schema = DATABASE() OR (DATABASE() IS NULL AND table_schema NOT IN "
              "('mysql', 'sys', 'performance_schema', 'information_schema')) ORDER BY 1, 2";
    QueryResult r = run(sql, {}, 0, 0);
    if (!r.ok && kind_ == Kind::Postgres) {
        r = run(pgTables + "ORDER BY 1, 2", {}, 0, 0);  // Amazon Redshift has no pg_matviews
    }
    if (!r.ok) {
        error = r.error;
        return out;
    }
    tables_.clear();
    for (size_t i = 0; i < r.rows.size(); ++i) {
        const std::string schema = text(r, i, 0);
        const std::string name = text(r, i, 1);
        const bool view = upper(text(r, i, 2)).find("VIEW") != std::string::npos;
        const std::string shown = lower(schema) == lower(defaultSchema_) || schema.empty() ? name : schema + "." + name;
        if (tables_.count(shown)) {
            continue;
        }
        tables_[shown] = {schema, name, view};
        out.push_back({shown, view});
    }
    listed_ = true;
    return out;
}

std::vector<ColumnInfo> ServerDb::tableInfo(const std::string& tableName, std::string& error) const {
    std::vector<ColumnInfo> out;
    const Source src = lookup(tableName);
    const std::vector<Value> binds = {Value::text(src.schema), Value::text(src.name)};
    const QueryResult r =
        kind_ == Kind::Postgres
            ? run("SELECT column_name, data_type, character_maximum_length, numeric_precision, numeric_scale, "
                  "is_nullable, column_default, udt_name, is_generated, identity_generation "
                  "FROM information_schema.columns WHERE table_schema = ? AND table_name = ? ORDER BY ordinal_position",
                  binds, 0, 0)
            : run("SELECT column_name, column_type, is_nullable, column_default, extra "
                  "FROM information_schema.columns WHERE table_schema = ? AND table_name = ? ORDER BY ordinal_position",
                  binds, 0, 0);
    if (!r.ok) {
        error = r.error;
        return out;
    }
    const std::vector<std::string> keys = keyColumns(tableName);
    for (size_t i = 0; i < r.rows.size(); ++i) {
        ColumnInfo c;
        c.name = text(r, i, 0);
        if (kind_ == Kind::Postgres) {
            std::string type = text(r, i, 1);
            const std::string length = text(r, i, 2);
            if (type == "character varying") {
                type = "varchar" + (length.empty() ? std::string() : "(" + length + ")");
            } else if (type == "character") {
                type = "char" + (length.empty() ? std::string() : "(" + length + ")");
            } else if (type == "numeric" && !text(r, i, 3).empty()) {
                type = "numeric(" + text(r, i, 3) + (text(r, i, 4).empty() || text(r, i, 4) == "0" ? "" : "," + text(r, i, 4)) + ")";
            } else if (type == "USER-DEFINED" || type == "ARRAY") {
                type = text(r, i, 7);
            }
            c.type = type;
            c.notNull = text(r, i, 5) == "NO";
            c.defaultValue = text(r, i, 6);
            c.generated = text(r, i, 8) == "ALWAYS" || text(r, i, 9) == "ALWAYS";
        } else {
            c.type = text(r, i, 1);
            c.notNull = text(r, i, 2) == "NO";
            c.defaultValue = r.rows[i][3].type == Value::Type::Null ? std::string() : text(r, i, 3);
            const std::string extra = upper(text(r, i, 4));
            c.generated = extra.find("VIRTUAL GENERATED") != std::string::npos ||
                          extra.find("STORED GENERATED") != std::string::npos;
        }
        const auto it = std::find(keys.begin(), keys.end(), c.name);
        if (it != keys.end()) {
            c.primaryKey = static_cast<int>(it - keys.begin()) + 1;
        }
        out.push_back(std::move(c));
    }
    if (out.empty()) {
        error = "No columns found for " + tableName;
    }
    return out;
}

std::vector<std::string> ServerDb::keyColumns(const std::string& tableName) const {
    std::vector<std::string> out;
    const Source src = lookup(tableName);
    if (src.isView) {
        return out;
    }
    const std::vector<Value> binds = {Value::text(src.schema), Value::text(src.name)};
    const QueryResult r =
        kind_ == Kind::Postgres
            ? run("SELECT kcu.column_name FROM information_schema.table_constraints tc "
                  "JOIN information_schema.key_column_usage kcu ON tc.constraint_name = kcu.constraint_name "
                  "AND tc.constraint_schema = kcu.constraint_schema AND tc.table_name = kcu.table_name "
                  "WHERE tc.constraint_type = 'PRIMARY KEY' AND tc.table_schema = ? AND tc.table_name = ? "
                  "ORDER BY kcu.ordinal_position",
                  binds, 0, 0)
            : run("SELECT column_name FROM information_schema.key_column_usage WHERE constraint_name = 'PRIMARY' "
                  "AND table_schema = ? AND table_name = ? ORDER BY ordinal_position",
                  binds, 0, 0);
    for (size_t i = 0; r.ok && i < r.rows.size(); ++i) {
        out.push_back(text(r, i, 0));
    }
    return out;
}

std::vector<ForeignKey> ServerDb::foreignKeys(const std::string& tableName) const {
    std::vector<ForeignKey> out;
    const Source src = lookup(tableName);
    const std::vector<Value> binds = {Value::text(src.schema), Value::text(src.name)};
    const QueryResult r =
        kind_ == Kind::Postgres
            ? run("SELECT att.attname, ns2.nspname, cl2.relname, att2.attname FROM pg_constraint c "
                  "JOIN pg_class cl ON cl.oid = c.conrelid JOIN pg_namespace ns ON ns.oid = cl.relnamespace "
                  "JOIN pg_class cl2 ON cl2.oid = c.confrelid JOIN pg_namespace ns2 ON ns2.oid = cl2.relnamespace "
                  "JOIN LATERAL unnest(c.conkey, c.confkey) AS k(a, b) ON true "
                  "JOIN pg_attribute att ON att.attrelid = c.conrelid AND att.attnum = k.a "
                  "JOIN pg_attribute att2 ON att2.attrelid = c.confrelid AND att2.attnum = k.b "
                  "WHERE c.contype = 'f' AND ns.nspname = ? AND cl.relname = ?",
                  binds, 0, 0)
            : run("SELECT column_name, referenced_table_schema, referenced_table_name, referenced_column_name "
                  "FROM information_schema.key_column_usage WHERE table_schema = ? AND table_name = ? "
                  "AND referenced_table_name IS NOT NULL",
                  binds, 0, 0);
    for (size_t i = 0; r.ok && i < r.rows.size(); ++i) {
        const std::string refSchema = text(r, i, 1);
        const std::string refName = text(r, i, 2);
        ForeignKey fk;
        fk.column = text(r, i, 0);
        fk.refTable = lower(refSchema) == lower(defaultSchema_) || refSchema.empty() ? refName : refSchema + "." + refName;
        fk.refColumn = text(r, i, 3);
        out.push_back(std::move(fk));
    }
    return out;
}

std::string ServerDb::createSql(const std::string& name) const {
    const Source src = lookup(name);
    if (kind_ == Kind::MySql) {
        const QueryResult r = run(std::string("SHOW CREATE ") + (src.isView ? "VIEW " : "TABLE ") + table(name), {}, 0, 0);
        return r.ok && !r.rows.empty() && r.rows[0].size() > 1 ? r.rows[0][1].data + ";" : "-- " + r.error;
    }
    if (src.isView) {
        const QueryResult r = run("SELECT definition FROM pg_views WHERE schemaname = ? AND viewname = ?",
                                  {Value::text(src.schema), Value::text(src.name)}, 0, 0);
        if (r.ok && !r.rows.empty()) {
            return "CREATE VIEW " + table(name) + " AS\n" + r.rows[0][0].data;
        }
        return "-- The definition of this view is not available.";
    }
    std::string err;
    const std::vector<ColumnInfo> cols = tableInfo(name, err);
    if (cols.empty()) {
        return "-- " + err;
    }
    std::string sql = "-- Rebuilt from the catalog; indexes and constraints other than the primary key are not shown.\n";
    sql += "CREATE TABLE " + table(name) + " (\n";
    std::string keys;
    for (size_t i = 0; i < cols.size(); ++i) {
        sql += "  " + quote(cols[i].name) + " " + cols[i].type;
        if (!cols[i].defaultValue.empty()) {
            sql += " DEFAULT " + cols[i].defaultValue;
        }
        if (cols[i].notNull) {
            sql += " NOT NULL";
        }
        if (cols[i].primaryKey) {
            keys += (keys.empty() ? "" : ", ") + quote(cols[i].name);
        }
        sql += (i + 1 < cols.size() || !keys.empty() ? "," : "") + std::string("\n");
    }
    if (!keys.empty()) {
        sql += "  PRIMARY KEY (" + keys + ")\n";
    }
    return sql + ");";
}

// ---- definitions ------------------------------------------------------------

std::string ServerDb::sqlType(const std::string& type, bool key) const {
    const std::string t = upper(type);
    const bool my = kind_ == Kind::MySql;
    if (t == "INTEGER" || t == "INT") {
        return my ? "INT" : "INTEGER";
    }
    if (t == "TEXT") {
        return my && key ? "VARCHAR(255)" : "TEXT";
    }
    if (t == "REAL") {
        return my ? "DOUBLE" : "DOUBLE PRECISION";
    }
    if (t == "BLOB") {
        return my ? "BLOB" : "BYTEA";
    }
    if (t == "NUMERIC") {
        return my ? "DECIMAL(18,4)" : "NUMERIC";
    }
    return type;
}

std::string ServerDb::columnDefinition(const TableCreateColumn& c) const {
    std::string type = sqlType(c.type.empty() ? "TEXT" : c.type, c.primaryKey || c.unique);
    const bool counter = c.autoIncrement && integerLike(c.type);
    if (counter && kind_ == Kind::Postgres) {
        type = "SERIAL";
    }
    std::string out = quote(c.name) + " " + type + (counter && kind_ == Kind::MySql ? " AUTO_INCREMENT" : "");
    if (!c.defaultValue.empty() && !counter) {
        out += " DEFAULT " + c.defaultValue;
    }
    if (c.notNull || c.primaryKey) {
        out += " NOT NULL";
    }
    if (c.unique && !c.primaryKey) {
        out += " UNIQUE";
    }
    return out;
}

bool ServerDb::ddl(const std::string& sql, std::string& error) const {
    const QueryResult r = run(sql, {}, 0, 0);
    listed_ = false;
    if (!r.ok) {
        error = r.error;
    }
    return r.ok;
}

bool ServerDb::createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                           std::string& error) {
    if (!validIdent(name)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    if (columns.empty()) {
        error = "A table needs at least one column.";
        return false;
    }
    std::string sql = "CREATE TABLE " + quote(name) + " (\n";
    std::string keys;
    for (const auto& c : columns) {
        if (!validIdent(c.name)) {
            error = "Invalid column name \"" + c.name + "\".";
            return false;
        }
        sql += "  " + columnDefinition(c) + ",\n";
        if (c.primaryKey) {
            keys += (keys.empty() ? "" : ", ") + quote(c.name);
        }
    }
    if (!keys.empty()) {
        sql += "  PRIMARY KEY (" + keys + ")\n";
    } else {
        sql.erase(sql.size() - 2, 1);
    }
    return ddl(sql + ")", error);
}

bool ServerDb::dropTable(const std::string& name, std::string& error) {
    return ddl(std::string(lookup(name).isView ? "DROP VIEW " : "DROP TABLE ") + table(name), error);
}

bool ServerDb::renameTable(const std::string& from, const std::string& to, std::string& error) {
    if (!validIdent(to)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    return ddl("ALTER TABLE " + table(from) + " RENAME TO " + quote(to), error);
}

bool ServerDb::addColumn(const std::string& tableName, const TableCreateColumn& column, std::string& error) {
    if (!validIdent(column.name)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    return ddl("ALTER TABLE " + table(tableName) + " ADD COLUMN " + columnDefinition(column), error);
}

bool ServerDb::dropColumn(const std::string& tableName, const std::string& column, std::string& error) {
    return ddl("ALTER TABLE " + table(tableName) + " DROP COLUMN " + quote(column), error);
}

bool ServerDb::renameColumn(const std::string& tableName, const std::string& from, const std::string& to,
                            std::string& error) {
    if (!validIdent(to)) {
        error = "Use letters, digits and underscores, starting with a letter.";
        return false;
    }
    return ddl("ALTER TABLE " + table(tableName) + " RENAME COLUMN " + quote(from) + " TO " + quote(to), error);
}

QueryResult ServerDb::runScript(const std::string& sql) const {
    QueryResult last;
    last.ok = true;
    for (const std::string& statement : splitSqlScript(sql, kind_ == Kind::MySql)) {
        QueryResult r = run(statement, {}, 0, 0);
        if (!r.ok) {
            return r;
        }
        last = std::move(r);
    }
    return last;
}
