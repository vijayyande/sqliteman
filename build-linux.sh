#!/usr/bin/env bash
# Builds and self-tests on Linux. Output goes to build-linux/ (binary and build.log).
# Compiles in /tmp because VM shared folders handle build trees badly.
set -u
src="$(cd "$(dirname "$0")" && pwd)"
out="$src/build-linux"
work="/tmp/sqliteman-build-$(id -u)"
mkdir -p "$out" "$work"
{
    set -x
    uname -sr
    g++ --version | head -1
    cmake --version | head -1
    cmake -S "$src" -B "$work" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-Wall -Wextra" &&
        cmake --build "$work" -j"$(nproc)" &&
        (cd "$work" && ./sqliteman --self-test) &&
        cp "$work/sqliteman" "$out/sqliteman" &&
        { if [ -x "$work/dbman" ]; then
              (cd "$work" && ./dbman --self-test && ./dbman --self-test-odbc) && cp "$work/dbman" "$out/dbman"
          else
              echo "dbman not built (install unixodbc-dev to build it)"
          fi; } &&
        echo BUILD-OK
} 2>&1 | tee "$out/build.log"
grep -qx BUILD-OK "$out/build.log"
