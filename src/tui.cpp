#include "tui.h"

#include <sys/ioctl.h>
#include <sys/select.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>

const char* Tui::Reset = "\x1b[0m";
const char* Tui::Bold = "\x1b[1m";
const char* Tui::Dim = "\x1b[2m";
const char* Tui::Reverse = "\x1b[7m";
const char* Tui::FgCyan = "\x1b[36m";
const char* Tui::FgYellow = "\x1b[33m";
const char* Tui::FgGreen = "\x1b[32m";
const char* Tui::FgRed = "\x1b[31m";
const char* Tui::FgWhite = "\x1b[97m";
const char* Tui::FgBlack = "\x1b[30m";
const char* Tui::BgBlue = "\x1b[44m";
const char* Tui::BgCyan = "\x1b[46m";
const char* Tui::BgGray = "\x1b[100m";

namespace {

bool readByte(unsigned char& out) {
    return ::read(STDIN_FILENO, &out, 1) == 1;
}

bool waitByte(int timeoutMs, unsigned char& out) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    const int rc = select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv);
    if (rc <= 0) {
        return false;
    }
    return readByte(out);
}

}  // namespace

Tui::Tui() {
    enableRaw();
    refreshSize();
    writeRaw("\x1b[?1049h\x1b[?25l");
    clear();
    flush();
}

Tui::~Tui() {
    writeRaw("\x1b[?25h\x1b[?1049l\x1b[0m");
    disableRaw();
}

void Tui::writeRaw(const std::string& s) {
    if (!s.empty()) {
        ::write(STDOUT_FILENO, s.data(), s.size());
    }
}

void Tui::enableRaw() {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        std::fputs("sqliteman needs an interactive terminal.\n", stderr);
        std::_Exit(1);
    }
    if (tcgetattr(STDIN_FILENO, &original_) == -1) {
        std::perror("tcgetattr");
        std::_Exit(1);
    }
    termios raw = original_;
    raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | ISIG | IEXTEN));
    raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL | BRKINT | INPCK | ISTRIP));
    raw.c_oflag &= static_cast<tcflag_t>(~OPOST);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    raw_ = true;
}

void Tui::disableRaw() {
    if (raw_) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &original_);
        raw_ = false;
    }
}

void Tui::refreshSize() {
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        rows_ = ws.ws_row;
        cols_ = ws.ws_col;
    } else {
        rows_ = 24;
        cols_ = 80;
    }
}

void Tui::clear() {
    buf_ = "\x1b[2J\x1b[H";
}

void Tui::flush() {
    writeRaw(buf_);
    buf_.clear();
}

void Tui::hideCursor() {
    buf_ += "\x1b[?25l";
}

void Tui::showCursor() {
    buf_ += "\x1b[?25h";
}

void Tui::move(int row, int col) {
    buf_ += "\x1b[" + std::to_string(row + 1) + ";" + std::to_string(col + 1) + "H";
}

void Tui::put(int row, int col, const std::string& text) {
    move(row, col);
    buf_ += text;
}

void Tui::put(int row, int col, const std::string& text, const std::string& style) {
    move(row, col);
    buf_ += style;
    buf_ += text;
    buf_ += Reset;
}

void Tui::hline(int row, int col, int width, const std::string& ch) {
    move(row, col);
    for (int i = 0; i < width; ++i) {
        buf_ += ch;
    }
}

void Tui::fill(int row, int col, int width, char ch) {
    if (width <= 0) {
        return;
    }
    move(row, col);
    buf_.append(static_cast<size_t>(width), ch);
}

void Tui::box(int row, int col, int height, int width, const std::string& title) {
    if (height < 2 || width < 2) {
        return;
    }
    move(row, col);
    buf_ += "┌";
    for (int i = 0; i < width - 2; ++i) {
        buf_ += "─";
    }
    buf_ += "┐";
    for (int r = 1; r < height - 1; ++r) {
        move(row + r, col);
        buf_ += "│";
        fill(row + r, col + 1, width - 2, ' ');
        move(row + r, col + width - 1);
        buf_ += "│";
    }
    move(row + height - 1, col);
    buf_ += "└";
    for (int i = 0; i < width - 2; ++i) {
        buf_ += "─";
    }
    buf_ += "┘";
    if (!title.empty() && width > 6) {
        const std::string t = " " + clip(title, width - 6) + " ";
        put(row, col + 2, t, std::string(Bold) + FgCyan);
    }
}

