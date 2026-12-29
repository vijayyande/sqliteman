#include "tui.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>

namespace {

volatile std::sig_atomic_t gResized = 0;
const char kRestoreSequence[] = "\x1b[0m\x1b[?25h\x1b[?1049l";

#ifdef _WIN32

// Virtual-terminal mode makes the console speak the same escape sequences as a
// Unix terminal, so only the setup and the byte source differ.
HANDLE gIn = INVALID_HANDLE_VALUE;
HANDLE gOut = INVALID_HANDLE_VALUE;
DWORD gInMode = 0;
DWORD gOutMode = 0;
UINT gInCodePage = 0;
UINT gOutCodePage = 0;
std::string gPending;  // UTF-8 bytes not yet handed to the key parser
wchar_t gHighSurrogate = 0;

void writeAll(const char* data, size_t size) {
    while (size > 0) {
        DWORD n = 0;
        if (!WriteFile(gOut, data, static_cast<DWORD>(size), &n, nullptr) || n == 0) {
            return;
        }
        data += n;
        size -= n;
    }
}

bool terminalSize(int& rows, int& cols) {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(gOut, &info)) {
        return false;
    }
    rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    cols = info.srWindow.Right - info.srWindow.Left + 1;
    return rows > 0 && cols > 0;
}

void restoreTerminal() {
    writeAll(kRestoreSequence, sizeof(kRestoreSequence) - 1);
    SetConsoleMode(gIn, gInMode);
    SetConsoleMode(gOut, gOutMode);
    SetConsoleCP(gInCodePage);
    SetConsoleOutputCP(gOutCodePage);
}

bool setupTerminal() {
    gIn = GetStdHandle(STD_INPUT_HANDLE);
    gOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(gIn, &gInMode) || !GetConsoleMode(gOut, &gOutMode)) {
        return false;
    }
    gInCodePage = GetConsoleCP();
    gOutCodePage = GetConsoleOutputCP();
    // Processed input stays off so Ctrl+C arrives as a key.
    if (!SetConsoleMode(gOut, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                                  DISABLE_NEWLINE_AUTO_RETURN) ||
        !SetConsoleMode(gIn, ENABLE_WINDOW_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_EXTENDED_FLAGS)) {
        SetConsoleMode(gOut, gOutMode);
        return false;
    }
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    return true;
}

void queueChar(wchar_t c) {
    if (c >= 0xD800 && c <= 0xDBFF) {
        gHighSurrogate = c;
        return;
    }
    wchar_t pair[2] = {c, 0};
    int n = 1;
    if (c >= 0xDC00 && c <= 0xDFFF) {
        if (!gHighSurrogate) {
            return;
        }
        pair[0] = gHighSurrogate;
        pair[1] = c;
        n = 2;
    }
    gHighSurrogate = 0;
    char out[8];
    const int len = WideCharToMultiByte(CP_UTF8, 0, pair, n, out, sizeof(out), nullptr, nullptr);
    gPending.append(out, static_cast<size_t>(len > 0 ? len : 0));
}

// False on timeout, or (when waiting forever) after a window resize.
bool nextByte(unsigned char& out, int timeoutMs) {
    while (gPending.empty()) {
        const DWORD rc = WaitForSingleObject(gIn, timeoutMs < 0 ? INFINITE : static_cast<DWORD>(timeoutMs));
        if (rc == WAIT_TIMEOUT) {
            return false;
        }
        INPUT_RECORD rec{};
        DWORD n = 0;
        if (rc != WAIT_OBJECT_0 || !ReadConsoleInputW(gIn, &rec, 1, &n) || n == 0) {
            restoreTerminal();
            std::exit(1);
        }
        if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            gResized = 1;
            if (timeoutMs < 0) {
                return false;
            }
        } else if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown &&
                   rec.Event.KeyEvent.uChar.UnicodeChar != 0) {
            for (int i = 0; i < rec.Event.KeyEvent.wRepeatCount; ++i) {
                queueChar(rec.Event.KeyEvent.uChar.UnicodeChar);
            }
        }
    }
    out = static_cast<unsigned char>(gPending.front());
    gPending.erase(0, 1);
    return true;
}

#else

termios gSavedTermios{};

void writeAll(const char* data, size_t size) {
    while (size > 0) {
        const ssize_t n = ::write(STDOUT_FILENO, data, size);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return;
        }
        data += n;
        size -= static_cast<size_t>(n);
    }
}

bool terminalSize(int& rows, int& cols) {
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 || ws.ws_row == 0 || ws.ws_col == 0) {
        return false;
    }
    rows = ws.ws_row;
    cols = ws.ws_col;
    return true;
}

