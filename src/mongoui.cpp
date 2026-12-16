#include "mongoui.h"

#include "mongo.h"
#include "recent.h"
#include "widgets.h"

#include <algorithm>

namespace {

using mongo::Value;

constexpr int kPage = 100;

// A short one-line form of a document for the list: top-level fields only, nested values folded.
std::string brief(const Value& v) {
    switch (v.type) {
    case Value::String:
        return "\"" + v.s + "\"";
    case Value::Int32:
    case Value::Int64:
        return std::to_string(v.i);
    case Value::ObjectId:
        return "ObjectId(" + mongo::toHex(v.s) + ")";
    case Value::Doc:
        return "{" + std::to_string(v.kids.size()) + (v.kids.size() == 1 ? " field}" : " fields}");
    case Value::Array:
        return "[" + std::to_string(v.kids.size()) + (v.kids.size() == 1 ? " item]" : " items]");
    case Value::Date: {
        const std::string json = mongo::toJson(v, false);  // {"$date":"…"}
        const size_t a = json.find(':');
        return a == std::string::npos ? json : json.substr(a + 1, json.size() - a - 2);
    }
    default:
        return mongo::toJson(v, false);
    }
}

std::string summary(const Value& doc) {
    std::string out = "{";
    for (size_t i = 0; i < doc.kids.size(); ++i) {
        out += (i ? ", " : "") + doc.kids[i].first + ": " + brief(doc.kids[i].second);
    }
    return out + "}";
}

class MongoBrowser {
public:
    MongoBrowser(Tui& t, mongo::Client& c, const std::string& db) : t_(t), c_(c), db_(db) {}

    void run() {
        if (db_.empty() && !chooseDatabase()) {
            return;
        }
        reloadAll();
        while (c_.connected()) {
            draw();
            const KeyEvent k = t_.readKey();
            if (k.key == Key::Resize) {
                continue;
            }
            if (k.key == Key::Esc || k.isCtrl('c')) {
                if (docFocus_) {
                    docFocus_ = false;
                    continue;
                }
                return;
            }
            if (k.key == Key::Tab || k.key == Key::BackTab) {
                docFocus_ = !docFocus_ && !colls_.empty();
            } else if (k.key == Key::F5) {
                reloadAll();
            } else if (k.is(':')) {
                console();
            } else if (k.is('d')) {
                if (chooseDatabase()) {
                    reloadAll();
                }
            } else if (k.is('/')) {
                setFilter();
            } else if (k.is('s')) {
                setSort();
            } else if (k.is('n')) {
                newCollection();
            } else if (docFocus_) {
                docKey(k);
            } else {
                collectionKey(k);
            }
        }
        if (!c_.connected()) {
            messageBox(t_, "Disconnected", "The connection to the server was lost.", true);
        }
    }

private:
    Tui& t_;
    mongo::Client& c_;
    std::string db_;
    std::vector<std::string> colls_;
    int sel_ = 0;
    int scroll_ = 0;
    std::vector<Value> docs_;
    int docSel_ = 0;
    int docScroll_ = 0;
    int64_t skip_ = 0;
    int64_t total_ = -1;
    std::string filter_ = "{}";
    std::string sort_;
    std::string lastCommand_ = "{ping: 1}";
    bool docFocus_ = false;

    // ---- talking to the server

    bool command(Value cmd, Value& reply) {
        std::string err;
        if (c_.run(db_, std::move(cmd), reply, err)) {
            return true;
        }
        if (c_.connected()) {
            messageBox(t_, "MongoDB said no", err, true);
        }
        return false;
    }

    static const Value* batch(const Value& reply) {
        const Value* cursor = reply.find("cursor");
        return cursor ? cursor->find("firstBatch") : nullptr;
    }

    // Shows a write result's errors; true when nothing went wrong.
    bool writeOk(const Value& reply) {
        const Value* errors = reply.find("writeErrors");
        if (errors && errors->type == Value::Array && !errors->kids.empty()) {
            const Value* msg = errors->kids[0].second.find("errmsg");
            messageBox(t_, "Not saved", msg && msg->type == Value::String ? msg->s : "The server refused the change.", true);
            return false;
        }
        return true;
    }

