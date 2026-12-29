#pragma once

#include "db.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Where a server database lives. The password is kept in memory only, never saved.
struct NativeTarget {
    std::string host = "localhost";
    std::string port;
    std::string database;
    std::string user;
    std::string password;
};

// Replaces every ? that is outside quotes and comments; `replacement` gets the
// 0-based number of the placeholder.
std::string rewritePlaceholders(const std::string& sql, const std::function<std::string(size_t)>& replacement,
                                bool backslashEscapes = false);

// A server database reached through its own client library (PostgreSQL,
// MySQL, MariaDB). The catalog comes from information_schema; subclasses only
// connect and run statements.
class ServerDb : public Db {
public:
    enum class Kind { Postgres, MySql };

    bool isOpen() const override { return connected(); }
    const std::string& path() const override { return label_; }
    std::string product() const override { return dbms_ + (version_.empty() ? "" : " " + version_); }
    std::string name() const override { return databaseName_.empty() ? dbms_ : databaseName_; }

    bool hasDatabaseList() const override { return true; }
    std::vector<std::string> listDatabases(std::string& error) const override;
    Kind kind() const { return kind_; }
    const NativeTarget& target() const { return target_; }  // how this connection was made

    std::string quote(const std::string& ident) const override;
    std::string table(const std::string& name) const override;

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
                        size_t skip = 0) const override {
        return run(sql, binds, budgetMs, skip);
    }
    QueryResult runScript(const std::string& sql) const override;

protected:
    explicit ServerDb(Kind kind) : kind_(kind) {}

    virtual bool connected() const = 0;
    // Runs one statement; ? marks a bound value.
    virtual QueryResult run(const std::string& sql, const std::vector<Value>& binds, int budgetMs,
                            size_t skip) const = 0;
    // Called by a subclass right after it connected.
    void identify(const std::string& dbms, const std::string& version, const std::string& host,
                  const std::string& database, const std::string& defaultSchema);

    Kind kind_;
    NativeTarget target_;

private:
    struct Source {
        std::string schema;
        std::string name;
        bool isView = false;
    };
    Source lookup(const std::string& displayName) const;
    bool ddl(const std::string& sql, std::string& error) const;
    std::string columnDefinition(const TableCreateColumn& c) const;
    std::string sqlType(const std::string& type, bool key) const;

    std::string label_;
    std::string dbms_;
    std::string version_;
    std::string databaseName_;
    std::string defaultSchema_;
    mutable std::map<std::string, Source> tables_;
    mutable bool listed_ = false;
};

// Both return null and set `error` when the client library is missing or the
// connection fails.
std::unique_ptr<Db> openPostgres(const NativeTarget& target, std::string& error);
std::unique_ptr<Db> openMySql(const NativeTarget& target, std::string& error);

// Quoted-string and comment aware split of a script into statements.
// Backslash escapes are honoured for MySQL.
std::vector<std::string> splitSqlScript(const std::string& script, bool backslashEscapes);
