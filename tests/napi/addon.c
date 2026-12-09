/* Minimal N-API test addon (napi_register_module_v1). */
#include <node_api.h>
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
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

typedef struct {
  int value;
} Counter;

static void CounterFinalize(napi_env env, void *data, void *hint) {
  (void)env;
  (void)hint;
  free(data);
}

static napi_value CounterConstructor(napi_env env, napi_callback_info info) {
  napi_value self;
  napi_get_cb_info(env, info, NULL, NULL, &self, NULL);
  Counter *counter = calloc(1, sizeof(*counter));
  if (counter == NULL) {
    napi_throw_error(env, NULL, "out of memory");
    return NULL;
  }
  counter->value = 0;
  napi_wrap(env, self, counter, CounterFinalize, NULL, NULL);
  return self;
}

static napi_value CounterIncrement(napi_env env, napi_callback_info info) {
  napi_value self;
  napi_get_cb_info(env, info, NULL, NULL, &self, NULL);
  void *data = NULL;
  napi_unwrap(env, self, &data);
  Counter *counter = data;
  counter->value++;
  napi_value result;
  napi_create_int32(env, counter->value, &result);
  return result;
}

static napi_value CounterValue(napi_env env, napi_callback_info info) {
  napi_value self;
  napi_get_cb_info(env, info, NULL, NULL, &self, NULL);
  void *data = NULL;
  napi_unwrap(env, self, &data);
  Counter *counter = data;
  napi_value result;
  napi_create_int32(env, counter->value, &result);
  return result;
}

typedef struct {
  napi_threadsafe_function function;
  intptr_t value;
} ThreadArgs;

static void ThreadsafeCallJs(napi_env env, napi_value callback, void *context,
                             void *data) {
  (void)context;
  napi_value argument;
  napi_create_int64(env, (intptr_t)data, &argument);
  napi_value undefined;
  napi_get_undefined(env, &undefined);
  napi_call_function(env, undefined, callback, 1, &argument, NULL);
}

static void *ThreadMain(void *arg) {
  ThreadArgs *arguments = arg;
  napi_call_threadsafe_function(arguments->function, (void *)arguments->value,
                                napi_tsfn_nonblocking);
  napi_release_threadsafe_function(arguments->function, napi_tsfn_release);
  free(arguments);
  return NULL;
}

static napi_value StartThread(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2];
  napi_get_cb_info(env, info, &argc, args, NULL, NULL);
  napi_valuetype type;
  napi_typeof(env, args[0], &type);
  if (type != napi_function) {
    napi_throw_type_error(env, NULL, "callback must be a function");
    return NULL;
  }
  int64_t value = 0;
  napi_get_value_int64(env, args[1], &value);
  napi_threadsafe_function function;
  napi_status status = napi_create_threadsafe_function(
      env, args[0], NULL, NULL, 0, 1, NULL, NULL, NULL, ThreadsafeCallJs,
      &function);
  if (status != napi_ok) {
    napi_throw_error(env, NULL, "unable to create the threadsafe function");
    return NULL;
  }
  ThreadArgs *arguments = calloc(1, sizeof(*arguments));
  arguments->function = function;
  arguments->value = (intptr_t)value;
  pthread_t thread;
  if (pthread_create(&thread, NULL, ThreadMain, arguments) != 0) {
    napi_release_threadsafe_function(function, napi_tsfn_release);
    free(arguments);
    napi_throw_error(env, NULL, "unable to start the worker thread");
    return NULL;
  }
  pthread_detach(thread);
  napi_value undefined;
  napi_get_undefined(env, &undefined);
  return undefined;
}

NAPI_MODULE_INIT() {
  napi_value function;
  napi_create_function(env, "add", NAPI_AUTO_LENGTH, Add, NULL, &function);
  napi_set_named_property(env, exports, "add", function);
  napi_create_function(env, "greet", NAPI_AUTO_LENGTH, Greet, NULL, &function);
  napi_set_named_property(env, exports, "greet", function);
  napi_create_function(env, "makeObject", NAPI_AUTO_LENGTH, MakeObject, NULL, &function);
  napi_set_named_property(env, exports, "makeObject", function);
  napi_property_descriptor counter_properties[] = {
      { .utf8name = "increment", .method = CounterIncrement, .attributes = napi_default },
      { .utf8name = "value", .getter = CounterValue, .attributes = napi_default },
  };
  napi_value counter_class;
  napi_status class_status = napi_define_class(
      env, "Counter", NAPI_AUTO_LENGTH, CounterConstructor, NULL,
      sizeof(counter_properties) / sizeof(counter_properties[0]),
      counter_properties, &counter_class);
  if (class_status != napi_ok) {
    napi_throw_error(env, NULL, "unable to define the Counter class");
    return NULL;
  }
  napi_set_named_property(env, exports, "Counter", counter_class);
  napi_value defined_value;
  napi_create_int32(env, 42, &defined_value);
  napi_property_descriptor defined_properties[] = {
      { .utf8name = "definedValue", .value = defined_value, .attributes = napi_default },
  };
  napi_define_properties(env, exports, 1, defined_properties);
  napi_create_function(env, "startThread", NAPI_AUTO_LENGTH, StartThread, NULL,
                       &function);
  napi_set_named_property(env, exports, "startThread", function);
  return exports;
}
