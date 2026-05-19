#pragma once
#include "value.h"
#include <cstring>
#include <fstream>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

// Storage engine: paged disk file -> LRU buffer pool -> slotted-page heap.
namespace minidb {

const int PAGE_SIZE = 4096;

// One buffer-pool frame: a page's bytes plus its id, pin count and dirty flag.
struct Page {
  int id = -1;
  int pins = 0;
  bool dirty = false;
  char data[PAGE_SIZE];
  Page() { std::memset(data, 0, PAGE_SIZE); }
};

// Reads/writes fixed-size pages to a single file. Page p lives at offset p*PAGE_SIZE.
class DiskManager {
public:
  DiskManager(const std::string &file);
  ~DiskManager();
  void read(int page, char *buf);
  void write(int page, const char *buf);
  int allocate(); // append a new zeroed page, return its id
  int num_pages() const { return pages_; }

private:
  std::string file_;
  std::fstream io_;
  int pages_ = 0;
};

// Pin/unpin buffer pool with LRU eviction. All page access goes through here.
class BufferPool {
public:
  BufferPool(int size, DiskManager *disk) : size_(size), disk_(disk) {}
  ~BufferPool() { flush_all(); }
  Page *fetch(int page);      // pin and return
  Page *create(int *page_out); // allocate a new page, pin and return
  void unpin(int page, bool dirty);
  void flush_all();
  int hits = 0, misses = 0;

private:
  Page *victim();
  int size_;
  DiskManager *disk_;
  std::vector<Page *> frames_;
  std::unordered_map<int, Page *> table_; // page id -> frame
  std::list<int> lru_;                    // front = most recent
};

// A table's storage: a linked list of slotted pages holding opaque records.
// Page layout: [next_page:int][nslots:int][free_ptr:int] then slot dir
// {offset,size} pairs; records grow down from the end; size==-1 is a tombstone.
class Heap {
public:
  Heap(BufferPool *bp, int first) : bp_(bp), first_(first) {}
  static int create(BufferPool *bp);
  RID insert(const std::string &rec);
  bool get(RID rid, std::string &out) const;
  bool erase(RID rid);
  int first_page() const { return first_; }
  // Scan every live record; calls fn(rid, record).
  void scan(const std::function<void(RID, const std::string &)> &fn) const;

private:
  BufferPool *bp_;
  int first_;
};

} // namespace minidb
