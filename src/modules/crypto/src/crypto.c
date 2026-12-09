/*
 * node:crypto C side.
 *
 * All cryptography is delegated to Java/ART through JNI (MessageDigest, Mac,
 * SecureRandom, SecretKeyFactory) — no OpenSSL/libssl is bundled. Synchronous
 * Node APIs run on the loop thread; asynchronous APIs (webcrypto digest,
 * pbkdf2 callbacks) run on the general 2-thread pool, whose workers attach to
 * the JVM on demand and keep their JNIEnv.
 */
#define _GNU_SOURCE
#include "crypto/module.h"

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

extern const uint8_t jsrt_crypto_qbc[];
extern const uint32_t jsrt_crypto_qbc_size;

static JSValue js_error(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message", JS_NewString(ctx, message),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static JSValue java_error(JSContext *ctx, JNIEnv *env, const char *code) {
  if (env != NULL && (*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
  }
  return js_error(ctx, code, "The Java cryptography provider rejected the request");
}

static JNIEnv *require_env(JSContext *ctx) {
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    js_error(ctx, "ERR_JNI_UNAVAILABLE",
             "cryptography requires the Java runtime (JNI)");
    return NULL;
  }
  return env;
}

static int value_bytes(JSContext *ctx, JSValueConst value, const uint8_t **out,
                       size_t *out_len) {
  size_t offset = 0;
  size_t length = 0;
  size_t bytes_per_element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, value, &offset, &length,
                                        &bytes_per_element);
  if (!JS_IsException(view)) {
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
    JS_FreeValue(ctx, view);
    if (base == NULL) {
      return -1;
    }
    *out = base + offset;
    *out_len = length;
    return 0;
  }
  JS_FreeValue(ctx, view);
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, value);
  if (base == NULL) {
    return -1;
  }
  *out = base;
  *out_len = total;
  return 0;
}

/* ------------------------------------------------------------------------- */
/* Core operations (usable from the loop thread and pool workers)            */
/* ------------------------------------------------------------------------- */

static int do_digest(JNIEnv *env, const char *algorithm, const uint8_t *data,
                     size_t data_len, uint8_t **out, size_t *out_len) {
  jclass md_class = (*env)->FindClass(env, "java/security/MessageDigest");
  if (md_class == NULL) {
    return -1;
  }
  jmethodID get_instance =
      (*env)->GetStaticMethodID(env, md_class, "getInstance",
                                "(Ljava/lang/String;)Ljava/security/MessageDigest;");
  if (get_instance == NULL) {
    (*env)->DeleteLocalRef(env, md_class);
    return -1;
  }
  jstring jalgorithm = (*env)->NewStringUTF(env, algorithm);
  jobject md =
      (*env)->CallStaticObjectMethod(env, md_class, get_instance, jalgorithm);
  (*env)->DeleteLocalRef(env, jalgorithm);
  if (md == NULL) {
    (*env)->DeleteLocalRef(env, md_class);
    return -1;
  }
  jbyteArray input = (*env)->NewByteArray(env, (jsize)data_len);
  (*env)->SetByteArrayRegion(env, input, 0, (jsize)data_len, (const jbyte *)data);
  jmethodID digest_method =
      (*env)->GetMethodID(env, md_class, "digest", "([B)[B");
  jbyteArray output =
      (jbyteArray)(*env)->CallObjectMethod(env, md, digest_method, input);
  (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, md);
  (*env)->DeleteLocalRef(env, md_class);
  if (output == NULL) {
    return -1;
  }
  jsize length = (*env)->GetArrayLength(env, output);
  uint8_t *bytes = malloc((size_t)length);
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, output);
    return -1;
  }
  (*env)->GetByteArrayRegion(env, output, 0, length, (jbyte *)bytes);
  (*env)->DeleteLocalRef(env, output);
  *out = bytes;
  *out_len = (size_t)length;
  return 0;
}

