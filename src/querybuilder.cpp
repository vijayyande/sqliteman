#include "querybuilder.h"

#include "recent.h"
#include "widgets.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {

enum Pane { kCanvas = 0, kDesign = 1, kResults = 2 };

constexpr int kBoxW = 28;
constexpr int kGapW = 5;

const char* const kHelp =
    "Build a SELECT without typing SQL.\n\n"
    "Tab switches between Tables, Design and Results.\n\n"
    "Anywhere\n"
    "  a  add a table (joins are guessed from foreign keys)\n"
    "  F5 or r  run the query full screen\n"
    "  e  continue in the SQL console\n"
    "  l  set the row limit      u  toggle DISTINCT\n"
    "  z  undo      y  redo (also Ctrl+Z, Ctrl+Y)\n"
    "  w  save this query      o  open or delete a saved one\n"
    "  c  clear everything\n\n"
    "Tables pane\n"
    "  arrows move · Space show/hide a column\n"
    "  f filter · s sort · g aggregate · n name the output column\n"
    "  * show or hide every column of the table\n"
    "  j change the join · Del remove the table\n\n"
    "Design pane\n"
    "  Space show/hide, or switch AND/OR on a filter\n"
    "  Enter edit a filter · s sort · g aggregate\n"
    "  n name the output column (AS)\n"
    "  m add a calculated column, or edit the selected one\n"
    "  [ ] reorder (this is also the sort order) · Del remove";

QField& ensureField(Query& q, int table, const std::string& column) {
    const int i = q.findField(table, column);
    if (i >= 0) {
        return q.fields[static_cast<size_t>(i)];
    }
    QField f;
    f.table = table;
    f.column = column;
    f.show = false;
    q.fields.push_back(f);
    return q.fields.back();
}

// A field that is neither shown nor sorted has no effect on the query.
void pruneFields(Query& q) {
    q.fields.erase(std::remove_if(q.fields.begin(), q.fields.end(),
                                  [](const QField& f) { return !f.show && f.sort == 0; }),
                   q.fields.end());
}

bool pickAggregate(Tui& t, Agg& agg) {
    const int sel = popupMenu(t, "Aggregate",
                              {"(none)", "COUNT", "SUM", "AVG", "MIN", "MAX"}, static_cast<int>(agg));
    if (sel < 0) {
        return false;
    }
    agg = static_cast<Agg>(sel);
    return true;
}

std::vector<std::string> columnNames(const std::vector<ColumnInfo>& cols) {
    std::vector<std::string> out;
    for (const auto& c : cols) {
        out.push_back(c.name);
    }
    return out;
}

std::string primaryKeyOf(const std::vector<ColumnInfo>& cols) {
    for (const auto& c : cols) {
        if (c.primaryKey == 1) {
            return c.name;
        }
    }
    return cols.empty() ? std::string() : cols.front().name;
}

// Joins the new table to an earlier one when a foreign key links them.
void guessJoin(const Db& db, Query& q, int index) {
    QTable& added = q.tables[static_cast<size_t>(index)];
    for (const auto& fk : db.foreignKeys(added.name)) {
        for (int i = 0; i < index; ++i) {
            const QTable& o = q.tables[static_cast<size_t>(i)];
            if (o.name == fk.refTable) {
                added.join = JoinType::Inner;
                added.other = i;
                added.column = fk.column;
                added.otherColumn = fk.refColumn.empty() ? primaryKeyOf(o.columns) : fk.refColumn;
                return;
            }
        }
    }
    for (int i = 0; i < index; ++i) {
        const QTable& o = q.tables[static_cast<size_t>(i)];
        for (const auto& fk : db.foreignKeys(o.name)) {
            if (fk.refTable == added.name) {
                added.join = JoinType::Inner;
                added.other = i;
                added.otherColumn = fk.column;
                added.column = fk.refColumn.empty() ? primaryKeyOf(added.columns) : fk.refColumn;
                return;
            }
        }
    }
}

