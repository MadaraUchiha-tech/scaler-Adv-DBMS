# MiniDB — System Architecture

## Component Map

```
┌─────────────────────────────────────────────────────────────────────┐
│                          src/main.cpp                               │
│                     REPL / batch runner                             │
└──────────────────────────────┬──────────────────────────────────────┘
                               │ SQL string
                               ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         src/parser.cpp                              │
│   Tokenizer ──► Recursive-descent parser ──► Stmt (flat AST)       │
│   Supports: CREATE / INSERT / SELECT / DELETE / BEGIN / COMMIT /    │
│             ABORT / EXPLAIN                                         │
└──────────────────────────────┬──────────────────────────────────────┘
                               │ Stmt
                               ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         src/engine.cpp                              │
│                         Database::execute()                         │
│                                                                     │
│   ┌──────────────┐    ┌────────────────┐    ┌─────────────────────┐ │
│   │  Catalog     │    │   Optimizer    │    │    Executor         │ │
│   │  (in-memory  │    │  cost_model()  │    │  exec_scan()        │ │
│   │   map of     │───►│  → Plan        │───►│  do_insert()        │ │
│   │   tables)    │    │  (SeqScan |    │    │  do_select()        │ │
│   └──────────────┘    │  IndexScan)    │    │  do_delete()        │ │
│                       └────────────────┘    │  do_txn()           │ │
│                                             └──────────┬──────────┘ │
└──────────────────────────────────────────────┬─────────┼────────────┘
                                               │ WAL     │
                               ┌───────────────┘         │
                               ▼                         │
                       ┌──────────────┐                  │
                       │  .wal file   │                  │
                       └──────────────┘                  │
                                                         ▼
┌────────────────────────────────────┐   ┌───────────────────────────────┐
│       src/transaction.cpp          │   │       src/bplustree.cpp        │
│                                    │   │                               │
│  LockManager (strict 2PL)          │   │  B+ Tree index (in-memory)    │
│  ┌──────────────────────────────┐  │   │  ┌─────────────────────────┐  │
│  │ LockEntry per row key        │  │   │  │ Internal nodes:         │  │
│  │   shared_holders: set<Txn*>  │  │   │  │   keys + child pointers │  │
│  │   excl_holder:   Txn*        │  │   │  │                         │  │
│  │   cv: condition_variable     │  │   │  │ Leaf nodes:             │  │
│  └──────────────────────────────┘  │   │  │   (key, RID) pairs      │  │
│                                    │   │  │   next ──► next leaf     │  │
│  MvccStore (Track B, benchmark)    │   │  └─────────────────────────┘  │
│  ┌──────────────────────────────┐  │   │                               │
│  │ Version chains per key       │  │   │  search() / range() / insert()│
│  │   commit_ts / deleted / val  │  │   │  erase()                      │
│  └──────────────────────────────┘  │   └───────────────────────────────┘
└────────────────────────────────────┘
                                                         │ RID
                                                         ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         src/storage.cpp                             │
│                                                                     │
│   Heap                                                              │
│   ┌─────────────────────────────────────────────────────────────┐   │
│   │ list of page_ids  ──► find_or_alloc() ──► insert/fetch/scan │   │
│   └────────────────────────────┬────────────────────────────────┘   │
│                                │ page_id                             │
│                                ▼                                     │
│   BufferPool (64 frames, LRU)                                       │
│   ┌─────────────────────────────────────────────────────────────┐   │
│   │  LRU list: [MRU ... LRU]                                    │   │
│   │  Hash map: page_id → frame index                            │   │
│   │  fetch(page_id) → pins frame (prevents eviction)           │   │
│   │  unpin(page_id, dirty) → marks dirty, allows eviction      │   │
│   └────────────────────────────┬────────────────────────────────┘   │
│                                │ read / write                        │
│                                ▼                                     │
│   DiskManager                                                       │
│   ┌─────────────────────────────────────────────────────────────┐   │
│   │  fstream on .db file                                        │   │
│   │  seek(page_id * PAGE_SIZE) ──► read/write 4096 bytes        │   │
│   └─────────────────────────────────────────────────────────────┘   │
│                                │                                     │
│                                ▼                                     │
│                           .db file                                   │
└─────────────────────────────────────────────────────────────────────┘
```

## Page Format (4 096 bytes)

```
Byte 0        Byte 3
  ┌────────────────────────────────────────────────────────────────────┐
  │ slot_count (int32)                                                 │
  ├────────────────────────────────────────────────────────────────────┤
  │ free_top   (int32)  — offset to top of unused region              │
  ├────────────────────────────────────────────────────────────────────┤
  │ slot[0]: offset (int32) | length (int32)                          │ ←8B
  │ slot[1]: offset (int32) | length (int32)                          │
  │   ...   length == -1 means tombstone (deleted)                    │
  │                                                                    │
  │           ← free space →                                          │
  │                                                                    │
  │                           record N  (pipe-delimited, var-length)  │
  │                           record 2                                 │
  │                           record 1  ← free_top initially          │
  └────────────────────────────────────────────────────────────────────┘
                                                               Byte 4095
```

Slots grow from the front; records grow from the back.  A page is full when
`free_top - needed_bytes < 8 + (slot_count+1)*8`.

## B+ Tree Node Layout

```
Internal node:
  keys:     [ k0 | k1 | k2 ]          (3 keys)
  children: [ c0 | c1 | c2 | c3 ]     (4 children)
            all keys in c0 < k0
            k0 ≤ all keys in c1 < k1
            k1 ≤ all keys in c2 < k2
            k2 ≤ all keys in c3

Leaf node:
  keys: [ k0 | k1 | k2 ]
  rids: [ r0 | r1 | r2 ]    each ri = {page_id, slot}
  next: ──────────────────────► next leaf node
```

## WAL Record Sequence

```
BEGIN    1
INSERT   1  students  1  1|Naruto|17     ← WAL written BEFORE heap modify
INSERT   1  students  2  2|Sasuke|17
COMMIT   1                               ← flush before returning OK
BEGIN    2
INSERT   2  students  99  99|Ghost|0
ABORT    2                               ← undo log replays in reverse; then flush
```

Recovery reads the WAL in two passes:
- Pass 1: collect committed txn IDs → {1}
- Pass 2: replay CREATE (always) + INSERT/DELETE only if txnid ∈ committed set

## Lock Compatibility Matrix (2PL)

```
              Holder: NONE   Holder: S    Holder: X
Request S  :    OK           OK           WAIT
Request X  :    OK           WAIT         WAIT
```

Waiting has a 150 ms deadline.  Timeout → `DeadlockError` → caller aborts.

## MVCC Version Chain

```
Key 42 version chain (newest first):

  ┌─────────────────────┐     ┌─────────────────────┐
  │ commit_ts = 7       │     │ commit_ts = 3        │
  │ deleted   = false   │ ──► │ deleted   = false    │ ──► nullptr
  │ val       = "alice" │     │ val       = "Adam"   │
  └─────────────────────┘     └─────────────────────┘

A reader with read_ts = 5 sees the version with commit_ts = 3 (first ≤ 5).
A reader with read_ts = 9 sees the version with commit_ts = 7.
A writer commits a new version only if no commit_ts > read_ts exists
(first-committer-wins conflict check).
```