void Tui::header(const std::string& title, const std::string& subtitle) {
    refreshSize();
    move(0, 0);
    buf_ += BgBlue;
    buf_ += FgWhite;
    buf_ += Bold;
    std::string line = "  " + title;
    if (!subtitle.empty()) {
        line += "  ·  " + subtitle;
    }
    line = clip(line, cols_);
    buf_ += line;
    if (displayWidth(line) < cols_) {
        buf_.append(static_cast<size_t>(cols_ - displayWidth(line)), ' ');
    }
    buf_ += Reset;
}

void Tui::status(const std::string& left, const std::string& right) {
    const int r = rows_ - 1;
    move(r, 0);
    buf_ += BgGray;
    buf_ += FgWhite;
    std::string l = clip(left, cols_ - 1);
    std::string rr = right;
    int used = displayWidth(l);
    int rightW = displayWidth(rr);
    if (used + rightW + 2 > cols_) {
        rr = clip(rr, std::max(0, cols_ - used - 2));
        rightW = displayWidth(rr);
    }
    buf_ += l;
    const int pad = std::max(0, cols_ - used - rightW);
    buf_.append(static_cast<size_t>(pad), ' ');
    buf_ += rr;
    buf_ += Reset;
}

int Tui::displayWidth(const std::string& s) {
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++w;
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            w += 1;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            w += 1;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            w += 2;
            i += 4;
        } else {
            ++w;
            ++i;
        }
    }
    return w;
}

std::string Tui::clip(const std::string& s, int width) {
    if (width <= 0) {
        return {};
    }
    if (displayWidth(s) <= width) {
        return s;
    }
    std::string out;
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        size_t next = i + 1;
        int cw = 1;
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            next = i + 1;
            cw = 1;
        } else if ((c & 0xE0) == 0xC0) {
            next = i + 2;
            cw = 1;
        } else if ((c & 0xF0) == 0xE0) {
            next = i + 3;
            cw = 1;
        } else if ((c & 0xF8) == 0xF0) {
            next = i + 4;
            cw = 2;
        }
        if (w + cw > width - 1) {
            break;
        }
        out.append(s, i, next - i);
        w += cw;
        i = next;
    }
    out += "…";
    return out;
}

KeyEvent Tui::readKey() {
    unsigned char c = 0;
    if (!readByte(c)) {
        return {Key::Esc, 0};
    }
    if (c == 3) {
        return {Key::CtrlC, 0};
    }
    if (c == 9) {
        return {Key::Tab, 0};
    }
    if (c == 10 || c == 13) {
        return {Key::Enter, 0};
    }
    if (c == 127 || c == 8) {
        return {Key::Backspace, 0};
    }
    if (c != 27) {
        return {Key::Char, static_cast<char>(c)};
    }

    unsigned char n = 0;
    if (!waitByte(50, n)) {
        return {Key::Esc, 0};
    }
    if (n == '[') {
        unsigned char m = 0;
        if (!waitByte(50, m)) {
            return {Key::Esc, 0};
        }
        switch (m) {
        case 'A':
            return {Key::Up, 0};
        case 'B':
            return {Key::Down, 0};
        case 'C':
            return {Key::Right, 0};
        case 'D':
            return {Key::Left, 0};
        case 'H':
            return {Key::Home, 0};
        case 'F':
            return {Key::End, 0};
        case 'Z':
            return {Key::Tab, 0};
        default:
            break;
        }
        if (m >= '0' && m <= '9') {
            unsigned char t = 0;
            if (waitByte(50, t) && t == '~') {
                if (m == '3') {
                    return {Key::Delete, 0};
                }
                if (m == '5') {
                    return {Key::PageUp, 0};
                }
                if (m == '6') {
                    return {Key::PageDown, 0};
                }
            }
        }
    }
    return {Key::Esc, 0};
}

