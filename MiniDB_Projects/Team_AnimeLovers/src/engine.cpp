#include "engine.h"
#include <algorithm>
#include <climits>
#include <cstdio>
#include <sstream>
#include <unordered_set>

namespace minidb {

// ---- small helpers ----
static std::string bare(const std::string &c) {
  auto d = c.find('.'); return d == std::string::npos ? c : c.substr(d + 1);
}
static std::string qual(const std::string &c) {
  auto d = c.find('.'); return d == std::string::npos ? "" : c.substr(0, d);
}
static std::vector<std::string> split(const std::string &s, char d) {
  std::vector<std::string> out; std::string cur;
  for (char c : s) { if (c == d) { out.push_back(cur); cur.clear(); } else cur += c; }
  out.push_back(cur); return out;
}
static bool test_op(int c, Op op) {
  switch (op) {
  case Op::EQ: return c == 0; case Op::NE: return c != 0;
  case Op::LT: return c < 0;  case Op::LE: return c <= 0;
  case Op::GT: return c > 0;  case Op::GE: return c >= 0;
  }
  return false;
}

// ---- row encode/decode (tab-separated; also used in the WAL) ----
std::string Database::encode(const Schema &sc, const std::vector<Value> &vals) {
  std::string out;
  for (size_t i = 0; i < vals.size(); i++) { if (i) out += '\t'; out += vals[i].str(); }
  return out;
}
std::vector<Value> Database::decode(const Schema &sc, const std::string &rec) {
  std::vector<std::string> parts = split(rec, '\t');
  std::vector<Value> vals;
  for (size_t i = 0; i < sc.cols.size(); i++)
    vals.push_back(sc.cols[i].type == Type::INT ? Value((long)std::stol(parts[i]))
                                                : Value(parts[i]));
  return vals;
}

// ---- construction / shutdown ----
Database::Database(const std::string &path) : path_(path) {
  std::remove((path_ + ".db").c_str()); // heap is rebuilt from the WAL
  disk_ = std::make_unique<DiskManager>(path_ + ".db");
  pool_ = std::make_unique<BufferPool>(64, disk_.get());
  recover();
  wal_out_.open(path_ + ".wal", std::ios::app);
}
Database::~Database() {
  if (cur_) rollback(cur_.get());
  if (pool_) pool_->flush_all();
}

void Database::wal(const std::string &line) { wal_out_ << line << "\n"; wal_out_.flush(); }

std::vector<std::string> Database::table_names() const {
  std::vector<std::string> v; for (auto &kv : tables_) v.push_back(kv.first); return v;
}

// ---- recovery: replay committed commands from the WAL ----
void Database::recover() {
  std::ifstream in(path_ + ".wal");
  if (!in.is_open()) return;
  std::vector<std::string> lines; std::string l;
  while (std::getline(in, l)) if (!l.empty()) lines.push_back(l);

  std::unordered_set<long> committed, seen;
  for (auto &ln : lines) {
    auto f = split(ln, '\t');
    if (f[0] == "BEGIN") seen.insert(std::stol(f[1]));
    else if (f[0] == "COMMIT") committed.insert(std::stol(f[1]));
  }
  for (auto &ln : lines) {
    auto f = split(ln, '\t');
    if (f[0] == "CREATE") {
      Schema sc; sc.pk = std::stoi(f[3]);
      for (auto &c : split(f[2], ',')) {
        auto nt = split(c, ':');
        sc.cols.push_back({nt[0], nt[1] == "I" ? Type::INT : Type::TEXT, false});
      }
      Stmt s; s.table = f[1]; s.cols = sc.cols; s.cols[sc.pk].pk = true;
      do_create(s); rec_.tables++;
    } else if (f[0] == "INSERT" && committed.count(std::stol(f[1]))) {
      Table &t = tables_[f[2]];
      std::vector<Value> row;
      for (size_t i = 0; i < t.schema.cols.size(); i++)
        row.push_back(t.schema.cols[i].type == Type::INT
                          ? Value((long)std::stol(f[3 + i])) : Value(f[3 + i]));
      RID rid = t.heap->insert(encode(t.schema, row));
      t.index->insert(row[t.schema.pk], rid); t.rows++; rec_.redone++;
    } else if (f[0] == "DELETE" && committed.count(std::stol(f[1]))) {
      Table &t = tables_[f[2]];
      Value pk = t.schema.cols[t.schema.pk].type == Type::INT
                     ? Value((long)std::stol(f[3])) : Value(f[3]);
      RID rid;
      if (t.index->search(pk, rid)) { t.heap->erase(rid); t.index->erase(pk); t.rows--; }
    }
  }
  rec_.committed = (int)committed.size();
  for (long id : seen) if (!committed.count(id)) rec_.rolled_back++;
}

// ---- dispatch ----
Result Database::execute(const std::string &sql) {
  try {
    Stmt s = parse_sql(sql);
    switch (s.kind) {
    case Kind::CREATE: { Result r = do_create(s);
      if (r.ok) { // log DDL (auto-committed)
        std::string cd;
        for (size_t i = 0; i < s.cols.size(); i++) {
          if (i) cd += ",";
          cd += s.cols[i].name + ":" + (s.cols[i].type == Type::INT ? "I" : "T");
        }
        int pk = 0; for (size_t i = 0; i < s.cols.size(); i++) if (s.cols[i].pk) pk = (int)i;
        wal("CREATE\t" + s.table + "\t" + cd + "\t" + std::to_string(pk));
      }
      return r; }
    case Kind::INSERT: return do_insert(s);
    case Kind::SELECT: return do_select(s);
    case Kind::DELETE: return do_delete(s);
    default: return do_txn(s);
    }
  } catch (const std::exception &e) {
    if (cur_) { rollback(cur_.get()); wal("ABORT\t" + std::to_string(cur_->id));
      locks_.release_all(cur_.get()); cur_.reset(); }
    return {false, std::string("error: ") + e.what(), false, {}, {}, ""};
  }
}

Result Database::do_create(Stmt &s) {
  if (tables_.count(s.table)) return {false, "table exists: " + s.table, false, {}, {}, ""};
  Table t; t.name = s.table;
  for (size_t i = 0; i < s.cols.size(); i++) {
    t.schema.cols.push_back(s.cols[i]);
    if (s.cols[i].pk) t.schema.pk = (int)i;
  }
  t.heap = std::make_unique<Heap>(pool_.get(), Heap::create(pool_.get()));
  t.index = std::make_unique<BPlusTree>();
  tables_[s.table] = std::move(t);
  return {true, "table created: " + s.table, false, {}, {}, ""};
}

// Run body inside auto-commit (own txn) or the active explicit transaction.
Result Database::do_insert(Stmt &s) {
  auto it = tables_.find(s.table);
  if (it == tables_.end()) return {false, "no such table: " + s.table, false, {}, {}, ""};
  Table &t = it->second;
  if (s.values.size() != t.schema.cols.size())
    return {false, "wrong column count", false, {}, {}, ""};

  bool autoc = !cur_; Txn local{}; Txn *tx = cur_ ? cur_.get() : &local;
  if (autoc) { tx->id = next_txn_++; tx->read_ts = tx->id; wal("BEGIN\t" + std::to_string(tx->id)); }

  Value pk = s.values[t.schema.pk];
  locks_.lock(tx, t.name + ":" + pk.str(), true);
  RID dup;
  if (t.index->search(pk, dup)) {
    if (autoc) { wal("ABORT\t" + std::to_string(tx->id)); locks_.release_all(tx); }
    return {false, "duplicate primary key " + pk.str(), false, {}, {}, ""};
  }
  RID rid = t.heap->insert(encode(t.schema, s.values));
  t.index->insert(pk, rid); t.rows++;
  wal("INSERT\t" + std::to_string(tx->id) + "\t" + t.name + "\t" + encode(t.schema, s.values));
  tx->undo.push_back({Undo::INS, t.name, pk, {}});
  if (autoc) { wal("COMMIT\t" + std::to_string(tx->id)); locks_.release_all(tx); }
  return {true, "1 row inserted", false, {}, {}, ""};
}

Result Database::do_delete(Stmt &s) {
  auto it = tables_.find(s.table);
  if (it == tables_.end()) return {false, "no such table: " + s.table, false, {}, {}, ""};
  Table &t = it->second;
  bool autoc = !cur_; Txn local{}; Txn *tx = cur_ ? cur_.get() : &local;
  if (autoc) { tx->id = next_txn_++; tx->read_ts = tx->id; wal("BEGIN\t" + std::to_string(tx->id)); }

  std::vector<std::pair<RID, std::vector<Value>>> hits;
  t.heap->scan([&](RID rid, const std::string &rec) {
    std::vector<Value> row = decode(t.schema, rec);
    if (row_matches(t, row, s.where, "")) hits.push_back({rid, row});
  });
  for (auto &h : hits) {
    Value pk = h.second[t.schema.pk];
    locks_.lock(tx, t.name + ":" + pk.str(), true);
    t.heap->erase(h.first); t.index->erase(pk); t.rows--;
    wal("DELETE\t" + std::to_string(tx->id) + "\t" + t.name + "\t" + pk.str());
    tx->undo.push_back({Undo::DEL, t.name, pk, h.second});
  }
  if (autoc) { wal("COMMIT\t" + std::to_string(tx->id)); locks_.release_all(tx); }
  return {true, std::to_string(hits.size()) + " row(s) deleted", false, {}, {}, ""};
}

Result Database::do_txn(Stmt &s) {
  if (s.kind == Kind::BEGIN) {
    if (cur_) return {false, "transaction already active", false, {}, {}, ""};
    cur_ = std::make_unique<Txn>(); cur_->id = next_txn_++; cur_->read_ts = cur_->id;
    wal("BEGIN\t" + std::to_string(cur_->id));
    return {true, "BEGIN (txn " + std::to_string(cur_->id) + ")", false, {}, {}, ""};
  }
  if (!cur_) return {false, "no active transaction", false, {}, {}, ""};
  if (s.kind == Kind::COMMIT) {
    wal("COMMIT\t" + std::to_string(cur_->id)); locks_.release_all(cur_.get());
    cur_.reset(); return {true, "COMMIT", false, {}, {}, ""};
  }
  rollback(cur_.get()); wal("ABORT\t" + std::to_string(cur_->id));
  locks_.release_all(cur_.get()); cur_.reset();
  return {true, "ABORT (rolled back)", false, {}, {}, ""};
}

void Database::rollback(Txn *t) {
  for (auto it = t->undo.rbegin(); it != t->undo.rend(); ++it) {
    Table &tb = tables_[it->table];
    if (it->kind == Undo::INS) {
      RID rid; if (tb.index->search(it->key, rid)) { tb.heap->erase(rid); tb.index->erase(it->key); tb.rows--; }
    } else {
      RID rid = tb.heap->insert(encode(tb.schema, it->row));
      tb.index->insert(it->key, rid); tb.rows++;
    }
  }
  t->undo.clear();
}

// Does a row satisfy all WHERE conditions for this table?
bool Database::row_matches(const Table &t, const std::vector<Value> &row,
                           const std::vector<Cond> &conds, const std::string &qualify) {
  for (const Cond &c : conds) {
    if (!qual(c.col).empty() && qual(c.col) != t.name) continue; // other table
    int idx = t.schema.index_of(bare(c.col));
    if (idx < 0) continue;
    if (!test_op(row[idx].cmp(c.val), c.op)) return false;
  }
  return true;
}

// ---- SELECT (optimizer + executor) ----
Result Database::do_select(Stmt &s) {
  Result r; r.query = true;
  auto it = tables_.find(s.table);
  if (it == tables_.end()) return {false, "no such table: " + s.table, false, {}, {}, ""};
  Table &t = it->second;

  bool autoc = !cur_; Txn local{}; Txn *tx = cur_ ? cur_.get() : &local;
  if (autoc) { tx->id = next_txn_++; tx->read_ts = tx->id; }

  std::string pkname = t.schema.cols[t.schema.pk].name;

  // ---- choose access path for the base table (cost-based, simplified) ----
  std::vector<std::vector<Value>> base; // candidate rows from base table
  std::string method = "SeqScan";
  // equality on pk -> index point lookup
  const Cond *eq = nullptr; long lo = LONG_MIN, hi = LONG_MAX; bool hasrange = false;
  for (const Cond &c : s.where) {
    if ((!qual(c.col).empty() && qual(c.col) != t.name)) continue;
    if (bare(c.col) != pkname) continue;
    if (c.op == Op::EQ) eq = &c;
    else if (t.schema.cols[t.schema.pk].type == Type::INT) {
      if (c.op == Op::GT || c.op == Op::GE) { lo = c.val.i; hasrange = true; }
      if (c.op == Op::LT || c.op == Op::LE) { hi = c.val.i; hasrange = true; }
    }
  }
  auto fetch = [&](RID rid) { std::string rec; if (t.heap->get(rid, rec)) base.push_back(decode(t.schema, rec)); };
  if (eq) {
    method = "IndexScan(point)";
    RID rid; if (t.index->search(eq->val, rid)) fetch(rid);
  } else if (hasrange) {
    method = "IndexScan(range)";
    for (RID rid : t.index->range(Value(lo), Value(hi))) fetch(rid);
  } else {
    t.heap->scan([&](RID, const std::string &rec) { base.push_back(decode(t.schema, rec)); });
  }
  // filter + shared locks
  std::vector<std::vector<Value>> brows;
  for (auto &row : base) {
    if (!row_matches(t, row, s.where, "")) continue;
    locks_.lock(tx, t.name + ":" + row[t.schema.pk].str(), false);
    brows.push_back(row);
  }

  // ---- build full column list + rows (with join if present) ----
  std::vector<std::string> cols;
  std::vector<std::vector<Value>> out;
  if (!s.has_join) {
    for (auto &c : t.schema.cols) cols.push_back(c.name);
    out = brows;
    r.plan = "Plan: " + method + " on " + t.name + " (rows=" + std::to_string(t.rows) + ")";
  } else {
    Table &u = tables_.at(s.join_table);
    for (auto &c : t.schema.cols) cols.push_back(t.name + "." + c.name);
    for (auto &c : u.schema.cols) cols.push_back(u.name + "." + c.name);
    // join column on the inner (u) side
    std::string uleft = bare(s.join_left), uright = bare(s.join_right);
    std::string ujoin = (u.schema.index_of(uleft) >= 0) ? uleft : uright;
    std::string tjoin = (ujoin == uleft) ? uright : uleft;
    int tjoin_idx = t.schema.index_of(bare(tjoin));
    bool inner_pk = (u.schema.index_of(ujoin) == u.schema.pk);
    for (auto &lrow : brows) {
      Value key = lrow[tjoin_idx];
      auto emit = [&](std::vector<Value> rrow) {
        if (!row_matches(u, rrow, s.where, "")) return;
        std::vector<Value> combo = lrow;
        combo.insert(combo.end(), rrow.begin(), rrow.end());
        out.push_back(combo);
      };
      if (inner_pk) { // index nested-loop
        RID rid; std::string rec;
        if (u.index->search(key, rid) && u.heap->get(rid, rec)) emit(decode(u.schema, rec));
      } else {        // plain nested-loop scan of inner
        u.heap->scan([&](RID, const std::string &rec) {
          std::vector<Value> rrow = decode(u.schema, rec);
          if (rrow[u.schema.index_of(ujoin)].cmp(key) == 0) emit(rrow);
        });
      }
    }
    r.plan = "Plan: " + std::string(inner_pk ? "IndexNestedLoopJoin" : "NestedLoopJoin") +
             "\n  outer: " + method + " on " + t.name +
             "\n  inner: " + (inner_pk ? "IndexProbe(pk)" : "SeqScan") + " on " + u.name;
  }

  if (autoc) locks_.release_all(tx);

  // ---- projection ----
  if (s.star || s.select_cols.empty()) { r.cols = cols; r.rows = out; }
  else {
    std::vector<int> pick;
    for (auto &sc : s.select_cols) {
      int found = -1;
      for (size_t i = 0; i < cols.size(); i++)
        if (cols[i] == sc || bare(cols[i]) == bare(sc)) { found = (int)i; break; }
      if (found < 0) return {false, "unknown column: " + sc, false, {}, {}, ""};
      pick.push_back(found); r.cols.push_back(bare(sc));
    }
    for (auto &row : out) {
      std::vector<Value> pr; for (int i : pick) pr.push_back(row[i]); r.rows.push_back(pr);
    }
  }
  r.msg = std::to_string(r.rows.size()) + " row(s)";
  return r;
}

// ---- pretty-print a result as an ASCII table ----
std::string format(const Result &r) {
  if (r.cols.empty()) return "(no columns)\n";
  std::vector<size_t> w(r.cols.size());
  for (size_t i = 0; i < r.cols.size(); i++) w[i] = r.cols[i].size();
  for (auto &row : r.rows)
    for (size_t i = 0; i < row.size(); i++) w[i] = std::max(w[i], row[i].str().size());
  auto line = [&]() { std::string s = "+"; for (size_t i = 0; i < w.size(); i++) s += std::string(w[i] + 2, '-') + "+"; return s + "\n"; };
  std::ostringstream o; o << line() << "|";
  for (size_t i = 0; i < r.cols.size(); i++) o << " " << r.cols[i] << std::string(w[i] - r.cols[i].size(), ' ') << " |";
  o << "\n" << line();
  for (auto &row : r.rows) {
    o << "|";
    for (size_t i = 0; i < row.size(); i++) { std::string c = row[i].str(); o << " " << c << std::string(w[i] - c.size(), ' ') << " |"; }
    o << "\n";
  }
  o << line();
  return o.str();
}

} // namespace minidb
