/*
 * node:wasm C side — WebAssembly through the WAMR interpreter (no JIT).
 *
 * Modules are loaded and instantiated with the WAMR C API. Host functions and
 * globals are linked from JavaScript import objects before instantiation.
 * Exported functions accept/return scalar values and externrefs; linear memory
 * is exposed as an ArrayBuffer view.
 */
#define _GNU_SOURCE
#include "wasm/module.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "quickjs.h"
#include "wasm_c_api.h"
#include "wasm_c_api_internal.h"
#include "wasm_runtime.h"
extern bool wasm_enlarge_table(void *module_inst, uint32 table_idx,
                               uint32 inc_entries, uintptr_t init_val);

extern const uint8_t jsrt_wasm_qbc[];
extern const uint32_t jsrt_wasm_qbc_size;

typedef struct wasm_context_state {
  jsrt_context_t *context;
  wasm_engine_t *engine;
  wasm_store_t *store;
  struct wasm_context_state *next;
} wasm_context_state_t;

static wasm_context_state_t *contexts;

typedef struct wasm_ref_box {
  JSContext *ctx;
  JSValue value;
} wasm_ref_box_t;

typedef struct wasm_ref_holder {
  wasm_context_state_t *state;
  wasm_ref_t *ref;
  struct wasm_ref_holder *next;
} wasm_ref_holder_t;

static wasm_ref_holder_t *ref_holders;

typedef struct {
  void *store;
  void *module_name;
  void *name;
  uint16_t kind;
  struct { void *info; void (*finalizer)(void *); } host_info;
  void *type;
  uint16_t table_idx_rt;
  void *inst_comm_rt;
} wasm_table_view_t;

typedef struct {
  uint64_t id;
  wasm_context_state_t *state;
  wasm_module_t *module;
  wasm_instance_t *instance;
  wasm_extern_vec_t exports;
  wasm_extern_vec_t externs;
  char **export_names;
  uint32_t export_kinds; /* bitmask: 1<<index records a non-function export */
  uint32_t export_count;
  char **import_global_names;
  wasm_global_t **import_globals;
  uint32_t import_global_count;
  char **export_table_names;
  uint64_t *export_table_ids;
  uint32_t export_table_count;
  JSValue *buffers;
  size_t buffer_count;
  size_t buffer_cap;
  jsrt_context_t *context;
} wasm_record_t;

typedef struct {
  wasm_context_state_t *state;
  JSValue callback;
  wasm_valkind_t *result_kinds;
  uint32_t result_count;
} wasm_host_binding_t;

typedef struct {
  uint64_t id;
  wasm_context_state_t *state;
  wasm_table_t *table;
  bool owned;
  jsrt_context_t *context;
} wasm_table_record_t;

static wasm_table_record_t **tables;
static size_t table_count;
static size_t table_cap;
static uint64_t next_table_id;

static wasm_record_t **instances;
static size_t instance_count;
static size_t instance_cap;
static uint64_t next_id;

static wasm_context_state_t *state_for(jsrt_context_t *context) {
  for (wasm_context_state_t *state = contexts; state != NULL;
       state = state->next) {
    if (state->context == context) {
      return state;
    }
  }
  return NULL;
}

static wasm_record_t *find_instance(uint64_t id) {
  for (size_t i = 0; i < instance_count; i++) {
    if (instances[i]->id == id) {
      return instances[i];
    }
  }
  return NULL;
}

static void remove_instance(wasm_record_t *instance) {
  for (size_t i = 0; i < instance_count; i++) {
    if (instances[i] != instance) {
      continue;
    }
    instances[i] = instances[--instance_count];
    return;
  }
}

static wasm_table_record_t *find_table(uint64_t id) {
  for (size_t i = 0; i < table_count; i++) {
    if (tables[i]->id == id) {
      return tables[i];
    }
  }
  return NULL;
}

static uint64_t register_table(wasm_context_state_t *state, wasm_table_t *table,
                               bool owned) {
  if (table_count == table_cap) {
    size_t cap = table_cap != 0 ? table_cap * 2 : 8;
    wasm_table_record_t **grown = realloc(tables, cap * sizeof(*grown));
    if (grown == NULL) {
      return 0;
    }
    tables = grown;
    table_cap = cap;
  }
  wasm_table_record_t *record = calloc(1, sizeof(*record));
  if (record == NULL) {
    return 0;
  }
  record->id = ++next_table_id;
  record->state = state;
  record->table = table;
  record->owned = owned;
  record->context = state->context;
  tables[table_count++] = record;
  return record->id;
}

static JSValue wasm_error(JSContext *ctx, const char *code,
                          const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "wasm error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "name", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static int bytes_from_value(JSContext *ctx, JSValueConst value, uint8_t **out,
                            size_t *out_len) {
  size_t offset = 0;
  size_t length = 0;
  size_t element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, value, &offset, &length, &element);
  if (!JS_IsException(view)) {
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
    JS_FreeValue(ctx, view);
    if (base == NULL) {
      return -1;
    }
    uint8_t *copy = malloc(length != 0 ? length : 1);
    if (copy == NULL) {
      return -1;
    }
    memcpy(copy, base + offset, length);
    *out = copy;
    *out_len = length;
    return 0;
  }
  JS_FreeValue(ctx, view);
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, value);
  if (base == NULL) {
    return -1;
  }
  uint8_t *copy = malloc(total != 0 ? total : 1);
  if (copy == NULL) {
    return -1;
  }
  memcpy(copy, base, total);
  *out = copy;
  *out_len = total;
  return 0;
}

static void set_binary(wasm_byte_vec_t *binary, uint8_t *bytes, size_t length) {
  binary->size = length;
  binary->data = bytes;
  binary->num_elems = length;
  binary->size_of_elem = 1;
  binary->lock = NULL;
}

