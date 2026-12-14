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


/* ------------------------------------------------------------------------- */
/* AES ciphers and RSA signatures through Java JCE                           */
/* ------------------------------------------------------------------------- */

typedef struct {
  uint64_t id;
  jobject cipher;
} crypto_cipher_t;

static crypto_cipher_t *ciphers;
static size_t cipher_count;
static size_t cipher_cap;
static uint64_t next_cipher_id;

static crypto_cipher_t *find_cipher(uint64_t id) {
  for (size_t i = 0; i < cipher_count; i++) {
    if (ciphers[i].id == id) {
      return &ciphers[i];
    }
  }
  return NULL;
}

static void remove_cipher(size_t index) {
  ciphers[index] = ciphers[--cipher_count];
}

static JSValue buffer_from_bytes(JSContext *ctx, const uint8_t *data, size_t length) {
  return JS_NewArrayBufferCopy(ctx, data != NULL ? data : (const uint8_t *)"",
                               length);
}

static jbyteArray jbyte_array(JNIEnv *env, const uint8_t *data, size_t length) {
  jbyteArray array = (*env)->NewByteArray(env, (jsize)length);
  if (length > 0 && data != NULL) {
    (*env)->SetByteArrayRegion(env, array, 0, (jsize)length, (const jbyte *)data);
  }
  return array;
}

static JSValue byte_array_to_buffer(JSContext *ctx, JNIEnv *env, jbyteArray array) {
  if (array == NULL) {
    return buffer_from_bytes(ctx, NULL, 0);
  }
  jsize length = (*env)->GetArrayLength(env, array);
  uint8_t *bytes = malloc((size_t)(length > 0 ? length : 1));
  if (bytes == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  (*env)->GetByteArrayRegion(env, array, 0, length, (jbyte *)bytes);
  JSValue result = JS_NewArrayBufferCopy(ctx, bytes, (size_t)length);
  free(bytes);
  return result;
}

static jclass crypto_bridge(JNIEnv *env) {
  return (*env)->FindClass(env, "dev/jsruntime/CryptoBridge");
}

static JSValue native_cbc_init(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "cbcInit requires (key, iv, encrypt)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *key = NULL;
  size_t key_len = 0;
  const uint8_t *iv = NULL;
  size_t iv_len = 0;
  if (value_bytes(ctx, argv[0], &key, &key_len) != 0 ||
      value_bytes(ctx, argv[1], &iv, &iv_len) != 0) {
    return JS_ThrowTypeError(ctx, "key and iv must be Buffers");
  }
  bool encrypt = JS_ToBool(ctx, argv[2]) != 0;
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "cbcInit", "([B[BZ)Ljavax/crypto/Cipher;");
  jbyteArray jkey = jbyte_array(env, key, key_len);
  jbyteArray jiv = jbyte_array(env, iv, iv_len);
  jobject cipher = (*env)->CallStaticObjectMethod(env, bridge, method, jkey, jiv,
                                                  (jboolean)encrypt);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jiv);
  (*env)->DeleteLocalRef(env, bridge);
  if (cipher == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  jobject global = (*env)->NewGlobalRef(env, cipher);
  (*env)->DeleteLocalRef(env, cipher);
  if (cipher_count == cipher_cap) {
    size_t cap = cipher_cap != 0 ? cipher_cap * 2 : 8;
    crypto_cipher_t *grown = realloc(ciphers, cap * sizeof(*grown));
    if (grown == NULL) {
      (*env)->DeleteGlobalRef(env, global);
      return JS_ThrowOutOfMemory(ctx);
    }
    ciphers = grown;
    cipher_cap = cap;
  }
  uint64_t id = ++next_cipher_id;
  ciphers[cipher_count].id = id;
  ciphers[cipher_count].cipher = global;
  cipher_count++;
  return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue cipher_call(JSContext *ctx, uint64_t id, const uint8_t *data,
                           size_t data_len, const char *method_name,
                           const char *signature, bool final_call) {
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  crypto_cipher_t *entry = find_cipher(id);
  if (entry == NULL) {
    return js_error(ctx, "ERR_CRYPTO", "unknown cipher handle");
  }
  jclass cipher_class = (*env)->FindClass(env, "javax/crypto/Cipher");
  if (cipher_class == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "javax.crypto.Cipher is unavailable");
  }
  jmethodID method = (*env)->GetMethodID(env, cipher_class, method_name, signature);
  jbyteArray input = jbyte_array(env, data, data_len);
  jbyteArray output = (jbyteArray)(*env)->CallObjectMethod(env, entry->cipher, method, input);
  (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, cipher_class);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    if (final_call) {
      size_t index = (size_t)(entry - ciphers);
      (*env)->DeleteGlobalRef(env, entry->cipher);
      remove_cipher(index);
    }
    return js_error(ctx, "ERR_CRYPTO", "cipher operation failed");
  }
  JSValue result = byte_array_to_buffer(ctx, env, output);
  if (output != NULL) {
    (*env)->DeleteLocalRef(env, output);
  }
  if (final_call) {
    size_t index = (size_t)(entry - ciphers);
    (*env)->DeleteGlobalRef(env, entry->cipher);
    remove_cipher(index);
  }
  return result;
}

