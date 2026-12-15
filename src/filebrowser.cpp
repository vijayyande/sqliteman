#include "filebrowser.h"

#include "db.h"
#include "flavor.h"
#include "widgets.h"

#include <sys/stat.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Entry {
    std::string name;
    fs::path path;
    bool isDir = false;
    bool isDatabase = false;
    std::uintmax_t size = 0;
    std::string modified;
};

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool hasSqliteHeader(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    char head[16] = {};
    return in.read(head, sizeof(head)) && std::memcmp(head, "SQLite format 3", 16) == 0;
}

std::string humanSize(std::uintmax_t n) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(n);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), u == 0 ? "%.0f %s" : "%.1f %s", v, units[u]);
    return buf;
}

struct FileInfo {
    bool ok = false;
    bool isDir = false;
    bool isRegular = false;
    std::uintmax_t size = 0;
    std::time_t modified = 0;
};

FileInfo fileInfo(const fs::path& p) {
    FileInfo out;
#ifdef _WIN32
    struct _stat64 st {};
    if (_wstat64(p.c_str(), &st) != 0) {
        return out;
    }
    out.isDir = (st.st_mode & _S_IFMT) == _S_IFDIR;
    out.isRegular = (st.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat st {};
    if (::stat(p.c_str(), &st) != 0) {
        return out;
    }
    out.isDir = S_ISDIR(st.st_mode);
    out.isRegular = S_ISREG(st.st_mode);
#endif
    out.ok = true;
    out.size = static_cast<std::uintmax_t>(st.st_size);
    out.modified = static_cast<std::time_t>(st.st_mtime);
    return out;
}

bool localTime(std::time_t when, std::tm& out) {
#ifdef _WIN32
    return localtime_s(&out, &when) == 0;
#else
    return localtime_r(&when, &out) != nullptr;
#endif
}

// Windows has one tree per drive; offered at a drive root.
std::vector<Entry> otherDrives(const fs::path& current) {
    std::vector<Entry> out;
#ifdef _WIN32
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        Entry e;
        e.name = std::string(1, static_cast<char>('A' + i)) + ":";
        e.path = fs::path(e.name + "\\");
        e.isDir = true;
        if ((mask & (1u << i)) && e.path != current.root_path()) {
            out.push_back(std::move(e));
        }
    }
#else
    static_cast<void>(current);
#endif
    return out;
}

std::vector<Entry> readDirectory(const fs::path& dir, bool showHidden, std::string& error) {
    std::vector<Entry> out;
    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        error = ec.message();
        return out;
    }
    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) {
            error = ec.message();
            break;
        }
        Entry e;
        e.path = it->path();
        e.name = e.path.filename().string();
        if (!showHidden && !e.name.empty() && e.name[0] == '.') {
            continue;
        }
        const FileInfo info = fileInfo(e.path);
        if (info.ok) {
            e.isDir = info.isDir;
            // Only regular files are opened: reading a FIFO would block.
            if (info.isRegular) {
                e.size = info.size;
                e.isDatabase = e.size >= 16 && hasSqliteHeader(e.path);
            }
            char when[32] = {};
            std::tm tm{};
            if (localTime(info.modified, tm)) {
                std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
            }
            e.modified = when;
        }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        if (a.isDir != b.isDir) {
            return a.isDir;
        }
        return lower(a.name) < lower(b.name);
    });
    return out;
}

std::vector<std::string> describeDatabase(const fs::path& p) {
    Database db;
    std::string err;
    if (!db.open(p.string(), err, true)) {
        return {err};
    }
    const std::vector<DbObject> objects = db.listObjects(err);
    if (objects.empty()) {
        return {err.empty() ? std::string("(no tables)") : err};
    }
    std::vector<std::string> lines;
    for (const auto& o : objects) {
        lines.push_back((o.isView ? "◇ " : "▦ ") + o.name);
        if (lines.size() >= 200) {
            break;
        }
    }
    return lines;
}

}  // namespace