void editJoin(Tui& t, Query& q, int index) {
    if (index <= 0) {
        messageBox(t, "Join", "The first table is the starting point. Select a later table to change how it joins.");
        return;
    }
    QTable& tb = q.tables[static_cast<size_t>(index)];
    const int type = popupMenu(t, "Join " + tb.alias,
                               {"INNER JOIN - only matching rows", "LEFT JOIN - keep rows without a match",
                                "CROSS JOIN - every combination"},
                               static_cast<int>(tb.join));
    if (type < 0) {
        return;
    }
    if (type == 2) {
        tb.join = JoinType::Cross;
        return;
    }
    std::vector<std::string> others;
    for (int i = 0; i < index; ++i) {
        others.push_back(q.tables[static_cast<size_t>(i)].alias);
    }
    const int other = index == 1 ? 0 : popupMenu(t, "Join to which table?", others, tb.other);
    if (other < 0) {
        return;
    }
    const QTable& o = q.tables[static_cast<size_t>(other)];
    const std::vector<std::string> left = columnNames(o.columns);
    const int a = popupMenu(t, o.alias + " column", left);
    if (a < 0) {
        return;
    }
    const std::vector<std::string> right = columnNames(tb.columns);
    const int b = popupMenu(t, tb.alias + " column (equals " + left[static_cast<size_t>(a)] + ")", right);
    if (b < 0) {
        return;
    }
    tb.join = static_cast<JoinType>(type);
    tb.other = other;
    tb.otherColumn = left[static_cast<size_t>(a)];
    tb.column = right[static_cast<size_t>(b)];
}

void addTable(Tui& t, Db& db, Query& q) {
    std::string err;
    const std::vector<DbObject> objects = db.listObjects(err);
    std::vector<std::string> names;
    for (const auto& o : objects) {
        names.push_back(o.name);
    }
    if (names.empty()) {
        messageBox(t, "Add table", err.empty() ? "This database has no tables yet." : err, !err.empty());
        return;
    }
    const int sel = popupMenu(t, "Add a table to the query", names);
    if (sel < 0) {
        return;
    }
    const std::vector<ColumnInfo> cols = db.tableInfo(names[static_cast<size_t>(sel)], err);
    if (cols.empty()) {
        messageBox(t, "Add table", err.empty() ? "No columns" : err, true);
        return;
    }
    const int index = q.addTable(names[static_cast<size_t>(sel)], cols);
    if (index > 0) {
        guessJoin(db, q, index);
        if (q.tables[static_cast<size_t>(index)].join == JoinType::Cross &&
            confirmBox(t, "Join", "No foreign key links this table. Choose the join columns now?")) {
            editJoin(t, q, index);
        }
    }
}

using View = QueryBuilderView;

