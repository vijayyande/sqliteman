#include "nosqlui.h"

#include "recent.h"
#include "redis.h"
#include "widgets.h"

#include <algorithm>
#include <memory>

#ifdef SQLMAN_MONGO
#include "mongoui.h"
#endif

// ---- specs --------------------------------------------------------------------

namespace {

std::string encode(const std::string& v) {
    std::string out;
    for (const char c : v) {
        out += c == ';' ? "%3B" : c == '%' ? "%25" : std::string(1, c);
    }
    return out;
}

std::string decode(const std::string& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v.compare(i, 3, "%3B") == 0) {
            out += ';';
            i += 2;
        } else if (v.compare(i, 3, "%25") == 0) {
            out += '%';
            i += 2;
        } else {
            out += v[i];
        }
    }
    return out;
}

}  // namespace

bool parseNoSqlSpec(const std::string& spec, NoSqlSpec& out) {
    const size_t colon = spec.find(':');
    if (colon == std::string::npos) {
        return false;
    }
    out.scheme = spec.substr(0, colon);
    size_t i = colon + 1;
    while (i < spec.size()) {
        size_t end = spec.find(';', i);
        if (end == std::string::npos) {
            end = spec.size();
        }
        const std::string part = spec.substr(i, end - i);
        const size_t eq = part.find('=');
        if (eq != std::string::npos) {
            const std::string key = part.substr(0, eq);
            const std::string value = decode(part.substr(eq + 1));
            if (key == "host") {
                out.host = value;
            } else if (key == "port") {
                out.port = value;
            } else if (key == "database") {
                out.database = value;
            } else if (key == "user") {
                out.user = value;
            } else if (key == "authdb") {
                out.authDb = value;
            }
        }
        i = end + 1;
    }
    return true;
}

std::string formatNoSqlSpec(const NoSqlSpec& s) {
    return s.scheme + ":host=" + encode(s.host) + ";port=" + encode(s.port) + ";database=" + encode(s.database) +
           ";user=" + encode(s.user) + (s.authDb.empty() ? "" : ";authdb=" + encode(s.authDb));
}

// ---- Redis browser --------------------------------------------------------------

namespace {

struct RedisView {
    std::string type;
    long long ttl = -1;
    long long size = 0;  // elements, or bytes for a string
    std::string text;    // string value
    std::vector<std::string> columns;
    std::vector<std::vector<Value>> rows;
    std::string error;
};

std::vector<std::string> splitCommand(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    bool any = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quote) {
            if (c == '\\' && i + 1 < line.size() && quote == '"') {
                const char n = line[++i];
                cur += n == 'n' ? '\n' : n == 't' ? '\t' : n;
            } else if (c == quote) {
                quote = 0;
            } else {
                cur += c;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
            any = true;
        } else if (c == ' ' || c == '\t') {
            if (any || !cur.empty()) {
                out.push_back(cur);
                cur.clear();
                any = false;
            }
        } else {
            cur += c;
        }
    }
    if (any || !cur.empty()) {
        out.push_back(cur);
    }
    return out;
}

void formatReply(const RedisReply& r, int indent, std::vector<std::string>& lines, size_t cap) {
    if (lines.size() >= cap) {
        return;
    }
    const std::string pad(static_cast<size_t>(indent) * 2, ' ');
    switch (r.type) {
    case RedisReply::Type::Nil:
        lines.push_back(pad + "(nil)");
        break;
    case RedisReply::Type::Status:
        lines.push_back(pad + r.str);
        break;
    case RedisReply::Type::Error:
        lines.push_back(pad + "(error) " + r.str);
        break;
    case RedisReply::Type::Integer:
        lines.push_back(pad + "(integer) " + std::to_string(r.integer));
        break;
    case RedisReply::Type::Bulk:
        lines.push_back(pad + "\"" + r.str + "\"");
        break;
    case RedisReply::Type::Array:
        if (r.items.empty()) {
            lines.push_back(pad + "(empty)");
        }
        for (size_t i = 0; i < r.items.size(); ++i) {
            if (r.items[i].type == RedisReply::Type::Array) {
                lines.push_back(pad + std::to_string(i + 1) + ")");
                formatReply(r.items[i], indent + 1, lines, cap);
            } else {
                std::vector<std::string> one;
                formatReply(r.items[i], 0, one, 1);
                lines.push_back(pad + std::to_string(i + 1) + ") " + (one.empty() ? std::string() : one[0]));
            }
        }
        break;
    }
}

