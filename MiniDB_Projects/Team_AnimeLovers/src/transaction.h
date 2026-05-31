#pragma once
#include "value.h"
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Concurrency control: strict 2PL (core) and an MVCC store (Track B extension).
namespace minidb {

// Recorded so ABORT can undo a transaction's changes.
struct Undo {
  enum { INS, DEL } kind;
  std::string table;
  Value key;
  std::vector<Value> row; // for DEL undo (re-insert)
};

struct Txn {
  long id;
  long read_ts;                       // MVCC snapshot
  std::vector<std::string> locks;     // 2PL: keys locked
  std::vector<Undo> undo;             // for rollback
  bool active = true;
};

struct Deadlock : std::runtime_error {
  Deadlock() : std::runtime_error("deadlock: transaction aborted") {}
};

// Strict 2PL lock manager. Shared/exclusive locks on string keys ("table:pk").
// Deadlocks are handled by a wait timeout: a transaction that cannot make
// progress is aborted as the victim (caller rolls back and may retry).
class LockManager {
public:
  void lock(Txn *t, const std::string &key, bool exclusive); // throws Deadlock
  void release_all(Txn *t);
  std::atomic<long> deadlocks{0};

private:
  struct Entry { std::unordered_set<long> shared; long excl = -1; };
  std::mutex m_;
  std::condition_variable cv_;
  std::unordered_map<std::string, Entry> table_;
};

// ---- MVCC (Track B) ----
struct Version { long commit_ts; bool deleted; Value val; };

class MvccTxn {
public:
  MvccTxn(long id) : read_ts_(id) {}
  long read_ts() const { return read_ts_; }
private:
  friend class MvccStore;
  long read_ts_;
  std::map<long, std::pair<bool, Value>> writes_; // key -> (deleted,val)
};

// Each key holds a chain of committed versions. Readers use the snapshot fixed
// at start (no locks, no blocking); writers abort on write-write conflict.
class MvccStore {
public:
  MvccTxn begin() { return MvccTxn(clock_.fetch_add(1)); }
  bool get(MvccTxn &t, long key, Value &out);
  void put(MvccTxn &t, long key, const Value &v) { t.writes_[key] = {false, v}; }
  void erase(MvccTxn &t, long key) { t.writes_[key] = {true, Value()}; }
  bool commit(MvccTxn &t); // false if conflict
  long conflicts = 0;

private:
  std::atomic<long> clock_{1};
  std::mutex m_;
  std::unordered_map<long, std::vector<Version>> chains_;
};

} // namespace minidb