    bool parse(const std::string& text, Value& out, const std::string& what) {
        std::string err;
        if (mongo::fromJson(text, out, err)) {
            return true;
        }
        messageBox(t_, what, err, true);
        return false;
    }

    // ---- lists

    bool chooseDatabase() {
        Value cmd = Value::document();
        cmd.add("listDatabases", Value::int32(1));
        cmd.add("nameOnly", Value::boolean(true));
        Value reply;
        std::string err;
        std::vector<std::string> names;
        const std::string saved = db_;
        db_ = "admin";
        if (c_.run("admin", cmd, reply, err)) {
            const Value* list = reply.find("databases");
            if (list) {
                for (const auto& d : list->kids) {
                    const Value* n = d.second.find("name");
                    if (n && n->type == Value::String) {
                        names.push_back(n->s);
                    }
                }
            }
        }
        db_ = saved;
        std::sort(names.begin(), names.end());
        std::vector<std::string> items = names;
        items.push_back("Type a name…");
        const int pick = items.size() == 1 ? static_cast<int>(names.size())
                                           : popupMenu(t_, "Database", items,
                                                       static_cast<int>(std::find(names.begin(), names.end(), db_) - names.begin()));
        if (pick < 0) {
            return false;
        }
        if (pick < static_cast<int>(names.size())) {
            db_ = names[static_cast<size_t>(pick)];
        } else {
            const auto typed = inputBox(t_, "Database", "Database name", db_);
            if (!typed || typed->empty()) {
                return false;
            }
            db_ = *typed;
        }
        sel_ = 0;
        return true;
    }

    void reloadAll() {
        loadCollections();
        loadDocs();
    }

    void loadCollections() {
        colls_.clear();
        Value cmd = Value::document();
        cmd.add("listCollections", Value::int32(1));
        cmd.add("nameOnly", Value::boolean(true));
        Value reply;
        if (command(cmd, reply)) {
            const Value* b = batch(reply);
            if (b) {
                for (const auto& d : b->kids) {
                    const Value* n = d.second.find("name");
                    if (n && n->type == Value::String && n->s.rfind("system.", 0) != 0) {
                        colls_.push_back(n->s);
                    }
                }
            }
        }
        std::sort(colls_.begin(), colls_.end());
        sel_ = std::clamp(sel_, 0, std::max(0, static_cast<int>(colls_.size()) - 1));
    }

    void loadDocs() {
        docs_.clear();
        total_ = -1;
        if (colls_.empty()) {
            docSel_ = 0;
            return;
        }
        Value f;
        Value s;
        if (!parse(filter_, f, "Filter")) {
            filter_ = "{}";
            parse(filter_, f, "Filter");
        }
        if (!sort_.empty() && !parse(sort_, s, "Sort")) {
            sort_.clear();
        }
        Value find = Value::document();
        find.add("find", Value::text(colls_[static_cast<size_t>(sel_)]));
        find.add("filter", f);
        if (!sort_.empty()) {
            find.add("sort", s);
        }
        find.add("skip", Value::int64(skip_));
        find.add("limit", Value::int32(kPage));
        Value reply;
        if (command(find, reply)) {
            const Value* b = batch(reply);
            if (b) {
                for (const auto& d : b->kids) {
                    docs_.push_back(d.second);
                }
            }
        }
        Value count = Value::document();
        count.add("count", Value::text(colls_[static_cast<size_t>(sel_)]));
        count.add("query", f);
        std::string err;
        if (c_.run(db_, count, reply, err)) {
            const Value* n = reply.find("n");
            if (n && n->isNumber()) {
                total_ = static_cast<int64_t>(n->number());
            }
        }
        docSel_ = std::clamp(docSel_, 0, std::max(0, static_cast<int>(docs_.size()) - 1));
    }

    // ---- drawing

