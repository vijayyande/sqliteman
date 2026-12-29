#include "widgets.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace {

size_t prevChar(const std::string& s, size_t i) {
    if (i == 0) {
        return 0;
    }
    --i;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        --i;
    }
    return i;
}

size_t nextChar(const std::string& s, size_t i) {
    if (i >= s.size()) {
        return s.size();
    }
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        ++i;
    }
    return i;
}

size_t lineStart(const std::string& s, size_t i) {
    if (i == 0) {
        return 0;
    }
    const size_t nl = s.rfind('\n', i - 1);
    return nl == std::string::npos ? 0 : nl + 1;
}

size_t lineEnd(const std::string& s, size_t i) {
    const size_t nl = s.find('\n', i);
    return nl == std::string::npos ? s.size() : nl;
}

// Byte offset of the character `column` characters into the line at `start`.
size_t atColumn(const std::string& s, size_t start, int column) {
    const size_t end = lineEnd(s, start);
    size_t i = start;
    for (int c = 0; c < column && i < end; ++c) {
        i = nextChar(s, i);
    }
    return i;
}

int charCount(const std::string& s, size_t from, size_t to) {
    int n = 0;
    for (size_t i = from; i < to; i = nextChar(s, i)) {
        ++n;
    }
    return n;
}

bool isSqlKeyword(std::string word) {
    static const std::set<std::string> words = {
        "ADD",     "ALL",    "ALTER",  "AND",     "AS",      "ASC",    "AVG",    "BEGIN",   "BETWEEN",
        "BY",      "CASE",   "COMMIT", "COUNT",   "CREATE",  "CROSS",  "DELETE", "DESC",    "DISTINCT",
        "DROP",    "ELSE",   "END",    "ESCAPE",  "EXISTS",  "FROM",   "GROUP",  "HAVING",  "IN",
        "INDEX",   "INNER",  "INSERT", "INTO",    "IS",      "JOIN",   "KEY",    "LEFT",    "LIKE",
        "LIMIT",   "MAX",    "MIN",    "NOT",     "NULL",    "OFFSET", "ON",     "OR",      "ORDER",
        "OUTER",   "PRAGMA", "PRIMARY", "ROLLBACK", "SELECT", "SET",   "SUM",    "TABLE",   "THEN",
        "UNION",   "UPDATE", "VALUES", "VIEW",    "WHEN",    "WHERE",  "WITH"};
    for (char& c : word) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return words.count(word) > 0;
}

// Style for every byte of a SQL text.
std::vector<Style> highlightSql(const std::string& s, const Style& base) {
    std::vector<Style> out(s.size(), base);
    auto paint = [&](size_t from, size_t to, Style st) {
        st.bg = base.bg;
        for (size_t i = from; i < to && i < s.size(); ++i) {
            out[i] = st;
        }
    };
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\'') {
            size_t j = s.find('\'', i + 1);
            j = j == std::string::npos ? s.size() : j + 1;
            paint(i, j, theme::SqlString);
            i = j;
        } else if (std::isalpha(c) || c == '_') {
            size_t j = i;
            while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) {
                ++j;
            }
            if (isSqlKeyword(s.substr(i, j - i))) {
                paint(i, j, theme::SqlKeyword);
            }
            i = j;
        } else if (std::isdigit(c)) {
            size_t j = i;
            while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.')) {
                ++j;
            }
            paint(i, j, theme::SqlNumber);
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

std::vector<std::string> wrap(const std::string& text, int width) {
    std::vector<std::string> out;
    std::string line;
    int w = 0;
    for (size_t i = 0; i < text.size();) {
        const size_t n = nextChar(text, i);
        const std::string ch = text.substr(i, n - i);
        i = n;
        if (ch == "\n") {
            out.push_back(line);
            line.clear();
            w = 0;
            continue;
        }
        const int cw = Tui::width(ch);
        if (w + cw > width) {
            out.push_back(line);
            line.clear();
            w = 0;
        }
        line += ch;
        w += cw;
    }
    out.push_back(line);
    return out;
}

bool looksNumeric(const std::string& s) {
    Value v = Value::guess(s);
    return v.type == Value::Type::Integer || v.type == Value::Type::Real;
}

}  // namespace

// ---- TextBuffer -------------------------------------------------------------

