/*
 * node:url native bridge.
 *
 * Backed by the locally amalgamated ada library (3rdParty/ada). Each JS URL
 * object wraps an ada::url_aggregator; getters/setters map directly onto ada's
 * WHATWG URL implementation, so parsing and component updates follow the
 * specification without re-implementing it in JavaScript.
 */
#include <cstdlib>
#include <string>
#include <string_view>

#include "context.h"
#include "quickjs.h"
#include "url_native.h"

#include <ada.h>

namespace {

enum UrlField {
  kFieldHref = 1,
  kFieldProtocol,
  kFieldUsername,
  kFieldPassword,
  kFieldHost,
  kFieldHostname,
  kFieldPort,
  kFieldPathname,
  kFieldSearch,
  kFieldHash,
  kFieldOrigin,
};

JSClassID g_url_class_id;
bool g_url_class_created = false;

using UrlHandle = ada::url_aggregator;

UrlHandle *get_url(JSContext *ctx, JSValueConst value) {
  return static_cast<UrlHandle *>(JS_GetOpaque2(ctx, value, g_url_class_id));
}

void url_finalizer(JSRuntime *rt, JSValue value) {
  (void)rt;
  auto *url = static_cast<UrlHandle *>(JS_GetOpaque(value, g_url_class_id));
  delete url;
}

const JSClassDef kUrlClass = {
    .class_name = "URL",
    .finalizer = url_finalizer,
};

void ensure_url_class(JSContext *ctx) {
  if (!g_url_class_created) {
    JS_NewClassID(&g_url_class_id);
    g_url_class_created = true;
  }
  (void)JS_NewClass(JS_GetRuntime(ctx), g_url_class_id, &kUrlClass);
}

bool to_utf8(JSContext *ctx, JSValueConst value, std::string &out) {
  size_t length = 0;
  const char *text = JS_ToCStringLen(ctx, &length, value);
  if (text == nullptr) {
    return false;
  }
  out.assign(text, length);
  JS_FreeCString(ctx, text);
  return true;
}

/* Parse input with an optional base. Returns nullopt-like nullptr on failure. */
UrlHandle *parse_url(JSContext *ctx, int argc, JSValueConst *argv) {
  std::string input;
  if (argc < 1 || !to_utf8(ctx, argv[0], input)) {
    return nullptr;
  }
  UrlHandle base;
  UrlHandle *base_ptr = nullptr;
  if (argc >= 2 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
    std::string base_input;
    if (!to_utf8(ctx, argv[1], base_input)) {
      return nullptr;
    }
    auto parsed_base = ada::parse<UrlHandle>(base_input);
    if (!parsed_base) {
      return nullptr;
    }
    base = std::move(*parsed_base);
    base_ptr = &base;
  }
  auto parsed = ada::parse<UrlHandle>(input, base_ptr);
  if (!parsed) {
    return nullptr;
  }
  return new UrlHandle(std::move(*parsed));
}

JSValue native_parse(JSContext *ctx, JSValueConst this_val, int argc,
                     JSValueConst *argv) {
  (void)this_val;
  ensure_url_class(ctx);
  UrlHandle *url = parse_url(ctx, argc, argv);
  if (url == nullptr) {
    return JS_NULL;
  }
  JSValue object = JS_NewObjectClass(ctx, g_url_class_id);
  if (JS_IsException(object)) {
    delete url;
    return object;
  }
  JS_SetOpaque(object, url);
  return object;
}

JSValue native_can_parse(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv) {
  (void)this_val;
  UrlHandle *url = parse_url(ctx, argc, argv);
  if (url == nullptr) {
    return JS_FALSE;
  }
  delete url;
  return JS_TRUE;
}

JSValue native_get(JSContext *ctx, JSValueConst this_val, int argc,
                   JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "get requires (url, field)");
  }
  UrlHandle *url = get_url(ctx, argv[0]);
  if (url == nullptr) {
    return JS_ThrowTypeError(ctx, "invalid URL object");
  }
  int32_t field = 0;
  if (JS_ToInt32(ctx, &field, argv[1]) < 0) {
    return JS_EXCEPTION;
  }
  std::string value;
  switch (field) {
    case kFieldHref:
      value = std::string(url->get_href());
      break;
    case kFieldProtocol:
      value = std::string(url->get_protocol());
      break;
    case kFieldUsername:
      value = std::string(url->get_username());
      break;
    case kFieldPassword:
      value = std::string(url->get_password());
      break;
    case kFieldHost:
      value = std::string(url->get_host());
      break;
    case kFieldHostname:
      value = std::string(url->get_hostname());
      break;
    case kFieldPort:
      value = std::string(url->get_port());
      break;
    case kFieldPathname:
      value = std::string(url->get_pathname());
      break;
    case kFieldSearch:
      value = std::string(url->get_search());
      break;
    case kFieldHash:
      value = std::string(url->get_hash());
      break;
    case kFieldOrigin:
      value = url->get_origin();
      break;
    default:
      return JS_ThrowRangeError(ctx, "unknown URL field %d", field);
  }
  return JS_NewStringLen(ctx, value.c_str(), value.size());
}

JSValue native_set(JSContext *ctx, JSValueConst this_val, int argc,
                   JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "set requires (url, field, value)");
  }
  UrlHandle *url = get_url(ctx, argv[0]);
  if (url == nullptr) {
    return JS_ThrowTypeError(ctx, "invalid URL object");
  }
  int32_t field = 0;
  if (JS_ToInt32(ctx, &field, argv[1]) < 0) {
    return JS_EXCEPTION;
  }
  std::string value;
  if (!to_utf8(ctx, argv[2], value)) {
    return JS_EXCEPTION;
  }
  bool changed = false;
  switch (field) {
    case kFieldHref:
      changed = url->set_href(value);
      break;
    case kFieldProtocol:
      changed = url->set_protocol(value);
      break;
    case kFieldUsername:
      changed = url->set_username(value);
      break;
    case kFieldPassword:
      changed = url->set_password(value);
      break;
    case kFieldHost:
      changed = url->set_host(value);
      break;
    case kFieldHostname:
      changed = url->set_hostname(value);
      break;
    case kFieldPort:
      changed = url->set_port(value);
      break;
    case kFieldPathname:
      changed = url->set_pathname(value);
      break;
    case kFieldSearch:
      url->set_search(value);
      changed = true;
      break;
    case kFieldHash:
      url->set_hash(value);
      changed = true;
      break;
    default:
      return JS_ThrowRangeError(ctx, "unknown URL field %d", field);
  }
  return JS_NewBool(ctx, changed);
}

int jsrt_url_native_install_impl(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  ensure_url_class(ctx);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JS_DefinePropertyValueStr(
      ctx, native, "parse",
      JS_NewCFunction(ctx, native_parse, "parse", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "get", JS_NewCFunction(ctx, native_get, "get", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "set", JS_NewCFunction(ctx, native_set, "set", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "canParse",
      JS_NewCFunction(ctx, native_can_parse, "canParse", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_url", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return 0;
}

}  // namespace

extern "C" int jsrt_url_native_install(jsrt_context_t *context) {
  return jsrt_url_native_install_impl(context);
}
