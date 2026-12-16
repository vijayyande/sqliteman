#!/usr/bin/env bash
# Builds and self-tests on Linux. Output goes to build-linux/ (binaries and build.log).
# Missing tools are listed first, with the command that installs them; nothing is installed without a yes.
# Set SQLITE_AMALGAMATION_DIR to a folder with sqlite3.c to compile SQLite instead of using libsqlite3.a.
# Compiles in /tmp because VM shared folders handle build trees badly.
# Safe to run any number of times: each run configures afresh and replaces the earlier results.
set -u
src="$(cd "$(dirname "$0")" && pwd)"
out="$src/build-linux"
work="/tmp/sqliteman-build-$(id -u)"

# ---- which package manager, and what each one calls the pieces ----------------
pm="" install=""
p_gxx="" p_make="" p_cmake="" p_sqlite="" p_static="" p_odbc="" p_pg="" p_my=""
if command -v apt-get >/dev/null 2>&1; then
    pm=apt install="apt-get install -y"
    p_gxx="g++" p_make="make" p_cmake="cmake" p_sqlite="libsqlite3-dev" p_static="libc6-dev"
    p_odbc="unixodbc-dev" p_pg="libpq5" p_my="libmariadb3"
elif command -v dnf >/dev/null 2>&1; then
    pm=dnf install="dnf install -y"
    p_gxx="gcc-c++" p_make="make" p_cmake="cmake" p_sqlite="sqlite-devel sqlite-static"
    p_static="glibc-static libstdc++-static" p_odbc="unixODBC-devel" p_pg="libpq" p_my="mariadb-connector-c"
elif command -v pacman >/dev/null 2>&1; then
    pm=pacman install="pacman -S --needed"
    p_gxx="gcc" p_make="make" p_cmake="cmake" p_sqlite="sqlite" p_static="glibc"
    p_odbc="unixodbc" p_pg="postgresql-libs" p_my="mariadb-libs"
elif command -v zypper >/dev/null 2>&1; then
    pm=zypper install="zypper install -y"
    p_gxx="gcc-c++" p_make="make" p_cmake="cmake" p_sqlite="sqlite3-devel" p_static="glibc-devel-static"
    p_odbc="unixODBC-devel" p_pg="libpq5" p_my="libmariadb3"
elif command -v apk >/dev/null 2>&1; then
    pm=apk install="apk add"
    p_gxx="g++" p_make="make" p_cmake="cmake" p_sqlite="sqlite-dev sqlite-static" p_static="musl-dev"
    p_odbc="unixodbc-dev" p_pg="libpq" p_my="mariadb-connector-c"
fi
sudo=""
[ "$(id -u)" -ne 0 ] && sudo="sudo "

have_header() { printf '#include <%s>\n' "$1" | g++ -E -x c++ - >/dev/null 2>&1; }

# ---- checks: what is missing, and the packages that provide it -----------------
check_required() {
    missing=() packages=""
    command -v g++ >/dev/null 2>&1 || { missing+=("g++ (C++ compiler)"); packages+=" $p_gxx"; }
    command -v make >/dev/null 2>&1 || { missing+=("make"); packages+=" $p_make"; }
    command -v cmake >/dev/null 2>&1 || { missing+=("cmake"); packages+=" $p_cmake"; }
    if command -v g++ >/dev/null 2>&1; then
        if [ -z "${SQLITE_AMALGAMATION_DIR:-}" ]; then
            if ! have_header sqlite3.h || [ "$(g++ -print-file-name=libsqlite3.a)" = libsqlite3.a ]; then
                missing+=("SQLite development files (sqlite3.h and libsqlite3.a)")
                packages+=" $p_sqlite"
            fi
        fi
        if ! printf '#include <string>\nint main() { return std::string().size(); }\n' |
            g++ -static -x c++ - -o /dev/null >/dev/null 2>&1; then
            missing+=("static C and C++ libraries")
            packages+=" $p_static"
        fi
    else
        # Cannot probe without a compiler, so ask for these along with it.
        [ -z "${SQLITE_AMALGAMATION_DIR:-}" ] && packages+=" $p_sqlite"
        packages+=" $p_static"
    fi
}

# Shows the install command and runs it only after a yes.
offer() {
    local command="$sudo$install $1"
    if [ -z "$pm" ]; then
        echo "No known package manager found: please install these with your system's tools."
        return 1
    fi
    echo "To install: $command"
    if [ ! -t 0 ]; then
        echo "Run that command, then run this script again."
        return 1
    fi
    read -r -p "Install now? [y/N] " answer
    case "$answer" in
    [yY] | [yY][eE][sS]) $command ;;
    *) echo "Not installed."; return 1 ;;
    esac
}

check_required
if [ ${#missing[@]} -gt 0 ]; then
    echo "These are needed to build and are not installed:"
    printf '  - %s\n' "${missing[@]}"
    offer "${packages# }" || exit 1
    check_required
    if [ ${#missing[@]} -gt 0 ]; then
        echo "Still missing:"
        printf '  - %s\n' "${missing[@]}"
        echo "If your distribution has no static SQLite library, download the SQLite amalgamation from"
        echo "https://sqlite.org/download.html and run:  SQLITE_AMALGAMATION_DIR=/path/to/it bash build-linux.sh"
        exit 1
    fi
fi

if ! have_header sql.h; then
    echo "unixODBC development files are not installed. Without them only sqliteman is built, not dbman."
    offer "$p_odbc" || echo "Continuing without dbman."
fi

# ---- build --------------------------------------------------------------------
mkdir -p "$out" "$work"
# A cache left by another copy of the source, other settings or a failed run must not leak into this one.
rm -rf "$work/CMakeCache.txt" "$work/CMakeFiles" "$work/sqliteman" "$work/dbman"
{
    set -x
    uname -sr
    g++ --version | head -1
    cmake --version | head -1
    cmake -S "$src" -B "$work" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-Wall -Wextra" \
        ${SQLITE_AMALGAMATION_DIR:+-DSQLITE_AMALGAMATION_DIR="$SQLITE_AMALGAMATION_DIR"} &&
        cmake --build "$work" -j"$(nproc)" &&
        (cd "$work" && ./sqliteman --self-test) &&
        cp "$work/sqliteman" "$out/sqliteman" &&
        { if [ -x "$work/dbman" ]; then
              (cd "$work" && ./dbman --self-test && ./dbman --self-test-odbc) && cp "$work/dbman" "$out/dbman"
          else
              echo "dbman not built (install unixODBC development files to build it)"
          fi; } &&
        echo BUILD-OK
} 2>&1 | tee "$out/build.log"
grep -qx BUILD-OK "$out/build.log" || exit 1

# ---- optional at run time ------------------------------------------------------
if [ -x "$out/dbman" ] && command -v ldconfig >/dev/null 2>&1; then
    libs="$(ldconfig -p 2>/dev/null)"
    case "$libs" in *libpq.so*) ;; *) echo "Note: to connect dbman to PostgreSQL, install: $sudo$install $p_pg" ;; esac
    case "$libs" in *libmariadb.so* | *libmysqlclient.so*) ;; *) echo "Note: to connect dbman to MySQL/MariaDB, install: $sudo$install $p_my" ;; esac
fi
