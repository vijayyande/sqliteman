#pragma once

#include "tui.h"

// Applies the colour scheme saved by the last run, if any.
void loadSavedTheme();

// A dialog that previews each scheme as it is highlighted. Enter keeps and
// saves the choice; Esc restores the previous scheme (returns false).
bool chooseTheme(Tui& t);
