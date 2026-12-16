#include "tabledialog.h"

#include "widgets.h"

#include <algorithm>

namespace {

enum Cell { kName = 0, kType, kPk, kNotNull, kUnique, kDefault, kCellCount };

struct Row {
    TextBuffer name;
    TextBuffer type;
    TextBuffer def;
    bool pk = false;
    bool notNull = false;
    bool unique = false;
};

Row makeRow(const TableCreateColumn& c) {
    Row r;
    r.name.set(c.name);
    r.type.set(c.type);
    r.def.set(c.defaultValue);
    r.pk = c.primaryKey;
    r.notNull = c.notNull;
    r.unique = c.unique;
    return r;
}

}  // namespace

bool tableDialog(Tui& t, const TableDialogOptions& options, std::string& name, std::vector<TableCreateColumn>& columns) {
    const std::string defaultType = options.types.size() > 1 ? options.types[1] : "TEXT";
    std::vector<Row> rows;
    for (const auto& c : columns) {
        rows.push_back(makeRow(c));
    }
    if (rows.empty()) {
        TableCreateColumn first;
        if (options.askName && options.forNewTable) {
            first.name = "id";
            first.type = options.types.empty() ? "INTEGER" : options.types[0];
            first.primaryKey = true;
        } else {
            first.type = defaultType;
        }
        rows.push_back(makeRow(first));
    }
    TextBuffer tableName;
    tableName.set(name);

    int row = options.askName ? -1 : 0;  // -1 is the table name
    int cell = kName;
    int scroll = 0;
    std::string error;
    Backdrop back(t);

    auto usable = [&](int c) {
        if (c == kPk || c == kUnique) {
            return options.forNewTable;
        }
        return true;
    };
    auto next = [&](int dir) {
        // Walks the cells in reading order, skipping the ones this dialog hides.
        do {
            if (row < 0) {
                row = 0;
                cell = kName;
            } else {
                cell += dir;
                if (cell >= kCellCount) {
                    cell = kName;
                    ++row;
                } else if (cell < 0) {
                    cell = kCellCount - 1;
                    --row;
                }
            }
            if (row >= static_cast<int>(rows.size())) {
                row = options.askName ? -1 : 0;
                cell = kName;
                return;
            }
            if (row < 0 && !options.askName) {
                row = static_cast<int>(rows.size()) - 1;
                cell = kCellCount - 1;
            }
            if (row < 0) {
                return;
            }
        } while (!usable(cell));
    };

    auto validate = [&]() {
        if (options.askName) {
            if (tableName.text.empty() || !Db::validIdent(tableName.text)) {
                row = -1;
                error = "The table name must use letters, digits and _, starting with a letter or _.";
                return false;
            }
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].name.text.empty() || !Db::validIdent(rows[i].name.text)) {
                row = static_cast<int>(i);
                cell = kName;
                error = "Column " + std::to_string(i + 1) + ": use letters, digits and _, starting with a letter or _.";
                return false;
            }
            if (rows[i].type.text.empty()) {
                row = static_cast<int>(i);
                cell = kType;
                error = "Column " + rows[i].name.text + " needs a type.";
                return false;
            }
            for (size_t j = 0; j < i; ++j) {
                std::string a = rows[i].name.text;
                std::string b = rows[j].name.text;
                std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return std::tolower(c); });
                std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return std::tolower(c); });
                if (a == b) {
                    row = static_cast<int>(i);
                    cell = kName;
                    error = "Two columns are called " + rows[i].name.text + ".";
                    return false;
                }
            }
        }
        return true;
    };

    while (true) {
        back.draw();
        const int width = std::clamp(t.cols() - 4, 60, 104);
        const int n = static_cast<int>(rows.size());
        const int topRows = options.askName ? 3 : 1;
        const int height = std::clamp(topRows + n + 7, 12, std::max(12, t.rows() - 2));
        const Rect r = centered(t, height, width);
        drawDialog(t, r, options.title);
        int y = r.y + 1;
        if (options.askName) {
            t.text(y, r.x + 2, "Table name", row == -1 ? theme::PanelAccent : theme::Panel, 12);
            tableName.draw(t, {y, r.x + 15, 1, std::min(40, r.w - 18)}, row == -1 ? theme::InputFocus : theme::Input, row == -1);
            y += 2;
        }
        const int nameW = 22, typeW = 14;
        const int xName = r.x + 2;
        const int xType = xName + nameW + 2;
        const int xPk = xType + typeW + 2;
        const int xNn = xPk + 5;
        const int xUq = xNn + 5;
        const int xDef = xUq + 6;
        const int defW = std::max(6, r.x + r.w - 3 - xDef);
        t.fill({y, r.x + 1, 1, r.w - 2}, theme::Header);
        t.text(y, xName, "Column", theme::Header, nameW);
        t.text(y, xType, "Type", theme::Header, typeW);
        if (options.forNewTable) {
            t.text(y, xPk, "PK", theme::Header);
            t.text(y, xUq, "UQ", theme::Header);
        }
        t.text(y, xNn, "NN", theme::Header);
        t.text(y, xDef, "Default", theme::Header, defW);
        ++y;

        const int view = std::max(1, r.y + r.h - 4 - y);
        if (row >= 0) {
            scroll = std::clamp(scroll, std::max(0, row - view + 1), row);
        }
        scroll = std::clamp(scroll, 0, std::max(0, n - view));
        for (int i = 0; i < view && scroll + i < n; ++i) {
            const int idx = scroll + i;
            Row& rw = rows[static_cast<size_t>(idx)];
            const int yy = y + i;
            const bool here = idx == row;
            auto textCell = [&](TextBuffer& b, int x, int w, int which) {
                const bool f = here && cell == which;
                b.draw(t, {yy, x, 1, w}, f ? theme::InputFocus : theme::Input, f);
            };
            auto toggle = [&](bool on, int x, int which) {
                const bool f = here && cell == which;
                t.text(yy, x, on ? "[x]" : "[ ]", f ? theme::CellSel : theme::Panel);
            };
            textCell(rw.name, xName, nameW, kName);
            textCell(rw.type, xType, typeW, kType);
            if (options.forNewTable) {
                toggle(rw.pk, xPk, kPk);
                toggle(rw.unique && !rw.pk, xUq, kUnique);
            }
            toggle(rw.notNull || rw.pk, xNn, kNotNull);
            textCell(rw.def, xDef, defW, kDefault);
        }
        if (scroll > 0) {
            t.text(y - 1, r.x + r.w - 3, "▲", theme::Header);
        }
        if (scroll + view < n) {
            t.text(y + view - 1, r.x + r.w - 3, "▼", theme::Accent);
        }

        if (!error.empty()) {
            t.text(r.y + r.h - 3, r.x + 2, "✗ " + error, theme::Error, r.w - 4);
        } else if (row >= 0 && cell == kType) {
            t.text(r.y + r.h - 3, r.x + 2, "Type any SQL type, or press Enter to pick one", theme::PanelMuted, r.w - 4);
        } else if (row >= 0 && cell == kDefault) {
            t.text(r.y + r.h - 3, r.x + 2, "Default: a value (text is quoted for you) or SQL such as CURRENT_TIMESTAMP", theme::PanelMuted, r.w - 4);
        }
        t.text(r.y + r.h - 2, r.x + 2,
               options.maxColumns == 1 ? "Tab next · Space toggle · Ctrl+S save · Esc cancel"
                                       : "Tab next · Space toggle · Ins add column · Ctrl+D remove · Ctrl+S create · Esc cancel",
               theme::PanelMuted, r.w - 4);
        t.flush();

        const KeyEvent k = t.readKey();
        if (k.key == Key::Resize) {
            continue;
        }
        error.clear();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            bool typed = !tableName.text.empty();
            for (const auto& rw : rows) {
                typed = typed || !rw.name.text.empty();
            }
            if (!typed || confirmBox(t, "Cancel", "Discard what you entered?", true)) {
                return false;
            }
            continue;
        }
        if (k.isCtrl('s') || k.key == Key::F5) {
            if (validate()) {
                break;
            }
            continue;
        }
        if (k.key == Key::Tab) {
            next(1);
            continue;
        }
        if (k.key == Key::BackTab) {
            next(-1);
            continue;
        }
        if (k.key == Key::Up) {
            if (row > (options.askName ? -1 : 0)) {
                --row;
                if (row >= 0 && !usable(cell)) {
                    cell = kName;
                }
            }
            continue;
        }
        if (k.key == Key::Down) {
            if (row + 1 < n) {
                ++row;
            }
            continue;
        }
        if ((k.key == Key::Insert || k.isCtrl('n')) && options.maxColumns != 1 &&
            (options.maxColumns == 0 || rows.size() < options.maxColumns)) {
            TableCreateColumn blank;
            blank.type = defaultType;
            rows.insert(rows.begin() + std::max(0, row) + (row >= 0 ? 1 : 0), makeRow(blank));
            row = row >= 0 ? row + 1 : 0;
            cell = kName;
            continue;
        }
        if (k.isCtrl('d') && options.maxColumns != 1 && row >= 0 && rows.size() > 1) {
            rows.erase(rows.begin() + row);
            row = std::min(row, static_cast<int>(rows.size()) - 1);
            continue;
        }
        if (row < 0) {
            if (k.key == Key::Enter) {
                next(1);
            } else {
                tableName.handle(k);
            }
            continue;
        }
        Row& rw = rows[static_cast<size_t>(row)];
        if (cell == kPk || cell == kNotNull || cell == kUnique) {
            if (k.is(' ') || k.key == Key::Enter) {
                bool& flag = cell == kPk ? rw.pk : cell == kNotNull ? rw.notNull : rw.unique;
                flag = !flag;
                if (cell == kPk && rw.pk) {
                    rw.notNull = true;
                    rw.unique = false;
                }
            } else if (k.key == Key::Left) {
                next(-1);
            } else if (k.key == Key::Right) {
                next(1);
            }
            continue;
        }
        if (cell == kType && k.key == Key::Enter && !options.types.empty()) {
            std::vector<std::string> items;
            for (const auto& type : options.types) {
                if (type != "Custom...") {
                    items.push_back(type);
                }
            }
            const int pick = popupMenu(t, "Column type", items, 0);
            if (pick >= 0) {
                rw.type.set(items[static_cast<size_t>(pick)]);
            }
            continue;
        }
        if (k.key == Key::Enter) {
            next(1);
            continue;
        }
        TextBuffer& active = cell == kName ? rw.name : cell == kType ? rw.type : rw.def;
        active.handle(k);
    }

    name = tableName.text;
    columns.clear();
    for (auto& rw : rows) {
        TableCreateColumn c;
        c.name = rw.name.text;
        c.type = rw.type.text;
        c.primaryKey = options.forNewTable && rw.pk;
        c.notNull = rw.notNull || c.primaryKey;
        c.unique = options.forNewTable && rw.unique && !rw.pk;
        c.defaultValue = rw.def.text;
        columns.push_back(std::move(c));
    }
    return true;
}