    void draw() {
        t_.begin();
        t_.titleBar("MongoDB", c_.label() + " · " + db_);
        const int h = t_.rows() - 2;
        const int leftW = std::clamp(t_.cols() / 4, 20, 36);
        const Rect left{1, 0, h, leftW};
        const Rect right{1, leftW, h, t_.cols() - leftW};

        t_.box(left, "Collections", docFocus_ ? theme::Border : theme::BorderFocus, theme::Base);
        const int inner = h - 2;
        scroll_ = std::clamp(scroll_, std::max(0, sel_ - inner + 1), sel_);
        if (colls_.empty()) {
            t_.text(left.y + 1, left.x + 2, "No collections", theme::Muted, leftW - 4);
            t_.text(left.y + 2, left.x + 2, "Press n to create one", theme::Muted, leftW - 4);
        }
        for (int i = 0; i < inner && scroll_ + i < static_cast<int>(colls_.size()); ++i) {
            const int idx = scroll_ + i;
            t_.field(left.y + 1 + i, left.x + 1, leftW - 2, (idx == sel_ ? "▸ " : "  ") + colls_[static_cast<size_t>(idx)],
                     idx == sel_ ? (docFocus_ ? theme::RowSel : theme::CellSel) : theme::Row);
        }

        std::string title = colls_.empty() ? "Documents" : colls_[static_cast<size_t>(sel_)];
        if (!docs_.empty()) {
            title += " · " + std::to_string(skip_ + 1) + "–" + std::to_string(skip_ + static_cast<int64_t>(docs_.size()));
            if (total_ >= 0) {
                title += " of " + std::to_string(total_);
            }
        }
        t_.box(right, title, docFocus_ ? theme::BorderFocus : theme::Border, theme::Base);
        std::string query = "filter " + filter_;
        if (!sort_.empty()) {
            query += "   sort " + sort_;
        }
        t_.text(right.y + 1, right.x + 2, query, theme::Accent, right.w - 4);

        const bool preview = right.h >= 18 && !docs_.empty();
        const int listH = preview ? (right.h - 4) * 55 / 100 : right.h - 3;
        docScroll_ = std::clamp(docScroll_, std::max(0, docSel_ - listH + 1), docSel_);
        if (docs_.empty() && !colls_.empty()) {
            t_.text(right.y + 3, right.x + 2, "No documents match.", theme::Muted, right.w - 4);
        }
        for (int i = 0; i < listH && docScroll_ + i < static_cast<int>(docs_.size()); ++i) {
            const int idx = docScroll_ + i;
            const std::string num = std::to_string(skip_ + idx + 1);
            const std::string line = std::string(num.size() < 5 ? 5 - num.size() : 0, ' ') + num + "  " +
                                     summary(docs_[static_cast<size_t>(idx)]);
            t_.field(right.y + 2 + i, right.x + 1, right.w - 2, line,
                     idx == docSel_ ? (docFocus_ ? theme::CellSel : theme::RowSel) : (idx % 2 ? theme::RowAlt : theme::Row));
        }
        if (preview) {
            const int top = right.y + 3 + listH;
            t_.text(top - 1, right.x + 2, "─ selected document ", theme::Muted, right.w - 4);
            const std::string text = mongo::toJson(docs_[static_cast<size_t>(docSel_)], true);
            int y = top;
            size_t start = 0;
            while (y < right.y + right.h - 1 && start <= text.size()) {
                size_t end = text.find('\n', start);
                if (end == std::string::npos) {
                    end = text.size();
                }
                t_.text(y++, right.x + 2, text.substr(start, end - start), theme::Base, right.w - 4);
                start = end + 1;
            }
        }
        t_.statusBar(docFocus_ ? "Enter:edit|i:insert|c:copy|Del:delete|/:filter|s:sort|PgUp PgDn:page|Tab:collections|Esc:back"
                               : "Enter:open|/:filter|s:sort|n:new collection|x:drop|d:database|::command|F5:reload|Esc:back");
        t_.flush();
    }

    // ---- keys

    void collectionKey(const KeyEvent& k) {
        const int n = static_cast<int>(colls_.size());
        const int before = sel_;
        if (k.key == Key::Up) {
            sel_ = std::max(0, sel_ - 1);
        } else if (k.key == Key::Down) {
            sel_ = std::min(n - 1, sel_ + 1);
        } else if (k.key == Key::Home) {
            sel_ = 0;
        } else if (k.key == Key::End) {
            sel_ = std::max(0, n - 1);
        } else if (k.key == Key::Enter && n > 0) {
            docFocus_ = true;
        } else if (k.is('x') && n > 0) {
            dropCollection();
        }
        if (sel_ != before) {
            skip_ = 0;
            docSel_ = 0;
            docScroll_ = 0;
            loadDocs();
        }
    }

