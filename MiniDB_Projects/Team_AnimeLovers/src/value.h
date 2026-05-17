#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

// MiniDB supports two column types: INT and VARCHAR (text).
namespace minidb {

enum class Type { INT, TEXT };

// A single cell value (tagged union of int and string).
struct Value {
  Type type = Type::INT;
  long i = 0;
  std::string s;

  Value() {}
  Value(long v) : type(Type::INT), i(v) {}
  Value(const std::string &v) : type(Type::TEXT), s(v) {}

  // Compare two values of the same type: -1, 0, or 1.
  int cmp(const Value &o) const {
    if (type == Type::INT)
      return i < o.i ? -1 : (i > o.i ? 1 : 0);
    return s < o.s ? -1 : (s > o.s ? 1 : 0);
  }

  std::string str() const { return type == Type::INT ? std::to_string(i) : s; }
};

// Record id = which page, which slot on that page.
struct RID {
  int page = -1;
  int slot = -1;
  bool valid() const { return page >= 0 && slot >= 0; }
};

} // namespace minidb
