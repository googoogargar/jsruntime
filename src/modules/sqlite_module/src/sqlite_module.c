/*
 * node:sqlite C side.
 *
 * Synchronous statements run on the loop thread; asynchronous exec/run/get/all
 * tasks are submitted to the general 2-thread pool (SQLite connections are
 * opened with SQLITE_OPEN_FULLMUTEX so sync and worker calls serialize).
 */
#define _GNU_SOURCE
#include "sqlite_module/module.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sqlite3.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_sqlite_module_qbc[];
extern const uint32_t jsrt_sqlite_module_qbc_size;

typedef enum {
  kOpExec,
  kOpRun,
  kOpGet,
  kOpAll,
} sqlite_op_t;

typedef enum {
  kParamNull,
  kParamInt,
  kParamDouble,
  kParamText,
  kParamBlob,
} param_type_t;

typedef struct {
  param_type_t type;
  int64_t integer;
  double real;
  char *text;
  size_t length;
  unsigned char *blob;
} sqlite_param_t;

typedef struct {
  int type; /* 0 null, 1 int, 2 double, 3 text, 4 blob */
  int64_t integer;
  double real;
  char *text;
  size_t length;
  unsigned char *blob;
} sqlite_cell_t;

typedef struct {
  char **names;
  size_t column_count;
  sqlite_cell_t *cells; /* row-major */
  size_t row_count;
} sqlite_rows_t;

typedef struct {
  uint64_t id;
  sqlite3 *db;
  jsrt_context_t *context;
} sqlite_db_t;

typedef struct {
  uint64_t id;
  sqlite3_stmt *stmt;
  sqlite_db_t *db;
} sqlite_stmt_t;

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  sqlite_op_t op;
  sqlite3 *db;
  char *sql;
  sqlite_param_t *params;
  size_t param_count;
  int error;
  char *error_message;
  sqlite_rows_t rows;
  int64_t changes;
  int64_t last_insert_id;
} sqlite_task_t;

static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static sqlite_db_t **databases;
static size_t database_count;
static size_t database_cap;
static sqlite_stmt_t **statements;
static size_t statement_count;
static size_t statement_cap;
static uint64_t next_id;

typedef struct sqlite_function_binding {
  jsrt_context_t *context;
  JSValue callback;
  bool use_bigint;
  char *name;
} sqlite_function_binding;

static void sqlite_function_destructor(void *opaque) {
  sqlite_function_binding *binding = opaque;
  if (binding == NULL) {
    return;
  }
  JSContext *ctx = jsrt_context_js(binding->context);
  if (ctx != NULL) {
    JS_FreeValue(ctx, binding->callback);
  }
  free(binding->name);
  free(binding);
}

static void sqlite_function_callback(sqlite3_context *context, int argc,
                                     sqlite3_value **argv) {
  sqlite_function_binding *binding = sqlite3_user_data(context);
  if (binding == NULL) {
    sqlite3_result_error(context, "missing SQLite function binding", -1);
    return;
  }
  JSContext *ctx = jsrt_context_js(binding->context);
  if (ctx == NULL) {
    sqlite3_result_error(context, "runtime is gone", -1);
    return;
  }
  JSValue arguments[16];
  int count = argc > 16 ? 16 : argc;
  for (int i = 0; i < count; i++) {
    switch (sqlite3_value_type(argv[i])) {
      case SQLITE_INTEGER:
        arguments[i] = binding->use_bigint
          ? JS_NewBigInt64(ctx, sqlite3_value_int64(argv[i]))
          : JS_NewInt64(ctx, sqlite3_value_int64(argv[i]));
        break;
      case SQLITE_FLOAT:
        arguments[i] = JS_NewFloat64(ctx, sqlite3_value_double(argv[i]));
        break;
      case SQLITE_TEXT: {
        const unsigned char *text = sqlite3_value_text(argv[i]);
        int length = sqlite3_value_bytes(argv[i]);
        arguments[i] = JS_NewStringLen(ctx, (const char *)(text != NULL ? text : (const unsigned char *)""),
                                       text != NULL ? (size_t)length : 0);
        break;
      }
      case SQLITE_BLOB: {
        const void *blob = sqlite3_value_blob(argv[i]);
        int length = sqlite3_value_bytes(argv[i]);
        arguments[i] = JS_NewArrayBufferCopy(ctx, blob, (size_t)length);
        break;
      }
      default:
        arguments[i] = JS_NULL;
        break;
    }
  }
  JSValue result = JS_Call(ctx, binding->callback, JS_UNDEFINED, count, arguments);
  for (int i = 0; i < count; i++) {
    JS_FreeValue(ctx, arguments[i]);
  }
  if (JS_IsException(result)) {
    JSValue exception = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exception);
    sqlite3_result_error(context, message != NULL ? message : "SQLite function failed", -1);
    if (message != NULL) {
      JS_FreeCString(ctx, message);
    }
    JS_FreeValue(ctx, exception);
    return;
  }
  if (JS_IsNull(result) || JS_IsUndefined(result)) {
    sqlite3_result_null(context);
  } else if (JS_IsBool(result)) {
    sqlite3_result_int(context, JS_ToBool(ctx, result) != 0);
  } else if (JS_IsBigInt(ctx, result)) {
    int64_t value = 0;
    JS_ToBigInt64(ctx, &value, result);
    sqlite3_result_int64(context, value);
  } else if (JS_IsNumber(result)) {
    double value = 0;
    JS_ToFloat64(ctx, &value, result);
    if (value == (double)(int64_t)value) {
      sqlite3_result_int64(context, (int64_t)value);
    } else {
      sqlite3_result_double(context, value);
    }
  } else if (JS_IsString(result)) {
    size_t length = 0;
    const char *text = JS_ToCStringLen(ctx, &length, result);
    if (text != NULL) {
      sqlite3_result_text(context, text, (int)length, SQLITE_TRANSIENT);
      JS_FreeCString(ctx, text);
    } else {
      sqlite3_result_error(context, "unable to convert SQLite function result", -1);
    }
  } else if (JS_IsObject(result)) {
    size_t length = 0;
    uint8_t *bytes = JS_GetArrayBuffer(ctx, &length, result);
    if (bytes != NULL) {
      sqlite3_result_blob(context, bytes, (int)length, SQLITE_TRANSIENT);
    } else {
      JS_FreeValue(ctx, JS_GetException(ctx));
      sqlite3_result_error(context, "unsupported SQLite function result", -1);
    }
  } else {
    sqlite3_result_error(context, "unsupported SQLite function result", -1);
  }
  JS_FreeValue(ctx, result);
}

