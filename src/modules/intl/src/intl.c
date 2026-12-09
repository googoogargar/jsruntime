/*
 * node:intl C side.
 *
 * Intl formatting, collation, text decoding/encoding and transcoding are
 * delegated to Java/ART (java.text, java.nio.charset, CLDR data) through JNI.
 * No ICU data is linked into the runtime.
 */
#define _GNU_SOURCE
#include "intl/module.h"

#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/jni_env.h"
#include "quickjs.h"

extern const uint8_t jsrt_intl_qbc[];
extern const uint32_t jsrt_intl_qbc_size;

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
  return js_error(ctx, code, "The platform internationalisation service failed");
}

static JNIEnv *require_env(JSContext *ctx) {
  JNIEnv *env = jsrt_jni_env_get();
  if (env == NULL) {
    js_error(ctx, "ERR_JNI_UNAVAILABLE",
             "internationalisation requires the Java runtime (JNI)");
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

static jclass bridge_class(JNIEnv *env) {
  return (*env)->FindClass(env, "dev/jsruntime/IntlBridge");
}

/* Convert a JS string to a Java string (UTF-8 -> UTF-16, no modified UTF-8). */
static jstring new_jstring(JSContext *ctx, JNIEnv *env, JSValueConst value) {
  size_t length = 0;
  const char *text = JS_ToCStringLen2(ctx, &length, value, 0);
  if (text == NULL) {
    return NULL;
  }
  jchar *units = malloc((length + 1) * sizeof(jchar));
  if (units == NULL) {
    JS_FreeCString(ctx, text);
    return NULL;
  }
  size_t count = 0;
  size_t i = 0;
  while (i < length) {
    uint32_t code = (uint8_t)text[i++];
    if (code < 0x80) {
      /* one byte */
    } else if ((code & 0xe0) == 0xc0 && i < length) {
      code = ((code & 0x1f) << 6) | ((uint8_t)text[i++] & 0x3f);
    } else if ((code & 0xf0) == 0xe0 && i + 1 < length) {
      code = ((code & 0x0f) << 12) | (((uint8_t)text[i] & 0x3f) << 6) |
             ((uint8_t)text[i + 1] & 0x3f);
      i += 2;
    } else if ((code & 0xf8) == 0xf0 && i + 2 < length) {
      code = ((code & 0x07) << 18) | (((uint8_t)text[i] & 0x3f) << 12) |
             (((uint8_t)text[i + 1] & 0x3f) << 6) |
             ((uint8_t)text[i + 2] & 0x3f);
      i += 3;
    } else {
      code = 0xfffd;
    }
    if (code > 0xffff) {
      code -= 0x10000;
      units[count++] = (jchar)(0xd800 + (code >> 10));
      units[count++] = (jchar)(0xdc00 + (code & 0x3ff));
    } else {
      units[count++] = (jchar)code;
    }
  }
  JS_FreeCString(ctx, text);
  jstring result = (*env)->NewString(env, units, (jsize)count);
  free(units);
  return result;
}

/* Convert a Java string to a JS string (UTF-16 -> UTF-8). */
static JSValue jsstring_to_js(JSContext *ctx, JNIEnv *env, jstring value) {
  const jsize units_count = (*env)->GetStringLength(env, value);
  const jchar *units = (*env)->GetStringChars(env, value, NULL);
  if (units == NULL) {
    return JS_ThrowInternalError(ctx, "cannot read Java string");
  }
  char *buffer = malloc((size_t)units_count * 4 + 1);
  if (buffer == NULL) {
    (*env)->ReleaseStringChars(env, value, units);
    return JS_ThrowOutOfMemory(ctx);
  }
  size_t length = 0;
  for (jsize i = 0; i < units_count; i++) {
    uint32_t code = units[i];
    if (code >= 0xd800 && code <= 0xdbff && i + 1 < units_count &&
        units[i + 1] >= 0xdc00 && units[i + 1] <= 0xdfff) {
      code = 0x10000 + ((code - 0xd800) << 10) + (units[++i] - 0xdc00);
    }
    if (code < 0x80) {
      buffer[length++] = (char)code;
    } else if (code < 0x800) {
      buffer[length++] = (char)(0xc0 | (code >> 6));
      buffer[length++] = (char)(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
      buffer[length++] = (char)(0xe0 | (code >> 12));
      buffer[length++] = (char)(0x80 | ((code >> 6) & 0x3f));
      buffer[length++] = (char)(0x80 | (code & 0x3f));
    } else {
      buffer[length++] = (char)(0xf0 | (code >> 18));
      buffer[length++] = (char)(0x80 | ((code >> 12) & 0x3f));
      buffer[length++] = (char)(0x80 | ((code >> 6) & 0x3f));
      buffer[length++] = (char)(0x80 | (code & 0x3f));
    }
  }
  (*env)->ReleaseStringChars(env, value, units);
  JSValue result = JS_NewStringLen(ctx, buffer, length);
  free(buffer);
  return result;
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

static JSValue native_format_number(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 7) {
    return JS_ThrowTypeError(
        ctx, "formatNumber requires (value, locale, style, min, max, grouping, currency)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  double value = 0;
  JS_ToFloat64(ctx, &value, argv[0]);
  const char *locale = JS_ToCString(ctx, argv[1]);
  const char *style = JS_ToCString(ctx, argv[2]);
  int32_t min_fraction = -1;
  int32_t max_fraction = -1;
  JS_ToInt32(ctx, &min_fraction, argv[3]);
  JS_ToInt32(ctx, &max_fraction, argv[4]);
  bool grouping = JS_ToBool(ctx, argv[5]) != 0;
  const char *currency = JS_ToCString(ctx, argv[6]);
  if (locale == NULL || style == NULL || currency == NULL) {
    if (locale != NULL) JS_FreeCString(ctx, locale);
    if (style != NULL) JS_FreeCString(ctx, style);
    if (currency != NULL) JS_FreeCString(ctx, currency);
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, locale);
    JS_FreeCString(ctx, style);
    JS_FreeCString(ctx, currency);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "formatNumber",
      "(DLjava/lang/String;Ljava/lang/String;IIZLjava/lang/String;)Ljava/lang/String;");
  jstring jlocale = (*env)->NewStringUTF(env, locale);
  jstring jstyle = (*env)->NewStringUTF(env, style);
  jstring jcurrency = (*env)->NewStringUTF(env, currency);
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, (jdouble)value, jlocale, jstyle, (jint)min_fraction,
      (jint)max_fraction, (jboolean)grouping, jcurrency);
  JS_FreeCString(ctx, locale);
  JS_FreeCString(ctx, style);
  JS_FreeCString(ctx, currency);
  if (result == NULL) {
    (*env)->DeleteLocalRef(env, jlocale);
    (*env)->DeleteLocalRef(env, jstyle);
    (*env)->DeleteLocalRef(env, jcurrency);
    (*env)->DeleteLocalRef(env, bridge);
    return java_error(ctx, env, "ERR_INTL");
  }
  JSValue output = jsstring_to_js(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  (*env)->DeleteLocalRef(env, jlocale);
  (*env)->DeleteLocalRef(env, jstyle);
  (*env)->DeleteLocalRef(env, jcurrency);
  (*env)->DeleteLocalRef(env, bridge);
  return output;
}

static JSValue native_format_date(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 6) {
    return JS_ThrowTypeError(
        ctx, "formatDate requires (ms, locale, timeZone, dateStyle, timeStyle, fields)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  double milliseconds = 0;
  JS_ToFloat64(ctx, &milliseconds, argv[0]);
  const char *locale = JS_ToCString(ctx, argv[1]);
  const char *time_zone = JS_ToCString(ctx, argv[2]);
  const char *date_style = JS_ToCString(ctx, argv[3]);
  const char *time_style = JS_ToCString(ctx, argv[4]);
  const char *fields = JS_ToCString(ctx, argv[5]);
  if (locale == NULL || time_zone == NULL || date_style == NULL ||
      time_style == NULL || fields == NULL) {
    if (locale != NULL) JS_FreeCString(ctx, locale);
    if (time_zone != NULL) JS_FreeCString(ctx, time_zone);
    if (date_style != NULL) JS_FreeCString(ctx, date_style);
    if (time_style != NULL) JS_FreeCString(ctx, time_style);
    if (fields != NULL) JS_FreeCString(ctx, fields);
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, locale);
    JS_FreeCString(ctx, time_zone);
    JS_FreeCString(ctx, date_style);
    JS_FreeCString(ctx, time_style);
    JS_FreeCString(ctx, fields);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "formatDate",
      "(DLjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
  jstring jlocale = (*env)->NewStringUTF(env, locale);
  jstring jzone = (*env)->NewStringUTF(env, time_zone);
  jstring jdate_style = (*env)->NewStringUTF(env, date_style);
  jstring jtime_style = (*env)->NewStringUTF(env, time_style);
  jstring jfields = (*env)->NewStringUTF(env, fields);
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, (jdouble)milliseconds, jlocale, jzone, jdate_style,
      jtime_style, jfields);
  JS_FreeCString(ctx, locale);
  JS_FreeCString(ctx, time_zone);
  JS_FreeCString(ctx, date_style);
  JS_FreeCString(ctx, time_style);
  JS_FreeCString(ctx, fields);
  JSValue output = JS_UNDEFINED;
  if (result == NULL) {
    output = java_error(ctx, env, "ERR_INTL");
  } else {
    output = jsstring_to_js(ctx, env, result);
    (*env)->DeleteLocalRef(env, result);
  }
  (*env)->DeleteLocalRef(env, jlocale);
  (*env)->DeleteLocalRef(env, jzone);
  (*env)->DeleteLocalRef(env, jdate_style);
  (*env)->DeleteLocalRef(env, jtime_style);
  (*env)->DeleteLocalRef(env, jfields);
  (*env)->DeleteLocalRef(env, bridge);
  return output;
}

static JSValue native_format_parts(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 6) {
    return JS_ThrowTypeError(
        ctx, "formatParts requires (ms, locale, timeZone, dateStyle, timeStyle, fields)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  double milliseconds = 0;
  JS_ToFloat64(ctx, &milliseconds, argv[0]);
  const char *locale = JS_ToCString(ctx, argv[1]);
  const char *time_zone = JS_ToCString(ctx, argv[2]);
  const char *fields = JS_ToCString(ctx, argv[5]);
  if (locale == NULL || time_zone == NULL || fields == NULL) {
    if (locale != NULL) JS_FreeCString(ctx, locale);
    if (time_zone != NULL) JS_FreeCString(ctx, time_zone);
    if (fields != NULL) JS_FreeCString(ctx, fields);
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, locale);
    JS_FreeCString(ctx, time_zone);
    JS_FreeCString(ctx, fields);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "formatParts",
      "(DLjava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
  jstring jlocale = (*env)->NewStringUTF(env, locale);
  jstring jzone = (*env)->NewStringUTF(env, time_zone);
  jstring jfields = (*env)->NewStringUTF(env, fields);
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, (jdouble)milliseconds, jlocale, jzone, jfields);
  JS_FreeCString(ctx, locale);
  JS_FreeCString(ctx, time_zone);
  JS_FreeCString(ctx, fields);
  JSValue output;
  if (result == NULL) {
    output = java_error(ctx, env, "ERR_INTL");
  } else {
    output = jsstring_to_js(ctx, env, result);
    (*env)->DeleteLocalRef(env, result);
  }
  (*env)->DeleteLocalRef(env, jlocale);
  (*env)->DeleteLocalRef(env, jzone);
  (*env)->DeleteLocalRef(env, jfields);
  (*env)->DeleteLocalRef(env, bridge);
  return output;
}

static JSValue native_compare(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx, "compare requires (left, right, locale, sensitivity)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "compare",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Z)I");
  jstring jleft = new_jstring(ctx, env, argv[0]);
  jstring jright = new_jstring(ctx, env, argv[1]);
  const char *locale = JS_ToCString(ctx, argv[2]);
  if (jleft == NULL || jright == NULL || locale == NULL) {
    if (jleft != NULL) (*env)->DeleteLocalRef(env, jleft);
    if (jright != NULL) (*env)->DeleteLocalRef(env, jright);
    if (locale != NULL) JS_FreeCString(ctx, locale);
    (*env)->DeleteLocalRef(env, bridge);
    return JS_EXCEPTION;
  }
  jstring jlocale = (*env)->NewStringUTF(env, locale);
  JS_FreeCString(ctx, locale);
  jint result = (*env)->CallStaticIntMethod(env, bridge, method, jleft, jright,
                                            jlocale, (jboolean)(JS_ToBool(ctx, argv[3]) != 0));
  (*env)->DeleteLocalRef(env, jleft);
  (*env)->DeleteLocalRef(env, jright);
  (*env)->DeleteLocalRef(env, jlocale);
  (*env)->DeleteLocalRef(env, bridge);
  if ((*env)->ExceptionCheck(env)) {
    return java_error(ctx, env, "ERR_INTL");
  }
  return JS_NewInt32(ctx, result);
}

static JSValue native_decode(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) {
    return JS_ThrowTypeError(ctx, "decode requires (bytes, charset, fatal, ignoreBOM)");
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "decode requires a Buffer or typed array");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *charset = JS_ToCString(ctx, argv[1]);
  if (charset == NULL) {
    return JS_EXCEPTION;
  }
  bool fatal = JS_ToBool(ctx, argv[2]) != 0;
  bool ignore_bom = JS_ToBool(ctx, argv[3]) != 0;
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, charset);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "decode", "([BLjava/lang/String;ZZ)Ljava/lang/String;");
  jbyteArray input = (*env)->NewByteArray(env, (jsize)length);
  (*env)->SetByteArrayRegion(env, input, 0, (jsize)length, (const jbyte *)data);
  jstring jcharset = (*env)->NewStringUTF(env, charset);
  JS_FreeCString(ctx, charset);
  jstring result = (jstring)(*env)->CallStaticObjectMethod(
      env, bridge, method, input, jcharset, (jboolean)fatal, (jboolean)ignore_bom);
  (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, jcharset);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_ENCODING");
  }
  JSValue output = jsstring_to_js(ctx, env, result);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_encode(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "encode requires (text, charset)");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *charset = JS_ToCString(ctx, argv[1]);
  if (charset == NULL) {
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, charset);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "encode", "(Ljava/lang/String;Ljava/lang/String;)[B");
  jstring jtext = new_jstring(ctx, env, argv[0]);
  jstring jcharset = (*env)->NewStringUTF(env, charset);
  JS_FreeCString(ctx, charset);
  if (jtext == NULL) {
    if (jcharset != NULL) (*env)->DeleteLocalRef(env, jcharset);
    (*env)->DeleteLocalRef(env, bridge);
    return JS_EXCEPTION;
  }
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, jtext, jcharset);
  (*env)->DeleteLocalRef(env, jtext);
  (*env)->DeleteLocalRef(env, jcharset);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_ENCODING");
  }
  jsize output_length = (*env)->GetArrayLength(env, result);
  uint8_t *bytes = malloc((size_t)(output_length > 0 ? output_length : 1));
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, result);
    return JS_ThrowOutOfMemory(ctx);
  }
  (*env)->GetByteArrayRegion(env, result, 0, output_length, (jbyte *)bytes);
  JSValue output = JS_NewArrayBufferCopy(ctx, bytes, (size_t)output_length);
  free(bytes);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