static int do_hmac(JNIEnv *env, const char *algorithm, const uint8_t *key,
                   size_t key_len, const uint8_t *data, size_t data_len,
                   uint8_t **out, size_t *out_len) {
  jclass mac_class = (*env)->FindClass(env, "javax/crypto/Mac");
  jclass key_class = (*env)->FindClass(env, "javax/crypto/spec/SecretKeySpec");
  if (mac_class == NULL || key_class == NULL) {
    if (mac_class != NULL) (*env)->DeleteLocalRef(env, mac_class);
    if (key_class != NULL) (*env)->DeleteLocalRef(env, key_class);
    return -1;
  }
  jmethodID get_instance = (*env)->GetStaticMethodID(
      env, mac_class, "getInstance", "(Ljava/lang/String;)Ljavax/crypto/Mac;");
  jmethodID key_ctor = (*env)->GetMethodID(
      env, key_class, "<init>", "([BLjava/lang/String;)V");
  if (get_instance == NULL || key_ctor == NULL) {
    (*env)->DeleteLocalRef(env, mac_class);
    (*env)->DeleteLocalRef(env, key_class);
    return -1;
  }
  jbyteArray jkey = (*env)->NewByteArray(env, (jsize)key_len);
  (*env)->SetByteArrayRegion(env, jkey, 0, (jsize)key_len, (const jbyte *)key);
  /* SecretKeySpec wants the algorithm without the Hmac prefix. */
  const char *spec_algorithm =
      strncmp(algorithm, "Hmac", 4) == 0 ? algorithm + 4 : algorithm;
  jstring jspec = (*env)->NewStringUTF(env, spec_algorithm);
  jobject secret = (*env)->NewObject(env, key_class, key_ctor, jkey, jspec);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jspec);
  jstring jalgorithm = (*env)->NewStringUTF(env, algorithm);
  jobject mac = (*env)->CallStaticObjectMethod(env, mac_class, get_instance,
                                               jalgorithm);
  (*env)->DeleteLocalRef(env, jalgorithm);
  if (secret == NULL || mac == NULL) {
    if (secret != NULL) (*env)->DeleteLocalRef(env, secret);
    if (mac != NULL) (*env)->DeleteLocalRef(env, mac);
    (*env)->DeleteLocalRef(env, mac_class);
    (*env)->DeleteLocalRef(env, key_class);
    return -1;
  }
  jmethodID init_method = (*env)->GetMethodID(env, mac_class, "init",
                                              "(Ljava/security/Key;)V");
  (*env)->CallVoidMethod(env, mac, init_method, secret);
  (*env)->DeleteLocalRef(env, secret);
  jbyteArray input = (*env)->NewByteArray(env, (jsize)data_len);
  (*env)->SetByteArrayRegion(env, input, 0, (jsize)data_len, (const jbyte *)data);
  jmethodID do_final = (*env)->GetMethodID(env, mac_class, "doFinal", "([B)[B");
  jbyteArray output = (jbyteArray)(*env)->CallObjectMethod(env, mac, do_final, input);
  (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, mac);
  (*env)->DeleteLocalRef(env, mac_class);
  (*env)->DeleteLocalRef(env, key_class);
  if (output == NULL) {
    return -1;
  }
  jsize length = (*env)->GetArrayLength(env, output);
  uint8_t *bytes = malloc((size_t)length);
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, output);
    return -1;
  }
  (*env)->GetByteArrayRegion(env, output, 0, length, (jbyte *)bytes);
  (*env)->DeleteLocalRef(env, output);
  *out = bytes;
  *out_len = (size_t)length;
  return 0;
}