static char *name_copy(const wasm_name_t *name) {
  size_t length = name != NULL ? name->num_elems : 0;
  char *out = malloc(length + 1);
  if (out == NULL) {
    return NULL;
  }
  if (length > 0) {
    memcpy(out, name->data, length);
  }
  out[length] = '\0';
  return out;
}

static JSValue value_from_wasm(JSContext *ctx, const wasm_val_t *value);

static void ref_box_finalizer(void *data) {
  wasm_ref_box_t *box = data;
  if (box == NULL) {
    return;
  }
  JS_FreeValue(box->ctx, box->value);
  free(box);
}

static wasm_ref_t *ref_from_value(wasm_context_state_t *state,
                                  JSValueConst value) {
  if (JS_IsNull(value) || JS_IsUndefined(value)) {
    return NULL;
  }
  wasm_foreign_t *foreign = wasm_foreign_new(state->store);
  if (foreign == NULL) {
    return NULL;
  }
  wasm_ref_t *ref = wasm_foreign_as_ref(foreign);
  if (ref == NULL) {
    return NULL;
  }
  wasm_ref_box_t *box = malloc(sizeof(*box));
  if (box == NULL) {
    wasm_ref_delete(ref);
    return NULL;
  }
  box->ctx = jsrt_context_js(state->context);
  box->value = JS_DupValue(box->ctx, value);
  wasm_ref_set_host_info_with_finalizer(ref, box, ref_box_finalizer);
  wasm_ref_holder_t *holder = calloc(1, sizeof(*holder));
  if (holder != NULL) {
    holder->state = state;
    holder->ref = ref;
    holder->next = ref_holders;
    ref_holders = holder;
  }
  return ref;
}

static bool value_to_wasm(JSContext *ctx, wasm_context_state_t *state,
                          JSValueConst value, wasm_valkind_t kind,
                          wasm_val_t *out) {
  memset(out, 0, sizeof(*out));
  out->kind = kind;
  switch (kind) {
    case WASM_I32: {
      int32_t number = 0;
      if (JS_ToInt32(ctx, &number, value) < 0) {
        return false;
      }
      out->of.i32 = number;
      return true;
    }
    case WASM_I64: {
      int64_t number = 0;
      if (JS_ToBigInt64(ctx, &number, value) < 0) {
        return false;
      }
      out->of.i64 = number;
      return true;
    }
    case WASM_F32: {
      double number = 0;
      if (JS_ToFloat64(ctx, &number, value) < 0) {
        return false;
      }
      out->of.f32 = (float)number;
      return true;
    }
    case WASM_F64: {
      double number = 0;
      if (JS_ToFloat64(ctx, &number, value) < 0) {
        return false;
      }
      out->of.f64 = number;
      return true;
    }
    case WASM_EXTERNREF:
    case WASM_FUNCREF: {
      out->of.ref = ref_from_value(state, value);
      return true;
    }
    default:
      return false;
  }
}

static JSValue value_from_wasm(JSContext *ctx, const wasm_val_t *value) {
  switch (value->kind) {
    case WASM_I32:
      return JS_NewInt32(ctx, value->of.i32);
    case WASM_I64:
      return JS_NewBigInt64(ctx, value->of.i64);
    case WASM_F32:
      return JS_NewFloat64(ctx, value->of.f32);
    case WASM_F64:
      return JS_NewFloat64(ctx, value->of.f64);
    case WASM_EXTERNREF:
    case WASM_FUNCREF: {
      if (value->of.ref == NULL) {
        return JS_NULL;
      }
      wasm_ref_box_t *box = wasm_ref_get_host_info(value->of.ref);
      if (box == NULL || box->ctx != ctx) {
        return JS_NULL;
      }
      return JS_DupValue(ctx, box->value);
    }
    default:
      return JS_UNDEFINED;
  }
}

static JSValue wasm_module_error(JSContext *ctx, wasm_store_t *store,
                                 wasm_trap_t *trap, const char *fallback) {
  char message[256];
  snprintf(message, sizeof(message), "%s", fallback);
  if (trap != NULL) {
    wasm_name_t text = {0};
    wasm_trap_message(trap, &text);
    if (text.data != NULL && text.num_elems > 0) {
      size_t length = text.num_elems < sizeof(message) - 1
                          ? text.num_elems : sizeof(message) - 1;
      memcpy(message, text.data, length);
      message[length] = '\0';
    }
    wasm_byte_vec_delete(&text);
    wasm_trap_delete(trap);
  }
  return wasm_error(ctx, "ERR_WASM_RUNTIME", message);
}

/* ------------------------------------------------------------------------- */
/* Host function imports                                                     */
/* ------------------------------------------------------------------------- */

