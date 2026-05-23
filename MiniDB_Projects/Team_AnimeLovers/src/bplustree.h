#pragma once
#include "value.h"
#include <vector>

// In-memory B+Tree used as the primary-key index: key (Value) -> RID.
// Leaves are linked so range scans are easy. Rebuilt from the table on startup.
namespace minidb {

class BPlusTree {
public:
  BPlusTree(int order = 32) : order_(order) { root_ = new Node(true); }
  ~BPlusTree() { destroy(root_); }

  void insert(const Value &key, RID rid);
  bool search(const Value &key, RID &out) const;
  bool erase(const Value &key);                  // lazy delete (no rebalance)
  std::vector<RID> range(const Value &lo, const Value &hi) const;
  int height() const;
  int count() const { return count_; }

private:
  struct Node {
    bool leaf;
    std::vector<Value> keys;
    std::vector<Node *> kids; // internal
    std::vector<RID> rids;    // leaf
    Node *next = nullptr;     // leaf chain
    Node(bool l) : leaf(l) {}
  };
  Node *root_;
  int order_;
  int count_ = 0;

  Node *find_leaf(const Value &key) const;
  Node *parent_of(Node *cur, Node *target) const;
  void destroy(Node *n);
};

} // namespace minidb