    void docKey(const KeyEvent& k) {
        const int n = static_cast<int>(docs_.size());
        if (k.key == Key::Up) {
            if (docSel_ > 0) {
                --docSel_;
            } else {
                page(-1);
            }
        } else if (k.key == Key::Down) {
            if (docSel_ + 1 < n) {
                ++docSel_;
            } else {
                page(1);
            }
        } else if (k.key == Key::PageDown) {
            if (docSel_ + 1 < n) {
                docSel_ = std::min(n - 1, docSel_ + 12);
            } else {
                page(1);
            }
        } else if (k.key == Key::PageUp) {
            if (docSel_ > 0) {
                docSel_ = std::max(0, docSel_ - 12);
            } else {
                page(-1);
            }
        } else if (k.key == Key::Home) {
            docSel_ = 0;
        } else if (k.key == Key::End) {
            docSel_ = std::max(0, n - 1);
        } else if (k.key == Key::Enter && n > 0) {
            editDocument();
        } else if (k.is('i')) {
            insertDocument("{\n  \n}");
        } else if (k.is('c') && n > 0) {
            Value copy = docs_[static_cast<size_t>(docSel_)];
            copy.kids.erase(std::remove_if(copy.kids.begin(), copy.kids.end(),
                                           [](const std::pair<std::string, Value>& m) { return m.first == "_id"; }),
                            copy.kids.end());
            insertDocument(mongo::toJson(copy, true));
        } else if ((k.key == Key::Delete || k.is('x')) && n > 0) {
            deleteDocument();
        }
    }

    void page(int direction) {
        if (direction > 0) {
            if (static_cast<int>(docs_.size()) < kPage) {
                return;
            }
            skip_ += kPage;
            const int64_t keep = skip_;
            docSel_ = 0;
            docScroll_ = 0;
            loadDocs();
            if (docs_.empty()) {  // that was the last full page
                skip_ = keep - kPage;
                loadDocs();
                docSel_ = std::max(0, static_cast<int>(docs_.size()) - 1);
            }
        } else if (skip_ > 0) {
            skip_ = std::max<int64_t>(0, skip_ - kPage);
            loadDocs();
            docSel_ = std::max(0, static_cast<int>(docs_.size()) - 1);
        }
    }

    std::string collection() const { return colls_[static_cast<size_t>(sel_)]; }

    // Opens `initial` in the editor until it parses; empty optional when the user gives up.
    bool editJson(const std::string& title, const std::string& initial, Value& out) {
        std::string text = initial;
        while (true) {
            const auto edited = editorBox(t_, title, text);
            if (!edited) {
                return false;
            }
            text = *edited;
            std::string err;
            if (mongo::fromJson(text, out, err)) {
                if (out.type != Value::Doc) {
                    messageBox(t_, "Not a document", "A document must be a JSON object: { … }", true);
                    continue;
                }
                return true;
            }
            messageBox(t_, "Not valid JSON", err, true);
        }
    }

    void editDocument() {
        const Value& old = docs_[static_cast<size_t>(docSel_)];
        const Value* id = old.find("_id");
        if (!id) {
            messageBox(t_, "Cannot edit", "This document has no _id.", true);
            return;
        }
        const std::string before = mongo::toJson(old, true);
        Value edited;
        if (!editJson("Document · Ctrl+S saves", before, edited)) {
            return;
        }
        if (mongo::toJson(edited, true) == before) {
            return;
        }
        Value query = Value::document();
        query.add("_id", *id);
        Value update = Value::document();
        update.add("q", query);
        update.add("u", edited);
        update.add("upsert", Value::boolean(false));
        Value updates = Value::array();
        updates.add("", update);
        Value cmd = Value::document();
        cmd.add("update", Value::text(collection()));
        cmd.add("updates", updates);
        Value reply;
        if (command(cmd, reply) && writeOk(reply)) {
            loadDocs();
        }
    }