// Only async-signal-safe calls: this also runs from a signal handler.
void restoreTerminal() {
    writeAll(kRestoreSequence, sizeof(kRestoreSequence) - 1);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &gSavedTermios);
}

void onWinch(int) {
    gResized = 1;
}

void onFatalSignal(int sig) {
    restoreTerminal();
    _exit(128 + sig);
}

bool setupTerminal() {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO) || tcgetattr(STDIN_FILENO, &gSavedTermios) == -1) {
        return false;
    }
    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = onWinch;  // no SA_RESTART, so select() wakes up
    sigaction(SIGWINCH, &sa, nullptr);
    sa.sa_handler = onFatalSignal;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);

    termios raw = gSavedTermios;
    raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | ISIG | IEXTEN));
    raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL | BRKINT | INPCK | ISTRIP));
    raw.c_oflag &= static_cast<tcflag_t>(~OPOST);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    return true;
}

// False on timeout, or (when waiting forever) after a window resize.
bool nextByte(unsigned char& out, int timeoutMs) {
    while (true) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        timeval tv{};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        const int rc = select(STDIN_FILENO + 1, &fds, nullptr, nullptr, timeoutMs < 0 ? nullptr : &tv);
        if (rc < 0 && errno == EINTR) {
            if (timeoutMs < 0 && gResized) {
                return false;
            }
            continue;
        }
        if (rc <= 0) {
            return false;
        }
        const ssize_t n = ::read(STDIN_FILENO, &out, 1);
        if (n == 1) {
            return true;
        }
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }
        // The terminal is gone; looping on EOF would spin forever.
        restoreTerminal();
        std::exit(1);
    }
}

#endif

// Decodes one UTF-8 sequence starting at s[i] and advances i. Invalid bytes
// come back as U+FFFD.
char32_t decode(const std::string& s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    int extra = 0;
    char32_t cp = 0;
    if (c < 0x80) {
        ++i;
        return c;
    }
    if ((c & 0xE0) == 0xC0) {
        extra = 1;
        cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        extra = 2;
        cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        extra = 3;
        cp = c & 0x07;
    } else {
        ++i;
        return 0xFFFD;
    }
    if (i + static_cast<size_t>(extra) >= s.size()) {
        ++i;
        return 0xFFFD;
    }
    for (int k = 1; k <= extra; ++k) {
        const unsigned char n = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
        if ((n & 0xC0) != 0x80) {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6) | (n & 0x3F);
    }
    i += static_cast<size_t>(extra) + 1;
    return cp;
}

std::string encode(char32_t cp) {
    std::string out;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

char32_t printable(char32_t cp) {
    if (cp == '\n') {
        return 0x21B5;  // ↵
    }
    if (cp == '\t') {
        return ' ';
    }
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) {
        return 0x00B7;  // ·
    }
    return cp;
}

int charWidth(char32_t cp) {
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x200B && cp <= 0x200F) ||
        (cp >= 0xFE00 && cp <= 0xFE0F)) {
        return 0;
    }
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1F64F) ||
        (cp >= 0x1F900 && cp <= 0x1F9FF) || (cp >= 0x20000 && cp <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

std::string sgr(const Style& s) {
    std::string out = "\x1b[0";
    if (s.attr & kBold) {
        out += ";1";
    }
    if (s.attr & kDim) {
        out += ";2";
    }
    if (s.attr & kUnderline) {
        out += ";4";
    }
    if (s.fg >= 0) {
        out += ";38;5;" + std::to_string(s.fg);
    }
    if (s.bg >= 0) {
        out += ";48;5;" + std::to_string(s.bg);
    }
    out += "m";
    return out;
}

}  // namespace

Tui::Tui() {
    if (!setupTerminal()) {
        std::fputs("sqliteman needs an interactive terminal (on Windows 10 or later).\n", stderr);
        std::exit(1);
    }
    writeRaw("\x1b[?1049h\x1b[?25l");
    begin();
}

Tui::~Tui() {
    restoreTerminal();
}

void Tui::writeRaw(const std::string& s) {
    writeAll(s.data(), s.size());
}

bool Tui::querySize() {
    int r = 24;
    int c = 80;
    terminalSize(r, c);
    const bool changed = r != rows_ || c != cols_;
    rows_ = r;
    cols_ = c;
    return changed;
}

void Tui::begin() {
    if (querySize()) {
        fullRedraw_ = true;
    }
    back_.assign(static_cast<size_t>(rows_) * static_cast<size_t>(cols_), Cell{});
    cursorY_ = cursorX_ = -1;
}

