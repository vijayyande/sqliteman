#include "app.h"

#include "filebrowser.h"
#include "flavor.h"
#include "tabledialog.h"
#include "themes.h"
#include "querybuilder.h"
#include "recent.h"
#ifdef SQLMAN_ODBC
#include "connect.h"
#include "nosqlui.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

const std::vector<std::string> kTypes = {"INTEGER", "TEXT", "REAL", "BLOB", "NUMERIC", "Custom..."};

constexpr int kPageSize = 200;

// Quotes a typed default unless it is already SQL.
std::string formatDefault(const std::string& raw) {
    if (raw.empty()) {
        return {};
    }
    if (raw.front() == '\'' || raw.front() == '(') {
        return raw;
    }
    if (raw == "NULL" || raw == "CURRENT_TIME" || raw == "CURRENT_DATE" || raw == "CURRENT_TIMESTAMP") {
        return raw;
    }
    const Value v = Value::guess(raw);
    return v.type == Value::Type::Text ? v.literal() : raw;
}

std::string csvCell(const Value& v) {
    if (v.type == Value::Type::Null) {
        return {};
    }
    const std::string s = v.type == Value::Type::Blob ? v.literal() : v.data;
    if (!s.empty() && s.find_first_of(",\"\r\n") == std::string::npos) {
        return s;
    }
    // Quoting empty text keeps it apart from NULL.
    std::string out = "\"";
    for (const char c : s) {
        out += c;
        if (c == '"') {
            out += '"';
        }
    }
    return out + "\"";
}

// True when closing the tab would lose a query the user wrote.
bool hasQuery(const AppTab& tab) {
    return (tab.kind == AppTab::Kind::Sql && tab.editor.text.find_first_not_of(" \t\r\n") != std::string::npos) ||
           (tab.kind == AppTab::Kind::Builder && !tab.builder.query.tables.empty());
}

}  // namespace

App::App(std::string initialPath) : pendingPath_(std::move(initialPath)) {}

int App::run() {
    if (!pendingPath_.empty()) {
        tui_.begin();
        const bool opened = recent::isConnection(pendingPath_) ? openConnection(recent::connectionString(pendingPath_))
                                                               : openPath(pendingPath_);
        if (opened) {
            workspace();
        }
    }
    while (home()) {
    }
    return 0;
}

bool App::openPath(const std::string& path) {
    auto sqlite = std::make_unique<Database>();
    std::string err;
    if (!sqlite->open(path, err)) {
        messageBox(tui_, "Cannot open " + path, err, true);
        return false;
    }
    return adopt(std::move(sqlite), path == ":memory:" ? std::string() : path);
}

// Makes `db` the current database. A failed open never gets here, so the
// previous database stays usable.
bool App::adopt(std::unique_ptr<Db> db, const std::string& recentEntry) {
    const auto queries = std::count_if(tabs_.begin(), tabs_.end(), [](const auto& tab) { return hasQuery(*tab); });
    if (queries > 0 && !confirmBox(tui_, "Open another database",
                                   "This closes all tabs, " + std::to_string(queries) + " with a query in it. Continue?", true)) {
        return false;
    }
    db_ = std::move(db);
    tabs_.clear();
    active_ = sqlCount_ = buildCount_ = 0;
    listSel_ = listScroll_ = 0;
    if (recentEntry.empty()) {
        return true;
    }
    if (recent::isConnection(recentEntry)) {
        recent::addConnection(recent::connectionString(recentEntry));
    } else {
        recent::add(recentEntry);
    }
    return true;
}

#ifdef SQLMAN_ODBC
bool App::connectServer() {
    std::string saved;
    auto db = connectDialog(tui_, saved);
    return db && adopt(std::move(db), saved);
}

bool App::chooseOnServer() {
    std::string saved;
    auto db = chooseServerDatabase(tui_, *db_, saved);
    return db && adopt(std::move(db), saved);
}

void App::connectNoSql(const std::string& spec) {
    std::string saved;
    browseNoSql(tui_, spec, saved);
    if (!saved.empty()) {
        recent::addConnection(saved);
    }
}

bool App::openConnection(const std::string& connectionString) {
    if (connectionString.rfind("redis:", 0) == 0 || connectionString.rfind("mongo:", 0) == 0) {
        connectNoSql(connectionString);
        return false;  // the browser ran and ended; stay on the start screen
    }
    std::string saved;
    auto db = reconnect(tui_, connectionString, saved);
    return db && adopt(std::move(db), saved);
}
#else
void App::connectNoSql(const std::string&) {}

bool App::chooseOnServer() {
    return false;
}

bool App::connectServer() {
    return false;
}

bool App::openConnection(const std::string&) {
    return false;
}
#endif