static wasm_trap_t *host_callback(void *env, const wasm_val_vec_t *args,
                                  wasm_val_vec_t *results) {
  wasm_host_binding_t *binding = env;
  if (binding == NULL) {
    return NULL;
  }
  JSContext *ctx = jsrt_context_js(binding->state->context);
  JSValue argv[32];
  int argc = args != NULL && args->num_elems < 32
                 ? (int)args->num_elems : 0;
  for (int i = 0; i < argc; i++) {
    argv[i] = value_from_wasm(ctx, &args->data[i]);
  }
  JSValue result = JS_Call(ctx, binding->callback, JS_UNDEFINED, argc, argv);
  for (int i = 0; i < argc; i++) {
    JS_FreeValue(ctx, argv[i]);
  }
  wasm_trap_t *trap = NULL;
  if (JS_IsException(result)) {
    JSValue exception = JS_GetException(ctx);
    const char *text = JS_ToCString(ctx, exception);
    wasm_name_t message = {0};
    wasm_name_new_from_string(&message, text != NULL ? text : "host function threw");
    trap = wasm_trap_new(binding->state->store, &message);
    wasm_byte_vec_delete(&message);
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, exception);
    JS_FreeValue(ctx, result);
    return trap;
  }
  if (results != NULL && results->size > 0) {
    JSValue values[4];
    uint32_t count = results->size < 4 ? (uint32_t)results->size : 4;
    if (count == 1) {
      values[0] = result;
    } else {
      for (uint32_t i = 0; i < count; i++) {
        values[i] = JS_GetPropertyUint32(ctx, result, i);
      }
      JS_FreeValue(ctx, result);
    }
    for (uint32_t i = 0; i < count; i++) {
      wasm_valkind_t kind = binding->result_kinds != NULL && i < binding->result_count
                                ? binding->result_kinds[i] : WASM_I32;
      if (!value_to_wasm(ctx, binding->state, values[i], kind,
                         &results->data[i])) {
        memset(&results->data[i], 0, sizeof(wasm_val_t));
        results->data[i].kind = kind;
      }
      JS_FreeValue(ctx, values[i]);
    }
    results->num_elems = count;
  } else {
    JS_FreeValue(ctx, result);
  }
  return NULL;
}

static void host_binding_finalizer(void *data) {
  wasm_host_binding_t *binding = data;
  if (binding == NULL) {
    return;
  }
  JS_FreeValue(jsrt_context_js(binding->state->context), binding->callback);
  free(binding->result_kinds);
  free(binding);
}

static JSValue lookup_import(JSContext *ctx, JSValueConst imports,
                             const char *module_name, const char *field_name) {
  JSValue namespace = JS_GetPropertyStr(ctx, imports, module_name);
  if (JS_IsException(namespace)) {
    return namespace;
  }
  JSValue value = JS_UNDEFINED;
  if (JS_IsObject(namespace)) {
    value = JS_GetPropertyStr(ctx, namespace, field_name);
  }
  JS_FreeValue(ctx, namespace);
  return value;
}

static uint32_t global_type_id(wasm_valkind_t kind) {
  switch (kind) {
    case WASM_I32: return 1;
    case WASM_I64: return 2;
    case WASM_F32: return 3;
    case WASM_F64: return 4;
    default: return 0;
  }
}

static wasm_valkind_t global_kind(uint32_t type) {
  switch (type) {
    case 1: return WASM_I32;
    case 2: return WASM_I64;
    case 3: return WASM_F32;
    case 4: return WASM_F64;
    default: return WASM_I32;
  }
}

static wasm_record_t *instance_from(JSContext *ctx, JSValueConst value);

/* ------------------------------------------------------------------------- */
/* Tables                                                                    */
/* ------------------------------------------------------------------------- */

static uint64_t table_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return 0;
  }
  return (uint64_t)id;
}

static JSValue native_table_create(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_context_state_t *state = state_for(jsrt_context_owner(ctx));
  if (state == NULL || argc < 1) {
    return JS_ThrowTypeError(ctx, "tableCreate requires a descriptor");
  }
  JSValueConst descriptor = argv[0];
  JSValue element_value = JS_GetPropertyStr(ctx, descriptor, "element");
  JSValue initial_value = JS_GetPropertyStr(ctx, descriptor, "initial");
  JSValue maximum_value = JS_GetPropertyStr(ctx, descriptor, "maximum");
  const char *element = JS_ToCString(ctx, element_value);
  uint32_t initial = 0;
  uint32_t maximum = wasm_limits_max_default;
  if (!JS_IsUndefined(initial_value) && !JS_IsNull(initial_value)) {
    int32_t number = 0;
    JS_ToInt32(ctx, &number, initial_value);
    if (number > 0) {
      initial = (uint32_t)number;
    }
  }
  if (!JS_IsUndefined(maximum_value) && !JS_IsNull(maximum_value)) {
    int32_t number = 0;
    JS_ToInt32(ctx, &number, maximum_value);
    if (number > 0) {
      maximum = (uint32_t)number;
    }
  }
  JS_FreeValue(ctx, element_value);
  JS_FreeValue(ctx, initial_value);
  JS_FreeValue(ctx, maximum_value);
  wasm_valkind_t kind = WASM_EXTERNREF;
  if (element != NULL && strcmp(element, "anyfunc") == 0) {
    kind = WASM_FUNCREF;
  }
  if (element != NULL) {
    JS_FreeCString(ctx, element);
  }
  wasm_limits_t limits;
  limits.min = initial;
  limits.max = maximum;
  wasm_valtype_t *valtype = wasm_valtype_new(kind);
  wasm_tabletype_t *type = wasm_tabletype_new(valtype, &limits);
  wasm_table_t *table = wasm_table_new(state->store, type, NULL);
  wasm_tabletype_delete(type);
  if (table == NULL) {
    return wasm_error(ctx, "ERR_WASM_RUNTIME", "unable to create WebAssembly.Table");
  }
  uint64_t id = register_table(state, table, true);
  if (id == 0) {
    wasm_table_delete(table);
    return JS_ThrowOutOfMemory(ctx);
  }
  return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue native_table_length(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_table_record_t *record = argc >= 1 ? find_table(table_from(ctx, argv[0])) : NULL;
  if (record == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
  }
  return JS_NewInt64(ctx, (int64_t)wasm_table_size(record->table));
}

static JSValue native_table_get(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_table_record_t *record = argc >= 1 ? find_table(table_from(ctx, argv[0])) : NULL;
  if (record == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
  }
  int32_t index = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &index, argv[1]);
  }
  wasm_ref_t *ref = wasm_table_get(record->table, (wasm_table_size_t)index);
  return value_from_wasm(ctx, &(wasm_val_t){ .kind = WASM_EXTERNREF, .of.ref = ref });
}

