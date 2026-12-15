cmake_minimum_required(VERSION 3.18)

project(sqliteman VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(sqliteman
    src/main.cpp
    src/tui.cpp
    src/widgets.cpp
    src/db.cpp
    src/query.cpp
    src/querybuilder.cpp
    src/filebrowser.cpp
    src/recent.cpp
    src/app.cpp
)

target_include_directories(sqliteman PRIVATE src)

# SQLite is linked statically: either the system's libsqlite3.a, or compiled
# from the amalgamation with -DSQLITE_AMALGAMATION_DIR=<folder with sqlite3.c>.
set(SQLITE_AMALGAMATION_DIR "" CACHE PATH "Folder containing sqlite3.c and sqlite3.h")

if(SQLITE_AMALGAMATION_DIR)
    add_library(sqlite3_amalgamation STATIC ${SQLITE_AMALGAMATION_DIR}/sqlite3.c)
    target_include_directories(sqlite3_amalgamation PUBLIC ${SQLITE_AMALGAMATION_DIR})
    target_link_libraries(sqliteman PRIVATE sqlite3_amalgamation)
else()
    find_path(SQLITE3_INCLUDE_DIR NAMES sqlite3.h REQUIRED)
    find_library(SQLITE3_STATIC_LIBRARY NAMES libsqlite3.a REQUIRED)
    target_include_directories(sqliteman PRIVATE ${SQLITE3_INCLUDE_DIR})
    target_link_libraries(sqliteman PRIVATE ${SQLITE3_STATIC_LIBRARY})
endif()

find_package(Threads REQUIRED)
target_link_libraries(sqliteman PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

if(WIN32)
    # MSVC merges a manifest file into its own; MinGW takes it as a resource.
    if(MSVC)
        target_sources(sqliteman PRIVATE win/sqliteman.manifest)
    else()
        enable_language(RC)
        target_sources(sqliteman PRIVATE win/sqliteman.rc)
    endif()
else()
    target_link_libraries(sqliteman PRIVATE m)
endif()

if(MSVC)
    target_compile_options(sqliteman PRIVATE /utf-8)
else()
    target_link_options(sqliteman PRIVATE -static -static-libgcc -static-libstdc++)
endif()

install(TARGETS sqliteman RUNTIME DESTINATION bin)