// This program's share of the recent list: files, plus connections in dbman.
std::vector<std::string> App::recentEntries() const {
    std::vector<std::string> out;
    for (auto& e : recent::load()) {
        if (kOdbcBuild || !recent::isConnection(e)) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

bool App::chooseDatabase() {
    const std::string start = db_->isOpen() ? fs::path(db_->path()).parent_path().string() : std::string();
    const auto path = browseForDatabase(tui_, start);
    return path && openPath(*path);
}

bool App::home() {
    static const char* const logo[] = {
        "███████╗ ██████╗ ██╗     ██╗████████╗███████╗",
        "██╔════╝██╔═══██╗██║     ██║╚══██╔══╝██╔════╝",
        "███████╗██║   ██║██║     ██║   ██║   █████╗  ",
        "╚════██║██║▄▄ ██║██║     ██║   ██║   ██╔══╝  ",
        "███████║╚██████╔╝███████╗██║   ██║   ███████╗",
        "╚══════╝ ╚══▀▀═╝ ╚══════╝╚═╝   ╚═╝   ╚══════╝",
    };
    enum Act { ActBrowse, ActPath, ActConnect, ActNoSql, ActSession, ActQuit };
    std::vector<std::string> items = {"Browse files…", "Open a path…"};
    std::vector<Act> acts = {ActBrowse, ActPath};
    if (kOdbcBuild) {
        items.emplace_back("Connect to a database server…");
        acts.push_back(ActConnect);
        items.emplace_back("Connect to Redis or MongoDB…");
        acts.push_back(ActNoSql);
    }
    items.push_back(db_->isOpen() ? "Back to " + db_->name() : "Temporary in-memory database");
    acts.push_back(ActSession);
    items.emplace_back("Quit");
    acts.push_back(ActQuit);
    const int nItems = static_cast<int>(items.size());
    std::vector<std::string> files = recentEntries();
    // The actions come first, then one entry per recent file.
    int sel = db_->isOpen() ? nItems - 2 : (files.empty() ? 0 : nItems);
    int scroll = 0;

    auto openRecent = [&](int index) {
        const std::string path = files[static_cast<size_t>(index)];
        if (recent::isConnection(path)) {
            const bool opened = openConnection(recent::connectionString(path));
            files = recentEntries();  // a NoSQL browser may have changed the list
            return opened;
        }
        std::error_code ec;
        // Opening a missing path would silently create an empty database.
        if (!fs::exists(path, ec)) {
            if (confirmBox(tui_, "File not found", path + "\n\nRemove it from the recent list?")) {
                recent::remove(path);
                files = recentEntries();
            }
            return false;
        }
        return openPath(path);
    };

    while (true) {
        const int nFiles = static_cast<int>(files.size());
        const int total = nItems + nFiles;
        sel = std::clamp(sel, 0, total - 1);
        const int recentRows = nFiles ? nFiles + 2 : 0;  // blank line and heading
        const int wanted = nItems + recentRows + 2;

        tui_.begin();
        tui_.titleBar(kAppName, "console database workbench");
        int y = 2;
        // The logo gives way to the recent list on short terminals.
        if (tui_.rows() >= wanted + 12 && tui_.cols() >= 50) {
            // dbman is not only SQLite: its logo stops after the "SQL".
            const int logoCols = kOdbcBuild ? 25 : 45;
            const int x = (tui_.cols() - logoCols) / 2;
            for (int i = 0; i < 6; ++i) {
                std::string line = logo[i];
                if (kOdbcBuild) {
                    size_t pos = 0;
                    for (int chars = 0; pos < line.size() && chars < logoCols; ++chars) {
                        pos += (static_cast<unsigned char>(line[pos]) >= 0xF0 ? 4 : static_cast<unsigned char>(line[pos]) >= 0xE0 ? 3 : static_cast<unsigned char>(line[pos]) >= 0xC0 ? 2 : 1);
                    }
                    line.resize(pos);
                }
                tui_.text(y + i, x, line, Style{theme::Logo[i], theme::Base.bg, kBold});
            }
            y += 7;
            tui_.text(y, (tui_.cols() - 27) / 2, "M A N A G E R   ·   2 . 0", theme::Muted);
            y += 2;
        }
        const int boxW = std::clamp(tui_.cols() - 8, 20, nFiles ? 90 : 46);
        const Rect r{y, std::max(0, (tui_.cols() - boxW) / 2), std::max(3, std::min(wanted, tui_.rows() - 1 - y)),
                     boxW};
        tui_.shadow(r);
        tui_.box(r, "Start", theme::BorderFocus, theme::Panel);

        // Lines inside the box: an item index, -1 for blank, -2 for the heading.
        std::vector<int> lines;
        for (int i = 0; i < nItems; ++i) {
            lines.push_back(i);
        }
        if (nFiles) {
            lines.push_back(-1);
            lines.push_back(-2);
            for (int i = 0; i < nFiles; ++i) {
                lines.push_back(nItems + i);
            }
        }
        const int view = std::max(1, r.h - 2);
        const int selLine = static_cast<int>(std::find(lines.begin(), lines.end(), sel) - lines.begin());
        scroll = std::clamp(scroll, std::max(0, selLine - view + 1), selLine);
        scroll = std::clamp(scroll, 0, std::max(0, static_cast<int>(lines.size()) - view));

        for (int i = 0; i < view && scroll + i < static_cast<int>(lines.size()); ++i) {
            const int item = lines[static_cast<size_t>(scroll + i)];
            const int row = r.y + 1 + i;
            const bool hi = item == sel;
            const std::string marker = hi ? "▸ " : "  ";
            if (item == -2) {
                tui_.text(row, r.x + 2, "Recent files", theme::PanelAccent, r.w - 4);
            } else if (item >= 0 && item < nItems) {
                tui_.field(row, r.x + 2, r.w - 4, marker + items[static_cast<size_t>(item)],
                           hi ? theme::CellSel : theme::Panel);
            } else if (item >= nItems) {
                const int index = item - nItems;
                const std::string& entry = files[static_cast<size_t>(index)];
                const bool server = recent::isConnection(entry);
                const fs::path p(server ? std::string() : entry);
                std::error_code ec;
                const bool missing = !server && !fs::exists(p, ec);
                const Style st = hi ? theme::CellSel : (missing ? theme::PanelMuted : theme::Panel);
                const std::string number = index < 9 ? std::to_string(index + 1) + "  " : "   ";
                const std::string name = server ? "⇄ " + recent::connectionLabel(recent::connectionString(entry))
                                                : p.filename().string() + (missing ? "  (missing)" : "");
                tui_.field(row, r.x + 2, r.w - 4, marker + number + name, st);
                const int used = Tui::width(marker + number + name) + 3;
                const int room = r.w - 4 - used;
                if (room >= 12 && !server) {
                    Style dim = st;
                    if (!hi) {
                        dim = theme::PanelMuted;
                    }
                    tui_.text(row, r.x + 2 + used, p.parent_path().string(), dim, room);
                }
            }
        }
        tui_.statusBar(nFiles ? "↑↓:move|Enter:open|1-9:open recent|Del:forget|t:theme|Esc:quit"
                              : "↑↓:move|Enter:select|t:theme|Esc:quit");
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        const bool onFile = sel >= nItems;
        if (k.key == Key::Up) {
            sel = (sel + total - 1) % total;
        } else if (k.key == Key::Down || k.key == Key::Tab) {
            sel = (sel + 1) % total;
        } else if (k.key == Key::Char && k.text.size() == 1 && k.text[0] >= '1' && k.text[0] <= '9' &&
                   k.text[0] - '1' < nFiles) {
            if (openRecent(k.text[0] - '1')) {
                workspace();
                return true;
            }
        } else if (k.is('t')) {
            chooseTheme(tui_);
        } else if (k.key == Key::Delete && onFile) {
            // Only the list entry is removed, never the file.
            recent::remove(files[static_cast<size_t>(sel - nItems)]);
            files = recentEntries();
        } else if (k.key == Key::Esc || k.isCtrl('c') || (k.key == Key::Enter && !onFile && acts[static_cast<size_t>(sel)] == ActQuit)) {
            if (confirmBox(tui_, "Quit", std::string("Close ") + kAppName + "?")) {
                return false;
            }
        } else if (k.key == Key::Enter) {
            if (onFile) {
                if (openRecent(sel - nItems)) {
                    workspace();
                    return true;
                }
            } else if (acts[static_cast<size_t>(sel)] == ActBrowse) {
                if (chooseDatabase()) {
                    workspace();
                    return true;
                }
            } else if (acts[static_cast<size_t>(sel)] == ActConnect) {
                if (connectServer()) {
                    workspace();
                    return true;
                }
            } else if (acts[static_cast<size_t>(sel)] == ActNoSql) {
                connectNoSql({});
                files = recentEntries();
            } else if (acts[static_cast<size_t>(sel)] == ActPath) {
                const auto path = inputBox(tui_, "Open database", "File path (created if missing):", "data.sqlite");
                if (path && !path->empty() && openPath(*path)) {
                    workspace();
                    return true;
                }
            } else if (db_->isOpen() || openPath(":memory:")) {
                workspace();
                return true;
            }
        }
    }
}

// ---- tabs -------------------------------------------------------------------

void App::showTabs() {
    std::vector<std::string> names = {"Tables"};
    for (const auto& tab : tabs_) {
        names.push_back(tab->title);
    }
    tui_.setTabs(std::move(names), active_);
}

void App::openTable(const std::string& table) {
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->kind == AppTab::Kind::Table && tabs_[i]->title == table) {
            active_ = static_cast<int>(i) + 1;
            return;
        }
    }
    auto tab = std::make_unique<AppTab>();
    tab->title = table;
    tabs_.push_back(std::move(tab));
    active_ = static_cast<int>(tabs_.size());
}

