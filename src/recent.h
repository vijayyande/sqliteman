#pragma once

#include <string>
#include <vector>

// Recently opened databases, newest first, kept in a small per-user text file.
// Every call is best effort: a missing or unwritable file just means no list.
namespace recent {

// A file in the per-user config folder (not created); empty when there is no such folder.
std::string configFile(const char* name);

std::vector<std::string> load();    // raw entries
void add(const std::string& path);  // a file, stored as an absolute path
void addConnection(const std::string& spec);  // "odbc:…", "pg:…" or "mysql:…"; never a password
void remove(const std::string& entry);

bool isConnection(const std::string& entry);
std::string connectionString(const std::string& entry);  // the spec: the entry itself
// A short description such as "PostgreSQL Unicode · localhost · sales".
std::string connectionLabel(const std::string& connectionString);

}  // namespace recent
