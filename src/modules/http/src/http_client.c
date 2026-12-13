/*
 * HTTP client via OkHttp (JNI).
 *
 * JS calls native.request(); the C layer hands the request to the Java
 * HttpBridge, which runs it on OkHttp's dispatcher. Results arrive on OkHttp
 * threads through JNI callbacks and are posted to the event loop with
 * jsrt_loop_post_threadsafe(), where the promise is settled on the loop thread.
 */
#define _GNU_SOURCE
#include "http_client.h"

#include <jni.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/jni_env.h"
#include "jsrt/loop.h"
#include "quickjs.h"

typedef struct {
  uint64_t id;
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
} http_token_t;

typedef struct {
  uint64_t id;
  jsrt_context_t *context;
  JSValue callback;
} ws_token_t;

typedef struct {
  uint64_t id;
  jsrt_context_t *context;
  JSValue callback;
} sse_token_t;

static ws_token_t **ws_tokens;
static size_t ws_token_count;
static size_t ws_token_cap;
static uint64_t next_ws_token_id;
static pthread_mutex_t ws_token_lock = PTHREAD_MUTEX_INITIALIZER;
static sse_token_t **sse_tokens;
static size_t sse_token_count;
static size_t sse_token_cap;
static uint64_t next_sse_token_id;
static pthread_mutex_t sse_token_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
  http_token_t *token;
  int status;
  char *status_message;
  char **names;
  char **values;
  size_t header_count;
  char **trailer_names;
  char **trailer_values;
  size_t trailer_count;
  unsigned char *body;
  size_t body_len;
  char *error;
} http_result_t;

static http_token_t **tokens;
static size_t token_count;
static size_t token_cap;
static uint64_t next_token_id;
static pthread_mutex_t token_lock = PTHREAD_MUTEX_INITIALIZER;

static http_token_t *take_token(uint64_t id) {
  http_token_t *found = NULL;
  pthread_mutex_lock(&token_lock);
  for (size_t i = 0; i < token_count; i++) {
    if (tokens[i]->id != id) {
      continue;
    }
    found = tokens[i];
    tokens[i] = tokens[--token_count];
    break;
  }
  pthread_mutex_unlock(&token_lock);
  return found;
}

static char *jstring_copy(JNIEnv *env, jstring value) {
  if (value == NULL) {
    return NULL;
  }
  const char *chars = (*env)->GetStringUTFChars(env, value, NULL);
  if (chars == NULL) {
    return NULL;
  }
  char *copy = strdup(chars);
  (*env)->ReleaseStringUTFChars(env, value, chars);
  return copy;
}

static void free_result(http_result_t *result) {
  if (result->status_message != NULL) free(result->status_message);
  for (size_t i = 0; i < result->header_count; i++) {
    free(result->names[i]);
    free(result->values[i]);
  }
  free(result->names);
  free(result->values);
  for (size_t i = 0; i < result->trailer_count; i++) {
    free(result->trailer_names[i]);
    free(result->trailer_values[i]);
  }
  free(result->trailer_names);
  free(result->trailer_values);
  free(result->body);
  free(result->error);
  free(result);
}

static void deliver(void *arg) {
  http_result_t *result = arg;
  http_token_t *token = result->token;
  JSContext *ctx = jsrt_context_js(token->context);
  if (result->error != NULL) {
    JSValue error = JS_NewError(ctx);
    JS_DefinePropertyValueStr(ctx, error, "message",
                              JS_NewString(ctx, result->error),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, error, "code",
                              JS_NewString(ctx, "ERR_HTTP_REQUEST_FAILED"),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, error, "syscall",
                              JS_NewString(ctx, "http.request"),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JSValue rejected = JS_Call(ctx, token->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue response = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, response, "statusCode",
                      JS_NewInt32(ctx, result->status));
    JS_SetPropertyStr(ctx, response, "statusMessage",
                      JS_NewString(ctx, result->status_message != NULL
                                           ? result->status_message
                                           : ""));
    JSValue headers = JS_NewArray(ctx);
    for (size_t i = 0; i < result->header_count; i++) {
      JSValue pair = JS_NewArray(ctx);
      JS_SetPropertyUint32(ctx, pair, 0,
                           JS_NewString(ctx, result->names[i] != NULL
                                               ? result->names[i]
                                               : ""));
      JS_SetPropertyUint32(ctx, pair, 1,
                           JS_NewString(ctx, result->values[i] != NULL
                                               ? result->values[i]
                                               : ""));
      JS_SetPropertyUint32(ctx, headers, (uint32_t)i, pair);
    }
    JS_SetPropertyStr(ctx, response, "headers", headers);
    JSValue trailers = JS_NewArray(ctx);
    for (size_t i = 0; i < result->trailer_count; i++) {
      JSValue pair = JS_NewArray(ctx);
      JS_SetPropertyUint32(ctx, pair, 0,
                           JS_NewString(ctx, result->trailer_names[i] != NULL
                                               ? result->trailer_names[i]
                                               : ""));
      JS_SetPropertyUint32(ctx, pair, 1,
                           JS_NewString(ctx, result->trailer_values[i] != NULL
                                               ? result->trailer_values[i]
                                               : ""));
      JS_SetPropertyUint32(ctx, trailers, (uint32_t)i, pair);
    }
    JS_SetPropertyStr(ctx, response, "trailers", trailers);
    JS_SetPropertyStr(ctx, response, "body",
                      JS_NewArrayBufferCopy(ctx, result->body, result->body_len));
    JSValue resolved = JS_Call(ctx, token->resolve, JS_UNDEFINED, 1, &response);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, response);
  }
  JS_FreeValue(ctx, token->resolve);
  JS_FreeValue(ctx, token->reject);
  jsrt_loop_unref(jsrt_context_loop(token->context));
  free(token);
  free_result(result);
}