void App::openSql(const std::string& text) {
    auto tab = std::make_unique<AppTab>();
    tab->kind = AppTab::Kind::Sql;
    tab->title = "SQL " + std::to_string(++sqlCount_);
    tab->editor.multiline = true;
    tab->editor.set(text);
    tab->historyPos = history_.size();
    tabs_.push_back(std::move(tab));
    active_ = static_cast<int>(tabs_.size());
}

void App::openBuilder() {
    auto tab = std::make_unique<AppTab>();
    tab->kind = AppTab::Kind::Builder;
    tab->title = "Query " + std::to_string(++buildCount_);
    tabs_.push_back(std::move(tab));
    active_ = static_cast<int>(tabs_.size());
}

bool App::showLast(AppTab::Kind kind) {
    for (size_t i = tabs_.size(); i > 0; --i) {
        if (tabs_[i - 1]->kind == kind) {
            active_ = static_cast<int>(i);
            return true;
        }
    }
    return false;
}

bool App::newTabMenu() {
    std::string err;
    std::vector<std::string> items = {"SQL console", "Query builder"};
    for (const auto& o : db_->listObjects(err)) {
        items.push_back(o.name);
    }
    const int pick = popupMenu(tui_, "New tab", items);
    if (pick < 0) {
        return false;
    }
    if (pick == 0) {
        openSql({});
    } else if (pick == 1) {
        openBuilder();
    } else {
        openTable(items[static_cast<size_t>(pick)]);
    }
    return true;
}

bool App::closeTab() {
    if (active_ == 0) {
        return false;
    }
    const AppTab& tab = *tabs_[static_cast<size_t>(active_ - 1)];
    if (hasQuery(tab) && !confirmBox(tui_, "Close tab", "Close " + tab.title + " and discard its query?", true)) {
        return false;
    }
    tabs_.erase(tabs_.begin() + (active_ - 1));
    active_ = std::min(active_, static_cast<int>(tabs_.size()));
    return true;
}

bool App::tabKey(const KeyEvent& k) {
    const int count = static_cast<int>(tabs_.size()) + 1;
    int target = active_;
    if (k.key == Key::NextTab) {
        target = (active_ + 1) % count;
    } else if (k.key == Key::PrevTab) {
        target = (active_ + count - 1) % count;
    } else if (k.key == Key::TabNumber) {
        const int n = k.text[0] - '1';
        target = n < count ? n : active_;
    } else if (k.isCtrl('t')) {
        return newTabMenu();
    } else if (k.isCtrl('w')) {
        return closeTab();
    }
    if (target == active_) {
        return false;
    }
    active_ = target;
    return true;
}

void App::workspace() {
    while (true) {
        showTabs();
        if (active_ == 0) {
            if (!objectList()) {
                tui_.setTabs({}, 0);
                return;
            }
            continue;
        }
        AppTab& tab = *tabs_[static_cast<size_t>(active_ - 1)];
        switch (tab.kind) {
        case AppTab::Kind::Table: browseRows(tab); break;
        case AppTab::Kind::Sql: sqlConsole(tab); break;
        case AppTab::Kind::Builder: queryBuilder(tab); break;
        }
    }
}

