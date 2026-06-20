# MiniDB — Team AnimeLovers

A relational database engine built from scratch in C++17 for the Advanced DBMS
capstone.  Every component — storage, indexing, SQL parsing, query execution,
optimisation, transactions, and crash recovery — was implemented by the team
without copying or adapting any existing database source code.

**Extension track chosen: Track B — Concurrency (MVCC)**

---

## Team

| Name          | Roll Number  | Scaler Email                              | GitHub            |
|---------------|--------------|-------------------------------------------|-------------------|
| Navjeet Singh | 24BCS10281   | navjeet.24bcs10281@sst.scaler.com         | MadaraUchiha-tech |
| Aadi          | 24BCS10167   | aadi.24bcs10167@sst.scaler.com            | ARRY7686          |
| Kavya Dhyani  | _to confirm_ | kavyadhyani10@gmail.com                   | KavyaDhyani       |
| Yash          | _to confirm_ | yashisyash13112004@gmail.com              | heavycoderyash    |

> Fill the two roll numbers / Scaler emails marked _to confirm_ before submitting.

---

## 1. Project Overview

### Problem Statement

Relational databases hide a remarkable amount of machinery behind a simple SQL
interface.  The goal of this capstone was to build that machinery from scratch:
to start with raw disk pages and end with a system that can execute SQL queries,
enforce ACID transactions, survive crashes, and demonstrate that MVCC
dramatically outperforms two-phase locking on read-heavy workloads.

### Goals

- Implement all five required core components: storage engine, B+ Tree index,
  SQL query execution, cost-based optimizer, transaction management with 2PL,
  and WAL-based crash recovery.
- Demonstrate each component working end-to-end through a live demo and tests.
- For Track B: implement MVCC on top of 2PL and benchmark the two side by side.

### Chosen Extension Track

**Track B — Concurrency (MVCC).**  We replace 2PL with Multi-Version
Concurrency Control for the benchmarked execution path, demonstrating higher
read throughput and eliminated read/write blocking.

---

## 2. System Architecture

```
SQL string
    │
    ▼
 Parser          (src/parser.cpp)
    │   Stmt
    ▼
 Optimizer       (src/engine.cpp)   ← row_count stats
    │   Plan (SeqScan | IndexScan)
    ▼
 Executor        (src/engine.cpp)
    │
    ├── LockManager (2PL)           (src/transaction.cpp)
    │
    ├── B+ Tree index               (src/bplustree.cpp)
    │
    └── Heap (slotted pages)        (src/storage.cpp)
             │
         BufferPool (LRU)           (src/storage.cpp)
             │
         DiskManager                (src/storage.cpp)
             │
         .db file  +  .wal file
```

### Major Modules

| File | Responsibility |
|------|----------------|
| `src/value.h`        | `Value` (INT/VARCHAR) and `RID` types |
| `src/storage.*`      | DiskManager, LRU BufferPool, slotted-page Heap |
| `src/bplustree.*`    | B+ Tree primary-key index |
| `src/parser.*`       | SQL → `Stmt` AST |
| `src/transaction.*`  | Strict 2PL LockManager + MVCC store (Track B) |
| `src/engine.*`       | Catalog, optimizer, executor, WAL recovery, `Database` API |
| `src/main.cpp`       | Interactive REPL and script runner |

### Data Flow for a SELECT

1. `Database::execute("SELECT …")` → `parse()` → `Stmt`
2. `optimize(table, where)` → `Plan` (chooses index scan or seq scan)
3. `exec_scan(table, plan, where)` → vector of matching rows + RIDs
4. `project(row, schema, cols, star)` → output columns
5. `print_result(result)` → formatted table to stdout

---

## 3. Storage Layer

### Page Format

Pages are fixed at **4 096 bytes** (matching most OS VM page sizes).

**Slotted-page internal layout:**

```
Offset 0–3   : int32  — slot count
Offset 4–7   : int32  — free-space pointer (top of unused area)
Offset 8+    : slot directory — each entry is 8 bytes:
                 (int32 offset_of_record, int32 length_of_record)
               length == -1  →  tombstone (row deleted)
End of page  : records packed from PAGE_SIZE downward
```