static void post_result(http_result_t *result) {
  http_token_t *token = result->token;
  JSContext *ctx = jsrt_context_js(token->context);
  if (jsrt_loop_post_threadsafe(jsrt_context_loop(token->context), deliver,
                                result) != JSRT_OK) {
    /* The loop is gone: release the JavaScript references directly. */
    JS_FreeValue(ctx, token->resolve);
    JS_FreeValue(ctx, token->reject);
    free(token);
    free_result(result);
  }
}

/* ------------------------------------------------------------------------- */
/* JNI callbacks (called from OkHttp threads)                                */
/* ------------------------------------------------------------------------- */

JNIEXPORT void JNICALL Java_dev_jsruntime_HttpBridge_nativeComplete(
    JNIEnv *env, jclass clazz, jlong token_id, jint status, jstring message,
    jobjectArray names, jobjectArray values, jbyteArray body,
    jobjectArray trailer_names, jobjectArray trailer_values) {
  (void)clazz;
  http_token_t *token = take_token((uint64_t)token_id);
  if (token == NULL) {
    return;
  }
  http_result_t *result = calloc(1, sizeof(*result));
  if (result == NULL) {
    JS_FreeValue(jsrt_context_js(token->context), token->resolve);
    JS_FreeValue(jsrt_context_js(token->context), token->reject);
    free(token);
    return;
  }
  result->token = token;
  result->status = status;
  result->status_message = jstring_copy(env, message);
  if (names != NULL && values != NULL) {
    jsize count = (*env)->GetArrayLength(env, names);
    if ((*env)->GetArrayLength(env, values) < count) {
      count = (*env)->GetArrayLength(env, values);
    }
    if (count > 0) {
      result->names = calloc((size_t)count, sizeof(char *));
      result->values = calloc((size_t)count, sizeof(char *));
      if (result->names != NULL && result->values != NULL) {
        for (jsize i = 0; i < count; i++) {
          jstring name = (jstring)(*env)->GetObjectArrayElement(env, names, i);
          jstring value = (jstring)(*env)->GetObjectArrayElement(env, values, i);
          result->names[i] = jstring_copy(env, name);
          result->values[i] = jstring_copy(env, value);
          if (name != NULL) (*env)->DeleteLocalRef(env, name);
          if (value != NULL) (*env)->DeleteLocalRef(env, value);
        }
        result->header_count = (size_t)count;
      }
    }
  }
  if (trailer_names != NULL && trailer_values != NULL) {
    jsize count = (*env)->GetArrayLength(env, trailer_names);
    if ((*env)->GetArrayLength(env, trailer_values) < count) {
      count = (*env)->GetArrayLength(env, trailer_values);
    }
    if (count > 0) {
      result->trailer_names = calloc((size_t)count, sizeof(char *));
      result->trailer_values = calloc((size_t)count, sizeof(char *));
      if (result->trailer_names != NULL && result->trailer_values != NULL) {
        for (jsize i = 0; i < count; i++) {
          jstring name = (jstring)(*env)->GetObjectArrayElement(env, trailer_names, i);
          jstring value = (jstring)(*env)->GetObjectArrayElement(env, trailer_values, i);
          result->trailer_names[i] = jstring_copy(env, name);
          result->trailer_values[i] = jstring_copy(env, value);
          if (name != NULL) (*env)->DeleteLocalRef(env, name);
          if (value != NULL) (*env)->DeleteLocalRef(env, value);
        }
        result->trailer_count = (size_t)count;
      }
    }
  }
  if (body != NULL) {
    jsize length = (*env)->GetArrayLength(env, body);
    result->body = malloc((size_t)(length > 0 ? length : 1));
    if (result->body != NULL) {
      (*env)->GetByteArrayRegion(env, body, 0, length,
                                 (jbyte *)result->body);
      result->body_len = (size_t)length;
    }
  }
  post_result(result);
}