std::optional<std::string> browseForDatabase(Tui& t, const std::string& startDir) {
    std::error_code ec;
    fs::path dir = fs::absolute(startDir.empty() ? fs::path(".") : fs::path(startDir), ec).lexically_normal();
    if (ec || !fs::is_directory(dir, ec)) {
        dir = fs::current_path(ec);
    }

    bool databasesOnly = false;
    bool showHidden = false;
    std::string filter;
    std::string error;
    std::vector<Entry> all = readDirectory(dir, showHidden, error);
    int sel = 0;
    int scroll = 0;
    fs::path previewPath;
    std::vector<std::string> preview;

    auto reload = [&]() {
        error.clear();
        all = readDirectory(dir, showHidden, error);
        previewPath.clear();
    };
    auto enter = [&](const fs::path& next, const std::string& selectName) {
        dir = next;
        filter.clear();
        reload();
        sel = scroll = 0;
        if (!selectName.empty()) {
            int i = dir.has_relative_path() ? 1 : 0;
            for (const auto& e : all) {
                if (databasesOnly && !e.isDir && !e.isDatabase) {
                    continue;
                }
                if (e.name == selectName) {
                    sel = i;
                    break;
                }
                ++i;
            }
        }
    };
    auto goUp = [&]() {
        if (dir.has_relative_path()) {
            const fs::path from = dir.has_filename() ? dir : dir.parent_path();
            enter(from.parent_path(), from.filename().string());
        }
    };

    while (true) {
        std::vector<Entry> shown;
        if (dir.has_relative_path() && filter.empty()) {
            Entry up;
            up.name = "..";
            up.path = dir.parent_path();
            up.isDir = true;
            shown.push_back(std::move(up));
        }
        for (const auto& e : all) {
            if (databasesOnly && !e.isDir && !e.isDatabase) {
                continue;
            }
            if (!filter.empty() && lower(e.name).find(lower(filter)) == std::string::npos) {
                continue;
            }
            shown.push_back(e);
        }
        if (!dir.has_relative_path() && filter.empty()) {
            const std::vector<Entry> drives = otherDrives(dir);
            shown.insert(shown.end(), drives.begin(), drives.end());
        }
        const int n = static_cast<int>(shown.size());
        sel = std::clamp(sel, 0, std::max(0, n - 1));

        t.begin();
        t.titleBar(kAppName, "Open a database");
        t.text(1, 1, "▸ " + dir.string(), theme::Accent, t.cols() - 2);

        const bool wide = t.cols() >= 96;
        const int sideW = wide ? t.cols() / 3 : 0;
        const Rect list{2, 0, t.rows() - 4, t.cols() - sideW};
        t.box(list, databasesOnly ? "Folders and SQLite files" : "Files", theme::BorderFocus, theme::Base);

        const int view = std::max(1, list.h - 3);
        if (sel < scroll) {
            scroll = sel;
        }
        if (sel >= scroll + view) {
            scroll = sel - view + 1;
        }
        const int inner = list.w - 2;
        const bool showDate = inner >= 56;
        const int dateW = showDate ? 17 : 0;
        const int sizeW = 10;
        const int nameW = std::max(8, inner - sizeW - dateW - 2);
        t.fill({list.y + 1, 1, 1, inner}, theme::Header);
        t.text(list.y + 1, 2, "Name", theme::Header, nameW);
        t.field(list.y + 1, 1 + nameW + 1, sizeW, "Size", theme::Header, true);
        if (showDate) {
            t.text(list.y + 1, 1 + nameW + sizeW + 3, "Modified", theme::Header, dateW - 1);
        }
        for (int i = 0; i < view && scroll + i < n; ++i) {
            const Entry& e = shown[static_cast<size_t>(scroll + i)];
            const bool hi = scroll + i == sel;
            Style st = theme::Base;
            if (e.isDir) {
                st = theme::Accent;
            } else if (e.isDatabase) {
                st = Style{114, 234, kBold};
            }
            if (hi) {
                st = theme::CellSel;
            }
            const int y = list.y + 2 + i;
            t.fill({y, 1, 1, inner}, st);
            const char* icon = e.isDir ? "▸ " : (e.isDatabase ? "◆ " : "  ");
            t.text(y, 2, icon + e.name + (e.isDir && e.name != ".." ? "/" : ""), st, nameW - 1);
            t.field(y, 1 + nameW + 1, sizeW, e.isDir ? std::string() : humanSize(e.size), st, true);
            if (showDate) {
                t.text(y, 1 + nameW + sizeW + 3, e.modified, st, dateW - 1);
            }
        }
        if (n == 0) {
            t.text(list.y + 2, 3, error.empty() ? "Nothing matches" : error, theme::Muted, inner - 2);
        }

        if (wide) {
            const Rect side{2, list.w, list.h, sideW};
            t.box(side, "Preview", theme::Border, theme::Base);
            if (n > 0 && shown[static_cast<size_t>(sel)].isDatabase) {
                const Entry& e = shown[static_cast<size_t>(sel)];
                if (previewPath != e.path) {
                    previewPath = e.path;
                    preview = describeDatabase(e.path);
                }
                t.text(side.y + 1, side.x + 2, e.name, theme::Accent, side.w - 4);
                for (int i = 0; i < side.h - 4 && i < static_cast<int>(preview.size()); ++i) {
                    t.text(side.y + 3 + i, side.x + 2, preview[static_cast<size_t>(i)], theme::Base, side.w - 4);
                }
            } else {
                t.text(side.y + 1, side.x + 2, "Select a ◆ SQLite file", theme::Muted, side.w - 4);
                t.text(side.y + 2, side.x + 2, "to see its tables.", theme::Muted, side.w - 4);
            }
        }

        t.text(t.rows() - 2, 1, filter.empty() ? "Type to search this folder" : "Search: " + filter + "▏",
               filter.empty() ? theme::Muted : theme::Accent, t.cols() - 2);
        t.statusBar("Enter:open|←:parent|F2:only databases|F3:hidden|F4:go to path|F5:new database|Esc:back",
                    std::to_string(n ? sel + 1 : 0) + "/" + std::to_string(n));
        t.flush();

        const KeyEvent k = t.readKey();
        if (k.key == Key::Esc || k.isCtrl('c')) {
            if (!filter.empty() && k.key == Key::Esc) {
                filter.clear();
                sel = 0;
                continue;
            }
            return std::nullopt;
        }
        if (k.key == Key::Up) {
            --sel;
        } else if (k.key == Key::Down) {
            ++sel;
        } else if (k.key == Key::PageUp) {
            sel -= view;
        } else if (k.key == Key::PageDown) {
            sel += view;
        } else if (k.key == Key::Home) {
            sel = 0;
        } else if (k.key == Key::End) {
            sel = n - 1;
        } else if (k.key == Key::Left) {
            goUp();
        } else if (k.key == Key::Backspace) {
            if (filter.empty()) {
                goUp();
            } else {
                // Drop one whole UTF-8 character.
                while (!filter.empty() && (static_cast<unsigned char>(filter.back()) & 0xC0) == 0x80) {
                    filter.pop_back();
                }
                if (!filter.empty()) {
                    filter.pop_back();
                }
                sel = 0;
            }
        } else if (k.key == Key::Char) {
            filter += k.text;
            sel = 0;
        } else if (k.key == Key::F2) {
            databasesOnly = !databasesOnly;
            sel = 0;
        } else if (k.key == Key::F3) {
            showHidden = !showHidden;
            reload();
        } else if (k.key == Key::F4) {
            const auto typed = inputBox(t, "Go to", "Folder or database file:", dir.string() + "/");
            if (!typed || typed->empty()) {
                continue;
            }
            std::string s = *typed;
            #ifdef _WIN32
            const char* home = std::getenv("USERPROFILE");
#else
            const char* home = std::getenv("HOME");
#endif
            if (s[0] == '~' && home) {
                s = home + s.substr(1);
            }
            fs::path p(s);
            if (p.is_relative()) {
                p = dir / p;
            }
            p = p.lexically_normal();
            if (fs::is_directory(p, ec)) {
                enter(p, "");
            } else if (fs::is_regular_file(p, ec)) {
                return p.string();
            } else {
                messageBox(t, "Not found", p.string(), true);
            }
        } else if (k.key == Key::F5) {
            const auto name = inputBox(t, "New database", "File name (in this folder):", "data.sqlite");
            if (!name || name->empty()) {
                continue;
            }
            const fs::path p = (dir / *name).lexically_normal();
            if (fs::exists(p, ec)) {
                messageBox(t, "Already exists", p.string() + " already exists. Select it to open it.", true);
                continue;
            }
            return p.string();
        } else if ((k.key == Key::Enter || k.key == Key::Right) && n > 0) {
            const Entry e = shown[static_cast<size_t>(sel)];
            if (e.name == "..") {
                goUp();
            } else if (e.isDir) {
                enter(e.path, "");
            } else if (k.key == Key::Enter) {
                if (!fs::is_regular_file(e.path, ec)) {
                    messageBox(t, "Cannot open", e.name + " is not a regular file.", true);
                    continue;
                }
                return e.path.string();
            }
        }
    }
}
