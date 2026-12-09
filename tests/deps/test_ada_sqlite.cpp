/*
 * Dependency smoke test: the locally amalgamated SQLite and Ada libraries are
 * usable from the target toolchain.
 */
#include <cstdio>
#include <cstring>
#include <string>

#include <ada.h>
#include <sqlite3.h>

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    std::printf("ok - %s\n", what);
  } else {
    std::printf("not ok - %s\n", what);
    failures++;
  }
}

static void test_ada() {
  auto url = ada::parse<ada::url_aggregator>("https://example.com/a/b?q=1#frag");
  check(url.has_value(), "ada parsed an absolute URL");
  if (!url.has_value()) {
    return;
  }
  check(url->get_protocol() == "https:", "ada protocol");
  check(url->get_hostname() == "example.com", "ada hostname");
  check(url->get_pathname() == "/a/b", "ada pathname");
  check(url->get_search() == "?q=1", "ada search");
  check(url->get_hash() == "#frag", "ada fragment");

  auto relative = ada::parse<ada::url_aggregator>("/x", &url.value());
  check(relative.has_value() && relative->get_href() == "https://example.com/x",
        "ada resolved a relative reference");
}

static void test_sqlite() {
  sqlite3 *db = nullptr;
  check(sqlite3_open(":memory:", &db) == SQLITE_OK, "sqlite opened an in-memory database");
  if (db == nullptr) {
    return;
  }
  const char *ddl = "CREATE TABLE t(id INTEGER PRIMARY KEY, name TEXT);"
                    "INSERT INTO t(name) VALUES('jsruntime');";
  char *error = nullptr;
  check(sqlite3_exec(db, ddl, nullptr, nullptr, &error) == SQLITE_OK,
        "sqlite executed DDL/DML");
  if (error != nullptr) {
    sqlite3_free(error);
  }

  sqlite3_stmt *stmt = nullptr;
  check(sqlite3_prepare_v2(db, "SELECT id, name FROM t", -1, &stmt, nullptr) ==
            SQLITE_OK,
        "sqlite prepared a query");
  check(sqlite3_step(stmt) == SQLITE_ROW, "sqlite returned a row");
  check(sqlite3_column_int(stmt, 0) == 1, "sqlite integer column");
  const unsigned char *name = sqlite3_column_text(stmt, 1);
  check(name != nullptr && std::strcmp(reinterpret_cast<const char *>(name),
                                      "jsruntime") == 0,
        "sqlite text column");
  sqlite3_finalize(stmt);
  check(sqlite3_close(db) == SQLITE_OK, "sqlite closed the database");
}

int main() {
  test_ada();
  test_sqlite();
  if (failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("all dependency tests passed\n");
  return 0;
}