static JSValue native_table_set(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_table_record_t *record = argc >= 1 ? find_table(table_from(ctx, argv[0])) : NULL;
  if (record == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
  }
  int32_t index = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &index, argv[1]);
  }
  wasm_ref_t *ref = argc >= 3 ? ref_from_value(record->state, argv[2]) : NULL;
  bool ok = wasm_table_set(record->table, (wasm_table_size_t)index, ref);
  return JS_NewBool(ctx, ok);
}

static JSValue native_table_grow(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_table_record_t *record = argc >= 1 ? find_table(table_from(ctx, argv[0])) : NULL;
  if (record == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
  }
  int32_t delta = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &delta, argv[1]);
  }
  wasm_table_view_t *view = (wasm_table_view_t *)record->table;
  if (view->inst_comm_rt == NULL) {
    return JS_NewInt64(ctx, -1);
  }
  uint32_t previous = wasm_table_size(record->table);
  table_elem_type_t init_val = NULL_REF;
  /* WAMR clamps exported tables without an explicit maximum to 2x their
   * initial size by default; grow the runtime limit first. */
  {
    wasm_table_view_t *view2 = view;
    WASMTableInstance *table_inst = wasm_get_table_inst(
        (WASMModuleInstance *)view2->inst_comm_rt, view2->table_idx_rt);
    if (table_inst != NULL && table_inst->max_size < table_inst->cur_size + (uint32_t)delta) {
      table_inst->max_size = table_inst->cur_size + (uint32_t)delta;
    }
  }
  bool ok = wasm_enlarge_table(view->inst_comm_rt,
                               view->table_idx_rt, (uint32_t)delta, init_val);
  return ok ? JS_NewInt64(ctx, (int64_t)previous) : JS_NewInt64(ctx, -1);
}

/* Called from the patched WAMR memory grow path so any growth, including
 * the wasm memory.grow opcode, detaches JS views of the old buffer. */
void jsrt_wasm_memory_grew(void *module_inst, void *memory_inst) {
  (void)memory_inst;
  for (size_t i = 0; i < instance_count; i++) {
    wasm_record_t *record = instances[i];
    if (record == NULL || record->instance == NULL ||
        record->instance->inst_comm_rt != module_inst) {
      continue;
    }
    JSContext *ctx = jsrt_context_js(record->context);
    for (size_t b = 0; b < record->buffer_count; b++) {
      JS_DetachArrayBuffer(ctx, record->buffers[b]);
    }
  }
}

static JSValue native_memory_grow(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  int32_t delta = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &delta, argv[1]);
  }
  for (uint32_t i = 0; i < instance->exports.num_elems; i++) {
    if (wasm_extern_kind(instance->exports.data[i]) == WASM_EXTERN_MEMORY) {
      wasm_memory_t *memory = wasm_extern_as_memory(instance->exports.data[i]);
      struct { void *store; void *module_name; void *name; uint16_t kind;
               struct { void *info; void (*finalizer)(void *); } host_info;
               void *type; uint16_t memory_idx_rt; void *inst_comm_rt; } *view =
          (void *)memory;
      if (view->inst_comm_rt == NULL) {
        return JS_NewInt64(ctx, -1);
      }
      uint32_t previous = (uint32_t)wasm_memory_size(memory);
      WASMMemoryInstance *mem_inst = wasm_get_memory_with_idx(
          (WASMModuleInstance *)view->inst_comm_rt, view->memory_idx_rt);
      if (mem_inst != NULL && mem_inst->max_page_count <
          mem_inst->cur_page_count + (uint32_t)delta) {
        mem_inst->max_page_count = mem_inst->cur_page_count + (uint32_t)delta;
      }
      bool grown = wasm_runtime_enlarge_memory(
          (wasm_module_inst_t)view->inst_comm_rt, (uint64_t)delta);
      if (!grown) {
        return JS_NewInt64(ctx, -1);
      }
      return JS_NewInt64(ctx, (int64_t)previous);
    }
  }
  return JS_NewInt64(ctx, -1);
}

/* ------------------------------------------------------------------------- */
/* Validation / instantiation                                                */
/* ------------------------------------------------------------------------- */

static JSValue native_validate(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  wasm_context_state_t *state = state_for(jsrt_context_owner(ctx));
  if (state == NULL || argc < 1) {
    return JS_FALSE;
  }
  uint8_t *bytes = NULL;
  size_t length = 0;
  if (bytes_from_value(ctx, argv[0], &bytes, &length) != 0) {
    return JS_ThrowTypeError(ctx, "WebAssembly bytes must be a Buffer or typed array");
  }
  wasm_byte_vec_t binary;
  set_binary(&binary, bytes, length);
  bool valid = wasm_module_validate(state->store, &binary);
  free(bytes);
  return JS_NewBool(ctx, valid);
}