static JSValue native_transcode(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "transcode requires (bytes, from, to)");
  }
  const uint8_t *data = NULL;
  size_t length = 0;
  if (value_bytes(ctx, argv[0], &data, &length) != 0) {
    return JS_ThrowTypeError(ctx, "transcode requires a Buffer or typed array");
  }
  JNIEnv *env = require_env(ctx);
  if (env == NULL) {
    return JS_EXCEPTION;
  }
  const char *from = JS_ToCString(ctx, argv[1]);
  const char *to = JS_ToCString(ctx, argv[2]);
  if (from == NULL || to == NULL) {
    if (from != NULL) JS_FreeCString(ctx, from);
    if (to != NULL) JS_FreeCString(ctx, to);
    return JS_EXCEPTION;
  }
  jclass bridge = bridge_class(env);
  if (bridge == NULL) {
    (*env)->ExceptionClear(env);
    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    return js_error(ctx, "ERR_JNI_UNAVAILABLE", "IntlBridge is not on the classpath");
  }
  jmethodID method = (*env)->GetStaticMethodID(
      env, bridge, "transcode",
      "([BLjava/lang/String;Ljava/lang/String;)[B");
  jbyteArray input = (*env)->NewByteArray(env, (jsize)length);
  (*env)->SetByteArrayRegion(env, input, 0, (jsize)length, (const jbyte *)data);
  jstring jfrom = (*env)->NewStringUTF(env, from);
  jstring jto = (*env)->NewStringUTF(env, to);
  JS_FreeCString(ctx, from);
  JS_FreeCString(ctx, to);
  jbyteArray result = (jbyteArray)(*env)->CallStaticObjectMethod(
      env, bridge, method, input, jfrom, jto);
  (*env)->DeleteLocalRef(env, input);
  (*env)->DeleteLocalRef(env, jfrom);
  (*env)->DeleteLocalRef(env, jto);
  (*env)->DeleteLocalRef(env, bridge);
  if (result == NULL) {
    return java_error(ctx, env, "ERR_ENCODING");
  }
  jsize output_length = (*env)->GetArrayLength(env, result);
  uint8_t *bytes = malloc((size_t)(output_length > 0 ? output_length : 1));
  if (bytes == NULL) {
    (*env)->DeleteLocalRef(env, result);
    return JS_ThrowOutOfMemory(ctx);
  }
  (*env)->GetByteArrayRegion(env, result, 0, output_length, (jbyte *)bytes);
  JSValue output = JS_NewArrayBufferCopy(ctx, bytes, (size_t)output_length);
  free(bytes);
  (*env)->DeleteLocalRef(env, result);
  return output;
}

int jsrt_intl_install(jsrt_context_t *context) {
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
  DEFINE("formatNumber", native_format_number, 7);
  DEFINE("formatDate", native_format_date, 6);
  DEFINE("formatParts", native_format_parts, 6);
  DEFINE("compare", native_compare, 4);
  DEFINE("decode", native_decode, 4);
  DEFINE("encode", native_encode, 2);
  DEFINE("transcode", native_transcode, 3);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_intl", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:intl", jsrt_intl_qbc,
                                      jsrt_intl_qbc_size);
}
