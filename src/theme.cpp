#include "recent.h"
#include "themes.h"
#include "widgets.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace theme {
namespace {

// One colour scheme, as xterm-256 palette numbers.
struct Palette {
    const char* name;
    const char* description;
    int bg, panel, rowAlt, sel, selFg;           // surfaces
    int fg, muted, nullFg;                       // text
    int accent, header, cellFg;                  // highlights
    int titleBg, titleFg, titleSub;              // title bar
    int statusBg, statusFg, keyBg, keyFg;        // status bar
    int border;
    int inputBg, inputFg, inputFocus, inputFocusFg, button;
    int ok, warn, err, danger;
    int kw, str, num;                            // SQL highlighting
    int shadow;
    int logo[6];
};

const Palette kPalettes[] = {
    {"Midnight", "Dark blue, the default",
     234, 236, 235, 238, 231, 252, 244, 242, 81, 117, 16, 25, 231, 153, 237, 250, 60, 231, 240, 239, 231, 24, 231, 240,
     114, 221, 210, 124, 75, 150, 215, 232, {81, 75, 69, 63, 57, 51}},
    {"Daylight", "Light background",
     255, 254, 253, 153, 16, 236, 245, 248, 25, 24, 231, 31, 231, 195, 252, 238, 67, 231, 247, 231, 236, 153, 16, 252,
     28, 130, 160, 160, 25, 28, 130, 250, {25, 31, 32, 33, 39, 38}},
    {"Nord", "Cool grey and ice blue",
     236, 238, 237, 240, 231, 253, 246, 243, 110, 111, 16, 60, 231, 152, 238, 252, 67, 231, 243, 240, 231, 60, 231, 241,
     108, 222, 174, 131, 110, 108, 180, 234, {110, 109, 74, 68, 67, 61}},
    {"Dracula", "Purple and pink",
     235, 236, 237, 60, 231, 253, 103, 102, 141, 212, 16, 98, 231, 189, 237, 250, 61, 231, 61, 238, 231, 98, 231, 239,
     84, 228, 203, 161, 212, 228, 141, 233, {212, 177, 141, 135, 99, 98}},
    {"Solarized", "Muted teal and gold",
     234, 235, 236, 238, 230, 245, 241, 240, 37, 33, 234, 24, 230, 152, 236, 244, 66, 230, 240, 237, 230, 24, 230, 238,
     64, 136, 160, 124, 33, 37, 166, 233, {136, 166, 160, 125, 61, 33}},
    {"Amber", "Old amber monitor",
     232, 233, 233, 94, 232, 214, 130, 94, 220, 214, 232, 130, 232, 214, 52, 172, 130, 232, 94, 52, 214, 130, 232, 52,
     214, 220, 208, 124, 220, 214, 208, 16, {220, 214, 208, 172, 136, 130}},
    {"Green screen", "Phosphor terminal",
     16, 233, 232, 22, 46, 40, 28, 22, 46, 82, 16, 22, 46, 40, 233, 34, 28, 16, 28, 233, 46, 28, 16, 233,
     46, 226, 196, 88, 46, 82, 118, 232, {46, 40, 34, 28, 22, 22}},
    {"High contrast", "Black and white with yellow",
     16, 16, 233, 21, 231, 231, 250, 244, 226, 51, 16, 21, 231, 231, 231, 16, 226, 16, 250, 16, 231, 226, 16, 238,
     46, 226, 203, 196, 51, 46, 220, 235, {226, 220, 214, 208, 202, 196}},
};

constexpr size_t kCount = sizeof kPalettes / sizeof kPalettes[0];
std::string g_current = "Midnight";

void assign(const Palette& p) {
    g_current = p.name;
    Base = {p.fg, p.bg, 0};
    Muted = {p.muted, p.bg, 0};
    Accent = {p.accent, p.bg, kBold};
    Title = {p.titleFg, p.titleBg, kBold};
    TitleSub = {p.titleSub, p.titleBg, 0};
    Status = {p.statusFg, p.statusBg, 0};
    StatusKey = {p.keyFg, p.keyBg, kBold};
    Border = {p.border, p.bg, 0};
    BorderFocus = {p.accent, p.bg, kBold};
    Header = {p.header, p.panel, kBold};
    Row = {p.fg, p.bg, 0};
    RowAlt = {p.fg, p.rowAlt, 0};
    RowSel = {p.selFg, p.sel, 0};
    CellSel = {p.cellFg, p.accent, kBold};
    Null = {p.nullFg, p.bg, 0};
    Panel = {p.fg, p.panel, 0};
    PanelMuted = {p.muted, p.panel, 0};
    PanelAccent = {p.accent, p.panel, kBold};
    Input = {p.inputFg, p.inputBg, 0};
    InputFocus = {p.inputFocusFg, p.inputFocus, 0};
    Button = {p.fg, p.button, 0};
    ButtonFocus = {p.cellFg, p.accent, kBold};
    Danger = {231, p.danger, kBold};
    Ok = {p.ok, p.panel, kBold};
    Warn = {p.warn, p.panel, kBold};
    Error = {p.err, p.panel, kBold};
    SqlKeyword = {p.kw, p.panel, kBold};
    SqlString = {p.str, p.panel, 0};
    SqlNumber = {p.num, p.panel, 0};
    DbFile = {p.ok, p.bg, kBold};
    Shadow = {p.muted, p.shadow, 0};
    for (int i = 0; i < 6; ++i) {
        Logo[i] = p.logo[i];
    }
}

}  // namespace