static JSValue native_instantiate(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  wasm_context_state_t *state = state_for(jsrt_context_owner(ctx));
  if (state == NULL) {
    return wasm_error(ctx, "ERR_WASM_RUNTIME", "WebAssembly runtime unavailable");
  }
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "instantiate requires module bytes");
  }
  JSValueConst imports_object = argc >= 2 ? argv[1] : JS_UNDEFINED;
  uint8_t *bytes = NULL;
  size_t length = 0;
  if (bytes_from_value(ctx, argv[0], &bytes, &length) != 0) {
    return JS_ThrowTypeError(ctx, "WebAssembly bytes must be a Buffer or typed array");
  }
  wasm_byte_vec_t binary;
  set_binary(&binary, bytes, length);
  wasm_module_t *module = wasm_module_new(state->store, &binary);
  free(bytes);
  if (module == NULL) {
    return wasm_error(ctx, "ERR_WASM_COMPILE",
                      "WebAssembly.Module(): Compilation failed");
  }

  wasm_importtype_vec_t declared = {0};
  wasm_module_imports(module, &declared);
  wasm_extern_t **external = declared.num_elems != 0
      ? calloc(declared.num_elems, sizeof(*external)) : NULL;
  if (declared.num_elems != 0 && external == NULL) {
    wasm_importtype_vec_delete(&declared);
    wasm_module_delete(module);
    return JS_ThrowOutOfMemory(ctx);
  }
  char **import_names = declared.num_elems != 0
      ? calloc(declared.num_elems, sizeof(*import_names)) : NULL;
  wasm_global_t **import_globals = declared.num_elems != 0
      ? calloc(declared.num_elems, sizeof(*import_globals)) : NULL;
  uint32_t import_count = 0;
  for (uint32_t i = 0; i < declared.num_elems; i++) {
    wasm_importtype_t *entry = declared.data[i];
    const wasm_externtype_t *type = wasm_importtype_type(entry);
    if (type == NULL) {
      continue;
    }
    char *module_name = name_copy(wasm_importtype_module(entry));
    char *field_name = name_copy(wasm_importtype_name(entry));
    if (module_name == NULL || field_name == NULL) {
      free(module_name);
      free(field_name);
      wasm_error(ctx, "ERR_WASM_LINK", "invalid WebAssembly import name");
      goto import_failed;
    }
    JSValue host = lookup_import(ctx, imports_object, module_name, field_name);
    if (JS_IsException(host)) {
      JS_FreeValue(ctx, host);
      free(module_name);
      free(field_name);
      wasm_error(ctx, "ERR_WASM_LINK", "invalid WebAssembly import object");
      goto import_failed;
    }
    wasm_externkind_t kind = wasm_externtype_kind(type);
    if (kind == WASM_EXTERN_FUNC) {
      if (!JS_IsFunction(ctx, host)) {
        JS_FreeValue(ctx, host);
        char message[256];
        snprintf(message, sizeof(message), "Missing import %s.%s",
                 module_name, field_name);
        wasm_error(ctx, "ERR_WASM_LINK", message);
        free(module_name);
        free(field_name);
        goto import_failed;
      }
      const wasm_functype_t *declared_type =
          wasm_externtype_as_functype_const(type);
      wasm_functype_t *functype = wasm_functype_copy(declared_type);
      if (functype == NULL) {
        JS_FreeValue(ctx, host);
        free(module_name);
        free(field_name);
        wasm_error(ctx, "ERR_WASM_LINK", "invalid import signature");
        goto import_failed;
      }
      const wasm_valtype_vec_t *results = wasm_functype_results(functype);
      wasm_host_binding_t *binding = calloc(1, sizeof(*binding));
      if (binding == NULL) {
        wasm_functype_delete(functype);
        JS_FreeValue(ctx, host);
        free(module_name);
        free(field_name);
        JS_ThrowOutOfMemory(ctx);
        goto import_failed;
      }
      binding->state = state;
      binding->callback = JS_DupValue(ctx, host);
      binding->result_count = results != NULL ? (uint32_t)results->num_elems : 0;
      binding->result_kinds = binding->result_count != 0
          ? calloc(binding->result_count, sizeof(wasm_valkind_t)) : NULL;
      for (uint32_t r = 0; r < binding->result_count; r++) {
        binding->result_kinds[r] = wasm_valtype_kind(results->data[r]);
      }
      wasm_func_t *function = wasm_func_new_with_env(
          state->store, functype, host_callback, binding,
          host_binding_finalizer);
      wasm_functype_delete(functype);
      JS_FreeValue(ctx, host);
      if (function == NULL) {
        host_binding_finalizer(binding);
        free(module_name);
        free(field_name);
        wasm_error(ctx, "ERR_WASM_LINK", "unable to create host function");
        goto import_failed;
      }
      external[import_count] = wasm_func_as_extern(function);
      import_names[import_count] = NULL;
      import_count++;
    } else if (kind == WASM_EXTERN_GLOBAL) {
      JSValue descriptor = JS_GetPropertyStr(ctx, host, "value");
      const wasm_globaltype_t *globaltype =
          wasm_externtype_as_globaltype_const(type);
      wasm_valkind_t kind_id = wasm_valtype_kind(
          wasm_globaltype_content(globaltype));
      wasm_val_t initial;
      if (JS_IsException(descriptor) ||
          !value_to_wasm(ctx, state, descriptor, kind_id, &initial)) {
        JS_FreeValue(ctx, descriptor);
        JS_FreeValue(ctx, host);
        free(module_name);
        free(field_name);
        wasm_error(ctx, "ERR_WASM_LINK", "invalid global import value");
        goto import_failed;
      }
      JS_FreeValue(ctx, descriptor);
      JS_FreeValue(ctx, host);
      wasm_valtype_t *valtype = wasm_valtype_copy(
          wasm_globaltype_content(globaltype));
      wasm_globaltype_t *owned_type = wasm_globaltype_new(
          valtype, wasm_globaltype_mutability(globaltype));
      wasm_global_t *global = wasm_global_new(state->store, owned_type, &initial);
      wasm_globaltype_delete(owned_type);
      if (global == NULL) {
        free(module_name);
        free(field_name);
        wasm_error(ctx, "ERR_WASM_LINK", "unable to create host global");
        goto import_failed;
      }
      external[import_count] = wasm_global_as_extern(global);
      import_names[import_count] = field_name;
      field_name = NULL;
      import_globals[import_count] = global;
      import_count++;
    } else {
      JS_FreeValue(ctx, host);
      free(module_name);
      free(field_name);
      wasm_error(ctx, "ERR_WASM_LINK",
                 "Unsupported WebAssembly import kind");
      goto import_failed;
    }
    free(module_name);
    free(field_name);
  }
  wasm_importtype_vec_delete(&declared);

  wasm_extern_vec_t externs;
  if (import_count != 0) {
    wasm_extern_vec_new(&externs, import_count, external);
  } else {
    wasm_extern_vec_new_empty(&externs);
  }
  free(external);

  wasm_trap_t *trap = NULL;
  wasm_instance_t *instance = wasm_instance_new_with_args(
      state->store, module, &externs, &trap, 1024 * 1024, 1024 * 1024);
  if (instance == NULL) {
    wasm_module_error(ctx, state->store, trap, "WebAssembly instantiation failed");
    goto instance_failed;
  }
  if (instance_count == instance_cap) {
    size_t cap = instance_cap != 0 ? instance_cap * 2 : 8;
    wasm_record_t **grown = realloc(instances, cap * sizeof(*grown));
    if (grown == NULL) {
      wasm_instance_delete(instance);
      wasm_module_delete(module);
      wasm_extern_vec_delete(&externs);
      return JS_ThrowOutOfMemory(ctx);
    }
    instances = grown;
    instance_cap = cap;
  }
  wasm_record_t *record = calloc(1, sizeof(*record));
  if (record == NULL) {
    wasm_instance_delete(instance);
    wasm_module_delete(module);
    wasm_extern_vec_delete(&externs);
    return JS_ThrowOutOfMemory(ctx);
  }
  wasm_instance_exports(instance, &record->exports);
  wasm_exporttype_vec_t export_types = {0};
  wasm_module_exports(module, &export_types);
  record->export_count = export_types.num_elems < record->exports.num_elems
      ? (uint32_t)export_types.num_elems : (uint32_t)record->exports.num_elems;
  record->export_names = record->export_count != 0
      ? calloc(record->export_count, sizeof(*record->export_names)) : NULL;
  for (uint32_t i = 0; i < record->export_count; i++) {
    record->export_names[i] = name_copy(
        wasm_exporttype_name(export_types.data[i]));
    wasm_externkind_t kind = wasm_extern_kind(record->exports.data[i]);
    if (kind != WASM_EXTERN_FUNC) {
      record->export_kinds |= 1u << i;
    }
  }
  wasm_exporttype_vec_delete(&export_types);
  record->export_table_names = record->export_count != 0
      ? calloc(record->export_count, sizeof(*record->export_table_names)) : NULL;
  record->export_table_ids = record->export_count != 0
      ? calloc(record->export_count, sizeof(*record->export_table_ids)) : NULL;
  for (uint32_t i = 0; i < record->export_count; i++) {
    if (wasm_extern_kind(record->exports.data[i]) == WASM_EXTERN_TABLE) {
      record->export_table_names[record->export_table_count] =
          record->export_names[i];
      record->export_table_ids[record->export_table_count] = register_table(
          state, wasm_extern_as_table(record->exports.data[i]), false);
      record->export_table_count++;
    }
  }
  record->import_global_names = import_names;
  record->import_globals = import_globals;
  record->import_global_count = import_names != NULL ? import_count : 0;
  record->id = ++next_id;
  record->state = state;
  record->module = module;
  record->instance = instance;
  record->externs = externs;
  record->context = jsrt_context_owner(ctx);
  instances[instance_count++] = record;
  return JS_NewInt64(ctx, (int64_t)record->id);

