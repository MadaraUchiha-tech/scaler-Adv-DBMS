// Integration tests: B+Tree, SQL pipeline, transactions, and crash recovery.
#include "engine.h"
#include <cstdio>
#include <iostream>

using namespace minidb;

static int checks = 0, fails = 0;
#define CHECK(c, m) do { checks++; if (!(c)) { std::cout << "  FAIL: " << m << "\n"; fails++; } } while (0)

static long count(Database &db, const std::string &sql) {
  return (long)db.execute(sql).rows.size();
}

static void test_bplustree() {
  std::cout << "[bplustree]\n";
  BPlusTree t(8);
  for (int i = 0; i < 1000; i++) t.insert(Value((long)i), {i, 0});
  RID r;
  CHECK(t.search(Value((long)500), r) && r.page == 500, "search hit");
  CHECK(!t.search(Value((long)5000), r), "search miss");
  CHECK(t.range(Value((long)100), Value((long)199)).size() == 100, "range");
  CHECK(t.erase(Value((long)500)) && !t.search(Value((long)500), r), "delete");
  CHECK(t.height() >= 2, "tree has height");
}

static void test_sql() {
  std::cout << "[sql]\n";
  std::remove("t1.db"); std::remove("t1.wal");
  Database db("t1");
  CHECK(db.execute("CREATE TABLE u (id INT PRIMARY KEY, name VARCHAR, age INT)").ok, "create");
  for (int i = 1; i <= 10; i++)
    db.execute("INSERT INTO u VALUES (" + std::to_string(i) + ", 'n" +
               std::to_string(i) + "', " + std::to_string(20 + i) + ")");
  CHECK(count(db, "SELECT * FROM u") == 10, "select all");
  CHECK(count(db, "SELECT * FROM u WHERE id = 5") == 1, "index point");
  CHECK(count(db, "SELECT * FROM u WHERE id > 7") == 3, "index range");
  CHECK(count(db, "SELECT * FROM u WHERE age >= 25") == 6, "filter");
  CHECK(!db.execute("INSERT INTO u VALUES (5, 'x', 0)").ok, "pk uniqueness");
  CHECK(db.execute("DELETE FROM u WHERE id = 4").ok, "delete");
  CHECK(count(db, "SELECT * FROM u") == 9, "after delete");
  db.execute("CREATE TABLE o (oid INT PRIMARY KEY, uid INT)");
  db.execute("INSERT INTO o VALUES (1, 1)");
  db.execute("INSERT INTO o VALUES (2, 2)");
  CHECK(count(db, "SELECT * FROM o JOIN u ON o.uid = u.id") == 2, "join");
}

static void test_transactions() {
  std::cout << "[transactions]\n";
  std::remove("t2.db"); std::remove("t2.wal");
  Database db("t2");
  db.execute("CREATE TABLE a (id INT PRIMARY KEY, bal INT)");
  db.execute("INSERT INTO a VALUES (1, 100)");
  db.execute("BEGIN");
  db.execute("INSERT INTO a VALUES (2, 200)");
  CHECK(count(db, "SELECT * FROM a") == 2, "uncommitted visible to self");
  db.execute("ABORT");
  CHECK(count(db, "SELECT * FROM a") == 1, "abort rolled back");
  db.execute("BEGIN");
  db.execute("INSERT INTO a VALUES (3, 300)");
  db.execute("COMMIT");
  CHECK(count(db, "SELECT * FROM a") == 2, "commit kept");
}

static void test_recovery() {
  std::cout << "[recovery]\n";
  std::remove("t3.db"); std::remove("t3.wal");
  { Database db("t3");
    db.execute("CREATE TABLE t (id INT PRIMARY KEY, v INT)");
    db.execute("INSERT INTO t VALUES (1, 10)");
    db.execute("INSERT INTO t VALUES (2, 20)");
    db.execute("BEGIN");
    db.execute("INSERT INTO t VALUES (3, 30)"); // never committed -> must vanish
  } // destructor rolls back the open txn
  Database db2("t3");
  CHECK(count(db2, "SELECT * FROM t") == 2, "committed rows recovered");
  CHECK(count(db2, "SELECT * FROM t WHERE id = 3") == 0, "uncommitted gone");
  CHECK(db2.recovery().committed >= 2, "recovery stats");
}

int main() {
  test_bplustree();
  test_sql();
  test_transactions();
  test_recovery();
  std::cout << "\n" << checks << " checks, " << fails << " failures\n";
  std::cout << (fails ? "TESTS FAILED\n" : "ALL TESTS PASSED\n");
  return fails ? 1 : 0;
}