class RedisBrowser {
public:
    RedisBrowser(Tui& t, RedisClient& c, NativeTarget target) : t_(t), c_(c), target_(std::move(target)) {
        db_ = std::atoi(target_.database.c_str());
    }

    void run() {
        loadKeys();
        loadValue();
        while (c_.connected()) {
            draw();
            const KeyEvent k = t_.readKey();
            if (k.key == Key::Resize) {
                continue;
            }
            if (k.key == Key::Esc || k.isCtrl('c')) {
                if (valueFocus_) {
                    valueFocus_ = false;
                    continue;
                }
                return;
            }
            if (k.key == Key::Tab || k.key == Key::BackTab) {
                valueFocus_ = !valueFocus_ && !keys_.empty();
                continue;
            }
            if (k.is(':')) {
                console();
            } else if (k.key == Key::F5) {
                loadKeys();
                loadValue();
            } else if (k.is('/')) {
                const auto p = inputBox(t_, "Filter keys", "Pattern (* matches anything, ? one character)", pattern_);
                if (p) {
                    pattern_ = p->empty() ? "*" : *p;
                    loadKeys();
                    loadValue();
                }
            } else if (k.is('d')) {
                switchDatabase();
            } else if (k.is('n')) {
                newKey();
            } else if (valueFocus_) {
                valueKey(k);
            } else {
                keyListKey(k);
            }
        }
        messageBox(t_, "Disconnected", "The connection to the Redis server was lost.", true);
    }

private:
    Tui& t_;
    RedisClient& c_;
    NativeTarget target_;
    std::string pattern_ = "*";
    std::vector<std::string> keys_;
    bool moreKeys_ = false;
    int sel_ = 0;
    int scroll_ = 0;
    bool valueFocus_ = false;
    RedisView view_;
    Grid grid_;
    long long dbSize_ = 0;
    int db_ = 0;

    const std::string& current() const { return keys_[static_cast<size_t>(sel_)]; }

    bool check(const RedisReply& r) {
        if (r.isError()) {
            messageBox(t_, "Redis said no", r.str, true);
            return false;
        }
        return true;
    }

    void loadKeys() {
        keys_.clear();
        moreKeys_ = false;
        std::string cursor = "0";
        do {
            const RedisReply r = c_.command({"SCAN", cursor, "MATCH", pattern_, "COUNT", "1000"});
            if (r.isError() || r.items.size() != 2) {
                break;
            }
            cursor = r.items[0].str;
            for (const auto& k : r.items[1].items) {
                keys_.push_back(k.str);
            }
            if (keys_.size() >= 5000) {
                moreKeys_ = cursor != "0";
                break;
            }
        } while (cursor != "0" && c_.connected());
        std::sort(keys_.begin(), keys_.end());
        keys_.erase(std::unique(keys_.begin(), keys_.end()), keys_.end());
        sel_ = std::clamp(sel_, 0, std::max(0, static_cast<int>(keys_.size()) - 1));
        const RedisReply size = c_.command({"DBSIZE"});
        dbSize_ = size.type == RedisReply::Type::Integer ? size.integer : 0;
    }