static JSValue native_cbc_update(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 2 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "cbcUpdate requires (handle, data)");
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[1], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  return cipher_call(ctx, (uint64_t)id, data, length, "update", "([B)[B", false);
}

static JSValue native_cbc_final(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "cbcFinal requires a handle");
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (argc >= 2 && !JS_IsUndefined(argv[1])) {
    if (value_bytes(ctx, argv[1], &data, &length) != 0) {
      return JS_ThrowTypeError(ctx, "data must be a Buffer");
    }
  }
  return cipher_call(ctx, (uint64_t)id, data, length, "doFinal", "([B)[B", true);
}

static JSValue native_gcm_encrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx, "gcmEncrypt requires (key, iv, aad, data)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *key = NULL;
  size_t key_len = 0;
  const uint8_t *iv = NULL;
  size_t iv_len = 0;
  const uint8_t *aad = NULL;
  size_t aad_len = 0;
  const uint8_t *data = NULL;
  size_t data_len = 0;
  if (value_bytes(ctx, argv[0], &key, &key_len) != 0 ||
      value_bytes(ctx, argv[1], &iv, &iv_len) != 0 ||
      value_bytes(ctx, argv[3], &data, &data_len) != 0) {
    return JS_ThrowTypeError(ctx, "key, iv and data must be Buffers");
  }
  if (!JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) {
    if (value_bytes(ctx, argv[2], &aad, &aad_len) != 0) {
      return JS_ThrowTypeError(ctx, "aad must be a Buffer");
    }
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "gcmEncrypt", "([B[B[B[B)[[B");
  jbyteArray jkey = jbyte_array(env, key, key_len);
  jbyteArray jiv = jbyte_array(env, iv, iv_len);
  jbyteArray jaad = aad != NULL ? jbyte_array(env, aad, aad_len) : NULL;
  jbyteArray jdata = jbyte_array(env, data, data_len);
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jkey, jiv, jaad, jdata);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jiv);
  if (jaad != NULL) {
    (*env)->DeleteLocalRef(env, jaad);
  }
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue array = JS_NewArray(ctx);
  for (int i = 0; i < 2; i++) {
    jbyteArray part = (jbyteArray)(*env)->GetObjectArrayElement(env, result, i);
    JS_SetPropertyUint32(ctx, array, (uint32_t)i, byte_array_to_buffer(ctx, env, part));
    if (part != NULL) {
      (*env)->DeleteLocalRef(env, part);
    }
  }
  (*env)->DeleteLocalRef(env, result);
  return array;
}