JNIEXPORT void JNICALL Java_dev_jsruntime_HttpBridge_nativeError(
    JNIEnv *env, jclass clazz, jlong token_id, jstring message) {
  (void)clazz;
  http_token_t *token = take_token((uint64_t)token_id);
  if (token == NULL) {
    return;
  }
  http_result_t *result = calloc(1, sizeof(*result));
  if (result == NULL) {
    JS_FreeValue(jsrt_context_js(token->context), token->resolve);
    JS_FreeValue(jsrt_context_js(token->context), token->reject);
    free(token);
    return;
  }
  result->token = token;
  result->error = jstring_copy(env, message);
  if (result->error == NULL) {
    result->error = strdup("HTTP request failed");
  }
  post_result(result);
}

static void http_client_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  pthread_mutex_lock(&token_lock);
  for (size_t i = token_count; i > 0; i--) {
    http_token_t *token = tokens[i - 1];
    if (token->context != context) {
      continue;
    }
    tokens[i - 1] = tokens[--token_count];
    JSContext *ctx = jsrt_context_js(context);
    JS_FreeValue(ctx, token->resolve);
    JS_FreeValue(ctx, token->reject);
    free(token);
  }
  pthread_mutex_unlock(&token_lock);
  pthread_mutex_lock(&ws_token_lock);
  for (size_t i = ws_token_count; i > 0; i--) {
    ws_token_t *token = ws_tokens[i - 1];
    if (token->context != context) {
      continue;
    }
    ws_tokens[i - 1] = ws_tokens[--ws_token_count];
    JS_FreeValue(jsrt_context_js(context), token->callback);
    free(token);
  }
  pthread_mutex_unlock(&ws_token_lock);
  pthread_mutex_lock(&sse_token_lock);
  for (size_t i = sse_token_count; i > 0; i--) {
    sse_token_t *token = sse_tokens[i - 1];
    if (token->context != context) {
      continue;
    }
    sse_tokens[i - 1] = sse_tokens[--sse_token_count];
    JS_FreeValue(jsrt_context_js(context), token->callback);
    free(token);
  }
  pthread_mutex_unlock(&sse_token_lock);
}

/* ------------------------------------------------------------------------- */
/* Native request entry point                                                */
/* ------------------------------------------------------------------------- */

static int header_array(JSContext *ctx, JSValueConst value, jobjectArray *names,
                        jobjectArray *values, JNIEnv *env, size_t *count_out) {
  *names = NULL;
  *values = NULL;
  *count_out = 0;
  if (!JS_IsArray(ctx, value)) {
    return 0;
  }
  uint32_t length = 0;
  JSValue length_value = JS_GetPropertyStr(ctx, value, "length");
  JS_ToUint32(ctx, &length, length_value);
  JS_FreeValue(ctx, length_value);
  if (length == 0) {
    return 0;
  }
  jclass string_class = (*env)->FindClass(env, "java/lang/String");
  if (string_class == NULL) {
    return -1;
  }
  jobjectArray name_array =
      (*env)->NewObjectArray(env, (jsize)length, string_class, NULL);
  jobjectArray value_array =
      (*env)->NewObjectArray(env, (jsize)length, string_class, NULL);
  (*env)->DeleteLocalRef(env, string_class);
  if (name_array == NULL || value_array == NULL) {
    return -1;
  }
  for (uint32_t i = 0; i < length; i++) {
    JSValue pair = JS_GetPropertyUint32(ctx, value, i);
    JSValue name = JS_GetPropertyUint32(ctx, pair, 0);
    JSValue header_value = JS_GetPropertyUint32(ctx, pair, 1);
    const char *name_text = JS_ToCString(ctx, name);
    const char *value_text = JS_ToCString(ctx, header_value);
    if (name_text != NULL && value_text != NULL) {
      jstring jname = (*env)->NewStringUTF(env, name_text);
      jstring jvalue = (*env)->NewStringUTF(env, value_text);
      (*env)->SetObjectArrayElement(env, name_array, (jsize)i, jname);
      (*env)->SetObjectArrayElement(env, value_array, (jsize)i, jvalue);
      (*env)->DeleteLocalRef(env, jname);
      (*env)->DeleteLocalRef(env, jvalue);
    }
    if (name_text != NULL) JS_FreeCString(ctx, name_text);
    if (value_text != NULL) JS_FreeCString(ctx, value_text);
    JS_FreeValue(ctx, name);
    JS_FreeValue(ctx, header_value);
    JS_FreeValue(ctx, pair);
  }
  *names = name_array;
  *values = value_array;
  *count_out = length;
  return 0;
}

