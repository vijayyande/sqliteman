#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

// A cell with its storage class, so NULL, 'NULL', 1 and '1' stay distinct.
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

    bool numeric() const;  // integer, floating point or decimal column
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
    std::string type;  // INTEGER, TEXT, REAL, BLOB, NUMERIC, or anything the database knows
    bool primaryKey = false;
    bool notNull = false;
    bool unique = false;
    bool autoIncrement = false;
    std::string defaultValue;  // SQL expression
};

// Where a database wants its row limit.
enum class LimitStyle {
    LimitOffset,  // ... LIMIT n OFFSET m
    Top,          // SELECT TOP n ...      (the first rows are skipped on our side)
    FetchFirst,   // ... FETCH FIRST n ROWS ONLY
};

// What the screens need from a database, whichever product is behind it.
class Db {
public:
    static constexpr size_t kMaxRows = 10000;

    virtual ~Db() = default;

    virtual bool isOpen() const = 0;
    virtual const std::string& path() const = 0;  // file or connection label shown in titles
    virtual std::string product() const { return {}; }
    virtual std::string name() const { return path(); }  // short label for menus

    // Quoting for one identifier, and for a table name as listObjects returns it.
    virtual std::string quote(const std::string& ident) const;
    virtual std::string table(const std::string& name) const { return quote(name); }
    virtual std::string keyExpr(const std::string& key) const { return quote(key); }
    virtual std::string keyEquals(const std::string& key) const { return quote(key) + "=?"; }
    virtual LimitStyle limitStyle() const { return LimitStyle::LimitOffset; }

    virtual std::vector<DbObject> listObjects(std::string& error) const = 0;
    virtual std::vector<ColumnInfo> tableInfo(const std::string& table, std::string& error) const = 0;
    virtual std::vector<ForeignKey> foreignKeys(const std::string& table) const = 0;
    virtual std::string createSql(const std::string& name) const = 0;
    // Columns that identify one row; empty for views and tables without a key.
    virtual std::vector<std::string> keyColumns(const std::string& table) const = 0;

    virtual bool createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                             std::string& error) = 0;
    virtual bool dropTable(const std::string& name, std::string& error) = 0;
    virtual bool renameTable(const std::string& from, const std::string& to, std::string& error) = 0;
    virtual bool addColumn(const std::string& table, const TableCreateColumn& column, std::string& error) = 0;
    virtual bool dropColumn(const std::string& table, const std::string& column, std::string& error) = 0;
    virtual bool renameColumn(const std::string& table, const std::string& from, const std::string& to,
                              std::string& error) = 0;

    // The databases on the server behind this connection, for products that have several.
    virtual bool hasDatabaseList() const { return false; }
    virtual std::vector<std::string> listDatabases(std::string&) const { return {}; }

    // One statement. A positive budgetMs stops statements that run longer; the
    // first `skip` rows are read and dropped.
    virtual QueryResult execute(const std::string& sql, const std::vector<Value>& binds = {},
                                int budgetMs = 0, size_t skip = 0) const = 0;
    // Every statement in the text; returns the last result, or the first error.
    virtual QueryResult runScript(const std::string& sql) const = 0;

    std::int64_t countRows(const std::string& table, const std::string& whereSql,
                           const std::vector<Value>& binds) const;
    // Columns that are not listed take their declared defaults.
    QueryResult insertRow(const std::string& table, const std::vector<std::string>& columns,
                          const std::vector<Value>& values);
    QueryResult updateRow(const std::string& table, const std::vector<std::string>& columns,
                          const std::vector<Value>& values, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues);
    QueryResult deleteRow(const std::string& table, const std::vector<std::string>& keys,
                          const std::vector<Value>& keyValues);

    static bool validIdent(const std::string& ident);  // rule for new names
};

// Rows offset..offset+limit of "SELECT <columns> FROM <from> [WHERE] [ORDER BY]".
struct Window {
    std::string sql;
    size_t skip = 0;  // rows execute() must drop from the front
};
Window selectWindow(const Db& db, const std::string& columns, const std::string& from,
                    const std::string& where, const std::string& order, int limit, int offset);

class Database : public Db {
public:
    Database() = default;
    ~Database() override;

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Leaves the current database open when the new one cannot be read.
    bool open(const std::string& path, std::string& error, bool readOnly = false);
    void close();
    bool isOpen() const override { return db_ != nullptr; }
    const std::string& path() const override { return path_; }
    std::string product() const override { return "SQLite"; }
    std::string name() const override;

    std::string keyExpr(const std::string& key) const override;
    std::string keyEquals(const std::string& key) const override { return keyExpr(key) + " IS ?"; }

    std::vector<DbObject> listObjects(std::string& error) const override;
    std::vector<ColumnInfo> tableInfo(const std::string& table, std::string& error) const override;
    std::vector<ForeignKey> foreignKeys(const std::string& table) const override;
    std::string createSql(const std::string& name) const override;
    std::vector<std::string> keyColumns(const std::string& table) const override;

    bool createTable(const std::string& name, const std::vector<TableCreateColumn>& columns,
                     std::string& error) override;
    bool dropTable(const std::string& name, std::string& error) override;
    bool renameTable(const std::string& from, const std::string& to, std::string& error) override;
    bool addColumn(const std::string& table, const TableCreateColumn& column, std::string& error) override;
    bool dropColumn(const std::string& table, const std::string& column, std::string& error) override;
    bool renameColumn(const std::string& table, const std::string& from, const std::string& to,
                      std::string& error) override;

    QueryResult execute(const std::string& sql, const std::vector<Value>& binds = {}, int budgetMs = 0,
                        size_t skip = 0) const override;
    QueryResult runScript(const std::string& sql) const override;

    static std::string quoteIdent(const std::string& ident);

private:
    bool ddl(const std::string& sql, std::string& error) const;
    void stepAll(sqlite3_stmt* stmt, QueryResult& result, size_t skip) const;

    sqlite3* db_ = nullptr;
    std::string path_;
};
