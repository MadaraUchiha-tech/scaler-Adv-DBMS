#include "transaction.h"
#include <chrono>

namespace minidb {

// ---- 2PL lock manager ----
void LockManager::lock(Txn *t, const std::string &key, bool exclusive) {
  std::unique_lock<std::mutex> lk(m_);
  Entry &e = table_[key];

  auto compatible = [&]() {
    if (exclusive) {
      // Need exclusive: no other shared holders and no other exclusive holder.
      if (e.excl != -1 && e.excl != t->id) return false;
      for (long s : e.shared) if (s != t->id) return false;
      return true;
    }
    // Need shared: nobody else holds exclusive.
    return e.excl == -1 || e.excl == t->id;
  };

  // Wait until compatible; give up (deadlock victim) after a short timeout.
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
  while (!compatible()) {
    if (cv_.wait_until(lk, deadline) == std::cv_status::timeout && !compatible()) {
      deadlocks++;
      throw Deadlock();
    }
  }

  if (exclusive) e.excl = t->id;
  else e.shared.insert(t->id);
  t->locks.push_back(key);
}

void LockManager::release_all(Txn *t) {
  {
    std::lock_guard<std::mutex> lk(m_);
    for (const std::string &key : t->locks) {
      Entry &e = table_[key];
      e.shared.erase(t->id);
      if (e.excl == t->id) e.excl = -1;
    }
    t->locks.clear();
  }
  cv_.notify_all();
}

// ---- MVCC ----
bool MvccStore::get(MvccTxn &t, long key, Value &out) {
  auto w = t.writes_.find(key); // read-your-own-writes
  if (w != t.writes_.end()) {
    if (w->second.first) return false;
    out = w->second.second; return true;
  }
  std::lock_guard<std::mutex> lk(m_);
  auto it = chains_.find(key);
  if (it == chains_.end()) return false;
  const Version *best = nullptr;
  for (const Version &v : it->second)        // ascending commit_ts
    if (v.commit_ts <= t.read_ts_) best = &v; else break;
  if (!best || best->deleted) return false;
  out = best->val; return true;
}

bool MvccStore::commit(MvccTxn &t) {
  std::lock_guard<std::mutex> lk(m_);
  // First-committer-wins: abort if any written key changed after our snapshot.
  for (auto &kv : t.writes_) {
    auto it = chains_.find(kv.first);
    if (it == chains_.end()) continue;
    for (const Version &v : it->second)
      if (v.commit_ts > t.read_ts_) { conflicts++; return false; }
  }
  long cts = clock_.fetch_add(1);
  for (auto &kv : t.writes_)
    chains_[kv.first].push_back({cts, kv.second.first, kv.second.second});
  return true;
}

} // namespace minidb