The slot directory grows from the front; records grow from the back.  A page
is full when they would overlap.  This design allows variable-length records
without moving data on delete.

### Heap Files

Each table owns a `Heap` instance that maintains a list of page IDs.  On
`insert`, the heap finds (or allocates) a page with enough free space.  On
`remove`, the slot is tombstoned.  On `scan`, all live slots across all pages
are returned.  The `Heap` never moves records — all RIDs remain stable.

### Buffer Pool

The `BufferPool` holds 64 frames in memory (configurable).  It implements
**LRU** eviction: a doubly-linked list tracks access order (front = MRU);
each frame's position is stored in a hash map so moves are O(1).

- `fetch(page_id)` → pins the frame, increments its reference count.
- `unpin(page_id, dirty)` → decrements pin count; marks dirty if modified.
- Eviction writes back dirty frames before loading a new page.
- The `DiskManager` is the only code that calls `read` / `write` on the file.

**Why pin/unpin?**  A pinned frame is never evicted.  Callers hold the pin
while they have a pointer into the page; they release it when done.  This
prevents a page from disappearing while a caller is mid-computation.

---

## 4. Indexing

### B+ Tree Design

We use an in-memory B+ Tree (order 32, i.e. up to 32 keys per leaf) as the
primary-key index for each table.  The tree is rebuilt from the WAL on restart.

**Node structure:**

```
Internal node: keys[0..k-1]   children[0..k]
               For key x: subtree with keys < x is children[i];
                          subtree with keys >= x is children[i+1]

Leaf node:     keys[0..k-1]   rids[0..k-1]   next → next leaf
               Each key maps to the RID of the row on disk.
```

Leaf nodes are linked in sorted key order.  This lets range scans walk the
leaf level without touching internal nodes at all.

### Insert and Node Splitting

`insert_rec` is a recursive function that descends to the correct leaf.  If
the leaf overflows (more than `order` keys), it is split: the left half keeps
the first `order/2` keys; the right half gets the rest.  The first key of the
right leaf is pushed to the parent.  If the parent overflows, it is split too,
and so on up to the root.  When the root splits, a new root is created.

### Search Path

1. Start at root.
2. At each internal node, use `upper_bound` to find the child pointer.
3. Repeat until a leaf is reached.
4. Binary-search the leaf for the key.

Worst-case height = ⌈log₃₂(N)⌉.  For 10 000 rows this is 3; for 1 000 000
rows this is 4.  Each level is one memory access (no disk I/O since the tree
is in RAM).

### Delete

Deletes are lazy: the key is removed from the leaf without rebalancing.
Nodes can become under-full over time (documented in Limitations).

---

## 5. Query Execution

### Parser

`parse()` in `parser.cpp` is a hand-written recursive-descent parser.  It
first tokenizes the input (words, integer literals, single-quoted strings,
punctuation) then dispatches to per-statement parsers.

Supported statements:

| Statement | Notes |
|-----------|-------|
| `CREATE TABLE t (col TYPE [PRIMARY KEY], …)` | Up to any number of columns |
| `INSERT INTO t VALUES (v, …)` | |
| `SELECT * \| col,… FROM t [JOIN t2 ON l = r] [WHERE cond [AND …]]` | |
| `DELETE FROM t [WHERE cond [AND …]]` | |
| `BEGIN` / `COMMIT` / `ABORT` | |
| `EXPLAIN SELECT …` | prints chosen plan |

The output is a flat `Stmt` struct — no polymorphic AST needed at this scope.

### Query Plan Generation

`optimize(table, where)` inspects the WHERE conditions and the table's row
count to choose one of three scan types:

- `INDEX_POINT` — one condition is `pk = constant`
- `INDEX_RANGE` — one or more conditions narrow the PK range
- `SEQ`         — fallback for all other predicates

### Operator Execution

`exec_scan` executes the chosen plan:

- **Index point**: `BPlusTree::search(key)` → one RID → one heap fetch.
- **Index range**: `BPlusTree::range(lo, hi)` → list of RIDs → heap fetches.
- **Seq scan**: `Heap::scan()` → all live rows → filter applied in memory.

