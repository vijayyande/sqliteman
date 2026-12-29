#pragma once

#include "tui.h"

#include <optional>
#include <string>

// Full-screen file chooser. Returns the chosen path (which may not exist yet
// when the user asked for a new database), or nothing on cancel.
std::optional<std::string> browseForDatabase(Tui& t, const std::string& startDir);
