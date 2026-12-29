#pragma once

// The ODBC functions dbman uses. On Windows they are linked normally. Elsewhere
// they come from unixODBC, loaded on first use, so dbman starts (and its other
// databases work) on systems where unixODBC is not installed.
// Include after sql.h, sqlext.h and sqlucode.h.

#ifdef _WIN32

inline bool odbcAvailable() { return true; }

#else

#define DBMAN_ODBC_FUNCTIONS(X)                                                                   \
    X(SQLAllocHandle) X(SQLBindParameter) X(SQLColumnsW) X(SQLDataSourcesW) X(SQLDescribeColW)    \
    X(SQLDisconnect) X(SQLDriverConnectW) X(SQLDriversW) X(SQLExecDirectW) X(SQLExecute)          \
    X(SQLFetch) X(SQLForeignKeysW) X(SQLFreeHandle) X(SQLGetData) X(SQLGetDiagRecW)               \
    X(SQLGetInfoW) X(SQLNumResultCols) X(SQLPrepareW) X(SQLPrimaryKeysW) X(SQLRowCount)           \
    X(SQLSetConnectAttr) X(SQLSetEnvAttr) X(SQLSetStmtAttr) X(SQLStatisticsW) X(SQLTablesW)

struct OdbcApi {
#define X(name) decltype(&::name) name = nullptr;
    DBMAN_ODBC_FUNCTIONS(X)
#undef X
    bool ok = false;
};

const OdbcApi& odbcApi();

// Must be true before any function below is called.
inline bool odbcAvailable() { return odbcApi().ok; }

#ifndef DBMAN_ODBC_NO_MACROS
#define SQLAllocHandle odbcApi().SQLAllocHandle
#define SQLBindParameter odbcApi().SQLBindParameter
#define SQLColumnsW odbcApi().SQLColumnsW
#define SQLDataSourcesW odbcApi().SQLDataSourcesW
#define SQLDescribeColW odbcApi().SQLDescribeColW
#define SQLDisconnect odbcApi().SQLDisconnect
#define SQLDriverConnectW odbcApi().SQLDriverConnectW
#define SQLDriversW odbcApi().SQLDriversW
#define SQLExecDirectW odbcApi().SQLExecDirectW
#define SQLExecute odbcApi().SQLExecute
#define SQLFetch odbcApi().SQLFetch
#define SQLForeignKeysW odbcApi().SQLForeignKeysW
#define SQLFreeHandle odbcApi().SQLFreeHandle
#define SQLGetData odbcApi().SQLGetData
#define SQLGetDiagRecW odbcApi().SQLGetDiagRecW
#define SQLGetInfoW odbcApi().SQLGetInfoW
#define SQLNumResultCols odbcApi().SQLNumResultCols
#define SQLPrepareW odbcApi().SQLPrepareW
#define SQLPrimaryKeysW odbcApi().SQLPrimaryKeysW
#define SQLRowCount odbcApi().SQLRowCount
#define SQLSetConnectAttr odbcApi().SQLSetConnectAttr
#define SQLSetEnvAttr odbcApi().SQLSetEnvAttr
#define SQLSetStmtAttr odbcApi().SQLSetStmtAttr
#define SQLStatisticsW odbcApi().SQLStatisticsW
#define SQLTablesW odbcApi().SQLTablesW
#endif

#endif