void Tui::restore(const std::vector<Cell>& cells) {
    if (querySize()) {
        fullRedraw_ = true;
    }
    const size_t want = static_cast<size_t>(rows_) * static_cast<size_t>(cols_);
    if (cells.size() == want) {
        back_ = cells;
    } else {
        back_.assign(want, Cell{});  // the terminal was resized under a dialog
    }
    cursorY_ = cursorX_ = -1;
}

void Tui::flush() {
    std::string out = "\x1b[?25l";
    if (front_.size() != back_.size()) {
        fullRedraw_ = true;
    }
    if (fullRedraw_) {
        out += "\x1b[0m\x1b[2J";
    }
    Style current;
    bool haveStyle = false;
    for (int y = 0; y < rows_; ++y) {
        bool positioned = false;
        for (int x = 0; x < cols_; ++x) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(cols_) + static_cast<size_t>(x);
            const Cell& cell = back_[i];
            if (!fullRedraw_ && front_[i].ch == cell.ch && front_[i].style == cell.style) {
                positioned = false;
                continue;
            }
            if (cell.ch.empty()) {
                positioned = false;
                continue;
            }
            if (!positioned) {
                out += "\x1b[" + std::to_string(y + 1) + ";" + std::to_string(x + 1) + "H";
                positioned = true;
            }
            if (!haveStyle || current != cell.style) {
                out += sgr(cell.style);
                current = cell.style;
                haveStyle = true;
            }
            out += cell.ch;
            // Re-position after wide characters in case the terminal disagrees on width.
            if (x + 1 < cols_ && back_[i + 1].ch.empty()) {
                positioned = false;
            }
        }
    }
    out += "\x1b[0m";
    if (cursorY_ >= 0 && cursorY_ < rows_ && cursorX_ >= 0 && cursorX_ < cols_) {
        out += "\x1b[" + std::to_string(cursorY_ + 1) + ";" + std::to_string(cursorX_ + 1) + "H\x1b[?25h";
    }
    writeRaw(out);
    front_ = back_;
    fullRedraw_ = false;
}

int Tui::text(int y, int x, const std::string& s, const Style& style, int maxWidth) {
    if (y < 0 || y >= rows_ || x < 0 || x >= cols_) {
        return 0;
    }
    int limit = cols_ - x;
    if (maxWidth >= 0) {
        limit = std::min(limit, maxWidth);
    }
    if (limit <= 0) {
        return 0;
    }
    const std::string shown = clip(s, limit);
    const size_t base = static_cast<size_t>(y) * static_cast<size_t>(cols_) + static_cast<size_t>(x);
    int used = 0;
    for (size_t i = 0; i < shown.size();) {
        const char32_t cp = printable(decode(shown, i));
        const int w = charWidth(cp);
        if (w == 0) {
            continue;
        }
        if (used + w > limit) {
            break;
        }
        Cell& cell = back_[base + static_cast<size_t>(used)];
        cell.ch = encode(cp);
        cell.style = style;
        if (w == 2) {
            Cell& next = back_[base + static_cast<size_t>(used) + 1];
            next.ch.clear();
            next.style = style;
        }
        used += w;
    }
    return used;
}

void Tui::field(int y, int x, int width, const std::string& s, const Style& style, bool alignRight) {
    if (width <= 0) {
        return;
    }
    fill({y, x, 1, width}, style);
    int off = 0;
    if (alignRight) {
        off = std::max(0, width - Tui::width(s));
    }
    text(y, x + off, s, style, width - off);
}

void Tui::fill(const Rect& r, const Style& style) {
    for (int y = std::max(0, r.y); y < std::min(rows_, r.y + r.h); ++y) {
        for (int x = std::max(0, r.x); x < std::min(cols_, r.x + r.w); ++x) {
            Cell& cell = back_[static_cast<size_t>(y) * static_cast<size_t>(cols_) + static_cast<size_t>(x)];
            cell.ch = " ";
            cell.style = style;
        }
    }
}

