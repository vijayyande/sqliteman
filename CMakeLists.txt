cmake_minimum_required(VERSION 3.18)

project(sqliteman VERSION 2.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# sqliteman: SQLite files only, one static binary.
# dbman:     the same screens for SQLite plus any database with an ODBC driver
#            (PostgreSQL, MySQL/MariaDB, SQL Server, Oracle, Db2, Access, ...).
option(BUILD_DBMAN "Also build dbman, the multi-database program (needs ODBC)" ON)

set(COMMON_SOURCES
    src/main.cpp
    src/tui.cpp
    src/widgets.cpp
    src/db.cpp
    src/query.cpp
    src/querybuilder.cpp
    src/filebrowser.cpp
    src/recent.cpp
    src/app.cpp
    src/theme.cpp
    src/tabledialog.cpp
)

# SQLite is linked statically: either the system's libsqlite3.a, or compiled
# from the amalgamation with -DSQLITE_AMALGAMATION_DIR=<folder with sqlite3.c>.
set(SQLITE_AMALGAMATION_DIR "" CACHE PATH "Folder containing sqlite3.c and sqlite3.h")

if(SQLITE_AMALGAMATION_DIR)
    add_library(sqlite3_amalgamation STATIC ${SQLITE_AMALGAMATION_DIR}/sqlite3.c)
    target_include_directories(sqlite3_amalgamation PUBLIC ${SQLITE_AMALGAMATION_DIR})
    set(SQLITE_TARGET sqlite3_amalgamation)
else()
    find_path(SQLITE3_INCLUDE_DIR NAMES sqlite3.h REQUIRED)
    find_library(SQLITE3_STATIC_LIBRARY NAMES libsqlite3.a REQUIRED)
    add_library(sqlite3_system INTERFACE)
    target_include_directories(sqlite3_system INTERFACE ${SQLITE3_INCLUDE_DIR})
    target_link_libraries(sqlite3_system INTERFACE ${SQLITE3_STATIC_LIBRARY})
    set(SQLITE_TARGET sqlite3_system)
endif()

find_package(Threads REQUIRED)

function(configure_app target static_link)
    target_include_directories(${target} PRIVATE src)
    target_link_libraries(${target} PRIVATE ${SQLITE_TARGET} Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        # MSVC merges a manifest file into its own; MinGW takes it as a resource.
        if(MSVC)
            target_sources(${target} PRIVATE win/sqliteman.manifest)
        else()
            enable_language(RC)
            target_sources(${target} PRIVATE win/sqliteman.rc)
        endif()
    else()
        target_link_libraries(${target} PRIVATE m)
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    elseif(static_link)
        target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION bin)
endfunction()

add_executable(sqliteman ${COMMON_SOURCES})
configure_app(sqliteman TRUE)

if(BUILD_DBMAN)
    if(WIN32)
        set(ODBC_LIBRARIES odbc32 odbccp32 ws2_32)
        set(ODBC_FOUND TRUE)
    else()
        find_path(ODBC_INCLUDE_DIR NAMES sql.h)
        find_library(ODBC_LIBRARY NAMES odbc)
        if(ODBC_INCLUDE_DIR AND ODBC_LIBRARY)
            set(ODBC_LIBRARIES ${ODBC_LIBRARY})
            set(ODBC_FOUND TRUE)
        else()
            message(STATUS "ODBC not found (install unixodbc-dev): dbman is not built")
        endif()
    endif()
    if(ODBC_FOUND)
        add_executable(dbman ${COMMON_SOURCES} src/odbc.cpp src/connect.cpp src/odbctest.cpp
            src/serverdb.cpp src/pgdb.cpp src/mydb.cpp src/dynlib.cpp src/servertest.cpp
            src/net.cpp src/redis.cpp src/nosqlui.cpp src/mongo.cpp src/mongoui.cpp)
        target_compile_definitions(dbman PRIVATE SQLMAN_ODBC SQLMAN_MONGO)
        if(ODBC_INCLUDE_DIR)
            target_include_directories(dbman PRIVATE ${ODBC_INCLUDE_DIR})
        endif()
        target_link_libraries(dbman PRIVATE ${ODBC_LIBRARIES})
        # unixODBC loads drivers at run time, so it cannot be linked statically.
        configure_app(dbman "${WIN32}")
    endif()
endif()