typedef struct sqlite_aggregate_binding {
  jsrt_context_t *context;
  JSValue start;
  JSValue step;
  JSValue result;
  bool has_start;
  bool use_bigint;
  char *name;
} sqlite_aggregate_binding;

typedef struct sqlite_aggregate_state {
  sqlite_aggregate_binding *binding;
  JSValue accumulator;
} sqlite_aggregate_state;

static JSValue sqlite_value_to_js(JSContext *ctx, sqlite3_value *value,
                                  bool use_bigint) {
  switch (sqlite3_value_type(value)) {
    case SQLITE_INTEGER:
      return use_bigint ? JS_NewBigInt64(ctx, sqlite3_value_int64(value))
                        : JS_NewInt64(ctx, sqlite3_value_int64(value));
    case SQLITE_FLOAT:
      return JS_NewFloat64(ctx, sqlite3_value_double(value));
    case SQLITE_TEXT: {
      const unsigned char *text = sqlite3_value_text(value);
      int length = sqlite3_value_bytes(value);
      return JS_NewStringLen(
          ctx, (const char *)(text != NULL ? text : (const unsigned char *)""),
          text != NULL ? (size_t)length : 0);
    }
    case SQLITE_BLOB: {
      const void *blob = sqlite3_value_blob(value);
      int length = sqlite3_value_bytes(value);
      return JS_NewArrayBufferCopy(ctx, blob, (size_t)length);
    }
    default:
      return JS_NULL;
  }
}

static void sqlite_result_from_js(JSContext *ctx, sqlite3_context *context,
                                  JSValue result) {
  if (JS_IsNull(result) || JS_IsUndefined(result)) {
    sqlite3_result_null(context);
  } else if (JS_IsBool(result)) {
    sqlite3_result_int(context, JS_ToBool(ctx, result) != 0);
  } else if (JS_IsBigInt(ctx, result)) {
    int64_t value = 0;
    JS_ToBigInt64(ctx, &value, result);
    sqlite3_result_int64(context, value);
  } else if (JS_IsNumber(result)) {
    double value = 0;
    JS_ToFloat64(ctx, &value, result);
    if (value == (double)(int64_t)value) {
      sqlite3_result_int64(context, (int64_t)value);
    } else {
      sqlite3_result_double(context, value);
    }
  } else if (JS_IsString(result)) {
    size_t length = 0;
    const char *text = JS_ToCStringLen(ctx, &length, result);
    if (text != NULL) {
      sqlite3_result_text(context, text, (int)length, SQLITE_TRANSIENT);
      JS_FreeCString(ctx, text);
    } else {
      sqlite3_result_error(context, "unable to convert SQLite result", -1);
    }
  } else if (JS_IsObject(result)) {
    size_t length = 0;
    uint8_t *bytes = JS_GetArrayBuffer(ctx, &length, result);
    if (bytes != NULL) {
      sqlite3_result_blob(context, bytes, (int)length, SQLITE_TRANSIENT);
    } else {
      JS_FreeValue(ctx, JS_GetException(ctx));
      sqlite3_result_error(context, "unsupported SQLite result", -1);
    }
  } else {
    sqlite3_result_error(context, "unsupported SQLite result", -1);
  }
}

static void sqlite_aggregate_destructor(void *opaque) {
  sqlite_aggregate_binding *binding = opaque;
  if (binding == NULL) {
    return;
  }
  JSContext *ctx = jsrt_context_js(binding->context);
  if (ctx != NULL) {
    JS_FreeValue(ctx, binding->start);
    JS_FreeValue(ctx, binding->step);
    JS_FreeValue(ctx, binding->result);
  }
  free(binding->name);
  free(binding);
}

