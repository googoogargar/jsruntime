/*
 * node:sqlite tests: synchronous CRUD, parameters/blobs, errors and the
 * asynchronous thread-pool helpers.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "context.h"
#include "internal/module_system.h"
#include "jsrt/loop.h"
#include "quickjs.h"

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

static void write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fputs(content, file);
  fclose(file);
}

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__sqliteResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { DatabaseSync } = require('node:sqlite');\n"
    "check('exports', typeof DatabaseSync === 'function');\n"
    "const db = new DatabaseSync(':memory:');\n"
    "check('database open', db.isOpen === true);\n"
    "db.exec('CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT, score REAL, data BLOB)');\n"
    "const insert = db.prepare('INSERT INTO t (name, score, data) VALUES (?, ?, ?)');\n"
    "const first = insert.run('alice', 1.5, Buffer.from([1, 2, 3]));\n"
    "check('run changes/lastInsertRowid', first.changes === 1 && first.lastInsertRowid === 1);\n"
    "insert.run('bob', 2.5, Buffer.from([4]));\n"
    "const rows = db.prepare('SELECT * FROM t ORDER BY id').all();\n"
    "check('all rows', rows.length === 2 && rows[0].name === 'alice' && rows[0].score === 1.5 && rows[0].id === 1);\n"
    "check('blob is Uint8Array', rows[0].data instanceof Uint8Array && rows[0].data.length === 3 && rows[0].data[0] === 1);\n"
    "const single = db.prepare('SELECT name FROM t WHERE id = ?').get(2);\n"
    "check('get row', single !== null && single.name === 'bob');\n"
    "check('get miss returns null', db.prepare('SELECT * FROM t WHERE id = ?').get(99) === null);\n"
    "const columnStatement = db.prepare('SELECT id AS ident, name FROM t');\n"
    "const columnInfo = columnStatement.columns();\n"
    "check('StatementSync.columns', columnInfo.length === 2 && columnInfo[0].name === 'ident' && columnInfo[0].column === 0);\n"
    "check('StatementSync.expandedSQL', typeof columnStatement.expandedSQL === 'string' && columnStatement.expandedSQL.indexOf('SELECT') !== -1);\n"
    "check('StatementSync.sourceSQL', columnStatement.sourceSQL === 'SELECT id AS ident, name FROM t');\n"
    "check('StatementSync options', columnStatement.setReadBigInts(true) === columnStatement && columnStatement.setAllowBareNamedParameters(false) === columnStatement);\n"
    "const iteratedRows = [];\n"
    "for (const row of db.prepare('SELECT name FROM t ORDER BY id').iterate()) { iteratedRows.push(row.name); }\n"
    "check('StatementSync.iterate', iteratedRows.length >= 2);\n"
    "check('DatabaseSync.location', db.location() === ':memory:');\n"

    "check('DatabaseSync.isTransaction', db.isTransaction === false);\n"
    "db.exec('BEGIN');\n"
    "check('isTransaction after BEGIN', db.isTransaction === true);\n"
    "db.exec('ROLLBACK');\n"
    "const count = db.prepare('SELECT COUNT(*) AS c FROM t WHERE name LIKE ?').get('a%');\n"
    "check('column alias', count.c === 1);\n"
    "let execError = null;\n"
    "try { db.exec('NOT SQL'); } catch (error) { execError = error; }\n"
    "check('syntax error', execError !== null && execError.code === 'ERR_SQLITE_ERROR');\n"
    "let prepareError = null;\n"
    "try { db.prepare('SELECT * FROM missing_table'); } catch (error) { prepareError = error; }\n"
    "check('prepare error', prepareError !== null && prepareError.code === 'ERR_SQLITE_ERROR');\n"
    "const statement = db.prepare('SELECT * FROM t');\n"
    "check('statement sql', statement.sql === 'SELECT * FROM t');\n"
    "statement.close();\n"
    "check('statement close', true);\n"
    "const watchdog = setTimeout(() => { globalThis.__sqliteTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const asyncDb = new DatabaseSync(':memory:');\n"
    "    await asyncDb.execAsync('CREATE TABLE n (v INTEGER)');\n"
    "    await asyncDb.runAsync('INSERT INTO n (v) VALUES (?)', [7]);\n"
    "    const asyncRows = await asyncDb.allAsync('SELECT v FROM n');\n"
    "    check('async all', asyncRows.length === 1 && asyncRows[0].v === 7);\n"
    "    const asyncOne = await asyncDb.getAsync('SELECT v FROM n WHERE v = ?', [7]);\n"
    "    check('async get', asyncOne !== null && asyncOne.v === 7);\n"
    "    const backupPath = 'sqlite-backup.db';\n"
    "    await db.backup(backupPath);\n"
    "    const backupDb = new DatabaseSync(backupPath);\n"
    "    check('DatabaseSync.backup', backupDb.prepare('SELECT COUNT(*) AS c FROM t').get().c === 2);\n"
    "    db.function('add2', { deterministic: true }, (a, b) => a + b);\n"
    "    check('DatabaseSync.function', db.prepare('SELECT add2(20, 22) AS v').get().v === 42);\n"
    "    db.aggregate('totalScore', { start: 0, step: (total, value) => total + value, result: (total) => total });\n"
    "    check('DatabaseSync.aggregate', db.prepare('SELECT totalScore(score) AS v FROM t').get().v === 4);\n"
    "    backupDb.close();\n"
    "    const asyncRun = await asyncDb.runAsync('INSERT INTO n (v) VALUES (?)', [8]);\n"
    "    check('async run', asyncRun.changes === 1 && asyncRun.lastInsertRowid === 2);\n"
    "    let asyncError = null;\n"
    "    try { await asyncDb.execAsync('BAD SQL'); } catch (error) { asyncError = error; }\n"
    "    check('async error', asyncError !== null && asyncError.code === 'ERR_SQLITE_ERROR');\n"
    "    const concurrent = await Promise.all(Array.from({ length: 6 }, () => asyncDb.allAsync('SELECT COUNT(*) AS c FROM n')));\n"
    "    check('concurrent async queries', concurrent.every((result) => result[0].c === 2));\n"
    "    asyncDb.close();\n"
    "    check('async database close', asyncDb.isOpen === false);\n"
    "    db.close();\n"
    "    check('database close', db.isOpen === false);\n"
    "    check('no watchdog timeout', globalThis.__sqliteTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - sqlite async crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__sqliteDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-sqlite-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path, main_source);

  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }
  if (chdir(directory) != 0) {
    return 2;
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_module_is_builtin_loaded(context, "node:sqlite"),
        "sqlite starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "sqlite test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:sqlite"),
        "sqlite loaded on demand");
  check(jsrt_context_run(context) == 0, "sqlite test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__sqliteDone");
  check(JS_ToBool(ctx, done) == 1, "async sqlite work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__sqliteResults");
  check(JS_IsArray(ctx, results), "sqlite results collected");
  if (JS_IsArray(ctx, results)) {
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, results, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    for (uint32_t i = 0; i < length; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, results, i);
      const char *text = JS_ToCString(ctx, item);
      if (text != NULL) {
        printf("%s\n", text);
        if (strncmp(text, "not ok", 6) == 0) {
          failures++;
        }
        JS_FreeCString(ctx, text);
      }
      JS_FreeValue(ctx, item);
    }
  }
  JS_FreeValue(ctx, results);
  jsrt_context_free(context);

  if (chdir(original_cwd) != 0) {
    fprintf(stderr, "cannot restore cwd\n");
  }
  char command[4200];
  snprintf(command, sizeof(command), "rm -rf '%s'", directory);
  if (system(command) != 0) {
    fprintf(stderr, "warning: could not remove %s\n", directory);
  }

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all sqlite tests passed\n");
  return 0;
}
