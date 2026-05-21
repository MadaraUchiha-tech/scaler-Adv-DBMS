#include "storage.h"

namespace minidb {

// ---------- DiskManager ----------
DiskManager::DiskManager(const std::string &file) : file_(file) {
  io_.open(file_, std::ios::in | std::ios::out | std::ios::binary);
  if (!io_.is_open()) { // create it
    std::ofstream(file_, std::ios::binary).close();
    io_.open(file_, std::ios::in | std::ios::out | std::ios::binary);
  }
  io_.seekg(0, std::ios::end);
  pages_ = (int)(io_.tellg() / PAGE_SIZE);
}
DiskManager::~DiskManager() { if (io_.is_open()) io_.close(); }

void DiskManager::read(int page, char *buf) {
  io_.seekg((long)page * PAGE_SIZE);
  io_.read(buf, PAGE_SIZE);
  int got = (int)io_.gcount();
  if (got < PAGE_SIZE) std::memset(buf + got, 0, PAGE_SIZE - got);
  io_.clear();
}
void DiskManager::write(int page, const char *buf) {
  io_.seekp((long)page * PAGE_SIZE);
  io_.write(buf, PAGE_SIZE);
  io_.flush();
}
int DiskManager::allocate() {
  char zero[PAGE_SIZE] = {0};
  int id = pages_++;
  write(id, zero);
  return id;
}

// ---------- BufferPool ----------
Page *BufferPool::victim() {
  // Reuse a free frame if we still have room.
  if ((int)frames_.size() < size_) {
    Page *p = new Page();
    frames_.push_back(p);
    return p;
  }
  // Otherwise evict the least-recently-used unpinned page.
  for (auto it = lru_.rbegin(); it != lru_.rend(); ++it) {
    Page *p = table_[*it];
    if (p->pins == 0) {
      if (p->dirty) disk_->write(p->id, p->data);
      table_.erase(p->id);
      lru_.remove(p->id);
      p->id = -1; p->dirty = false;
      return p;
    }
  }
  return nullptr; // everything pinned
}

Page *BufferPool::fetch(int page) {
  auto it = table_.find(page);
  if (it != table_.end()) {
    hits++;
    it->second->pins++;
    lru_.remove(page); lru_.push_front(page);
    return it->second;
  }
  misses++;
  Page *p = victim();
  p->id = page; p->pins = 1; p->dirty = false;
  disk_->read(page, p->data);
  table_[page] = p;
  lru_.push_front(page);
  return p;
}

Page *BufferPool::create(int *page_out) {
  int id = disk_->allocate();
  Page *p = victim();
  p->id = id; p->pins = 1; p->dirty = true;
  std::memset(p->data, 0, PAGE_SIZE);
  table_[id] = p;
  lru_.push_front(id);
  *page_out = id;
  return p;
}

void BufferPool::unpin(int page, bool dirty) {
  auto it = table_.find(page);
  if (it == table_.end()) return;
  if (it->second->pins > 0) it->second->pins--;
  if (dirty) it->second->dirty = true;
}

void BufferPool::flush_all() {
  for (Page *p : frames_)
    if (p->id >= 0 && p->dirty) { disk_->write(p->id, p->data); p->dirty = false; }
}

// ---------- Heap (slotted pages) ----------
static int rd(const char *d, int off) { int v; std::memcpy(&v, d + off, 4); return v; }
static void wr(char *d, int off, int v) { std::memcpy(d + off, &v, 4); }

int Heap::create(BufferPool *bp) {
  int id; Page *p = bp->create(&id);
  wr(p->data, 0, -1);        // next page
  wr(p->data, 4, 0);         // nslots
  wr(p->data, 8, PAGE_SIZE); // free pointer
  bp->unpin(id, true);
  return id;
}

RID Heap::insert(const std::string &rec) {
  int pid = first_;
  while (true) {
    Page *p = bp_->fetch(pid);
    int nslots = rd(p->data, 4), freep = rd(p->data, 8);
    int len = (int)rec.size();
    int newoff = freep - len;
    if (newoff >= 12 + (nslots + 1) * 8) { // fits on this page
      std::memcpy(p->data + newoff, rec.data(), len);
      wr(p->data, 12 + nslots * 8, newoff);
      wr(p->data, 12 + nslots * 8 + 4, len);
      wr(p->data, 4, nslots + 1);
      wr(p->data, 8, newoff);
      bp_->unpin(pid, true);
      return {pid, nslots};
    }
    int next = rd(p->data, 0);
    if (next == -1) { // chain a fresh page
      int np = Heap::create(bp_);
      wr(p->data, 0, np);
      bp_->unpin(pid, true);
      pid = np;
    } else {
      bp_->unpin(pid, false);
      pid = next;
    }
  }
}

bool Heap::get(RID rid, std::string &out) const {
  Page *p = bp_->fetch(rid.page);
  bool ok = false;
  if (rid.slot < rd(p->data, 4)) {
    int off = rd(p->data, 12 + rid.slot * 8);
    int size = rd(p->data, 12 + rid.slot * 8 + 4);
    if (size >= 0) { out.assign(p->data + off, size); ok = true; }
  }
  bp_->unpin(rid.page, false);
  return ok;
}

bool Heap::erase(RID rid) {
  Page *p = bp_->fetch(rid.page);
  bool ok = false;
  if (rid.slot < rd(p->data, 4) && rd(p->data, 12 + rid.slot * 8 + 4) >= 0) {
    wr(p->data, 12 + rid.slot * 8 + 4, -1); // tombstone
    ok = true;
  }
  bp_->unpin(rid.page, ok);
  return ok;
}

void Heap::scan(const std::function<void(RID, const std::string &)> &fn) const {
  int pid = first_;
  while (pid != -1) {
    Page *p = bp_->fetch(pid);
    int nslots = rd(p->data, 4), next = rd(p->data, 0);
    for (int s = 0; s < nslots; s++) {
      int off = rd(p->data, 12 + s * 8), size = rd(p->data, 12 + s * 8 + 4);
      if (size >= 0) fn({pid, s}, std::string(p->data + off, size));
    }
    bp_->unpin(pid, false);
    pid = next;
  }
}

} // namespace minidb
