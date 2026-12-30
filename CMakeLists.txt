cmake_minimum_required(VERSION 3.16)

project(sqliteman VERSION 2.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# SQLite is C, so CMake would add the C compiler's own libraries to the C++ link. The C++ compiler
# already links what it needs, and GCC 16 (Fedora) names one, gcc_s_asneeded, that breaks -static.
set(CMAKE_C_IMPLICIT_LINK_LIBRARIES "")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# sqliteman: SQLite files only, one static binary where static system libraries exist.
# dbman:     the same screens for SQLite plus any database with an ODBC driver
#            (PostgreSQL, MySQL/MariaDB, SQL Server, Oracle, Db2, Access, ...).
option(BUILD_DBMAN "Also build dbman, the multi-database program (needs the ODBC headers)" ON)
option(USE_SYSTEM_SQLITE "Use the system's SQLite instead of the bundled source" OFF)
set(SQLITE_AMALGAMATION_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite" CACHE PATH
    "Folder containing sqlite3.c and sqlite3.h")

include(CheckCXXSourceCompiles)
find_package(Threads REQUIRED)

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

# ---- what this compiler can do ------------------------------------------------
set(FS_TEST "#include <filesystem>
int main(int argc, char** argv) { return std::filesystem::exists(argv[argc - 1]) ? 0 : 1; }")
set(FS_LIBRARY "")
if(NOT MSVC)
    check_cxx_source_compiles("${FS_TEST}" HAVE_FILESYSTEM)
    if(NOT HAVE_FILESYSTEM)
        # GCC 8 (AlmaLinux 8, Debian 10) keeps std::filesystem in a library of its own.
        set(CMAKE_REQUIRED_LIBRARIES stdc++fs)
        check_cxx_source_compiles("${FS_TEST}" HAVE_FILESYSTEM_IN_STDCXXFS)
        unset(CMAKE_REQUIRED_LIBRARIES)
        if(NOT HAVE_FILESYSTEM_IN_STDCXXFS)
            message(FATAL_ERROR "This compiler has no C++17 <filesystem>. GCC 8 or newer is needed; "
                                "choose another one with -DCMAKE_CXX_COMPILER=g++-13, for example.")
        endif()
        set(FS_LIBRARY stdc++fs)
    endif()

    # Many distributions do not install static system libraries: link what is there.
    # Test the same options and libraries that configure_app uses.
    set(STATIC_OPTIONS -static)
    set(STATIC_RUNTIME_OPTIONS -static-libgcc -static-libstdc++)
    set(CMAKE_REQUIRED_LIBRARIES ${FS_LIBRARY} Threads::Threads ${CMAKE_DL_LIBS})
    if(NOT WIN32)
        list(APPEND CMAKE_REQUIRED_LIBRARIES m)
    endif()
    set(CMAKE_REQUIRED_LINK_OPTIONS ${STATIC_OPTIONS})
    check_cxx_source_compiles("${FS_TEST}" CAN_LINK_STATIC)
    set(CMAKE_REQUIRED_LINK_OPTIONS ${STATIC_RUNTIME_OPTIONS})
    check_cxx_source_compiles("${FS_TEST}" CAN_LINK_STATIC_RUNTIME)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    unset(CMAKE_REQUIRED_LIBRARIES)
endif()

# ---- SQLite -------------------------------------------------------------------
if(USE_SYSTEM_SQLITE)
    find_path(SQLITE3_INCLUDE_DIR NAMES sqlite3.h)
    find_library(SQLITE3_LIBRARY NAMES sqlite3)
    if(NOT SQLITE3_INCLUDE_DIR OR NOT SQLITE3_LIBRARY)
        message(FATAL_ERROR "The system's SQLite development files were not found")
    endif()
    add_library(sqlite3_lib INTERFACE)
    target_include_directories(sqlite3_lib INTERFACE ${SQLITE3_INCLUDE_DIR})
    target_link_libraries(sqlite3_lib INTERFACE ${SQLITE3_LIBRARY})
    set(CAN_LINK_STATIC FALSE)
else()
    if(NOT EXISTS "${SQLITE_AMALGAMATION_DIR}/sqlite3.c")
        message(FATAL_ERROR "sqlite3.c was not found in SQLITE_AMALGAMATION_DIR (${SQLITE_AMALGAMATION_DIR})")
    endif()
    add_library(sqlite3_lib STATIC ${SQLITE_AMALGAMATION_DIR}/sqlite3.c)
    target_include_directories(sqlite3_lib PUBLIC ${SQLITE_AMALGAMATION_DIR})
    # The features distributions enable, so their databases open here too.
    target_compile_definitions(sqlite3_lib PRIVATE SQLITE_ENABLE_FTS3 SQLITE_ENABLE_FTS3_PARENTHESIS
        SQLITE_ENABLE_FTS5 SQLITE_ENABLE_RTREE SQLITE_ENABLE_MATH_FUNCTIONS SQLITE_ENABLE_DBSTAT_VTAB
        SQLITE_OMIT_LOAD_EXTENSION)
    target_link_libraries(sqlite3_lib PUBLIC Threads::Threads)
    if(NOT MSVC)
        target_compile_options(sqlite3_lib PRIVATE -w)  # not our code: newer compilers warn about it harmlessly
    endif()
endif()

# ---- programs -----------------------------------------------------------------
function(configure_app target static_link)
    target_include_directories(${target} PRIVATE src)
    target_link_libraries(${target} PRIVATE sqlite3_lib ${FS_LIBRARY} Threads::Threads ${CMAKE_DL_LIBS})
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
    elseif(static_link AND CAN_LINK_STATIC)
        target_link_options(${target} PRIVATE ${STATIC_OPTIONS})
        message(STATUS "${target}: fully static")
    elseif(CAN_LINK_STATIC_RUNTIME)
        target_link_options(${target} PRIVATE ${STATIC_RUNTIME_OPTIONS})
        message(STATUS "${target}: needs only the C library at run time")
    else()
        message(STATUS "${target}: uses the system's C and C++ libraries")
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
        # Only the headers: the library is loaded at run time (src/odbcapi.cpp).
        find_path(ODBC_INCLUDE_DIR NAMES sqlucode.h)
        if(ODBC_INCLUDE_DIR)
            set(ODBC_FOUND TRUE)
        else()
            message(STATUS "ODBC headers not found (install unixodbc-dev or unixODBC-devel): dbman is not built")
        endif()
    endif()
    if(ODBC_FOUND)
        add_executable(dbman ${COMMON_SOURCES} src/odbc.cpp src/odbcapi.cpp src/connect.cpp src/odbctest.cpp
            src/serverdb.cpp src/pgdb.cpp src/mydb.cpp src/dynlib.cpp src/servertest.cpp
            src/net.cpp src/redis.cpp src/nosqlui.cpp src/mongo.cpp src/mongoui.cpp)
        target_compile_definitions(dbman PRIVATE SQLMAN_ODBC SQLMAN_MONGO)
        if(ODBC_INCLUDE_DIR)
            target_include_directories(dbman PRIVATE ${ODBC_INCLUDE_DIR})
        endif()
        target_link_libraries(dbman PRIVATE ${ODBC_LIBRARIES})
        # Database clients and ODBC drivers are loaded at run time, which a fully static program cannot do.
        configure_app(dbman "${WIN32}")
    endif()
endif()
