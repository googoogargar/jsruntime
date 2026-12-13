/*
 * node:child_process C side.
 *
 * Process creation goes through Java Runtime.exec() via JNI
 * (dev.jsruntime.ChildProcessBridge). Blocking reads, stdin writes and waits
 * run on the general 2-thread pool; results settle promises on the loop thread.
 */
#define _GNU_SOURCE
#include "child_process/module.h"

#include <errno.h>
#include <unistd.h>

#include <jni.h>
#include <pthread.h>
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

extern const uint8_t jsrt_child_process_qbc[];
extern const uint32_t jsrt_child_process_qbc_size;

typedef enum {
  kOpRead,
  kOpWrite,
  kOpWait,
} child_op_t;

typedef struct child_handle {
  uint64_t id;
  jobject process;
  jclass bridge_class;
  jsrt_context_t *context;
  pthread_mutex_t lock;
  pthread_cond_t cond;
  int outstanding;
  bool closing;
  bool exited;
  int exit_code;
} child_handle_t;

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  child_handle_t *child;
  child_op_t op;
  int stream;
  int max_bytes;
  unsigned char *input;
  size_t input_len;
  unsigned char *output;
  size_t output_len;
  bool eof;
  int result;
  int error;
  char error_message[256];
} child_task_t;

static child_handle_t **children;
static size_t child_count;
static size_t child_cap;
static uint64_t next_id;

static child_handle_t *find_child(uint64_t id) {
  for (size_t i = 0; i < child_count; i++) {
    if (children[i]->id == id) {
      return children[i];
    }
  }
  return NULL;
}

static JSValue js_error(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "child_process error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static JSValue js_error_value(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "child_process error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return error;
}

static void bridge_release(child_handle_t *child, JNIEnv *env) {
  pthread_mutex_lock(&child->lock);
  child->outstanding--;
  pthread_cond_broadcast(&child->cond);
  pthread_mutex_unlock(&child->lock);
  (void)env;
}

static bool bridge_begin(child_handle_t *child) {
  pthread_mutex_lock(&child->lock);
  if (child->closing) {
    pthread_mutex_unlock(&child->lock);
    return false;
  }
  child->outstanding++;
  pthread_mutex_unlock(&child->lock);
  return true;
}

static JNIEnv *child_env(void) {
  return jsrt_jni_env_get();
}

static void clear_java_exception(JNIEnv *env, child_task_t *task) {
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message),
             "Java child process call failed");
  }
}

static void run_task(void *arg) {
  child_task_t *task = arg;
  child_handle_t *child = task->child;
  JNIEnv *env = child_env();
  if (env == NULL) {
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "JNI is not available");
    bridge_release(child, NULL);
    return;
  }
  if (task->op == kOpRead) {
    jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "read", "(II)[B");
    jbyteArray result = (jbyteArray)(*env)->CallObjectMethod(
        env, child->process, method, (jint)task->stream, (jint)task->max_bytes);
    if ((*env)->ExceptionCheck(env)) {
      clear_java_exception(env, task);
    } else if (result == NULL) {
      task->eof = true;
    } else {
      jsize length = (*env)->GetArrayLength(env, result);
      task->output = malloc((size_t)(length > 0 ? length : 1));
      if (task->output == NULL) {
        task->error = 1;
        snprintf(task->error_message, sizeof(task->error_message), "out of memory");
      } else {
        (*env)->GetByteArrayRegion(env, result, 0, length, (jbyte *)task->output);
        task->output_len = (size_t)length;
      }
      (*env)->DeleteLocalRef(env, result);
    }
  } else if (task->op == kOpWrite) {
    jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "writeStdin", "([B)I");
    jbyteArray data = (*env)->NewByteArray(env, (jsize)task->input_len);
    (*env)->SetByteArrayRegion(env, data, 0, (jsize)task->input_len, (const jbyte *)task->input);
    task->result = (*env)->CallIntMethod(env, child->process, method, data);
    (*env)->DeleteLocalRef(env, data);
    if ((*env)->ExceptionCheck(env)) {
      clear_java_exception(env, task);
    }
  } else {
    jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "waitFor", "()I");
    task->result = (*env)->CallIntMethod(env, child->process, method);
    if ((*env)->ExceptionCheck(env)) {
      clear_java_exception(env, task);
    }
  }
  bridge_release(child, env);
}

