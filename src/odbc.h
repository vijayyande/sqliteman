#pragma once

#include "db.h"

#include <map>
#include <string>
#include <vector>

struct OdbcSource {
    std::string name;
    std::string description;
};

// Any database that has an ODBC driver: PostgreSQL, MySQL/MariaDB, SQL Server,
// Oracle, Db2, Access and more. Tables are edited through their primary key.
class OdbcDatabase : public Db {
public:
    OdbcDatabase() = default;
    ~OdbcDatabase() override;

    OdbcDatabase(const OdbcDatabase&) = delete;
    OdbcDatabase& operator=(const OdbcDatabase&) = delete;

    bool open(const std::string& connectionString, std::string& error);
    void close();

    static std::vector<OdbcSource> dataSources();  // configured DSNs
    static std::vector<OdbcSource> drivers();      // installed drivers

    bool isOpen() const override { return dbc_ != nullptr; }
    const std::string& path() const override { return label_; }
    std::string product() const override { return dbms_ + (version_.empty() ? "" : " " + version_); }
    std::string name() const override;

    bool hasDatabaseList() const override {
        return dialect_ == Dialect::SqlServer || dialect_ == Dialect::MySql || dialect_ == Dialect::Postgres;
    }
    std::vector<std::string> listDatabases(std::string& error) const override;
    const std::string& connectionString() const { return connection_; }  // with the password: memory only

    std::string quote(const std::string& ident) const override;
    std::string table(const std::string& name) const override;
    LimitStyle limitStyle() const override;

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

    // Splits a script at semicolons that are not inside quotes or comments.
    static std::vector<std::string> splitStatements(const std::string& script);

private:
    enum class Dialect { Generic, Postgres, MySql, SqlServer, Oracle, Db2, Access, Firebird };

    struct Source {
        std::string schema;
        std::string name;
        bool isView = false;
    };

    std::string info(unsigned short what) const;
    Source lookup(const std::string& displayName) const;
    std::string displayFor(const std::string& schema, const std::string& name) const;
    std::string sqlType(const std::string& type, bool key) const;
    std::string columnDefinition(const TableCreateColumn& c, bool inCreate) const;
    bool ddl(const std::string& sql, std::string& error) const;

    void* env_ = nullptr;
    void* dbc_ = nullptr;
    std::string connection_;
    std::string label_;
    std::string dbms_;
    std::string version_;
    std::string quote_ = "\"";
    std::string dbName_;
    std::string server_;
    std::string escape_ = "\\";   // escapes _ and % in catalog name patterns
    std::string defaultSchema_;  // tables in it are shown without the schema prefix
    Dialect dialect_ = Dialect::Generic;
    mutable std::map<std::string, Source> tables_;
    mutable bool listed_ = false;
};