instance_failed:
import_failed:
  for (uint32_t i = 0; i < import_count; i++) {
    free(import_names != NULL ? import_names[i] : NULL);
  }
  free(import_names);
  free(import_globals);
  free(external);
  wasm_module_delete(module);
  return JS_EXCEPTION;
}

static JSValue native_table_for_export(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  uint64_t table_id = 0;
  for (uint32_t i = 0; i < instance->export_table_count; i++) {
    if (strcmp(instance->export_table_names[i], name) == 0) {
      table_id = instance->export_table_ids[i];
      break;
    }
  }
  JS_FreeCString(ctx, name);
  return table_id != 0 ? JS_NewInt64(ctx, (int64_t)table_id) : JS_NULL;
}

wasm_record_t *instance_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return NULL;
  }
  return find_instance((uint64_t)id);
}

static wasm_global_t *find_global(wasm_record_t *instance, const char *name) {
  for (uint32_t i = 0; i < instance->import_global_count; i++) {
    if (instance->import_global_names[i] != NULL &&
        strcmp(instance->import_global_names[i], name) == 0) {
      return instance->import_globals[i];
    }
  }
  for (uint32_t i = 0; i < instance->export_count; i++) {
    if (instance->export_names[i] != NULL &&
        strcmp(instance->export_names[i], name) == 0 &&
        wasm_extern_kind(instance->exports.data[i]) == WASM_EXTERN_GLOBAL) {
      return wasm_extern_as_global(instance->exports.data[i]);
    }
  }
  return NULL;
}

static uint32_t find_export(wasm_record_t *instance, const char *name) {
  for (uint32_t i = 0; i < instance->export_count; i++) {
    if (instance->export_names[i] != NULL &&
        strcmp(instance->export_names[i], name) == 0) {
      return i;
    }
  }
  return UINT32_MAX;
}