bool App::objectList() {
    struct Info {
        std::vector<ColumnInfo> columns;
        QueryResult sample;
        std::int64_t count = -1;
    };
    std::vector<DbObject> objects;
    Info info;
    std::string shownName;
    std::string error;
    int& sel = listSel_;
    int& scroll = listScroll_;
    bool stale = true;

    while (true) {
        if (stale) {
            error.clear();
            objects = db_->listObjects(error);
            shownName.clear();
            stale = false;
        }
        const int n = static_cast<int>(objects.size());
        sel = std::clamp(sel, 0, std::max(0, n - 1));
        const std::string name = n ? objects[static_cast<size_t>(sel)].name : std::string();
        const bool isView = n && objects[static_cast<size_t>(sel)].isView;
        if (name != shownName) {
            shownName = name;
            info = Info{};
            if (!name.empty()) {
                std::string err;
                info.columns = db_->tableInfo(name, err);
                const Window win = selectWindow(*db_, "*", db_->table(name), "", "", 100, 0);
                info.sample = db_->execute(win.sql, {}, 500, win.skip);
                info.count = db_->countRows(name, "", {});
            }
        }

        tui_.begin();
        tui_.titleBar(kAppName, db_->path());
        const int sideW = std::clamp(tui_.cols() / 4, 22, 36);
        const Rect side{1, 0, tui_.rows() - 2, sideW};
        tui_.box(side, "Tables & views", theme::BorderFocus, theme::Base);
        const int view = std::max(1, side.h - 2);
        scroll = std::clamp(scroll, std::max(0, sel - view + 1), sel);
        for (int i = 0; i < view && scroll + i < n; ++i) {
            const DbObject& o = objects[static_cast<size_t>(scroll + i)];
            tui_.field(side.y + 1 + i, 1, side.w - 2, (o.isView ? " ◇ " : " ▦ ") + o.name,
                       scroll + i == sel ? theme::CellSel : theme::Base);
        }
        if (n == 0) {
            tui_.text(side.y + 1, 2, error.empty() ? "No tables yet" : error, theme::Muted, side.w - 4);
        }

        const int rx = sideW;
        const int rw = tui_.cols() - sideW;
        if (n == 0) {
            const Rect r{1, rx, tui_.rows() - 2, rw};
            tui_.box(r, "Welcome", theme::Border, theme::Base);
            tui_.text(r.y + 2, rx + 3, "This database is empty.", theme::Accent, rw - 6);
            tui_.text(r.y + 4, rx + 3, "n  create a table", theme::Base, rw - 6);
            tui_.text(r.y + 5, rx + 3, ":  run SQL", theme::Base, rw - 6);
            tui_.text(r.y + 6, rx + 3, "o  open another database", theme::Base, rw - 6);
        } else {
            const int structH = std::clamp(static_cast<int>(info.columns.size()) + 3, 4,
                                           std::max(4, (tui_.rows() - 2) / 2));
            const Rect st{1, rx, structH, rw};
            tui_.box(st, name + " · structure", theme::Border, theme::Base);
            const int nameW = std::max(10, rw / 3);
            const int typeW = 14;
            tui_.fill({st.y + 1, rx + 1, 1, rw - 2}, theme::Header);
            tui_.text(st.y + 1, rx + 2, "Column", theme::Header, nameW);
            tui_.text(st.y + 1, rx + 2 + nameW, "Type", theme::Header, typeW);
            tui_.text(st.y + 1, rx + 2 + nameW + typeW, "Constraints", theme::Header, rw - 4 - nameW - typeW);
            for (int i = 0; i < st.h - 3 && i < static_cast<int>(info.columns.size()); ++i) {
                const ColumnInfo& c = info.columns[static_cast<size_t>(i)];
                std::string flags;
                if (c.primaryKey) {
                    flags += "◆ PK  ";
                }
                if (c.notNull) {
                    flags += "NOT NULL  ";
                }
                if (!c.defaultValue.empty()) {
                    flags += "DEFAULT " + c.defaultValue;
                }
                if (c.generated) {
                    flags += "generated";
                }
                tui_.text(st.y + 2 + i, rx + 2, c.name, theme::Base, nameW - 1);
                tui_.text(st.y + 2 + i, rx + 2 + nameW, c.type, theme::Accent, typeW - 1);
                tui_.text(st.y + 2 + i, rx + 2 + nameW + typeW, flags, theme::Muted, rw - 4 - nameW - typeW);
            }
            const Rect data{1 + structH, rx, tui_.rows() - 2 - structH, rw};
            const std::string rows = info.count < 0 ? "?" : std::to_string(info.count);
            tui_.box(data, "Data · " + rows + " row(s)", theme::Border, theme::Base);
            if (info.sample.ok) {
                Grid g;
                g.draw(tui_, {data.y + 1, data.x + 1, data.h - 2, data.w - 2}, info.sample.columns,
                       info.sample.rows, false);
            } else {
                tui_.text(data.y + 1, data.x + 2, info.sample.error, theme::Error, data.w - 4);
            }
        }
        tui_.statusBar(std::string(db_->hasDatabaseList() ? "d:databases|" : "") +
                       "Enter:data|v:query builder|::SQL|F6 F7:tabs|n:new table|s:structure|F2:rename|Del:drop|o:open|t:theme|Esc:home");
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        if (tabKey(k)) {
            return true;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return false;
        }
        if (k.key == Key::Up) {
            --sel;
        } else if (k.key == Key::Down) {
            ++sel;
        } else if (k.key == Key::Home) {
            sel = 0;
        } else if (k.key == Key::End) {
            sel = n - 1;
        } else if (k.key == Key::PageUp) {
            sel -= view;
        } else if (k.key == Key::PageDown) {
            sel += view;
        } else if (k.key == Key::Enter && n) {
            openTable(name);
            return true;
        } else if (k.is('v') || k.is('q')) {
            // Back to the last builder or console when there is one; Ctrl+T always opens another.
            if (!showLast(AppTab::Kind::Builder)) {
                openBuilder();
            }
            return true;
        } else if (k.is('t')) {
            chooseTheme(tui_);
        } else if (k.is(':')) {
            if (!showLast(AppTab::Kind::Sql)) {
                openSql({});
            }
            return true;
        } else if (k.is('n')) {
            createTableWizard();
            stale = true;
        } else if (k.is('d') && db_->hasDatabaseList()) {
            if (chooseOnServer()) {
                stale = true;
                showTabs();
            }
        } else if (k.is('o')) {
            tui_.setTabs({}, 0);  // the file browser has its own title
            if (chooseDatabase()) {
                stale = true;
            }
            showTabs();
        } else if (k.is('s') && n) {
            if (isView) {
                messageBox(tui_, name, db_->createSql(name));
            } else {
                editStructure(name);
                stale = true;
            }
        } else if (k.key == Key::F2 && n && !isView) {
            const auto neu = inputBox(tui_, "Rename table", "New name:", name);
            std::string err;
            if (neu && !neu->empty() && *neu != name) {
                if (db_->renameTable(name, *neu, err)) {
                    for (auto& tab : tabs_) {
                        if (tab->kind == AppTab::Kind::Table && tab->title == name) {
                            tab->title = *neu;
                        }
                    }
                    showTabs();
                } else {
                    messageBox(tui_, "Rename failed", err, true);
                }
            }
            stale = true;
        } else if (k.key == Key::Delete && n && !isView) {
            std::string err;
            if (confirmBox(tui_, "Drop table",
                           "Permanently delete table '" + name + "' and all of its rows?", true)) {
                if (db_->dropTable(name, err)) {
                    tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(),
                                               [&](const std::unique_ptr<AppTab>& tab) {
                                                   return tab->kind == AppTab::Kind::Table && tab->title == name;
                                               }),
                                tabs_.end());
                    showTabs();
                } else {
                    messageBox(tui_, "Drop failed", err, true);
                }
            }
            stale = true;
        }
    }
}