static void free_task(JSContext *ctx, child_task_t *task) {
  free(task->input);
  free(task->output);
  if (!JS_IsUndefined(task->resolve)) {
    JS_FreeValue(ctx, task->resolve);
  }
  if (!JS_IsUndefined(task->reject)) {
    JS_FreeValue(ctx, task->reject);
  }
  free(task);
}

static void task_after(void *arg, int status) {
  child_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK && task->error == 0) {
    task->error = 1;
    snprintf(task->error_message, sizeof(task->error_message), "child task cancelled");
  }
  if (task->error != 0) {
    JSValue error = js_error_value(ctx, "ERR_CHILD_PROCESS", task->error_message);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result;
    if (task->op == kOpRead) {
      result = task->eof ? JS_NULL
                         : JS_NewArrayBufferCopy(ctx, task->output, task->output_len);
    } else if (task->op == kOpWrite) {
      result = JS_NewInt32(ctx, task->result);
    } else {
      result = JS_NewInt32(ctx, task->result);
    }
    JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, result);
  }
  free_task(ctx, task);
}

/* ------------------------------------------------------------------------- */
/* Native entry points                                                       */
/* ------------------------------------------------------------------------- */

static jobjectArray string_array_from_js(JSContext *ctx, JNIEnv *env,
                                         JSValueConst value, bool *ok) {
  *ok = false;
  if (!JS_IsArray(ctx, value)) {
    return NULL;
  }
  uint32_t count = 0;
  JSValue length_value = JS_GetPropertyStr(ctx, value, "length");
  JS_ToUint32(ctx, &count, length_value);
  JS_FreeValue(ctx, length_value);
  jclass string_class = (*env)->FindClass(env, "java/lang/String");
  jobjectArray array = (*env)->NewObjectArray(env, (jsize)count, string_class, NULL);
  (*env)->DeleteLocalRef(env, string_class);
  for (uint32_t i = 0; i < count; i++) {
    JSValue item = JS_GetPropertyUint32(ctx, value, i);
    const char *text = JS_ToCString(ctx, item);
    jstring converted = text != NULL ? (*env)->NewStringUTF(env, text) : NULL;
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, item);
    if (converted == NULL) {
      (*env)->DeleteLocalRef(env, array);
      return NULL;
    }
    (*env)->SetObjectArrayElement(env, array, (jsize)i, converted);
    (*env)->DeleteLocalRef(env, converted);
  }
  *ok = true;
  return array;
}

static JSValue native_run_sync(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "runSync requires a command array");
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "child_process requires the Java runtime");
  }
  bool ok = false;
  jobjectArray command = string_array_from_js(ctx, env, argv[0], &ok);
  if (!ok) {
    return JS_ThrowTypeError(ctx, "command must be an array of strings");
  }
  jobjectArray environment = NULL;
  if (argc >= 2 && JS_IsArray(ctx, argv[1])) {
    bool env_ok = false;
    environment = string_array_from_js(ctx, env, argv[1], &env_ok);
    if (!env_ok) {
      environment = NULL;
    }
  }
  jstring cwd = NULL;
  if (argc >= 3 && JS_IsString(argv[2])) {
    const char *text = JS_ToCString(ctx, argv[2]);
    if (text != NULL) {
      cwd = (*env)->NewStringUTF(env, text);
      JS_FreeCString(ctx, text);
    }
  }
  jbyteArray input = NULL;
  if (argc >= 4 && !JS_IsUndefined(argv[3]) && !JS_IsNull(argv[3])) {
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(ctx, &total, argv[3]);
    if (base != NULL) {
      input = (*env)->NewByteArray(env, (jsize)total);
      (*env)->SetByteArrayRegion(env, input, 0, (jsize)total, (const jbyte *)base);
    } else {
      JS_FreeValue(ctx, JS_GetException(ctx));
    }
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/ChildProcessBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, command);
    if (environment != NULL) (*env)->DeleteLocalRef(env, environment);
    if (cwd != NULL) (*env)->DeleteLocalRef(env, cwd);
    if (input != NULL) (*env)->DeleteLocalRef(env, input);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "ChildProcessBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "runSync",
      "([Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;[B)[Ljava/lang/String;");
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, command, environment, cwd, input);
  (*env)->DeleteLocalRef(env, command);
  if (environment != NULL) (*env)->DeleteLocalRef(env, environment);
  if (cwd != NULL) (*env)->DeleteLocalRef(env, cwd);
  if (input != NULL) (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
    }
    return js_error(ctx, "ERR_CHILD_PROCESS", "unable to spawn the child process");
  }
  const char *fields[2] = {"stdoutBase64", "stderrBase64"};
  JSValue object = JS_NewObject(ctx);
  for (int i = 0; i < 2; i++) {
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
  jstring status_value = (jstring)(*env)->GetObjectArrayElement(env, result, 2);
  const char *status_text = status_value != NULL
      ? (*env)->GetStringUTFChars(env, status_value, NULL) : NULL;
  JS_SetPropertyStr(ctx, object, "status",
                    JS_NewInt32(ctx, status_text != NULL ? atoi(status_text) : -1));
  if (status_text != NULL) {
    (*env)->ReleaseStringUTFChars(env, status_value, status_text);
  }
  if (status_value != NULL) {
    (*env)->DeleteLocalRef(env, status_value);
  }
  (*env)->DeleteLocalRef(env, result);
  return object;
}