static void sqlite_aggregate_step(sqlite3_context *context, int argc,
                                  sqlite3_value **argv) {
  sqlite_aggregate_binding *binding = sqlite3_user_data(context);
  sqlite_aggregate_state *state =
      sqlite3_aggregate_context(context, sizeof(*state));
  if (binding == NULL || state == NULL) {
    sqlite3_result_error(context, "missing SQLite aggregate binding", -1);
    return;
  }
  JSContext *ctx = jsrt_context_js(binding->context);
  if (ctx == NULL) {
    sqlite3_result_error(context, "runtime is gone", -1);
    return;
  }
  state->binding = binding;
  if (JS_IsUndefined(state->accumulator)) {
    state->accumulator = binding->has_start ? JS_DupValue(ctx, binding->start)
                                            : JS_UNDEFINED;
  }
  JSValue arguments[17];
  arguments[0] = JS_DupValue(ctx, state->accumulator);
  int count = argc > 16 ? 16 : argc;
  for (int i = 0; i < count; i++) {
    arguments[i + 1] = sqlite_value_to_js(ctx, argv[i], binding->use_bigint);
  }
  JSValue next = JS_Call(ctx, binding->step, JS_UNDEFINED, count + 1, arguments);
  for (int i = 0; i <= count; i++) {
    JS_FreeValue(ctx, arguments[i]);
  }
  if (JS_IsException(next)) {
    JSValue exception = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exception);
    sqlite3_result_error(context, message != NULL ? message : "SQLite aggregate failed", -1);
    if (message != NULL) {
      JS_FreeCString(ctx, message);
    }
    JS_FreeValue(ctx, exception);
    return;
  }
  JS_FreeValue(ctx, state->accumulator);
  state->accumulator = next;
}

static void sqlite_aggregate_final(sqlite3_context *context) {
  sqlite_aggregate_state *state = sqlite3_aggregate_context(context, 0);
  if (state == NULL || state->binding == NULL) {
    sqlite3_result_null(context);
    return;
  }
  sqlite_aggregate_binding *binding = state->binding;
  JSContext *ctx = jsrt_context_js(binding->context);
  if (ctx == NULL) {
    sqlite3_result_error(context, "runtime is gone", -1);
    return;
  }
  JSValue argument = JS_DupValue(ctx, state->accumulator);
  JSValue result = JS_Call(ctx, binding->result, JS_UNDEFINED, 1, &argument);
  JS_FreeValue(ctx, argument);
  if (JS_IsException(result)) {
    JSValue exception = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exception);
    sqlite3_result_error(context, message != NULL ? message : "SQLite aggregate failed", -1);
    if (message != NULL) {
      JS_FreeCString(ctx, message);
    }
    JS_FreeValue(ctx, exception);
  } else {
    sqlite_result_from_js(ctx, context, result);
  }
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, state->accumulator);
  state->accumulator = JS_UNDEFINED;
}

static sqlite_db_t *find_database(uint64_t id) {
  for (size_t i = 0; i < database_count; i++) {
    if (databases[i]->id == id) {
      return databases[i];
    }
  }
  return NULL;
}

static sqlite_stmt_t *find_statement(uint64_t id) {
  for (size_t i = 0; i < statement_count; i++) {
    if (statements[i]->id == id) {
      return statements[i];
    }
  }
  return NULL;
}

static void register_database(sqlite_db_t *db) {
  pthread_mutex_lock(&registry_lock);
  if (database_count == database_cap) {
    size_t cap = database_cap != 0 ? database_cap * 2 : 8;
    sqlite_db_t **grown = realloc(databases, cap * sizeof(*grown));
    if (grown != NULL) {
      databases = grown;
      database_cap = cap;
    }
  }
  if (database_count < database_cap) {
    databases[database_count++] = db;
  }
  pthread_mutex_unlock(&registry_lock);
}

static void register_statement(sqlite_stmt_t *stmt) {
  pthread_mutex_lock(&registry_lock);
  if (statement_count == statement_cap) {
    size_t cap = statement_cap != 0 ? statement_cap * 2 : 16;
    sqlite_stmt_t **grown = realloc(statements, cap * sizeof(*grown));
    if (grown != NULL) {
      statements = grown;
      statement_cap = cap;
    }
  }
  if (statement_count < statement_cap) {
    statements[statement_count++] = stmt;
  }
  pthread_mutex_unlock(&registry_lock);
}

static void unregister_statement(sqlite_stmt_t *stmt) {
  pthread_mutex_lock(&registry_lock);
  for (size_t i = 0; i < statement_count; i++) {
    if (statements[i] == stmt) {
      statements[i] = statements[--statement_count];
      break;
    }
  }
  pthread_mutex_unlock(&registry_lock);
}

static void free_rows(sqlite_rows_t *rows) {
  if (rows->names != NULL) {
    for (size_t i = 0; i < rows->column_count; i++) {
      free(rows->names[i]);
    }
    free(rows->names);
  }
  if (rows->cells != NULL) {
    for (size_t i = 0; i < rows->row_count * rows->column_count; i++) {
      free(rows->cells[i].text);
      free(rows->cells[i].blob);
    }
    free(rows->cells);
  }
  memset(rows, 0, sizeof(*rows));
}

static void free_params(sqlite_task_t *task) {
  for (size_t i = 0; i < task->param_count; i++) {
    free(task->params[i].text);
    free(task->params[i].blob);
  }
  free(task->params);
  task->params = NULL;
  task->param_count = 0;
}

