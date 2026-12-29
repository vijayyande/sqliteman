// Self-test of the ODBC backend. On Windows it builds a throw-away Access
// database; elsewhere only the parts that need no server are checked.
#include "odbc.h"

#ifdef _WIN32
#include <windows.h>
#include <odbcinst.h>
#endif

#include <cstdio>
#include <iostream>
#include <string>

#ifdef _WIN32
namespace {
const wchar_t kAccessDriver[] = L"Microsoft Access Driver (*.mdb, *.accdb)";
}
#endif

int odbcSelfTest() {
    int failures = 0;
    auto check = [&](bool ok, const std::string& what) {
        if (!ok) {
            ++failures;
            std::cerr << "FAIL: " << what << "\n";
        }
    };

    const auto parts = OdbcDatabase::splitStatements("select 'a;b'; -- x;y\n insert into t values (1); /* ; */ ;");
    check(parts.size() == 2 && parts[0] == "select 'a;b'" && parts[1].rfind("insert into t", 0) == 0,
          "script splitting respects quotes and comments");

#ifdef _WIN32
    const std::string file = "dbman-self-test.accdb";
    std::remove(file.c_str());
    char full[MAX_PATH];
    GetFullPathNameA(file.c_str(), MAX_PATH, full, nullptr);
    std::wstring attrs = L"CREATE_DBV12=" + std::wstring(full, full + std::string(full).size());
    attrs.push_back(L'\0');
    attrs.push_back(L'\0');
    if (!SQLConfigDataSourceW(nullptr, ODBC_ADD_DSN, kAccessDriver, attrs.c_str())) {
        std::cout << "Access driver not available; ODBC backend not exercised.\n";
        return failures ? 1 : 0;
    }

    {
        OdbcDatabase db;
        std::string err;
        check(db.open(std::string("Driver={Microsoft Access Driver (*.mdb, *.accdb)};DBQ=") + full + ";", err), "connect: " + err);
        if (!db.isOpen()) {
            return 1;
        }
        check(db.product().find("ccess") != std::string::npos || db.product().find("CCESS") != std::string::npos, "product name: " + db.product());

        TableCreateColumn id{"id", "INTEGER", true, false, false, true, {}};
        TableCreateColumn name{"name", "TEXT", false, true, false, false, {}};
        TableCreateColumn age{"age", "INTEGER", false, false, false, false, {}};
        check(db.createTable("people", {id, name, age}, err), "create table: " + err);

        bool seen = false;
        for (const auto& o : db.listObjects(err)) {
            seen = seen || o.name == "people";
        }
        check(seen, "table listed");
        const auto cols = db.tableInfo("people", err);
        check(cols.size() == 3 && cols[0].name == "id" && cols[0].primaryKey == 1 && cols[1].name == "name", "columns and key: " + err);
        const auto keys = db.keyColumns("people");
        check(keys == std::vector<std::string>{"id"}, "primary key, found " + std::to_string(keys.size()));

        const QueryResult ins = db.insertRow("people", {"name", "age"}, {Value::text("Zoë 测试"), Value::guess("41")});
        check(ins.ok, "insert: " + ins.error);
        check(db.insertRow("people", {"name", "age"}, {Value::text("Bob"), Value::null()}).ok, "insert with NULL");
        const bool nullName = db.insertRow("people", {"name"}, {Value::null()}).ok;
        check(!nullName, "NOT NULL is enforced");
        db.execute("DELETE FROM " + db.table("people") + " WHERE " + db.quote("name") + " IS NULL");
        const QueryResult all = db.execute("SELECT * FROM " + db.table("people") + " ORDER BY " + db.quote("id"));
        check(all.ok && all.rows.size() == 2, "select: " + all.error);
        if (all.rows.size() != 2) {
            return 1;
        }
        if (all.rows.size() == 2) {
            check(all.rows[0][1].data == "Zoë 测试", "Unicode round trip");
            check(all.rows[1][2].type == Value::Type::Null, "NULL round trip");
        }

        const Window win = selectWindow(db, "*", db.table("people"), "", db.quote("id"), 1, 1);
        const QueryResult page = db.execute(win.sql, {}, 0, win.skip);
        check(page.ok && page.rows.size() == 1 && page.rows[0][1].data == "Bob", "second page: " + page.error);

        check(db.updateRow("people", {"age"}, {Value::guess("42")}, {"id"}, {all.rows[0][0]}).ok, "update");
        check(db.countRows("people", db.quote("age") + "=?", {Value::guess("42")}) == 1, "count with filter");
        check(db.addColumn("people", TableCreateColumn{"city", "TEXT", false, false, false, false, {}}, err), "add column: " + err);
        check(db.deleteRow("people", {"id"}, {all.rows[1][0]}).ok, "delete");
        check(db.countRows("people", "", {}) == 1, "count after delete");
        check(!db.execute("SELECT * FROM missing_table").ok, "error reported");
        check(db.dropTable("people", err), "drop table: " + err);
    }
    std::remove(file.c_str());
#else
    std::cout << "No test database available here; only script splitting was checked.\n";
#endif
    if (failures == 0) {
        std::cout << "odbc self-test ok\n";
    }
    return failures ? 1 : 0;
}
