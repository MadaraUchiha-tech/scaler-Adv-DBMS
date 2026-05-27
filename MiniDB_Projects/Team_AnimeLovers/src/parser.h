#pragma once
#include "value.h"
#include <stdexcept>
#include <string>
#include <vector>

// A tiny hand-written SQL parser for the subset MiniDB runs.
namespace minidb {

enum class Op { EQ, NE, LT, LE, GT, GE };
const char *op_str(Op o);

struct Cond { std::string col; Op op; Value val; }; // col OP literal

enum class Kind { CREATE, INSERT, SELECT, DELETE, BEGIN, COMMIT, ABORT };

struct ColDef { std::string name; Type type; bool pk = false; };

// One parsed statement (a flat struct keeps the MVP simple).
struct Stmt {
  Kind kind;
  std::string table;
  // CREATE
  std::vector<ColDef> cols;
  // INSERT
  std::vector<Value> values;
  // SELECT
  bool star = false;
  std::vector<std::string> select_cols;
  bool has_join = false;
  std::string join_table, join_left, join_right; // JOIN t ON left = right
  // SELECT / DELETE
  std::vector<Cond> where;
};

struct SqlError : std::runtime_error {
  SqlError(const std::string &m) : std::runtime_error(m) {}
};

Stmt parse_sql(const std::string &sql);

} // namespace minidb