static JSValue native_gcm_decrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 5) {
    return JS_ThrowTypeError(ctx, "gcmDecrypt requires (key, iv, aad, data, tag)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *key = NULL;
  size_t key_len = 0;
  const uint8_t *iv = NULL;
  size_t iv_len = 0;
  const uint8_t *aad = NULL;
  size_t aad_len = 0;
  const uint8_t *data = NULL;
  size_t data_len = 0;
  const uint8_t *tag = NULL;
  size_t tag_len = 0;
  if (value_bytes(ctx, argv[0], &key, &key_len) != 0 ||
      value_bytes(ctx, argv[1], &iv, &iv_len) != 0 ||
      value_bytes(ctx, argv[3], &data, &data_len) != 0 ||
      value_bytes(ctx, argv[4], &tag, &tag_len) != 0) {
    return JS_ThrowTypeError(ctx, "key, iv, data and tag must be Buffers");
  }
  if (!JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) {
    if (value_bytes(ctx, argv[2], &aad, &aad_len) != 0) {
      return JS_ThrowTypeError(ctx, "aad must be a Buffer");
    }
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "gcmDecrypt", "([B[B[B[B[B)[B");
  jbyteArray jkey = jbyte_array(env, key, key_len);
  jbyteArray jiv = jbyte_array(env, iv, iv_len);
  jbyteArray jaad = aad != NULL ? jbyte_array(env, aad, aad_len) : NULL;
  jbyteArray jdata = jbyte_array(env, data, data_len);
  jbyteArray jtag = jbyte_array(env, tag, tag_len);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jkey, jiv, jaad, jdata, jtag);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jiv);
  if (jaad != NULL) {
    (*env)->DeleteLocalRef(env, jaad);
  }
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, jtag);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JNIEnv *crypto_env_or_error(JSContext *ctx) {
  return require_env(ctx);
}

static jstring jstring_from_js(JNIEnv *env, JSContext *ctx, JSValueConst value) {
  const char *text = JS_ToCString(ctx, value);
  if (text == NULL) {
    return NULL;
  }
  jstring result = (*env)->NewStringUTF(env, text);
  JS_FreeCString(ctx, text);
  return result;
}

static JSValue native_generate_key_pair(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  int32_t bits = 2048;
  if (argc >= 1) {
    JS_ToInt32(ctx, &bits, argv[0]);
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "generateRsaKeyPair", "(I)[Ljava/lang/String;");
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, (jint)bits);
  if (result == NULL) {
    (*env)->DeleteLocalRef(env, bridge);
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue object = JS_NewObject(ctx);
  const char *names[2] = {"privateKey", "publicKey"};
  for (int i = 0; i < 2; i++) {
    jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
    const char *text = value != NULL ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    JS_SetPropertyStr(ctx, object, names[i], JS_NewString(ctx, text != NULL ? text : ""));
    if (text != NULL) {
      (*env)->ReleaseStringUTFChars(env, value, text);
    }
    if (value != NULL) {
      (*env)->DeleteLocalRef(env, value);
    }
  }
  (*env)->DeleteLocalRef(env, result);
  (*env)->DeleteLocalRef(env, bridge);
  return object;
}

static JSValue native_generate_ec_key_pair(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *curve = argc >= 1 ? JS_ToCString(ctx, argv[0]) : NULL;
  if (curve == NULL) {
    curve = "P-256";
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    if (argc >= 1) JS_FreeCString(ctx, curve);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "generateEcKeyPair", "(Ljava/lang/String;)[Ljava/lang/String;");
  jstring jcurve = (*env)->NewStringUTF(env, curve);
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jcurve);
  (*env)->DeleteLocalRef(env, jcurve);
  if (argc >= 1) JS_FreeCString(ctx, curve);
  if (result == NULL) {
    (*env)->DeleteLocalRef(env, bridge);
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue object = JS_NewObject(ctx);
  const char *names[2] = {"privateKey", "publicKey"};
  for (int i = 0; i < 2; i++) {
    jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
    const char *text = value != NULL ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    JS_SetPropertyStr(ctx, object, names[i], JS_NewString(ctx, text != NULL ? text : ""));
    if (text != NULL) {
      (*env)->ReleaseStringUTFChars(env, value, text);
    }
    if (value != NULL) {
      (*env)->DeleteLocalRef(env, value);
    }
  }
  (*env)->DeleteLocalRef(env, result);
  (*env)->DeleteLocalRef(env, bridge);
  return object;
}