static int do_random(JNIEnv *env, size_t length, uint8_t *out) {
  jclass random_class = (*env)->FindClass(env, "java/security/SecureRandom");
  if (random_class == NULL) {
    return -1;
  }
  jmethodID ctor = (*env)->GetMethodID(env, random_class, "<init>", "()V");
  jmethodID next_bytes =
      (*env)->GetMethodID(env, random_class, "nextBytes", "([B)V");
  if (ctor == NULL || next_bytes == NULL) {
    (*env)->DeleteLocalRef(env, random_class);
    return -1;
  }
  jobject random = (*env)->NewObject(env, random_class, ctor);
  if (random == NULL) {
    (*env)->DeleteLocalRef(env, random_class);
    return -1;
  }
  jbyteArray bytes = (*env)->NewByteArray(env, (jsize)length);
  (*env)->CallVoidMethod(env, random, next_bytes, bytes);
  (*env)->GetByteArrayRegion(env, bytes, 0, (jsize)length, (jbyte *)out);
  (*env)->DeleteLocalRef(env, bytes);
  (*env)->DeleteLocalRef(env, random);
  (*env)->DeleteLocalRef(env, random_class);
  return 0;
}

static int do_pbkdf2(JNIEnv *env, const char *factory, const uint8_t *password,
                     size_t password_len, const uint8_t *salt, size_t salt_len,
                     int iterations, int key_length, uint8_t **out,
                     size_t *out_len) {
  jclass factory_class = (*env)->FindClass(env, "javax/crypto/SecretKeyFactory");
  jclass spec_class = (*env)->FindClass(env, "javax/crypto/spec/PBEKeySpec");
  if (factory_class == NULL || spec_class == NULL) {
    if (factory_class != NULL) (*env)->DeleteLocalRef(env, factory_class);
    if (spec_class != NULL) (*env)->DeleteLocalRef(env, spec_class);
    return -1;
  }
  jmethodID get_instance = (*env)->GetStaticMethodID(
      env, factory_class, "getInstance",
      "(Ljava/lang/String;)Ljavax/crypto/SecretKeyFactory;");
  jmethodID spec_ctor = (*env)->GetMethodID(env, spec_class, "<init>",
                                            "([C[BII)V");
  if (get_instance == NULL || spec_ctor == NULL) {
    (*env)->DeleteLocalRef(env, factory_class);
    (*env)->DeleteLocalRef(env, spec_class);
    return -1;
  }
  jstring jfactory = (*env)->NewStringUTF(env, factory);
  jobject secret_factory =
      (*env)->CallStaticObjectMethod(env, factory_class, get_instance, jfactory);
  (*env)->DeleteLocalRef(env, jfactory);
  if (secret_factory == NULL) {
    (*env)->DeleteLocalRef(env, factory_class);
    (*env)->DeleteLocalRef(env, spec_class);
    return -1;
  }
  jcharArray characters = (*env)->NewCharArray(env, (jsize)password_len);
  jchar *chars = malloc((password_len != 0 ? password_len : 1) * sizeof(jchar));
  if (chars == NULL) {
    (*env)->DeleteLocalRef(env, characters);
    (*env)->DeleteLocalRef(env, secret_factory);
    (*env)->DeleteLocalRef(env, factory_class);
    (*env)->DeleteLocalRef(env, spec_class);
    return -1;
  }
  for (size_t i = 0; i < password_len; i++) {
    chars[i] = (jchar)password[i];
  }
  (*env)->SetCharArrayRegion(env, characters, 0, (jsize)password_len, chars);
  free(chars);
  jbyteArray salt_array = (*env)->NewByteArray(env, (jsize)salt_len);
  (*env)->SetByteArrayRegion(env, salt_array, 0, (jsize)salt_len,
                             (const jbyte *)salt);
  /* Node's keylen is bytes; PBEKeySpec expects the key length in bits. */
  jobject spec = (*env)->NewObject(env, spec_class, spec_ctor, characters,
                                   salt_array, iterations, key_length * 8);
  (*env)->DeleteLocalRef(env, characters);
  (*env)->DeleteLocalRef(env, salt_array);
  if (spec == NULL) {
    (*env)->DeleteLocalRef(env, secret_factory);
    (*env)->DeleteLocalRef(env, factory_class);
    (*env)->DeleteLocalRef(env, spec_class);
    return -1;
  }
  jmethodID generate = (*env)->GetMethodID(
      env, factory_class, "generateSecret",
      "(Ljava/security/spec/KeySpec;)Ljavax/crypto/SecretKey;");
  jobject secret =
      (*env)->CallObjectMethod(env, secret_factory, generate, spec);
  (*env)->DeleteLocalRef(env, spec);
  (*env)->DeleteLocalRef(env, secret_factory);
  (*env)->DeleteLocalRef(env, factory_class);
  (*env)->DeleteLocalRef(env, spec_class);
  if (secret == NULL) {
    return -1;
  }
  jclass key_interface = (*env)->FindClass(env, "javax/crypto/SecretKey");
  jmethodID get_encoded =
      (*env)->GetMethodID(env, key_interface, "getEncoded", "()[B");
  jbyteArray encoded =
      (jbyteArray)(*env)->CallObjectMethod(env, secret, get_encoded);
  (*env)->DeleteLocalRef(env, secret);
  (*env)->DeleteLocalRef(env, key_interface);
  if (encoded == NULL) {
    return -1;
  }
  jsize length = (*env)->GetArrayLength(env, encoded);
  uint8_t *bytes = malloc((size_t)length);
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, encoded);
    return -1;
  }
  (*env)->GetByteArrayRegion(env, encoded, 0, length, (jbyte *)bytes);
  (*env)->DeleteLocalRef(env, encoded);
  *out = bytes;
  *out_len = (size_t)length;
  return 0;
}

