#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class Key {
    None,
    Char,
    Ctrl,
    Enter,
    Esc,
    Backspace,
    Tab,
    BackTab,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    Insert,
    Delete,
    F1,
    F2,
    F3,
    F4,
    F5,
    PrevTab,    // F6, Ctrl+PageUp or Alt+Left
    NextTab,    // F7, Ctrl+PageDown or Alt+Right
    TabNumber,  // Alt+1 to Alt+9; the digit is in `text`
    Resize,
};

struct KeyEvent {
    Key key = Key::None;
    std::string text;  // one UTF-8 character when key == Key::Char
    char ctrl = 0;     // lower-case letter when key == Key::Ctrl

    bool is(char c) const { return key == Key::Char && text.size() == 1 && text[0] == c; }
    bool isCtrl(char c) const { return key == Key::Ctrl && ctrl == c; }
};

enum Attr : std::uint8_t { kBold = 1, kDim = 2, kUnderline = 4 };

// Colours are xterm-256 palette indexes; -1 keeps the terminal default.
struct Style {
    int fg = -1;
    int bg = -1;
    std::uint8_t attr = 0;

    bool operator==(const Style& o) const { return fg == o.fg && bg == o.bg && attr == o.attr; }
    bool operator!=(const Style& o) const { return !(*this == o); }
};

namespace theme {
inline Style Base{252, 234, 0};
inline Style Muted{244, 234, 0};
inline Style Accent{81, 234, kBold};
inline Style Title{231, 25, kBold};
inline Style TitleSub{153, 25, 0};
inline Style Status{250, 237, 0};
inline Style StatusKey{231, 60, kBold};
inline Style Border{240, 234, 0};
inline Style BorderFocus{81, 234, kBold};
inline Style Header{117, 236, kBold};
inline Style Row{252, 234, 0};
inline Style RowAlt{252, 235, 0};
inline Style RowSel{231, 238, 0};
inline Style CellSel{16, 81, kBold};
inline Style Null{242, 234, 0};
inline Style Panel{252, 236, 0};
inline Style PanelMuted{245, 236, 0};
inline Style PanelAccent{81, 236, kBold};
inline Style Input{231, 239, 0};
inline Style InputFocus{231, 24, 0};
inline Style Button{252, 240, 0};
inline Style ButtonFocus{16, 81, kBold};
inline Style Danger{231, 124, kBold};
inline Style Ok{114, 236, kBold};
inline Style Warn{221, 236, kBold};
inline Style Error{210, 236, kBold};
inline Style SqlKeyword{75, 236, kBold};
inline Style SqlString{150, 236, 0};
inline Style SqlNumber{215, 236, 0};
inline Style DbFile{114, 234, kBold};
inline Style Shadow{238, 232, 0};
inline int Logo[6] = {81, 75, 69, 63, 57, 51};

struct ThemeInfo {
    const char* name;
    const char* description;
};
// The built-in colour schemes, and switching between them (applyTheme returns false for an unknown name).
const std::vector<ThemeInfo>& themes();
bool applyTheme(const std::string& name);
const std::string& currentTheme();
}  // namespace theme

struct Rect {
    int y = 0;
    int x = 0;
    int h = 0;
    int w = 0;
};

struct Cell {
    std::string ch = " ";  // empty for the right half of a wide character
    Style style = theme::Base;
};

// Off-screen cell buffer on a raw-mode ANSI terminal (or Windows console). Drawing calls only touch
// the buffer; flush() writes the cells that changed.
class Tui {
public:
    Tui();
    ~Tui();

    Tui(const Tui&) = delete;
    Tui& operator=(const Tui&) = delete;

    int rows() const { return rows_; }
    int cols() const { return cols_; }

    // Picks up the current terminal size and blanks the buffer.
    void begin();
    void flush();

    // Draws text clipped to maxWidth columns (to the screen edge when negative).
    // Control characters are replaced, so cell data cannot inject escapes.
    int text(int y, int x, const std::string& s, const Style& style, int maxWidth = -1);
    // Draws text and pads with blanks to exactly `width` columns.
    void field(int y, int x, int width, const std::string& s, const Style& style,
               bool alignRight = false);
    void fill(const Rect& r, const Style& style);
    void box(const Rect& r, const std::string& title, const Style& border, const Style& inside);
    void shadow(const Rect& r);
    void setCursor(int y, int x);

    // While tabs are set, the title bar shows them in place of `title`.
    void titleBar(const std::string& title, const std::string& subtitle);
    void setTabs(std::vector<std::string> names, int active);
    // `hints` is "key:action|key:action".
    void statusBar(const std::string& hints, const std::string& right = {});

    KeyEvent readKey();

    std::vector<Cell> snapshot() const { return back_; }
    void restore(const std::vector<Cell>& cells);

    static int width(const std::string& s);
    static std::string clip(const std::string& s, int width);

private:
    void writeRaw(const std::string& s);
    bool querySize();

    int rows_ = 24;
    int cols_ = 80;
    int cursorY_ = -1;
    int cursorX_ = -1;
    bool fullRedraw_ = true;
    std::vector<std::string> tabs_;
    int activeTab_ = 0;
    std::vector<Cell> back_;
    std::vector<Cell> front_;
};
