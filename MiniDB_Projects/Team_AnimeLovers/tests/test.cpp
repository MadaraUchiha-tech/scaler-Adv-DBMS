// test.cpp — Self-contained test suite for MiniDB.
// Runs without any test framework: each test is a function that calls CHECK().
// Output: "N checks, M failures" at the end.
#include "engine.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using minidb::Database;
using minidb::Result;

// ── Test harness ──────────────────────────────────────────────────────────────
static int g_checks = 0, g_failures = 0;

#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(cond)) {                                                   \
            g_failures++;                                                \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] "\
                      << msg << '\n';                                    \
        }                                                                \
    } while (false)

static Database fresh(const std::string& name) {
    std::string base = "/tmp/minidb_test_" + name;
    fs::remove(base + ".db");
    fs::remove(base + ".wal");
    return Database(base);
}

// ── 1. Storage layer ──────────────────────────────────────────────────────────
static void test_storage() {
    auto db = fresh("storage");
    db.execute("CREATE TABLE s (id INT PRIMARY KEY, val VARCHAR)");
    db.execute("INSERT INTO s VALUES (1, 'hello')");
    db.execute("INSERT INTO s VALUES (2, 'world')");
    auto r = db.execute("SELECT * FROM s");
    CHECK(r.ok, "storage: select ok");
    CHECK(r.rows.size() == 2, "storage: 2 rows");
    CHECK(r.rows[0][0].as_int() == 1, "storage: row 0 id = 1");
    CHECK(r.rows[1][1].as_str() == "world", "storage: row 1 val");
}

// ── 2. B+ Tree (via queries) ──────────────────────────────────────────────────
static void test_bplustree() {
    auto db = fresh("btree");
    db.execute("CREATE TABLE bt (id INT PRIMARY KEY, name VARCHAR)");

    // Insert enough rows to force node splits (order = 32, need > 32).
    for (int i = 1; i <= 100; i++) {
        db.execute("INSERT INTO bt VALUES (" + std::to_string(i) +
                   ", 'name" + std::to_string(i) + "')");
    }

    // Point lookup via index.
    auto r = db.execute("SELECT * FROM bt WHERE id = 50");
    CHECK(r.ok, "btree: select ok");
    CHECK(r.rows.size() == 1, "btree: found exactly 1 row");
    CHECK(r.rows[0][0].as_int() == 50, "btree: pk correct");
    CHECK(r.rows[0][1].as_str() == "name50", "btree: value correct");

    // Delete then confirm gone.
    db.execute("DELETE FROM bt WHERE id = 50");
    r = db.execute("SELECT * FROM bt WHERE id = 50");
    CHECK(r.rows.empty(), "btree: row removed after delete");
}

// ── 3. SQL parser edge cases ──────────────────────────────────────────────────
static void test_parser() {
    auto db = fresh("parser");
    db.execute("CREATE TABLE p (id INT PRIMARY KEY, age INT, name VARCHAR)");

    // Multiple WHERE conditions.
    db.execute("INSERT INTO p VALUES (1, 25, 'alice')");
    db.execute("INSERT INTO p VALUES (2, 30, 'bob')");
    db.execute("INSERT INTO p VALUES (3, 25, 'carol')");

    auto r = db.execute("SELECT name FROM p WHERE age = 25");
    CHECK(r.rows.size() == 2, "parser: two rows match age=25");

    // EXPLAIN shows plan.
    r = db.execute("EXPLAIN SELECT * FROM p WHERE id = 1");
    CHECK(r.ok, "parser: explain ok");
    CHECK(!r.msg.empty(), "parser: explain produces output");
}

// ── 4. JOIN ───────────────────────────────────────────────────────────────────
static void test_join() {
    auto db = fresh("join");
    db.execute("CREATE TABLE orders (id INT PRIMARY KEY, cust_id INT)");
    db.execute("CREATE TABLE customers (id INT PRIMARY KEY, name VARCHAR)");
    db.execute("INSERT INTO customers VALUES (1, 'alice')");
    db.execute("INSERT INTO customers VALUES (2, 'bob')");
    db.execute("INSERT INTO orders VALUES (100, 1)");
    db.execute("INSERT INTO orders VALUES (101, 2)");
    db.execute("INSERT INTO orders VALUES (102, 1)");

    // Alice has 2 orders, bob has 1.
    auto r = db.execute(
        "SELECT * FROM orders JOIN customers ON orders.cust_id = customers.id");
    CHECK(r.ok, "join: ok");
    CHECK(r.rows.size() == 3, "join: 3 joined rows");
}

