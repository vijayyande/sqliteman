#pragma once

#include "db.h"
#include "tui.h"

#include <string>
#include <vector>

class App {
public:
    explicit App(std::string initialPath);
    int run();

private:
    void mainMenu();
    void openDatabase();
    void tableList();
    void tableActions(const std::string& table);
    void createTableWizard();
    void editTable(const std::string& table);
    void browseRows(const std::string& table);
    void insertRow(const std::string& table);
    void editSelectedRow(const std::string& table, const QueryResult& page, int rowIndex,
                         bool usesRowId);
    void deleteSelectedRow(const std::string& table, const QueryResult& page, int rowIndex,
                           bool usesRowId);
    void queryBuilder();
    void sqlConsole();
    void showResult(const QueryResult& result, const std::string& title);

    std::string rowWhere(const std::string& table, const QueryResult& page, int rowIndex,
                         bool usesRowId, std::vector<std::string>& binds) const;

    Tui tui_;
    Database db_;
    std::string pendingPath_;
};
