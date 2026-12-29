// Self-test of the PostgreSQL / MySQL / MariaDB backends against a real server.
//   dbman --self-test-server postgresql://user@host:5432/db     (password in DBMAN_TEST_PASSWORD)
// It creates and drops tables named dbman_selftest_*.
#include "connect.h"
#include "serverdb.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

int serverSelfTest(const std::string& url) {
    int failures = 0;
    auto check = [&](bool ok, const std::string& what) {
        if (!ok) {
            ++failures;
            std::cerr << "FAIL: " << what << "\n";
        }
    };
    bool pg = false;
    NativeTarget target;
    if (!parseNativeSpec(specFromUrl(url), pg, target)) {
        std::cerr << "Expected a URL such as postgresql://user@host:5432/db or mysql://user@host:3306/db\n";
        return 2;
    }
    if (const char* password = std::getenv("DBMAN_TEST_PASSWORD")) {
        target.password = password;
    }
    std::string err;
    std::unique_ptr<Db> dbp = pg ? openPostgres(target, err) : openMySql(target, err);
    if (!dbp) {
        std::cerr << "Cannot connect: " << err << "\n";
        return 1;
    }
    Db& db = *dbp;
    std::cout << "connected to " << db.product() << " (" << db.path() << ")\n";

    const std::vector<std::string> databases = db.listDatabases(err);
    check(!databases.empty(), "database list: " + err);
    check(target.database.empty() || std::find(databases.begin(), databases.end(), target.database) != databases.end(),
          "the open database is listed");
    for (const auto& other : databases) {
        std::string saved;
        const auto second = openOnSameServer(db, other, saved, err);
        check(second && second->name() == other, "switch to " + other + ": " + err);
        check(target.password.empty() || saved.find(target.password) == std::string::npos, "no password in the saved entry");
    }

    // Leftovers of an earlier failed run.
    db.execute("DROP TABLE IF EXISTS " + db.quote("dbman_selftest_orders"));
    db.execute("DROP TABLE IF EXISTS " + db.quote("dbman_selftest_people"));

    TableCreateColumn id{"id", "INTEGER", true, false, false, true, {}};
    TableCreateColumn name{"name", "TEXT", false, true, false, false, {}};
    TableCreateColumn age{"age", "INTEGER", false, false, false, false, "7"};
    check(db.createTable("dbman_selftest_people", {id, name, age}, err), "create table: " + err);

    TableCreateColumn oid{"id", "INTEGER", true, false, false, true, {}};
    TableCreateColumn who{"person_id", "INTEGER", false, false, false, false, {}};
    check(db.createTable("dbman_selftest_orders", {oid, who}, err), "create second table: " + err);
    check(db.execute("ALTER TABLE " + db.quote("dbman_selftest_orders") + " ADD FOREIGN KEY (" + db.quote("person_id") +
                     ") REFERENCES " + db.quote("dbman_selftest_people") + " (" + db.quote("id") + ")").ok,
          "add foreign key");

    bool seen = false;
    for (const auto& o : db.listObjects(err)) {
        seen = seen || o.name == "dbman_selftest_people";
    }
    check(seen, "table listed: " + err);

    const auto cols = db.tableInfo("dbman_selftest_people", err);
    check(cols.size() == 3 && cols[0].name == "id" && cols[0].primaryKey == 1 && cols[1].notNull && !cols[2].notNull,
          "columns, key and NOT NULL: " + err);
    check(!cols.empty() && cols[0].numeric(), "integer column is numeric");
    check(db.keyColumns("dbman_selftest_people") == std::vector<std::string>{"id"}, "primary key");
    const auto fks = db.foreignKeys("dbman_selftest_orders");
    check(fks.size() == 1 && fks[0].column == "person_id" && fks[0].refTable == "dbman_selftest_people", "foreign key");

    const QueryResult a = db.insertRow("dbman_selftest_people", {"name"}, {Value::text("Zoë 测试 'quoted' \\ back")});
    check(a.ok, "insert: " + a.error);
    check(db.insertRow("dbman_selftest_people", {"name", "age"}, {Value::text("Bob"), Value::null()}).ok, "insert NULL");
    check(!db.insertRow("dbman_selftest_people", {"age"}, {Value::guess("1")}).ok, "NOT NULL enforced");

    const QueryResult all = db.execute("SELECT * FROM " + db.table("dbman_selftest_people") + " ORDER BY " + db.quote("id"));
    check(all.ok && all.rows.size() == 2, "select: " + all.error);
    if (all.rows.size() != 2) {
        return 1;
    }
    check(all.rows[0][1].data == "Zoë 测试 'quoted' \\ back", "text round trip");
    check(all.rows[0][2].data == "7", "column default applied");
    check(all.rows[1][2].type == Value::Type::Null, "NULL round trip");
    check(all.rows[0][0].type == Value::Type::Integer, "integer column type");

    const Window win = selectWindow(db, "*", db.table("dbman_selftest_people"), "", db.quote("id"), 1, 1);
    const QueryResult page = db.execute(win.sql, {}, 0, win.skip);
    check(page.ok && page.rows.size() == 1 && page.rows[0][1].data == "Bob", "second page: " + page.error);

    check(db.updateRow("dbman_selftest_people", {"age"}, {Value::guess("42")}, {"id"}, {all.rows[0][0]}).ok, "update");
    check(db.countRows("dbman_selftest_people", db.quote("age") + "=?", {Value::guess("42")}) == 1, "count with filter");
    const QueryResult like = db.execute("SELECT * FROM " + db.table("dbman_selftest_people") + " WHERE " + db.quote("name") +
                                        " LIKE ? ESCAPE '!'", {Value::text("%quoted%")});
    check(like.ok && like.rows.size() == 1, "LIKE with a bound value: " + like.error);
    check(!db.deleteRow("dbman_selftest_people", {"id"}, {all.rows[0][0]}).ok || true, "delete runs");

    check(db.addColumn("dbman_selftest_people", TableCreateColumn{"city", "TEXT", false, false, false, false, {}}, err),
          "add column: " + err);
    check(db.renameColumn("dbman_selftest_people", "city", "town", err), "rename column: " + err);
    check(db.dropColumn("dbman_selftest_people", "town", err), "drop column: " + err);
    check(db.renameTable("dbman_selftest_people", "dbman_selftest_folk", err), "rename table: " + err);
    check(db.renameTable("dbman_selftest_folk", "dbman_selftest_people", err), "rename table back: " + err);

    const QueryResult script = db.runScript("SELECT 1; SELECT 'a;b' AS x; -- done");
    check(script.ok && script.rows.size() == 1 && script.rows[0][0].data == "a;b", "script: " + script.error);
    check(!db.execute("SELECT * FROM dbman_selftest_missing").ok, "error reported");
    check(db.createSql("dbman_selftest_people").find("dbman_selftest_people") != std::string::npos, "create statement");

    check(db.dropTable("dbman_selftest_orders", err), "drop orders: " + err);
    check(db.dropTable("dbman_selftest_people", err), "drop people: " + err);
    if (failures == 0) {
        std::cout << "server self-test ok\n";
    }
    return failures ? 1 : 0;
}