For **JOIN**, a nested-loop join is used.  If the inner table's join column
is its primary key, an index probe replaces the inner loop (index nested-loop
join).  The outer loop uses the plan chosen by the optimizer.

After scanning, `project` selects the requested columns; `row_matches`
applies any remaining WHERE conditions not resolved by the scan.

---

## 6. Optimizer

### Cost Estimation

The optimizer uses a simple but realistic cost model:

| Scan type  | Estimated cost |
|------------|----------------|
| Index point | O(log N) ≈ height of B+ tree |
| Index range | O(log N + f·N) where f = 0.3 (assumed fraction of range) |
| Seq scan   | O(N) — linear in row count |

`N` = `table.row_count`, updated on every insert and delete.

### Selectivity Estimation

- **PK equality** (`id = 42`): selectivity ≈ 1/N.  IndexScan always chosen.
- **PK range** (`id > 10 AND id < 20`): selectivity ≈ 0.3.  IndexScan chosen
  when log₂(N) + 0.3·N < N, i.e. always for non-trivial tables.
- **Non-PK predicate** (`name = 'alice'`): selectivity = 1.0 (worst case
  assumed).  SeqScan chosen; the filter runs after fetching each row.

### Join Ordering

For two-table joins the optimizer always places the smaller table (by
`row_count`) on the outer side.  If the inner join key is the primary key,
an index probe is used for each outer row — this changes the join from
O(N·M) to O(N·log M).

---

## 7. Transactions & Concurrency

### 2PL — Locking Strategy

We implement **strict two-phase locking** at the row level.

- **Lock key**: `"tablename:pk_value"` (e.g., `"users:42"`).
- **Lock types**: shared (S) for reads, exclusive (X) for writes.
- **Growing phase**: locks acquired on demand during statement execution.
- **Shrinking phase**: all locks released together at COMMIT or ABORT.

The "strict" variant (releasing only at transaction end) prevents cascading
aborts and simplifies the implementation.

### Isolation Guarantees

Strict 2PL provides **serializable isolation**: any concurrent execution of
committed transactions is equivalent to some serial execution.

### Deadlock Handling

We use a **wait-timeout** approach: if a transaction cannot acquire a lock
within 150 ms, it is designated as the deadlock victim and a `DeadlockError`
is thrown.  The caller rolls back the transaction via the undo log.

This avoids building a full waits-for graph, which is more complex but
unnecessary at our scale.  The timeout value is a tunable constant.

### Transaction Control

- `BEGIN`: creates a `Txn` descriptor, writes `BEGIN txnid` to WAL.
- `COMMIT`: writes `COMMIT txnid`, flushes WAL, releases all locks.
- `ABORT`: replays the undo log in reverse order, writes `ABORT txnid`,
  releases all locks.

### Undo Log

Each INSERT records an undo entry of type `INSERT` (undo = delete the row).
Each DELETE records an undo entry of type `DELETE` (undo = re-insert the row).
On ABORT, the undo list is traversed in reverse (LIFO order).

---

## 8. Recovery

### WAL Design

MiniDB uses **logical (command-level) write-ahead logging**.  Each log record
is one text line written to a `.wal` file.

**Log record formats:**

```
CREATE tablename  col1:type:pk_flag  col2:type:pk_flag  …
BEGIN   txnid
INSERT  txnid  tablename  pk_value  encoded_row
DELETE  txnid  tablename  pk_value
COMMIT  txnid
ABORT   txnid
```

`encoded_row` is the pipe-delimited row string (e.g., `42|alice|25`).

The WAL file is **force-flushed** after every line using `std::ofstream::flush`.
This guarantees that a committed transaction's records are on disk before
the COMMIT acknowledgement is returned to the caller.

### Crash Recovery Procedure

Recovery runs once at startup if a `.wal` file exists:

1. **Pass 1** — Scan all lines; collect the set of committed transaction IDs
   (lines starting with `COMMIT`).
2. **Pass 2** — Re-scan from the beginning:
   - `CREATE` lines: always replayed (schemas must exist before rows can be inserted).
   - `INSERT` / `DELETE` lines: replayed only if the transaction ID is in the
     committed set.
   - `BEGIN`, `COMMIT`, `ABORT` lines: skipped.

