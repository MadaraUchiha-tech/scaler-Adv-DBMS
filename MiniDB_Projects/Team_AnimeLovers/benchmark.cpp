// MiniDB benchmarks:
//   1. B+Tree index vs. full sequential scan (point lookups).
//   2. Track B: MVCC vs. 2PL throughput under concurrency + a deadlock demo.
#include "engine.h"
#include "transaction.h"
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

using namespace minidb;
using Clock = std::chrono::steady_clock;
static double secs(Clock::time_point a) {
  return std::chrono::duration<double>(Clock::now() - a).count();
}

// ---- 1. storage: index vs sequential scan ----
static void bench_storage() {
  std::remove("b.db");
  DiskManager disk("b.db");
  BufferPool bp(256, &disk);
  Heap heap(&bp, Heap::create(&bp));
  BPlusTree idx;
  const int N = 20000;
  auto t0 = Clock::now();
  for (int i = 0; i < N; i++) {
    RID rid = heap.insert(std::to_string(i) + "\t" + std::to_string(i * 2));
    idx.insert(Value((long)i), rid);
  }
  printf("Storage: inserted %d rows in %.3fs (%.0f rows/s, %d pages)\n", N,
         secs(t0), N / secs(t0), disk.num_pages());

  std::mt19937 rng(1);
  std::uniform_int_distribution<int> pick(0, N - 1);
  const int Q = 2000;
  std::vector<int> qs(Q);
  for (int &q : qs) q = pick(rng);

  auto ti = Clock::now();
  long hit = 0;
  for (int q : qs) { RID r; std::string rec; if (idx.search(Value((long)q), r) && heap.get(r, rec)) hit++; }
  double idx_us = secs(ti) / Q * 1e6;

  int SQ = 200;
  auto ts = Clock::now();
  for (int i = 0; i < SQ; i++) {
    int q = qs[i]; std::string target = std::to_string(q) + "\t";
    heap.scan([&](RID, const std::string &rec) { (void)rec; });
    (void)target;
  }
  double seq_us = secs(ts) / SQ * 1e6;
  printf("Point lookup over %d rows:  index=%.2f us   seqscan=%.2f us   speedup=%.0fx\n",
         N, idx_us, seq_us, seq_us / idx_us);
  printf("Buffer pool: hits=%d misses=%d (%.0f%% hit rate)\n", bp.hits, bp.misses,
         100.0 * bp.hits / (bp.hits + bp.misses));
  printf("B+Tree height=%d entries=%d\n\n", idx.height(), idx.count());
}

// ---- 2. MVCC vs 2PL ----
static const int ACC = 500, THREADS = 8, TXNS = 60000;

static void bench_2pl(double read_ratio) {
  std::vector<long> bal(ACC, 1000);
  LockManager lm;
  std::atomic<long> done{0}, remaining{TXNS};
  auto t0 = Clock::now();
  auto work = [&](int seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> acc(0, ACC - 1);
    std::uniform_real_distribution<double> coin(0, 1);
    while (remaining.fetch_sub(1) > 0) {
      Txn t; t.id = seed * 1000000L + done.load();
      bool ro = coin(rng) < read_ratio;
      try {
        if (ro) {
          for (int i = 0; i < 4; i++) { int k = acc(rng); lm.lock(&t, "a" + std::to_string(k), false); volatile long v = bal[k]; (void)v; }
        } else {
          int a = acc(rng), b = acc(rng); if (a == b) b = (b + 1) % ACC;
          int lo = std::min(a, b), hi = std::max(a, b); // sorted -> no deadlock
          lm.lock(&t, "a" + std::to_string(lo), true);
          lm.lock(&t, "a" + std::to_string(hi), true);
          bal[a]--; bal[b]++;
        }
        lm.release_all(&t);
        done.fetch_add(1);
      } catch (Deadlock &) { lm.release_all(&t); } // abort under contention
    }
  };
  std::vector<std::thread> ts;
  for (int i = 0; i < THREADS; i++) ts.emplace_back(work, i + 1);
  for (auto &t : ts) t.join();
  printf("  2PL   read=%.0f%%: %8.0f txn/s\n", read_ratio * 100, done.load() / secs(t0));
}

static void bench_mvcc(double read_ratio) {
  MvccStore store;
  { auto t = store.begin(); for (int k = 0; k < ACC; k++) store.put(t, k, Value((long)1000)); store.commit(t); }
  std::atomic<long> done{0}, remaining{TXNS};
  auto t0 = Clock::now();
  auto work = [&](int seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> acc(0, ACC - 1);
    std::uniform_real_distribution<double> coin(0, 1);
    while (remaining.fetch_sub(1) > 0) {
      bool ro = coin(rng) < read_ratio;
    retry:
      auto t = store.begin();
      if (ro) { for (int i = 0; i < 4; i++) { Value v; store.get(t, acc(rng), v); } store.commit(t); done.fetch_add(1); }
      else {
        int a = acc(rng), b = acc(rng); if (a == b) b = (b + 1) % ACC;
        Value va, vb; store.get(t, a, va); store.get(t, b, vb);
        store.put(t, a, Value(va.i - 1)); store.put(t, b, Value(vb.i + 1));
        if (store.commit(t)) done.fetch_add(1); else goto retry;
      }
    }
  };
  std::vector<std::thread> ts;
  for (int i = 0; i < THREADS; i++) ts.emplace_back(work, i + 1);
  for (auto &t : ts) t.join();
  printf("  MVCC  read=%.0f%%: %8.0f txn/s\n", read_ratio * 100, done.load() / secs(t0));
}

// ---- deadlock demonstration ----
static void demo_deadlock() {
  LockManager lm;
  std::atomic<int> victims{0};
  auto t1 = std::thread([&] {
    Txn t; t.id = 1;
    try { lm.lock(&t, "X", true); std::this_thread::sleep_for(std::chrono::milliseconds(50));
          lm.lock(&t, "Y", true); } catch (Deadlock &) { victims++; } lm.release_all(&t);
  });
  auto t2 = std::thread([&] {
    Txn t; t.id = 2;
    try { lm.lock(&t, "Y", true); std::this_thread::sleep_for(std::chrono::milliseconds(50));
          lm.lock(&t, "X", true); } catch (Deadlock &) { victims++; } lm.release_all(&t);
  });
  t1.join(); t2.join();
  printf("Deadlock demo: 2 txns locked X/Y in opposite order -> %d victim aborted, %ld total detected\n",
         victims.load(), lm.deadlocks.load());
}

int main() {
  printf("=== Storage / Index benchmark ===\n");
  bench_storage();
  printf("=== Concurrency: MVCC vs 2PL (threads=%d, accounts=%d, txns=%d) ===\n",
         THREADS, ACC, TXNS);
  for (double rr : {0.50, 0.80, 0.95}) { bench_2pl(rr); bench_mvcc(rr); }
  printf("\n");
  demo_deadlock();
  return 0;
}