static JSValue native_request(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx,
                             "httpRequest requires (method, url, headers, body)");
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    JSValue error = JS_NewError(ctx);
    JS_DefinePropertyValueStr(ctx, error, "message",
                              JS_NewString(ctx, "http client requires the Java runtime"),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, error, "code",
                              JS_NewString(ctx, "ERR_JNI_UNAVAILABLE"),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    return JS_Throw(ctx, error);
  }
  const char *method = JS_ToCString(ctx, argv[0]);
  const char *url = JS_ToCString(ctx, argv[1]);
  if (method == NULL || url == NULL) {
    if (method != NULL) JS_FreeCString(ctx, method);
    if (url != NULL) JS_FreeCString(ctx, url);
    return JS_EXCEPTION;
  }
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    JS_FreeCString(ctx, method);
    JS_FreeCString(ctx, url);
    return promise;
  }
  http_token_t *token = calloc(1, sizeof(*token));
  if (token == NULL) {
    JS_FreeValue(ctx, funcs[0]);
    JS_FreeValue(ctx, funcs[1]);
    JS_FreeCString(ctx, method);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  token->id = ++next_token_id;
  token->context = jsrt_context_owner(ctx);
  token->resolve = funcs[0];
  token->reject = funcs[1];
  pthread_mutex_lock(&token_lock);
  if (token_count == token_cap) {
    size_t cap = token_cap != 0 ? token_cap * 2 : 8;
    http_token_t **grown = realloc(tokens, cap * sizeof(*grown));
    if (grown != NULL) {
      tokens = grown;
      token_cap = cap;
    }
  }
  if (token_count < token_cap) {
    tokens[token_count++] = token;
  } else {
    pthread_mutex_unlock(&token_lock);
    JS_FreeValue(ctx, token->resolve);
    JS_FreeValue(ctx, token->reject);
    free(token);
    JS_FreeCString(ctx, method);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  pthread_mutex_unlock(&token_lock);

  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/HttpBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    take_token(token->id);
    JS_FreeValue(ctx, token->resolve);
    JS_FreeValue(ctx, token->reject);
    free(token);
    JS_FreeCString(ctx, method);
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "HttpBridge class is not on the classpath");
  }
  bool insecure = argc >= 5 && JS_ToBool(ctx, argv[4]) != 0;
  jmethodID request_method = (*env)->GetStaticMethodID(
      env, bridge, insecure ? "requestInsecure" : "request",
      "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[BJ)V");
  jobjectArray names = NULL;
  jobjectArray values = NULL;
  size_t header_count = 0;
  int header_rc = header_array(ctx, argv[2], &names, &values, env, &header_count);
  (void)header_rc;
  jbyteArray body = NULL;
  if (!JS_IsUndefined(argv[3]) && !JS_IsNull(argv[3])) {
    size_t offset = 0;
    size_t length = 0;
    size_t bytes_per_element = 0;
    JSValue view = JS_GetTypedArrayBuffer(ctx, argv[3], &offset, &length,
                                          &bytes_per_element);
    size_t total = 0;
    uint8_t *base = NULL;
    if (JS_IsException(view)) {
      JS_FreeValue(ctx, view);
      base = JS_GetArrayBuffer(ctx, &total, argv[3]);
      if (base != NULL) {
        length = total;
        offset = 0;
      }
    } else {
      base = JS_GetArrayBuffer(ctx, &total, view);
      JS_FreeValue(ctx, view);
    }
    if (base != NULL) {
      body = (*env)->NewByteArray(env, (jsize)length);
      (*env)->SetByteArrayRegion(env, body, 0, (jsize)length,
                                 (const jbyte *)(base + offset));
    }
  }
  jstring jmethod = (*env)->NewStringUTF(env, method);
  jstring jurl = (*env)->NewStringUTF(env, url);
  (*env)->CallStaticVoidMethod(env, bridge, request_method, jmethod, jurl, names,
                               values, body, (jlong)token->id);

  (*env)->DeleteLocalRef(env, jmethod);
  (*env)->DeleteLocalRef(env, jurl);
  if (names != NULL) (*env)->DeleteLocalRef(env, names);
  if (values != NULL) (*env)->DeleteLocalRef(env, values);
  if (body != NULL) (*env)->DeleteLocalRef(env, body);
  (*env)->DeleteLocalRef(env, bridge);
  JS_FreeCString(ctx, method);
  JS_FreeCString(ctx, url);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    take_token(token->id);
    JS_FreeValue(ctx, token->resolve);
    JS_FreeValue(ctx, token->reject);
    free(token);
    return JS_ThrowInternalError(ctx, "OkHttp request could not be started");
  }
  jsrt_loop_ref(jsrt_context_loop(token->context));
  return promise;
}