int Tui::menu(const std::string& title, const std::vector<std::string>& items, int selected,
              const std::string& hint) {
    if (items.empty()) {
        return -1;
    }
    selected = std::clamp(selected, 0, static_cast<int>(items.size()) - 1);
    int scroll = 0;
    while (true) {
        refreshSize();
        clear();
        header("SQLite Manager", title);
        const int boxH = std::min(rows_ - 3, static_cast<int>(items.size()) + 4);
        const int boxW = std::min(cols_ - 4, 72);
        const int boxR = 2;
        const int boxC = 2;
        box(boxR, boxC, boxH, boxW, title);
        const int inner = boxH - 4;
        if (selected < scroll) {
            scroll = selected;
        }
        if (selected >= scroll + inner) {
            scroll = selected - inner + 1;
        }
        for (int i = 0; i < inner && scroll + i < static_cast<int>(items.size()); ++i) {
            const int idx = scroll + i;
            const std::string marker = (idx == selected) ? "▸ " : "  ";
            const std::string line = clip(marker + items[static_cast<size_t>(idx)], boxW - 4);
            const std::string style = (idx == selected) ? (std::string(BgCyan) + FgBlack + Bold) : std::string(FgWhite);
            put(boxR + 2 + i, boxC + 2, line, style);
        }
        status(hint, std::to_string(selected + 1) + "/" + std::to_string(items.size()));
        flush();

        const KeyEvent k = readKey();
        if (k.key == Key::CtrlC) {
            return -1;
        }
        if (k.key == Key::Esc) {
            return -1;
        }
        if (k.key == Key::Up) {
            selected = (selected + static_cast<int>(items.size()) - 1) % static_cast<int>(items.size());
        } else if (k.key == Key::Down) {
            selected = (selected + 1) % static_cast<int>(items.size());
        } else if (k.key == Key::Home) {
            selected = 0;
        } else if (k.key == Key::End) {
            selected = static_cast<int>(items.size()) - 1;
        } else if (k.key == Key::Enter) {
            return selected;
        } else if (k.key == Key::Char && k.ch >= '1' && k.ch <= '9') {
            const int n = k.ch - '1';
            if (n < static_cast<int>(items.size())) {
                return n;
            }
        }
    }
}

std::string Tui::prompt(const std::string& title, const std::string& label, const std::string& initial,
                        bool allowEmpty) {
    std::string value = initial;
    while (true) {
        refreshSize();
        clear();
        header("SQLite Manager", title);
        box(3, 2, 8, std::min(cols_ - 4, 78), title);
        put(5, 4, clip(label, cols_ - 10), FgYellow);
        const int fieldW = std::min(cols_ - 10, 70);
        move(6, 4);
        buf_ += "┌";
        for (int i = 0; i < fieldW; ++i) {
            buf_ += "─";
        }
        buf_ += "┐";
        move(7, 4);
        buf_ += "│";
        const std::string shown = clip(value, fieldW - 1);
        buf_ += shown;
        buf_.append(static_cast<size_t>(std::max(0, fieldW - displayWidth(shown))), ' ');
        buf_ += "│";
        move(8, 4);
        buf_ += "└";
        for (int i = 0; i < fieldW; ++i) {
            buf_ += "─";
        }
        buf_ += "┘";
        status("Enter confirm  Esc cancel  Backspace delete",
               allowEmpty ? "empty allowed" : "value required");
        showCursor();
        move(7, 5 + displayWidth(shown));
        flush();
        hideCursor();

        const KeyEvent k = readKey();
        if (k.key == Key::Esc || k.key == Key::CtrlC) {
            return {};
        }
        if (k.key == Key::Enter) {
            if (!value.empty() || allowEmpty) {
                return value;
            }
        } else if (k.key == Key::Backspace) {
            if (!value.empty()) {
                value.pop_back();
            }
        } else if (k.key == Key::Char && k.ch >= 32) {
            value.push_back(k.ch);
        }
    }
}