    void insertDocument(const std::string& initial) {
        Value doc;
        if (!editJson("New document · Ctrl+S saves", initial, doc)) {
            return;
        }
        Value docsArray = Value::array();
        docsArray.add("", doc);
        Value cmd = Value::document();
        cmd.add("insert", Value::text(collection()));
        cmd.add("documents", docsArray);
        Value reply;
        if (command(cmd, reply) && writeOk(reply)) {
            loadCollections();
            loadDocs();
        }
    }

    void deleteDocument() {
        const Value* id = docs_[static_cast<size_t>(docSel_)].find("_id");
        if (!id) {
            return;
        }
        if (!confirmBox(t_, "Delete document", "Delete the document with _id " + mongo::toJson(*id, false) + "?", true)) {
            return;
        }
        Value query = Value::document();
        query.add("_id", *id);
        Value del = Value::document();
        del.add("q", query);
        del.add("limit", Value::int32(1));
        Value deletes = Value::array();
        deletes.add("", del);
        Value cmd = Value::document();
        cmd.add("delete", Value::text(collection()));
        cmd.add("deletes", deletes);
        Value reply;
        if (command(cmd, reply) && writeOk(reply)) {
            loadDocs();
        }
    }

    void setFilter() {
        const auto text = inputBox(t_, "Filter", "Query as JSON, e.g. {age: {$gt: 30}}  (empty for all)",
                                   filter_ == "{}" ? std::string() : filter_);
        if (!text) {
            return;
        }
        const std::string next = text->empty() ? "{}" : *text;
        Value check;
        if (!parse(next, check, "Filter")) {
            return;
        }
        filter_ = next;
        skip_ = 0;
        docSel_ = 0;
        docScroll_ = 0;
        loadDocs();
    }

    void setSort() {
        const auto text = inputBox(t_, "Sort", "Sort as JSON, e.g. {name: 1, age: -1}  (empty for natural order)", sort_);
        if (!text) {
            return;
        }
        Value check;
        if (!text->empty() && !parse(*text, check, "Sort")) {
            return;
        }
        sort_ = *text;
        skip_ = 0;
        docSel_ = 0;
        loadDocs();
    }

    void newCollection() {
        const auto name = inputBox(t_, "New collection", "Name");
        if (!name || name->empty()) {
            return;
        }
        Value cmd = Value::document();
        cmd.add("create", Value::text(*name));
        Value reply;
        if (command(cmd, reply)) {
            loadCollections();
            const auto it = std::find(colls_.begin(), colls_.end(), *name);
            if (it != colls_.end()) {
                sel_ = static_cast<int>(it - colls_.begin());
            }
            skip_ = 0;
            loadDocs();
        }
    }

    void dropCollection() {
        const std::string name = collection();
        if (!confirmBox(t_, "Drop collection", "Drop " + name + " and every document in it? This cannot be undone.", true)) {
            return;
        }
        Value cmd = Value::document();
        cmd.add("drop", Value::text(name));
        Value reply;
        if (command(cmd, reply)) {
            skip_ = 0;
            reloadAll();
        }
    }

    void console() {
        const auto text = inputBox(t_, "Run command in " + db_, "Command as JSON, e.g. {listIndexes: \"users\"}", lastCommand_);
        if (!text || text->empty()) {
            return;
        }
        lastCommand_ = *text;
        Value cmd;
        if (!parse(*text, cmd, "Command") || cmd.type != Value::Doc || cmd.kids.empty()) {
            return;
        }
        Value reply;
        std::string err;
        if (c_.run(db_, cmd, reply, err)) {
            editorBox(t_, "Result · Esc closes", mongo::toJson(reply, true));
        } else if (c_.connected()) {
            messageBox(t_, cmd.kids[0].first, err, true);
        }
        reloadAll();
    }
};

}  // namespace

bool testMongo(const NativeTarget& target, const std::string& authDb, std::string& message) {
    mongo::Client client;
    if (!client.connect(target, authDb, message)) {
        return false;
    }
    message = "Connected to " + client.label();
    return true;
}

bool runMongoBrowser(Tui& t, NoSqlSpec& spec, NativeTarget& target) {
    mongo::Client client;
    std::string err;
    if (!client.connect(target, spec.authDb, err)) {
        messageBox(t, "Cannot connect", err, true);
        return false;
    }
    recent::addConnection(formatNoSqlSpec(spec));
    MongoBrowser browser(t, client, target.database);
    browser.run();
    return true;
}
