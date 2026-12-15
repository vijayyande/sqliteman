#include "query.h"

#include <algorithm>

namespace {

std::string placeholder(const Value& v, std::vector<Value>* binds) {
    if (!binds) {
        return v.literal();
    }
    binds->push_back(v);
    return "?";
}

// '!' is the escape character because backslash means different things to different databases.
std::string likeEscape(const std::string& s, bool& escaped) {
    std::string out;
    for (const char c : s) {
        if (c == '%' || c == '_' || c == '!') {
            out += '!';
            escaped = true;
        }
        out += c;
    }
    return out;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) {
        return {};
    }
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

}  // namespace

const std::vector<std::string>& filterOperators() {
    static const std::vector<std::string> ops = {
        "=",       "!=",   "<",        ">",       "<=",      ">=",      "contains",    "starts with",
        "ends with", "LIKE", "NOT LIKE", "IN", "BETWEEN", "IS NULL", "IS NOT NULL"};
    return ops;
}

int operatorArity(const std::string& op) {
    if (op == "IS NULL" || op == "IS NOT NULL") {
        return 0;
    }
    return op == "BETWEEN" ? 2 : 1;
}

const char* aggName(Agg a) {
    switch (a) {
    case Agg::Count: return "COUNT";
    case Agg::Sum: return "SUM";
    case Agg::Avg: return "AVG";
    case Agg::Min: return "MIN";
    case Agg::Max: return "MAX";
    case Agg::None: break;
    }
    return "";
}

