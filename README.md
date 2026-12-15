# sqliteman

A full-screen database manager for the terminal, for Windows 10+ and Linux. Browse for database files, edit rows in dialogs, and build queries visually.

It builds two programs from the same screens:

| Program | Databases | Needs at run time |
| --- | --- | --- |
| `sqliteman` | SQLite files | nothing (one static file) |
| `dbman` | SQLite files **and** anything with an ODBC driver: PostgreSQL, MySQL/MariaDB, SQL Server, Oracle, Db2, Access, … | the ODBC driver of your database (built into Windows; unixODBC on Linux) |

## Features

- **Recent files** on the start screen: the last 10 databases (and, in `dbman`, server connections), remembered between runs
- **File browser** with sizes, dates, type-to-search, hidden-file and databases-only filters, drive switching on Windows, and a preview of the tables inside a database
- **Workspace** with a table/view list, structure panel and live data preview
- **Data grid** with sorting, filtering, paging and CSV export
- **Row editor dialog** for editing, inserting and copying rows, with explicit NULL, column defaults and a multi-line editor
- **Visual query builder**: table boxes, joins guessed from foreign keys, column checkboxes, filters with AND/OR, sorting, grouping and aggregates, with live SQL and result preview
- **SQL console** with highlighting, multiple statements and history
- Create, rename and drop tables and columns

## Build

SQLite is linked statically. Either compile it from the [amalgamation](https://sqlite.org/download.html) by passing the folder that holds `sqlite3.c` and `sqlite3.h` (needed on Windows), or use the system's `libsqlite3.a` (Linux).

### Windows (MinGW-w64)

With `gcc`, `g++` and `ninja` on `PATH`:

```powershell
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -S . -B build-windows -DSQLITE_AMALGAMATION_DIR=C:/path/to/sqlite
```

```powershell
cmake --build build-windows
```

The results are `build-windows\sqliteman.exe` and `build-windows\dbman.exe`. Visual Studio's compiler also works. Add `-DBUILD_DBMAN=OFF` to build only `sqliteman`.

### Linux

```bash
sudo apt install build-essential cmake libsqlite3-dev unixodbc-dev
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux
```

`dbman` is only built when `unixodbc-dev` is installed. Or run `bash build-linux.sh`, which builds, self-tests and writes `build-linux/build.log`.

The `build/` folder in the repository holds an older Linux build of the previous version.

## Run

```
sqliteman                    start screen
sqliteman data.sqlite        open (or create) a database
sqliteman --self-test        check the database layer
dbman                        start screen with "Connect to a database server…"
dbman "Driver={PostgreSQL Unicode};Server=host;Database=db;UID=me"   connect directly
dbman --self-test-odbc       check the ODBC layer (creates a temporary Access file on Windows)
```

## Connecting to other databases (dbman)

Choose **Connect to a database server…** and pick a configured data source (DSN), an installed driver, or type a connection string. For a driver, `dbman` asks for host, port, database and user, and builds the string.

- You need the ODBC driver of your database installed: for example *PostgreSQL Unicode*, *MySQL ODBC*, *ODBC Driver for SQL Server*, or Oracle's. On Linux, register drivers with unixODBC (`odbcinst -j`).
- Passwords are asked for in a masked box. They are never written to the recent list; reopening a saved connection asks for the password again.
- Rows are edited through the table's primary key. Tables without one, and views, are read-only.
- SQL generation follows the database: quoting, `LIMIT` / `TOP` / `FETCH FIRST`, and column types for new tables. Renaming tables and columns is not available on Access, which has no SQL for it.
- Tables outside the default schema appear as `schema.table`; system schemas are hidden.
- Tested here only against Microsoft Access through its ODBC driver. The other databases follow the ODBC standard and are untested.

Use a terminal with 256 colours and a font with box-drawing characters (Windows Terminal works well).

## Keys

`Esc` goes back and arrows move everywhere. Each screen lists its keys on the bottom line.

| Screen | Keys |
| --- | --- |
| Start screen | `Enter` open · `1`–`9` open a recent file · `Del` remove it from the list |
| File browser | `Enter` open · `←` parent · type to search · `F2` only databases · `F3` hidden · `F4` go to path · `F5` new database |
| Workspace | `Enter` data · `v` query builder · `:` SQL · `n` new table · `s` structure · `F2` rename · `Del` drop · `o` open |
| Data grid | `Enter` edit row · `c` edit cell · `i` insert · `y` copy row · `Del` delete · `/` filter · `s` sort · `x` CSV |
| Row dialog | `Ctrl+S` save · `Ctrl+N` NULL · `Ctrl+D` default (insert) · `Ctrl+R` revert (edit) · `Ctrl+E` big editor |
| Query builder | `a` add table · `Space` show column · `f` filter · `s` sort · `g` aggregate · `j` join · `Tab` pane · `F5` run · `e` to console · `F1` help |
| SQL console | `F5` or `Ctrl+R` run · `Tab` switch · `Ctrl+P` / `Ctrl+N` history · `Ctrl+O` CSV |

## Behaviour worth knowing

- The recent list is stored in `%APPDATA%\sqliteman\recent.txt` on Windows and `~/.config/sqliteman/recent.txt` on Linux.
- NULL, empty text and the text `NULL` are different values. Press `Ctrl+N` for NULL.
- Saving a row writes only the columns you changed.
- BLOB values are shown by size and are read-only.
- Rows in views, and in tables without a rowid or primary key, are read-only.
- Grids show 200 rows per page; query results are capped at 10,000 rows.
- The SQL console runs whatever you type, without confirmation.
- Query history and the built query last until you quit.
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
src/db.cpp            database interface and SQLite access
src/odbc.cpp          ODBC access (dbman)
src/connect.cpp       connection dialog (dbman)
src/odbctest.cpp      ODBC self-test (dbman)
```

## License

Apache 2.
