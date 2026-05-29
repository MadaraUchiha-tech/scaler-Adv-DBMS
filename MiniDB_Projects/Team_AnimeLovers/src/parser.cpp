#include "parser.h"
#include <cctype>

namespace minidb {

const char *op_str(Op o) {
  switch (o) {
  case Op::EQ: return "="; case Op::NE: return "!=";
  case Op::LT: return "<"; case Op::LE: return "<=";
  case Op::GT: return ">"; case Op::GE: return ">=";
  }
  return "?";
}

namespace {
struct Tok { std::string text; bool is_str = false, is_num = false; };

std::string upper(std::string s) {
  for (char &c : s) c = toupper((unsigned char)c);
  return s;
}

// Split SQL into tokens (identifiers, numbers, 'strings', operators, punct).
std::vector<Tok> lex(const std::string &q) {
  std::vector<Tok> t;
  size_t i = 0, n = q.size();
  while (i < n) {
    char c = q[i];
    if (isspace((unsigned char)c)) { i++; continue; }
    if (c == '\'' || c == '"') {
      char quote = c; std::string s; i++;
      while (i < n && q[i] != quote) s += q[i++];
      i++;
      t.push_back({s, true, false});
    } else if (isdigit((unsigned char)c) ||
               (c == '-' && i + 1 < n && isdigit((unsigned char)q[i + 1]))) {
      std::string s; s += q[i++];
      while (i < n && isdigit((unsigned char)q[i])) s += q[i++];
      t.push_back({s, false, true});
    } else if (isalpha((unsigned char)c) || c == '_') {
      std::string s;
      while (i < n && (isalnum((unsigned char)q[i]) || q[i] == '_' || q[i] == '.'))
        s += q[i++];
      t.push_back({s, false, false});
    } else if ((c == '<' || c == '>' || c == '!' || c == '=') && i + 1 < n &&
               q[i + 1] == '=') {
      t.push_back({std::string() + c + '='}); i += 2;
    } else {
      t.push_back({std::string(1, c)}); i++;
    }
  }
  return t;
}

// Recursive-descent parser over the token list.
struct P {
  std::vector<Tok> t; size_t p = 0;
  Tok &cur() { return t[p]; }
  bool end() { return p >= t.size(); }
  bool kw(const std::string &k) { return !end() && upper(cur().text) == k; }
  bool eat_kw(const std::string &k) { if (kw(k)) { p++; return true; } return false; }
  void expect_kw(const std::string &k) { if (!eat_kw(k)) throw SqlError("expected " + k); }
  bool eat(const std::string &s) { if (!end() && cur().text == s) { p++; return true; } return false; }
  void expect(const std::string &s) { if (!eat(s)) throw SqlError("expected '" + s + "'"); }
  std::string ident() { if (end()) throw SqlError("expected name"); return t[p++].text; }

  Value literal() {
    if (end()) throw SqlError("expected value");
    Tok x = t[p++];
    if (x.is_num) return Value((long)std::stol(x.text));
    if (x.is_str) return Value(x.text);
    throw SqlError("expected literal, got '" + x.text + "'");
  }
  Op oper() {
    std::string s = t[p++].text;
    if (s == "=") return Op::EQ; if (s == "!=" || s == "<>") return Op::NE;
    if (s == "<") return Op::LT; if (s == "<=") return Op::LE;
    if (s == ">") return Op::GT; if (s == ">=") return Op::GE;
    throw SqlError("bad operator '" + s + "'");
  }
  std::vector<Cond> where() {
    std::vector<Cond> cs;
    if (!eat_kw("WHERE")) return cs;
    do { Cond c; c.col = ident(); c.op = oper(); c.val = literal(); cs.push_back(c); }
    while (eat_kw("AND"));
    return cs;
  }

  Stmt parse() {
    Stmt s;
    if (eat_kw("CREATE")) { expect_kw("TABLE"); s.kind = Kind::CREATE; return create(s); }
    if (eat_kw("INSERT")) { expect_kw("INTO"); s.kind = Kind::INSERT; return insert(s); }
    if (eat_kw("SELECT")) { s.kind = Kind::SELECT; return select(s); }
    if (eat_kw("DELETE")) { expect_kw("FROM"); s.kind = Kind::DELETE; s.table = ident(); s.where = where(); return s; }
    if (eat_kw("BEGIN")) { s.kind = Kind::BEGIN; return s; }
    if (eat_kw("COMMIT")) { s.kind = Kind::COMMIT; return s; }
    if (eat_kw("ABORT") || eat_kw("ROLLBACK")) { s.kind = Kind::ABORT; return s; }
    throw SqlError("unknown statement");
  }
  Stmt create(Stmt s) {
    s.table = ident(); expect("(");
    do {
      ColDef c; c.name = ident();
      std::string ty = upper(ident());
      c.type = (ty == "INT" || ty == "INTEGER") ? Type::INT : Type::TEXT;
      if (eat("(")) { literal(); expect(")"); } // ignore VARCHAR(n)
      if (eat_kw("PRIMARY")) { expect_kw("KEY"); c.pk = true; }
      s.cols.push_back(c);
    } while (eat(","));
    expect(")");
    return s;
  }
  Stmt insert(Stmt s) {
    s.table = ident(); expect_kw("VALUES"); expect("(");
    do { s.values.push_back(literal()); } while (eat(","));
    expect(")");
    return s;
  }
  Stmt select(Stmt s) {
    if (eat("*")) s.star = true;
    else do { s.select_cols.push_back(ident()); } while (eat(","));
    expect_kw("FROM");
    s.table = ident();
    if (eat_kw("JOIN")) {
      s.has_join = true; s.join_table = ident();
      expect_kw("ON"); s.join_left = ident(); expect("="); s.join_right = ident();
    }
    s.where = where();
    return s;
  }
};
} // namespace

Stmt parse_sql(const std::string &sql) {
  P p; p.t = lex(sql);
  if (p.t.empty()) throw SqlError("empty statement");
  return p.parse();
}

} // namespace minidb