    void loadValue() {
        view_ = RedisView{};
        grid_.reset();
        if (keys_.empty()) {
            return;
        }
        const std::string& key = current();
        const RedisReply type = c_.command({"TYPE", key});
        view_.type = type.str;
        const RedisReply ttl = c_.command({"PTTL", key});
        view_.ttl = ttl.type == RedisReply::Type::Integer ? ttl.integer : -1;
        auto rowsFromPairs = [&](const RedisReply& r, const char* a, const char* b, bool scoreSecond) {
            view_.columns = {a, b};
            for (size_t i = 0; i + 1 < r.items.size(); i += 2) {
                Value second = scoreSecond ? Value::guess(r.items[i + 1].str) : Value::text(r.items[i + 1].str);
                view_.rows.push_back({Value::text(r.items[i].str), std::move(second)});
            }
        };
        if (view_.type == "string") {
            const RedisReply v = c_.command({"GET", key});
            view_.text = v.str;
            view_.size = static_cast<long long>(v.str.size());
        } else if (view_.type == "hash") {
            const RedisReply len = c_.command({"HLEN", key});
            view_.size = len.integer;
            rowsFromPairs(c_.command({"HGETALL", key}), "Field", "Value", false);
        } else if (view_.type == "list") {
            const RedisReply len = c_.command({"LLEN", key});
            view_.size = len.integer;
            view_.columns = {"Index", "Value"};
            const RedisReply r = c_.command({"LRANGE", key, "0", "999"});
            for (size_t i = 0; i < r.items.size(); ++i) {
                view_.rows.push_back({Value::guess(std::to_string(i)), Value::text(r.items[i].str)});
            }
        } else if (view_.type == "set") {
            const RedisReply len = c_.command({"SCARD", key});
            view_.size = len.integer;
            view_.columns = {"Member"};
            const RedisReply r = c_.command({"SSCAN", key, "0", "COUNT", "1000"});
            if (r.items.size() == 2) {
                for (const auto& m : r.items[1].items) {
                    view_.rows.push_back({Value::text(m.str)});
                }
            }
        } else if (view_.type == "zset") {
            const RedisReply len = c_.command({"ZCARD", key});
            view_.size = len.integer;
            rowsFromPairs(c_.command({"ZRANGE", key, "0", "999", "WITHSCORES"}), "Member", "Score", true);
        } else if (view_.type == "stream") {
            const RedisReply len = c_.command({"XLEN", key});
            view_.size = len.integer;
            view_.columns = {"ID", "Fields"};
            const RedisReply r = c_.command({"XRANGE", key, "-", "+", "COUNT", "200"});
            for (const auto& entry : r.items) {
                if (entry.items.size() != 2) {
                    continue;
                }
                std::string fields;
                for (size_t i = 0; i + 1 < entry.items[1].items.size(); i += 2) {
                    fields += (fields.empty() ? "" : "  ") + entry.items[1].items[i].str + "=" + entry.items[1].items[i + 1].str;
                }
                view_.rows.push_back({Value::text(entry.items[0].str), Value::text(fields)});
            }
        }
    }

    bool editable() const { return view_.type == "string" || view_.type == "hash" || view_.type == "list" || view_.type == "zset"; }

    void draw() {
        t_.begin();
        t_.titleBar("Redis", c_.label() + " · db " + std::to_string(db_));
        const int h = t_.rows() - 2;
        const int leftW = std::clamp(t_.cols() / 3, 24, 44);
        const Rect left{1, 0, h, leftW};
        const Rect right{1, leftW, h, t_.cols() - leftW};
        t_.box(left, "Keys · " + pattern_, valueFocus_ ? theme::Border : theme::BorderFocus, theme::Base);
        const int inner = h - 2;
        if (sel_ < scroll_) {
            scroll_ = sel_;
        }
        if (sel_ >= scroll_ + inner) {
            scroll_ = sel_ - inner + 1;
        }
        if (keys_.empty()) {
            t_.text(left.y + 1, left.x + 2, "No keys match", theme::Muted, leftW - 4);
        }
        for (int i = 0; i < inner && scroll_ + i < static_cast<int>(keys_.size()); ++i) {
            const int idx = scroll_ + i;
            t_.field(left.y + 1 + i, left.x + 1, leftW - 2, (idx == sel_ ? "▸ " : "  ") + keys_[static_cast<size_t>(idx)],
                     idx == sel_ ? (valueFocus_ ? theme::RowSel : theme::CellSel) : theme::Row);
        }
        const std::string count = std::to_string(keys_.size()) + (moreKeys_ ? "+" : "") + " of " + std::to_string(dbSize_) + " keys";
        t_.text(left.y + h - 1, left.x + 2, " " + count + " ", theme::Muted, leftW - 4);

        std::string title = keys_.empty() ? "Value" : current();
        t_.box(right, title, valueFocus_ ? theme::BorderFocus : theme::Border, theme::Base);
        if (!keys_.empty()) {
            const std::string ttl = view_.ttl >= 0 ? "expires in " + std::to_string(view_.ttl / 1000) + " s" : "no expiry";
            const std::string unit = view_.type == "string" ? " bytes" : " items";
            t_.text(right.y + 1, right.x + 2, view_.type + " · " + std::to_string(view_.size) + unit + " · " + ttl,
                    theme::Accent, right.w - 4);
            const Rect body{right.y + 3, right.x + 1, right.h - 4, right.w - 2};
            if (view_.type == "string") {
                int y = body.y;
                size_t start = 0;
                while (y < body.y + body.h && start <= view_.text.size()) {
                    size_t end = view_.text.find('\n', start);
                    if (end == std::string::npos) {
                        end = view_.text.size();
                    }
                    t_.text(y++, body.x + 1, view_.text.substr(start, end - start), theme::Base, body.w - 2);
                    start = end + 1;
                    if (end == view_.text.size()) {
                        break;
                    }
                }
            } else if (!view_.columns.empty()) {
                grid_.draw(t_, body, view_.columns, view_.rows, valueFocus_);
            } else {
                t_.text(body.y, body.x + 1, "This type cannot be shown here.", theme::Muted, body.w - 2);
            }
        }
        std::string hints = valueFocus_ ? "Enter:edit|i:add|Del:remove|Tab:keys|n:new key|:run command|Esc:keys"
                                        : "Enter:open|/:filter|n:new|Del:delete|t:expire|r:rename|d:database|::command|F5:reload|Esc:back";
        t_.statusBar(hints);
        t_.flush();
    }