// Builds the row dialog for an insert or an update. `row` holds the key columns
// first and then every table column; it supplies the starting values.
void App::rowEditor(const std::string& table, const std::vector<std::string>& keys,
                    const std::vector<std::string>& pageColumns, const std::vector<Value>* row, bool inserting) {
    std::string err;
    const std::vector<ColumnInfo> cols = db_->tableInfo(table, err);
    const size_t offset = keys.size();
    if (cols.empty() || (row && (pageColumns.size() != offset + cols.size() || row->size() != pageColumns.size()))) {
        messageBox(tui_, "Row editor", err.empty() ? "The table changed; reload and try again." : err, true);
        return;
    }
    std::vector<FormField> fields;
    for (size_t i = 0; i < cols.size(); ++i) {
        const ColumnInfo& c = cols[i];
        FormField f;
        f.name = c.name;
        f.type = c.type.empty() ? "ANY" : c.type;
        f.primaryKey = c.primaryKey > 0;
        f.notNull = c.notNull;
        f.numeric = c.numeric();
        f.state = inserting ? FieldState::UseDefault : FieldState::Null;
        if (row) {
            const Value& v = (*row)[offset + i];
            if (inserting && c.primaryKey) {
                // Duplicating: let the database choose a new key.
            } else if (v.type == Value::Type::Null) {
                f.state = FieldState::Null;
            } else {
                f.state = FieldState::Text;
                f.input.set(v.data);
                if (v.type == Value::Type::Blob) {
                    f.readOnly = true;
                    f.shownWhenReadOnly = v.display() + (inserting ? " (not copied)" : "");
                }
            }
        }
        if (c.generated) {
            f.readOnly = true;
            f.shownWhenReadOnly = "(generated)";
        }
        f.originalState = f.state;
        f.originalText = f.input.text;
        fields.push_back(std::move(f));
    }

    std::vector<Value> keyValues;
    if (row && !inserting) {
        keyValues.assign(row->begin(), row->begin() + static_cast<std::ptrdiff_t>(offset));
    }

    auto save = [&](std::vector<FormField>& edited) -> std::string {
        std::vector<std::string> names;
        std::vector<Value> values;
        for (size_t i = 0; i < edited.size(); ++i) {
            const FormField& f = edited[i];
            if (f.readOnly) {
                continue;
            }
            // Updates write only what changed, so untouched cells keep their type.
            if (inserting ? f.state == FieldState::UseDefault : !f.changed()) {
                continue;
            }
            Value v;
            if (f.state == FieldState::Text) {
                v = Value::text(f.input.text);
                const bool wasNumber = row && !inserting &&
                                       ((*row)[offset + i].type == Value::Type::Integer ||
                                        (*row)[offset + i].type == Value::Type::Real);
                if (f.numeric || wasNumber) {
                    v = Value::guess(f.input.text);
                }
            }
            names.push_back(f.name);
            values.push_back(std::move(v));
        }
        if (!inserting && names.empty()) {
            return {};
        }
        const QueryResult r = inserting ? db_->insertRow(table, names, values)
                                        : db_->updateRow(table, names, values, keys, keyValues);
        if (!r.ok) {
            return r.error;
        }
        if (!inserting && r.changes == 0) {
            return "The row no longer exists.";
        }
        return {};
    };

    rowDialog(tui_, (inserting ? "New row in " : "Edit row in ") + table, fields, inserting, save);
}