static JSValue native_spawn(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "spawn requires a command array");
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "child_process requires the Java runtime");
  }
  JSValue command_array = argv[0];
  if (!JS_IsArray(ctx, command_array)) {
    return JS_ThrowTypeError(ctx, "command must be an array of strings");
  }
  uint32_t command_count = 0;
  JSValue length_value = JS_GetPropertyStr(ctx, command_array, "length");
  JS_ToUint32(ctx, &command_count, length_value);
  JS_FreeValue(ctx, length_value);
  if (command_count == 0) {
    return JS_ThrowTypeError(ctx, "command must not be empty");
  }
  jclass string_class = (*env)->FindClass(env, "java/lang/String");
  jobjectArray command = (*env)->NewObjectArray(env, (jsize)command_count, string_class, NULL);
  (*env)->DeleteLocalRef(env, string_class);
  for (uint32_t i = 0; i < command_count; i++) {
    JSValue item = JS_GetPropertyUint32(ctx, command_array, i);
    const char *text = JS_ToCString(ctx, item);
    jstring converted = text != NULL ? (*env)->NewStringUTF(env, text) : NULL;
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, item);
    if (converted == NULL) {
      (*env)->DeleteLocalRef(env, command);
      return JS_ThrowTypeError(ctx, "command entries must be strings");
    }
    (*env)->SetObjectArrayElement(env, command, (jsize)i, converted);
    (*env)->DeleteLocalRef(env, converted);
  }
  jobjectArray environment = NULL;
  if (argc >= 2 && JS_IsArray(ctx, argv[1])) {
    uint32_t env_count = 0;
    JSValue env_length = JS_GetPropertyStr(ctx, argv[1], "length");
    JS_ToUint32(ctx, &env_count, env_length);
    JS_FreeValue(ctx, env_length);
    jclass string_class2 = (*env)->FindClass(env, "java/lang/String");
    environment = (*env)->NewObjectArray(env, (jsize)env_count, string_class2, NULL);
    (*env)->DeleteLocalRef(env, string_class2);
    for (uint32_t i = 0; i < env_count; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, argv[1], i);
      const char *text = JS_ToCString(ctx, item);
      jstring converted = text != NULL ? (*env)->NewStringUTF(env, text) : NULL;
      if (text != NULL) {
        JS_FreeCString(ctx, text);
      }
      JS_FreeValue(ctx, item);
      if (converted != NULL) {
        (*env)->SetObjectArrayElement(env, environment, (jsize)i, converted);
        (*env)->DeleteLocalRef(env, converted);
      }
    }
  }
  jstring cwd = NULL;
  if (argc >= 3 && JS_IsString(argv[2])) {
    const char *text = JS_ToCString(ctx, argv[2]);
    if (text != NULL) {
      cwd = (*env)->NewStringUTF(env, text);
      JS_FreeCString(ctx, text);
    }
  }
  jclass bridge = (*env)->FindClass(env, "dev/jsruntime/ChildProcessBridge");
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, command);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "ChildProcessBridge is not on the classpath");
  }
  jmethodID constructor = (*env)->GetMethodID(
      env, bridge, "<init>", "([Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)V");
  jobject process = (*env)->NewObject(env, bridge, constructor, command, environment, cwd);
  (*env)->DeleteLocalRef(env, command);
  if (environment != NULL) {
    (*env)->DeleteLocalRef(env, environment);
  }
  if (cwd != NULL) {
    (*env)->DeleteLocalRef(env, cwd);
  }
  if ((*env)->ExceptionCheck(env) || process == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    return js_error(ctx, "ERR_CHILD_PROCESS", "unable to start the child process");
  }
  jclass bridge_global = (jclass)(*env)->NewGlobalRef(env, bridge);
  (*env)->DeleteLocalRef(env, bridge);
  jobject process_global = (*env)->NewGlobalRef(env, process);
  (*env)->DeleteLocalRef(env, process);
  child_handle_t *child = calloc(1, sizeof(*child));
  if (child == NULL) {
    (*env)->DeleteGlobalRef(env, process_global);
    (*env)->DeleteGlobalRef(env, bridge_global);
    return JS_ThrowOutOfMemory(ctx);
  }
  pthread_mutex_init(&child->lock, NULL);
  pthread_cond_init(&child->cond, NULL);
  child->id = ++next_id;
  child->process = process_global;
  child->bridge_class = bridge_global;
  child->context = jsrt_context_owner(ctx);
  if (child_count == child_cap) {
    size_t cap = child_cap != 0 ? child_cap * 2 : 8;
    child_handle_t **grown = realloc(children, cap * sizeof(*grown));
    if (grown == NULL) {
      free(child);
      (*env)->DeleteGlobalRef(env, process_global);
      (*env)->DeleteGlobalRef(env, bridge_global);
      return JS_ThrowOutOfMemory(ctx);
    }
    children = grown;
    child_cap = cap;
  }
  children[child_count++] = child;
  return JS_NewInt64(ctx, (int64_t)child->id);
}

