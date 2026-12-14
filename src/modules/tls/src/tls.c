/*
 * node:tls C side — TLS client sockets through Java JSSE (JNI).
 *
 * TLS handshakes and writes run on the general thread pool; reads are polled
 * without blocking the pool; peer certificate data comes from the Java
 * SSLSession. No OpenSSL is bundled.
 */
#define _GNU_SOURCE
#include "tls/module.h"

#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/jni_env.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_tls_qbc[];
extern const uint32_t jsrt_tls_qbc_size;

typedef enum { kConnect, kWrite, kAccept } tls_op_t;

typedef struct {
  uint64_t id;
  jobject socket;
} tls_handle_t;

typedef struct {
  uint64_t id;
  jobject server;
} tls_server_t;

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  tls_op_t op;
  char *host;
  int port;
  char *servername;
  char **alpn_protocols;
  size_t alpn_count;
  char **ca_certificates;
  size_t ca_count;
  bool reject_unauthorized;
  int timeout;
  tls_handle_t *handle;
  tls_server_t *server;
  unsigned char *input;
  size_t input_len;
  jobject socket;
  int result;
  int error;
  char error_message[256];
} tls_task_t;

static tls_handle_t **handles;
static size_t handle_count;
static size_t handle_cap;
static tls_server_t **servers;
static size_t server_count;
static size_t server_cap;
static uint64_t next_id;

static tls_handle_t *find_handle(uint64_t id) {
  for (size_t i = 0; i < handle_count; i++) {
    if (handles[i]->id == id) {
      return handles[i];
    }
  }
  return NULL;
}

static tls_server_t *find_server(uint64_t id) {
  for (size_t i = 0; i < server_count; i++) {
    if (servers[i]->id == id) {
      return servers[i];
    }
  }
  return NULL;
}

static void remove_server(tls_server_t *server) {
  for (size_t i = 0; i < server_count; i++) {
    if (servers[i] == server) {
      servers[i] = servers[--server_count];
      return;
    }
  }
}

static void remove_handle(tls_handle_t *handle) {
  for (size_t i = 0; i < handle_count; i++) {
    if (handles[i] == handle) {
      handles[i] = handles[--handle_count];
      return;
    }
  }
}

static JSValue tls_error_value(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "TLS error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return error;
}

static JSValue tls_error(JSContext *ctx, const char *code, const char *message) {
  return JS_Throw(ctx, tls_error_value(ctx, code, message));
}

static JNIEnv *tls_env(JSContext *ctx) {
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    tls_error(ctx, "ERR_JNI_UNAVAILABLE", "tls requires the Java runtime (JNI)");
  }
  return env;
}

static JNIEnv *task_env(tls_task_t *task) {
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "JNI is not available");
  }
  return env;
}

static jclass tls_bridge(JNIEnv *env, tls_task_t *task) {
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message),
             "TlsBridge is not on the classpath");
  }
  return bridge;
}

static void run_connect(tls_task_t *task) {
  JNIEnv *env = task_env(task);
  if (env == NULL) {
    return;
  }
  jclass bridge = tls_bridge(env, task);
  if (bridge == NULL) {
    return;
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "connect",
      "(Ljava/lang/String;ILjava/lang/String;ZI[Ljava/lang/String;[Ljava/lang/String;)Ljavax/net/ssl/SSLSocket;");
  jstring host = (*env)->NewStringUTF(env, task->host != NULL ? task->host : "localhost");
  jstring servername = (*env)->NewStringUTF(env, task->servername != NULL ? task->servername : "");
  jobjectArray protocols = NULL;
  if (task->alpn_count > 0) {
    jclass string_class = (*env)->FindClass(env, "java/lang/String");
    protocols = (*env)->NewObjectArray(env, (jsize)task->alpn_count, string_class, NULL);
    (*env)->DeleteLocalRef(env, string_class);
    for (size_t i = 0; i < task->alpn_count; i++) {
      jstring item = (*env)->NewStringUTF(env, task->alpn_protocols[i]);
      (*env)->SetObjectArrayElement(env, protocols, (jsize)i, item);
      (*env)->DeleteLocalRef(env, item);
    }
  }
  jobjectArray cas = NULL;
  if (task->ca_count > 0) {
    jclass string_class = (*env)->FindClass(env, "java/lang/String");
    cas = (*env)->NewObjectArray(env, (jsize)task->ca_count, string_class, NULL);
    (*env)->DeleteLocalRef(env, string_class);
    for (size_t i = 0; i < task->ca_count; i++) {
      jstring item = (*env)->NewStringUTF(env, task->ca_certificates[i]);
      (*env)->SetObjectArrayElement(env, cas, (jsize)i, item);
      (*env)->DeleteLocalRef(env, item);
    }
  }
  jobject socket = (*env)->CallStaticObjectMethod(env, bridge, method, host,
                                                  (jint)task->port, servername,
                                                  (jboolean)task->reject_unauthorized,
                                                  (jint)task->timeout, protocols, cas);
  if (cas != NULL) {
    (*env)->DeleteLocalRef(env, cas);
  }
  (*env)->DeleteLocalRef(env, host);
  (*env)->DeleteLocalRef(env, servername);
  if (protocols != NULL) {
    (*env)->DeleteLocalRef(env, protocols);
  }
  (*env)->DeleteLocalRef(env, bridge);
  if (socket == NULL || (*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "TLS handshake failed");
    return;
  }
  task->socket = (*env)->NewGlobalRef(env, socket);
  (*env)->DeleteLocalRef(env, socket);
}