bool Tui::form(const std::string& title, std::vector<FormField>& fields) {
    if (fields.empty()) {
        return false;
    }
    const std::vector<FormField> originals = fields;
    const int nFields = static_cast<int>(fields.size());
    int focus = 0;
    int cursor = static_cast<int>(fields[0].value.size());
    int hscroll = 0;
    int vscroll = 0;
    std::string snapshot = fields[0].value;
    constexpr int kSave = -1;
    constexpr int kCancel = -2;

    auto clampCursor = [&]() {
        if (focus < 0) {
            return;
        }
        cursor = std::clamp(cursor, 0, static_cast<int>(fields[static_cast<size_t>(focus)].value.size()));
    };

    auto landOnField = [&](int idx) {
        focus = idx;
        snapshot = fields[static_cast<size_t>(focus)].value;
        cursor = static_cast<int>(snapshot.size());
        hscroll = 0;
    };

    while (true) {
        refreshSize();
        clear();
        header("SQLite Manager", title);
        const int boxH = std::max(8, rows_ - 2);
        box(1, 0, boxH, cols_, title);

        const int fieldW = std::max(10, cols_ - 8);
        const int blockH = 4;
        const int listTop = 2;
        const int listBottom = rows_ - 4;
        const int viewH = std::max(blockH, listBottom - listTop);
        const int visibleBlocks = std::max(1, viewH / blockH);

        if (focus >= 0) {
            if (focus < vscroll) {
                vscroll = focus;
            }
            if (focus >= vscroll + visibleBlocks) {
                vscroll = focus - visibleBlocks + 1;
            }
        }

        for (int i = 0; i < visibleBlocks && vscroll + i < nFields; ++i) {
            const int idx = vscroll + i;
            const int r = listTop + i * blockH;
            if (r + 3 >= listBottom) {
                break;
            }
            const auto& f = fields[static_cast<size_t>(idx)];
            const bool hi = focus == idx;
            std::string caption = f.label;
            if (!f.hint.empty()) {
                caption += "  ·  " + f.hint;
            }
            put(r, 2, clip(caption, cols_ - 6), hi ? (std::string(Bold) + FgYellow) : std::string(FgCyan));

            move(r + 1, 2);
            buf_ += hi ? "┏" : "┌";
            for (int x = 0; x < fieldW; ++x) {
                buf_ += hi ? "━" : "─";
            }
            buf_ += hi ? "┓" : "┐";

            std::string& value = fields[static_cast<size_t>(idx)].value;
            int start = 0;
            if (hi) {
                cursor = std::clamp(cursor, 0, static_cast<int>(value.size()));
                if (cursor < hscroll) {
                    hscroll = cursor;
                }
                if (cursor - hscroll >= fieldW) {
                    hscroll = std::max(0, cursor - fieldW + 1);
                }
                start = hscroll;
            }
            std::string shown;
            if (start < static_cast<int>(value.size())) {
                const std::string rest = value.substr(static_cast<size_t>(start));
                if (hi) {
                    shown = rest;
                    while (displayWidth(shown) > fieldW && !shown.empty()) {
                        shown.pop_back();
                    }
                } else {
                    shown = clip(rest, fieldW);
                }
            }
            const std::string padShown =
                shown + std::string(static_cast<size_t>(std::max(0, fieldW - displayWidth(shown))), ' ');
            move(r + 2, 2);
            buf_ += hi ? "┃" : "│";
            buf_ += hi ? (std::string(BgCyan) + FgBlack) : std::string(FgWhite);
            buf_ += padShown;
            buf_ += Reset;
            buf_ += hi ? "┃" : "│";

            move(r + 3, 2);
            buf_ += hi ? "┗" : "└";
            for (int x = 0; x < fieldW; ++x) {
                buf_ += hi ? "━" : "─";
            }
            buf_ += hi ? "┛" : "┘";
        }

        const bool saveHi = focus == kSave;
        const bool cancelHi = focus == kCancel;
        put(rows_ - 3, 4, "[ Save ]",
            saveHi ? (std::string(BgCyan) + FgBlack + Bold) : std::string(FgGreen));
        put(rows_ - 3, 16, "[ Cancel ]",
            cancelHi ? (std::string(BgCyan) + FgBlack + Bold) : std::string(FgWhite));

        const std::string pos = focus >= 0
                                    ? (std::to_string(focus + 1) + "/" + std::to_string(nFields))
                                    : (saveHi ? "Save" : "Cancel");
        status("↑↓ fields  type to edit  Esc revert field / cancel  Enter next or save", pos);

        if (focus >= 0) {
            const int i = focus - vscroll;
            const int r = listTop + i * blockH;
            showCursor();
            const int curCol = 3 + (cursor - hscroll);
            move(r + 2, std::clamp(curCol, 3, 2 + fieldW));
        } else {
            hideCursor();
        }
        flush();
        hideCursor();

        const KeyEvent k = readKey();
        if (k.key == Key::CtrlC) {
            fields = originals;
            return false;
        }
        if (k.key == Key::Esc) {
            if (focus >= 0 && fields[static_cast<size_t>(focus)].value != snapshot) {
                fields[static_cast<size_t>(focus)].value = snapshot;
                cursor = static_cast<int>(snapshot.size());
                hscroll = 0;
                continue;
            }
            fields = originals;
            return false;
        }
        if (k.key == Key::Up) {
            if (focus == kSave || focus == kCancel) {
                landOnField(nFields - 1);
            } else if (focus > 0) {
                landOnField(focus - 1);
            }
        } else if (k.key == Key::Down || k.key == Key::Tab) {
            if (focus >= 0 && focus < nFields - 1) {
                landOnField(focus + 1);
            } else if (focus == nFields - 1) {
                focus = kSave;
            } else if (focus == kSave) {
                focus = kCancel;
            }
        } else if (k.key == Key::Left) {
            if (focus == kCancel) {
                focus = kSave;
            } else if (focus >= 0) {
                clampCursor();
                if (cursor > 0) {
                    --cursor;
                }
            }
        } else if (k.key == Key::Right) {
            if (focus == kSave) {
                focus = kCancel;
            } else if (focus >= 0) {
                clampCursor();
                if (cursor < static_cast<int>(fields[static_cast<size_t>(focus)].value.size())) {
                    ++cursor;
                }
            }
        } else if (k.key == Key::Home && focus >= 0) {
            cursor = 0;
        } else if (k.key == Key::End && focus >= 0) {
            cursor = static_cast<int>(fields[static_cast<size_t>(focus)].value.size());
        } else if (k.key == Key::PageUp && nFields > 0) {
            landOnField(std::max(0, (focus >= 0 ? focus : nFields - 1) - visibleBlocks));
        } else if (k.key == Key::PageDown && nFields > 0) {
            if (focus < 0) {
                continue;
            }
            landOnField(std::min(nFields - 1, focus + visibleBlocks));
        } else if (k.key == Key::Enter) {
            if (focus == kSave) {
                return true;
            }
            if (focus == kCancel) {
                fields = originals;
                return false;
            }
            if (focus >= 0 && focus < nFields - 1) {
                landOnField(focus + 1);
            } else {
                focus = kSave;
            }
        } else if (k.key == Key::Backspace && focus >= 0) {
            auto& value = fields[static_cast<size_t>(focus)].value;
            clampCursor();
            if (cursor > 0) {
                value.erase(static_cast<size_t>(cursor - 1), 1);
                --cursor;
            }
        } else if (k.key == Key::Delete && focus >= 0) {
            auto& value = fields[static_cast<size_t>(focus)].value;
            clampCursor();
            if (cursor < static_cast<int>(value.size())) {
                value.erase(static_cast<size_t>(cursor), 1);
            }
        } else if (k.key == Key::Char && k.ch >= 32 && focus >= 0) {
            auto& value = fields[static_cast<size_t>(focus)].value;
            clampCursor();
            value.insert(value.begin() + cursor, k.ch);
            ++cursor;
        } else if (k.key == Key::Char && (k.ch == 's' || k.ch == 'S') && focus < 0) {
            return true;
        }
    }
}