void TextBuffer::set(const std::string& s) {
    text = s;
    cursor = s.size();
    scrollX = scrollY = 0;
}

void TextBuffer::insert(const std::string& s) {
    text.insert(cursor, s);
    cursor += s.size();
}

bool TextBuffer::handle(const KeyEvent& k) {
    cursor = std::min(cursor, text.size());
    switch (k.key) {
    case Key::Char:
        insert(k.text);
        return true;
    case Key::Enter:
        if (!multiline) {
            return false;
        }
        insert("\n");
        return true;
    case Key::Backspace:
        if (cursor > 0) {
            const size_t p = prevChar(text, cursor);
            text.erase(p, cursor - p);
            cursor = p;
        }
        return true;
    case Key::Delete:
        if (cursor < text.size()) {
            text.erase(cursor, nextChar(text, cursor) - cursor);
        }
        return true;
    case Key::Left:
        cursor = prevChar(text, cursor);
        return true;
    case Key::Right:
        cursor = nextChar(text, cursor);
        return true;
    case Key::Home:
        cursor = lineStart(text, cursor);
        return true;
    case Key::End:
        cursor = lineEnd(text, cursor);
        return true;
    case Key::Up: {
        const size_t start = lineStart(text, cursor);
        if (!multiline || start == 0) {
            return false;
        }
        cursor = atColumn(text, lineStart(text, start - 1), charCount(text, start, cursor));
        return true;
    }
    case Key::Down: {
        const size_t end = lineEnd(text, cursor);
        if (!multiline || end == text.size()) {
            return false;
        }
        cursor = atColumn(text, end + 1, charCount(text, lineStart(text, cursor), cursor));
        return true;
    }
    case Key::Ctrl:
        if (k.ctrl == 'u') {
            const size_t start = lineStart(text, cursor);
            text.erase(start, cursor - start);
            cursor = start;
            return true;
        }
        return false;
    default:
        return false;
    }
}

void TextBuffer::draw(Tui& t, const Rect& r, const Style& style, bool focused, bool sql) {
    if (r.h <= 0 || r.w <= 0) {
        return;
    }
    t.fill(r, style);
    cursor = std::min(cursor, text.size());
    const size_t curStart = lineStart(text, cursor);
    const int curLine = static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(curStart), '\n'));
    const int curCol = charCount(text, curStart, cursor);
    if (curLine < scrollY) {
        scrollY = curLine;
    }
    if (curLine >= scrollY + r.h) {
        scrollY = curLine - r.h + 1;
    }
    if (curCol < scrollX) {
        scrollX = curCol;
    }
    if (curCol >= scrollX + r.w) {
        scrollX = curCol - r.w + 1;
    }
    std::vector<Style> styles;
    if (sql) {
        styles = highlightSql(text, style);
    }
    size_t start = 0;
    int line = 0;
    int cursorX = r.x;
    while (true) {
        const size_t end = lineEnd(text, start);
        if (line >= scrollY && line < scrollY + r.h) {
            int x = 0;
            int col = 0;
            for (size_t i = start; i < end; ++col) {
                const size_t n = nextChar(text, i);
                if (col >= scrollX) {
                    const std::string ch = text.substr(i, n - i);
                    const int w = Tui::width(ch);
                    if (x + w > r.w) {
                        break;
                    }
                    if (i == cursor) {
                        cursorX = r.x + x;
                    }
                    t.text(r.y + line - scrollY, r.x + x, ch, sql ? styles[i] : style);
                    x += w;
                }
                i = n;
            }
            if (line == curLine && cursor == end) {
                cursorX = r.x + std::min(x, r.w - 1);
            }
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
        ++line;
    }
    if (focused) {
        t.setCursor(r.y + curLine - scrollY, cursorX);
    }
}

// ---- dialogs ----------------------------------------------------------------

Rect centered(const Tui& t, int height, int width) {
    const int h = std::max(3, std::min(height, t.rows() - 2));
    const int w = std::max(10, std::min(width, t.cols() - 4));
    return {std::max(0, (t.rows() - h) / 2), std::max(0, (t.cols() - w) / 2), h, w};
}

void drawDialog(Tui& t, const Rect& r, const std::string& title, const Style& border) {
    t.shadow(r);
    t.box(r, title, border, theme::Panel);
}

void drawButton(Tui& t, int y, int x, const std::string& label, bool focused) {
    t.text(y, x, "  " + label + "  ", focused ? theme::ButtonFocus : theme::Button);
}