/* ------------------------------------------------------------------------- */
/* Synchronous native functions                                              */
/* ------------------------------------------------------------------------- */

static JSValue native_digest(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "digest requires (algorithm, data)");
  }
  const char *algorithm = JS_ToCString(ctx, argv[0]);
  const uint8_t *data = NULL;
  size_t data_len = 0;
  if (algorithm == NULL) {
    return JS_EXCEPTION;
  }
  if (value_bytes(ctx, argv[1], &data, &data_len) != 0) {
    JS_FreeCString(ctx, algorithm);
    return JS_ThrowTypeError(ctx, "digest data must be a Buffer or ArrayBuffer");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    JS_FreeCString(ctx, algorithm);
    return JS_EXCEPTION;
  }
  uint8_t *out = NULL;
  size_t out_len = 0;
  int rc = do_digest(env, algorithm, data, data_len, &out, &out_len);
  JS_FreeCString(ctx, algorithm);
  if (rc != 0) {
    return java_error(ctx, env, "ERR_CRYPTO_INVALID_DIGEST");
  }
  JSValue result = JS_NewArrayBufferCopy(ctx, out, out_len);
  free(out);
  return result;
}

static JSValue native_hmac(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "hmac requires (algorithm, key, data)");
  }
  const char *algorithm = JS_ToCString(ctx, argv[0]);
  const uint8_t *key = NULL;
  size_t key_len = 0;
  const uint8_t *data = NULL;
  size_t data_len = 0;
  if (algorithm == NULL) {
    return JS_EXCEPTION;
  }
  if (value_bytes(ctx, argv[1], &key, &key_len) != 0 ||
      value_bytes(ctx, argv[2], &data, &data_len) != 0) {
    JS_FreeCString(ctx, algorithm);
    return JS_ThrowTypeError(ctx, "hmac key/data must be buffers");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    JS_FreeCString(ctx, algorithm);
    return JS_EXCEPTION;
  }
  uint8_t *out = NULL;
  size_t out_len = 0;
  int rc = do_hmac(env, algorithm, key, key_len, data, data_len, &out, &out_len);
  JS_FreeCString(ctx, algorithm);
  if (rc != 0) {
    return java_error(ctx, env, "ERR_CRYPTO_INVALID_DIGEST");
  }
  JSValue result = JS_NewArrayBufferCopy(ctx, out, out_len);
  free(out);
  return result;
}