/* ------------------------------------------------------------------------- */
/* WebSocket client (OkHttp via JNI, events posted onto the loop)             */
/* ------------------------------------------------------------------------- */

typedef struct {
  ws_token_t *token;
  int type;
  char *text;
  unsigned char *data;
  size_t data_len;
  int code;
} ws_event_t;


static void free_ws_event(ws_event_t *event) {
  free(event->text);
  free(event->data);
  free(event);
}

static void free_ws_token(ws_token_t *token) {
  JS_FreeValue(jsrt_context_js(token->context), token->callback);
  jsrt_loop_unref(jsrt_context_loop(token->context));
  free(token);
}

static ws_token_t *find_ws_token(uint64_t id, bool remove) {
  ws_token_t *found = NULL;
  pthread_mutex_lock(&ws_token_lock);
  for (size_t i = 0; i < ws_token_count; i++) {
    if (ws_tokens[i]->id != id) {
      continue;
    }
    found = ws_tokens[i];
    if (remove) {
      ws_tokens[i] = ws_tokens[--ws_token_count];
    }
    break;
  }
  pthread_mutex_unlock(&ws_token_lock);
  return found;
}

static void deliver_ws_event(void *opaque) {
  ws_event_t *event = (ws_event_t *)opaque;
  ws_token_t *token = event->token;
  JSContext *ctx = jsrt_context_js(token->context);
  JSValue value = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, value, "type", JS_NewInt32(ctx, event->type));
  JS_SetPropertyStr(ctx, value, "reason",
                    JS_NewString(ctx, event->text != NULL ? event->text : ""));
  JS_SetPropertyStr(ctx, value, "code", JS_NewInt32(ctx, event->code));
  if (event->type == 2) {
    JS_SetPropertyStr(ctx, value, "data",
                      JS_NewArrayBufferCopy(ctx, event->data, event->data_len));
  } else if (event->data_len > 0) {
    JS_SetPropertyStr(ctx, value, "body",
                      JS_NewArrayBufferCopy(ctx, event->data, event->data_len));
  }
  JSValue result = JS_Call(ctx, token->callback, JS_UNDEFINED, 1, &value);
  if (JS_IsException(result)) {
    jsrt_context_dump_exception(token->context);
    jsrt_context_clear_error(token->context);
  }
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, value);
  if (event->type == 4 || event->type == 5) {
    free_ws_token(token);
  }
  free_ws_event(event);
}

static void post_ws_event(ws_event_t *event) {
  if (jsrt_loop_post_threadsafe(jsrt_context_loop(event->token->context),
                                deliver_ws_event, event) != JSRT_OK) {
    free_ws_token(event->token);
    free_ws_event(event);
  }
}

JNIEXPORT void JNICALL Java_dev_jsruntime_HttpBridge_nativeWsEvent(
    JNIEnv *env, jclass clazz, jlong token_id, jint type, jstring text,
    jbyteArray data, jint code) {
  (void)clazz;
  bool terminal = type == 4 || type == 5;
  ws_token_t *token = find_ws_token((uint64_t)token_id, terminal);
  if (token == NULL) {
    return;
  }
  ws_event_t *event = calloc(1, sizeof(*event));
  if (event == NULL) {
    free_ws_token(token);
    return;
  }
  event->token = token;
  event->type = (int)type;
  event->code = (int)code;
  event->text = jstring_copy(env, text);
  if (data != NULL) {
    jsize length = (*env)->GetArrayLength(env, data);
    event->data = malloc((size_t)(length > 0 ? length : 1));
    if (event->data != NULL) {
      (*env)->GetByteArrayRegion(env, data, 0, length, (jbyte *)event->data);
      event->data_len = (size_t)length;
    }
  }
  post_ws_event(event);
}

