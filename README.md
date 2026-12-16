# sqliteman

A full-screen database manager for the terminal, for Windows 10+ and Linux. Browse for database files, edit rows in dialogs, and build queries visually.

It builds two programs from the same screens:

| Program | Databases | Needs at run time |
| --- | --- | --- |
| `sqliteman` | SQLite files | nothing (one static file) |
| `dbman` | SQLite files, **PostgreSQL**, **MySQL / MariaDB** (built in), anything with an ODBC driver (SQL Server, Oracle, Db2, Access, …), and the NoSQL stores **Redis** and **MongoDB** | the client library of PostgreSQL or MySQL if you use them (`libpq`, `libmariadb`), or the ODBC driver of your database |

## Features

- **Recent files** on the start screen: the last 10 databases (and, in `dbman`, server connections), remembered between runs
- **File browser** with sizes, dates, type-to-search, hidden-file and databases-only filters, drive switching on Windows, and a preview of the tables inside a database
- **Workspace** with a table/view list, structure panel and live data preview
- **Data grid** with sorting, filtering, paging and CSV export
- **One-screen dialogs**: a connection form shows host, port, database, user and password together with a **Test** button (`Ctrl+T`), and creating a table is a single screen with the name and a row per column (type, PK, NOT NULL, UNIQUE, default)
- **Row editor dialog** for editing, inserting and copying rows, with explicit NULL, column defaults and a multi-line editor
- **Visual query builder**: table boxes, joins guessed from foreign keys, column checkboxes, filters with AND/OR, sorting, grouping and aggregates, output names (`AS`), calculated columns, undo/redo, and saved queries, with live SQL and result preview
- **Colour themes**: eight schemes (Midnight, Daylight, Nord, Dracula, Solarized, Amber, Green screen, High contrast) with a live preview; press `t`. The choice is remembered
- **SQL console** with highlighting, multiple statements and history
- Create, rename and drop tables and columns

## Build

