#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

// A cell with its SQLite storage class, so NULL, 'NULL', 1 and '1' stay distinct.
struct Value {
    enum class Type { Null, Integer, Real, Text, Blob };
    Type type = Type::Null;
    std::string data;  // text form of numbers, raw bytes of text and blobs

    static Value null() { return {}; }
    static Value text(const std::string& s) { return {Type::Text, s}; }
    // Integer or Real when the whole string is a plain number, otherwise Text.
    static Value guess(const std::string& s);

    std::string display() const;
    std::string literal() const;  // as it would be written in SQL
    bool operator==(const Value& o) const { return type == o.type && data == o.data; }
};

struct ColumnInfo {
    std::string name;
    std::string type;
    bool notNull = false;
    std::string defaultValue;
    int primaryKey = 0;  // 1-based position in the primary key, 0 if not part of it
    bool generated = false;

    bool numeric() const;  // INTEGER, REAL or NUMERIC affinity
};

struct ForeignKey {
    std::string column;
    std::string refTable;
    std::string refColumn;  // empty means the referenced primary key
};

struct DbObject {
    std::string name;
    bool isView = false;
};

struct QueryResult {
    bool ok = false;
    bool truncated = false;
    std::string error;
    std::vector<std::string> columns;
    std::vector<std::vector<Value>> rows;
    std::int64_t changes = 0;
    std::int64_t lastInsertId = 0;
};

struct TableCreateColumn {
    std::string name;
    std::string type;
    bool primaryKey = false;
    bool notNull = false;
    bool unique = false;
    std::string defaultValue;  // SQL expression
};

class Database {
public:
    static constexpr size_t kMaxRows = 10000;

    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Leaves the current database open when the new one cannot be read.
    bool open(const std::string& path, std::string& error, bool readOnly = false);
    void close();
    bool isOpen() const { return db_ != nullptr; }
    const std::string& path() const { return path_; }

    std::vector<DbObject> listObjects(std::string& error) const;
    std::vector<ColumnInfo> tableInfo(const std::string& table, std::string& error) const;
    std::vector<ForeignKey> foreignKeys(const std::string& table) const;
    std::string createSql(const std::string& name) const;
    std::int64_t countRows(const std::string& table, const std::string& whereSql,
                           const std::vector<Value>& binds) const;
    // Columns that identify one row: a rowid alias, or the primary key of a
    // WITHOUT ROWID table. Empty for views and tables without either.
    std::vector<std::string> keyColumns(const std::string& table) const;

    bool createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                     std::string& error);
    bool dropTable(const std::string& name, std::string& error);
    bool renameTable(const std::string& from, const std::string& to, std::string& error);
    bool addColumn(const std::string& table, const TableCreateColumn& column, std::string& error);
    bool dropColumn(const std::string& table, const std::string& column, std::string& error);
    bool renameColumn(const std::string& table, const std::string& from, const std::string& to,
                      std::string& error);

    // Columns that are not listed take their declared defaults.
    QueryResult insertRow(const std::string& table, const std::vector<std::string>& columns,
                          const std::vector<Value>& values);
    QueryResult updateRow(const std::string& table, const std::vector<std::string>& columns,
                          const std::vector<Value>& values, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues);
    QueryResult deleteRow(const std::string& table, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues);

    // One statement. A positive budgetMs aborts statements that run longer.
    QueryResult execute(const std::string& sql, const std::vector<Value>& binds = {}, int budgetMs = 0) const;
    // Every statement in the text; returns the last result, or the first error.
    QueryResult runScript(const std::string& sql) const;

    static std::string quoteIdent(const std::string& ident);
    static bool validIdent(const std::string& ident);  // rule for new names

private:
    bool ddl(const std::string& sql, std::string& error) const;
    void stepAll(sqlite3_stmt* stmt, QueryResult& result) const;

    sqlite3* db_ = nullptr;
    std::string path_;
};