static JSValue native_get_global(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  wasm_global_t *global = find_global(instance, name);
  JS_FreeCString(ctx, name);
  if (global == NULL) {
    return JS_ThrowTypeError(ctx, "unknown WebAssembly global");
  }
  wasm_val_t value = {0};
  wasm_global_get(global, &value);
  wasm_globaltype_t *type = wasm_global_type(global);
  JSValue object = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, object, "type",
                    JS_NewInt32(ctx, (int32_t)global_type_id(value.kind)));
  JS_SetPropertyStr(ctx, object, "mutable",
                    JS_NewBool(ctx, type != NULL &&
                               wasm_globaltype_mutability(type) == WASM_VAR));
  wasm_globaltype_delete(type);
  JS_SetPropertyStr(ctx, object, "value", value_from_wasm(ctx, &value));
  return object;
}

static JSValue native_set_global(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  wasm_global_t *global = find_global(instance, name);
  JS_FreeCString(ctx, name);
  if (global == NULL) {
    return JS_ThrowTypeError(ctx, "unknown WebAssembly global");
  }
  int32_t numeric = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &numeric, argv[2]);
  }
  wasm_val_t value;
  if (argc < 4 || !value_to_wasm(ctx, instance->state, argv[3],
                                 global_kind((uint32_t)numeric), &value)) {
    return JS_ThrowTypeError(ctx, "unsupported WebAssembly global type");
  }
  wasm_global_set(global, &value);
  return JS_UNDEFINED;
}

static JSValue native_export_kind(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  uint32_t index = find_export(instance, name);
  JS_FreeCString(ctx, name);
  if (index == UINT32_MAX) {
    return JS_NewString(ctx, "");
  }
  wasm_externkind_t kind = wasm_extern_kind(instance->exports.data[index]);
  const char *text = "";
  switch (kind) {
    case WASM_EXTERN_FUNC: text = "function"; break;
    case WASM_EXTERN_MEMORY: text = "memory"; break;
    case WASM_EXTERN_GLOBAL: text = "global"; break;
    case WASM_EXTERN_TABLE: text = "table"; break;
    default: break;
  }
  return JS_NewString(ctx, text);
}

static JSValue native_memory_buffer(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  for (uint32_t i = 0; i < instance->exports.num_elems; i++) {
    if (wasm_extern_kind(instance->exports.data[i]) == WASM_EXTERN_MEMORY) {
      wasm_memory_t *memory = wasm_extern_as_memory(instance->exports.data[i]);
      uint8_t *base = wasm_memory_data(memory);
      size_t size = (size_t)wasm_memory_size(memory) * 65536;
      if (base == NULL) {
        return JS_NULL;
      }
      JSValue buffer = JS_NewArrayBuffer(ctx, base, size, NULL, NULL, false);
      if (instance->buffer_count == instance->buffer_cap) {
        size_t cap = instance->buffer_cap != 0 ? instance->buffer_cap * 2 : 4;
        JSValue *grown = realloc(instance->buffers, cap * sizeof(*grown));
        if (grown != NULL) {
          instance->buffers = grown;
          instance->buffer_cap = cap;
        }
      }
      if (instance->buffer_count < instance->buffer_cap) {
        instance->buffers[instance->buffer_count++] = JS_DupValue(ctx, buffer);
      }
      return buffer;
    }
  }
  return JS_NULL;
}

static JSValue native_memory_size(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  for (uint32_t i = 0; i < instance->exports.num_elems; i++) {
    if (wasm_extern_kind(instance->exports.data[i]) == WASM_EXTERN_MEMORY) {
      wasm_memory_t *memory = wasm_extern_as_memory(instance->exports.data[i]);
      return JS_NewInt64(ctx, (int64_t)wasm_memory_size(memory) * 65536);
    }
  }
  return JS_NewInt64(ctx, 0);
}

static JSValue invoke_export(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  int64_t instance_id = 0;
  JS_ToInt64(ctx, &instance_id, func_data[0]);
  wasm_record_t *instance = find_instance((uint64_t)instance_id);
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "WebAssembly instance has been destroyed");
  }
  const char *name = JS_ToCString(ctx, func_data[1]);
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  uint32_t index = find_export(instance, name);
  JS_FreeCString(ctx, name);
  if (index == UINT32_MAX ||
      wasm_extern_kind(instance->exports.data[index]) != WASM_EXTERN_FUNC) {
    return wasm_error(ctx, "ERR_WASM_LINK", "unknown WebAssembly function export");
  }
  wasm_func_t *function = wasm_extern_as_func(instance->exports.data[index]);
  wasm_functype_t *type = wasm_func_type(function);
  if (type == NULL) {
    return wasm_error(ctx, "ERR_WASM_LINK", "unavailable WebAssembly function export");
  }
  const wasm_valtype_vec_t *params = wasm_functype_params(type);
  const wasm_valtype_vec_t *results = wasm_functype_results(type);
  uint32_t param_count = params != NULL ? (uint32_t)params->num_elems : 0;
  uint32_t result_count = results != NULL ? (uint32_t)results->num_elems : 0;
  if ((uint32_t)argc != param_count) {
    wasm_functype_delete(type);
    return wasm_error(ctx, "ERR_WASM_LINK", "argument count mismatch");
  }
  wasm_val_t *args = param_count != 0 ? calloc(param_count, sizeof(*args)) : NULL;
  wasm_val_t *rets = result_count != 0 ? calloc(result_count, sizeof(*rets)) : NULL;
  if ((param_count != 0 && args == NULL) ||
      (result_count != 0 && rets == NULL)) {
    free(args);
    free(rets);
    wasm_functype_delete(type);
    return JS_ThrowOutOfMemory(ctx);
  }
  for (uint32_t i = 0; i < param_count; i++) {
    wasm_valkind_t kind = wasm_valtype_kind(params->data[i]);
    if (!value_to_wasm(ctx, instance->state, argv[i], kind, &args[i])) {
      free(args);
      free(rets);
      wasm_functype_delete(type);
      return JS_ThrowTypeError(ctx, "invalid WebAssembly argument");
    }
  }
  wasm_val_vec_t args_vec;
  wasm_val_vec_t results_vec;
  args_vec.size = param_count;
  args_vec.data = args;
  args_vec.num_elems = param_count;
  args_vec.size_of_elem = sizeof(wasm_val_t);
  args_vec.lock = NULL;
  results_vec.size = result_count;
  results_vec.data = rets;
  results_vec.num_elems = 0;
  results_vec.size_of_elem = sizeof(wasm_val_t);
  results_vec.lock = NULL;
  wasm_trap_t *trap = wasm_func_call(function, &args_vec, &results_vec);
  wasm_functype_delete(type);
  free(args);
  if (trap != NULL) {
    free(rets);
    return wasm_module_error(ctx, instance->state->store, trap,
                             "WebAssembly runtime error");
  }
  JSValue output = JS_UNDEFINED;
  if (result_count == 1) {
    output = value_from_wasm(ctx, &rets[0]);
  } else if (result_count > 1) {
    output = JS_NewArray(ctx);
    for (uint32_t i = 0; i < result_count; i++) {
      JS_SetPropertyUint32(ctx, output, i, value_from_wasm(ctx, &rets[i]));
    }
  }
  free(rets);
  return output;
}