bool Tui::confirm(const std::string& title, const std::string& message) {
    int sel = 0;
    while (true) {
        refreshSize();
        clear();
        header("SQLite Manager", title);
        box(4, 4, 9, std::min(cols_ - 8, 64), title);
        put(6, 6, clip(message, std::min(cols_ - 12, 56)), FgYellow);
        const std::string yes = sel == 0 ? "[ Yes ]" : "  Yes  ";
        const std::string no = sel == 1 ? "[ No  ]" : "  No   ";
        put(8, 8, yes, sel == 0 ? (std::string(BgCyan) + FgBlack + Bold) : std::string(FgWhite));
        put(8, 18, no, sel == 1 ? (std::string(BgCyan) + FgBlack + Bold) : std::string(FgWhite));
        status("←→ choose  Enter confirm  Esc cancel");
        flush();
        const KeyEvent k = readKey();
        if (k.key == Key::Esc || k.key == Key::CtrlC) {
            return false;
        }
        if (k.key == Key::Left || k.key == Key::Right || k.key == Key::Tab) {
            sel = 1 - sel;
        } else if (k.key == Key::Enter) {
            return sel == 0;
        } else if (k.key == Key::Char && (k.ch == 'y' || k.ch == 'Y')) {
            return true;
        } else if (k.key == Key::Char && (k.ch == 'n' || k.ch == 'N')) {
            return false;
        }
    }
}

void Tui::message(const std::string& title, const std::string& text) {
    refreshSize();
    clear();
    header("SQLite Manager", title);
    box(3, 2, std::min(rows_ - 5, 12), std::min(cols_ - 4, 78), title);
    int row = 5;
    std::string rest = text;
    const int width = std::min(cols_ - 10, 70);
    while (!rest.empty() && row < rows_ - 4) {
        put(row++, 4, clip(rest, width));
        if (static_cast<int>(rest.size()) <= width) {
            break;
        }
        rest = rest.substr(static_cast<size_t>(width));
    }
    status("Press any key to continue");
    flush();
    readKey();
}

void Tui::waitStatus(const std::string& text) {
    status(text);
    flush();
}