static JSValue native_random_bytes(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  int32_t size = 0;
  if (argc < 1 || JS_ToInt32(ctx, &size, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "randomBytes requires a size");
  }
  if (size < 0) {
    return JS_ThrowRangeError(ctx, "size must be non-negative");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  uint8_t *bytes = malloc((size_t)(size > 0 ? size : 1));
  if (bytes == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  if (do_random(env, (size_t)size, bytes) != 0) {
    free(bytes);
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue result = JS_NewArrayBufferCopy(ctx, bytes, (size_t)size);
  free(bytes);
  return result;
}

static JSValue native_pbkdf2_sync(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 5) {
    return JS_ThrowTypeError(ctx,
                             "pbkdf2 requires (factory, password, salt, iterations, keylen)");
  }
  const char *factory = JS_ToCString(ctx, argv[0]);
  const uint8_t *password = NULL;
  size_t password_len = 0;
  const uint8_t *salt = NULL;
  size_t salt_len = 0;
  int32_t iterations = 0;
  int32_t key_length = 0;
  if (factory == NULL) {
    return JS_EXCEPTION;
  }
  if (value_bytes(ctx, argv[1], &password, &password_len) != 0 ||
      value_bytes(ctx, argv[2], &salt, &salt_len) != 0) {
    JS_FreeCString(ctx, factory);
    return JS_ThrowTypeError(ctx, "pbkdf2 password/salt must be buffers");
  }
  JS_ToInt32(ctx, &iterations, argv[3]);
  JS_ToInt32(ctx, &key_length, argv[4]);
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    JS_FreeCString(ctx, factory);
    return JS_EXCEPTION;
  }
  uint8_t *out = NULL;
  size_t out_len = 0;
  int rc = do_pbkdf2(env, factory, password, password_len, salt, salt_len,
                     iterations, key_length, &out, &out_len);
  JS_FreeCString(ctx, factory);
  if (rc != 0) {
    return java_error(ctx, env, "ERR_CRYPTO_INVALID_DIGEST");
  }
  JSValue result = JS_NewArrayBufferCopy(ctx, out, out_len);
  free(out);
  return result;
}

/* ------------------------------------------------------------------------- */
/* Asynchronous operations on the general thread pool                        */
/* ------------------------------------------------------------------------- */

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  int op; /* 0 digest, 1 pbkdf2 */
  char *algorithm;
  uint8_t *data;
  size_t data_len;
  uint8_t *salt;
  size_t salt_len;
  int iterations;
  int key_length;
  uint8_t *out;
  size_t out_len;
  int failed;
} crypto_task_t;

static void crypto_work(void *arg) {
  crypto_task_t *task = arg;
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    task->failed = 1;
    return;
  }
  if (task->op == 0) {
    task->failed = do_digest(env, task->algorithm, task->data, task->data_len,
                             &task->out, &task->out_len) != 0;
  } else {
    task->failed =
        do_pbkdf2(env, task->algorithm, task->data, task->data_len, task->salt,
                  task->salt_len, task->iterations, task->key_length,
                  &task->out, &task->out_len) != 0;
  }
}

static void crypto_after(void *arg, int status) {
  crypto_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK || task->failed) {
    JSValue error = js_error(ctx, "ERR_CRYPTO", "cryptographic operation failed");
    JSValue ignored = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, ignored);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result = JS_NewArrayBufferCopy(ctx, task->out, task->out_len);
    JSValue ignored = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, ignored);
    JS_FreeValue(ctx, result);
  }
  JS_FreeValue(ctx, task->resolve);
  JS_FreeValue(ctx, task->reject);
  free(task->algorithm);
  free(task->data);
  free(task->salt);
  free(task->out);
  free(task);
}

