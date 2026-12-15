#pragma once

#include "nosqlui.h"
#include "serverdb.h"

// Logs in to a MongoDB server and runs the collection and document browser
// until the user leaves. Returns false when the connection could not be made.
bool runMongoBrowser(Tui& t, NoSqlSpec& spec, NativeTarget& target);