void drawCanvas(Tui& t, const Query& q, View& v, const Rect& r) {
    const bool focused = v.pane == kCanvas;
    t.box(r, "Tables", focused ? theme::BorderFocus : theme::Border, theme::Base);
    if (q.tables.empty()) {
        t.text(r.y + r.h / 2, r.x + 4, "Press  a  to add your first table.", theme::Accent, r.w - 8);
        return;
    }
    const int n = static_cast<int>(q.tables.size());
    v.table = std::clamp(v.table, 0, n - 1);
    v.column.resize(static_cast<size_t>(n), 0);
    const int perScreen = std::max(1, (r.w - 4 + kGapW) / (kBoxW + kGapW));
    v.firstTable = std::clamp(v.firstTable, std::max(0, v.table - perScreen + 1), v.table);

    for (int slot = 0; slot < perScreen && v.firstTable + slot < n; ++slot) {
        const int i = v.firstTable + slot;
        const QTable& tb = q.tables[static_cast<size_t>(i)];
        const bool here = focused && i == v.table;
        const Rect box{r.y + 1, r.x + 2 + slot * (kBoxW + kGapW), r.h - 2, std::min(kBoxW, r.w - 4)};
        t.box(box, tb.alias, here ? theme::BorderFocus : theme::Border, theme::Panel);

        std::string join = "starting table";
        if (i > 0 && tb.join == JoinType::Cross) {
            join = "⨯ cross join";
        } else if (i > 0) {
            join = std::string(tb.join == JoinType::Left ? "⟕ " : "⋈ ") +
                   q.tables[static_cast<size_t>(tb.other)].alias + "." + tb.otherColumn + " = " + tb.column;
        }
        t.text(box.y + 1, box.x + 1, join, i > 0 ? theme::Warn : theme::PanelMuted, box.w - 2);
        if (i > 0 && slot > 0) {
            t.text(box.y + 1, box.x - kGapW, tb.join == JoinType::Cross ? "  ⨯  " : "──⋈──", theme::Warn, kGapW);
        }

        const int view = std::max(1, box.h - 3);
        const int cur = std::clamp(v.column[static_cast<size_t>(i)], 0, static_cast<int>(tb.columns.size()) - 1);
        v.column[static_cast<size_t>(i)] = cur;
        const int scroll = std::max(0, cur - view + 1);
        for (int row = 0; row < view && scroll + row < static_cast<int>(tb.columns.size()); ++row) {
            const ColumnInfo& c = tb.columns[static_cast<size_t>(scroll + row)];
            const int fi = q.findField(i, c.name);
            const QField* f = fi >= 0 ? &q.fields[static_cast<size_t>(fi)] : nullptr;
            const bool hi = here && scroll + row == cur;
            const bool filtered = std::any_of(q.filters.begin(), q.filters.end(), [&](const QFilter& x) {
                return x.table == i && x.column == c.name;
            });
            const Style st = hi ? theme::CellSel : (f && f->show ? theme::Ok : theme::Panel);
            std::string line = f && f->show ? "[✓] " : "[ ] ";
            line += c.name;
            if (c.primaryKey) {
                line += " ◆";
            }
            std::string marks;
            if (filtered) {
                marks += "▽";
            }
            if (f && f->sort) {
                marks += f->sort == 1 ? "▲" : "▼";
            }
            if (f && f->agg != Agg::None) {
                marks += "Σ";
            }
            t.field(box.y + 2 + row, box.x + 1, box.w - 2, line, st);
            if (!marks.empty()) {
                t.text(box.y + 2 + row, box.x + box.w - 1 - Tui::width(marks), marks, st);
            }
        }
    }
    if (v.firstTable > 0) {
        t.text(r.y + r.h / 2, r.x + 1, "◀", theme::Accent);
    }
    if (v.firstTable + perScreen < n) {
        t.text(r.y + r.h / 2, r.x + r.w - 2, "▶", theme::Accent);
    }
}