std::string condition(const std::string& expr, const std::string& op, const std::string& value,
                      const std::string& value2, bool numeric, std::vector<Value>* binds) {
    // Numeric columns and aggregates need numbers, or '10' would compare as text.
    auto typed = [&](const std::string& s) { return numeric ? Value::guess(trim(s)) : Value::text(s); };
    if (operatorArity(op) == 0) {
        return expr + " " + op;
    }
    if (op == "contains" || op == "starts with" || op == "ends with") {
        const std::string head = op == "starts with" ? "" : "%";
        const std::string tail = op == "ends with" ? "" : "%";
        bool escaped = false;
        const std::string pattern = head + likeEscape(value, escaped) + tail;
        // Some databases reject ESCAPE, so it is only written when needed.
        return expr + " LIKE " + placeholder(Value::text(pattern), binds) + (escaped ? " ESCAPE '!'" : "");
    }
    if (op == "LIKE" || op == "NOT LIKE") {
        return expr + " " + op + " " + placeholder(Value::text(value), binds);
    }
    if (op == "IN") {
        std::string list;
        size_t start = 0;
        while (true) {
            const size_t comma = value.find(',', start);
            const std::string item =
                trim(value.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            const std::string p = placeholder(typed(item), binds);
            list += (list.empty() ? "" : ", ") + p;
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        return expr + " IN (" + list + ")";
    }
    // Placeholders are appended in the order they appear in the SQL.
    const std::string first = placeholder(typed(value), binds);
    if (op == "BETWEEN") {
        const std::string second = placeholder(typed(value2), binds);
        return expr + " BETWEEN " + first + " AND " + second;
    }
    return expr + " " + op + " " + first;
}

int Query::addTable(const std::string& name, const std::vector<ColumnInfo>& columns) {
    QTable t;
    t.name = name;
    t.columns = columns;
    t.alias = name;
    auto taken = [&](const std::string& a) {
        return std::any_of(tables.begin(), tables.end(), [&](const QTable& o) { return o.alias == a; });
    };
    for (int i = 2; taken(t.alias); ++i) {
        t.alias = name + "_" + std::to_string(i);
    }
    tables.push_back(std::move(t));
    return static_cast<int>(tables.size()) - 1;
}

void Query::removeTable(int index) {
    if (index < 0 || index >= static_cast<int>(tables.size())) {
        return;
    }
    tables.erase(tables.begin() + index);
    for (auto& t : tables) {
        if (t.other == index) {
            t.join = JoinType::Cross;
            t.other = 0;
        } else if (t.other > index) {
            --t.other;
        }
    }
    if (!tables.empty()) {
        tables[0].join = JoinType::Cross;
        tables[0].other = 0;
    }
    auto drop = [index](auto& list) {
        list.erase(std::remove_if(list.begin(), list.end(), [index](const auto& x) { return x.table == index; }),
                   list.end());
        for (auto& x : list) {
            if (x.table > index) {
                --x.table;
            }
        }
    };
    drop(fields);
    drop(filters);
}

int Query::findField(int table, const std::string& column) const {
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].table == table && fields[i].column == column) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string Query::sql(const Db& db, std::vector<Value>* binds, int limitCap) const {
    if (tables.empty()) {
        return {};
    }
    auto ref = [&](int table, const std::string& column) {
        return db.quote(tables[static_cast<size_t>(table)].alias) + "." + db.quote(column);
    };
    auto expr = [&](int table, const std::string& column, Agg agg) {
        return agg == Agg::None ? ref(table, column) : std::string(aggName(agg)) + "(" + ref(table, column) + ")";
    };

    bool grouped = false;
    std::string select;
    for (const auto& f : fields) {
        if (!f.show) {
            continue;
        }
        std::string item = expr(f.table, f.column, f.agg);
        if (f.agg != Agg::None) {
            grouped = true;
            item += " AS " + db.quote(std::string(aggName(f.agg)) + "_" + f.column);
        }
        select += (select.empty() ? "" : ",\n       ") + item;
    }

    int lim = limit;
    if (limitCap > 0) {
        lim = lim > 0 ? std::min(lim, limitCap) : limitCap;
    }
    std::string out = distinct ? "SELECT DISTINCT " : "SELECT ";
    if (lim > 0 && db.limitStyle() == LimitStyle::Top) {
        out += "TOP " + std::to_string(lim) + " ";
    }
    out += select.empty() ? "*" : select;

    for (size_t i = 0; i < tables.size(); ++i) {
        const QTable& t = tables[i];
        std::string source = db.table(t.name);
        if (t.alias != t.name) {
            source += " AS " + db.quote(t.alias);
        }
        if (i == 0) {
            out += "\nFROM " + source;
        } else if (t.join == JoinType::Cross) {
            out += "\nCROSS JOIN " + source;
        } else {
            out += std::string("\n") + (t.join == JoinType::Left ? "LEFT JOIN " : "JOIN ") + source + " ON " +
                   ref(t.other, t.otherColumn) + " = " + ref(static_cast<int>(i), t.column);
        }
    }

    // AND binds tighter than OR, so each OR starts a new parenthesised group.
    auto clause = [&](bool having) {
        std::vector<std::vector<std::string>> groups;
        for (const auto& f : filters) {
            if ((f.agg != Agg::None) != having) {
                continue;
            }
            bool numeric = f.agg != Agg::None && f.agg != Agg::Min && f.agg != Agg::Max;
            if (!numeric) {
                for (const auto& c : tables[static_cast<size_t>(f.table)].columns) {
                    if (c.name == f.column) {
                        numeric = c.numeric();
                    }
                }
            }
            if (groups.empty() || f.orBefore) {
                groups.emplace_back();
            }
            groups.back().push_back(
                condition(expr(f.table, f.column, f.agg), f.op, f.value, f.value2, numeric, binds));
        }
        std::string text;
        for (const auto& g : groups) {
            std::string part;
            for (const auto& c : g) {
                part += (part.empty() ? "" : " AND ") + c;
            }
            if (groups.size() > 1 && g.size() > 1) {
                part = "(" + part + ")";
            }
            text += (text.empty() ? "" : " OR ") + part;
        }
        return text;
    };

    const std::string where = clause(false);
    if (!where.empty()) {
        out += "\nWHERE " + where;
    }
    const std::string having = clause(true);
    if (grouped || !having.empty()) {
        std::string by;
        for (const auto& f : fields) {
            if (f.show && f.agg == Agg::None) {
                by += (by.empty() ? "" : ", ") + ref(f.table, f.column);
            }
        }
        if (!by.empty()) {
            out += "\nGROUP BY " + by;
        }
    }
    if (!having.empty()) {
        out += "\nHAVING " + having;
    }
    std::string order;
    for (const auto& f : fields) {
        if (f.sort != 0) {
            order += (order.empty() ? "" : ", ") + expr(f.table, f.column, f.agg) + (f.sort == 2 ? " DESC" : " ASC");
        }
    }
    if (!order.empty()) {
        out += "\nORDER BY " + order;
    }
    if (lim > 0 && db.limitStyle() == LimitStyle::LimitOffset) {
        out += "\nLIMIT " + std::to_string(lim);
    } else if (lim > 0 && db.limitStyle() == LimitStyle::FetchFirst) {
        out += "\nFETCH FIRST " + std::to_string(lim) + " ROWS ONLY";
    }
    return out;
}
