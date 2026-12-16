# Builds and self-tests sqliteman.exe and dbman.exe with MinGW-w64.
# Safe to run any number of times: each run configures afresh.
# Missing tools are listed with the command that installs them; nothing is installed without a yes.
#   powershell -ExecutionPolicy Bypass -File build-windows.ps1 [-SqliteDir C:\path\to\sqlite-amalgamation]
param([string]$SqliteDir = $env:SQLITE_AMALGAMATION_DIR)

$root = $PSScriptRoot
$out = Join-Path $root 'build-windows'

function Confirm-Yes([string]$question) {
    try { $answer = Read-Host "$question [y/N]" } catch { return $false }
    return $answer -match '^(y|yes)$'
}

# A newly installed tool is on the saved PATH but not yet in this window.
function Update-SessionPath {
    $saved = @([Environment]::GetEnvironmentVariable('Path', 'Machine'), [Environment]::GetEnvironmentVariable('Path', 'User'))
    $env:Path = (@($env:Path) + $saved | Where-Object { $_ }) -join ';'
}

# True when g++ can really build a Windows program (some copies lack the C or Windows headers).
function Test-Compiler {
    if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) { return $false }
    $dir = Join-Path $env:TEMP "sqliteman-probe-$PID"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Set-Content (Join-Path $dir 'probe.cpp') "#include <windows.h>`n#include <cstdio>`nint main() { return 0; }" -Encoding ascii
    & g++ (Join-Path $dir 'probe.cpp') -o (Join-Path $dir 'probe.exe') 2>$null
    $ok = $LASTEXITCODE -eq 0
    Remove-Item -LiteralPath $dir -Recurse -Force -Confirm:$false
    return $ok
}

function Get-Missing {
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { @{ Name = 'CMake'; Id = 'Kitware.CMake' } }
    if (-not (Test-Compiler)) { @{ Name = 'MinGW-w64 C++ compiler (g++ with its headers)'; Id = 'BrechtSanders.WinLibs.POSIX.UCRT' } }
    if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { @{ Name = 'Ninja'; Id = 'Ninja-build.Ninja' } }
}

$missing = @(Get-Missing)
if ($missing.Count) {
    Write-Host 'These are needed to build and were not found on PATH:'
    foreach ($m in $missing) { Write-Host "  - $($m.Name):  winget install --id $($m.Id) -e" }
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Write-Host 'Please install them, add them to PATH and run this script again.'
        exit 1
    }
    if (-not (Confirm-Yes 'Install them now with winget?')) {
        Write-Host 'Not installed. If you already have them, add their folders to PATH and run this script again.'
        exit 1
    }
    foreach ($m in $missing) { & winget install --id $m.Id -e }
    Update-SessionPath
    $missing = @(Get-Missing)
    if ($missing.Count) {
        Write-Host "Still not found: $(($missing | ForEach-Object { $_.Name }) -join ', '). Open a new PowerShell window and run this script again."
        exit 1
    }
}

# SQLite's source is not available through winget, so it is asked for.
function Test-Sqlite([string]$dir) {
    return $dir -and (Test-Path (Join-Path $dir 'sqlite3.c')) -and (Test-Path (Join-Path $dir 'sqlite3.h'))
}
if (-not (Test-Sqlite $SqliteDir)) {
    Write-Host 'SQLite source is needed: download "sqlite-amalgamation-*.zip" from https://sqlite.org/download.html and unzip it.'
    try { $SqliteDir = (Read-Host 'Folder that holds sqlite3.c (Enter to stop)').Trim('" ') } catch { $SqliteDir = '' }
    if (-not (Test-Sqlite $SqliteDir)) {
        Write-Host 'sqlite3.c and sqlite3.h were not found there. Run again with -SqliteDir <folder>.'
        exit 1
    }
}
$SqliteDir = (Resolve-Path $SqliteDir).Path -replace '\\', '/'

# A cache left by another compiler, source folder or failed run must not leak into this one.
foreach ($stale in 'CMakeCache.txt', 'CMakeFiles') {
    $path = Join-Path $out $stale
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force -Confirm:$false }
}

& cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -S $root -B $out "-DSQLITE_AMALGAMATION_DIR=$SqliteDir"
if ($LASTEXITCODE) { exit 1 }
& cmake --build $out
if ($LASTEXITCODE) {
    Write-Host 'Build failed. If linking failed, close any running sqliteman or dbman and try again.'
    exit 1
}
Push-Location $out
try {
    foreach ($test in @(@('sqliteman.exe', '--self-test'), @('dbman.exe', '--self-test'), @('dbman.exe', '--self-test-odbc'))) {
        & (Join-Path $out $test[0]) $test[1]
        if ($LASTEXITCODE) { Write-Host "Failed: $($test -join ' ')"; exit 1 }
    }
} finally { Pop-Location }
Write-Host "BUILD-OK: $out\sqliteman.exe and $out\dbman.exe"