static JSValue native_web_socket_open(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2 || !JS_IsFunction(ctx, argv[1])) {
    return JS_ThrowTypeError(ctx, "webSocketOpen requires (url, callback)");
  }
  const char *url = JS_ToCString(ctx, argv[0]);
  if (url == NULL) {
    return JS_EXCEPTION;
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "WebSocket requires the Java runtime");
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/HttpBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "HttpBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "webSocketOpen", "(Ljava/lang/String;J)V");
  if (method == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "HttpBridge.webSocketOpen is unavailable");
  }
  ws_token_t *token = calloc(1, sizeof(*token));
  if (token == NULL) {
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  token->context = jsrt_context_owner(ctx);
  token->callback = JS_DupValue(ctx, argv[1]);
  pthread_mutex_lock(&ws_token_lock);
  if (ws_token_count == ws_token_cap) {
    size_t cap = ws_token_cap != 0 ? ws_token_cap * 2 : 8;
    ws_token_t **grown = realloc(ws_tokens, cap * sizeof(*grown));
    if (grown != NULL) {
      ws_tokens = grown;
      ws_token_cap = cap;
    }
  }
  if (ws_token_count >= ws_token_cap) {
    pthread_mutex_unlock(&ws_token_lock);
    JS_FreeValue(ctx, token->callback);
    free(token);
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  token->id = ++next_ws_token_id;
  ws_tokens[ws_token_count++] = token;
  pthread_mutex_unlock(&ws_token_lock);
  jsrt_loop_ref(jsrt_context_loop(token->context));
  jstring jurl = (*env)->NewStringUTF(env, url);
  (*env)->CallStaticVoidMethod(env, bridge, method, jurl, (jlong)token->id);
  (*env)->DeleteLocalRef(env, jurl);
  (*env)->DeleteLocalRef(env, bridge);
  JS_FreeCString(ctx, url);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    find_ws_token(token->id, true);
    free_ws_token(token);
    return JS_ThrowInternalError(ctx, "WebSocket open failed");
  }
  return JS_NewFloat64(ctx, (double)token->id);
}

static uint64_t ws_handle(JSContext *ctx, JSValueConst value) {
  double number = 0;
  JS_ToFloat64(ctx, &number, value);
  if (number <= 0) {
    return 0;
  }
  return (uint64_t)number;
}

static JSValue ws_call(JSContext *ctx, JSValueConst handle, const char *method,
                       const char *signature, int argc, JSValueConst *args) {
  (void)handle;
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    return JS_ThrowInternalError(ctx, "WebSocket requires the Java runtime");
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/HttpBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return JS_ThrowInternalError(ctx, "HttpBridge is not on the classpath");
  }
  jmethodID fn = (*env)->GetStaticMethodID(env, bridge, method, signature);
  if (fn == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    return JS_ThrowInternalError(ctx, "HttpBridge WebSocket method is unavailable");
  }
  JSValue result = JS_UNDEFINED;
  if (strcmp(signature, "(JLjava/lang/String;)Z") == 0) {
    const char *text = JS_ToCString(ctx, args[1]);
    jstring jtext = (*env)->NewStringUTF(env, text != NULL ? text : "");
    jboolean ok = (*env)->CallStaticBooleanMethod(
        env, bridge, fn, (jlong)ws_handle(ctx, args[0]), jtext);
    result = JS_NewBool(ctx, ok != JNI_FALSE);
    (*env)->DeleteLocalRef(env, jtext);
    if (text != NULL) JS_FreeCString(ctx, text);
  } else if (strcmp(signature, "(J[B)Z") == 0) {
    size_t byte_offset = 0;
    size_t byte_length = 0;
    size_t bytes_per_element = 0;
    JSValue view = JS_GetTypedArrayBuffer(ctx, args[1], &byte_offset,
                                         &byte_length, &bytes_per_element);
    if (JS_IsException(view)) {
      JS_FreeValue(ctx, view);
      (*env)->DeleteLocalRef(env, bridge);
      return JS_ThrowTypeError(ctx, "WebSocket send requires a Buffer");
    }
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
    JS_FreeValue(ctx, view);
    if (base == NULL || byte_offset + byte_length > total) {
      (*env)->DeleteLocalRef(env, bridge);
      return JS_ThrowTypeError(ctx, "WebSocket send requires a Buffer");
    }
    jbyteArray jbytes = (*env)->NewByteArray(env, (jsize)byte_length);
    (*env)->SetByteArrayRegion(env, jbytes, 0, (jsize)byte_length,
                               (const jbyte *)(base + byte_offset));
    jboolean ok = (*env)->CallStaticBooleanMethod(
        env, bridge, fn, (jlong)ws_handle(ctx, args[0]), jbytes);
    result = JS_NewBool(ctx, ok != JNI_FALSE);
    (*env)->DeleteLocalRef(env, jbytes);
  } else if (strcmp(signature, "(JILjava/lang/String;)V") == 0) {
    int32_t code = 1000;
    JS_ToInt32(ctx, &code, args[1]);
    const char *reason = JS_ToCString(ctx, args[2]);
    jstring jreason = (*env)->NewStringUTF(env, reason != NULL ? reason : "");
    (*env)->CallStaticVoidMethod(env, bridge, fn, (jlong)ws_handle(ctx, args[0]),
                                 (jint)code, jreason);
    (*env)->DeleteLocalRef(env, jreason);
    if (reason != NULL) JS_FreeCString(ctx, reason);
    result = JS_UNDEFINED;
  }
  (*env)->DeleteLocalRef(env, bridge);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    JS_FreeValue(ctx, result);
    return JS_ThrowInternalError(ctx, "WebSocket operation failed");
  }
  (void)argc;
  return result;
}