static JSValue native_sign(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "sign requires (algorithm, data, key)");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t data_len = 0;
  if (value_bytes(ctx, argv[1], &data, &data_len) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "sign", "(Ljava/lang/String;[BLjava/lang/String;)[B");
  jstring algorithm = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, data_len);
  jstring key = jstring_from_js(env, ctx, argv[2]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, algorithm, jdata, key);
  (*env)->DeleteLocalRef(env, algorithm);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, key);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_jwk_export(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "jwkExport", "(Ljava/lang/String;Z)Ljava/lang/String;");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jboolean is_private = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, pem, is_private);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  const char *text = (*env)->GetStringUTFChars(env, result, NULL);
  JSValue output = JS_NewString(ctx, text != NULL ? text : "");
  if (text != NULL) {
    (*env)->ReleaseStringUTFChars(env, result, text);
  }
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_jwk_import(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 13) {
    return JS_ThrowTypeError(ctx, "jwkImport requires 13 arguments");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "jwkImport",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
      "Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
      "Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Z)"
      "Ljava/lang/String;");
  jstring fields[12];
  for (int i = 0; i < 12; i++) {
    fields[i] = jstring_from_js(env, ctx, argv[i]);
  }
  jboolean is_private = JS_ToBool(ctx, argv[12]) != 0;
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, fields[0], fields[1], fields[2], fields[3], fields[4],
      fields[5], fields[6], fields[7], fields[8], fields[9], fields[10], fields[11],
      is_private);
  for (int i = 0; i < 12; i++) {
    (*env)->DeleteLocalRef(env, fields[i]);
  }
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  const char *text = (*env)->GetStringUTFChars(env, result, NULL);
  JSValue output = JS_NewString(ctx, text != NULL ? text : "");
  if (text != NULL) {
    (*env)->ReleaseStringUTFChars(env, result, text);
  }
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_x509_info(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "x509Info", "(Ljava/lang/String;)[Ljava/lang/String;");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(env, bridge, method, pem);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  const char *fields[12] = {"subject", "issuer", "validFrom", "validTo",
                            "serialNumber", "fingerprint", "fingerprint256",
                            "rawBase64", "publicKeyPem", "ca", "digitalSignature",
                            "subjectAltName"};
  JSValue object = JS_NewObject(ctx);
  for (int i = 0; i < 12; i++) {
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


static JSValue native_dh_generate(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "dhGenerate requires a size");
  }
  int32_t bits = 0;
  JS_ToInt32(ctx, &bits, argv[0]);
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(env, bridge, "dhGenerate", "(I)[Ljava/lang/String;");
  if (method == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    return js_error(ctx, "ERR_CRYPTO", "DH generation is unavailable");
  }
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, (jint)bits);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue object = JS_NewObject(ctx);
  const char *fields[4] = {"p", "g", "privateRaw", "publicRaw"};
  for (int i = 0; i < 4; i++) {
    jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
    const char *text = value != NULL ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    JS_SetPropertyStr(ctx, object, fields[i], JS_NewString(ctx, text != NULL ? text : ""));
    if (text != NULL) (*env)->ReleaseStringUTFChars(env, value, text);
    if (value != NULL) (*env)->DeleteLocalRef(env, value);
  }
  (*env)->DeleteLocalRef(env, result);
  return object;
}

