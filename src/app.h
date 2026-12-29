#pragma once

#include "db.h"
#include "querybuilder.h"
#include "tui.h"
#include "widgets.h"

#include <memory>
#include <string>
#include <vector>

// One open tab: a table's rows, an SQL console or a query builder. It keeps its
// state while another tab is shown. The list of tables is not one of these; it
// is always there, as the first entry of the tab bar.
struct AppTab {
    enum class Kind { Table, Sql, Builder };
    Kind kind = Kind::Table;
    std::string title;  // the table's name for Kind::Table
    Grid grid;

    // Kind::Table
    int offset = 0;
    int sortCol = -1;
    bool sortDesc = false;
    std::string filterColumn;
    std::string filterOp = "contains";
    std::string filterValue;
    std::string filterValue2;

    // Kind::Sql
    TextBuffer editor;
    QueryResult result;
    std::string status = "Write SQL above and press F5.";
    bool failed = false;
    bool inResults = false;
    size_t historyPos = 0;

    // Kind::Builder
    QueryBuilderState builder;
};

class App {
public:
    explicit App(std::string initialPath);
    int run();

private:
    bool openPath(const std::string& path);
    bool adopt(std::unique_ptr<Db> db, const std::string& recentEntry);
    bool connectServer();
    void connectNoSql(const std::string& spec);
    bool openConnection(const std::string& connectionString);
    std::vector<std::string> recentEntries() const;
    bool chooseDatabase();
    bool chooseOnServer();  // another database of the connected server
    bool home();       // false means quit
    void workspace();   // runs the tabs; returns when the user goes back to the home screen
    bool objectList();  // the first tab; false to leave the workspace

    // Tabs. A screen passes every key to tabKey() first and returns at once when that is true: another
    // tab was chosen, or its own was closed and no longer exists.
    bool tabKey(const KeyEvent& k);
    bool newTabMenu();
    bool closeTab();
    void openTable(const std::string& table);
    void openSql(const std::string& text);
    void openBuilder();
    bool showLast(AppTab::Kind kind);
    void showTabs();

    void browseRows(AppTab& tab);
    void queryBuilder(AppTab& tab);
    void sqlConsole(AppTab& tab);
    void rowEditor(const std::string& table, const std::vector<std::string>& keys,
                   const std::vector<std::string>& pageColumns, const std::vector<Value>* row, bool inserting);
    void createTableWizard();
    bool askColumn(TableCreateColumn& col, bool forNewTable);
    void editStructure(const std::string& table);
    void exportCsv(const std::string& suggestedName, const std::string& sql, const std::vector<Value>& binds);

    Tui tui_;
    std::unique_ptr<Db> db_ = std::make_unique<Database>();
    std::vector<std::unique_ptr<AppTab>> tabs_;
    int active_ = 0;     // 0 is the list of tables, n is tabs_[n - 1]
    int sqlCount_ = 0;   // numbers the titles of new tabs
    int buildCount_ = 0;
    int listSel_ = 0;
    int listScroll_ = 0;
    std::string pendingPath_;
    std::vector<std::string> history_;
};