static void run_write(tls_task_t *task) {
  JNIEnv *env = task_env(task);
  if (env == NULL) {
    return;
  }
  jclass bridge = tls_bridge(env, task);
  if (bridge == NULL) {
    return;
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "write", "(Ljavax/net/ssl/SSLSocket;[B)I");
  jbyteArray data = (*env)->NewByteArray(env, (jsize)task->input_len);
  (*env)->SetByteArrayRegion(env, data, 0, (jsize)task->input_len,
                             (const jbyte *)task->input);
  task->result = (*env)->CallStaticIntMethod(env, bridge, method,
                                             task->handle->socket, data);
  (*env)->DeleteLocalRef(env, data);
  (*env)->DeleteLocalRef(env, bridge);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "TLS write failed");
  }
}

static void run_accept_task(tls_task_t *task) {
  JNIEnv *env = task_env(task);
  if (env == NULL) {
    return;
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsServerBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message),
             "TlsServerBridge is not on the classpath");
    return;
  }
  jmethodID method = (*env)->GetMethodID(
      env, bridge, "accept", "()Ljavax/net/ssl/SSLSocket;");
  jobject socket = (*env)->CallObjectMethod(env, task->server->server, method);
  (*env)->DeleteLocalRef(env, bridge);
  if (socket == NULL || (*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message),
             "TLS server accept failed");
    return;
  }
  task->socket = (*env)->NewGlobalRef(env, socket);
  (*env)->DeleteLocalRef(env, socket);
}

static void run_task(void *arg) {
  tls_task_t *task = arg;
  if (task->op == kConnect) {
    run_connect(task);
  } else if (task->op == kAccept) {
    run_accept_task(task);
  } else {
    run_write(task);
  }
}

static void free_task(JSContext *ctx, tls_task_t *task) {
  free(task->host);
  free(task->servername);
  for (size_t i = 0; i < task->alpn_count; i++) {
    free(task->alpn_protocols[i]);
  }
  free(task->alpn_protocols);
  for (size_t i = 0; i < task->ca_count; i++) {
    free(task->ca_certificates[i]);
  }
  free(task->ca_certificates);
  free(task->input);
  if (task->socket != NULL) {
    JNIEnv *env = jsrt_jni_env_get();
    if (env != NULL) {
      (*env)->DeleteGlobalRef(env, task->socket);
    }
  }
  if (!JS_IsUndefined(task->resolve)) {
    JS_FreeValue(ctx, task->resolve);
  }
  if (!JS_IsUndefined(task->reject)) {
    JS_FreeValue(ctx, task->reject);
  }
  free(task);
}

static tls_handle_t *add_handle(jobject socket) {
  if (handle_count == handle_cap) {
    size_t cap = handle_cap != 0 ? handle_cap * 2 : 8;
    tls_handle_t **grown = realloc(handles, cap * sizeof(*grown));
    if (grown == NULL) {
      return NULL;
    }
    handles = grown;
    handle_cap = cap;
  }
  tls_handle_t *handle = calloc(1, sizeof(*handle));
  if (handle == NULL) {
    return NULL;
  }
  handle->id = ++next_id;
  handle->socket = socket;
  handles[handle_count++] = handle;
  return handle;
}