This is **redo-only recovery**.  No undo phase is needed because uncommitted
data is simply ignored during replay — the heap and index start blank and are
rebuilt only from committed log records.

### What This Guarantees

- **Durability**: committed transactions survive crashes (their records are in
  the WAL and will be replayed on restart).
- **Atomicity**: uncommitted transactions vanish on restart (their log records
  are never replayed).

---

## 9. Extension Track — MVCC (Track B)

### Motivation

Two-phase locking serializes readers and writers: a reader must acquire a
shared lock, blocking any concurrent writer.  On read-heavy workloads (web
applications, analytics) this creates a bottleneck.

Multi-Version Concurrency Control solves this by keeping multiple timestamped
versions of each key.  A reader sees the snapshot from when its transaction
began — it never waits for a writer, and writers never wait for readers.

### Design

**`MvccStore`** is a standalone in-memory key-value store used by the benchmark.

Each integer key carries a **version chain**: a list of `Version` structs
sorted newest-first.  Each version records:
- `commit_ts` — the logical timestamp when this version was committed.
- `deleted`   — true if this version is a deletion marker.
- `val`       — the stored value.

**`MvccTxn`**:
- `read_ts` is set to `clock.load()` at `begin_txn()` time (the snapshot).
- Writes go into a private `writes_` map — invisible to other transactions.

**Read** (`get`): scan the version chain and return the newest version whose
`commit_ts ≤ read_ts`.  Takes no locks.

**Write** (`put` / `erase`): buffer the change in `writes_`.

**Commit** (`commit`):
1. Under a mutex, check for write-write conflicts: for each key in `writes_`,
   is there a version committed after our `read_ts`?  If yes → conflict → abort.
2. If no conflict: assign a new `commit_ts` from the clock and install all
   versions at the front of their chains.

**First-committer-wins**: if two transactions concurrently modify the same key,
the first to commit succeeds; the second detects the conflict and aborts.

### Results

See Benchmark section below.  MVCC achieves 3–11× higher throughput than 2PL
depending on the read ratio, with zero blocking for reads.

---

## 10. Benchmarks

All measurements on Apple Silicon M-series, `Release` build (`-O2`), 8 threads.

### Experimental Setup

**Benchmark 1 — Index vs. Seq Scan:**
- 10 000 rows inserted into a single table.
- 500 point lookups via `WHERE id = ?` (index scan).
- 500 scans via `WHERE val = ?` (seq scan, non-indexed column).
- Times averaged over 500 repetitions.

**Benchmark 2 — MVCC vs. 2PL:**
- 500 integer keys, pre-populated.
- 8 threads, each performing 5 000 operations.
- Mixed read/write ratio varied: 50%, 80%, 95% reads.
- Metric: committed transactions per second.

### Results

**Benchmark 1: Index Scan vs. Sequential Scan**

| Metric | Value |
|--------|-------|
| Rows in table | 10 000 |
| IndexScan (pk equality) | 1.06 µs / query |
| SeqScan (non-PK predicate) | 1 496 µs / query |
| Speedup | **1 415×** |

The index advantage comes from O(log N) tree traversal vs O(N) full scan.
With 64 frames in the buffer pool, hot pages stay in RAM — the index scan
pays near-zero I/O cost.

**Benchmark 2: MVCC vs. 2PL Throughput**

| Read ratio | 2PL (txn/s) | MVCC (txn/s) | MVCC speedup |
|------------|-------------|--------------|--------------|
| 50% reads  | 995 593     | 3 099 952    | **3.1×**     |
| 80% reads  | 990 471     | 6 213 879    | **6.3×**     |
| 95% reads  | 991 396     | 10 880 108   | **11.0×**    |

### Analysis

**Why does MVCC win?**  Under 2PL, every read acquires a shared lock and every
write acquires an exclusive lock.  With 8 threads contending on 500 keys,
threads frequently queue behind each other.  MVCC reads take zero locks —
they just inspect the version chain under a brief read of the atomic clock.
This means readers and writers run fully in parallel.