int popupMenu(Tui& t, const std::string& title, const std::vector<std::string>& items, int selected) {
    if (items.empty()) {
        return -1;
    }
    const int n = static_cast<int>(items.size());
    selected = std::clamp(selected, 0, n - 1);
    Backdrop back(t);
    int scroll = 0;
    while (true) {
        back.draw();
        int w = Tui::width(title) + 8;
        for (const auto& s : items) {
            w = std::max(w, Tui::width(s) + 8);
        }
        const Rect r = centered(t, n + 4, std::max(36, w));
        drawDialog(t, r, title);
        const int view = std::max(1, r.h - 4);
        if (selected < scroll) {
            scroll = selected;
        }
        if (selected >= scroll + view) {
            scroll = selected - view + 1;
        }
        for (int i = 0; i < view && scroll + i < n; ++i) {
            const int idx = scroll + i;
            const bool hi = idx == selected;
            t.field(r.y + 1 + i, r.x + 2, r.w - 4, (hi ? "▸ " : "  ") + items[static_cast<size_t>(idx)],
                    hi ? theme::CellSel : theme::Panel);
        }
        t.text(r.y + r.h - 2, r.x + 2, "Enter select · Esc close", theme::PanelMuted, r.w - 4);
        t.flush();

        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return -1;
        }
        if (k.key == Key::Enter) {
            return selected;
        }
        if (k.key == Key::Up) {
            selected = (selected + n - 1) % n;
        } else if (k.key == Key::Down || k.key == Key::Tab) {
            selected = (selected + 1) % n;
        } else if (k.key == Key::Home) {
            selected = 0;
        } else if (k.key == Key::End) {
            selected = n - 1;
        } else if (k.key == Key::PageUp) {
            selected = std::max(0, selected - view);
        } else if (k.key == Key::PageDown) {
            selected = std::min(n - 1, selected + view);
        } else if (k.key == Key::Char && k.text.size() == 1) {
            // Jump to the next item starting with the typed character.
            const int want = std::tolower(static_cast<unsigned char>(k.text[0]));
            for (int step = 1; step <= n; ++step) {
                const int idx = (selected + step) % n;
                const std::string& s = items[static_cast<size_t>(idx)];
                if (!s.empty() && std::tolower(static_cast<unsigned char>(s[0])) == want) {
                    selected = idx;
                    break;
                }
            }
        }
    }
}

bool confirmBox(Tui& t, const std::string& title, const std::string& message, bool danger) {
    Backdrop back(t);
    int sel = danger ? 1 : 0;  // destructive prompts start on "No"
    while (true) {
        back.draw();
        const std::vector<std::string> lines = wrap(message, std::min(60, t.cols() - 10));
        const Rect r = centered(t, static_cast<int>(lines.size()) + 6, 66);
        drawDialog(t, r, title, danger ? theme::Error : theme::BorderFocus);
        for (int i = 0; i < static_cast<int>(lines.size()) && i < r.h - 5; ++i) {
            t.text(r.y + 2 + i, r.x + 3, lines[static_cast<size_t>(i)], theme::Panel, r.w - 6);
        }
        drawButton(t, r.y + r.h - 2, r.x + r.w / 2 - 10, "Yes", sel == 0);
        drawButton(t, r.y + r.h - 2, r.x + r.w / 2 + 3, "No", sel == 1);
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c') || k.is('n') || k.is('N')) {
            return false;
        }
        if (k.is('y') || k.is('Y')) {
            return true;
        }
        if (k.key == Key::Left || k.key == Key::Right || k.key == Key::Tab) {
            sel = 1 - sel;
        } else if (k.key == Key::Enter) {
            return sel == 0;
        }
    }
}

void messageBox(Tui& t, const std::string& title, const std::string& text, bool error) {
    Backdrop back(t);
    int scroll = 0;
    while (true) {
        back.draw();
        const std::vector<std::string> lines = wrap(text, std::min(70, t.cols() - 10));
        const Rect r = centered(t, static_cast<int>(lines.size()) + 6, 76);
        drawDialog(t, r, title, error ? theme::Error : theme::BorderFocus);
        const int view = std::max(1, r.h - 5);
        scroll = std::clamp(scroll, 0, std::max(0, static_cast<int>(lines.size()) - view));
        for (int i = 0; i < view && scroll + i < static_cast<int>(lines.size()); ++i) {
            t.text(r.y + 2 + i, r.x + 3, lines[static_cast<size_t>(scroll + i)], theme::Panel, r.w - 6);
        }
        drawButton(t, r.y + r.h - 2, r.x + r.w / 2 - 4, "OK", true);
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.key == Key::Up) {
            --scroll;
        } else if (k.key == Key::Down) {
            ++scroll;
        } else if (k.key != Key::Resize) {
            return;
        }
    }
}