void App::browseRows(AppTab& tab) {
    const std::string table = tab.title;
    Grid& grid = tab.grid;
    int& offset = tab.offset;
    int& sortCol = tab.sortCol;
    bool& sortDesc = tab.sortDesc;
    std::string& filterColumn = tab.filterColumn;
    std::string& filterOp = tab.filterOp;
    std::string& filterValue = tab.filterValue;
    std::string& filterValue2 = tab.filterValue2;
    std::vector<std::string> keys;
    std::vector<std::string> names;  // key columns, then table columns
    std::vector<ColumnInfo> cols;
    std::vector<std::vector<Value>> raw;    // as selected, including keys
    std::vector<std::vector<Value>> shown;  // table columns only
    std::vector<std::string> shownNames;
    std::string error;
    std::int64_t total = 0;
    std::string whereSql;
    std::vector<Value> binds;
    bool stale = true;

    auto selectList = [&]() {
        std::string out;
        for (const auto& k : keys) {
            out += (out.empty() ? "" : ", ") + db_->keyExpr(k);
        }
        for (const auto& c : cols) {
            out += (out.empty() ? "" : ", ") + db_->quote(c.name);
        }
        return out;
    };
    // The chosen sort, else the key, so that paging walks the rows in a fixed order.
    auto orderBy = [&]() {
        if (sortCol >= 0 && sortCol < static_cast<int>(cols.size())) {
            return db_->quote(cols[static_cast<size_t>(sortCol)].name) + (sortDesc ? " DESC" : " ASC");
        }
        std::string out;
        for (const auto& k : keys) {
            out += (out.empty() ? "" : ", ") + db_->keyExpr(k);
        }
        return out;
    };

    while (true) {
        if (stale) {
            stale = false;
            error.clear();
            cols = db_->tableInfo(table, error);
            keys = db_->keyColumns(table);
            if (cols.empty()) {
                messageBox(tui_, table, error.empty() ? "The table no longer exists." : error, true);
                closeTab();
                return;
            }
            whereSql.clear();
            binds.clear();
            if (!filterColumn.empty()) {
                bool numeric = false;
                bool found = false;
                for (const auto& c : cols) {
                    if (c.name == filterColumn) {
                        numeric = c.numeric();
                        found = true;
                    }
                }
                if (found) {
                    whereSql = condition(db_->quote(filterColumn), filterOp, filterValue, filterValue2,
                                         numeric, &binds);
                } else {
                    filterColumn.clear();
                }
            }
            total = db_->countRows(table, whereSql, binds);
            if (total >= 0 && offset >= total) {
                offset = total == 0 ? 0 : static_cast<int>((total - 1) / kPageSize) * kPageSize;
            }
            const Window win = selectWindow(*db_, selectList(), db_->table(table), whereSql, orderBy(), kPageSize, offset);
            const QueryResult page = db_->execute(win.sql, binds, 0, win.skip);
            raw = page.rows;
            error = page.error;
            names = keys;
            shownNames.clear();
            for (const auto& c : cols) {
                names.push_back(c.name);
                shownNames.push_back(c.name);
            }
            shown.clear();
            for (const auto& r : raw) {
                shown.emplace_back(r.begin() + static_cast<std::ptrdiff_t>(keys.size()), r.end());
            }
        }

        const int nRows = static_cast<int>(shown.size());
        const int nCols = static_cast<int>(shownNames.size());

        tui_.begin();
        tui_.titleBar(table, db_->path());
        std::string info = filterColumn.empty()
                               ? std::string("No filter")
                               : "Filter: " + filterColumn + " " + filterOp +
                                     (operatorArity(filterOp) ? " " + filterValue : std::string()) +
                                     (operatorArity(filterOp) == 2 ? " and " + filterValue2 : std::string());
        if (keys.empty()) {
            info += "   ·   read-only (no rowid or primary key)";
        }
        tui_.text(1, 1, info, filterColumn.empty() ? theme::Muted : theme::Accent, tui_.cols() - 2);
        const Rect area{2, 0, tui_.rows() - 3, tui_.cols()};
        grid.draw(tui_, area, shownNames, shown, true, offset + 1, sortCol, sortDesc);
        if (!error.empty()) {
            tui_.text(4, 2, error, theme::Error, tui_.cols() - 4);
        } else if (shown.empty()) {
            tui_.text(4, 2, filterColumn.empty() ? "No rows. Press i to insert one." : "No rows match. Press / to change.",
                      theme::Muted, tui_.cols() - 4);
        }
        const std::string range =
            nRows ? std::to_string(offset + 1) + "-" + std::to_string(offset + nRows) : std::string("0");
        tui_.statusBar("Enter:edit row|c:edit cell|i:insert|y:copy|Del:delete|/:filter|s:sort|x:CSV|F6 F7:tabs|Ctrl+W:close|Esc:tables",
                       range + " of " + (total < 0 ? std::string("?") : std::to_string(total)));
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        if (tabKey(k)) {
            return;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            active_ = 0;  // the tab stays open
            return;
        }
        const bool hasRow = nRows > 0 && grid.row >= 0 && grid.row < nRows;
        const bool readOnly = keys.empty();

        if (k.key == Key::PageDown && grid.row >= nRows - 1 && nRows == kPageSize) {
            offset += kPageSize;
            grid.row = grid.top = 0;
            stale = true;
        } else if (k.key == Key::PageUp && grid.row == 0 && offset > 0) {
            offset = std::max(0, offset - kPageSize);
            grid.row = kPageSize - 1;
            stale = true;
        } else if (grid.handle(k, nRows, nCols)) {
            continue;
        } else if (k.is('r')) {
            stale = true;
        } else if (k.is('s') && nCols) {
            // ascending, then descending, then unsorted
            if (sortCol != grid.col) {
                sortCol = grid.col;
                sortDesc = false;
            } else if (!sortDesc) {
                sortDesc = true;
            } else {
                sortCol = -1;
            }
            offset = 0;
            stale = true;
        } else if (k.is('/') && nCols) {
            std::vector<std::string> options = {"(clear filter)"};
            options.insert(options.end(), shownNames.begin(), shownNames.end());
            const int pick = popupMenu(tui_, "Filter by column", options, grid.col + 1);
            if (pick == 0) {
                filterColumn.clear();
                offset = 0;
                stale = true;
            } else if (pick > 0) {
                const std::string column = options[static_cast<size_t>(pick)];
                if (askCondition(tui_, column, filterOp, filterValue, filterValue2)) {
                    filterColumn = column;
                    offset = 0;
                    grid.row = grid.top = 0;
                    stale = true;
                }
            }
        } else if (k.is('x')) {
            std::string sql = "SELECT * FROM " + db_->table(table);
            if (!whereSql.empty()) {
                sql += " WHERE " + whereSql;
            }
            const std::string order = orderBy();
            exportCsv(table + ".csv", sql + (order.empty() ? "" : " ORDER BY " + order), binds);
        } else if (k.is('i') && !readOnly) {
            rowEditor(table, keys, names, nullptr, true);
            stale = true;
        } else if (k.is('y') && hasRow && !readOnly) {
            rowEditor(table, keys, names, &raw[static_cast<size_t>(grid.row)], true);
            stale = true;
        } else if (k.key == Key::Enter && hasRow) {
            if (readOnly) {
                messageBox(tui_, shownNames[static_cast<size_t>(grid.col)],
                           shown[static_cast<size_t>(grid.row)][static_cast<size_t>(grid.col)].display());
            } else {
                rowEditor(table, keys, names, &raw[static_cast<size_t>(grid.row)], false);
                stale = true;
            }
        } else if ((k.is('c') || k.key == Key::F2) && hasRow && !readOnly) {
            const ColumnInfo& col = cols[static_cast<size_t>(grid.col)];
            const Value old = shown[static_cast<size_t>(grid.row)][static_cast<size_t>(grid.col)];
            if (col.generated || old.type == Value::Type::Blob) {
                messageBox(tui_, col.name, "This cell cannot be edited.");
                continue;
            }
            const auto text = editorBox(tui_, col.name + " (" + (col.type.empty() ? "ANY" : col.type) + ")",
                                        old.type == Value::Type::Null ? std::string() : old.data);
            if (!text || (old.type != Value::Type::Null && *text == old.data) ||
                (old.type == Value::Type::Null && text->empty())) {
                continue;
            }
            const bool wasNumber = old.type == Value::Type::Integer || old.type == Value::Type::Real;
            const Value v = col.numeric() || wasNumber ? Value::guess(*text) : Value::text(*text);
            const auto& line = raw[static_cast<size_t>(grid.row)];
            const std::vector<Value> keyValues(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(keys.size()));
            const QueryResult r = db_->updateRow(table, {col.name}, {v}, keys, keyValues);
            if (!r.ok) {
                messageBox(tui_, "Update failed", r.error, true);
            }
            stale = true;
        } else if ((k.key == Key::Delete || k.is('d')) && hasRow && !readOnly) {
            const auto& line = raw[static_cast<size_t>(grid.row)];
            std::string summary = "Delete this row?\n";
            for (int i = 0; i < std::min(nCols, 5); ++i) {
                summary += "\n" + shownNames[static_cast<size_t>(i)] + ": " +
                           Tui::clip(shown[static_cast<size_t>(grid.row)][static_cast<size_t>(i)].display(), 40);
            }
            if (confirmBox(tui_, "Delete row", summary, true)) {
                const std::vector<Value> keyValues(line.begin(),
                                                   line.begin() + static_cast<std::ptrdiff_t>(keys.size()));
                const QueryResult r = db_->deleteRow(table, keys, keyValues);
                if (!r.ok) {
                    messageBox(tui_, "Delete failed", r.error, true);
                }
                stale = true;
            }
        }
    }
}

