# MiniDB Architecture

MiniDB is a single-node relational engine built bottom-up. This document maps the
layers and shows how a query flows through them.

## Layers

```
              ┌──────────────────────────────────────────┐
  SQL text ──▶│ Parser            (parser.cpp)            │  -> AST (Stmt)
              ├──────────────────────────────────────────┤
              │ Optimizer         (engine.cpp)            │  -> access path
              ├──────────────────────────────────────────┤
              │ Executor          (engine.cpp)            │
              │   seq scan / index scan / filter /        │
              │   projection / nested-loop join           │
              └───┬──────────────┬──────────────┬─────────┘
            locks │       index  │         data │
                  ▼              ▼              ▼
        ┌──────────────┐ ┌────────────┐ ┌──────────────┐
        │ LockManager  │ │  B+Tree    │ │    Heap       │
        │ (strict 2PL) │ │ (pk index) │ │ (slotted pg)  │
        └──────────────┘ └────────────┘ └──────┬───────┘
                                               ▼
                                       ┌────────────────┐
                                       │  BufferPool LRU │
                                       └───────┬─────────┘
                                               ▼
                                       ┌────────────────┐
                                       │  DiskManager    │  (.db pages)
                                       └────────────────┘

  Durability:  transactions ─▶ WAL (.wal, command logging) ─▶ recovery on boot
```

## Storage

- **DiskManager** reads/writes fixed 4 KB pages; page `p` lives at byte
  `p * 4096`.
- **BufferPool** pins pages in memory with **LRU** eviction; dirty pages are
  written back on eviction/flush.
- **Heap** stores a table as a linked list of **slotted pages**. Each page keeps
  a slot directory `{offset, size}`; records grow down from the end and deletes
  leave a `size = -1` tombstone.

## Indexing

A **B+Tree** maps a primary-key `Value` to a `RID = (page, slot)`. Internal nodes
route searches; leaves are linked for range scans. Insert splits full nodes;
delete is lazy (removes the entry without rebalancing — acceptable for this MVP).

## Query pipeline (example: `SELECT name FROM users WHERE id = 5`)

1. **Parser** builds a `Stmt` (project `name`, table `users`, predicate `id = 5`).
2. **Optimizer** sees equality on the primary key and picks an index point
   lookup over a sequential scan.
3. **Executor** searches the B+Tree for `5`, fetches the row through the buffer
   pool, takes a shared lock `users:5`, filters, and projects `name`.
4. On auto-commit the transaction commits and its locks are released.

## Concurrency control

- **Strict 2PL (core).** Shared/exclusive locks on `table:pk`; all locks released
  at commit/abort. Deadlocks are resolved by a wait timeout that aborts a victim,
  which the engine turns into a rollback (the caller may retry).
- **MVCC (Track B).** Each key holds a chain of committed versions stamped with a
  commit timestamp. A transaction reads versions `<= read_ts` (its start
  snapshot), so reads never lock. Writers abort on write-write conflict
  (first-committer-wins). See `benchmark.cpp` and the README for measured impact.

## Recovery

MiniDB uses **command logging**. Each statement appends a logical record to the
WAL (`BEGIN/INSERT/DELETE/COMMIT/ABORT/CREATE`), forced to disk on commit. On
startup the heap is rebuilt and the WAL replayed, redoing only committed
transactions; uncommitted ones are skipped. This guarantees committed data
survives a crash without needing physical undo. In-session `ABORT` uses a
per-transaction undo log for immediate rollback.