std::optional<std::string> inputBox(Tui& t, const std::string& title, const std::string& label,
                                    const std::string& initial, bool secret) {
    Backdrop back(t);
    TextBuffer buf;
    buf.set(initial);
    while (true) {
        back.draw();
        const Rect r = centered(t, 7, 70);
        drawDialog(t, r, title);
        t.text(r.y + 1, r.x + 3, label, theme::PanelAccent, r.w - 6);
        if (secret) {
            // Only the length shows: one star per character, not per byte.
            TextBuffer mask;
            size_t chars = 0;
            for (const unsigned char c : buf.text) {
                chars += (c & 0xC0) != 0x80;
            }
            mask.set(std::string(chars, '*'));
            mask.draw(t, {r.y + 3, r.x + 3, 1, r.w - 6}, theme::InputFocus, true);
        } else {
            buf.draw(t, {r.y + 3, r.x + 3, 1, r.w - 6}, theme::InputFocus, true);
        }
        t.text(r.y + r.h - 2, r.x + 3, "Enter confirm · Esc cancel · Ctrl+U clear", theme::PanelMuted, r.w - 6);
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return std::nullopt;
        }
        if (k.key == Key::Enter) {
            return buf.text;
        }
        buf.handle(k);
    }
}

std::optional<std::string> editorBox(Tui& t, const std::string& title, const std::string& initial) {
    Backdrop back(t);
    TextBuffer buf;
    buf.multiline = true;
    buf.set(initial);
    while (true) {
        back.draw();
        const Rect r = centered(t, t.rows() - 6, t.cols() - 10);
        drawDialog(t, r, title);
        buf.draw(t, {r.y + 1, r.x + 2, r.h - 3, r.w - 4}, theme::Input, true);
        t.text(r.y + r.h - 2, r.x + 2, "Ctrl+S keep · Esc discard · Enter new line", theme::PanelMuted, r.w - 4);
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.isCtrl('s')) {
            return buf.text;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            if (buf.text == initial || confirmBox(t, "Discard", "Discard your changes to this text?", true)) {
                return std::nullopt;
            }
            continue;
        }
        if (k.key == Key::Tab) {
            buf.insert("\t");
        } else {
            buf.handle(k);
        }
    }
}

// ---- row editor -------------------------------------------------------------

