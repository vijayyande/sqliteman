#include "recent.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxEntries = 10;

fs::path listFile() {
#ifdef _WIN32
    const char* base = std::getenv("APPDATA");
    return base && *base ? fs::path(base) / "sqliteman" / "recent.txt" : fs::path();
#else
    const char* config = std::getenv("XDG_CONFIG_HOME");
    if (config && *config) {
        return fs::path(config) / "sqliteman" / "recent.txt";
    }
    const char* home = std::getenv("HOME");
    return home && *home ? fs::path(home) / ".config" / "sqliteman" / "recent.txt" : fs::path();
#endif
}

void save(const std::vector<std::string>& entries) {
    const fs::path file = listFile();
    if (file.empty()) {
        return;
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    for (const auto& e : entries) {
        out << e << '\n';
    }
}

}  // namespace

namespace recent {

std::vector<std::string> load() {
    std::vector<std::string> out;
    const fs::path file = listFile();
    if (file.empty()) {
        return out;
    }
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (out.size() < kMaxEntries && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}

void add(const std::string& path) {
    std::error_code ec;
    const std::string full = fs::absolute(path, ec).lexically_normal().string();
    // A line break would split the entry in two.
    if (ec || full.empty() || full.find_first_of("\r\n") != std::string::npos) {
        return;
    }
    std::vector<std::string> entries = load();
    entries.erase(std::remove(entries.begin(), entries.end(), full), entries.end());
    entries.insert(entries.begin(), full);
    if (entries.size() > kMaxEntries) {
        entries.resize(kMaxEntries);
    }
    save(entries);
}

void remove(const std::string& path) {
    std::vector<std::string> entries = load();
    entries.erase(std::remove(entries.begin(), entries.end(), path), entries.end());
    save(entries);
}

}  // namespace recent