bool App::askColumn(TableCreateColumn& col, bool forNewTable) {
    TableDialogOptions options;
    options.title = "Add column";
    options.askName = false;
    options.forNewTable = forNewTable;
    options.maxColumns = 1;
    options.types = kTypes;
    std::string unused;
    std::vector<TableCreateColumn> cols;
    if (!tableDialog(tui_, options, unused, cols) || cols.empty()) {
        return false;
    }
    col = cols[0];
    col.defaultValue = formatDefault(col.defaultValue);
    return true;
}

void App::createTableWizard() {
    TableDialogOptions options;
    options.title = "Create table";
    options.types = kTypes;
    std::string name;
    std::vector<TableCreateColumn> cols;
    while (tableDialog(tui_, options, name, cols)) {
        std::vector<TableCreateColumn> sql = cols;  // `cols` keeps what was typed, in case the table cannot be made
        for (auto& c : sql) {
            c.defaultValue = formatDefault(c.defaultValue);
        }
        std::string err;
        if (db_->createTable(name, sql, err)) {
            return;
        }
        messageBox(tui_, "Create failed", err, true);
    }
}

void App::editStructure(const std::string& table) {
    int sel = 0;
    while (true) {
        std::string err;
        const std::vector<ColumnInfo> cols = db_->tableInfo(table, err);
        if (cols.empty()) {
            messageBox(tui_, "Structure", err.empty() ? "No columns" : err, true);
            return;
        }
        std::vector<std::string> items;
        for (const auto& c : cols) {
            items.push_back(c.name + "  " + (c.type.empty() ? "ANY" : c.type) + (c.primaryKey ? "  PK" : "") +
                            (c.notNull ? "  NOT NULL" : ""));
        }
        const int add = static_cast<int>(items.size());
        items.emplace_back("+ Add column");
        items.emplace_back("Show CREATE statement");
        sel = popupMenu(tui_, "Structure of " + table, items, sel);
        if (sel < 0) {
            return;
        }
        if (sel == add) {
            TableCreateColumn col;
            if (askColumn(col, false) && !db_->addColumn(table, col, err)) {
                messageBox(tui_, "Add column failed", err, true);
            }
        } else if (sel == add + 1) {
            messageBox(tui_, table, db_->createSql(table));
        } else {
            const std::string column = cols[static_cast<size_t>(sel)].name;
            const int act = popupMenu(tui_, "Column " + column, {"Rename column", "Drop column"});
            if (act == 0) {
                const auto neu = inputBox(tui_, "Rename column", "New name:", column);
                if (neu && !neu->empty() && *neu != column && !db_->renameColumn(table, column, *neu, err)) {
                    messageBox(tui_, "Rename failed", err, true);
                }
            } else if (act == 1 &&
                       confirmBox(tui_, "Drop column", "Delete column '" + column + "' and its data?", true)) {
                if (!db_->dropColumn(table, column, err)) {
                    messageBox(tui_, "Drop failed", err, true);
                }
            }
        }
    }
}