static void task_after(void *arg, int status) {
  tls_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK && task->error == 0) {
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "tls task cancelled");
  }
  if (task->error != 0) {
    JSValue error = tls_error_value(ctx, "ERR_TLS", task->error_message);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else if (task->op == kConnect || task->op == kAccept) {
    tls_handle_t *handle = add_handle(task->socket);
    task->socket = NULL; /* transferred to the handle */
    if (handle == NULL) {
      JSValue error = tls_error_value(ctx, "ERR_TLS", "out of memory");
      JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
      JS_FreeValue(ctx, rejected);
      JS_FreeValue(ctx, error);
    } else {
      JSValue id = JS_NewInt64(ctx, (int64_t)handle->id);
      JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &id);
      JS_FreeValue(ctx, resolved);
      JS_FreeValue(ctx, id);
    }
  } else {
    JSValue result = JS_NewInt32(ctx, task->result);
    JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, result);
  }
  free_task(ctx, task);
}

static JSValue start_task(JSContext *ctx, tls_task_t *task) {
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
      jsrt_threadpool_submit(pool, run_task, task_after, task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    task->resolve = JS_UNDEFINED;
    task->reject = JS_UNDEFINED;
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "tls thread pool is not available");
  }
  return promise;
}

static JSValue native_session_info(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "sessionInfo", "(Ljavax/net/ssl/SSLSocket;)[Ljava/lang/String;");
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, handle->socket);
  (*env)->DeleteLocalRef(env, bridge);
  JSValue info = JS_NewObject(ctx);
  if (result != NULL) {
    const char *names[2] = {"protocol", "cipher"};
    for (int i = 0; i < 2; i++) {
      jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
      const char *text = value != NULL ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
      JS_SetPropertyStr(ctx, info, names[i], JS_NewString(ctx, text != NULL ? text : ""));
      if (text != NULL) {
        (*env)->ReleaseStringUTFChars(env, value, text);
      }
      if (value != NULL) {
        (*env)->DeleteLocalRef(env, value);
      }
    }
    (*env)->DeleteLocalRef(env, result);
  }
  return info;
}