void drawDesign(Tui& t, const Query& q, View& v, const Rect& r) {
    const bool focused = v.pane == kDesign;
    const int nFields = static_cast<int>(q.fields.size());
    const int nFilters = static_cast<int>(q.filters.size());
    v.item = std::clamp(v.item, 0, std::max(0, nFields + nFilters - 1));

    const int leftW = r.w / 2;
    const Rect cols{r.y, r.x, r.h, leftW};
    const Rect filt{r.y, r.x + leftW, r.h, r.w - leftW};
    const bool inFilters = nFilters > 0 && v.item >= nFields;
    t.box(cols, std::string("Output") + (q.distinct ? " · DISTINCT" : "") +
                    (q.limit > 0 ? " · limit " + std::to_string(q.limit) : ""),
          focused && !inFilters ? theme::BorderFocus : theme::Border, theme::Base);
    t.box(filt, "Filters", focused && inFilters ? theme::BorderFocus : theme::Border, theme::Base);

    const int view = std::max(1, r.h - 3);
    const int nameW = std::max(8, cols.w - 2 - 18);
    t.fill({r.y + 1, cols.x + 1, 1, cols.w - 2}, theme::Header);
    t.text(r.y + 1, cols.x + 2, "Field", theme::Header, nameW);
    t.text(r.y + 1, cols.x + 2 + nameW, "Show Sort Aggr", theme::Header, cols.w - 3 - nameW);
    if (v.item < nFields) {
        v.fieldScroll = std::clamp(v.fieldScroll, std::max(0, v.item - view + 1), v.item);
    }
    v.fieldScroll = std::clamp(v.fieldScroll, 0, std::max(0, nFields - 1));
    for (int i = 0; i < view && v.fieldScroll + i < nFields; ++i) {
        const int idx = v.fieldScroll + i;
        const QField& f = q.fields[static_cast<size_t>(idx)];
        const Style st = focused && idx == v.item ? theme::CellSel : theme::Base;
        const int y = r.y + 2 + i;
        t.fill({y, cols.x + 1, 1, cols.w - 2}, st);
        std::string label = f.custom() ? "= " + f.expression : q.tables[static_cast<size_t>(f.table)].alias + "." + f.column;
        if (!f.alias.empty()) {
            label += "  → " + f.alias;
        }
        t.text(y, cols.x + 2, label, st, nameW - 1);
        t.text(y, cols.x + 2 + nameW,
               std::string(f.show ? " ✓   " : " ·   ") + (f.sort == 1 ? "▲    " : f.sort == 2 ? "▼    " : "     ") +
                   aggName(f.agg),
               st, cols.w - 3 - nameW);
    }
    if (nFields == 0) {
        t.text(r.y + 2, cols.x + 2, "All columns (*)", theme::Muted, cols.w - 4);
    }

    if (inFilters) {
        const int idx = v.item - nFields;
        v.filterScroll = std::clamp(v.filterScroll, std::max(0, idx - view), idx);
    }
    v.filterScroll = std::clamp(v.filterScroll, 0, std::max(0, nFilters - 1));
    for (int i = 0; i < view + 1 && v.filterScroll + i < nFilters; ++i) {
        const int idx = v.filterScroll + i;
        const QFilter& f = q.filters[static_cast<size_t>(idx)];
        const Style st = focused && nFields + idx == v.item ? theme::CellSel : theme::Base;
        std::string left = q.tables[static_cast<size_t>(f.table)].alias + "." + f.column;
        if (f.agg != Agg::None) {
            left = std::string(aggName(f.agg)) + "(" + left + ")";
        }
        std::string text = idx == 0 ? "     " : (f.orBefore ? "OR   " : "AND  ");
        text += left + " " + f.op;
        if (operatorArity(f.op) >= 1) {
            text += " " + f.value;
        }
        if (operatorArity(f.op) == 2) {
            text += " and " + f.value2;
        }
        t.field(r.y + 1 + i, filt.x + 1, filt.w - 2, " " + text, st);
    }
    if (nFilters == 0) {
        t.text(r.y + 1, filt.x + 2, "No filters. Press f on a column.", theme::Muted, filt.w - 4);
    }
}

void showFullResult(Tui& t, const QueryResult& res) {
    Grid grid;
    while (true) {
        t.begin();
        t.titleBar("Query result", std::to_string(res.rows.size()) + " row(s)" + (res.truncated ? " (truncated)" : ""));
        grid.draw(t, {1, 0, t.rows() - 2, t.cols()}, res.columns, res.rows, true);
        t.statusBar("↑↓←→:move|PgUp PgDn:page|Enter:view cell|Esc:back");
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return;
        }
        if (k.key == Key::Enter && !res.rows.empty()) {
            messageBox(t, res.columns[static_cast<size_t>(grid.col)],
                       res.rows[static_cast<size_t>(grid.row)][static_cast<size_t>(grid.col)].display());
        }
        grid.handle(k, static_cast<int>(res.rows.size()), static_cast<int>(res.columns.size()));
    }
}

}  // namespace

bool askCondition(Tui& t, const std::string& column, std::string& op, std::string& value, std::string& value2) {
    const std::vector<std::string>& ops = filterOperators();
    const auto it = std::find(ops.begin(), ops.end(), op);
    const int start = it == ops.end() ? 0 : static_cast<int>(it - ops.begin());
    const int sel = popupMenu(t, "Filter " + column, ops, start);
    if (sel < 0) {
        return false;
    }
    const std::string chosen = ops[static_cast<size_t>(sel)];
    std::string first = value;
    std::string second = value2;
    if (operatorArity(chosen) >= 1) {
        const std::string label = column + " " + chosen + (chosen == "IN" ? "  (comma separated)" : "");
        const auto v = inputBox(t, "Value", label, first);
        if (!v) {
            return false;
        }
        first = *v;
    }
    if (operatorArity(chosen) == 2) {
        const auto v = inputBox(t, "Value", "and", second);
        if (!v) {
            return false;
        }
        second = *v;
    }
    op = chosen;
    value = first;
    value2 = second;
    return true;
}