**Why does the advantage grow with read ratio?**  At 95% reads, almost all
operations are lock-free under MVCC.  Under 2PL, even shared locks require
entering the mutex and calling `notify_all`, which becomes the bottleneck.

**Why does 2PL throughput stay flat?**  The lock manager serializes on a
single `std::mutex`.  As read ratio increases, 2PL gains from fewer exclusive
locks, but the mutex contention on the shared-lock path keeps throughput
bounded at ~1M txn/s.

**Deadlock demo** (see `benchmark.cpp`):  Two threads take locks in opposite
order.  One times out and is aborted; the other commits.  This demonstrates
the timeout-based deadlock detection.

---

## 11. Limitations

| Area | Limitation | Why acceptable |
|------|------------|----------------|
| Types | Only `INT` and `VARCHAR`; no `NULL`, `FLOAT`, `DATE` | Covers all required demo scenarios |
| SQL | No `UPDATE`, `GROUP BY`, `ORDER BY`, `HAVING`, `LIMIT` | Out of scope for this capstone |
| Joins | Only two-table equi-joins | Guidelines require JOIN, not multi-way |
| B+ Tree deletes | Lazy (no rebalancing); nodes can be under-full | Correct for all correctness guarantees; space efficiency is the trade-off |
| Row encoding | `|` inside VARCHAR values corrupts the record | Documented; trivially fixed with escaping or length-prefixed encoding |
| B+ Tree persistence | Tree rebuilt from WAL on every restart | For large WALs this is slow; a checkpoint mechanism would fix it |
| MVCC scope | `MvccStore` is a standalone benchmark only; the main SQL engine uses 2PL | Full MVCC integration would require versioned heap pages — a significant extension |
| Lock granularity | Row-level only; no predicate locking | Phantom reads are possible under 2PL without predicate locks |
| WAL truncation | WAL file grows unboundedly | A periodic checkpoint and WAL truncation would bound restart time |

---

## 12. How to Run

### Dependencies

- C++17-capable compiler (clang++ or g++ ≥ 9)
- CMake ≥ 3.16
- POSIX threads (standard on macOS and Linux)

No external libraries are required.

### Build

```bash
cd MiniDB_Projects/Team_AnimeLovers
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc || sysctl -n hw.ncpu)
```

### Run

```bash
# Interactive shell
./build/minidb --db /tmp/mydb

# Run a SQL script
./build/minidb --db /tmp/mydb -f demo.sql

# Test suite
./build/minidb_tests

# Benchmark (2PL vs MVCC, index vs seq scan, deadlock demo)
./build/benchmark
```

### Example Session

```
MiniDB — Team AnimeLovers.  Type SQL; CTRL-D to quit.
minidb> CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR, age INT)
Table 'users' created.
minidb> INSERT INTO users VALUES (1, 'Naruto', 17)
1 row inserted.
minidb> INSERT INTO users VALUES (2, 'Sasuke', 17)
1 row inserted.
minidb> EXPLAIN SELECT * FROM users WHERE id = 1
Plan: IndexScan(pk=1)
  B+Tree height: 1
  Estimated rows: 2
minidb> SELECT * FROM users WHERE id = 1
+----+--------+-----+
| id | name   | age |
+----+--------+-----+
| 1  | Naruto | 17  |
+----+--------+-----+
1 row(s)
minidb> SELECT name FROM users WHERE age = 17
+--------+
| name   |
+--------+
| Naruto |
| Sasuke |
+--------+
2 row(s)
minidb> BEGIN
Transaction 1 started.
minidb> INSERT INTO users VALUES (3, 'Sakura', 17)
1 row inserted.
minidb> ABORT
Transaction 1 aborted.
minidb> SELECT * FROM users WHERE id = 3
+----+------+-----+
| id | name | age |
+----+------+-----+
+----+------+-----+
0 row(s)
```

### Crash Recovery Demo

```bash
# Session 1: commit one row, then "crash" mid-transaction
./build/minidb --db /tmp/crash_demo -f demo.sql   # ends without COMMIT on last txn

# Session 2: recovery replays only committed data
./build/minidb --db /tmp/crash_demo
minidb> SELECT * FROM students   # only the committed row appears
```