static child_handle_t *child_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return NULL;
  }
  return find_child((uint64_t)id);
}

static JSValue start_async(JSContext *ctx, child_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(ctx, task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  if (!bridge_begin(task->child)) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    task->resolve = JS_UNDEFINED;
    task->reject = JS_UNDEFINED;
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "the child process is closing");
  }
  jsrt_threadpool_t *pool = jsrt_context_threadpool(task->context);
  if (pool == NULL || jsrt_threadpool_submit(pool, run_task, task_after, task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    task->resolve = JS_UNDEFINED;
    task->reject = JS_UNDEFINED;
    bridge_release(task->child, NULL);
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "child process thread pool is not available");
  }
  return promise;
}

static JSValue native_read(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_ThrowTypeError(ctx, "invalid child process handle");
  }
  child_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->child = child;
  task->op = kOpRead;
  int32_t stream = 1;
  if (argc >= 2) {
    JS_ToInt32(ctx, &stream, argv[1]);
  }
  int32_t max = 65536;
  if (argc >= 3) {
    JS_ToInt32(ctx, &max, argv[2]);
  }
  task->stream = stream;
  task->max_bytes = max > 0 ? max : 65536;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_async(ctx, task);
}

static JSValue native_read_available(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_ThrowTypeError(ctx, "invalid child process handle");
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "child_process requires the Java runtime");
  }
  int32_t stream = 1;
  if (argc >= 2) {
    JS_ToInt32(ctx, &stream, argv[1]);
  }
  int32_t max = 65536;
  if (argc >= 3) {
    JS_ToInt32(ctx, &max, argv[2]);
  }
  jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "readAvailable", "(II)[B");
  jbyteArray result = (jbyteArray)(*env)->CallObjectMethod(
      env, child->process, method, (jint)stream, (jint)(max > 0 ? max : 65536));
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_CHILD_PROCESS", "unable to read from the child process");
  }
  if (result == NULL) {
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
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_ThrowTypeError(ctx, "invalid child process handle");
  }
  size_t offset = 0;
  size_t length = 0;
  size_t element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, argv[1], &offset, &length, &element);
  if (JS_IsException(view)) {
    JS_FreeValue(ctx, view);
    return JS_ThrowTypeError(ctx, "stdin data must be a Buffer or typed array");
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
  JS_FreeValue(ctx, view);
  if (base == NULL) {
    return JS_ThrowTypeError(ctx, "stdin data must be a Buffer or typed array");
  }
  child_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->child = child;
  task->op = kOpWrite;
  task->input = malloc(length != 0 ? length : 1);
  if (task->input == NULL) {
    free(task);
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(task->input, base + offset, length);
  task->input_len = length;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_async(ctx, task);
}

static JSValue native_wait(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_ThrowTypeError(ctx, "invalid child process handle");
  }
  child_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->child = child;
  task->op = kOpWait;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  return start_async(ctx, task);
}

