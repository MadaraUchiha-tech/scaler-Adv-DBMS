#pragma once
#include "bplustree.h"
#include "parser.h"
#include "storage.h"
#include "transaction.h"
#include <fstream>
#include <map>
#include <memory>
#include <string>

// The Database ties storage, indexing, the query pipeline, 2PL transactions and
// WAL recovery together behind a single execute() call.
namespace minidb {

struct Schema {
  std::vector<ColDef> cols;
  int pk = 0;
  int index_of(const std::string &name) const {
    for (size_t i = 0; i < cols.size(); i++) if (cols[i].name == name) return (int)i;
    return -1;
  }
};

struct Table {
  std::string name;
  Schema schema;
  std::unique_ptr<Heap> heap;
  std::unique_ptr<BPlusTree> index;
  int rows = 0;
};

// Result of one statement: a message, or (for SELECT) columns + rows + plan.
struct Result {
  bool ok = true;
  std::string msg;
  bool query = false;
  std::vector<std::string> cols;
  std::vector<std::vector<Value>> rows;
  std::string plan; // EXPLAIN text
};

struct RecoveryInfo { int tables = 0, committed = 0, rolled_back = 0, redone = 0; };

class Database {
public:
  explicit Database(const std::string &path);
  ~Database();
  Result execute(const std::string &sql);
  RecoveryInfo recovery() const { return rec_; }
  std::vector<std::string> table_names() const;

private:
  Result do_create(Stmt &s);
  Result do_insert(Stmt &s);
  Result do_select(Stmt &s);
  Result do_delete(Stmt &s);
  Result do_txn(Stmt &s);

  // helpers
  std::string encode(const Schema &sc, const std::vector<Value> &vals);
  std::vector<Value> decode(const Schema &sc, const std::string &rec);
  bool row_matches(const Table &t, const std::vector<Value> &row,
                   const std::vector<Cond> &conds, const std::string &qualify);
  void rollback(Txn *t);
  void recover();
  void wal(const std::string &line);

  std::string path_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPool> pool_;
  std::map<std::string, Table> tables_;
  LockManager locks_;
  std::ofstream wal_out_;
  std::unique_ptr<Txn> cur_; // active explicit transaction, else null
  long next_txn_ = 1;
  RecoveryInfo rec_;
};

std::string format(const Result &r);

} // namespace minidb