static JSValue native_dh_compute(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx, "dhCompute requires (private, prime, generator, peer)");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "dhCompute", "([B[B[B[B)[B");
  if (method == NULL) {
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, bridge);
    return js_error(ctx, "ERR_CRYPTO", "DH compute is unavailable");
  }
  jbyteArray arrays[4];
  for (int i = 0; i < 4; i++) {
    size_t length = 0;
    JSValue view = JS_GetTypedArrayBuffer(ctx, argv[i], NULL, &length, NULL);
    if (JS_IsException(view)) {
      for (int j = 0; j < i; j++) (*env)->DeleteLocalRef(env, arrays[j]);
      JS_FreeValue(ctx, view);
      (*env)->DeleteLocalRef(env, bridge);
      return JS_ThrowTypeError(ctx, "DH arguments must be Buffers");
    }
    uint8_t *bytes = JS_GetArrayBuffer(ctx, &length, view);
    JS_FreeValue(ctx, view);
    arrays[i] = (*env)->NewByteArray(env, (jsize)length);
    (*env)->SetByteArrayRegion(env, arrays[i], 0, (jsize)length,
                               (const jbyte *)bytes);
  }
  jbyteArray secret = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, arrays[0], arrays[1], arrays[2], arrays[3]);
  for (int i = 0; i < 4; i++) (*env)->DeleteLocalRef(env, arrays[i]);
  (*env)->DeleteLocalRef(env, bridge);
  if (secret == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  jsize length = (*env)->GetArrayLength(env, secret);
  uint8_t *buffer = js_malloc(ctx, (size_t)(length > 0 ? length : 1));
  JSValue result = JS_EXCEPTION;
  if (buffer != NULL) {
    (*env)->GetByteArrayRegion(env, secret, 0, length, (jbyte *)buffer);
    result = JS_NewArrayBufferCopy(ctx, buffer, (size_t)length);
    js_free(ctx, buffer);
  }
  (*env)->DeleteLocalRef(env, secret);
  return result;
}

