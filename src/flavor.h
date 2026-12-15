#pragma once

// sqliteman talks to SQLite files only. dbman (built with SQLMAN_ODBC) also
// connects to other databases through ODBC.
#ifdef SQLMAN_ODBC
inline constexpr bool kOdbcBuild = true;
inline constexpr const char* kAppName = "SQL Manager";
#else
inline constexpr bool kOdbcBuild = false;
inline constexpr const char* kAppName = "SQLite Manager";
#endif
