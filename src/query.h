#pragma once

#include "db.h"

#include <string>
#include <vector>

// The model behind the visual query builder, kept free of any terminal code.

enum class Agg { None, Count, Sum, Avg, Min, Max };
enum class JoinType { Inner, Left, Cross };

struct QTable {
    std::string name;
    std::string alias;  // unique within the query
    std::vector<ColumnInfo> columns;
    // How this table attaches to an earlier one; unused for the first table.
    JoinType join = JoinType::Cross;
    int other = 0;
    std::string otherColumn;
    std::string column;
};

struct QField {
    int table = 0;
    std::string column;
    bool show = true;
    int sort = 0;  // 0 none, 1 ascending, 2 descending
    Agg agg = Agg::None;
};

struct QFilter {
    int table = 0;
    std::string column;
    Agg agg = Agg::None;  // anything but None makes this a HAVING condition
    std::string op = "=";
    std::string value;
    std::string value2;  // upper bound of BETWEEN
    bool orBefore = false;
};

struct Query {
    std::vector<QTable> tables;
    std::vector<QField> fields;
    std::vector<QFilter> filters;
    bool distinct = false;
    int limit = 100;

    int addTable(const std::string& name, const std::vector<ColumnInfo>& columns);
    void removeTable(int index);
    int findField(int table, const std::string& column) const;

    // With binds, values become ? placeholders. Without, they are written as
    // literals for display and for the SQL console.
    std::string sql(const Db& db, std::vector<Value>* binds, int limitCap = 0) const;
};

const std::vector<std::string>& filterOperators();
int operatorArity(const std::string& op);
const char* aggName(Agg a);

// One condition on an already quoted expression.
std::string condition(const std::string& expr, const std::string& op, const std::string& value,
                      const std::string& value2, bool numeric, std::vector<Value>* binds);