static JSValue sqlite_error(JSContext *ctx, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "sqlite error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code",
                            JS_NewString(ctx, "ERR_SQLITE_ERROR"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static JSValue sqlite_error_value(JSContext *ctx, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "sqlite error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code",
                            JS_NewString(ctx, "ERR_SQLITE_ERROR"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return error;
}

/* ------------------------------------------------------------------------- */
/* Parameter and row conversion                                              */
/* ------------------------------------------------------------------------- */

static int parse_params(JSContext *ctx, JSValueConst array, sqlite_param_t **out,
                        size_t *out_count) {
  if (!JS_IsArray(ctx, array)) {
    return -1;
  }
  uint32_t length = 0;
  JSValue length_value = JS_GetPropertyStr(ctx, array, "length");
  JS_ToUint32(ctx, &length, length_value);
  JS_FreeValue(ctx, length_value);
  sqlite_param_t *params = calloc(length != 0 ? length : 1, sizeof(*params));
  if (params == NULL) {
    return -1;
  }
  for (uint32_t i = 0; i < length; i++) {
    JSValue value = JS_GetPropertyUint32(ctx, array, i);
    if (JS_IsNull(value) || JS_IsUndefined(value)) {
      params[i].type = kParamNull;
    } else if (JS_IsBool(value)) {
      params[i].type = kParamInt;
      params[i].integer = JS_ToBool(ctx, value) ? 1 : 0;
    } else if (JS_IsNumber(value)) {
      double number = 0;
      JS_ToFloat64(ctx, &number, value);
      if (number == (double)(int64_t)number) {
        params[i].type = kParamInt;
        params[i].integer = (int64_t)number;
      } else {
        params[i].type = kParamDouble;
        params[i].real = number;
      }
    } else if (JS_IsBigInt(ctx, value)) {
      int64_t integer = 0;
      JS_ToBigInt64(ctx, &integer, value);
      params[i].type = kParamInt;
      params[i].integer = integer;
    } else if (JS_IsString(value)) {
      size_t length_text = 0;
      const char *text = JS_ToCStringLen(ctx, &length_text, value);
      if (text == NULL) {
        JS_FreeValue(ctx, value);
        free(params);
        return -1;
      }
      params[i].type = kParamText;
      params[i].text = strndup(text, length_text);
      params[i].length = length_text;
      JS_FreeCString(ctx, text);
    } else {
      size_t offset = 0;
      size_t bytes = 0;
      size_t element = 0;
      JSValue buffer = JS_GetTypedArrayBuffer(ctx, value, &offset, &bytes, &element);
      if (!JS_IsException(buffer)) {
        size_t total = 0;
        uint8_t *base = JS_GetArrayBuffer(ctx, &total, buffer);
        JS_FreeValue(ctx, buffer);
        if (base == NULL) {
          JS_FreeValue(ctx, value);
          free(params);
          return -1;
        }
        params[i].type = kParamBlob;
        params[i].blob = malloc(bytes != 0 ? bytes : 1);
        if (params[i].blob == NULL) {
          JS_FreeValue(ctx, value);
          free(params);
          return -1;
        }
        memcpy(params[i].blob, base + offset, bytes);
        params[i].length = bytes;
      } else {
        JS_FreeValue(ctx, buffer);
        JS_FreeValue(ctx, value);
        free(params);
        return -1;
      }
    }
    JS_FreeValue(ctx, value);
  }
  *out = params;
  *out_count = length;
  return 0;
}

static int bind_params(sqlite3_stmt *stmt, sqlite_param_t *params, size_t count) {
  for (size_t i = 0; i < count; i++) {
    sqlite_param_t *param = &params[i];
    int index = (int)i + 1;
    switch (param->type) {
      case kParamNull:
        sqlite3_bind_null(stmt, index);
        break;
      case kParamInt:
        sqlite3_bind_int64(stmt, index, param->integer);
        break;
      case kParamDouble:
        sqlite3_bind_double(stmt, index, param->real);
        break;
      case kParamText:
        sqlite3_bind_text(stmt, index, param->text != NULL ? param->text : "",
                          (int)param->length, SQLITE_TRANSIENT);
        break;
      case kParamBlob:
        sqlite3_bind_blob(stmt, index,
                          param->blob != NULL ? param->blob : (const unsigned char *)"",
                          (int)param->length, SQLITE_TRANSIENT);
        break;
    }
  }
  return 0;
}

static int append_cell(sqlite_rows_t *rows, sqlite3_stmt *stmt, int column,
                       size_t row, size_t column_count) {
  sqlite_cell_t *cell = &rows->cells[row * column_count + column];
  int type = sqlite3_column_type(stmt, column);
  switch (type) {
    case SQLITE_INTEGER:
      cell->type = 1;
      cell->integer = sqlite3_column_int64(stmt, column);
      break;
    case SQLITE_FLOAT:
      cell->type = 2;
      cell->real = sqlite3_column_double(stmt, column);
      break;
    case SQLITE_TEXT: {
      const unsigned char *text = sqlite3_column_text(stmt, column);
      int length = sqlite3_column_bytes(stmt, column);
      cell->type = 3;
      cell->text = malloc((size_t)(length > 0 ? length : 0) + 1);
      if (cell->text == NULL) {
        return -1;
      }
      if (text != NULL && length > 0) {
        memcpy(cell->text, text, (size_t)length);
      }
      cell->text[length > 0 ? length : 0] = '\0';
      cell->length = (size_t)(length > 0 ? length : 0);
      break;
    }
    case SQLITE_BLOB: {
      const void *blob = sqlite3_column_blob(stmt, column);
      int length = sqlite3_column_bytes(stmt, column);
      cell->type = 4;
      cell->blob = malloc((size_t)(length > 0 ? length : 0) + 1);
      if (cell->blob == NULL) {
        return -1;
      }
      if (blob != NULL && length > 0) {
        memcpy(cell->blob, blob, (size_t)length);
      }
      cell->length = (size_t)(length > 0 ? length : 0);
      break;
    }
    default:
      cell->type = 0;
      break;
  }
  return 0;
}

static int fill_rows(sqlite_rows_t *rows, sqlite3_stmt *stmt, bool only_first) {
  int column_count = sqlite3_column_count(stmt);
  rows->column_count = (size_t)column_count;
  rows->names = calloc((size_t)column_count, sizeof(char *));
  if (rows->names == NULL) {
    return -1;
  }
  for (int i = 0; i < column_count; i++) {
    const char *name = sqlite3_column_name(stmt, i);
    rows->names[i] = strdup(name != NULL ? name : "");
  }
  size_t capacity = 4;
  rows->cells = calloc(capacity * (size_t)column_count, sizeof(sqlite_cell_t));
  if (rows->cells == NULL) {
    return -1;
  }
  for (;;) {
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
      if (rc == SQLITE_DONE) {
        return 0;
      }
      return rc;
    }
    if (rows->row_count == capacity) {
      capacity *= 2;
      sqlite_cell_t *grown = realloc(rows->cells, capacity * (size_t)column_count * sizeof(sqlite_cell_t));
      if (grown == NULL) {
        return -1;
      }
      rows->cells = grown;
      memset(rows->cells + rows->row_count * (size_t)column_count, 0,
             (capacity - rows->row_count) * (size_t)column_count * sizeof(sqlite_cell_t));
    }
    for (int i = 0; i < column_count; i++) {
      if (append_cell(rows, stmt, i, rows->row_count, (size_t)column_count) != 0) {
        return -1;
      }
    }
    rows->row_count++;
    if (only_first) {
      return 0;
    }
  }
}

static JSValue row_to_object(JSContext *ctx, const sqlite_rows_t *rows, size_t r) {
  JSValue object = JS_NewObject(ctx);
  for (size_t c = 0; c < rows->column_count; c++) {
    const sqlite_cell_t *cell = &rows->cells[r * rows->column_count + c];
    JSValue value;
    switch (cell->type) {
      case 1:
        value = JS_NewInt64(ctx, cell->integer);
        break;
      case 2:
        value = JS_NewFloat64(ctx, cell->real);
        break;
      case 3:
        value = JS_NewStringLen(ctx, cell->text != NULL ? cell->text : "", cell->length);
        break;
      case 4:
        value = JS_NewArrayBufferCopy(ctx, cell->blob, cell->length);
        break;
      default:
        value = JS_NULL;
        break;
    }
    JS_SetPropertyStr(ctx, object, rows->names[c] != NULL ? rows->names[c] : "", value);
  }
  return object;
}

static JSValue rows_to_js(JSContext *ctx, const sqlite_rows_t *rows, bool single) {
  if (single) {
    if (rows->row_count == 0) {
      return JS_NULL;
    }
    return row_to_object(ctx, rows, 0);
  }
  JSValue result = JS_NewArray(ctx);
  for (size_t r = 0; r < rows->row_count; r++) {
    JS_SetPropertyUint32(ctx, result, (uint32_t)r, row_to_object(ctx, rows, r));
  }
  return result;
}

/* ------------------------------------------------------------------------- */
/* Worker side                                                               */
/* ------------------------------------------------------------------------- */

static void run_task(sqlite_task_t *task) {
  if (task->op == kOpExec) {
    char *message = NULL;
    int rc = sqlite3_exec(task->db, task->sql, NULL, NULL, &message);
    if (rc != SQLITE_OK) {
      task->error = rc;
      if (message != NULL) {
        task->error_message = strdup(message);
        sqlite3_free(message);
      } else {
        task->error_message = strdup(sqlite3_errmsg(task->db));
      }
    }
    return;
  }
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(task->db, task->sql, -1, &stmt, NULL);
  if (rc != SQLITE_OK) {
    task->error = rc;
    task->error_message = strdup(sqlite3_errmsg(task->db));
    return;
  }
  bind_params(stmt, task->params, task->param_count);
  if (task->op == kOpRun) {
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
      task->error = rc;
      task->error_message = strdup(sqlite3_errmsg(task->db));
    } else {
      task->changes = sqlite3_changes(task->db);
      task->last_insert_id = sqlite3_last_insert_rowid(task->db);
    }
  } else if (task->op == kOpGet) {
    rc = fill_rows(&task->rows, stmt, true);
    if (rc != 0 && rc > 0) {
      task->error = rc;
      task->error_message = strdup(sqlite3_errmsg(task->db));
    }
  } else {
    rc = fill_rows(&task->rows, stmt, false);
    if (rc != 0 && rc > 0) {
      task->error = rc;
      task->error_message = strdup(sqlite3_errmsg(task->db));
    }
  }
  sqlite3_finalize(stmt);
}

static void free_task(JSContext *ctx, sqlite_task_t *task) {
  free(task->sql);
  free_params(task);
  free_rows(&task->rows);
  free(task->error_message);
  if (!JS_IsUndefined(task->resolve)) {
    JS_FreeValue(ctx, task->resolve);
  }
  if (!JS_IsUndefined(task->reject)) {
    JS_FreeValue(ctx, task->reject);
  }
  free(task);
}

static void task_after(void *arg, int status) {
  sqlite_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK && task->error == 0) {
    task->error = -1;
    task->error_message = strdup("sqlite worker cancelled");
  }
  if (task->error != 0) {
    JSValue error = sqlite_error_value(ctx, task->error_message);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result;
    if (task->op == kOpExec) {
      result = JS_UNDEFINED;
    } else if (task->op == kOpRun) {
      result = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, result, "changes", JS_NewInt64(ctx, task->changes));
      JS_SetPropertyStr(ctx, result, "lastInsertRowid", JS_NewInt64(ctx, task->last_insert_id));
    } else {
      result = rows_to_js(ctx, &task->rows, task->op == kOpGet);
    }
    JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, result);
  }
  free_task(ctx, task);
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