static JSValue start_crypto_task(JSContext *ctx, crypto_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free(task->algorithm);
    free(task->data);
    free(task->salt);
    free(task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  jsrt_threadpool_t *pool = jsrt_context_threadpool(task->context);
  if (pool == NULL || jsrt_threadpool_submit(pool, crypto_work, crypto_after,
                                             task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    free(task->algorithm);
    free(task->data);
    free(task->salt);
    free(task);
    return JS_ThrowInternalError(ctx, "crypto thread pool is not available");
  }
  return promise;
}

static JSValue native_digest_async(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "digestAsync requires (algorithm, data)");
  }
  const char *algorithm = JS_ToCString(ctx, argv[0]);
  const uint8_t *data = NULL;
  size_t data_len = 0;
  if (algorithm == NULL) {
    return JS_EXCEPTION;
  }
  if (value_bytes(ctx, argv[1], &data, &data_len) != 0) {
    JS_FreeCString(ctx, algorithm);
    return JS_ThrowTypeError(ctx, "digest data must be a buffer");
  }
  crypto_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    JS_FreeCString(ctx, algorithm);
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = 0;
  task->algorithm = strdup(algorithm);
  JS_FreeCString(ctx, algorithm);
  task->data = malloc(data_len);
  if (task->data == NULL) {
    free(task->algorithm);
    free(task);
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(task->data, data, data_len);
  task->data_len = data_len;
  return start_crypto_task(ctx, task);
}

static JSValue native_pbkdf2_async(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 5) {
    return JS_ThrowTypeError(ctx, "pbkdf2Async requires (factory, password, salt, iterations, keylen)");
  }
  const char *factory = JS_ToCString(ctx, argv[0]);
  const uint8_t *password = NULL;
  size_t password_len = 0;
  const uint8_t *salt = NULL;
  size_t salt_len = 0;
  int32_t iterations = 0;
  int32_t key_length = 0;
  if (factory == NULL) {
    return JS_EXCEPTION;
  }
  if (value_bytes(ctx, argv[1], &password, &password_len) != 0 ||
      value_bytes(ctx, argv[2], &salt, &salt_len) != 0) {
    JS_FreeCString(ctx, factory);
    return JS_ThrowTypeError(ctx, "pbkdf2 password/salt must be buffers");
  }
  JS_ToInt32(ctx, &iterations, argv[3]);
  JS_ToInt32(ctx, &key_length, argv[4]);
  crypto_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    JS_FreeCString(ctx, factory);
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = 1;
  task->algorithm = strdup(factory);
  JS_FreeCString(ctx, factory);
  task->data = malloc(password_len);
  task->salt = malloc(salt_len);
  if ((password_len != 0 && task->data == NULL) ||
      (salt_len != 0 && task->salt == NULL)) {
    free(task->algorithm);
    free(task->data);
    free(task->salt);
    free(task);
    return JS_ThrowOutOfMemory(ctx);
  }
  if (password_len != 0) memcpy(task->data, password, password_len);
  if (salt_len != 0) memcpy(task->salt, salt, salt_len);
  task->data_len = password_len;
  task->salt_len = salt_len;
  task->iterations = iterations;
  task->key_length = key_length;
  return start_crypto_task(ctx, task);
}

int jsrt_crypto_install(jsrt_context_t *context) {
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
  DEFINE("digest", native_digest, 2);
  DEFINE("hmac", native_hmac, 3);
  DEFINE("randomBytes", native_random_bytes, 1);
  DEFINE("pbkdf2Sync", native_pbkdf2_sync, 5);
  DEFINE("digestAsync", native_digest_async, 2);
  DEFINE("pbkdf2Async", native_pbkdf2_async, 5);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_crypto", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:crypto", jsrt_crypto_qbc,
                                      jsrt_crypto_qbc_size);
}
