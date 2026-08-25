#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

struct ColumnInfo {
    int cid = 0;
    std::string name;
    std::string type;
    bool notNull = false;
    std::string defaultValue;
    bool primaryKey = false;
};

struct QueryResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    std::int64_t changes = 0;
    std::int64_t lastInsertId = 0;
};

struct TableCreateColumn {
    std::string name;
    std::string type;
    bool primaryKey = false;
    bool notNull = false;
    bool unique = false;
    std::string defaultValue;
};

class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::string& path, std::string& error);
    void close();
    bool isOpen() const { return db_ != nullptr; }
    const std::string& path() const { return path_; }

    std::vector<std::string> listTables(std::string& error) const;
    std::vector<ColumnInfo> tableInfo(const std::string& table, std::string& error) const;
    bool hasRowId(const std::string& table, std::string& error) const;

    bool createTable(const std::string& name,
                     const std::vector<TableCreateColumn>& columns,
                     std::string& error);
    bool dropTable(const std::string& name, std::string& error);
    bool renameTable(const std::string& from, const std::string& to, std::string& error);
    bool addColumn(const std::string& table, const TableCreateColumn& column, std::string& error);
    bool dropColumn(const std::string& table, const std::string& column, std::string& error);
    bool renameColumn(const std::string& table, const std::string& from, const std::string& to,
                      std::string& error);

    QueryResult selectPaged(const std::string& table,
                            const std::vector<std::string>& columns,
                            const std::string& whereSql,
                            const std::vector<std::string>& whereBinds,
                            const std::string& orderSql,
                            int limit,
                            int offset) const;

    QueryResult insertRow(const std::string& table,
                          const std::vector<std::string>& columns,
                          const std::vector<std::optional<std::string>>& values);

    QueryResult updateRow(const std::string& table,
                          const std::string& whereSql,
                          const std::vector<std::string>& whereBinds,
                          const std::vector<std::string>& columns,
                          const std::vector<std::optional<std::string>>& values);

    QueryResult deleteRows(const std::string& table,
                           const std::string& whereSql,
                           const std::vector<std::string>& whereBinds);

    QueryResult execute(const std::string& sql) const;
    QueryResult execute(const std::string& sql, const std::vector<std::string>& binds) const;

    static std::string quoteIdent(const std::string& ident);
    static bool validIdent(const std::string& ident);

private:
    QueryResult run(const std::string& sql, const std::vector<std::optional<std::string>>& binds,
                    bool bindNulls) const;

    sqlite3* db_ = nullptr;
    std::string path_;
};