    void keyListKey(const KeyEvent& k) {
        const int n = static_cast<int>(keys_.size());
        const int before = sel_;
        if (k.key == Key::Up) {
            sel_ = std::max(0, sel_ - 1);
        } else if (k.key == Key::Down) {
            sel_ = std::min(n - 1, sel_ + 1);
        } else if (k.key == Key::PageUp) {
            sel_ = std::max(0, sel_ - 15);
        } else if (k.key == Key::PageDown) {
            sel_ = std::min(n - 1, sel_ + 15);
        } else if (k.key == Key::Home) {
            sel_ = 0;
        } else if (k.key == Key::End) {
            sel_ = std::max(0, n - 1);
        } else if (k.key == Key::Enter && n > 0) {
            valueFocus_ = true;
        } else if (n > 0 && k.key == Key::Delete) {
            if (confirmBox(t_, "Delete key", "Delete \"" + current() + "\" and its value?", true) &&
                check(c_.command({"DEL", current()}))) {
                loadKeys();
                loadValue();
            }
        } else if (n > 0 && k.is('t')) {
            const auto s = inputBox(t_, "Expiry", "Seconds until the key expires (empty keeps it forever)");
            if (s) {
                const RedisReply r = s->empty() ? c_.command({"PERSIST", current()}) : c_.command({"EXPIRE", current(), *s});
                if (check(r)) {
                    loadValue();
                }
            }
        } else if (n > 0 && k.is('r')) {
            const auto name = inputBox(t_, "Rename key", "New name", current());
            if (name && !name->empty() && *name != current() && check(c_.command({"RENAME", current(), *name}))) {
                loadKeys();
                const auto it = std::find(keys_.begin(), keys_.end(), *name);
                sel_ = it == keys_.end() ? sel_ : static_cast<int>(it - keys_.begin());
                loadValue();
            }
        }
        if (sel_ != before) {
            loadValue();
        }
    }