static JSValue native_ecdh_generate(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *curve = argc >= 1 ? JS_ToCString(ctx, argv[0]) : NULL;
  if (curve == NULL) {
    curve = "P-256";
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    if (argc >= 1) JS_FreeCString(ctx, curve);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "ecdhGenerate", "(Ljava/lang/String;)[Ljava/lang/String;");
  jstring jcurve = (*env)->NewStringUTF(env, curve);
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jcurve);
  (*env)->DeleteLocalRef(env, jcurve);
  if (argc >= 1) JS_FreeCString(ctx, curve);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  const char *fields[3] = {"privateKey", "publicKey", "privateRaw"};
  JSValue object = JS_NewObject(ctx);
  for (int i = 0; i < 3; i++) {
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


static JSValue native_ecdh_from_private(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "ecdhFromPrivate requires (curve, privateData)");
  }
  const char *curve = JS_ToCString(ctx, argv[0]);
  if (curve == NULL) {
    curve = "P-256";
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    JS_FreeCString(ctx, curve);
    return JS_EXCEPTION;
  }
  size_t length = 0;
  uint8_t *bytes = NULL;
  JSValue view = JS_GetTypedArrayBuffer(ctx, argv[1], NULL, &length, NULL);
  if (!JS_IsException(view)) {
    bytes = JS_GetArrayBuffer(ctx, &length, view);
    JS_FreeValue(ctx, view);
  }
  if (bytes == NULL) {
    JS_FreeCString(ctx, curve);
    return JS_ThrowTypeError(ctx, "private key must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, curve);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "ecdhFromPrivate", "(Ljava/lang/String;[B)[Ljava/lang/String;");
  jstring jcurve = (*env)->NewStringUTF(env, curve);
  jbyteArray jdata = (*env)->NewByteArray(env, (jsize)length);
  (*env)->SetByteArrayRegion(env, jdata, 0, (jsize)length, (const jbyte *)bytes);
  jobjectArray result = (jobjectArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jcurve, jdata);
  (*env)->DeleteLocalRef(env, jcurve);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, bridge);
  JS_FreeCString(ctx, curve);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue object = JS_NewObject(ctx);
  const char *fields[3] = {"privateKey", "publicKey", "privateRaw"};
  for (int i = 0; i < 3; i++) {
    jstring value = (jstring)(*env)->GetObjectArrayElement(env, result, i);
    const char *text = value != NULL
      ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    JS_SetPropertyStr(ctx, object, fields[i],
                      JS_NewString(ctx, text != NULL ? text : ""));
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

static JSValue native_ecdh_compute(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "ecdhCompute", "(Ljava/lang/String;Ljava/lang/String;)[B");
  jstring private_key = jstring_from_js(env, ctx, argv[0]);
  jstring peer = jstring_from_js(env, ctx, argv[1]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, private_key, peer);
  (*env)->DeleteLocalRef(env, private_key);
  (*env)->DeleteLocalRef(env, peer);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_generate_prime(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  int32_t bits = 512;
  if (argc >= 1) {
    JS_ToInt32(ctx, &bits, argv[0]);
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(env, bridge, "generatePrime", "(I)[B");
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(env, bridge, method,
                                                                 (jint)bits);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_check_prime(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "candidate must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(env, bridge, "checkPrime", "([B)Z");
  jbyteArray candidate = jbyte_array(env, data, length);
  jboolean prime = (*env)->CallStaticBooleanMethod(env, bridge, method, candidate);
  (*env)->DeleteLocalRef(env, candidate);
  (*env)->DeleteLocalRef(env, bridge);
  return JS_NewBool(ctx, prime != 0);
}

static JSValue native_cipher_init(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx,
                             "cipherInit requires (key, iv, encrypt, transformation)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *key = NULL;
  const uint8_t *iv = NULL;
  size_t key_len = 0;
  size_t iv_len = 0;
  if (value_bytes(ctx, argv[0], &key, &key_len) != 0 ||
      value_bytes(ctx, argv[1], &iv, &iv_len) != 0) {
    return JS_ThrowTypeError(ctx, "key and iv must be Buffers");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "cipherInit",
      "([B[BZLjava/lang/String;)Ljavax/crypto/Cipher;");
  jbyteArray jkey = jbyte_array(env, key, key_len);
  jbyteArray jiv = jbyte_array(env, iv, iv_len);
  jboolean encrypt = JS_ToBool(ctx, argv[2]) != 0;
  jstring transformation = jstring_from_js(env, ctx, argv[3]);
  jobject cipher = (*env)->CallStaticObjectMethod(env, bridge, method, jkey, jiv,
                                                  encrypt, transformation);
  (*env)->DeleteLocalRef(env, jkey);
  (*env)->DeleteLocalRef(env, jiv);
  (*env)->DeleteLocalRef(env, transformation);
  (*env)->DeleteLocalRef(env, bridge);
  if (cipher == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  jobject global = (*env)->NewGlobalRef(env, cipher);
  (*env)->DeleteLocalRef(env, cipher);
  if (cipher_count == cipher_cap) {
    size_t cap = cipher_cap != 0 ? cipher_cap * 2 : 8;
    crypto_cipher_t *grown = realloc(ciphers, cap * sizeof(*grown));
    if (grown == NULL) {
      (*env)->DeleteGlobalRef(env, global);
      return JS_ThrowOutOfMemory(ctx);
    }
    ciphers = grown;
    cipher_cap = cap;
  }
  uint64_t id = ++next_cipher_id;
  ciphers[cipher_count].id = id;
  ciphers[cipher_count].cipher = global;
  cipher_count++;
  return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue native_oaep_encrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  const uint8_t *label = NULL;
  size_t label_length = 0;
  if (value_bytes(ctx, argv[1], &data, &length) != 0 ||
      value_bytes(ctx, argv[3], &label, &label_length) != 0) {
    return JS_ThrowTypeError(ctx, "data and label must be Buffers");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "oaepEncrypt",
      "(Ljava/lang/String;[BLjava/lang/String;[B)[B");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring hash = jstring_from_js(env, ctx, argv[2]);
  jbyteArray jlabel = jbyte_array(env, label, label_length);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, pem, jdata, hash, jlabel);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, hash);
  (*env)->DeleteLocalRef(env, jlabel);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_oaep_decrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  const uint8_t *label = NULL;
  size_t label_length = 0;
  if (value_bytes(ctx, argv[1], &data, &length) != 0 ||
      value_bytes(ctx, argv[3], &label, &label_length) != 0) {
    return JS_ThrowTypeError(ctx, "data and label must be Buffers");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "oaepDecrypt",
      "(Ljava/lang/String;[BLjava/lang/String;[B)[B");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring hash = jstring_from_js(env, ctx, argv[2]);
  jbyteArray jlabel = jbyte_array(env, label, label_length);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, pem, jdata, hash, jlabel);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, hash);
  (*env)->DeleteLocalRef(env, jlabel);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_sign_pss(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[1], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  int32_t salt_length = 32;
  if (argc >= 4) {
    JS_ToInt32(ctx, &salt_length, argv[3]);
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "signPss",
      "(Ljava/lang/String;[BLjava/lang/String;I)[B");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring hash = jstring_from_js(env, ctx, argv[2]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, pem, jdata, hash, (jint)salt_length);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, hash);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_verify_pss(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  const uint8_t *signature = NULL;
  size_t signature_length = 0;
  if (value_bytes(ctx, argv[1], &data, &length) != 0 ||
      value_bytes(ctx, argv[2], &signature, &signature_length) != 0) {
    return JS_ThrowTypeError(ctx, "data and signature must be Buffers");
  }
  int32_t salt_length = 32;
  if (argc >= 5) {
    JS_ToInt32(ctx, &salt_length, argv[4]);
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "verifyPss",
      "(Ljava/lang/String;[B[BLjava/lang/String;I)Z");
  jstring pem = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, length);
  jbyteArray jsignature = jbyte_array(env, signature, signature_length);
  jstring hash = jstring_from_js(env, ctx, argv[3]);
  jboolean valid = (*env)->CallStaticBooleanMethod(
      env, bridge, method, pem, jdata, jsignature, hash, (jint)salt_length);
  (*env)->DeleteLocalRef(env, pem);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, jsignature);
  (*env)->DeleteLocalRef(env, hash);
  (*env)->DeleteLocalRef(env, bridge);
  return JS_NewBool(ctx, valid != 0);
}

static JSValue rsa_pkcs1_call(JSContext *ctx, JSValueConst *argv,
                              const char *method, const char *signature,
                              bool encrypt) {
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID fn = (*env)->GetStaticMethodID(env, bridge, method, signature);
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring key = jstring_from_js(env, ctx, argv[1]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, fn, encrypt ? jdata : jdata, key);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, key);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_rsa_pkcs1_encrypt(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  return rsa_pkcs1_call(ctx, argv, "rsaPkcs1Encrypt",
                        "([BLjava/lang/String;)[B", true);
}

static JSValue native_rsa_pkcs1_decrypt(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  return rsa_pkcs1_call(ctx, argv, "rsaPkcs1Decrypt",
                        "([BLjava/lang/String;)[B", false);
}

static JSValue native_rsa_encrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "rsaEncrypt requires (data, key)");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "rsaEncrypt", "([BLjava/lang/String;)[B");
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring key = jstring_from_js(env, ctx, argv[1]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jdata, key);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, key);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_rsa_decrypt(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "rsaDecrypt requires (data, key)");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "data must be a Buffer");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "rsaDecrypt", "([BLjava/lang/String;)[B");
  jbyteArray jdata = jbyte_array(env, data, length);
  jstring key = jstring_from_js(env, ctx, argv[1]);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jdata, key);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, key);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  JSValue output = byte_array_to_buffer(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_verify(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx, "verify requires (algorithm, data, key, signature)");
  }
  JNIEnv *env = crypto_env_or_error(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const uint8_t *data = NULL;
  size_t data_len = 0;
  const uint8_t *signature = NULL;
  size_t signature_len = 0;
  if (value_bytes(ctx, argv[1], &data, &data_len) != 0 ||
      value_bytes(ctx, argv[3], (const uint8_t **)&signature, &signature_len) != 0) {
    return JS_ThrowTypeError(ctx, "data and signature must be Buffers");
  }
  jclass bridge = crypto_bridge(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "CryptoBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "verify",
      "(Ljava/lang/String;[BLjava/lang/String;[B)Z");
  jstring algorithm = jstring_from_js(env, ctx, argv[0]);
  jbyteArray jdata = jbyte_array(env, data, data_len);
  jstring key = jstring_from_js(env, ctx, argv[2]);
  jbyteArray jsignature = jbyte_array(env, signature, signature_len);
  jboolean result = (*env)->CallStaticBooleanMethod(
      env, bridge, method, algorithm, jdata, key, jsignature);
  (*env)->DeleteLocalRef(env, algorithm);
  (*env)->DeleteLocalRef(env, jdata);
  (*env)->DeleteLocalRef(env, key);
  (*env)->DeleteLocalRef(env, jsignature);
  (*env)->DeleteLocalRef(env, bridge);
  if ((*env)->ExceptionCheck(env)) {
    return java_error(ctx, env, "ERR_CRYPTO");
  }
  return JS_NewBool(ctx, result);
}

