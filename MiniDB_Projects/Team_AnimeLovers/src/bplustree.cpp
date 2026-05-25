#include "bplustree.h"

namespace minidb {

void BPlusTree::destroy(Node *n) {
  if (!n) return;
  if (!n->leaf) for (Node *k : n->kids) destroy(k);
  delete n;
}

int BPlusTree::height() const {
  int h = 1; Node *n = root_;
  while (!n->leaf) { n = n->kids[0]; h++; }
  return h;
}

// Walk down to the leaf that should hold key.
BPlusTree::Node *BPlusTree::find_leaf(const Value &key) const {
  Node *n = root_;
  while (!n->leaf) {
    size_t i = 0;
    while (i < n->keys.size() && key.cmp(n->keys[i]) >= 0) i++;
    n = n->kids[i];
  }
  return n;
}

// Find the parent of `target` by searching from `cur` (small trees: fine).
BPlusTree::Node *BPlusTree::parent_of(Node *cur, Node *target) const {
  if (cur->leaf) return nullptr;
  for (Node *k : cur->kids) if (k == target) return cur;
  for (Node *k : cur->kids)
    if (!k->leaf) { Node *p = parent_of(k, target); if (p) return p; }
  return nullptr;
}

bool BPlusTree::search(const Value &key, RID &out) const {
  Node *leaf = find_leaf(key);
  for (size_t i = 0; i < leaf->keys.size(); i++)
    if (leaf->keys[i].cmp(key) == 0) { out = leaf->rids[i]; return true; }
  return false;
}

void BPlusTree::insert(const Value &key, RID rid) {
  Node *leaf = find_leaf(key);
  // Replace if key already present (primary key is unique).
  for (size_t i = 0; i < leaf->keys.size(); i++)
    if (leaf->keys[i].cmp(key) == 0) { leaf->rids[i] = rid; return; }
  // Insert in sorted order.
  size_t pos = 0;
  while (pos < leaf->keys.size() && leaf->keys[pos].cmp(key) < 0) pos++;
  leaf->keys.insert(leaf->keys.begin() + pos, key);
  leaf->rids.insert(leaf->rids.begin() + pos, rid);
  count_++;
  if ((int)leaf->keys.size() < order_) return;

  // Split the leaf and push a separator up, growing new roots as needed.
  Value sep; Node *right;
  {
    int mid = (int)leaf->keys.size() / 2;
    right = new Node(true);
    right->keys.assign(leaf->keys.begin() + mid, leaf->keys.end());
    right->rids.assign(leaf->rids.begin() + mid, leaf->rids.end());
    leaf->keys.resize(mid); leaf->rids.resize(mid);
    right->next = leaf->next; leaf->next = right;
    sep = right->keys[0];
  }
  Node *child = leaf;
  while (true) {
    Node *par = parent_of(root_, child);
    if (!par) { // child is the root: make a new root
      Node *nr = new Node(false);
      nr->keys.push_back(sep);
      nr->kids.push_back(child); nr->kids.push_back(right);
      root_ = nr;
      return;
    }
    size_t p = 0;
    while (p < par->keys.size() && par->keys[p].cmp(sep) < 0) p++;
    par->keys.insert(par->keys.begin() + p, sep);
    par->kids.insert(par->kids.begin() + p + 1, right);
    if ((int)par->kids.size() <= order_) return;
    // Split internal node; middle key moves up.
    int mid = (int)par->keys.size() / 2;
    sep = par->keys[mid];
    Node *r = new Node(false);
    r->keys.assign(par->keys.begin() + mid + 1, par->keys.end());
    r->kids.assign(par->kids.begin() + mid + 1, par->kids.end());
    par->keys.resize(mid); par->kids.resize(mid + 1);
    child = par; right = r;
  }
}

// Lazy delete: remove the entry from its leaf. Nodes may end up under-full,
// which is acceptable for this MVP (no merge/borrow rebalancing).
bool BPlusTree::erase(const Value &key) {
  Node *leaf = find_leaf(key);
  for (size_t i = 0; i < leaf->keys.size(); i++)
    if (leaf->keys[i].cmp(key) == 0) {
      leaf->keys.erase(leaf->keys.begin() + i);
      leaf->rids.erase(leaf->rids.begin() + i);
      count_--;
      return true;
    }
  return false;
}

std::vector<RID> BPlusTree::range(const Value &lo, const Value &hi) const {
  std::vector<RID> out;
  Node *leaf = find_leaf(lo);
  while (leaf) {
    for (size_t i = 0; i < leaf->keys.size(); i++) {
      if (leaf->keys[i].cmp(lo) < 0) continue;
      if (leaf->keys[i].cmp(hi) > 0) return out;
      out.push_back(leaf->rids[i]);
    }
    leaf = leaf->next;
  }
  return out;
}

} // namespace minidb
