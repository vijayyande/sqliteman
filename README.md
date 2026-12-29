# sqliteman  and dbman

Console SQLite manager with keyboard-driven menus. Open or create a database, design tables, browse and edit rows in a scrolling form, build `SELECT` queries visually, or run SQL by hand.

It needs a real terminal (TTY). Arrow keys, Enter, and Esc are the main controls.

## Features

- Open an existing SQLite file, or create one if the path does not exist
- List, create, rename, and drop tables
- Edit table structure: add, rename, and drop columns
- Browse rows in a paged grid (scroll columns when the table is wide)
- Insert and edit rows in a single scrolling form that shows every column
- Delete a highlighted row (with confirmation)
- Visual query builder: columns, `WHERE`, `ORDER BY`, `LIMIT`, SQL preview, run
- SQL console for arbitrary statements
- Bound parameters for row changes and query-builder filters (values are not concatenated into SQL)

<img width="1856" height="919" alt="image" src="https://github.com/user-attachments/assets/94726aea-ccbb-4799-8186-aefa3afc930f" />

<img width="1857" height="918" alt="image" src="https://github.com/user-attachments/assets/73ae28cb-37df-4f88-8cae-e51ec0a9ce6d" />

<img width="1857" height="917" alt="image" src="https://github.com/user-attachments/assets/8d370799-59e0-4e78-8dc1-f7503fa5fafa" />


## Requirements

- Linux (or another Unix-like system) with an interactive terminal
- CMake 3.16 or newer
- A C++17 compiler (GCC or Clang)
- SQLite 3 development library (`libsqlite3-dev`)

On Debian/Ubuntu:

```bash
sudo apt install build-essential cmake libsqlite3-dev
```

The UI uses ANSI colors and UTF-8 box drawing. Use a UTF-8 locale (`LANG` ending in `UTF-8`) and a terminal that supports color.

## Build

### Standalone (this directory)

```bash
cd sqliteman
cmake -S . -B build
cmake --build build
```

Binary: `sqliteman/build/sqliteman`

### From the QtIDE repository root

sqliteman is built by default (`BUILD_SQLITEMAN=ON`). You still need SQLite development files. Qt is only required if you also build `qtide`.

```bash
cmake -S . -B build
cmake --build build --target sqliteman
```

To skip it:

```bash
cmake -S . -B build -DBUILD_SQLITEMAN=OFF
```

Install (optional):

```bash
cmake --install build --prefix /usr/local
```

## Run

```bash
./build/sqliteman
./build/sqliteman /path/to/data.sqlite
./build/sqliteman --help
./build/sqliteman --self-test
```

| Argument | Effect |
| --- | --- |
| *(none)* | Start with no file open; use **Open / create database** |
| `file.sqlite` | Open that path (created if missing) |
| `-h` / `--help` | Print usage and exit |
| `--self-test` | Create a temp DB, run create/insert/update/select, print `self-test ok` |

If stdin or stdout is not a TTY, the program exits with an error unless you used `--help` or `--self-test`. Do not pipe it as an interactive UI.

## Quick start

1. Run `sqliteman` (optionally pass a `.sqlite` path).
2. **Open / create database** — enter a file path, for example `data.sqlite`.
3. **Create table** — name the table, add columns (type, primary key, NOT NULL, UNIQUE, default).
4. Open the table → **Insert row** — fill the form, **Save**.
5. **Browse / edit rows** — `e` or Enter to edit, `d` to delete.
6. **Visual query builder** — pick columns and filters, then **Run query**.

Names for tables and columns must start with a letter or underscore and contain only letters, digits, and `_` (max 128 characters).

## Screens

### Main menu

| Item | Purpose |
| --- | --- |
| Open / create database | Path prompt; file is created if it does not exist |
| Browse tables | List of user tables (SQLite internals such as `sqlite_master` are hidden) |
| Create table | Column wizard, then `CREATE TABLE` |
| Visual query builder | Guided `SELECT` |
| SQL console | One statement, then a result grid |
| Exit | Confirm if a database is open |

Numbers `1`–`9` also select the corresponding menu line.

### Tables

Each table name opens the table menu. **＋ Create table…** runs the same wizard as the main menu. **← Back** or Esc returns.

### Table menu

| Item | Purpose |
| --- | --- |
| Browse / edit rows | Grid of data |
| Insert row | Scrolling insert form |
| Edit table structure | Column list; add / rename / drop |
| Rename table | `ALTER TABLE … RENAME TO` |
| Drop table | Confirmed `DROP TABLE` |

### Create table wizard

1. Table name.
2. For each column: name, type (`INTEGER`, `TEXT`, `REAL`, `BLOB`, `NUMERIC`, or custom), optional PRIMARY KEY, NOT NULL, UNIQUE (not asked when the column is already PK), optional default.
3. Enter an existing column line to remove it (after confirm).
4. **✓ Create table** runs the DDL.

Defaults: numbers are left as-is; other text is quoted as a SQL string. You can still type a raw expression (`0`, `'x'`, `(datetime('now'))`).

SQLite `INTEGER PRIMARY KEY` empty values on insert are omitted so the rowid can autoincrement.

