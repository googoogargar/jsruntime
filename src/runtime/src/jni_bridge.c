/*
 * JNI bridge: the interface the embedding Java layer (and the Android app)
 * uses to drive the runtime.
 *
 * Contract: all JsRuntime methods must be called from the same thread that
 * created the runtime; that thread becomes the event loop thread while
 * nativeRun() is executing.
 */
#define _GNU_SOURCE
#include <jni.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/jni_env.h"
#include "internal/module_system.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"

#ifndef JSRT_RUNTIME_VERSION
#define JSRT_RUNTIME_VERSION "0.0.0"
#endif

static JavaVM *jsrt_java_vm = NULL;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)reserved;
  jsrt_java_vm = vm;
  return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL JNI_OnUnload(JavaVM *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  jsrt_java_vm = NULL;
}

JavaVM *jsrt_java_vm_get(void) { return jsrt_java_vm; }

JNIEnv *jsrt_jni_env_get(void) {
  if (jsrt_java_vm == NULL) {
    return NULL;
  }
  JNIEnv *env = NULL;
  jint status = (*jsrt_java_vm)->GetEnv(jsrt_java_vm, (void **)&env,
                                        JNI_VERSION_1_6);
  if (status == JNI_EDETACHED) {
    if ((*jsrt_java_vm)->AttachCurrentThread(jsrt_java_vm, (void **)&env, NULL) !=
        JNI_OK) {
      return NULL;
    }
  } else if (status != JNI_OK) {
    return NULL;
  }
  return env;
}

void jsrt_jni_env_detach(void) {
  if (jsrt_java_vm == NULL) {
    return;
  }
  (void)(*jsrt_java_vm)->DetachCurrentThread(jsrt_java_vm);
}

/* ------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* ------------------------------------------------------------------------- */

static jsrt_context_t *context_from_handle(jlong handle) {
  return (jsrt_context_t *)(intptr_t)handle;
}

static void throw_exception(JNIEnv *env, const char *class_name,
                            const char *message) {
  jclass cls = (*env)->FindClass(env, class_name);
  if (cls == NULL) {
    return; /* FindClass already left an exception pending */
  }
  (*env)->ThrowNew(env, cls, message != NULL ? message : "JSRuntime error");
  (*env)->DeleteLocalRef(env, cls);
}