const std::vector<ThemeInfo>& themes() {
    static const std::vector<ThemeInfo> list = [] {
        std::vector<ThemeInfo> out;
        for (const Palette& p : kPalettes) {
            out.push_back({p.name, p.description});
        }
        return out;
    }();
    return list;
}

bool applyTheme(const std::string& name) {
    for (const Palette& p : kPalettes) {
        if (name == p.name) {
            assign(p);
            return true;
        }
    }
    return false;
}

const std::string& currentTheme() {
    return g_current;
}

}  // namespace theme

void loadSavedTheme() {
    const std::string file = recent::configFile("theme.txt");
    if (file.empty()) {
        return;
    }
    std::ifstream in(file);
    std::string name;
    if (std::getline(in, name)) {
        while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) {
            name.pop_back();
        }
        theme::applyTheme(name);
    }
}

namespace {

void saveTheme(const std::string& name) {
    const std::string file = recent::configFile("theme.txt");
    if (file.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
    std::ofstream out(file, std::ios::trunc);
    out << name << '\n';
}

}  // namespace

bool chooseTheme(Tui& t) {
    const auto& list = theme::themes();
    const std::string original = theme::currentTheme();
    int sel = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (original == list[i].name) {
            sel = static_cast<int>(i);
        }
    }
    const int n = static_cast<int>(list.size());
    Backdrop back(t);
    while (true) {
        theme::applyTheme(list[static_cast<size_t>(sel)].name);
        back.draw();
        const Rect r = centered(t, std::max(n + 6, 17), 74);
        drawDialog(t, r, "Colour themes");
        for (int i = 0; i < n; ++i) {
            t.field(r.y + 2 + i, r.x + 2, 22, (i == sel ? "▸ " : "  ") + std::string(list[static_cast<size_t>(i)].name),
                    i == sel ? theme::CellSel : theme::Panel);
        }
        t.text(r.y + n + 3, r.x + 2, list[static_cast<size_t>(sel)].description, theme::PanelMuted, 22);

        // A small sample drawn with the colours of the highlighted theme.
        const Rect p{r.y + 1, r.x + 26, 12, r.w - 28};
        t.box(p, "Preview", theme::BorderFocus, theme::Base);
        t.field(p.y + 1, p.x + 1, p.w - 2, " id  name        city", theme::Header);
        t.field(p.y + 2, p.x + 1, p.w - 2, "  1  Ada         London", theme::Row);
        t.field(p.y + 3, p.x + 1, p.w - 2, "  2  Zoë         Zürich", theme::RowSel);
        t.field(p.y + 4, p.x + 1, p.w - 2, "  3  Li Wei      Beijing", theme::RowAlt);
        t.field(p.y + 5, p.x + 1, p.w - 2, "  4  (NULL)", theme::Null);
        int x = p.x + 2;
        x += t.text(p.y + 7, x, "SELECT", theme::SqlKeyword) + 1;
        x += t.text(p.y + 7, x, "name", theme::Base) + 1;
        x += t.text(p.y + 7, x, "WHERE", theme::SqlKeyword) + 1;
        x += t.text(p.y + 7, x, "'Ada'", theme::SqlString) + 1;
        t.text(p.y + 7, x, "42", theme::SqlNumber);
        t.text(p.y + 8, p.x + 2, " saved ", theme::Ok);
        t.text(p.y + 8, p.x + 11, " careful ", theme::Warn);
        t.text(p.y + 8, p.x + 22, " failed ", theme::Error);
        drawButton(t, p.y + 10, p.x + 3, "Save", true);
        drawButton(t, p.y + 10, p.x + 14, "Cancel", false);

        t.text(r.y + r.h - 2, r.x + 2, "↑↓ try · Enter keep · Esc cancel", theme::PanelMuted, r.w - 4);
        t.flush();
        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            theme::applyTheme(original);
            return false;
        }
        if (k.key == Key::Enter) {
            saveTheme(list[static_cast<size_t>(sel)].name);
            return true;
        }
        if (k.key == Key::Up) {
            sel = (sel + n - 1) % n;
        } else if (k.key == Key::Down) {
            sel = (sel + 1) % n;
        } else if (k.key == Key::Home) {
            sel = 0;
        } else if (k.key == Key::End) {
            sel = n - 1;
        }
    }
}