static JSValue native_web_socket_send(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2 || (!JS_IsString(argv[1]) && !JS_IsObject(argv[1]))) {
    return JS_ThrowTypeError(ctx, "webSocketSend requires a string or Buffer");
  }
  if (JS_IsString(argv[1])) {
    return ws_call(ctx, argv[0], "webSocketSend",
                   "(JLjava/lang/String;)Z", 2, argv);
  }
  return ws_call(ctx, argv[0], "webSocketSendBytes", "(J[B)Z", 2, argv);
}

static JSValue native_web_socket_close(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  int32_t code = 1000;
  JSValue reason = JS_NewString(ctx, "");
  JSValueConst args[3] = {argv[0], JS_NewInt32(ctx, code), reason};
  if (argc >= 2) {
    JS_ToInt32(ctx, &code, argv[1]);
    args[1] = JS_NewInt32(ctx, code);
  }
  if (argc >= 3 && JS_IsString(argv[2])) {
    JS_FreeValue(ctx, reason);
    reason = JS_DupValue(ctx, argv[2]);
    args[2] = reason;
  }
  JSValue result = ws_call(ctx, argv[0], "webSocketClose",
                           "(JILjava/lang/String;)V", 3, args);
  JS_FreeValue(ctx, args[1]);
  JS_FreeValue(ctx, reason);
  return result;
}

static void websocket_cleanup(void *opaque) {
  (void)opaque;
}


/* ------------------------------------------------------------------------- */
/* Server-sent events (OkHttp streaming via JNI)                              */
/* ------------------------------------------------------------------------- */

typedef struct {
  sse_token_t *token;
  int type;
  char *data;
  char *event;
  char *id;
  int retry;
} sse_event_t;


static void free_sse_token(sse_token_t *token) {
  JS_FreeValue(jsrt_context_js(token->context), token->callback);
  jsrt_loop_unref(jsrt_context_loop(token->context));
  free(token);
}

static sse_token_t *take_sse_token(uint64_t id, bool remove) {
  sse_token_t *found = NULL;
  pthread_mutex_lock(&sse_token_lock);
  for (size_t i = 0; i < sse_token_count; i++) {
    if (sse_tokens[i]->id != id) {
      continue;
    }
    found = sse_tokens[i];
    if (remove) {
      sse_tokens[i] = sse_tokens[--sse_token_count];
    }
    break;
  }
  pthread_mutex_unlock(&sse_token_lock);
  return found;
}

static void deliver_sse_event(void *opaque) {
  sse_event_t *event = (sse_event_t *)opaque;
  sse_token_t *token = event->token;
  JSContext *ctx = jsrt_context_js(token->context);
  JSValue value = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, value, "type", JS_NewInt32(ctx, event->type));
  JS_SetPropertyStr(ctx, value, "data",
                    JS_NewString(ctx, event->data != NULL ? event->data : ""));
  JS_SetPropertyStr(ctx, value, "event",
                    JS_NewString(ctx, event->event != NULL ? event->event : "message"));
  JS_SetPropertyStr(ctx, value, "lastEventId",
                    JS_NewString(ctx, event->id != NULL ? event->id : ""));
  JS_SetPropertyStr(ctx, value, "retry", JS_NewInt32(ctx, event->retry));
  JSValue result = JS_Call(ctx, token->callback, JS_UNDEFINED, 1, &value);
  if (JS_IsException(result)) {
    jsrt_context_dump_exception(token->context);
    jsrt_context_clear_error(token->context);
  }
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, value);
  if (event->type == 2) {
    free_sse_token(token);
  }
  free(event->data);
  free(event->event);
  free(event->id);
  free(event);
}

static void post_sse_event(sse_event_t *event) {
  if (jsrt_loop_post_threadsafe(jsrt_context_loop(event->token->context),
                                deliver_sse_event, event) != JSRT_OK) {
    free_sse_token(event->token);
    free(event->data);
    free(event->event);
    free(event->id);
    free(event);
  }
}

