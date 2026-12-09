/* Minimal N-API test addon (napi_register_module_v1). */
#include <node_api.h>
#include <stdio.h>
#include <string.h>

static napi_value Add(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2];
  napi_get_cb_info(env, info, &argc, args, NULL, NULL);
  int32_t left = 0;
  int32_t right = 0;
  napi_get_value_int32(env, args[0], &left);
  napi_get_value_int32(env, args[1], &right);
  napi_value result;
  napi_create_int32(env, left + right, &result);
  return result;
}

static napi_value Greet(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1];
  napi_get_cb_info(env, info, &argc, args, NULL, NULL);
  char name[64];
  size_t length = 0;
  napi_get_value_string_utf8(env, args[0], name, sizeof(name), &length);
  char output[128];
  snprintf(output, sizeof(output), "hello %s", name);
  napi_value result;
  napi_create_string_utf8(env, output, NAPI_AUTO_LENGTH, &result);
  return result;
}

static napi_value MakeObject(napi_env env, napi_callback_info info) {
  (void)info;
  napi_value object;
  napi_value value;
  napi_create_object(env, &object);
  napi_create_int32(env, 42, &value);
  napi_set_named_property(env, object, "answer", value);
  return object;
}

NAPI_MODULE_INIT() {
  napi_value function;
  napi_create_function(env, "add", NAPI_AUTO_LENGTH, Add, NULL, &function);
  napi_set_named_property(env, exports, "add", function);
  napi_create_function(env, "greet", NAPI_AUTO_LENGTH, Greet, NULL, &function);
  napi_set_named_property(env, exports, "greet", function);
  napi_create_function(env, "makeObject", NAPI_AUTO_LENGTH, MakeObject, NULL, &function);
  napi_set_named_property(env, exports, "makeObject", function);
  return exports;
}
