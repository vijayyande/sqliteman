#include "recent.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxEntries = 10;

fs::path configPath(const char* name) {
#ifdef _WIN32
    const char* base = std::getenv("APPDATA");
    return base && *base ? fs::path(base) / "sqliteman" / name : fs::path();
#else
    const char* config = std::getenv("XDG_CONFIG_HOME");
    if (config && *config) {
        return fs::path(config) / "sqliteman" / name;
    }
    const char* home = std::getenv("HOME");
    return home && *home ? fs::path(home) / ".config" / "sqliteman" / name : fs::path();
#endif
}

fs::path listFile() {
    return configPath("recent.txt");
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

std::string configFile(const char* name) {
    return configPath(name).string();
}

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

namespace {

void addEntry(const std::string& full) {
    // A line break would split the entry in two.
    if (full.empty() || full.find_first_of("\r\n") != std::string::npos) {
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

}  // namespace

void add(const std::string& path) {
    std::error_code ec;
    const std::string full = fs::absolute(path, ec).lexically_normal().string();
    if (!ec) {
        addEntry(full);
    }
}

void addConnection(const std::string& spec) {
    addEntry(spec);
}

bool isConnection(const std::string& entry) {
    for (const char* prefix : {"odbc:", "pg:", "mysql:", "redis:", "mongo:"}) {
        if (entry.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

std::string connectionString(const std::string& entry) {
    return isConnection(entry) ? entry : std::string();
}

std::string connectionLabel(const std::string& spec) {
    std::string text = spec;
    const bool native = spec.rfind("pg:", 0) == 0 || spec.rfind("mysql:", 0) == 0 || spec.rfind("redis:", 0) == 0 ||
                        spec.rfind("mongo:", 0) == 0;
    if (native) {
        const std::string product = spec[0] == 'p' ? "PostgreSQL" : spec[0] == 'r' ? "Redis" : spec[1] == 'y' ? "MySQL/MariaDB" : "MongoDB";
        std::string host;
        std::string database;
        std::string rest = spec.substr(spec.find(':') + 1);
        size_t i = 0;
        while (i < rest.size()) {
            size_t end = rest.find(';', i);
            if (end == std::string::npos) {
                end = rest.size();
            }
            const std::string part = rest.substr(i, end - i);
            const size_t eq = part.find('=');
            if (eq != std::string::npos) {
                if (part.compare(0, eq, "host") == 0) {
                    host = part.substr(eq + 1);
                } else if (part.compare(0, eq, "database") == 0) {
                    database = part.substr(eq + 1);
                }
            }
            i = end + 1;
        }
        return product + (host.empty() ? "" : " · " + host) +
               (database.empty() ? "" : " · " + database);
    }
    if (spec.rfind("odbc:", 0) == 0) {
        text = spec.substr(5);
    }
    std::string driver;
    std::string dsn;
    std::string server;
    std::string database;
    size_t i = 0;
    while (i < text.size()) {
        const size_t eq = text.find('=', i);
        if (eq == std::string::npos) {
            break;
        }
        std::string key = text.substr(i, eq - i);
        size_t end = eq + 1;
        std::string value;
        if (end < text.size() && text[end] == '{') {
            const size_t close = text.find('}', end);
            value = text.substr(end + 1, close == std::string::npos ? std::string::npos : close - end - 1);
            end = close == std::string::npos ? text.size() : close + 1;
            end = text.find(';', end);
        } else {
            end = text.find(';', end);
            value = text.substr(eq + 1, end == std::string::npos ? std::string::npos : end - eq - 1);
        }
        i = end == std::string::npos ? text.size() : end + 1;
        for (char& c : key) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        key.erase(0, key.find_first_not_of(' '));
        if (key == "driver") {
            driver = value;
        } else if (key == "dsn") {
            dsn = value;
        } else if (key == "server" || key == "host" || key == "data source") {
            server = value;
        } else if (key == "database" || key == "dbq" || key == "initial catalog") {
            database = value;
        }
    }
    // "Microsoft Access Driver (*.mdb, *.accdb)" reads better without the file masks.
    const size_t mask = driver.find(" (*");
    if (mask != std::string::npos) {
        driver.erase(mask);
    }
    // A file is named by its last part only.
    const size_t cut = database.find_last_of("/\\");
    if (cut != std::string::npos && cut + 1 < database.size()) {
        database.erase(0, cut + 1);
    }
    std::string out = dsn.empty() ? driver : dsn;
    for (const std::string* part : {&server, &database}) {
        if (!part->empty()) {
            out += (out.empty() ? "" : " · ") + *part;
        }
    }
    return out.empty() ? text : out;
}

void remove(const std::string& path) {
    std::vector<std::string> entries = load();
    entries.erase(std::remove(entries.begin(), entries.end(), path), entries.end());
    save(entries);
}

}  // namespace recent
