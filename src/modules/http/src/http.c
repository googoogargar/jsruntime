/* Registers node:http and the llhttp-backed parser primitives. */
#include "http/module.h"

#include <stdint.h>

#include "context.h"
#include "http_client.h"
#include "http_parser.h"
#include "internal/builtin_module.h"
#include "quickjs.h"

extern const uint8_t jsrt_http_qbc[];
extern const uint32_t jsrt_http_qbc_size;

static JSValue native_create_parser(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return jsrt_http_parser_create(ctx);
}

static JSValue native_feed(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "feed requires (parser, buffer)");
  }
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_EXCEPTION;
  }
  size_t length = 0;
  uint8_t *data = JS_GetArrayBuffer(ctx, &length, argv[1]);
  if (data == NULL) {
    size_t offset = 0;
    size_t byte_length = 0;
    size_t bytes_per_element = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, argv[1], &offset, &byte_length,
                                            &bytes_per_element);
    if (JS_IsException(buffer)) {
      JS_FreeValue(ctx, buffer);
      return JS_ThrowTypeError(ctx, "feed requires an ArrayBuffer");
    }
    size_t total = 0;
    data = JS_GetArrayBuffer(ctx, &total, buffer);
    JS_FreeValue(ctx, buffer);
    if (data == NULL) {
      return JS_ThrowTypeError(ctx, "feed requires an ArrayBuffer");
    }
    return jsrt_http_parser_feed(ctx, (uint64_t)id, (const char *)data + offset,
                                 byte_length);
  }
  return jsrt_http_parser_feed(ctx, (uint64_t)id, (const char *)data, length);
}

static JSValue native_destroy_parser(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc >= 1) {
    int64_t id = 0;
    if (JS_ToInt64(ctx, &id, argv[0]) == 0) {
      jsrt_http_parser_destroy((uint64_t)id);
    }
  }
  return JS_UNDEFINED;
}

int jsrt_http_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JS_DefinePropertyValueStr(
      ctx, native, "createParser",
      JS_NewCFunction(ctx, native_create_parser, "createParser", 0),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "feed", JS_NewCFunction(ctx, native_feed, "feed", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "destroyParser",
      JS_NewCFunction(ctx, native_destroy_parser, "destroyParser", 1),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  jsrt_http_client_install(context, ctx, native);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_http", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:http", jsrt_http_qbc,
                                      jsrt_http_qbc_size);
}