bool rowDialog(Tui& t, const std::string& title, std::vector<FormField>& fields, bool inserting,
               const std::function<std::string(std::vector<FormField>&)>& save) {
    const int n = static_cast<int>(fields.size());
    if (n == 0) {
        return false;
    }
    Backdrop back(t);
    const int kSave = n;
    const int kCancel = n + 1;
    int focus = 0;
    int scroll = 0;
    std::string error;

    while (focus < n - 1 && fields[static_cast<size_t>(focus)].readOnly) {
        ++focus;
    }

    auto anyChanged = [&]() {
        return std::any_of(fields.begin(), fields.end(), [](const FormField& f) { return f.changed(); });
    };

    // Returns true when the row was written.
    auto trySave = [&]() {
        for (int i = 0; i < n; ++i) {
            const FormField& f = fields[static_cast<size_t>(i)];
            if (f.readOnly) {
                continue;
            }
            // An INTEGER PRIMARY KEY accepts NULL on insert and picks the next id.
            if (f.notNull && f.state == FieldState::Null) {
                error = f.name + " cannot be NULL";
                focus = i;
                return false;
            }
            if (f.numeric && f.state == FieldState::Text && f.changed() && !looksNumeric(f.input.text) &&
                !confirmBox(t, "Not a number",
                            f.name + " is " + f.type + " but \"" + f.input.text + "\" is not a number. Store it anyway?")) {
                focus = i;
                return false;
            }
        }
        error = save(fields);
        return error.empty();
    };

    while (true) {
        back.draw();
        int labelW = 6;
        int typeW = 4;
        for (const auto& f : fields) {
            labelW = std::max(labelW, Tui::width(f.name));
            typeW = std::max(typeW, Tui::width(f.type));
        }
        labelW = std::min(labelW, 24);
        typeW = std::min(typeW, 12);

        const Rect r = centered(t, n + 8, 100);
        drawDialog(t, r, title);
        const int view = std::max(1, r.h - 7);
        const int fieldFocus = std::min(focus, n - 1);
        if (fieldFocus < scroll) {
            scroll = fieldFocus;
        }
        if (fieldFocus >= scroll + view) {
            scroll = fieldFocus - view + 1;
        }

        const int labelX = r.x + 4;
        const int typeX = labelX + labelW + 1;
        const int inputX = typeX + typeW + 2;
        const int inputW = std::max(8, r.x + r.w - 3 - inputX);
        t.text(r.y + 1, labelX, "Column", theme::PanelMuted, labelW);
        t.text(r.y + 1, typeX, "Type", theme::PanelMuted, typeW);
        t.text(r.y + 1, inputX, "Value", theme::PanelMuted, inputW);

        for (int i = 0; i < view && scroll + i < n; ++i) {
            FormField& f = fields[static_cast<size_t>(scroll + i)];
            const int y = r.y + 2 + i;
            const bool hi = focus == scroll + i;
            t.text(y, r.x + 2, f.changed() ? "●" : (f.primaryKey ? "◆" : " "), f.changed() ? theme::Warn : theme::PanelAccent);
            t.text(y, labelX, f.name, hi ? theme::PanelAccent : theme::Panel, labelW);
            t.text(y, typeX, f.type, theme::PanelMuted, typeW);
            Style st = hi ? theme::InputFocus : theme::Input;
            if (f.readOnly) {
                st.fg = 245;
                t.field(y, inputX, inputW, f.shownWhenReadOnly, st);
            } else if (f.state == FieldState::Null) {
                st.fg = 246;
                t.field(y, inputX, inputW, "∅ NULL", st);
            } else if (f.state == FieldState::UseDefault) {
                st.fg = 246;
                t.field(y, inputX, inputW, f.primaryKey ? "(automatic)" : "(column default)", st);
            } else if (hi && f.input.text.find('\n') == std::string::npos) {
                f.input.draw(t, {y, inputX, 1, inputW}, st, true);
            } else {
                t.field(y, inputX, inputW, f.input.text, st);
            }
        }
        if (scroll > 0) {
            t.text(r.y + 2, r.x + r.w - 2, "▲", theme::PanelMuted);
        }
        if (scroll + view < n) {
            t.text(r.y + 1 + view, r.x + r.w - 2, "▼", theme::PanelMuted);
        }

        t.text(r.y + r.h - 4, r.x + 3, error, theme::Error, r.w - 6);
        drawButton(t, r.y + r.h - 3, r.x + 4, inserting ? "Insert" : "Save", focus == kSave);
        drawButton(t, r.y + r.h - 3, r.x + 17, "Cancel", focus == kCancel);
        t.text(r.y + r.h - 2, r.x + 3,
               std::string("Ctrl+S save · Ctrl+N NULL · ") + (inserting ? "Ctrl+D default" : "Ctrl+R revert") +
                   " · Ctrl+E big editor · Esc close",
               theme::PanelMuted, r.w - 6);
        t.flush();

        const KeyEvent k = t.readKey();
        FormField* f = focus < n ? &fields[static_cast<size_t>(focus)] : nullptr;
        const bool editable = f && !f->readOnly;

        if (k.key == Key::Esc || k.isCtrl('c')) {
            if (!anyChanged() || confirmBox(t, "Discard changes", "Close without saving your changes?", true)) {
                return false;
            }
        } else if (k.isCtrl('s')) {
            if (trySave()) {
                return true;
            }
        } else if (k.key == Key::Up || k.key == Key::BackTab) {
            focus = focus == kCancel ? kSave : std::max(0, focus - 1);
        } else if (k.key == Key::Down || k.key == Key::Tab) {
            focus = std::min(kCancel, focus + 1);
        } else if (k.key == Key::PageUp) {
            focus = std::max(0, std::min(focus, n - 1) - view);
        } else if (k.key == Key::PageDown) {
            focus = std::min(n - 1, focus + view);
        } else if (k.key == Key::Enter) {
            if (focus == kSave) {
                if (trySave()) {
                    return true;
                }
            } else if (focus == kCancel) {
                if (!anyChanged() || confirmBox(t, "Discard changes", "Close without saving your changes?", true)) {
                    return false;
                }
            } else {
                ++focus;
            }
        } else if (!f) {
            if (k.key == Key::Left) {
                focus = kSave;
            } else if (k.key == Key::Right) {
                focus = kCancel;
            }
        } else if (editable && k.isCtrl('n')) {
            if (f->state == FieldState::Null) {
                f->state = FieldState::Text;
            } else {
                f->state = FieldState::Null;
            }
        } else if (editable && inserting && k.isCtrl('d')) {
            f->state = FieldState::UseDefault;
            f->input.set("");
        } else if (editable && !inserting && k.isCtrl('r')) {
            f->state = f->originalState;
            f->input.set(f->originalText);
        } else if (editable && k.isCtrl('e')) {
            const auto edited = editorBox(t, f->name, f->state == FieldState::Text ? f->input.text : "");
            if (edited) {
                f->state = FieldState::Text;
                f->input.set(*edited);
            }
        } else if (editable) {
            // Typing replaces NULL or DEFAULT with text. Multi-line values are
            // only edited in the big editor.
            if (f->state != FieldState::Text) {
                if (k.key == Key::Char) {
                    f->state = FieldState::Text;
                    f->input.set(k.text);
                }
            } else if (f->input.text.find('\n') == std::string::npos) {
                f->input.handle(k);
            } else if (k.key == Key::Char) {
                error = f->name + " has several lines: press Ctrl+E to edit it";
            }
        }
    }
}