JNIEXPORT void JNICALL Java_dev_jsruntime_HttpBridge_nativeEventSourceEvent(
    JNIEnv *env, jclass clazz, jlong token_id, jint type, jstring data,
    jstring event_name, jstring id, jint retry) {
  (void)clazz;
  bool terminal = type == 2;
  sse_token_t *token = take_sse_token((uint64_t)token_id, terminal);
  if (token == NULL) {
    return;
  }
  sse_event_t *event = calloc(1, sizeof(*event));
  if (event == NULL) {
    free_sse_token(token);
    return;
  }
  event->token = token;
  event->type = (int)type;
  event->retry = (int)retry;
  event->data = jstring_copy(env, data);
  event->event = jstring_copy(env, event_name);
  event->id = jstring_copy(env, id);
  post_sse_event(event);
}

static JSValue native_event_source_open(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2 || !JS_IsFunction(ctx, argv[1])) {
    return JS_ThrowTypeError(ctx, "eventSourceOpen requires (url, callback)");
  }
  const char *url = JS_ToCString(ctx, argv[0]);
  if (url == NULL) {
    return JS_EXCEPTION;
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "EventSource requires the Java runtime");
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/HttpBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "HttpBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "eventSourceOpen", "(Ljava/lang/String;J)V");
  if (method == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowInternalError(ctx, "HttpBridge.eventSourceOpen unavailable");
  }
  sse_token_t *token = calloc(1, sizeof(*token));
  if (token == NULL) {
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  token->context = jsrt_context_owner(ctx);
  token->callback = JS_DupValue(ctx, argv[1]);
  pthread_mutex_lock(&sse_token_lock);
  if (sse_token_count == sse_token_cap) {
    size_t cap = sse_token_cap != 0 ? sse_token_cap * 2 : 8;
    sse_token_t **grown = realloc(sse_tokens, cap * sizeof(*grown));
    if (grown != NULL) {
      sse_tokens = grown;
      sse_token_cap = cap;
    }
  }
  if (sse_token_count >= sse_token_cap) {
    pthread_mutex_unlock(&sse_token_lock);
    JS_FreeValue(ctx, token->callback);
    free(token);
    (*env)->DeleteLocalRef(env, bridge);
    JS_FreeCString(ctx, url);
    return JS_ThrowOutOfMemory(ctx);
  }
  token->id = ++next_sse_token_id;
  sse_tokens[sse_token_count++] = token;
  pthread_mutex_unlock(&sse_token_lock);
  jsrt_loop_ref(jsrt_context_loop(token->context));
  jstring jurl = (*env)->NewStringUTF(env, url);
  (*env)->CallStaticVoidMethod(env, bridge, method, jurl, (jlong)token->id);
  (*env)->DeleteLocalRef(env, jurl);
  (*env)->DeleteLocalRef(env, bridge);
  JS_FreeCString(ctx, url);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    take_sse_token(token->id, true);
    free_sse_token(token);
    return JS_ThrowInternalError(ctx, "EventSource open failed");
  }
  return JS_NewFloat64(ctx, (double)token->id);
}

static JSValue native_event_source_close(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  uint64_t id = ws_handle(ctx, argv[0]);
  sse_token_t *token = take_sse_token(id, true);
  if (token != NULL) {
    free_sse_token(token);
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env != NULL) {
    jclass bridge = (*env)->FindClass(env, "dev/jsruntime/HttpBridge");
    if (bridge != NULL) {
      jmethodID method = (*env)->GetStaticMethodID(
          env, bridge, "eventSourceClose", "(J)V");
      if (method != NULL) {
        (*env)->CallStaticVoidMethod(env, bridge, method, (jlong)id);
      }
      (*env)->DeleteLocalRef(env, bridge);
    }
    (*env)->ExceptionClear(env);
  }
  return JS_UNDEFINED;
}

void jsrt_http_client_install(jsrt_context_t *context, JSContext *ctx,
                              JSValueConst native) {
  jsrt_context_add_cleanup(context, http_client_cleanup, context);
  JS_DefinePropertyValueStr(
      ctx, native, "request",
      JS_NewCFunction(ctx, native_request, "request", 5),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ws = JS_NewObject(ctx);
  JS_DefinePropertyValueStr(ctx, ws, "open",
      JS_NewCFunction(ctx, native_web_socket_open, "open", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, ws, "send",
      JS_NewCFunction(ctx, native_web_socket_send, "send", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, ws, "close",
      JS_NewCFunction(ctx, native_web_socket_close, "close", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_ws", ws,
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JSValue sse = JS_NewObject(ctx);
  JS_DefinePropertyValueStr(ctx, sse, "open",
      JS_NewCFunction(ctx, native_event_source_open, "open", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, sse, "close",
      JS_NewCFunction(ctx, native_event_source_close, "close", 1),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_sse", sse,
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  jsrt_context_add_cleanup(context, websocket_cleanup, context);
}