### Table structure

- Enter a column → **Rename column** or **Drop column** (`ALTER TABLE … DROP COLUMN` needs a recent SQLite, 3.35+).
- **＋ Add column** — type, default, optional NOT NULL. A default is recommended when adding NOT NULL columns to a table that already has rows.

### Browse rows

Shows `rowid` (when the table has one) plus all columns. Page size follows the terminal height.

| Key | Action |
| --- | --- |
| ↑ ↓ | Move the highlighted row |
| ← → | Scroll columns horizontally |
| PgUp / PgDn | Previous / next page |
| `i` | Insert (same form as Insert row) |
| `e` or Enter | Edit highlighted row |
| `d` | Delete highlighted row (confirm) |
| `r` | Reload schema and page |
| Esc | Back to the table menu |

Updates and deletes use `rowid` when available, otherwise the primary key. Tables with neither cannot be updated or deleted from this screen.

### Insert / edit form

Every column is listed. If they do not fit, the form scrolls with the focused field.

| Key | Action |
| --- | --- |
| ↑ ↓ | Previous / next field (or Save / Cancel) |
| Tab | Next field |
| ← → | Move caret, or switch Save / Cancel |
| Home / End | Start / end of the value |
| PgUp / PgDn | Jump by a screen of fields |
| Type / Backspace / Delete | Edit the focused value |
| Enter | Next field; on the last field, focus Save; on Save, write; on Cancel, abort |
| Esc | If the focused field was edited, restore that field only. If it was not edited, cancel the form and leave the row unchanged |
| Ctrl+C | Cancel the form |

Empty or the text `NULL` is stored as SQL NULL. **Save** commits; **Cancel** or a full Esc abort does not write.

### Visual query builder

1. Choose a table.
2. The SQL preview updates as you change the query.
3. Actions (← → ↑ ↓, Enter):

| Action | Effect |
| --- | --- |
| Toggle columns | Enter a column to include/exclude; **Done** when finished |
| Add WHERE condition | Column, operator, value (no value for `IS NULL` / `IS NOT NULL`) |
| Remove WHERE condition | Pick a condition to drop |
| Set ORDER BY | Column or none; then ascending vs descending |
| Set LIMIT | Maximum rows (default 100) |
| Change table | Resets columns, filters, and order |
| Run query | Execute with bound `WHERE` values; show a result grid |
| Back | Leave the builder |

Operators: `=`, `!=`, `<`, `>`, `<=`, `>=`, `LIKE`, `NOT LIKE`, `IS NULL`, `IS NOT NULL`.

Conditions are combined with `AND`. Filter values use placeholders (`?`), not string splicing.

### SQL console and result grid

Type one statement. `SELECT` (and other row-returning statements) open a grid: ← → scroll columns, PgUp/PgDn pages, Esc/Enter back. Statements with no result set show change count and last insert id.

The console does **not** use bound parameters; only run SQL you trust.

## Keyboard summary

| Context | Keys |
| --- | --- |
| Any menu | ↑ ↓, Home/End, Enter, Esc, `1`–`9` |
| Confirm dialog | ← →, Enter, `y` / `n`, Esc = No |
| Text prompt | Type, Backspace, Enter, Esc = cancel (empty) |
| Browse grid | ↑ ↓ ← →, PgUp/PgDn, `i` `e` `d` `r`, Enter, Esc |
| Row form | ↑ ↓ Tab ← → Home/End PgUp/PgDn, type, Esc, Save/Cancel |
| Query builder | ← → ↑ ↓, Enter, Esc |
| Result grid | ← →, PgUp/PgDn, Esc or Enter |

## Project layout

```
sqliteman/
  CMakeLists.txt
  README.md
  src/
    main.cpp    CLI, --help, --self-test
    app.cpp     Screens and workflows
    app.h
    db.cpp      SQLite access (prepared statements, quoting)
    db.h
    tui.cpp     Terminal UI (raw mode, menus, form, grid)
    tui.h
```

Runtime notes:

- `PRAGMA foreign_keys = ON` and a busy timeout of 4 seconds
- Identifiers are quoted with double quotes
- `WITHOUT ROWID` tables rely on primary-key columns for update/delete

## Limitations

- Interactive use only (no batch/script mode besides `--self-test`)
- One statement at a time in the SQL console
- Query builder is `SELECT` only (no joins, `OR`, `GROUP BY`, or subqueries)
- BLOB values appear as SQLite’s text conversion; this is not a binary editor
- Dropping columns requires SQLite 3.35 or newer
- Table/column names must match the identifier rules above

## Troubleshooting

| Problem | What to try |
| --- | --- |
| `needs an interactive terminal` | Run in a real terminal, not a pipe or IDE capture that is not a TTY |
| Garbled boxes or `…` | UTF-8 locale and a Unicode font |
| Colors missing | Terminal with ANSI color; avoid `TERM=dumb` |
| `DROP COLUMN` failed | Upgrade SQLite |
| Cannot edit/delete a row | Table may be `WITHOUT ROWID` and have no primary key |
| Insert/update error | Check NOT NULL, UNIQUE, and foreign keys |

## License

Apache 2.
