#ifndef _WIN32

#include "dynlib.h"

#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>

#define DBMAN_ODBC_NO_MACROS
#include "odbcapi.h"

const OdbcApi& odbcApi() {
    static const OdbcApi api = [] {
        OdbcApi a;
        void* lib = dynOpen({"libodbc.so.2", "libodbc.so.1", "libodbc.so", "libodbc.2.dylib"}, "DBMAN_LIBODBC");
        if (!lib) {
            return a;
        }
        a.ok = true;
#define X(name)                                                                  \
    a.name = reinterpret_cast<decltype(a.name)>(dynSym(lib, #name)); \
    a.ok = a.ok && a.name != nullptr;
        DBMAN_ODBC_FUNCTIONS(X)
#undef X
        return a;
    }();
    return api;
}

#endif