void Tui::box(const Rect& r, const std::string& title, const Style& border, const Style& inside) {
    if (r.h < 2 || r.w < 2) {
        return;
    }
    fill(r, inside);
    Style line = border;
    line.bg = inside.bg;
    const int right = r.x + r.w - 1;
    const int bottom = r.y + r.h - 1;
    for (int x = r.x + 1; x < right; ++x) {
        text(r.y, x, "─", line);
        text(bottom, x, "─", line);
    }
    for (int y = r.y + 1; y < bottom; ++y) {
        text(y, r.x, "│", line);
        text(y, right, "│", line);
    }
    text(r.y, r.x, "╭", line);
    text(r.y, right, "╮", line);
    text(bottom, r.x, "╰", line);
    text(bottom, right, "╯", line);
    if (!title.empty() && r.w > 6) {
        Style t = line;
        t.attr |= kBold;
        text(r.y, r.x + 2, " " + clip(title, r.w - 6) + " ", t);
    }
}

void Tui::shadow(const Rect& r) {
    const Style dark = theme::Shadow;
    auto darken = [&](int y, int x) {
        if (y >= 0 && y < rows_ && x >= 0 && x < cols_) {
            back_[static_cast<size_t>(y) * static_cast<size_t>(cols_) + static_cast<size_t>(x)].style = dark;
        }
    };
    for (int x = r.x + 2; x < r.x + r.w + 2; ++x) {
        darken(r.y + r.h, x);
    }
    for (int y = r.y + 1; y < r.y + r.h; ++y) {
        darken(y, r.x + r.w);
        darken(y, r.x + r.w + 1);
    }
}

void Tui::setCursor(int y, int x) {
    cursorY_ = y;
    cursorX_ = x;
}

void Tui::titleBar(const std::string& title, const std::string& subtitle) {
    fill({0, 0, 1, cols_}, theme::Title);
    int x = 1;
    if (!tabs_.empty()) {
        const int n = static_cast<int>(tabs_.size());
        std::vector<std::string> labels;
        for (int i = 0; i < n; ++i) {
            labels.push_back(" " + std::to_string(i + 1) + " " + clip(tabs_[static_cast<size_t>(i)], 20) + " ");
        }
        // Leave out tabs on the left until the active one fits.
        const int room = cols_ - 4;
        int first = 0;
        int used = 0;
        for (int i = 0; i <= activeTab_; ++i) {
            used += width(labels[static_cast<size_t>(i)]) + 1;
        }
        while (first < activeTab_ && used > room) {
            used -= width(labels[static_cast<size_t>(first++)]) + 1;
        }
        if (first > 0) {
            text(0, 0, "◀", theme::Title);
        }
        int i = first;
        for (; i < n; ++i) {
            const std::string& label = labels[static_cast<size_t>(i)];
            if (i > first && x + width(label) > cols_ - 2) {
                break;
            }
            x += text(0, x, label, i == activeTab_ ? theme::CellSel : theme::Title) + 1;
        }
        if (i < n) {
            text(0, cols_ - 1, "▶", theme::Title);
        } else if (cols_ - x > 12) {
            text(0, x + 2, subtitle, theme::TitleSub, cols_ - x - 3);
        }
        return;
    }
    x += text(0, x, "◆ " + title, theme::Title);
    if (!subtitle.empty()) {
        text(0, x + 2, subtitle, theme::TitleSub);
    }
}

void Tui::setTabs(std::vector<std::string> names, int active) {
    tabs_ = std::move(names);
    activeTab_ = std::clamp(active, 0, std::max(0, static_cast<int>(tabs_.size()) - 1));
}

void Tui::statusBar(const std::string& hints, const std::string& right) {
    const int y = rows_ - 1;
    fill({y, 0, 1, cols_}, theme::Status);
    const int rightW = right.empty() ? 0 : std::min(cols_ / 2, width(right) + 2);
    const int end = cols_ - rightW;
    int x = 0;
    size_t start = 0;
    while (start < hints.size() && x < end) {
        size_t bar = hints.find('|', start);
        if (bar == std::string::npos) {
            bar = hints.size();
        }
        const std::string part = hints.substr(start, bar - start);
        start = bar + 1;
        const size_t colon = part.find(':', 1);
        const std::string key = colon == std::string::npos ? std::string() : part.substr(0, colon);
        const std::string action = colon == std::string::npos ? part : part.substr(colon + 1);
        const std::string keyText = key.empty() ? std::string() : " " + key + " ";
        const std::string actionText = " " + action + " ";
        if (x + width(keyText) + width(actionText) > end) {
            break;
        }
        if (!keyText.empty()) {
            x += text(y, x, keyText, theme::StatusKey);
        }
        x += text(y, x, actionText, theme::Status);
    }
    if (rightW > 0) {
        text(y, cols_ - rightW + 1, right, theme::Status, rightW - 1);
    }
}