// ---- grid -------------------------------------------------------------------

bool Grid::handle(const KeyEvent& k, int nRows, int nCols) {
    const int lastRow = std::max(0, nRows - 1);
    const int lastCol = std::max(0, nCols - 1);
    switch (k.key) {
    case Key::Up: row = std::max(0, row - 1); return true;
    case Key::Down: row = std::min(lastRow, row + 1); return true;
    case Key::Left: col = std::max(0, col - 1); return true;
    case Key::Right: col = std::min(lastCol, col + 1); return true;
    case Key::Home: col = 0; return true;
    case Key::End: col = lastCol; return true;
    case Key::PageUp: row = std::max(0, row - pageRows); return true;
    case Key::PageDown: row = std::min(lastRow, row + pageRows); return true;
    default: return false;
    }
}

void Grid::draw(Tui& t, const Rect& r, const std::vector<std::string>& columns,
                const std::vector<std::vector<Value>>& rows, bool focused, int firstRowNumber,
                int sortCol, bool sortDesc) {
    if (r.h < 2 || r.w < 8) {
        return;
    }
    t.fill(r, theme::Base);
    const int nRows = static_cast<int>(rows.size());
    const int nCols = static_cast<int>(columns.size());
    pageRows = std::max(1, r.h - 1);
    row = std::clamp(row, 0, std::max(0, nRows - 1));
    col = std::clamp(col, 0, std::max(0, nCols - 1));
    top = std::clamp(top, 0, std::max(0, nRows - pageRows));
    if (row < top) {
        top = row;
    }
    if (row >= top + pageRows) {
        top = row - pageRows + 1;
    }

    const int numW = static_cast<int>(std::to_string(firstRowNumber + std::max(0, nRows - 1)).size()) + 1;
    const int avail = r.w - numW - 1;

    std::vector<int> widths(static_cast<size_t>(nCols), 0);
    for (int c = 0; c < nCols; ++c) {
        int w = Tui::width(columns[static_cast<size_t>(c)]) + 2;
        for (int i = top; i < nRows && i < top + pageRows; ++i) {
            const auto& line = rows[static_cast<size_t>(i)];
            if (c < static_cast<int>(line.size())) {
                w = std::max(w, Tui::width(line[static_cast<size_t>(c)].display()));
            }
        }
        widths[static_cast<size_t>(c)] = std::clamp(w, 4, std::max(4, std::min(36, avail - 1)));
    }

    // Scroll horizontally until the selected column is fully visible.
    left = std::clamp(left, 0, col);
    while (left < col) {
        int used = 0;
        for (int c = left; c <= col; ++c) {
            used += widths[static_cast<size_t>(c)] + 1;
        }
        if (used <= avail) {
            break;
        }
        ++left;
    }

    t.fill({r.y, r.x, 1, r.w}, theme::Header);
    t.text(r.y, r.x, "#", theme::Header, numW);
    auto forEachColumn = [&](const std::function<void(int, int, int)>& fn) {
        int x = r.x + numW + 1;
        for (int c = left; c < nCols; ++c) {
            const int room = r.x + r.w - x;
            if (room < 4) {
                break;
            }
            const int w = std::min(widths[static_cast<size_t>(c)], room);
            fn(c, x, w);
            x += w + 1;
        }
    };
    forEachColumn([&](int c, int x, int w) {
        std::string name = columns[static_cast<size_t>(c)];
        if (c == sortCol) {
            name += sortDesc ? " ▼" : " ▲";
        }
        Style st = theme::Header;
        if (focused && c == col) {
            st.attr |= kUnderline;
            st.fg = 231;
        }
        t.field(r.y, x, w, name, st);
    });

    for (int i = 0; i < pageRows && top + i < nRows; ++i) {
        const int idx = top + i;
        const int y = r.y + 1 + i;
        const bool selRow = focused && idx == row;
        const Style base = selRow ? theme::RowSel : (idx % 2 ? theme::RowAlt : theme::Row);
        t.fill({y, r.x, 1, r.w}, base);
        Style num = base;
        num.fg = 242;
        t.field(y, r.x, numW, std::to_string(firstRowNumber + idx), num, true);
        forEachColumn([&](int c, int x, int w) {
            const auto& line = rows[static_cast<size_t>(idx)];
            if (c >= static_cast<int>(line.size())) {
                return;
            }
            const Value& v = line[static_cast<size_t>(c)];
            Style st = base;
            if (v.type == Value::Type::Null || v.type == Value::Type::Blob) {
                st.fg = 243;
            } else if (v.type == Value::Type::Integer || v.type == Value::Type::Real) {
                st.fg = 215;
            }
            if (selRow && c == col) {
                st = theme::CellSel;
            }
            const bool right = v.type == Value::Type::Integer || v.type == Value::Type::Real;
            t.field(y, x, w, v.display(), st, right);
        });
    }
    if (left > 0) {
        t.text(r.y, r.x + numW, "◀", theme::Header);
    }
}