void App::queryBuilder(AppTab& tab) {
    bool left = false;
    const auto sql = runQueryBuilder(tui_, *db_, tab.builder, [&](const KeyEvent& k) { return left = tabKey(k); });
    if (sql) {
        openSql(*sql);
    } else if (!left) {
        active_ = 0;
    }
}

void App::sqlConsole(AppTab& tab) {
    TextBuffer& editor = tab.editor;
    Grid& grid = tab.grid;
    QueryResult& result = tab.result;
    std::string& status = tab.status;
    bool& failed = tab.failed;
    bool& inResults = tab.inResults;
    size_t& historyPos = tab.historyPos;

    while (true) {
        tui_.begin();
        tui_.titleBar("SQL console", db_->path());
        const int editH = std::clamp((tui_.rows() - 2) * 2 / 5, 5, 16);
        const Rect top{1, 0, editH, tui_.cols()};
        tui_.box(top, "SQL", inResults ? theme::Border : theme::BorderFocus, theme::Panel);
        editor.draw(tui_, {top.y + 1, 2, top.h - 2, top.w - 4}, theme::Panel, !inResults, true);

        const Rect bottom{1 + editH, 0, tui_.rows() - 2 - editH, tui_.cols()};
        tui_.box(bottom, "Result", inResults ? theme::BorderFocus : theme::Border, theme::Base);
        tui_.text(bottom.y + 1, 2, status, failed ? theme::Error : theme::Accent, tui_.cols() - 4);
        if (result.ok && !result.columns.empty()) {
            grid.draw(tui_, {bottom.y + 2, 1, bottom.h - 3, bottom.w - 2}, result.columns, result.rows, inResults);
        }
        tui_.statusBar("F5:run (or Ctrl+R)|Tab:switch|Ctrl+P Ctrl+N:history|Ctrl+O:CSV|F6 F7:tabs|Ctrl+T:new|Ctrl+W:close|Esc:tables");
        tui_.flush();

        const KeyEvent k = tui_.readKey();
        if (tabKey(k)) {
            return;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            active_ = 0;  // the tab stays open
            return;
        }
        if (k.key == Key::F5 || k.isCtrl('r')) {
            result = db_->runScript(editor.text);
            grid.reset();
            failed = !result.ok;
            if (failed) {
                status = result.error;
            } else if (!result.columns.empty()) {
                status = std::to_string(result.rows.size()) + " row(s)" +
                         (result.truncated ? " (only the first " + std::to_string(Db::kMaxRows) + ")" : "");
            } else {
                status = "OK - " + std::to_string(result.changes) + " row(s) changed";
            }
            if (!editor.text.empty() && (history_.empty() || history_.back() != editor.text)) {
                history_.push_back(editor.text);
            }
            historyPos = history_.size();
        } else if (k.key == Key::Tab || k.key == Key::BackTab) {
            inResults = !inResults;
        } else if (k.isCtrl('p')) {
            if (historyPos > 0) {
                editor.set(history_[--historyPos]);
            }
        } else if (k.isCtrl('n')) {
            if (historyPos + 1 < history_.size()) {
                editor.set(history_[++historyPos]);
            }
        } else if (k.isCtrl('o')) {
            // Export runs the statement again, so it is limited to SELECTs.
            const std::string& s = editor.text;
            const size_t start = s.find_first_not_of(" \t\r\n");
            const std::string word = start == std::string::npos ? std::string() : s.substr(start, 6);
            if (word == "SELECT" || word == "select") {
                exportCsv("query.csv", s, {});
            } else {
                messageBox(tui_, "Export", "Only a statement starting with SELECT can be exported.");
            }
        } else if (inResults) {
            grid.handle(k, static_cast<int>(result.rows.size()), static_cast<int>(result.columns.size()));
        } else {
            editor.handle(k);
        }
    }
}

void App::exportCsv(const std::string& suggestedName, const std::string& sql, const std::vector<Value>& binds) {
    const std::string dir = fs::path(db_->path()).parent_path().string();
    const auto path = inputBox(tui_, "Export to CSV", "File path:",
                               dir.empty() ? suggestedName : dir + "/" + suggestedName);
    if (!path || path->empty()) {
        return;
    }
    std::error_code ec;
    if (fs::equivalent(*path, db_->path(), ec)) {
        messageBox(tui_, "Export", "That is the open database. Choose another file.", true);
        return;
    }
    if (fs::exists(*path, ec) && !confirmBox(tui_, "Overwrite", *path + " exists. Replace it?", true)) {
        return;
    }
    const QueryResult r = db_->execute(sql, binds);
    if (!r.ok) {
        messageBox(tui_, "Export failed", r.error, true);
        return;
    }
    std::ofstream out(*path, std::ios::binary | std::ios::trunc);
    for (size_t i = 0; i < r.columns.size(); ++i) {
        out << (i ? "," : "") << csvCell(Value::text(r.columns[i]));
    }
    out << "\r\n";
    for (const auto& row : r.rows) {
        for (size_t i = 0; i < row.size(); ++i) {
            out << (i ? "," : "") << csvCell(row[i]);
        }
        out << "\r\n";
    }
    out.close();
    if (!out) {
        messageBox(tui_, "Export failed", "Could not write " + *path, true);
        return;
    }
    messageBox(tui_, "Exported",
               std::to_string(r.rows.size()) + " row(s) written to " + *path +
                   (r.truncated ? "\nOnly the first " + std::to_string(Db::kMaxRows) + " rows were exported." : ""));
}
