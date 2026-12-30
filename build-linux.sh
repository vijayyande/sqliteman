#!/bin/sh
# Builds and self-tests on Linux. Output goes to build-linux/ (binaries and build.log).
#   sh build-linux.sh        lists missing tools and asks before installing them
#   sh build-linux.sh -y     installs them without asking
# Works with apt, dnf (or yum, microdnf), pacman, zypper and apk. SQLite is bundled.
# Set CXX (and CC) to choose a compiler.
# Compiles outside the source folder because VM shared folders handle build trees badly.
# Safe to run any number of times: each run configures afresh and replaces the earlier results.
set -u
src="$(cd "$(dirname "$0")" && pwd)"
out="$src/build-linux"
work="${TMPDIR:-/tmp}/sqliteman-build-$(id -u)"

yes=""
case "${1:-}" in
-y | --yes) yes=1 ;;
"") ;;
*) echo "Usage: sh build-linux.sh [-y]"; exit 2 ;;
esac

# ---- which package manager, and what each one calls the pieces ----------------
os_id="" os_version=""
if [ -r /etc/os-release ]; then
    os_id="$(. /etc/os-release && echo "${ID:-}")"
    os_version="$(. /etc/os-release && echo "${VERSION_ID:-}")"
fi
pm="" install="" refresh="" assume="" p_new=""
if command -v apt-get >/dev/null 2>&1; then
    pm=apt install="apt-get install" refresh="apt-get update" assume="-y"
    p_gxx="g++" p_static="libc6-dev" p_odbc="unixodbc-dev"
    p_run="unixodbc" p_pg="libpq5" p_my="libmariadb3"
elif command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1 || command -v microdnf >/dev/null 2>&1; then
    for pm in dnf yum microdnf; do command -v $pm >/dev/null 2>&1 && break; done
    install="$pm install" assume="-y"
    p_gxx="gcc-c++" p_static="glibc-static libstdc++-static" p_odbc="unixODBC-devel"
    p_run="unixODBC" p_pg="libpq" p_my="mariadb-connector-c"
    # AlmaLinux, Rocky and CentOS keep the static libraries, and from version 9 the ODBC headers, in a
    # repository that is off by default.
    case "$os_id:$os_version" in
    almalinux:8* | rocky:8* | centos:8*) p_static="--enablerepo=powertools $p_static" ;;
    almalinux:* | rocky:* | centos:*) p_static="--enablerepo=crb $p_static" p_odbc="--enablerepo=crb $p_odbc" ;;
    esac
elif command -v pacman >/dev/null 2>&1; then
    pm=pacman install="pacman -S --needed" assume="--noconfirm"
    p_gxx="gcc" p_static="glibc" p_odbc="unixodbc"
    p_run="unixodbc" p_pg="postgresql-libs" p_my="mariadb-libs"
elif command -v zypper >/dev/null 2>&1; then
    pm=zypper install="zypper install" assume="-y"
    # The default compiler of openSUSE Leap 15 (GCC 7) has no <filesystem>.
    p_gxx="gcc-c++" p_new="gcc13-c++" p_static="glibc-devel-static" p_odbc="unixODBC-devel"
    p_run="unixODBC" p_pg="libpq5" p_my="libmariadb3"
elif command -v apk >/dev/null 2>&1; then
    pm=apk install="apk add"
    p_gxx="g++" p_static="musl-dev" p_odbc="unixodbc-dev"
    p_run="unixodbc" p_pg="libpq" p_my="mariadb-connector-c"
else
    p_gxx="" p_static="" p_odbc="" p_run="" p_pg="" p_my=""
fi
sudo=""
if [ "$(id -u)" -ne 0 ]; then
    if command -v sudo >/dev/null 2>&1; then sudo="sudo "; elif command -v doas >/dev/null 2>&1; then sudo="doas "; fi
fi

probe="$(mktemp -d)" || exit 1
trap 'rm -rf "$probe"' EXIT
trap 'exit 130' INT TERM

# ---- checks -------------------------------------------------------------------
# Can this compiler build C++17 with <filesystem>? GCC 8 needs its extra library.
compiler_ok() {
    printf '#include <filesystem>\nint main() { return std::filesystem::exists("/") ? 0 : 1; }\n' >"$probe/t.cpp"
    "$1" -std=c++17 "$probe/t.cpp" -o "$probe/t" >/dev/null 2>&1 ||
        "$1" -std=c++17 "$probe/t.cpp" -o "$probe/t" -lstdc++fs >/dev/null 2>&1
}

