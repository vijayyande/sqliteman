#pragma once

#include <string>
#include <termios.h>
#include <vector>

enum class Key : int {
    Char = 0,
    Enter = 1000,
    Esc,
    Backspace,
    Tab,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    Delete,
    CtrlC
};

struct KeyEvent {
    Key key = Key::Char;
    char ch = 0;
};

struct FormField {
    std::string label;
    std::string hint;
    std::string value;
};

class Tui {
public:
    Tui();
    ~Tui();

    Tui(const Tui&) = delete;
    Tui& operator=(const Tui&) = delete;

    int rows() const { return rows_; }
    int cols() const { return cols_; }
    void refreshSize();

    void clear();
    void flush();
    void hideCursor();
    void showCursor();
    void move(int row, int col);

    void put(int row, int col, const std::string& text);
    void put(int row, int col, const std::string& text, const std::string& style);
    void hline(int row, int col, int width, const std::string& ch = "─");
    void fill(int row, int col, int width, char ch = ' ');
    void box(int row, int col, int height, int width, const std::string& title = {});
    void status(const std::string& left, const std::string& right = {});
    void header(const std::string& title, const std::string& subtitle = {});

    KeyEvent readKey();

    int menu(const std::string& title,
             const std::vector<std::string>& items,
             int selected = 0,
             const std::string& hint = "↑↓ move  Enter select  Esc back");

    std::string prompt(const std::string& title,
                       const std::string& label,
                       const std::string& initial = {},
                       bool allowEmpty = true);

    // All fields visible in a scrolling form. Esc reverts the focused field if it
    // was edited, or cancels the form if the field is unchanged. Returns false
    // on cancel (fields restored to their original values).
    bool form(const std::string& title, std::vector<FormField>& fields);

    bool confirm(const std::string& title, const std::string& message);
    void message(const std::string& title, const std::string& text);
    void waitStatus(const std::string& text);

    static std::string clip(const std::string& s, int width);
    static int displayWidth(const std::string& s);

    static const char* Reset;
    static const char* Bold;
    static const char* Dim;
    static const char* Reverse;
    static const char* FgCyan;
    static const char* FgYellow;
    static const char* FgGreen;
    static const char* FgRed;
    static const char* FgWhite;
    static const char* FgBlack;
    static const char* BgBlue;
    static const char* BgCyan;
    static const char* BgGray;

private:
    void writeRaw(const std::string& s);
    void enableRaw();
    void disableRaw();

    termios original_{};
    bool raw_ = false;
    int rows_ = 24;
    int cols_ = 80;
    std::string buf_;
};