static JSValue native_alpn_protocol(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "alpnProtocol", "(Ljavax/net/ssl/SSLSocket;)Ljava/lang/String;");
  jstring result = (jstring)(*env)->CallStaticObjectMethod(env, bridge, method,
                                                           handle->socket);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return JS_NewString(ctx, "");
  }
  const char *text = (*env)->GetStringUTFChars(env, result, NULL);
  JSValue output = JS_NewString(ctx, text != NULL ? text : "");
  if (text != NULL) {
    (*env)->ReleaseStringUTFChars(env, result, text);
  }
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_server_create(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "serverCreate requires (cert, key)");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *certificate = JS_ToCString(ctx, argv[0]);
  const char *private_key = JS_ToCString(ctx, argv[1]);
  if (certificate == NULL || private_key == NULL) {
    if (certificate != NULL) JS_FreeCString(ctx, certificate);
    if (private_key != NULL) JS_FreeCString(ctx, private_key);
    return JS_EXCEPTION;
  }
  int32_t port = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &port, argv[2]);
  }
  const char *host = "";
  if (argc >= 4) {
    host = JS_ToCString(ctx, argv[3]);
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsServerBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, certificate);
    JS_FreeCString(ctx, private_key);
    if (argc >= 4 && host != NULL) JS_FreeCString(ctx, host);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsServerBridge is not on the classpath");
  }
  jmethodID constructor = (*env)->GetMethodID(
      env, bridge, "<init>",
      "(Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;[Ljava/lang/String;)V");
  jstring jcert = (*env)->NewStringUTF(env, certificate);
  jstring jkey = (*env)->NewStringUTF(env, private_key);
  jstring jhost = (*env)->NewStringUTF(env, host != NULL ? host : "");
  jobjectArray jprotocols = NULL;
  if (argc >= 5 && JS_IsArray(ctx, argv[4])) {
    uint32_t protocol_count = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, argv[4], "length");
    JS_ToUint32(ctx, &protocol_count, length_value);
    JS_FreeValue(ctx, length_value);
    jclass string_class = (*env)->FindClass(env, "java/lang/String");
    jprotocols = (*env)->NewObjectArray(env, (jsize)protocol_count, string_class, NULL);
    (*env)->DeleteLocalRef(env, string_class);
    for (uint32_t i = 0; i < protocol_count; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, argv[4], i);
      const char *text = JS_ToCString(ctx, item);
      if (text != NULL) {
        jstring converted = (*env)->NewStringUTF(env, text);
        (*env)->SetObjectArrayElement(env, jprotocols, (jsize)i, converted);
        (*env)->DeleteLocalRef(env, converted);
        JS_FreeCString(ctx, text);
      }
      JS_FreeValue(ctx, item);
    }
  }
  jobject server = (*env)->NewObject(env, bridge, constructor, jcert, jkey,
                                     (jint)port, jhost, jprotocols);
  JS_FreeCString(ctx, certificate);
  JS_FreeCString(ctx, private_key);
  if (argc >= 4 && host != NULL) JS_FreeCString(ctx, host);
  (*env)->DeleteLocalRef(env, jcert);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jhost);
  if (jprotocols != NULL) {
    (*env)->DeleteLocalRef(env, jprotocols);
  }
  (*env)->DeleteLocalRef(env, bridge);
  if (server == NULL || (*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_TLS", "unable to create the TLS server");
  }
  jobject global = (*env)->NewGlobalRef(env, server);
  (*env)->DeleteLocalRef(env, server);
  if (server_count == server_cap) {
    size_t cap = server_cap != 0 ? server_cap * 2 : 4;
    tls_server_t **grown = realloc(servers, cap * sizeof(*grown));
    if (grown == NULL) {
      (*env)->DeleteGlobalRef(env, global);
      return JS_ThrowOutOfMemory(ctx);
    }
    servers = grown;
    server_cap = cap;
  }
  tls_server_t *entry = calloc(1, sizeof(*entry));
  if (entry == NULL) {
    (*env)->DeleteGlobalRef(env, global);
    return JS_ThrowOutOfMemory(ctx);
  }
  entry->id = ++next_id;
  entry->server = global;
  servers[server_count++] = entry;
  return JS_NewInt64(ctx, (int64_t)entry->id);
}

static JSValue native_server_port(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS server");
  }
  tls_server_t *server = find_server((uint64_t)id);
  if (server == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS server");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsServerBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsServerBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetMethodID(env, bridge, "port", "()I");
  jint port = (*env)->CallIntMethod(env, server->server, method);
  (*env)->DeleteLocalRef(env, bridge);
  return JS_NewInt32(ctx, port);
}

static JSValue native_server_accept(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS server");
  }
  tls_server_t *server = find_server((uint64_t)id);
  if (server == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS server");
  }
  tls_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kAccept;
  task->server = server;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_task(ctx, task);
}

static JSValue native_server_close(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  tls_server_t *server = find_server((uint64_t)id);
  if (server == NULL) {
    return JS_UNDEFINED;
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env != NULL) {
    jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsServerBridge");
    if (bridge != NULL) {
      jmethodID method = (*env)->GetMethodID(env, bridge, "close", "()V");
      (*env)->CallVoidMethod(env, server->server, method);
      (*env)->ExceptionClear(env);
      (*env)->DeleteLocalRef(env, bridge);
    }
    (*env)->DeleteGlobalRef(env, server->server);
  }
  remove_server(server);
  free(server);
  return JS_UNDEFINED;
}