// ---- connection form ------------------------------------------------------

bool connectionForm(Tui& t, const std::string& title, std::vector<ConnField>& fields, const ConnTest& test,
                    size_t focus, const ConnChoices& choices) {
    Backdrop back(t);
    const size_t n = fields.size();
    std::vector<TextBuffer> buffers(n);
    int labelW = 10;
    for (size_t i = 0; i < n; ++i) {
        buffers[i].set(fields[i].value);
        labelW = std::max(labelW, Tui::width(fields[i].label));
    }
    // 0..n-1 are the fields, then the buttons Test, Connect and Cancel.
    size_t at = std::min(focus, n);
    if (n == 0) {
        at = 0;
    }
    std::string status;
    bool statusOk = false;
    const size_t total = n + 3;

    auto sync = [&]() {
        for (size_t i = 0; i < n; ++i) {
            fields[i].value = buffers[i].text;
        }
    };
    auto render = [&]() {
        back.draw();
        const Rect r = centered(t, static_cast<int>(n) + 10, 74);
        drawDialog(t, r, title);
        const int inputX = r.x + 3 + labelW + 2;
        const int inputW = std::max(8, r.w - (inputX - r.x) - 3);
        for (size_t i = 0; i < n; ++i) {
            const int y = r.y + 2 + static_cast<int>(i);
            const bool here = at == i;
            t.text(y, r.x + 3, fields[i].label, here ? theme::PanelAccent : theme::Panel, labelW);
            if (fields[i].secret) {
                TextBuffer mask;
                size_t chars = 0;
                for (const unsigned char c : buffers[i].text) {
                    chars += (c & 0xC0) != 0x80;
                }
                mask.set(std::string(chars, '*'));
                mask.draw(t, {y, inputX, 1, inputW}, here ? theme::InputFocus : theme::Input, here);
            } else {
                buffers[i].draw(t, {y, inputX, 1, inputW}, here ? theme::InputFocus : theme::Input, here);
            }
        }
        const int buttonY = r.y + static_cast<int>(n) + 3;
        drawButton(t, buttonY, r.x + 3 + labelW + 2, "Test", at == n);
        drawButton(t, buttonY, r.x + 3 + labelW + 12, "Connect", at == n + 1);
        drawButton(t, buttonY, r.x + 3 + labelW + 25, "Cancel", at == n + 2);

        if (!status.empty()) {
            // One paragraph, wrapped at word boundaries into at most three lines.
            std::string flat;
            for (const char c : status) {
                flat += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
            }
            std::vector<std::string> lines;
            const size_t width = static_cast<size_t>(std::max(20, r.w - 10));
            size_t pos = 0;
            while (pos < flat.size() && lines.size() < 3) {
                while (pos < flat.size() && flat[pos] == ' ') {
                    ++pos;
                }
                size_t end = std::min(flat.size(), pos + width);
                if (end < flat.size()) {
                    const size_t space = flat.rfind(' ', end);
                    if (space != std::string::npos && space > pos) {
                        end = space;
                    }
                }
                std::string line = flat.substr(pos, end - pos);
                pos = end;
                if (lines.size() == 2 && pos < flat.size()) {
                    line = Tui::clip(line, static_cast<int>(width) - 1) + "…";
                }
                lines.push_back(line);
            }
            for (size_t i = 0; i < lines.size(); ++i) {
                const std::string text = (i == 0 ? (statusOk ? "✓ " : "✗ ") : "  ") + lines[i];
                t.text(r.y + static_cast<int>(n) + 5 + static_cast<int>(i), r.x + 3, text,
                       statusOk ? theme::Ok : theme::Error, r.w - 6);
            }
        }
        const std::string hint = at < n && !fields[at].hint.empty() ? fields[at].hint
                                                                     : choices.fetch ? "Tab next · Ctrl+T test · Ctrl+L database list · Enter on Connect · Esc cancel"
                                                                    : "Tab next · Ctrl+T test · Enter on Connect · Esc cancel";
        t.text(r.y + r.h - 2, r.x + 3, hint, theme::PanelMuted, r.w - 6);
        t.flush();
    };
    auto runTest = [&]() {
        if (!test) {
            return;
        }
        sync();
        status = "Testing the connection…";
        statusOk = true;
        render();  // show the notice first: the test blocks until the server answers
        statusOk = test(fields, status);
    };

    while (true) {
        render();

        const KeyEvent k = t.readKey();
        if (k.key == Key::Resize) {
            continue;
        }
        if (k.key == Key::Esc || k.isCtrl('c')) {
            return false;
        }
        if (k.isCtrl('t') || k.key == Key::F5) {
            runTest();
            continue;
        }
        if (k.isCtrl('l') && choices.fetch) {
            sync();
            status = "Asking the server for its databases…";
            statusOk = true;
            render();
            std::string error;
            const std::vector<std::string> names = choices.fetch(fields, error);
            status = names.empty() ? (error.empty() ? "The server lists no databases" : error) : std::string();
            statusOk = false;
            if (!names.empty()) {
                render();
                const auto it = std::find(names.begin(), names.end(), buffers[choices.field].text);
                const int pick = popupMenu(t, "Databases on the server", names,
                                           it == names.end() ? 0 : static_cast<int>(it - names.begin()));
                if (pick >= 0) {
                    buffers[choices.field].set(names[static_cast<size_t>(pick)]);
                    at = choices.field;
                }
            }
            continue;
        }
        if (k.key == Key::Tab || k.key == Key::Down) {
            at = (at + 1) % total;
            continue;
        }
        if (k.key == Key::BackTab || k.key == Key::Up) {
            at = (at + total - 1) % total;
            continue;
        }
        if (at >= n) {
            if (k.key == Key::Left && at > n) {
                --at;
            } else if (k.key == Key::Right && at + 1 < total) {
                ++at;
            } else if (k.key == Key::Enter) {
                if (at == n) {
                    runTest();
                } else if (at == n + 1) {
                    sync();
                    return true;
                } else {
                    return false;
                }
            }
            continue;
        }
        if (k.key == Key::Enter) {
            at = at + 1 < n ? at + 1 : n + 1;  // after the last field the next stop is Connect
            continue;
        }
        buffers[at].handle(k);
        status.clear();
    }
}