static void crypto_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  (void)context;
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    return;
  }
  for (size_t i = cipher_count; i > 0; i--) {
    (*env)->DeleteGlobalRef(env, ciphers[i - 1].cipher);
  }
  cipher_count = 0;
}

int jsrt_crypto_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, crypto_cleanup, context);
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
  DEFINE("cbcInit", native_cbc_init, 3);
  DEFINE("cipherInit", native_cipher_init, 4);
  DEFINE("cbcUpdate", native_cbc_update, 2);
  DEFINE("cbcFinal", native_cbc_final, 2);
  DEFINE("gcmEncrypt", native_gcm_encrypt, 4);
  DEFINE("gcmDecrypt", native_gcm_decrypt, 5);
  DEFINE("generateKeyPair", native_generate_key_pair, 1);
  DEFINE("generateEcKeyPair", native_generate_ec_key_pair, 1);
  DEFINE("sign", native_sign, 3);
  DEFINE("verify", native_verify, 4);
  DEFINE("jwkExport", native_jwk_export, 2);
  DEFINE("jwkImport", native_jwk_import, 13);
  DEFINE("generatePrime", native_generate_prime, 1);
  DEFINE("x509Info", native_x509_info, 1);
  DEFINE("oaepEncrypt", native_oaep_encrypt, 4);
  DEFINE("oaepDecrypt", native_oaep_decrypt, 4);
  DEFINE("signPss", native_sign_pss, 4);
  DEFINE("verifyPss", native_verify_pss, 5);
  DEFINE("ecdhGenerate", native_ecdh_generate, 1);
  DEFINE("dhGenerate", native_dh_generate, 1);
  DEFINE("dhCompute", native_dh_compute, 4);
  DEFINE("ecdhFromPrivate", native_ecdh_from_private, 2);
  DEFINE("ecdhCompute", native_ecdh_compute, 2);
  DEFINE("checkPrime", native_check_prime, 1);
  DEFINE("rsaEncrypt", native_rsa_encrypt, 2);
  DEFINE("rsaPkcs1Encrypt", native_rsa_pkcs1_encrypt, 2);
  DEFINE("rsaPkcs1Decrypt", native_rsa_pkcs1_decrypt, 2);
  DEFINE("rsaDecrypt", native_rsa_decrypt, 2);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_crypto", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:crypto", jsrt_crypto_qbc,
                                      jsrt_crypto_qbc_size);
}