static JSValue native_connect(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  JSValue options = argc >= 3 ? argv[2] : JS_UNDEFINED;
  const char *host = argc >= 1 ? JS_ToCString(ctx, argv[0]) : NULL;
  int32_t port = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &port, argv[1]);
  }
  tls_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL || host == NULL) {
    free(task);
    if (host != NULL) {
      JS_FreeCString(ctx, host);
    }
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kConnect;
  task->host = strdup(host);
  JS_FreeCString(ctx, host);
  task->port = port;
  task->reject_unauthorized = true;
  task->timeout = 10000;
  if (JS_IsObject(options)) {
    JSValue servername = JS_GetPropertyStr(ctx, options, "servername");
    if (JS_IsString(servername)) {
      const char *text = JS_ToCString(ctx, servername);
      if (text != NULL) {
        task->servername = strdup(text);
        JS_FreeCString(ctx, text);
      }
    }
    JS_FreeValue(ctx, servername);
    JSValue reject = JS_GetPropertyStr(ctx, options, "rejectUnauthorized");
    if (JS_IsBool(reject)) {
      task->reject_unauthorized = JS_ToBool(ctx, reject) != 0;
    }
    JS_FreeValue(ctx, reject);
    JSValue timeout = JS_GetPropertyStr(ctx, options, "timeout");
    if (JS_IsNumber(timeout)) {
      JS_ToInt32(ctx, &task->timeout, timeout);
    }
    JS_FreeValue(ctx, timeout);
    JSValue protocols = JS_GetPropertyStr(ctx, options, "ALPNProtocols");
    if (JS_IsArray(ctx, protocols)) {
      uint32_t count = 0;
      JSValue length_value = JS_GetPropertyStr(ctx, protocols, "length");
      JS_ToUint32(ctx, &count, length_value);
      JS_FreeValue(ctx, length_value);
      if (count > 0) {
        task->alpn_protocols = calloc(count, sizeof(char *));
        if (task->alpn_protocols != NULL) {
          for (uint32_t i = 0; i < count; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, protocols, i);
            const char *text = JS_ToCString(ctx, item);
            if (text != NULL) {
              task->alpn_protocols[task->alpn_count++] = strdup(text);
              JS_FreeCString(ctx, text);
            }
            JS_FreeValue(ctx, item);
          }
        }
      }
    }
    JS_FreeValue(ctx, protocols);
    JSValue ca = JS_GetPropertyStr(ctx, options, "ca");
    if (JS_IsString(ca)) {
      const char *text = JS_ToCString(ctx, ca);
      if (text != NULL) {
        task->ca_certificates = calloc(1, sizeof(char *));
        if (task->ca_certificates != NULL) {
          task->ca_certificates[0] = strdup(text);
          task->ca_count = 1;
        }
        JS_FreeCString(ctx, text);
      }
    } else if (JS_IsArray(ctx, ca)) {
      uint32_t count = 0;
      JSValue length_value = JS_GetPropertyStr(ctx, ca, "length");
      JS_ToUint32(ctx, &count, length_value);
      JS_FreeValue(ctx, length_value);
      task->ca_certificates = calloc(count > 0 ? count : 1, sizeof(char *));
      if (task->ca_certificates != NULL) {
        for (uint32_t i = 0; i < count; i++) {
          JSValue item = JS_GetPropertyUint32(ctx, ca, i);
          if (JS_IsString(item)) {
            const char *text = JS_ToCString(ctx, item);
            if (text != NULL) {
              task->ca_certificates[task->ca_count++] = strdup(text);
              JS_FreeCString(ctx, text);
            }
          }
          JS_FreeValue(ctx, item);
        }
      }
    }
    JS_FreeValue(ctx, ca);
  }
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_task(ctx, task);
}

static JSValue native_read_available(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  int32_t max = 65536;
  if (argc >= 2) {
    JS_ToInt32(ctx, &max, argv[1]);
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "readAvailable", "(Ljavax/net/ssl/SSLSocket;I)[B");
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, handle->socket, (jint)(max > 0 ? max : 65536));
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      return tls_error(ctx, "ERR_TLS", "TLS read failed");
    }
    return JS_NULL;
  }
  jsize length = (*env)->GetArrayLength(env, result);
  if (length == 0) {
    (*env)->DeleteLocalRef(env, result);
    return JS_UNDEFINED;
  }
  uint8_t *bytes = malloc((size_t)length);
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, result);
    return JS_ThrowOutOfMemory(ctx);
  }
  (*env)->GetByteArrayRegion(env, result, 0, length, (jbyte *)bytes);
  JSValue output = JS_NewArrayBufferCopy(ctx, bytes, (size_t)length);
  free(bytes);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_write(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 2 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  size_t offset = 0;
  size_t length = 0;
  size_t element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, argv[1], &offset, &length, &element);
  size_t total = 0;
  uint8_t *base = NULL;
  if (!JS_IsException(view)) {
    base = JS_GetArrayBuffer(ctx, &total, view);
    JS_FreeValue(ctx, view);
  } else {
    JS_FreeValue(ctx, view);
    base = JS_GetArrayBuffer(ctx, &total, argv[1]);
  }
  if (base == NULL) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer or typed array");
  }
  tls_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kWrite;
  task->handle = handle;
  task->input = malloc(length != 0 ? length : 1);
  if (task->input == NULL) {
    free(task);
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(task->input, base + offset, length);
  task->input_len = length;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_task(ctx, task);
}