static JSValue native_exit_value(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_ThrowTypeError(ctx, "invalid child process handle");
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "child_process requires the Java runtime");
  }
  jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "exitValue", "()I");
  jint value = (*env)->CallIntMethod(env, child->process, method);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    return JS_ThrowInternalError(ctx, "unable to read the child exit code");
  }
  return JS_NewInt32(ctx, value);
}

static JSValue native_close_stdin(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_UNDEFINED;
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return JS_UNDEFINED;
  }
  jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "closeStdin", "()V");
  (*env)->CallVoidMethod(env, child->process, method);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
  }
  return JS_UNDEFINED;
}

static JSValue native_kill(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  child_handle_t *child = argc >= 1 ? child_from(ctx, argv[0]) : NULL;
  if (child == NULL) {
    return JS_UNDEFINED;
  }
  JNIEnv *env = child_env();
  if (env == NULL) {
    return JS_UNDEFINED;
  }
  jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "kill", "()V");
  (*env)->CallVoidMethod(env, child->process, method);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
  }
  return JS_UNDEFINED;
}

static void release_child(child_handle_t *child) {
  pthread_mutex_lock(&child->lock);
  child->closing = true;
  pthread_mutex_unlock(&child->lock);
  JNIEnv *env = child_env();
  if (env != NULL) {
    jmethodID method = (*env)->GetMethodID(env, child->bridge_class, "kill", "()V");
    (*env)->CallVoidMethod(env, child->process, method);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
    }
  }
  pthread_mutex_lock(&child->lock);
  while (child->outstanding > 0) {
    pthread_cond_wait(&child->cond, &child->lock);
  }
  pthread_mutex_unlock(&child->lock);
  if (env != NULL) {
    (*env)->DeleteGlobalRef(env, child->process);
    (*env)->DeleteGlobalRef(env, child->bridge_class);
  }
  pthread_cond_destroy(&child->cond);
  pthread_mutex_destroy(&child->lock);
  free(child);
}

static void child_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = child_count; i > 0; i--) {
    child_handle_t *child = children[i - 1];
    if (child->context != context) {
      continue;
    }
    children[i - 1] = children[--child_count];
    release_child(child);
  }
}


/* ------------------------------------------------------------------------- */
/* Local IPC channel: a pipe watched by the event loop (no thread-pool wait).  */
/* ------------------------------------------------------------------------- */

typedef struct {
  uint64_t id;
  jsrt_context_t *context;
  JSValue callback;
  int read_fd;
  int write_fd;
  bool closed;
} ipc_handle_t;

static ipc_handle_t **ipc_handles;
static size_t ipc_count;
static size_t ipc_cap;
static uint64_t next_ipc_id;

static ipc_handle_t *find_ipc(uint64_t id) {
  for (size_t i = 0; i < ipc_count; i++) {
    if (ipc_handles[i]->id == id) {
      return ipc_handles[i];
    }
  }
  return NULL;
}

static void ipc_read_cb(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)fd;
  ipc_handle_t *ipc = arg;
  if (ipc == NULL || ipc->closed || (events & JSRT_IO_READ) == 0) {
    return;
  }
  JSContext *ctx = jsrt_context_js(ipc->context);
  char buffer[8192];
  for (;;) {
    ssize_t length = read(ipc->read_fd, buffer, sizeof(buffer));
    if (length < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    if (length == 0) {
      break;
    }
    JSValue text = JS_NewStringLen(ctx, buffer, (size_t)length);
    JSValue result = JS_Call(ctx, ipc->callback, JS_UNDEFINED, 1, &text);
    JS_FreeValue(ctx, text);
    if (JS_IsException(result)) {
      jsrt_context_dump_exception(ipc->context);
      jsrt_context_clear_error(ipc->context);
    }
    JS_FreeValue(ctx, result);
  }
}

static void ipc_release(ipc_handle_t *ipc) {
  jsrt_context_t *context = ipc->context;
  jsrt_loop_remove_fd(jsrt_context_loop(context), ipc->read_fd);
  if (ipc->write_fd >= 0) {
    close(ipc->write_fd);
  }
  if (ipc->read_fd >= 0) {
    close(ipc->read_fd);
  }
  JS_FreeValue(jsrt_context_js(context), ipc->callback);
  for (size_t i = 0; i < ipc_count; i++) {
    if (ipc_handles[i] == ipc) {
      ipc_handles[i] = ipc_handles[--ipc_count];
      break;
    }
  }
  free(ipc);
}