static JSValue native_open(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "open requires a path");
  }
  jsrt_context_t *context = jsrt_context_owner(ctx);
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) {
    return JS_EXCEPTION;
  }
  bool readonly = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  sqlite3 *db = NULL;
  int flags = (readonly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)) |
              SQLITE_OPEN_FULLMUTEX;
  int rc = sqlite3_open_v2(path, &db, flags, NULL);
  JS_FreeCString(ctx, path);
  if (rc != SQLITE_OK) {
    char message[512];
    snprintf(message, sizeof(message), "unable to open database: %s",
             db != NULL ? sqlite3_errmsg(db) : "unknown error");
    if (db != NULL) {
      sqlite3_close(db);
    }
    return sqlite_error(ctx, message);
  }
  sqlite3_busy_timeout(db, 5000);
  sqlite_db_t *entry = calloc(1, sizeof(*entry));
  if (entry == NULL) {
    sqlite3_close(db);
    return JS_ThrowOutOfMemory(ctx);
  }
  entry->id = ++next_id;
  entry->db = db;
  entry->context = context;
  register_database(entry);
  return JS_NewInt64(ctx, (int64_t)entry->id);
}

static sqlite_db_t *database_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return NULL;
  }
  return find_database((uint64_t)id);
}

static JSValue native_close(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  sqlite_db_t *db = argc >= 1 ? database_from(ctx, argv[0]) : NULL;
  if (db == NULL) {
    return JS_UNDEFINED;
  }
  pthread_mutex_lock(&registry_lock);
  for (size_t i = 0; i < database_count; i++) {
    if (databases[i] == db) {
      databases[i] = databases[--database_count];
      break;
    }
  }
  pthread_mutex_unlock(&registry_lock);
  sqlite3_close_v2(db->db);
  free(db);
  return JS_UNDEFINED;
}

