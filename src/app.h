#pragma once

#include "db.h"
#include "query.h"
#include "tui.h"
#include "widgets.h"

#include <string>
#include <vector>

class App {
public:
    explicit App(std::string initialPath);
    int run();

private:
    bool openPath(const std::string& path);
    bool chooseDatabase();
    bool home();       // false means quit
    void workspace();  // returns when the user goes back to the home screen
    void browseRows(const std::string& table);
    void rowEditor(const std::string& table, const std::vector<std::string>& keys,
                   const std::vector<std::string>& pageColumns, const std::vector<Value>* row, bool inserting);
    void createTableWizard();
    bool askColumn(TableCreateColumn& col, bool forNewTable);
    void editStructure(const std::string& table);
    void queryBuilder();
    void sqlConsole(const std::string& initial);
    void exportCsv(const std::string& suggestedName, const std::string& sql, const std::vector<Value>& binds);

    Tui tui_;
    Database db_;
    Query query_;
    std::string pendingPath_;
    std::string console_;
    std::vector<std::string> history_;
};