// ---- saved queries ------------------------------------------------------------------
//
// One line per query in the user's config folder: the name, a tab, then Query::serialize().

struct SavedQuery {
    std::string name;
    std::string text;
};

std::vector<SavedQuery> loadSaved() {
    std::vector<SavedQuery> out;
    const std::string file = recent::configFile("queries.txt");
    if (file.empty()) {
        return out;
    }
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t tab = line.find('\t');
        if (tab != std::string::npos && tab > 0) {
            out.push_back({line.substr(0, tab), line.substr(tab + 1)});
        }
    }
    return out;
}

bool storeSaved(const std::vector<SavedQuery>& list) {
    const std::string file = recent::configFile("queries.txt");
    if (file.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    for (const auto& s : list) {
        out << s.name << '\t' << s.text << '\n';
    }
    return static_cast<bool>(out);
}

void saveQuery(Tui& t, const Query& q) {
    if (q.tables.empty()) {
        return;
    }
    auto name = inputBox(t, "Save query", "Name:", q.tables.front().name + " query");
    if (!name) {
        return;
    }
    std::string clean;
    for (const char c : *name) {
        clean += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    }
    while (!clean.empty() && clean.back() == ' ') {
        clean.pop_back();
    }
    if (clean.empty()) {
        return;
    }
    std::vector<SavedQuery> list = loadSaved();
    bool replaced = false;
    for (auto& s : list) {
        if (s.name == clean) {
            if (!confirmBox(t, "Replace", "A saved query named \"" + clean + "\" exists. Replace it?")) {
                return;
            }
            s.text = q.serialize();
            replaced = true;
        }
    }
    if (!replaced) {
        list.push_back({clean, q.serialize()});
    }
    if (!storeSaved(list)) {
        messageBox(t, "Not saved", "The saved queries file could not be written.", true);
    }
}

// Returns true when `q` was replaced.
bool openSavedQuery(Tui& t, const Db& db, Query& q) {
    while (true) {
        std::vector<SavedQuery> list = loadSaved();
        if (list.empty()) {
            messageBox(t, "Saved queries", "Nothing saved yet. Press  w  to save the current query.");
            return false;
        }
        std::vector<std::string> names;
        for (const auto& s : list) {
            names.push_back(s.name);
        }
        const int pick = popupMenu(t, "Saved queries", names);
        if (pick < 0) {
            return false;
        }
        const int what = popupMenu(t, list[static_cast<size_t>(pick)].name, {"Open", "Delete"});
        if (what == 1) {
            if (confirmBox(t, "Delete", "Delete the saved query \"" + list[static_cast<size_t>(pick)].name + "\"?")) {
                list.erase(list.begin() + pick);
                storeSaved(list);
            }
            continue;
        }
        if (what != 0) {
            continue;
        }
        Query loaded;
        std::string err;
        if (!Query::deserialize(list[static_cast<size_t>(pick)].text, loaded, db, err)) {
            messageBox(t, "Cannot open", err, true);
            continue;
        }
        q = std::move(loaded);
        return true;
    }
}

std::optional<std::string> runQueryBuilder(Tui& t, Db& db, QueryBuilderState& state,
                                           const std::function<bool(const KeyEvent&)>& leave) {
    Query& q = state.query;
    View& v = state.view;
    std::vector<std::string>& undo = state.undo;
    std::vector<std::string>& redo = state.redo;
    Grid grid;
    std::string lastSql;
    std::vector<Value> lastBinds;
    QueryResult preview;

    // Tables may have been changed or dropped since the query was built.
    for (const auto& tb : q.tables) {
        std::string err;
        const std::vector<ColumnInfo> cols = db.tableInfo(tb.name, err);
        if (columnNames(cols) != columnNames(tb.columns)) {
            // Keep the query when it still fits the changed tables.
            Query updated;
            if (Query::deserialize(q.serialize(), updated, db, err)) {
                q = std::move(updated);
            } else {
                messageBox(t, "Query cleared", "Its tables changed: " + err, true);
                q = Query{};
            }
            v = View{};
            v.column.assign(q.tables.size(), 0);
            break;
        }
    }
    if (!state.started && q.tables.empty()) {
        addTable(t, db, q);
    }
    state.started = true;

    while (true) {
        std::vector<Value> binds;
        const std::string sql = q.sql(db, &binds, 50);
        if (sql != lastSql || binds != lastBinds) {
            lastSql = sql;
            lastBinds = binds;
            preview = sql.empty() ? QueryResult{} : db.execute(sql, binds, 1500);
            grid.reset();
        }

        t.begin();
        t.titleBar("Visual query builder", db.path());
        const int body = t.rows() - 2;
        const int canvasH = std::max(6, body * 40 / 100);
        const int designH = std::max(5, body * 24 / 100);
        const int bottomY = 1 + canvasH + designH;
        const int bottomH = std::max(4, t.rows() - 1 - bottomY);
        drawCanvas(t, q, v, {1, 0, canvasH, t.cols()});
        drawDesign(t, q, v, {1 + canvasH, 0, designH, t.cols()});

        const int sqlW = t.cols() >= 80 ? t.cols() * 2 / 5 : 0;
        if (sqlW > 0) {
            const Rect r{bottomY, 0, bottomH, sqlW};
            t.box(r, "SQL", theme::Border, theme::Panel);
            TextBuffer shown;
            shown.multiline = true;
            shown.text = q.sql(db, nullptr);
            shown.draw(t, {r.y + 1, r.x + 2, r.h - 2, r.w - 4}, theme::Panel, false, true);
        }
        const Rect res{bottomY, sqlW, bottomH, t.cols() - sqlW};
        std::string title = "Preview";
        if (preview.ok) {
            title += " · " + std::to_string(preview.rows.size()) + " row(s), first 50 at most";
        }
        t.box(res, title, v.pane == kResults ? theme::BorderFocus : theme::Border, theme::Base);
        if (preview.ok) {
            grid.draw(t, {res.y + 1, res.x + 1, res.h - 2, res.w - 2}, preview.columns, preview.rows,
                      v.pane == kResults);
        } else {
            t.text(res.y + 1, res.x + 2, preview.error, theme::Error, res.w - 4);
        }

        const char* hints = "Tab:pane|a:add table|F5:run|e:to console|z:undo|w:save|o:open|F1:help|F6 F7:tabs|Esc:back";
        if (v.pane == kCanvas) {
            hints = "Space:show|f:filter|s:sort|g:aggregate|n:name|*:all|j:join|a:add table|z:undo|w:save|o:open|F1:help";
        } else if (v.pane == kDesign) {
            hints = "Space:show/AND-OR|Enter:edit|s:sort|g:aggregate|n:name|m:calc|[ ]:reorder|Del:remove|z:undo|F1:help";
        }
        t.statusBar(hints);
        t.flush();

        const KeyEvent k = t.readKey();
        const int nTables = static_cast<int>(q.tables.size());
        const int nFields = static_cast<int>(q.fields.size());
        const int nFilters = static_cast<int>(q.filters.size());

        // The state before this key, so a change can be undone.
        const std::string before = q.serialize();
        bool history = false;  // set by undo and redo themselves

        // ---- keys that work in every pane
        if (leave(k)) {
            return std::nullopt;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return std::nullopt;
        }
        if (k.is('z') || k.isCtrl('z') || k.is('y') || k.isCtrl('y')) {
            const bool isUndo = k.is('z') || k.isCtrl('z');
            auto& from = isUndo ? undo : redo;
            auto& to = isUndo ? redo : undo;
            history = true;
            while (!from.empty()) {
                Query restored;
                std::string err;
                const std::string target = from.back();
                from.pop_back();
                if (Query::deserialize(target, restored, db, err)) {
                    to.push_back(before);
                    q = std::move(restored);
                    break;
                }
            }
            v.column.resize(q.tables.size(), 0);
            v.table = std::clamp(v.table, 0, std::max(0, static_cast<int>(q.tables.size()) - 1));
        } else if (k.is('m') && nTables > 0 && v.pane != kResults) {
            // A column computed from an SQL expression; on a calculated column it edits that one.
            QField* target = nullptr;
            if (v.pane == kDesign && v.item < nFields && q.fields[static_cast<size_t>(v.item)].custom()) {
                target = &q.fields[static_cast<size_t>(v.item)];
            }
            const auto text = inputBox(t, "Calculated column", "SQL expression (e.g. price * qty):",
                                       target ? target->expression : std::string());
            if (text && !text->empty()) {
                if (target) {
                    target->expression = *text;
                } else {
                    QField f;
                    f.table = -1;
                    f.expression = *text;
                    f.alias = "calc";
                    q.fields.push_back(f);
                    v.pane = kDesign;
                    v.item = static_cast<int>(q.fields.size()) - 1;
                }
            }
        } else if (k.is('w')) {
            saveQuery(t, q);
        } else if (k.is('o')) {
            if (openSavedQuery(t, db, q)) {
                v = View{};
                v.column.assign(q.tables.size(), 0);
            }
        } else if (k.key == Key::Tab) {
            v.pane = (v.pane + 1) % 3;
        } else if (k.key == Key::BackTab) {
            v.pane = (v.pane + 2) % 3;
        } else if (k.key == Key::F1 || k.is('?')) {
            messageBox(t, "Query builder help", kHelp);
        } else if (k.is('a')) {
            addTable(t, db, q);
            v.table = std::max(0, static_cast<int>(q.tables.size()) - 1);
            v.pane = kCanvas;
        } else if ((k.key == Key::F5 || k.is('r')) && nTables > 0) {
            std::vector<Value> full;
            const std::string all = q.sql(db, &full);
            const QueryResult result = db.execute(all, full);
            if (result.ok) {
                showFullResult(t, result);
            } else {
                messageBox(t, "Query failed", result.error, true);
            }
        } else if (k.is('e') && nTables > 0) {
            return q.sql(db, nullptr) + ";";
        } else if (k.is('u')) {
            q.distinct = !q.distinct;
        } else if (k.is('l')) {
            const auto s = inputBox(t, "Row limit", "Maximum rows (0 = no limit):", std::to_string(q.limit));
            if (s) {
                q.limit = std::max(0, std::atoi(s->c_str()));
            }
        } else if (k.is('c')) {
            if (confirmBox(t, "Clear", "Remove every table from this query?")) {
                q = Query{};
                v = View{};
            }
        } else if (v.pane == kResults) {
            if (preview.ok) {
                grid.handle(k, static_cast<int>(preview.rows.size()), static_cast<int>(preview.columns.size()));
            }
        } else if (v.pane == kCanvas && nTables > 0) {
            const QTable& tb = q.tables[static_cast<size_t>(v.table)];
            int& cur = v.column[static_cast<size_t>(v.table)];
            const std::string column = tb.columns[static_cast<size_t>(cur)].name;
            if (k.key == Key::Left) {
                v.table = std::max(0, v.table - 1);
            } else if (k.key == Key::Right) {
                v.table = std::min(nTables - 1, v.table + 1);
            } else if (k.key == Key::Up) {
                cur = std::max(0, cur - 1);
            } else if (k.key == Key::Down) {
                cur = std::min(static_cast<int>(tb.columns.size()) - 1, cur + 1);
            } else if (k.is(' ') || k.key == Key::Enter) {
                QField& f = ensureField(q, v.table, column);
                f.show = !f.show;
                pruneFields(q);
            } else if (k.is('s')) {
                QField& f = ensureField(q, v.table, column);
                f.sort = (f.sort + 1) % 3;
                pruneFields(q);
            } else if (k.is('g')) {
                Agg agg = Agg::None;
                const int i = q.findField(v.table, column);
                if (i >= 0) {
                    agg = q.fields[static_cast<size_t>(i)].agg;
                }
                if (pickAggregate(t, agg)) {
                    QField& f = ensureField(q, v.table, column);
                    f.agg = agg;
                    f.show = true;
                }
            } else if (k.is('f')) {
                QFilter f;
                f.table = v.table;
                f.column = column;
                const int i = q.findField(v.table, column);
                const Agg agg = i >= 0 ? q.fields[static_cast<size_t>(i)].agg : Agg::None;
                if (agg != Agg::None &&
                    confirmBox(t, "Filter", std::string("Filter the ") + aggName(agg) + " result instead of single rows?")) {
                    f.agg = agg;
                }
                if (askCondition(t, column, f.op, f.value, f.value2)) {
                    if (nFilters > 0) {
                        f.orBefore = popupMenu(t, "Combine with the filters above",
                                               {"AND - must match too", "OR - either may match"}) == 1;
                    }
                    q.filters.push_back(f);
                }
            } else if (k.is('n')) {
                const int i = q.findField(v.table, column);
                const auto name = inputBox(t, "Output name", "Show " + column + " as (empty for the default):",
                                           i >= 0 ? q.fields[static_cast<size_t>(i)].alias : std::string());
                if (name) {
                    QField& f = ensureField(q, v.table, column);
                    f.alias = *name;
                    if (f.alias.empty()) {
                        pruneFields(q);
                    } else {
                        f.show = true;
                    }
                }
            } else if (k.is('*')) {
                bool all = true;
                for (const auto& c : tb.columns) {
                    const int i = q.findField(v.table, c.name);
                    all = all && i >= 0 && q.fields[static_cast<size_t>(i)].show;
                }
                for (const auto& c : tb.columns) {
                    ensureField(q, v.table, c.name).show = !all;
                }
                pruneFields(q);
            } else if (k.is('j')) {
                editJoin(t, q, v.table);
            } else if (k.key == Key::Delete || k.is('x')) {
                if (confirmBox(t, "Remove table", "Remove " + tb.alias + " from the query?")) {
                    q.removeTable(v.table);
                    v.column.erase(v.column.begin() + v.table);
                    v.table = std::max(0, v.table - 1);
                }
            }
        } else if (v.pane == kDesign && nFields + nFilters > 0) {
            const bool isField = v.item < nFields;
            const size_t fi = static_cast<size_t>(isField ? v.item : v.item - nFields);
            if (k.key == Key::Up) {
                v.item = std::max(0, v.item - 1);
            } else if (k.key == Key::Down) {
                v.item = std::min(nFields + nFilters - 1, v.item + 1);
            } else if (k.key == Key::Left) {
                v.item = 0;
            } else if (k.key == Key::Right && nFilters > 0) {
                v.item = nFields;
            } else if (k.key == Key::Delete || k.is('x')) {
                if (isField) {
                    q.fields.erase(q.fields.begin() + static_cast<std::ptrdiff_t>(fi));
                } else {
                    q.filters.erase(q.filters.begin() + static_cast<std::ptrdiff_t>(fi));
                }
            } else if (isField) {
                QField& f = q.fields[fi];
                if (k.is(' ')) {
                    f.show = !f.show;
                    pruneFields(q);
                } else if (k.is('s') || k.key == Key::Enter) {
                    f.sort = (f.sort + 1) % 3;
                    pruneFields(q);
                } else if (k.is('g')) {
                    pickAggregate(t, f.agg);
                } else if (k.is('n')) {
                    const auto name = inputBox(t, "Output name", "Show this column as (empty for the default):", f.alias);
                    if (name) {
                        f.alias = *name;
                    }
                } else if (k.is('[') && fi > 0) {
                    std::swap(q.fields[fi], q.fields[fi - 1]);
                    --v.item;
                } else if (k.is(']') && fi + 1 < q.fields.size()) {
                    std::swap(q.fields[fi], q.fields[fi + 1]);
                    ++v.item;
                }
            } else {
                QFilter& f = q.filters[fi];
                if (k.is(' ')) {
                    f.orBefore = !f.orBefore;
                } else if (k.key == Key::Enter) {
                    askCondition(t, f.column, f.op, f.value, f.value2);
                } else if (k.is('g')) {
                    pickAggregate(t, f.agg);
                }
            }
        }

        if (!history) {
            const std::string after = q.serialize();
            if (after != before) {
                undo.push_back(before);
                if (undo.size() > 100) {
                    undo.erase(undo.begin());
                }
                redo.clear();
            }
        }
    }
}
