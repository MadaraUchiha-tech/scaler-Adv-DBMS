#include "engine.h"
#include <fstream>
#include <iostream>

using namespace minidb;

static std::string trim(const std::string &s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n;");
  return s.substr(a, b - a + 1);
}

static void run(Database &db, const std::string &raw) {
  std::string line = trim(raw);
  if (line.empty() || line.rfind("--", 0) == 0) return;
  if (line == ".tables") {
    for (auto &t : db.table_names()) std::cout << "  " << t << "\n";
    return;
  }
  bool explain = false;
  if (line.size() >= 8 && (line.substr(0, 7) == "EXPLAIN" || line.substr(0, 7) == "explain")) {
    explain = true; line = trim(line.substr(7));
  }
  Result r = db.execute(line);
  if (!r.ok) { std::cout << r.msg << "\n"; return; }
  if (r.query) {
    if (explain) { std::cout << r.plan << "\n"; return; }
    std::cout << format(r) << "(" << r.rows.size() << " row(s))\n";
  } else {
    std::cout << r.msg << "\n";
  }
}

int main(int argc, char **argv) {
  std::string db_path = "minidb", script;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--db" && i + 1 < argc) db_path = argv[++i];
    else if (a == "-f" && i + 1 < argc) script = argv[++i];
  }
  Database db(db_path);
  auto rc = db.recovery();
  std::cerr << "[recovery] tables=" << rc.tables << " committed=" << rc.committed
            << " redone=" << rc.redone << " rolled_back=" << rc.rolled_back << "\n";

  if (!script.empty()) {
    std::ifstream in(script); std::string l;
    while (std::getline(in, l)) run(db, l);
    return 0;
  }
  std::cout << "MiniDB :: Team AnimeLovers :: SQL, .tables, Ctrl-D to exit\n";
  std::string l;
  while (std::cout << "minidb> " << std::flush, std::getline(std::cin, l)) run(db, l);
  std::cout << "\nbye\n";
  return 0;
}