/* Convert a Java string (UTF-16) to standard UTF-8 for QuickJS. */
static char *jstring_to_utf8(JNIEnv *env, jstring value, size_t *out_length) {
  if (value == NULL) {
    return NULL;
  }
  const jsize units = (*env)->GetStringLength(env, value);
  const jchar *chars = (*env)->GetStringChars(env, value, NULL);
  if (chars == NULL) {
    return NULL;
  }
  /* Worst case: 3 bytes per UTF-16 code unit. */
  char *out = malloc((size_t)units * 3 + 1);
  if (out == NULL) {
    (*env)->ReleaseStringChars(env, value, chars);
    return NULL;
  }
  size_t length = 0;
  for (jsize i = 0; i < units; i++) {
    uint32_t code = chars[i];
    if (code >= 0xD800 && code <= 0xDBFF && i + 1 < units &&
        chars[i + 1] >= 0xDC00 && chars[i + 1] <= 0xDFFF) {
      code = 0x10000 + ((code - 0xD800) << 10) + (chars[i + 1] - 0xDC00);
      i++;
    }
    if (code < 0x80) {
      out[length++] = (char)code;
    } else if (code < 0x800) {
      out[length++] = (char)(0xC0 | (code >> 6));
      out[length++] = (char)(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
      out[length++] = (char)(0xE0 | (code >> 12));
      out[length++] = (char)(0x80 | ((code >> 6) & 0x3F));
      out[length++] = (char)(0x80 | (code & 0x3F));
    } else {
      out[length++] = (char)(0xF0 | (code >> 18));
      out[length++] = (char)(0x80 | ((code >> 12) & 0x3F));
      out[length++] = (char)(0x80 | ((code >> 6) & 0x3F));
      out[length++] = (char)(0x80 | (code & 0x3F));
    }
  }
  out[length] = '\0';
  (*env)->ReleaseStringChars(env, value, chars);
  if (out_length != NULL) {
    *out_length = length;
  }
  return out;
}

/* Convert a JS value to a Java string. CESU-8 is exactly what NewStringUTF
 * expects, so astral characters survive the round trip. */
static jstring jsvalue_to_jstring(JNIEnv *env, JSContext *ctx, JSValueConst value) {
  size_t length = 0;
  const char *text = JS_ToCStringLen2(ctx, &length, value, true);
  if (text == NULL) {
    return NULL;
  }
  jstring result = (*env)->NewStringUTF(env, text);
  JS_FreeCString(ctx, text);
  return result;
}

static char *filename_or_default(JNIEnv *env, jstring filename) {
  char *name = jstring_to_utf8(env, filename, NULL);
  if (name == NULL) {
    name = malloc(strlen("<eval>") + 1);
    if (name != NULL) {
      strcpy(name, "<eval>");
    }
  }
  return name;
}

/* ------------------------------------------------------------------------- */
/* Native methods (dev.jsruntime.JsRuntime)                                   */
/* ------------------------------------------------------------------------- */

JNIEXPORT jlong JNICALL Java_dev_jsruntime_JsRuntime_nativeCreate(JNIEnv *env,
                                                                  jclass clazz) {
  (void)env;
  (void)clazz;
  jsrt_context_t *context = jsrt_context_new();
  if (context == NULL) {
    return 0;
  }
  if (jsrt_java_vm != NULL) {
    jsrt_threadpool_t *pool = jsrt_context_threadpool(context);
    if (pool != NULL) {
      jsrt_threadpool_set_java_vm(pool, jsrt_java_vm);
    }
  }
  return (jlong)(intptr_t)context;
}

JNIEXPORT void JNICALL Java_dev_jsruntime_JsRuntime_nativeDestroy(JNIEnv *env,
                                                                  jclass clazz,
                                                                  jlong handle) {
  (void)env;
  (void)clazz;
  jsrt_context_free(context_from_handle(handle));
}

JNIEXPORT jstring JNICALL
Java_dev_jsruntime_JsRuntime_nativeEval(JNIEnv *env, jclass clazz, jlong handle,
                                        jstring source, jstring filename) {
  (void)clazz;
  jsrt_context_t *context = context_from_handle(handle);
  if (context == NULL) {
    throw_exception(env, "java/lang/IllegalStateException",
                    "JSRuntime instance is closed");
    return NULL;
  }
  size_t source_length = 0;
  char *source_utf8 = jstring_to_utf8(env, source, &source_length);
  char *source_name = filename_or_default(env, filename);
  if (source_utf8 == NULL || source_name == NULL) {
    free(source_utf8);
    free(source_name);
    throw_exception(env, "java/lang/OutOfMemoryError", "cannot copy script source");
    return NULL;
  }

  jsrt_context_clear_error(context);
  JSContext *ctx = jsrt_context_js(context);
  JSValue value = JS_Eval(ctx, source_utf8, source_length, source_name,
                          JS_EVAL_TYPE_GLOBAL);
  free(source_utf8);
  free(source_name);

  if (JS_IsException(value)) {
    jsrt_context_dump_exception(context);
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return NULL;
  }
  jstring result = jsvalue_to_jstring(env, ctx, value);
  JS_FreeValue(ctx, value);
  return result;
}

JNIEXPORT jint JNICALL Java_dev_jsruntime_JsRuntime_nativeRunMain(
    JNIEnv *env, jclass clazz, jlong handle, jstring path) {
  jsrt_context_t *context = context_from_handle(handle);
  char *path_utf8 = jstring_to_utf8(env, path, NULL);
  if (path_utf8 == NULL) {
    throw_exception(env, "java/lang/IllegalArgumentException", "path is null");
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, path_utf8);
  free(path_utf8);
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return -1;
  }
  JS_FreeValue(ctx, exports);
  jsrt_context_clear_error(context);
  if (jsrt_context_run(context) != 0) {
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return -1;
  }
  return jsrt_context_exit_requested(context) ? jsrt_context_exit_code(context)
                                              : 0;
}

JNIEXPORT jint JNICALL Java_dev_jsruntime_JsRuntime_nativeRunTransformMain(
    JNIEnv *env, jclass clazz, jlong handle, jstring path) {
  jsrt_context_t *context = context_from_handle(handle);
  char *path_utf8 = jstring_to_utf8(env, path, NULL);
  if (path_utf8 == NULL) {
    throw_exception(env, "java/lang/IllegalArgumentException", "path is null");
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_transform_main(context, path_utf8);
  free(path_utf8);
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return -1;
  }
  JS_FreeValue(ctx, exports);
  jsrt_context_clear_error(context);
  if (jsrt_context_run(context) != 0) {
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return -1;
  }
  return jsrt_context_exit_requested(context) ? jsrt_context_exit_code(context)
                                              : 0;
}

JNIEXPORT jint JNICALL Java_dev_jsruntime_JsRuntime_nativeRun(JNIEnv *env,
                                                              jclass clazz,
                                                              jlong handle) {
  (void)clazz;
  jsrt_context_t *context = context_from_handle(handle);
  if (context == NULL) {
    throw_exception(env, "java/lang/IllegalStateException",
                    "JSRuntime instance is closed");
    return -1;
  }
  jsrt_context_clear_error(context);
  if (jsrt_context_run(context) != 0) {
    throw_exception(env, "java/lang/RuntimeException",
                    jsrt_context_last_error(context));
    return -1;
  }
  return jsrt_context_exit_requested(context) ? jsrt_context_exit_code(context)
                                              : 0;
}

JNIEXPORT jstring JNICALL Java_dev_jsruntime_JsRuntime_nativeVersion(JNIEnv *env,
                                                                     jclass clazz) {
  (void)clazz;
  return (*env)->NewStringUTF(env, JSRT_RUNTIME_VERSION);
}