static JSValue native_ipc_create(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
    return JS_ThrowTypeError(ctx, "ipcCreate requires a callback");
  }
  int fds[2];
  if (pipe(fds) != 0) {
    return JS_ThrowInternalError(ctx, "cannot create IPC pipe");
  }
  ipc_handle_t *ipc = calloc(1, sizeof(*ipc));
  if (ipc == NULL) {
    close(fds[0]);
    close(fds[1]);
    return JS_ThrowOutOfMemory(ctx);
  }
  ipc->id = ++next_ipc_id;
  ipc->context = jsrt_context_owner(ctx);
  ipc->callback = JS_DupValue(ctx, argv[0]);
  ipc->read_fd = fds[0];
  ipc->write_fd = fds[1];
  if (jsrt_loop_add_fd_ex(jsrt_context_loop(ipc->context), ipc->read_fd,
                          JSRT_IO_READ, 0, ipc_read_cb, ipc) != JSRT_OK) {
    JS_FreeValue(ctx, ipc->callback);
    close(fds[0]);
    close(fds[1]);
    free(ipc);
    return JS_ThrowInternalError(ctx, "cannot register IPC pipe with the loop");
  }
  if (ipc_count == ipc_cap) {
    size_t cap = ipc_cap != 0 ? ipc_cap * 2 : 8;
    ipc_handle_t **grown = realloc(ipc_handles, cap * sizeof(*grown));
    if (grown != NULL) {
      ipc_handles = grown;
      ipc_cap = cap;
    }
  }
  if (ipc_count >= ipc_cap) {
    jsrt_loop_remove_fd(jsrt_context_loop(ipc->context), ipc->read_fd);
    JS_FreeValue(ctx, ipc->callback);
    close(fds[0]);
    close(fds[1]);
    free(ipc);
    return JS_ThrowOutOfMemory(ctx);
  }
  ipc_handles[ipc_count++] = ipc;
  return JS_NewFloat64(ctx, (double)ipc->id);
}

static JSValue native_ipc_send(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "ipcSend requires (handle, message)");
  }
  double id = 0;
  JS_ToFloat64(ctx, &id, argv[0]);
  ipc_handle_t *ipc = find_ipc((uint64_t)id);
  if (ipc == NULL || ipc->closed) {
    return JS_Throw(ctx, js_error(ctx, "ERR_IPC_DISCONNECTED", "IPC channel is closed"));
  }
  const char *text = JS_ToCString(ctx, argv[1]);
  if (text == NULL) {
    return JS_EXCEPTION;
  }
  size_t length = strlen(text);
  if (write(ipc->write_fd, text, length) < 0 ||
      write(ipc->write_fd, "\n", 1) < 0) {
    JS_FreeCString(ctx, text);
    return JS_Throw(ctx, js_error(ctx, "ERR_IPC_WRITE", "IPC write failed"));
  }
  JS_FreeCString(ctx, text);
  return JS_UNDEFINED;
}

static JSValue native_ipc_close(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_UNDEFINED;
  }
  double id = 0;
  JS_ToFloat64(ctx, &id, argv[0]);
  ipc_handle_t *ipc = find_ipc((uint64_t)id);
  if (ipc != NULL) {
    ipc->closed = true;
    ipc_release(ipc);
  }
  return JS_UNDEFINED;
}

static void ipc_cleanup(void *opaque) {
  (void)opaque;
  while (ipc_count > 0) {
    ipc_release(ipc_handles[ipc_count - 1]);
  }
}

int jsrt_child_process_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, child_cleanup, context);
  jsrt_context_add_cleanup(context, ipc_cleanup, context);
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
  DEFINE("spawn", native_spawn, 3);
  DEFINE("runSync", native_run_sync, 4);
  DEFINE("read", native_read, 3);
  DEFINE("readAvailable", native_read_available, 3);
  DEFINE("write", native_write, 2);
  DEFINE("wait", native_wait, 1);
  DEFINE("exitValue", native_exit_value, 1);
  DEFINE("closeStdin", native_close_stdin, 1);
  DEFINE("kill", native_kill, 1);
  DEFINE("ipcCreate", native_ipc_create, 1);
  DEFINE("ipcSend", native_ipc_send, 2);
  DEFINE("ipcClose", native_ipc_close, 1);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_child_process", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:child_process",
                                      jsrt_child_process_qbc,
                                      jsrt_child_process_qbc_size);
}
