#pragma once

#include "nosqlui.h"
#include "serverdb.h"

// Logs in to a MongoDB server and runs the collection and document browser
// until the user leaves. Returns false when the connection could not be made.
bool runMongoBrowser(Tui& t, NoSqlSpec& spec, NativeTarget& target);

// Connects and logs in without opening anything, for the form's Test button.
bool testMongo(const NativeTarget& target, const std::string& authDb, std::string& message);
