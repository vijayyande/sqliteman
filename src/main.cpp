#include "app.h"
#include "db.h"
#include "flavor.h"
#include "themes.h"
#include "query.h"

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <cstdio>
#include <iostream>
#include <string>

#ifdef SQLMAN_ODBC
#include "connect.h"
#include "mongo.h"
int odbcSelfTest();
int serverSelfTest(const std::string& url);
#endif

namespace {

bool interactive() {
#ifdef _WIN32
    return _isatty(0) && _isatty(1);
#else
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
#endif
}

int selfTest() {
    const std::string path = "sqliteman-self-test.sqlite";
    std::remove(path.c_str());
    int failures = 0;
    std::string err;
    auto check = [&](bool ok, const std::string& what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << (err.empty() ? "" : " (" + err + ")") << "\n";
            ++failures;
        }
    };
    {
        Database db;
        check(db.open(path, err), "open");
        TableCreateColumn id{"id", "INTEGER", true, false, false, false, {}};
        TableCreateColumn name{"name", "TEXT", false, true, false, false, {}};
        TableCreateColumn age{"age", "INTEGER", false, false, false, false, "7"};
        check(db.createTable("people", {id, name, age}, err), "create table");

        const auto keys = db.keyColumns("people");
        check(keys.size() == 1 && keys[0] == "rowid", "rowid key");

        check(db.insertRow("people", {"name"}, {Value::text("Ada")}).ok, "insert with default");
        check(db.insertRow("people", {"name", "age"}, {Value::text("NULL"), Value::null()}).ok, "insert null");

        QueryResult r = db.execute("SELECT name, age FROM people ORDER BY id");
        check(r.ok && r.rows.size() == 2, "select");
        if (r.ok && r.rows.size() == 2) {
            check(r.rows[0][1].data == "7", "column default applied");
            check(r.rows[1][0].type == Value::Type::Text, "text NULL stays text");
            check(r.rows[1][1].type == Value::Type::Null, "real NULL stays NULL");
        }

        r = db.updateRow("people", {"name"}, {Value::text("Grace")}, keys, {Value::guess("1")});
        check(r.ok && r.changes == 1, "update");

        Query q;
        q.addTable("people", db.tableInfo("people", err));
        QField field;
        field.column = "name";
        q.fields.push_back(field);
        QFilter filter;
        filter.column = "name";
        filter.op = "starts with";
        filter.value = "Gr";
        q.filters.push_back(filter);
        filter.column = "age";
        filter.op = "BETWEEN";
        filter.value = "100";
        filter.value2 = "200";
        filter.orBefore = true;
        q.filters.push_back(filter);
        std::vector<Value> binds;
        std::string sql = q.sql(db, &binds);
        r = db.execute(sql, binds);
        err = r.error;
        check(r.ok && r.rows.size() == 1 && r.rows[0][0].data == "Grace", "builder filters");
        check(db.execute(q.sql(db, nullptr)).ok, "builder literal SQL");

        q.filters.clear();
        q.fields[0].agg = Agg::Count;
        filter = QFilter{};
        filter.column = "name";
        filter.agg = Agg::Count;
        filter.op = ">";
        filter.value = "1";
        q.filters.push_back(filter);
        binds.clear();
        sql = q.sql(db, &binds);
        r = db.execute(sql, binds);
        err = r.error;
        check(r.ok && r.rows.size() == 1 && r.rows[0][0].data == "2", "builder aggregate");

        err.clear();
        r = db.runScript("CREATE TABLE k(a TEXT PRIMARY KEY) WITHOUT ROWID; INSERT INTO k VALUES('x');");
        check(r.ok && r.changes == 1, "script");
        const auto pk = db.keyColumns("k");
        check(pk.size() == 1 && pk[0] == "a", "primary key of WITHOUT ROWID");
        check(db.deleteRow("k", pk, {Value::text("x")}).changes == 1, "delete");
    }
    std::remove(path.c_str());
    if (failures) {
        return 1;
    }
    std::cout << "self-test ok\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string path;
    if (argc >= 2) {
        const std::string arg = argv[1];
        if (arg == "-h" || arg == "--help") {
#ifdef SQLMAN_ODBC
            std::cout << "dbman - console database manager (SQLite and anything with an ODBC driver)\n"
                         "Usage: dbman [database.sqlite]\n"
                         "       dbman \"Driver={...};Server=...;Database=...\"   (an ODBC connection string)\n"
                         "       dbman postgresql://user@host:5432/db   or   mysql://user@host:3306/db\n"
                         "       dbman redis://host:6379/0   or   mongodb://user@host:27017/db\n"
                         "       dbman --self-test | --self-test-odbc | --self-test-mongo | --self-test-server <url>\n\n"
                         "Passwords are asked for and never stored. Arrow keys navigate. Esc goes back.\n";
#else
            std::cout << "sqliteman - console SQLite manager\n"
                         "Usage: sqliteman [database.sqlite]\n"
                         "       sqliteman --self-test\n\n"
                         "Arrow keys navigate. Esc goes back.\n";
#endif
            return 0;
        }
#ifdef SQLMAN_ODBC
        if (arg == "--self-test-odbc") {
            return odbcSelfTest();
        }
        if (arg == "--self-test-mongo") {
            std::string report;
            const bool ok = mongo::selfTest(report);
            std::cout << report;
            return ok ? 0 : 1;
        }
        if (arg == "--self-test-server" && argc >= 3) {
            return serverSelfTest(argv[2]);  // postgresql://user@host/db or mysql://user@host/db, DBMAN_TEST_PASSWORD
        }
#endif
        if (arg == "--self-test") {
            return selfTest();
        }
        path = arg;
#ifdef SQLMAN_ODBC
        // An ODBC connection string is recognised by its KEY=value pairs.
        if (arg.find('=') != std::string::npos && arg.find(';') != std::string::npos) {
            path = "odbc:" + arg;
        } else if (const std::string spec = specFromUrl(arg); !spec.empty()) {
            path = spec;  // postgresql://user@host/db, mysql://user@host/db
        }
#endif
    }
    if (!interactive()) {
        std::cerr << kAppName << " needs an interactive terminal (or --self-test / --help).\n";
        return 1;
    }
    loadSavedTheme();
    App app(path);
    return app.run();
}