KeyEvent Tui::readKey() {
    KeyEvent ev;
    unsigned char c = 0;
    while (true) {
        if (gResized) {
            gResized = 0;
            ev.key = Key::Resize;
            return ev;
        }
        if (nextByte(c, -1)) {
            break;
        }
    }

    if (c == 9) {
        ev.key = Key::Tab;
    } else if (c == 10 || c == 13) {
        ev.key = Key::Enter;
    } else if (c == 127 || c == 8) {
        ev.key = Key::Backspace;
    } else if (c >= 1 && c <= 26) {
        ev.key = Key::Ctrl;
        ev.ctrl = static_cast<char>('a' + c - 1);
    } else if (c == 27) {
        unsigned char n = 0;
        ev.key = Key::Esc;
        if (!nextByte(n, 40)) {
            return ev;
        }
        if (n >= '1' && n <= '9') {
            ev.key = Key::TabNumber;
            ev.text = std::string(1, static_cast<char>(n));
            return ev;
        }
        if (n != '[' && n != 'O') {
            return ev;
        }
        std::string params;
        unsigned char m = 0;
        while (nextByte(m, 40)) {
            if (n == '[' && m == '[' && params.empty()) {
                // The Linux text console sends ESC [ [ A to E for F1 to F5.
                static const Key keys[] = {Key::F1, Key::F2, Key::F3, Key::F4, Key::F5};
                ev.key = nextByte(m, 40) && m >= 'A' && m <= 'E' ? keys[m - 'A'] : Key::None;
                return ev;
            }
            if (m >= 0x40 && m <= 0x7E) {
                break;
            }
            params += static_cast<char>(m);
            m = 0;
        }
        const int num = std::atoi(params.c_str());
        // "number;modifier": 3 is Alt and 5 is Ctrl.
        const size_t semicolon = params.find(';');
        const int modifier = semicolon == std::string::npos ? 0 : std::atoi(params.c_str() + semicolon + 1);
        if ((m == '~' && num == 5 && modifier == 5) || (m == 'D' && modifier == 3)) {
            ev.key = Key::PrevTab;
            return ev;
        }
        if ((m == '~' && num == 6 && modifier == 5) || (m == 'C' && modifier == 3)) {
            ev.key = Key::NextTab;
            return ev;
        }
        switch (m) {
        case 'A': ev.key = Key::Up; break;
        case 'B': ev.key = Key::Down; break;
        case 'C': ev.key = Key::Right; break;
        case 'D': ev.key = Key::Left; break;
        case 'H': ev.key = Key::Home; break;
        case 'F': ev.key = Key::End; break;
        case 'Z': ev.key = Key::BackTab; break;
        case 'P': ev.key = Key::F1; break;
        case 'Q': ev.key = Key::F2; break;
        case 'R': ev.key = Key::F3; break;
        case 'S': ev.key = Key::F4; break;
        case '~':
            switch (num) {
            case 1:
            case 7: ev.key = Key::Home; break;
            case 4:
            case 8: ev.key = Key::End; break;
            case 2: ev.key = Key::Insert; break;
            case 3: ev.key = Key::Delete; break;
            case 5: ev.key = Key::PageUp; break;
            case 6: ev.key = Key::PageDown; break;
            case 11: ev.key = Key::F1; break;
            case 12: ev.key = Key::F2; break;
            case 13: ev.key = Key::F3; break;
            case 14: ev.key = Key::F4; break;
            case 15: ev.key = Key::F5; break;
            case 17: ev.key = Key::PrevTab; break;
            case 18: ev.key = Key::NextTab; break;
            default: ev.key = Key::None; break;
            }
            break;
        default: ev.key = Key::None; break;
        }
    } else if (c >= 32) {
        ev.key = Key::Char;
        ev.text = std::string(1, static_cast<char>(c));
        int extra = 0;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
        }
        for (int i = 0; i < extra; ++i) {
            unsigned char n = 0;
            if (!nextByte(n, 40)) {
                break;
            }
            ev.text += static_cast<char>(n);
        }
    }
    return ev;
}

int Tui::width(const std::string& s) {
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        w += charWidth(printable(decode(s, i)));
    }
    return w;
}

std::string Tui::clip(const std::string& s, int maxWidth) {
    if (maxWidth <= 0) {
        return {};
    }
    int w = 0;
    size_t cut = 0;  // end of the prefix that still leaves room for the ellipsis
    for (size_t i = 0; i < s.size();) {
        w += charWidth(printable(decode(s, i)));
        if (w > maxWidth) {
            return s.substr(0, cut) + "…";
        }
        if (w <= maxWidth - 1) {
            cut = i;
        }
    }
    return s;
}
