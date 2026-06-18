# MiniDB — Team AnimeLovers

A small relational database engine built from scratch in C++ for the Advanced
DBMS capstone. MiniDB implements a paged storage engine, a B+Tree index, a SQL
parser, a cost-based optimizer, a volcano-style executor, two-phase-locking
transactions with deadlock detection, and write-ahead-logging crash recovery —
plus the **Track B extension: MVCC (snapshot isolation)**.

No external libraries; just the C++17 standard library. ~1,500 lines of code.

## Team

**Team Name:** AnimeLovers

| Name          | Roll Number  | Email                              | GitHub            |
|---------------|--------------|------------------------------------|-------------------|
| Navjeet Singh | 24BCS10281   | navjeet.24bcs10281@sst.scaler.com  | MadaraUchiha-tech |
| Aadi          | 24BCS10167   | aadi.24bcs10167@sst.scaler.com     | ARRY7686          |
| Kavya Dhyani  | _to confirm_ | kavyadhyani10@gmail.com            | KavyaDhyani       |
| Yash          | _to confirm_ | yashisyash13112004@gmail.com       | heavycoderyash    |

> Please fill the two roll numbers / Scaler emails marked _to confirm_ before submitting.

## Build & Run

```bash
cmake -S . -B build
cmake --build build -j

./build/minidb --db /tmp/mydb        # interactive shell
./build/minidb --db /tmp/demo -f demo.sql   # scripted demo
./build/minidb_tests                 # tests
./build/benchmark                    # benchmarks
```

Example:
```
minidb> CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR, age INT)
minidb> INSERT INTO users VALUES (1, 'Naruto', 17)
minidb> EXPLAIN SELECT * FROM users WHERE id = 1
Plan: IndexScan(point) on users (rows=1)
minidb> SELECT name FROM users WHERE id = 1
+--------+
| name   |
+--------+
| Naruto |
+--------+
```

Supported SQL: `CREATE TABLE`, `INSERT`, `SELECT` (projection, `WHERE ... AND`,
equi-`JOIN`), `DELETE`, and `BEGIN`/`COMMIT`/`ABORT`. Types: `INT`, `VARCHAR`.
Put `EXPLAIN` before a `SELECT` to print the chosen plan.

## Architecture

```
SQL ─▶ Parser ─▶ Optimizer ─▶ Executor ─▶ { LockManager, B+Tree, Heap }
                                                   │
                                      BufferPool ─▶ DiskManager (.db)
       transactions ─▶ WAL (.wal) ─▶ recovery on startup
```

See [docs/architecture.md](docs/architecture.md) for details. Source files:

| File | What it does |
|------|--------------|
| `src/value.h`        | `Value` (INT/VARCHAR), `RID` |
| `src/storage.*`      | disk manager, LRU buffer pool, slotted-page heap |
| `src/bplustree.*`    | B+Tree primary index |
| `src/parser.*`       | SQL → AST |
| `src/transaction.*`  | 2PL lock manager + deadlock; MVCC store (Track B) |
| `src/engine.*`       | catalog, optimizer, executor, WAL recovery, `Database` |
| `src/main.cpp`       | REPL |

## How each requirement is met

**Storage engine.** Fixed 4 KB pages on disk (`DiskManager`) cached by a pin/
unpin **LRU buffer pool**. Tables are linked lists of **slotted pages** that pack
variable-length records and tombstone deletes (`Heap`).

**B+Tree index.** A primary-key B+Tree with `search`, `insert` (node splitting),
`delete`, and ordered `range` scans over a linked leaf level. The optimizer uses
it for equality and range predicates on the key.

**SQL execution.** A hand-written recursive-descent parser feeds a volcano-style
executor: sequential scan, index scan, filter, projection, and nested-loop join
(with an index-probe variant when the inner join key is a primary key).

**Cost-based optimizer.** Estimates selectivity from row counts, chooses
**index scan vs. sequential scan** per predicate, and for joins picks the smaller
relation as the outer side and an index-nested-loop when the inner key is a
primary key.

**Transactions.** **Strict two-phase locking** with shared/exclusive row locks
(`table:pk`). Deadlocks are handled by a wait timeout that aborts a victim
(`benchmark` includes a deadlock demo). `ABORT` rolls back via a per-transaction
undo log.

**Recovery.** **Command (logical) write-ahead logging**: every change is logged,
the log is forced on commit, and on startup MiniDB replays the WAL, redoing only
**committed** transactions. Uncommitted work is dropped — committed data always
survives a crash (covered by an automated recovery test).

**Extension — Track B (MVCC).** Each key keeps a chain of timestamped versions; a
transaction reads the snapshot fixed at its start, so **readers never block and
are never blocked**. Writers abort on write-write conflict (first-committer-wins).

## Benchmarks

Run `./build/benchmark`. Representative results (Apple Silicon, `-O2`; absolute
numbers vary by machine, the ratios are the point):

**Index vs. sequential scan** (20,000 rows):
```
Point lookup:  index = 0.29 us   seqscan = 75 us   speedup ≈ 258x
Buffer pool hit rate: 100%        B+Tree height: 4
```

**MVCC vs. 2PL** (8 threads, 500 accounts):
```
read ratio    2PL (txn/s)    MVCC (txn/s)
   50%          ~28,000        ~900,000
   80%          ~28,000      ~1,480,000
   95%         ~446,000      ~2,100,000
```
MVCC is dramatically faster because reads take no locks; the advantage grows as
the workload becomes more read-heavy. (Our 2PL uses a single global lock table,
so its numbers are a conservative lower bound — fine for showing the contrast.)

## Limitations / Future work

- Types limited to `INT` and `VARCHAR`; no `NULL`, `UPDATE`, `GROUP BY`,
  `ORDER BY`, or 3+ table joins.
- The B+Tree is in memory and rebuilt from the WAL on startup; large logs mean a
  slower cold start (a checkpoint would bound this).
- B+Tree deletes are lazy (no merge/rebalance).
- 2PL uses a single global lock table and a timeout for deadlocks (simple, not
  the fastest). Row-level locking only.

## Testing

`./build/minidb_tests` runs B+Tree, SQL, transaction, and crash-recovery tests:
```
20 checks, 0 failures
ALL TESTS PASSED
```