# Sets CXX and CC to the first compiler that works.
find_compiler() {
    if [ -n "${CXX:-}" ]; then
        compiler_ok "$CXX"
        return
    fi
    for c in g++ g++-15 g++-14 g++-13 g++-12 g++-11 g++-10 g++-9 g++-8 clang++; do
        if command -v "$c" >/dev/null 2>&1 && compiler_ok "$c"; then
            case "$c" in
            clang++) cc=clang ;;
            *) cc="gcc${c#g++}" ;;
            esac
            command -v "$cc" >/dev/null 2>&1 || continue
            CXX="$c" CC="${CC:-$cc}"
            export CXX CC
            return 0
        fi
    done
    return 1
}
have_header() { printf '#include <%s>\n' "$1" | "$CXX" -E -x c++ - >/dev/null 2>&1; }
can_link_static() {
    printf '#include <string>\nint main(int c, char**) { return std::string(c, 1).size() == 0; }\n' >"$probe/s.cpp"
    "$CXX" -static "$probe/s.cpp" -o "$probe/s" >/dev/null 2>&1
}

check_required() {
    missing="" packages=""
    if ! find_compiler; then
        if [ -n "${CXX:-}" ]; then
            echo "CXX=$CXX cannot build C++17 programs with <filesystem>. GCC 8 or newer is needed."
            exit 1
        fi
        missing="$missing
  - a C++17 compiler (GCC 8 or newer)"
        if command -v g++ >/dev/null 2>&1 && [ -n "$p_new" ]; then packages="$packages $p_new"; else packages="$packages $p_gxx"; fi
    fi
    for tool in make cmake; do
        command -v $tool >/dev/null 2>&1 || {
            missing="$missing
  - $tool"
            packages="$packages $tool"
        }
    done
}

# Shows the install command and runs it only after a yes (or with -y).
offer() {
    if [ -z "$pm" ]; then
        echo "No known package manager found: please install these with your system's tools."
        return 1
    fi
    echo "To install: $sudo$install $1"
    if [ -z "$yes" ]; then
        if [ ! -t 0 ]; then
            echo "Run that command, then run this script again (or run it with -y)."
            return 1
        fi
        printf 'Install now? [y/N] '
        read -r answer || answer=""
        case "$answer" in
        [yY] | [yY][eE][sS]) ;;
        *) echo "Not installed."; return 1 ;;
        esac
    fi
    # Package names never contain spaces, so splitting the words is what is wanted.
    if [ -n "$refresh" ]; then
        $sudo$refresh || return 1
        refresh=""
    fi
    $sudo$install ${yes:+$assume} $1
}

# Two rounds: the first compiler installed may turn out to be too old.
check_required
round=1
while [ -n "$missing" ]; do
    echo "These are needed to build and are not installed:$missing"
    if [ $round -gt 2 ]; then
        echo "They are still missing after installing."
        exit 1
    fi
    offer "${packages# }" || exit 1
    round=$((round + 1))
    check_required
done

if ! have_header sqlucode.h; then
    echo "The unixODBC headers are not installed. Without them only sqliteman is built, not dbman."
    offer "$p_odbc" || echo "Continuing without dbman."
fi
if ! can_link_static; then
    echo "Static C and C++ libraries are not installed. With them the programs also run on other distributions."
    offer "$p_static" || echo "Continuing: the programs will use this system's libraries."
fi

# ---- build --------------------------------------------------------------------
mkdir -p "$out" "$work" || exit 1
# A cache left by another copy of the source, other settings or a failed run must not leak into this one.
rm -rf "$work/CMakeCache.txt" "$work/CMakeFiles" "$work/sqliteman" "$work/dbman"
jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"
{
    set -x
    uname -srm
    "$CXX" --version | head -n 1
    cmake --version | head -n 1
    cmake -S "$src" -B "$work" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-Wall -Wextra" &&
        cmake --build "$work" -- -j"$jobs" &&
        (cd "$work" && ./sqliteman --self-test) &&
        # Copying over an existing file would keep its permissions, which may not allow running it.
        rm -f "$out/sqliteman" && cp "$work/sqliteman" "$out/sqliteman" &&
        { if [ -x "$work/dbman" ]; then
              (cd "$work" && ./dbman --self-test && ./dbman --self-test-odbc && ./dbman --self-test-mongo) &&
                  rm -f "$out/dbman" && cp "$work/dbman" "$out/dbman"
          else
              echo "dbman not built (install the unixODBC headers to build it)"
          fi; } &&
        echo BUILD-OK
} 2>&1 | tee "$out/build.log"
grep -qx BUILD-OK "$out/build.log" || exit 1

# ---- optional at run time ------------------------------------------------------
have_library() {
    for f in /usr/lib/$1* /usr/lib64/$1* /lib/$1* /lib64/$1* /usr/lib/*-linux-*/$1* /usr/local/lib*/$1*; do
        [ -e "$f" ] && return 0
    done
    return 1
}
if [ -x "$out/dbman" ] && [ -n "$pm" ]; then
    have_library libpq.so || echo "Note: to connect dbman to PostgreSQL, install: $sudo$install $p_pg"
    have_library libmariadb.so || have_library libmysqlclient.so ||
        echo "Note: to connect dbman to MySQL or MariaDB, install: $sudo$install $p_my"
    have_library libodbc.so || echo "Note: to use ODBC drivers with dbman, install: $sudo$install $p_run"
fi
exit 0