static JSValue native_exec(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  sqlite_db_t *db = argc >= 1 ? database_from(ctx, argv[0]) : NULL;
  if (db == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  const char *sql = JS_ToCString(ctx, argv[1]);
  if (sql == NULL) {
    return JS_EXCEPTION;
  }
  char *message = NULL;
  int rc = sqlite3_exec(db->db, sql, NULL, NULL, &message);
  JS_FreeCString(ctx, sql);
  if (rc != SQLITE_OK) {
    JSValue error = sqlite_error(ctx, message != NULL ? message : sqlite3_errmsg(db->db));
    if (message != NULL) {
      sqlite3_free(message);
    }
    return error;
  }
  if (message != NULL) {
    sqlite3_free(message);
  }
  return JS_UNDEFINED;
}

static JSValue native_prepare(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  sqlite_db_t *db = argc >= 1 ? database_from(ctx, argv[0]) : NULL;
  if (db == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  const char *sql = JS_ToCString(ctx, argv[1]);
  if (sql == NULL) {
    return JS_EXCEPTION;
  }
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(db->db, sql, -1, &stmt, NULL);
  JS_FreeCString(ctx, sql);
  if (rc != SQLITE_OK) {
    return sqlite_error(ctx, sqlite3_errmsg(db->db));
  }
  sqlite_stmt_t *entry = calloc(1, sizeof(*entry));
  if (entry == NULL) {
    sqlite3_finalize(stmt);
    return JS_ThrowOutOfMemory(ctx);
  }
  entry->id = ++next_id;
  entry->stmt = stmt;
  entry->db = db;
  register_statement(entry);
  return JS_NewInt64(ctx, (int64_t)entry->id);
}

static JSValue native_finalize(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_UNDEFINED;
  }
  unregister_statement(stmt);
  sqlite3_finalize(stmt->stmt);
  free(stmt);
  return JS_UNDEFINED;
}

static JSValue run_statement(JSContext *ctx, sqlite_stmt_t *stmt,
                             sqlite_op_t op, JSValueConst params) {
  sqlite_param_t *parsed = NULL;
  size_t count = 0;
  if (parse_params(ctx, params, &parsed, &count) != 0) {
    return JS_ThrowTypeError(ctx, "parameters must be an array of primitives/Buffers");
  }
  sqlite3_reset(stmt->stmt);
  sqlite3_clear_bindings(stmt->stmt);
  bind_params(stmt->stmt, parsed, count);
  JSValue result = JS_UNDEFINED;
  if (op == kOpRun) {
    int rc = sqlite3_step(stmt->stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
      result = sqlite_error(ctx, sqlite3_errmsg(stmt->db->db));
    } else {
      result = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, result, "changes",
                        JS_NewInt64(ctx, sqlite3_changes(stmt->db->db)));
      JS_SetPropertyStr(ctx, result, "lastInsertRowid",
                        JS_NewInt64(ctx, sqlite3_last_insert_rowid(stmt->db->db)));
    }
  } else {
    sqlite_rows_t rows;
    memset(&rows, 0, sizeof(rows));
    int rc = fill_rows(&rows, stmt->stmt, op == kOpGet);
    if (rc > 0) {
      result = sqlite_error(ctx, sqlite3_errmsg(stmt->db->db));
    } else if (rc < 0) {
      result = JS_ThrowOutOfMemory(ctx);
    } else {
      result = rows_to_js(ctx, &rows, op == kOpGet);
    }
    free_rows(&rows);
  }
  sqlite3_reset(stmt->stmt);
  sqlite3_clear_bindings(stmt->stmt);
  free_params(&(sqlite_task_t){.params = parsed, .param_count = count});
  return result;
}

