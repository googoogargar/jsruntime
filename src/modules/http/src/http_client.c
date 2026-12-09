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

void jsrt_http_client_install(jsrt_context_t *context, JSContext *ctx,
                              JSValueConst native) {
  jsrt_context_add_cleanup(context, http_client_cleanup, context);
  JS_DefinePropertyValueStr(
      ctx, native, "request",
      JS_NewCFunction(ctx, native_request, "request", 5),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}
