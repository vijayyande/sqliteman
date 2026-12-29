#pragma once

#include <string>
#include <vector>

// Loads a shared library at run time, so dbman needs no client library at
// build time. `envVar` may name an environment variable holding a full path.
void* dynOpen(const std::vector<std::string>& names, const char* envVar);
void* dynSym(void* lib, const char* name);