static JSValue native_columns(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  int count = sqlite3_column_count(stmt->stmt);
  JSValue columns = JS_NewArray(ctx);
  for (int i = 0; i < count; i++) {
    JSValue column = JS_NewObject(ctx);
    const char *name = sqlite3_column_name(stmt->stmt, i);
    const char *type = sqlite3_column_decltype(stmt->stmt, i);
    JS_SetPropertyStr(ctx, column, "name",
                      JS_NewString(ctx, name != NULL ? name : ""));
    JS_SetPropertyStr(ctx, column, "column", JS_NewInt32(ctx, i));
    JS_SetPropertyStr(ctx, column, "table", JS_NULL);
    JS_SetPropertyStr(ctx, column, "database", JS_NULL);
    JS_SetPropertyStr(ctx, column, "type",
                      JS_NewString(ctx, type != NULL ? type : ""));
    JS_SetPropertyUint32(ctx, columns, (uint32_t)i, column);
  }
  return columns;
}

static JSValue native_expanded_sql(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  char *expanded = sqlite3_expanded_sql(stmt->stmt);
  JSValue result = JS_NewString(ctx, expanded != NULL ? expanded : "");
  if (expanded != NULL) {
    sqlite3_free(expanded);
  }
  return result;
}

static JSValue native_register_aggregate(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv) {
  (void)this_val;
  sqlite_db_t *database = argc >= 1 ? database_from(ctx, argv[0]) : NULL;
  if (database == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  int32_t nargs = -1;
  if (argc >= 3) JS_ToInt32(ctx, &nargs, argv[2]);
  bool deterministic = argc >= 4 && JS_ToBool(ctx, argv[3]) != 0;
  bool use_bigint = argc >= 5 && JS_ToBool(ctx, argv[4]) != 0;
  if (name == NULL || argc < 8 || !JS_IsFunction(ctx, argv[6]) ||
      !JS_IsFunction(ctx, argv[7])) {
    if (name != NULL) JS_FreeCString(ctx, name);
    return JS_ThrowTypeError(ctx, "registerAggregate requires (db, name, nargs, deterministic, bigint, start, step, result)");
  }
  sqlite_aggregate_binding *binding = calloc(1, sizeof(*binding));
  if (binding == NULL) {
    JS_FreeCString(ctx, name);
    return JS_ThrowOutOfMemory(ctx);
  }
  binding->context = jsrt_context_owner(ctx);
  binding->has_start = !JS_IsUndefined(argv[5]);
  binding->start = JS_DupValue(ctx, argv[5]);
  binding->step = JS_DupValue(ctx, argv[6]);
  binding->result = JS_DupValue(ctx, argv[7]);
  binding->use_bigint = use_bigint;
  binding->name = strdup(name);
  int flags = SQLITE_UTF8 | (deterministic ? SQLITE_DETERMINISTIC : 0);
  int rc = sqlite3_create_function_v2(database->db, name, nargs, flags,
                                      binding, NULL, sqlite_aggregate_step,
                                      sqlite_aggregate_final,
                                      sqlite_aggregate_destructor);
  JS_FreeCString(ctx, name);
  if (rc != SQLITE_OK) {
    JS_FreeValue(ctx, binding->start);
    JS_FreeValue(ctx, binding->step);
    JS_FreeValue(ctx, binding->result);
    free(binding->name);
    free(binding);
    return sqlite_error(ctx, sqlite3_errmsg(database->db));
  }
  return JS_UNDEFINED;
}

static JSValue native_register_function(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  sqlite_db_t *database = argc >= 1 ? database_from(ctx, argv[0]) : NULL;
  if (database == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  int32_t nargs = -1;
  bool deterministic = false;
  bool use_bigint = false;
  if (argc >= 3) JS_ToInt32(ctx, &nargs, argv[2]);
  if (argc >= 4) deterministic = JS_ToBool(ctx, argv[3]) != 0;
  if (argc >= 5) use_bigint = JS_ToBool(ctx, argv[4]) != 0;
  if (name == NULL || argc < 6 || !JS_IsFunction(ctx, argv[5])) {
    if (name != NULL) JS_FreeCString(ctx, name);
    return JS_ThrowTypeError(ctx, "registerFunction requires (db, name, nargs, deterministic, bigint, fn)");
  }
  sqlite_function_binding *binding = calloc(1, sizeof(*binding));
  if (binding == NULL) {
    JS_FreeCString(ctx, name);
    return JS_ThrowOutOfMemory(ctx);
  }
  binding->context = jsrt_context_owner(ctx);
  binding->callback = JS_DupValue(ctx, argv[5]);
  binding->use_bigint = use_bigint;
  binding->name = strdup(name);
  int flags = SQLITE_UTF8 | (deterministic ? SQLITE_DETERMINISTIC : 0);
  int rc = sqlite3_create_function_v2(database->db, name, nargs, flags,
                                      binding, sqlite_function_callback,
                                      NULL, NULL, sqlite_function_destructor);
  JS_FreeCString(ctx, name);
  if (rc != SQLITE_OK) {
    JS_FreeValue(ctx, binding->callback);
    free(binding->name);
    free(binding);
    return sqlite_error(ctx, sqlite3_errmsg(database->db));
  }
  return JS_UNDEFINED;
}

static JSValue native_is_transaction(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  sqlite_db_t *database = find_database((uint64_t)id);
  if (database == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database handle");
  }
  return JS_NewBool(ctx, sqlite3_get_autocommit(database->db) == 0);
}

static JSValue native_run(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  return run_statement(ctx, stmt, kOpRun, argc >= 2 ? argv[1] : JS_UNDEFINED);
}

static JSValue native_get(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  return run_statement(ctx, stmt, kOpGet, argc >= 2 ? argv[1] : JS_UNDEFINED);
}

static JSValue native_all(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  sqlite_stmt_t *stmt = find_statement((uint64_t)id);
  if (stmt == NULL) {
    return JS_ThrowTypeError(ctx, "invalid statement handle");
  }
  return run_statement(ctx, stmt, kOpAll, argc >= 2 ? argv[1] : JS_UNDEFINED);
}

static JSValue start_async(JSContext *ctx, sqlite_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(ctx, task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  jsrt_threadpool_t *pool = jsrt_context_threadpool(task->context);
  if (pool == NULL ||
      jsrt_threadpool_submit(pool, (void (*)(void *))run_task, task_after, task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    task->resolve = JS_UNDEFINED;
    task->reject = JS_UNDEFINED;
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "sqlite thread pool is not available");
  }
  return promise;
}

static sqlite_task_t *new_async_task(JSContext *ctx, sqlite_op_t op,
                                     JSValueConst db_value, JSValueConst sql_value,
                                     JSValueConst params) {
  sqlite_db_t *db = database_from(ctx, db_value);
  if (db == NULL) {
    return NULL;
  }
  sqlite_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return NULL;
  }
  task->context = jsrt_context_owner(ctx);
  task->op = op;
  task->db = db->db;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  const char *sql = JS_ToCString(ctx, sql_value);
  if (sql == NULL) {
    free(task);
    return NULL;
  }
  task->sql = strdup(sql);
  JS_FreeCString(ctx, sql);
  if (op != kOpExec && !JS_IsUndefined(params)) {
    if (parse_params(ctx, params, &task->params, &task->param_count) != 0) {
      free_task(ctx, task);
      return NULL;
    }
  }
  return task;
}

static JSValue native_exec_async(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  sqlite_task_t *task = new_async_task(ctx, kOpExec, argv[0], argv[1], JS_UNDEFINED);
  if (task == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database or SQL");
  }
  return start_async(ctx, task);
}

static JSValue native_run_async(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  sqlite_task_t *task = new_async_task(ctx, kOpRun, argv[0], argv[1], argv[2]);
  if (task == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database, SQL or parameters");
  }
  return start_async(ctx, task);
}

static JSValue native_get_async(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  sqlite_task_t *task = new_async_task(ctx, kOpGet, argv[0], argv[1], argv[2]);
  if (task == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database, SQL or parameters");
  }
  return start_async(ctx, task);
}

static JSValue native_all_async(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  sqlite_task_t *task = new_async_task(ctx, kOpAll, argv[0], argv[1], argv[2]);
  if (task == NULL) {
    return JS_ThrowTypeError(ctx, "invalid database, SQL or parameters");
  }
  return start_async(ctx, task);
}

static void sqlite_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  pthread_mutex_lock(&registry_lock);
  for (size_t i = statement_count; i > 0; i--) {
    sqlite_stmt_t *stmt = statements[i - 1];
    if (stmt->db->context != context) {
      continue;
    }
    statements[i - 1] = statements[--statement_count];
    sqlite3_finalize(stmt->stmt);
    free(stmt);
  }
  for (size_t i = database_count; i > 0; i--) {
    sqlite_db_t *db = databases[i - 1];
    if (db->context != context) {
      continue;
    }
    databases[i - 1] = databases[--database_count];
    sqlite3_close_v2(db->db);
    free(db);
  }
  pthread_mutex_unlock(&registry_lock);
}

int jsrt_sqlite_module_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, sqlite_cleanup, context);
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
#define DEFINE(name, fn, length)                                             \
  JS_DefinePropertyValueStr(ctx, native, name,                               \
                            JS_NewCFunction(ctx, fn, name, length),          \
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE)
  DEFINE("open", native_open, 2);
  DEFINE("close", native_close, 1);
  DEFINE("exec", native_exec, 2);
  DEFINE("prepare", native_prepare, 2);
  DEFINE("finalize", native_finalize, 1);
  DEFINE("run", native_run, 2);
  DEFINE("columns", native_columns, 1);
  DEFINE("expandedSql", native_expanded_sql, 1);
  DEFINE("isTransaction", native_is_transaction, 1);
  DEFINE("registerFunction", native_register_function, 6);
  DEFINE("registerAggregate", native_register_aggregate, 8);
  DEFINE("get", native_get, 2);
  DEFINE("all", native_all, 2);
  DEFINE("execAsync", native_exec_async, 2);
  DEFINE("runAsync", native_run_async, 3);
  DEFINE("getAsync", native_get_async, 3);
  DEFINE("allAsync", native_all_async, 3);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_sqlite", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:sqlite", jsrt_sqlite_module_qbc,
                                      jsrt_sqlite_module_qbc_size);
}