    void valueKey(const KeyEvent& k) {
        const int n = static_cast<int>(view_.rows.size());
        const int cols = static_cast<int>(view_.columns.size());
        if (view_.type != "string" && grid_.handle(k, n, cols)) {
            return;
        }
        const std::string& key = current();
        const std::string& type = view_.type;
        const size_t row = static_cast<size_t>(grid_.row);
        bool changed = false;
        if (k.key == Key::Enter) {
            if (type == "string") {
                const auto v = editorBox(t_, "Edit " + key, view_.text);
                if (v) {
                    RedisReply r = c_.command({"SET", key, *v, "KEEPTTL"});
                    if (r.isError()) {
                        r = c_.command({"SET", key, *v});  // servers before 6.0
                    }
                    changed = check(r);
                }
            } else if (n > 0 && type == "hash") {
                const auto v = editorBox(t_, "Edit field " + view_.rows[row][0].data, view_.rows[row][1].data);
                changed = v && check(c_.command({"HSET", key, view_.rows[row][0].data, *v}));
            } else if (n > 0 && type == "list") {
                const auto v = editorBox(t_, "Edit item " + view_.rows[row][0].data, view_.rows[row][1].data);
                changed = v && check(c_.command({"LSET", key, view_.rows[row][0].data, *v}));
            } else if (n > 0 && type == "zset") {
                const auto v = inputBox(t_, "Score of " + view_.rows[row][0].data, "New score", view_.rows[row][1].data);
                changed = v && check(c_.command({"ZADD", key, *v, view_.rows[row][0].data}));
            }
        } else if (k.is('i')) {
            if (type == "hash") {
                const auto f = inputBox(t_, "Add field", "Field name");
                const auto v = f && !f->empty() ? editorBox(t_, "Value of " + *f, "") : std::nullopt;
                changed = v && check(c_.command({"HSET", key, *f, *v}));
            } else if (type == "list") {
                const auto v = editorBox(t_, "Append to list", "");
                changed = v && check(c_.command({"RPUSH", key, *v}));
            } else if (type == "set") {
                const auto v = inputBox(t_, "Add member", "Member");
                changed = v && check(c_.command({"SADD", key, *v}));
            } else if (type == "zset") {
                const auto m = inputBox(t_, "Add member", "Member");
                const auto s = m ? inputBox(t_, "Score", "Score of " + *m, "0") : std::nullopt;
                changed = s && check(c_.command({"ZADD", key, *s, *m}));
            }
        } else if (k.key == Key::Delete && n > 0 && type != "string" && type != "stream") {
            const std::string label = view_.rows[row][0].data;
            if (confirmBox(t_, "Remove", "Remove \"" + label + "\" from " + key + "?", true)) {
                RedisReply r;
                if (type == "hash") {
                    r = c_.command({"HDEL", key, label});
                } else if (type == "list") {
                    r = c_.command({"LREM", key, "1", view_.rows[row][1].data});
                } else {
                    r = c_.command({type == "set" ? "SREM" : "ZREM", key, label});
                }
                changed = check(r);
            }
        }
        if (changed) {
            const int keep = grid_.row;
            loadKeys();
            const auto it = std::find(keys_.begin(), keys_.end(), key);
            if (it == keys_.end()) {
                valueFocus_ = false;
            } else {
                sel_ = static_cast<int>(it - keys_.begin());
            }
            loadValue();
            grid_.row = std::min(keep, std::max(0, static_cast<int>(view_.rows.size()) - 1));
        }
    }

    void newKey() {
        const int type = popupMenu(t_, "New key", {"String", "Hash", "List", "Set", "Sorted set"});
        if (type < 0) {
            return;
        }
        const auto name = inputBox(t_, "New key", "Key name");
        if (!name || name->empty()) {
            return;
        }
        if (c_.command({"EXISTS", *name}).integer > 0) {
            messageBox(t_, "New key", "A key with that name already exists.", true);
            return;
        }
        RedisReply r;
        if (type == 0) {
            const auto v = editorBox(t_, "Value of " + *name, "");
            if (!v) {
                return;
            }
            r = c_.command({"SET", *name, *v});
        } else if (type == 1) {
            const auto f = inputBox(t_, "First field", "Field name");
            const auto v = f && !f->empty() ? editorBox(t_, "Value of " + *f, "") : std::nullopt;
            if (!v) {
                return;
            }
            r = c_.command({"HSET", *name, *f, *v});
        } else if (type == 2 || type == 3) {
            const auto v = editorBox(t_, type == 2 ? "First item" : "First member", "");
            if (!v) {
                return;
            }
            r = c_.command({type == 2 ? "RPUSH" : "SADD", *name, *v});
        } else {
            const auto m = inputBox(t_, "First member", "Member");
            const auto s = m ? inputBox(t_, "Score", "Score of " + *m, "0") : std::nullopt;
            if (!s) {
                return;
            }
            r = c_.command({"ZADD", *name, *s, *m});
        }
        if (check(r)) {
            pattern_ = "*";
            loadKeys();
            const auto it = std::find(keys_.begin(), keys_.end(), *name);
            sel_ = it == keys_.end() ? sel_ : static_cast<int>(it - keys_.begin());
            loadValue();
        }
    }

    void switchDatabase() {
        const auto n = inputBox(t_, "Database", "Database number (usually 0-15)", std::to_string(db_));
        if (!n || n->empty()) {
            return;
        }
        if (check(c_.command({"SELECT", *n}))) {
            db_ = std::atoi(n->c_str());
            sel_ = scroll_ = 0;
            loadKeys();
            loadValue();
        }
    }