static JSValue native_make_function(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_record_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "makeFunction requires a name");
  }
  JSValue data[2];
  data[0] = JS_NewInt64(ctx, (int64_t)instance->id);
  data[1] = JS_DupValue(ctx, argv[1]);
  JSValue function = JS_NewCFunctionData(ctx, invoke_export, 0, 0, 2, data);
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  return function;
}

static void wasm_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  wasm_context_state_t **link = &contexts;
  wasm_context_state_t *state = NULL;
  while (*link != NULL) {
    if ((*link)->context == context) {
      state = *link;
      *link = state->next;
      break;
    }
    link = &(*link)->next;
  }
  for (size_t i = instance_count; i > 0; i--) {
    wasm_record_t *instance = instances[i - 1];
    if (instance->context != context) {
      continue;
    }
    remove_instance(instance);
    wasm_extern_vec_delete(&instance->exports);
    wasm_extern_vec_delete(&instance->externs);
    wasm_instance_delete(instance->instance);
    wasm_module_delete(instance->module);
    for (uint32_t n = 0; n < instance->export_count; n++) {
      free(instance->export_names[n]);
    }
    free(instance->export_names);
    for (uint32_t n = 0; n < instance->import_global_count; n++) {
      free(instance->import_global_names[n]);
    }
    free(instance->import_global_names);
    free(instance->import_globals);
    for (size_t b = 0; b < instance->buffer_count; b++) {
      JS_FreeValue(jsrt_context_js(context), instance->buffers[b]);
    }
    free(instance->buffers);
    free(instance->export_table_names);
    free(instance->export_table_ids);
    free(instance);
  }
  wasm_ref_holder_t **holder = &ref_holders;
  while (*holder != NULL) {
    if (state != NULL && (*holder)->state == state) {
      wasm_ref_holder_t *next = (*holder)->next;
      wasm_ref_delete((*holder)->ref);
      free(*holder);
      *holder = next;
      continue;
    }
    holder = &(*holder)->next;
  }
  for (size_t i = table_count; i > 0; i--) {
    wasm_table_record_t *table = tables[i - 1];
    if (table->context != context) {
      continue;
    }
    for (size_t n = 0; n < table_count; n++) {
      if (tables[n] == table) {
        tables[n] = tables[--table_count];
        break;
      }
    }
    if (table->owned && table->table != NULL) {
      wasm_table_delete(table->table);
    }
    free(table);
  }
  if (state != NULL) {
    if (state->store != NULL) {
      wasm_store_delete(state->store);
    }
    if (state->engine != NULL) {
      wasm_engine_delete(state->engine);
    }
    free(state);
  }
}

int jsrt_wasm_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, wasm_cleanup, context);
  JSContext *ctx = jsrt_context_js(context);
  wasm_context_state_t *state = calloc(1, sizeof(*state));
  if (state == NULL) {
    return -1;
  }
  state->context = context;
  state->engine = wasm_engine_new();
  if (state->engine == NULL) {
    free(state);
    return -1;
  }
  state->store = wasm_store_new(state->engine);
  if (state->store == NULL) {
    wasm_engine_delete(state->engine);
    free(state);
    return -1;
  }
  state->next = contexts;
  contexts = state;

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
  DEFINE("validate", native_validate, 1);
  DEFINE("instantiate", native_instantiate, 2);
  DEFINE("exportKind", native_export_kind, 2);
  DEFINE("getGlobal", native_get_global, 2);
  DEFINE("setGlobal", native_set_global, 4);
  DEFINE("makeFunction", native_make_function, 2);
  DEFINE("memoryBuffer", native_memory_buffer, 1);
  DEFINE("memorySize", native_memory_size, 1);
  DEFINE("memoryGrow", native_memory_grow, 2);
  DEFINE("tableCreate", native_table_create, 1);
  DEFINE("tableLength", native_table_length, 1);
  DEFINE("tableGet", native_table_get, 2);
  DEFINE("tableSet", native_table_set, 3);
  DEFINE("tableGrow", native_table_grow, 3);
  DEFINE("tableForExport", native_table_for_export, 2);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_wasm", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:wasm", jsrt_wasm_qbc,
                                      jsrt_wasm_qbc_size);
}
