#pragma once

#include <string>
#include <vector>

// Recently opened databases, newest first, kept in a small per-user text file.
// Every call is best effort: a missing or unwritable file just means no list.
namespace recent {

std::vector<std::string> load();
void add(const std::string& path);  // stored as an absolute path
void remove(const std::string& path);

}  // namespace recent