SQLite is linked statically. Either compile it from the [amalgamation](https://sqlite.org/download.html) by passing the folder that holds `sqlite3.c` and `sqlite3.h` (needed on Windows), or use the system's `libsqlite3.a` (Linux).

Each platform has a script that builds and self-tests both programs. It first looks for the tools it needs; if any are missing it lists them with the command that installs them and asks before running it. Both scripts can be run any number of times.

### Windows (MinGW-w64)

```powershell
powershell -ExecutionPolicy Bypass -File build-windows.ps1 -SqliteDir C:\path\to\sqlite
```

It needs CMake, Ninja, a MinGW-w64 `g++` and the SQLite amalgamation. The results are `build-windows\sqliteman.exe` and `build-windows\dbman.exe`.

By hand, with the tools on `PATH`:

```powershell
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -S . -B build-windows -DSQLITE_AMALGAMATION_DIR=C:/path/to/sqlite
```

```powershell
cmake --build build-windows
```

The sources also carry MSVC settings, but only MinGW has been built here. Add `-DBUILD_DBMAN=OFF` to build only `sqliteman`.

### Linux

```bash
bash build-linux.sh
```

It knows `apt`, `dnf`, `pacman`, `zypper` and `apk`. On Ubuntu it needs `g++`, `make`, `cmake` and `libsqlite3-dev`, plus `unixodbc-dev` for `dbman`. The results are `build-linux/sqliteman` and `build-linux/dbman`, with the log in `build-linux/build.log`.

The `build/` folder in the repository holds an older Linux build of the previous version.

## Run

```
sqliteman                    start screen
sqliteman data.sqlite        open (or create) a database
sqliteman --self-test        check the database layer
dbman                        start screen with "Connect to a database server…"
dbman postgresql://me@host:5432/db      connect directly (also mysql://, mariadb://)
dbman redis://host:6379/0               browse a Redis server
dbman mongodb://me@host:27017/db        browse a MongoDB server
dbman "Driver={PostgreSQL Unicode};Server=host;Database=db;UID=me"   an ODBC connection string
dbman --self-test-odbc       check the ODBC layer (creates a temporary Access file on Windows)
dbman --self-test-mongo      check the MongoDB codec and login maths against published test vectors
dbman --self-test-server <url>   run the SQL checks against a PostgreSQL or MySQL server (password in DBMAN_TEST_PASSWORD)
```
Passwords in a URL are ignored on purpose; `dbman` asks for them in a masked box.

## Connecting to other databases (dbman)

Choose **Connect to a database server…** (SQL databases) or **Connect to Redis or MongoDB…**. Each type opens one form with every parameter on the screen. `Tab` moves between fields, `Ctrl+T` (or the **Test** button) tries the connection and shows the result or the error in the form, and **Connect** opens it. A saved connection opens the same form with everything filled in except the password.

### PostgreSQL, MySQL and MariaDB (built in)

`dbman` speaks to these through their own client library, which it loads when first needed:

| Database | Library it looks for | Install |
| --- | --- | --- |
| PostgreSQL | `libpq.dll` / `libpq.so.5` | Linux: `libpq5`. Windows: the PostgreSQL `bin` folder or a copy of `libpq.dll` next to `dbman.exe` |
| MySQL, MariaDB | `libmariadb.dll` / `libmariadb.so.3`, else `libmysqlclient` | Linux: `libmariadb3`. Windows: MariaDB Connector/C |

Set `DBMAN_LIBPQ` or `DBMAN_LIBMYSQL` to a full path to use a library elsewhere. MySQL 8 servers that use `caching_sha2_password` need a recent `libmariadb` (3.x) or a user created with `mysql_native_password`. TLS is whatever the client library negotiates.

### ODBC (everything else)

Pick a configured data source (DSN), an installed driver, or type a connection string. For a driver, `dbman` asks for host, port, database and user, and builds the string. You need the ODBC driver installed: for example *ODBC Driver for SQL Server* or Oracle's. On Linux, register drivers with unixODBC (`odbcinst -j`).

### Behaviour for all SQL databases

- Passwords are asked for in a masked box. They are never written to the recent list; reopening a saved connection asks for the password again.
- Rows are edited through the table's primary key. Tables without one, and views, are read-only.
- SQL generation follows the database: quoting, `LIMIT` / `TOP` / `FETCH FIRST`, and column types for new tables. Renaming tables and columns is not available on Access, which has no SQL for it.
- Tables outside the default schema appear as `schema.table`; system schemas are hidden.

### Redis

A key list with filter, and a value view for strings, hashes, lists, sets, sorted sets and streams. You can create, edit, rename and delete keys, set expiry, switch database, and run any command with `:`.

### MongoDB

Collections on the left, documents on the right with the selected one in full below. Documents are edited as JSON in a dialog (`Enter`), inserted (`i`), copied (`c`) and deleted (`Del`). `/` filters with a JSON query such as `{age: {$gt: 30}}`, `s` sorts, `:` runs any command, `d` switches database, `n` creates and `x` drops a collection.

Documents use MongoDB Extended JSON, so every type survives editing: `{"$oid": …}`, `{"$date": "2024-01-31T10:00:00Z"}`, `{"$numberLong": "5"}`, `{"$binary": {…}}`, and so on. Plain whole numbers are 32-bit (or 64-bit when large); write `{"$numberLong": "5"}` for a 64-bit one. Decimal128 values are kept as `{"$numberDecimal128Raw": "<32 hex digits>"}`.

Limits: MongoDB 3.6 or newer; login with SCRAM-SHA-256 (the default for users created on 4.0+; SCRAM-SHA-1, X.509 and LDAP users cannot log in); **no TLS**, so it cannot reach servers that require TLS such as Atlas. Documents are shown 100 to a page.

### What has been tested

- **Access (ODBC):** end to end.
- **MySQL 8.4 (built-in driver):** the SQL checks and the screens, against a local server.
- **Redis 5:** the screens, against a local server.
- **One-screen forms:** the new-table dialog, and the connection form with PostgreSQL (no server) and MongoDB (test server). The MySQL, Redis and ODBC versions of the form have not been run since it replaced the old prompts.
- **MongoDB:** the codec, hashing and login maths against published test vectors, and the screens against a test server written independently of this code. **Not yet tried against a real MongoDB.**
- **PostgreSQL:** the library loads and reports connection errors, but **no PostgreSQL server was available**, so the query path is untested.
- **Linux:** not built or run yet.

Use a terminal with 256 colours and a font with box-drawing characters (Windows Terminal works well).

## Keys

`Esc` goes back and arrows move everywhere. Each screen lists its keys on the bottom line.

| Screen | Keys |
| --- | --- |
| Start screen | `Enter` open · `1`–`9` open a recent file · `Del` remove it from the list · `t` theme |
| File browser | `Enter` open · `←` parent · type to search · `F2` only databases · `F3` hidden · `F4` go to path · `F5` new database |
| Workspace | `Enter` data · `v` query builder · `:` SQL · `n` new table · `s` structure · `F2` rename · `Del` drop · `o` open |
| Data grid | `Enter` edit row · `c` edit cell · `i` insert · `y` copy row · `Del` delete · `/` filter · `s` sort · `x` CSV |
| Connection form | `Tab` next field · `Ctrl+T` test · `Enter` on Connect · `Esc` cancel |
| New table | `Tab` next cell · `Space` toggle PK / NN / UQ · `Enter` on Type picks a type · `Ins` or `Ctrl+N` add column · `Ctrl+D` remove column · `Ctrl+S` create |
| Row dialog | `Ctrl+S` save · `Ctrl+N` NULL · `Ctrl+D` default (insert) · `Ctrl+R` revert (edit) · `Ctrl+E` big editor |
| Query builder | `a` add table · `Space` show column · `*` all columns · `f` filter · `s` sort · `g` aggregate · `n` output name · `m` calculated column · `j` join · `z` / `y` undo / redo · `w` save · `o` open saved · `Tab` pane · `F5` run · `e` to console · `F1` help |
| Themes | `t` on the start screen or workspace · `↑↓` preview · `Enter` keep · `Esc` cancel |
| SQL console | `F5` or `Ctrl+R` run · `Tab` switch · `Ctrl+P` / `Ctrl+N` history · `Ctrl+O` CSV |

## Behaviour worth knowing

- Settings live in `%APPDATA%\sqliteman\` on Windows and `~/.config/sqliteman/` on Linux: `recent.txt` (recent list), `theme.txt` and `queries.txt` (saved query builder designs).
- NULL, empty text and the text `NULL` are different values. Press `Ctrl+N` for NULL.
- Saving a row writes only the columns you changed.
- BLOB values are shown by size and are read-only.
- Rows in views, and in tables without a rowid or primary key, are read-only.
- Grids show 200 rows per page; query results are capped at 10,000 rows.
- The SQL console runs whatever you type, without confirmation.
- Query history and the query being built last until you quit; save a design with `w` to keep it.
- The query builder covers `SELECT` with joins; subqueries and unions need the SQL console.

## Layout

```
src/main.cpp          command line and self-test
src/app.cpp           screens
src/tui.cpp           terminal layer (Linux and Windows)
src/widgets.cpp       dialogs, row editor, data grid
src/filebrowser.cpp   file browser
src/recent.cpp        recent files list
src/query.cpp         query model and SQL generation
src/querybuilder.cpp  visual query builder
src/tabledialog.cpp   one-screen table / column definition dialog
src/theme.cpp         colour themes
src/db.cpp            database interface and SQLite access
src/odbc.cpp          ODBC access (dbman)
src/connect.cpp       connection dialog (dbman)
src/odbctest.cpp      ODBC self-test (dbman)
src/serverdb.cpp      PostgreSQL and MySQL catalog and SQL (dbman)
src/pgdb.cpp, mydb.cpp, dynlib.cpp   the two client libraries, loaded at run time (dbman)
src/net.cpp, redis.cpp, nosqlui.cpp  sockets, Redis client and browser (dbman)
src/mongo.cpp, mongoui.cpp           MongoDB: BSON, JSON, wire protocol, SCRAM login, browser (dbman)
```

## License

Apache 2.
