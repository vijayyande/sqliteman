#include "app.h"
#include "db.h"

#include <cstdio>
#include <iostream>
#include <string>
#include <unistd.h>

namespace {

int selfTest() {
    const std::string path = "sqliteman-self-test.sqlite";
    std::remove(path.c_str());
    Database db;
    std::string err;
    if (!db.open(path, err)) {
        std::cerr << "open: " << err << "\n";
        return 1;
    }
    TableCreateColumn id{"id", "INTEGER", true, false, false, {}};
    TableCreateColumn name{"name", "TEXT", false, true, false, {}};
    if (!db.createTable("people", {id, name}, err)) {
        std::cerr << "create: " << err << "\n";
        return 1;
    }
    auto ins = db.insertRow("people", {"name"}, {std::optional<std::string>{"Ada"}});
    if (!ins.ok) {
        std::cerr << "insert: " << ins.error << "\n";
        return 1;
    }
    auto sel = db.selectPaged("people", {"id", "name"}, {}, {}, "id", 10, 0);
    if (!sel.ok || sel.rows.size() != 1 || sel.rows[0][1] != "Ada") {
        std::cerr << "select failed\n";
        return 1;
    }
    auto upd = db.updateRow("people", "id=?", {"1"}, {"name"}, {std::optional<std::string>{"Grace"}});
    if (!upd.ok) {
        std::cerr << "update: " << upd.error << "\n";
        return 1;
    }
    std::string whereSql = Database::quoteIdent("name") + " LIKE ?";
    auto q = db.execute("SELECT name FROM people WHERE " + whereSql, {"G%"});
    if (!q.ok || q.rows.empty() || q.rows[0][0] != "Grace") {
        std::cerr << "query builder bind failed\n";
        return 1;
    }
    db.close();
    std::remove(path.c_str());
    std::cout << "self-test ok\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string path;
    if (argc >= 2) {
        const std::string arg = argv[1];
        if (arg == "-h" || arg == "--help") {
            std::cout << "sqliteman — console SQLite manager\n"
                         "Usage: sqliteman [database.sqlite]\n"
                         "       sqliteman --self-test\n\n"
                         "Arrow keys navigate menus. Esc goes back.\n";
            return 0;
        }
        if (arg == "--self-test") {
            return selfTest();
        }
        path = arg;
    }
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        std::cerr << "sqliteman needs an interactive terminal (or --self-test / --help).\n";
        return 1;
    }
    App app(path);
    return app.run();
}