static JSValue native_close(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_UNDEFINED;
  }
  JNIEnv *env = jsrt_jni_env_get();
  if (env != NULL) {
    jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
    if (bridge != NULL) {
      jmethodID method = (*env)->GetStaticMethodID(
          env, bridge, "close", "(Ljavax/net/ssl/SSLSocket;)V");
      (*env)->CallStaticVoidMethod(env, bridge, method, handle->socket);
      (*env)->ExceptionClear(env);
      (*env)->DeleteLocalRef(env, bridge);
    }
    (*env)->DeleteGlobalRef(env, handle->socket);
  }
  remove_handle(handle);
  free(handle);
  return JS_UNDEFINED;
}

static JSValue native_peer_certificate(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  tls_handle_t *handle = find_handle((uint64_t)id);
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid TLS handle");
  }
  JNIEnv *env = tls_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return tls_error(ctx, "ERR_JNI_UNAVAILABLE", "TlsBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "peerCertificate",
      "(Ljavax/net/ssl/SSLSocket;)[Ljava/lang/String;");
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, handle->socket);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      return tls_error(ctx, "ERR_TLS", "unable to read the peer certificate");
    }
    return JS_NULL;
  }
  const char *fields[8] = {"subject", "issuer", "fingerprint", "validFrom",
                           "validTo", "protocol", "serialNumber", "fingerprint256"};
  JSValue object = JS_NewObject(ctx);
  for (int i = 0; i < 8; i++) {
    jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
    const char *text = value != NULL ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    JS_SetPropertyStr(ctx, object, fields[i], JS_NewString(ctx, text != NULL ? text : ""));
    if (text != NULL) {
      (*env)->ReleaseStringUTFChars(env, value, text);
    }
    if (value != NULL) {
      (*env)->DeleteLocalRef(env, value);
    }
  }
  (*env)->DeleteLocalRef(env, result);
  return object;
}

static void tls_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  JNIEnv *env = jsrt_jni_env_get();
  for (size_t i = server_count; i > 0; i--) {
    tls_server_t *server = servers[i - 1];
    if (env != NULL) {
      jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsServerBridge");
      if (bridge != NULL) {
        jmethodID method = (*env)->GetMethodID(env, bridge, "close", "()V");
        (*env)->CallVoidMethod(env, server->server, method);
        (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, bridge);
      }
      (*env)->DeleteGlobalRef(env, server->server);
    }
    remove_server(server);
    free(server);
  }
  for (size_t i = handle_count; i > 0; i--) {
    tls_handle_t *handle = handles[i - 1];
    if (env != NULL) {
      jclass bridge = (*env)->FindClass(env, "dev/jsruntime/TlsBridge");
      if (bridge != NULL) {
        jmethodID method = (*env)->GetStaticMethodID(
            env, bridge, "close", "(Ljavax/net/ssl/SSLSocket;)V");
        (*env)->CallStaticVoidMethod(env, bridge, method, handle->socket);
        (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, bridge);
      }
      (*env)->DeleteGlobalRef(env, handle->socket);
    }
    remove_handle(handle);
    free(handle);
  }
  (void)context;
}

int jsrt_tls_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, tls_cleanup, context);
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
  DEFINE("connect", native_connect, 3);
  DEFINE("readAvailable", native_read_available, 2);
  DEFINE("write", native_write, 2);
  DEFINE("close", native_close, 1);
  DEFINE("peerCertificate", native_peer_certificate, 1);
  DEFINE("alpnProtocol", native_alpn_protocol, 1);
  DEFINE("sessionInfo", native_session_info, 1);
  DEFINE("serverCreate", native_server_create, 5);
  DEFINE("serverPort", native_server_port, 1);
  DEFINE("serverAccept", native_server_accept, 1);
  DEFINE("serverClose", native_server_close, 1);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_tls", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:tls", jsrt_tls_qbc,
                                      jsrt_tls_qbc_size);
}