// ── 5. Transactions and 2PL ───────────────────────────────────────────────────
static void test_transactions() {
    auto db = fresh("txn");
    db.execute("CREATE TABLE acct (id INT PRIMARY KEY, bal INT)");
    db.execute("INSERT INTO acct VALUES (1, 1000)");
    db.execute("INSERT INTO acct VALUES (2, 500)");

    // Begin a transaction, insert a row, then abort — row must vanish.
    db.execute("BEGIN");
    db.execute("INSERT INTO acct VALUES (3, 200)");
    db.execute("ABORT");

    auto r = db.execute("SELECT * FROM acct WHERE id = 3");
    CHECK(r.rows.empty(), "txn: aborted insert not visible");

    // Commit path.
    db.execute("BEGIN");
    db.execute("INSERT INTO acct VALUES (4, 750)");
    db.execute("COMMIT");
    r = db.execute("SELECT * FROM acct WHERE id = 4");
    CHECK(r.rows.size() == 1, "txn: committed insert visible");
    CHECK(r.rows[0][1].as_int() == 750, "txn: committed value correct");
}

// ── 6. WAL crash recovery ─────────────────────────────────────────────────────
static void test_recovery() {
    std::string base = "/tmp/minidb_test_recovery";
    fs::remove(base + ".db");
    fs::remove(base + ".wal");

    // First session: insert committed rows, then "crash" (don't commit txn 2).
    {
        Database db(base);
        db.execute("CREATE TABLE rec (id INT PRIMARY KEY, val VARCHAR)");
        db.execute("BEGIN");
        db.execute("INSERT INTO rec VALUES (1, 'committed')");
        db.execute("COMMIT");
        // Simulate crash: session ends without committing this insert.
        db.execute("BEGIN");
        db.execute("INSERT INTO rec VALUES (2, 'lost')");
        // No COMMIT — process "crashes" here.
    }

    // Second session: recovery should replay only the committed transaction.
    {
        Database db(base);
        auto r = db.execute("SELECT * FROM rec");
        CHECK(r.ok, "recovery: select ok");
        CHECK(r.rows.size() == 1, "recovery: only 1 row survived");
        CHECK(r.rows[0][0].as_int() == 1, "recovery: committed row present");

        // Confirm the uncommitted row is gone.
        r = db.execute("SELECT * FROM rec WHERE id = 2");
        CHECK(r.rows.empty(), "recovery: uncommitted row absent");
    }
}

// ── 7. Optimizer plan selection ───────────────────────────────────────────────
static void test_optimizer() {
    auto db = fresh("opt");
    db.execute("CREATE TABLE opt (id INT PRIMARY KEY, x INT)");
    for (int i = 1; i <= 50; i++)
        db.execute("INSERT INTO opt VALUES (" + std::to_string(i) +
                   ", " + std::to_string(i * 10) + ")");

    // Point lookup on PK → should choose index scan.
    auto r = db.execute("EXPLAIN SELECT * FROM opt WHERE id = 25");
    CHECK(r.ok, "optimizer: explain ok");
    CHECK(r.msg.find("IndexScan") != std::string::npos,
          "optimizer: PK equality → IndexScan");

    // Non-PK predicate → should fall back to SeqScan.
    r = db.execute("EXPLAIN SELECT * FROM opt WHERE x = 250");
    CHECK(r.msg.find("SeqScan") != std::string::npos,
          "optimizer: non-PK predicate → SeqScan");
}

// ── Main ──────────────────────────────────────────────────────────────────────
int main() {
    test_storage();
    test_bplustree();
    test_parser();
    test_join();
    test_transactions();
    test_recovery();
    test_optimizer();

    std::cout << g_checks << " checks, " << g_failures << " failures\n";
    if (g_failures == 0) std::cout << "ALL TESTS PASSED\n";
    return g_failures == 0 ? 0 : 1;
}
