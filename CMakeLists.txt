cmake_minimum_required(VERSION 3.16)

project(sqliteman VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SQLite3 REQUIRED)

add_executable(sqliteman
    src/main.cpp
    src/tui.cpp
    src/db.cpp
    src/app.cpp
)

target_include_directories(sqliteman PRIVATE src)
target_link_libraries(sqliteman PRIVATE SQLite::SQLite3)

install(TARGETS sqliteman RUNTIME DESTINATION bin)