    void console() {
        const auto line = inputBox(t_, "Redis command", "For example  HGETALL user:1   or   SET greeting \"hello world\"");
        if (!line || line->empty()) {
            return;
        }
        const std::vector<std::string> args = splitCommand(*line);
        if (args.empty()) {
            return;
        }
        const RedisReply r = c_.command(args);
        std::vector<std::string> lines;
        formatReply(r, 0, lines, 400);
        std::string text;
        for (size_t i = 0; i < lines.size() && i < 18; ++i) {
            text += lines[i] + "\n";
        }
        if (lines.size() > 18) {
            text += "… " + std::to_string(lines.size() - 18) + " more line(s)";
        }
        messageBox(t_, args[0], text, r.isError());
        loadKeys();
        loadValue();
    }
};

std::string defaultPort(const std::string& scheme) {
    return scheme == "redis" ? "6379" : "27017";
}

}  // namespace

void browseNoSql(Tui& t, const std::string& spec, std::string& saved) {
    saved.clear();
    NoSqlSpec s;
    if (spec.empty()) {
        const int which = popupMenu(t, "Connect to", {"Redis", "MongoDB"});
        if (which < 0) {
            return;
        }
        s.scheme = which == 0 ? "redis" : "mongo";
    } else if (!parseNoSqlSpec(spec, s)) {
        messageBox(t, "Cannot connect", "Unknown connection entry.", true);
        return;
    }
    const bool redis = s.scheme == "redis";
    const std::string title = redis ? "Redis" : "MongoDB";

    std::vector<ConnField> fields = {
        {"Server host", s.host.empty() ? "localhost" : s.host, false, "Name or address of the server"},
        {"Port", s.port.empty() ? defaultPort(s.scheme) : s.port, false, "Empty for the default"},
        {redis ? "Database number" : "Database", s.database, false,
         redis ? "Empty for 0" : "The database to open first; empty to choose from a list"},
        {"User name", s.user, false, redis ? "Empty for none (Redis 6 and later can use users)" : "Empty for a server without login"},
        {"Password", "", true, "Empty for none. Never saved"},
    };
    if (!redis) {
        fields.push_back({"Auth database", s.authDb.empty() ? "admin" : s.authDb, false, "Where the user is defined; usually admin"});
    }
    auto target = [&](const std::vector<ConnField>& f) {
        NativeTarget n;
        n.host = f[0].value;
        n.port = f[1].value;
        n.database = f[2].value;
        n.user = f[3].value;
        n.password = f[4].value;
        return n;
    };
    auto specOf = [&](const std::vector<ConnField>& f) {
        NoSqlSpec out;
        out.scheme = s.scheme;
        out.host = f[0].value;
        out.port = f[1].value;
        out.database = f[2].value;
        out.user = f[3].value;
        if (!redis) {
            out.authDb = f[5].value;
        }
        return out;
    };
    const ConnTest test = [&](const std::vector<ConnField>& f, std::string& message) {
        if (redis) {
            RedisClient client;
            if (!client.connect(target(f), message)) {
                return false;
            }
            message = "Connected to " + client.label();
            return true;
        }
#ifdef SQLMAN_MONGO
        return testMongo(target(f), f[5].value, message);
#else
        message = "MongoDB support is not built into this program.";
        return false;
#endif
    };

    // A saved MongoDB entry without a user needs nothing more: connect at once.
    bool direct = !spec.empty() && !redis && s.user.empty();
    while (direct || connectionForm(t, title, fields, test, spec.empty() ? 0 : 4)) {
        direct = false;
        const NativeTarget chosen = target(fields);
        NoSqlSpec toSave = specOf(fields);
        if (chosen.host.empty()) {
            messageBox(t, "Cannot connect", "Enter the server host.", true);
            continue;
        }
        if (redis) {
            RedisClient client;
            std::string err;
            if (!client.connect(chosen, err)) {
                messageBox(t, "Cannot connect", err, true);
                continue;
            }
            saved = formatNoSqlSpec(toSave);
            recent::addConnection(saved);
            RedisBrowser browser(t, client, chosen);
            browser.run();
            return;
        }
#ifdef SQLMAN_MONGO
        if (runMongoBrowser(t, toSave, const_cast<NativeTarget&>(chosen))) {
            saved = formatNoSqlSpec(toSave);
            return;
        }
#else
        messageBox(t, "MongoDB", "MongoDB support is not built into this program.", true);
        return;
#endif
    }
}
