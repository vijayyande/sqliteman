#include "dynlib.h"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

void* dynOpen(const std::vector<std::string>& names, const char* envVar) {
    std::vector<std::string> candidates;
    if (envVar) {
        if (const char* path = std::getenv(envVar)) {
            candidates.emplace_back(path);
        }
    }
    candidates.insert(candidates.end(), names.begin(), names.end());
    for (const std::string& name : candidates) {
#ifdef _WIN32
        // With a full path this also searches the library's own folder for its dependencies.
        if (HMODULE h = LoadLibraryExA(name.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) {
            return reinterpret_cast<void*>(h);
        }
#else
        if (void* h = dlopen(name.c_str(), RTLD_NOW)) {
            return h;
        }
#endif
    }
    return nullptr;
}

void* dynSym(void* lib, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}
