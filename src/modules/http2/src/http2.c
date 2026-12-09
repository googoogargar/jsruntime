/*
 * node:http2 C side (h2c server sessions on nghttp2).
 *
 * Each TCP connection owns an nghttp2 server session. JavaScript feeds bytes
 * from net sockets into the session; the session returns outbound frames plus
 * semantic events (headers, data, endStream, close) that the JS layer turns
 * into Http2Stream/IncomingMessage/ServerResponse objects.
 */
#define _GNU_SOURCE
#include "http2/module.h"

#include <nghttp2/nghttp2.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_http2_qbc[];
extern const uint32_t jsrt_http2_qbc_size;

typedef enum { kEventHeaders, kEventData, kEventEndStream, kEventClose } h2_event_type_t;

typedef struct {
  h2_event_type_t type;
  int32_t stream_id;
  int end_stream;
  int error_code;
  char **names;
  char **values;
  size_t header_count;
  unsigned char *data;
  size_t data_len;
} h2_event_t;

typedef struct {
  unsigned char *data;
  size_t length;
  size_t offset;
} h2_body_t;

typedef struct {
  uint64_t id;
  nghttp2_session *session;
  jsrt_context_t *context;
  h2_event_t *events;
  size_t event_count;
  size_t event_cap;
  char **current_names;
  char **current_values;
  size_t current_count;
  size_t current_cap;
  unsigned char *output;
  size_t output_len;
  size_t output_cap;
  h2_body_t **bodies;
  size_t body_count;
  size_t body_cap;
} h2_session_t;

static h2_session_t **sessions;
static size_t session_count;
static size_t session_cap;
static uint64_t next_session_id;

static h2_session_t *find_session(uint64_t id) {
  for (size_t i = 0; i < session_count; i++) {
    if (sessions[i]->id == id) {
      return sessions[i];
    }
  }
  return NULL;
}

static void remove_session(h2_session_t *session) {
  for (size_t i = 0; i < session_count; i++) {
    if (sessions[i] == session) {
      sessions[i] = sessions[--session_count];
      return;
    }
  }
}

static void append_output(h2_session_t *session, const uint8_t *data, size_t length) {
  if (session->output_len + length > session->output_cap) {
    size_t cap = session->output_cap != 0 ? session->output_cap * 2 : 4096;
    while (cap < session->output_len + length) {
      cap *= 2;
    }
    unsigned char *grown = realloc(session->output, cap);
    if (grown == NULL) {
      return;
    }
    session->output = grown;
    session->output_cap = cap;
  }
  memcpy(session->output + session->output_len, data, length);
  session->output_len += length;
}

static h2_event_t *new_event(h2_session_t *session) {
  if (session->event_count == session->event_cap) {
    size_t cap = session->event_cap != 0 ? session->event_cap * 2 : 8;
    h2_event_t *grown = realloc(session->events, cap * sizeof(*grown));
    if (grown == NULL) {
      return NULL;
    }
    session->events = grown;
    session->event_cap = cap;
  }
  h2_event_t *event = &session->events[session->event_count++];
  memset(event, 0, sizeof(*event));
  return event;
}

static void push_header(h2_session_t *session, const uint8_t *name, size_t name_len,
                        const uint8_t *value, size_t value_len) {
  if (session->current_count == session->current_cap) {
    size_t cap = session->current_cap != 0 ? session->current_cap * 2 : 8;
    char **names = realloc(session->current_names, cap * sizeof(*names));
    char **values = realloc(session->current_values, cap * sizeof(*values));
    if (names == NULL || values == NULL) {
      return;
    }
    session->current_names = names;
    session->current_values = values;
    session->current_cap = cap;
  }
  char *n = strndup((const char *)name, name_len);
  char *v = strndup((const char *)value, value_len);
  if (n == NULL || v == NULL) {
    free(n);
    free(v);
    return;
  }
  session->current_names[session->current_count] = n;
  session->current_values[session->current_count] = v;
  session->current_count++;
}

static ssize_t send_callback(nghttp2_session *session, const uint8_t *data,
                             size_t length, int flags, void *user_data) {
  (void)session;
  (void)flags;
  h2_session_t *h2 = user_data;
  append_output(h2, data, length);
  return (ssize_t)length;
}

static int on_begin_headers(nghttp2_session *session, const nghttp2_frame *frame,
                            void *user_data) {
  (void)session;
  (void)frame;
  h2_session_t *h2 = user_data;
  for (size_t i = 0; i < h2->current_count; i++) {
    free(h2->current_names[i]);
    free(h2->current_values[i]);
  }
  h2->current_count = 0;
  return 0;
}

static int on_header(nghttp2_session *session, const nghttp2_frame *frame,
                     const uint8_t *name, size_t name_len, const uint8_t *value,
                     size_t value_len, uint8_t flags, void *user_data) {
  (void)session;
  (void)frame;
  (void)flags;
  push_header(user_data, name, name_len, value, value_len);
  return 0;
}

static int on_frame_recv(nghttp2_session *session, const nghttp2_frame *frame,
                         void *user_data) {
  (void)session;
  h2_session_t *h2 = user_data;
  if (frame->hd.type == NGHTTP2_HEADERS) {
    h2_event_t *event = new_event(h2);
    if (event == NULL) {
      return 0;
    }
    event->type = kEventHeaders;
    event->stream_id = frame->hd.stream_id;
    event->end_stream = (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0;
    event->header_count = h2->current_count;
    event->names = h2->current_names;
    event->values = h2->current_values;
    h2->current_names = NULL;
    h2->current_values = NULL;
    h2->current_count = 0;
    h2->current_cap = 0;
  } else if (frame->hd.type == NGHTTP2_DATA &&
             (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0) {
    h2_event_t *event = new_event(h2);
    if (event != NULL) {
      event->type = kEventEndStream;
      event->stream_id = frame->hd.stream_id;
    }
  }
  return 0;
}

static int on_data_chunk(nghttp2_session *session, uint8_t flags, int32_t stream_id,
                         const uint8_t *data, size_t length, void *user_data) {
  (void)session;
  (void)flags;
  h2_session_t *h2 = user_data;
  h2_event_t *event = new_event(h2);
  if (event == NULL) {
    return 0;
  }
  event->type = kEventData;
  event->stream_id = stream_id;
  event->data = malloc(length != 0 ? length : 1);
  if (event->data != NULL) {
    memcpy(event->data, data, length);
    event->data_len = length;
  }
  return 0;
}

static int on_stream_close(nghttp2_session *session, int32_t stream_id,
                           uint32_t error_code, void *user_data) {
  (void)session;
  h2_session_t *h2 = user_data;
  h2_event_t *event = new_event(h2);
  if (event != NULL) {
    event->type = kEventClose;
    event->stream_id = stream_id;
    event->error_code = (int)error_code;
  }
  return 0;
}

static ssize_t body_read_callback(nghttp2_session *session, int32_t stream_id,
                                  uint8_t *buf, size_t length, uint32_t *data_flags,
                                  nghttp2_data_source *source, void *user_data) {
  (void)session;
  (void)stream_id;
  (void)user_data;
  h2_body_t *body = source->ptr;
  size_t remaining = body->length - body->offset;
  size_t count = remaining < length ? remaining : length;
  if (count > 0) {
    memcpy(buf, body->data + body->offset, count);
    body->offset += count;
  }
  if (body->offset >= body->length) {
    *data_flags |= NGHTTP2_DATA_FLAG_EOF;
  }
  return (ssize_t)count;
}

static JSValue build_result(JSContext *ctx, h2_session_t *session) {
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "output",
                    JS_NewArrayBufferCopy(ctx, session->output, session->output_len));
  JSValue events = JS_NewArray(ctx);
  for (size_t i = 0; i < session->event_count; i++) {
    h2_event_t *event = &session->events[i];
    JSValue object = JS_NewObject(ctx);
    const char *type = event->type == kEventHeaders ? "headers"
                       : event->type == kEventData ? "data"
                       : event->type == kEventEndStream ? "endStream"
                                                       : "close";
    JS_SetPropertyStr(ctx, object, "type", JS_NewString(ctx, type));
    JS_SetPropertyStr(ctx, object, "streamId", JS_NewInt32(ctx, event->stream_id));
    if (event->type == kEventHeaders) {
      JS_SetPropertyStr(ctx, object, "endStream", JS_NewBool(ctx, event->end_stream != 0));
      JSValue headers = JS_NewArray(ctx);
      for (size_t j = 0; j < event->header_count; j++) {
        JSValue pair = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, pair, 0,
                             JS_NewString(ctx, event->names[j] != NULL ? event->names[j] : ""));
        JS_SetPropertyUint32(ctx, pair, 1,
                             JS_NewString(ctx, event->values[j] != NULL ? event->values[j] : ""));
        JS_SetPropertyUint32(ctx, headers, (uint32_t)j, pair);
      }
      JS_SetPropertyStr(ctx, object, "headers", headers);
    } else if (event->type == kEventData) {
      JS_SetPropertyStr(ctx, object, "data",
                        JS_NewArrayBufferCopy(ctx, event->data, event->data_len));
    } else if (event->type == kEventClose) {
      JS_SetPropertyStr(ctx, object, "errorCode", JS_NewInt32(ctx, event->error_code));
    }
    JS_SetPropertyUint32(ctx, events, (uint32_t)i, object);
  }
  JS_SetPropertyStr(ctx, result, "events", events);
  return result;
}

static void free_events(h2_session_t *session) {
  for (size_t i = 0; i < session->event_count; i++) {
    h2_event_t *event = &session->events[i];
    for (size_t j = 0; j < event->header_count; j++) {
      free(event->names != NULL ? event->names[j] : NULL);
      free(event->values != NULL ? event->values[j] : NULL);
    }
    free(event->names);
    free(event->values);
    free(event->data);
  }
  session->event_count = 0;
  for (size_t i = 0; i < session->current_count; i++) {
    free(session->current_names[i]);
    free(session->current_values[i]);
  }
  free(session->current_names);
  free(session->current_values);
  session->current_names = NULL;
  session->current_values = NULL;
  session->current_count = 0;
  session->current_cap = 0;
}

static void free_body_list(h2_session_t *session) {
  for (size_t i = 0; i < session->body_count; i++) {
    free(session->bodies[i]->data);
    free(session->bodies[i]);
  }
  free(session->bodies);
  session->bodies = NULL;
  session->body_count = 0;
  session->body_cap = 0;
}

static void destroy_session(h2_session_t *session) {
  if (session->session != NULL) {
    nghttp2_session_del(session->session);
  }
  free_events(session);
  free_body_list(session);
  free(session->events);
  free(session->output);
  free(session);
}

static JSValue native_session_create(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  h2_session_t *session = calloc(1, sizeof(*session));
  if (session == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  session->context = jsrt_context_owner(ctx);
  nghttp2_session_callbacks *callbacks = NULL;
  if (nghttp2_session_callbacks_new(&callbacks) != 0) {
    free(session);
    return JS_ThrowInternalError(ctx, "unable to create HTTP/2 callbacks");
  }
  nghttp2_session_callbacks_set_send_callback(callbacks, send_callback);
  nghttp2_session_callbacks_set_on_begin_headers_callback(callbacks, on_begin_headers);
  nghttp2_session_callbacks_set_on_header_callback(callbacks, on_header);
  nghttp2_session_callbacks_set_on_frame_recv_callback(callbacks, on_frame_recv);
  nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks, on_data_chunk);
  nghttp2_session_callbacks_set_on_stream_close_callback(callbacks, on_stream_close);
  int result = nghttp2_session_server_new(&session->session, callbacks, session);
  nghttp2_session_callbacks_del(callbacks);
  if (result != 0) {
    free(session);
    return JS_ThrowInternalError(ctx, "unable to create an HTTP/2 server session");
  }
  nghttp2_settings_entry settings[1] = {{NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, 100}};
  nghttp2_submit_settings(session->session, NGHTTP2_FLAG_NONE, settings, 1);
  nghttp2_session_send(session->session);
  session->id = ++next_session_id;
  if (session_count == session_cap) {
    size_t cap = session_cap != 0 ? session_cap * 2 : 8;
    h2_session_t **grown = realloc(sessions, cap * sizeof(*grown));
    if (grown == NULL) {
      destroy_session(session);
      return JS_ThrowOutOfMemory(ctx);
    }
    sessions = grown;
    session_cap = cap;
  }
  sessions[session_count++] = session;
  JSValue object = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, object, "id", JS_NewInt64(ctx, (int64_t)session->id));
  JS_SetPropertyStr(ctx, object, "output",
                    JS_NewArrayBufferCopy(ctx, session->output, session->output_len));
  return object;
}

static JSValue native_session_feed(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 2 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "sessionFeed requires (id, data)");
  }
  h2_session_t *session = find_session((uint64_t)id);
  if (session == NULL) {
    return JS_ThrowTypeError(ctx, "invalid HTTP/2 session");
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
  session->output_len = 0;
  free_events(session);
  const uint8_t *cursor = base + offset;
  size_t remaining = length;
  while (remaining > 0) {
    ssize_t consumed = nghttp2_session_mem_recv(session->session, cursor, remaining);
    if (consumed < 0) {
      break;
    }
    cursor += consumed;
    remaining -= (size_t)consumed;
    if (consumed == 0) {
      break;
    }
  }
  nghttp2_session_send(session->session);
  JSValue result = build_result(ctx, session);
  free_events(session);
  return result;
}

static JSValue native_submit_response(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  int32_t stream_id = 0;
  if (argc < 3 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_ThrowTypeError(ctx, "submitResponse requires (id, streamId, headers)");
  }
  JS_ToInt32(ctx, &stream_id, argv[1]);
  h2_session_t *session = find_session((uint64_t)id);
  if (session == NULL) {
    return JS_ThrowTypeError(ctx, "invalid HTTP/2 session");
  }
  JSValue headers_value = argv[2];
  uint32_t header_count = 0;
  JSValue length_value = JS_GetPropertyStr(ctx, headers_value, "length");
  JS_ToUint32(ctx, &header_count, length_value);
  JS_FreeValue(ctx, length_value);
  nghttp2_nv *nv = calloc(header_count != 0 ? header_count : 1, sizeof(*nv));
  if (nv == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  for (uint32_t i = 0; i < header_count; i++) {
    JSValue pair = JS_GetPropertyUint32(ctx, headers_value, i);
    JSValue name = JS_GetPropertyUint32(ctx, pair, 0);
    JSValue value = JS_GetPropertyUint32(ctx, pair, 1);
    size_t name_len = 0;
    size_t value_len = 0;
    const char *name_text = JS_ToCStringLen(ctx, &name_len, name);
    const char *value_text = JS_ToCStringLen(ctx, &value_len, value);
    if (name_text != NULL && value_text != NULL) {
      nv[i].name = (uint8_t *)strndup(name_text, name_len);
      nv[i].value = (uint8_t *)strndup(value_text, value_len);
      nv[i].namelen = name_len;
      nv[i].valuelen = value_len;
      nv[i].flags = NGHTTP2_NV_FLAG_NONE;
    }
    if (name_text != NULL) JS_FreeCString(ctx, name_text);
    if (value_text != NULL) JS_FreeCString(ctx, value_text);
    JS_FreeValue(ctx, name);
    JS_FreeValue(ctx, value);
    JS_FreeValue(ctx, pair);
  }
  h2_body_t *body = NULL;
  if (argc >= 4 && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) {
    size_t offset = 0;
    size_t length = 0;
    size_t element = 0;
    JSValue view = JS_GetTypedArrayBuffer(ctx, argv[3], &offset, &length, &element);
    size_t total = 0;
    uint8_t *base = NULL;
    if (!JS_IsException(view)) {
      base = JS_GetArrayBuffer(ctx, &total, view);
      JS_FreeValue(ctx, view);
    } else {
      JS_FreeValue(ctx, view);
      base = JS_GetArrayBuffer(ctx, &total, argv[3]);
    }
    if (base != NULL && length > 0) {
      body = calloc(1, sizeof(*body));
      if (body != NULL) {
        body->data = malloc(length);
        if (body->data != NULL) {
          memcpy(body->data, base + offset, length);
          body->length = length;
          if (session->body_count == session->body_cap) {
            size_t cap = session->body_cap != 0 ? session->body_cap * 2 : 8;
            h2_body_t **grown = realloc(session->bodies, cap * sizeof(*grown));
            if (grown != NULL) {
              session->bodies = grown;
              session->body_cap = cap;
            }
          }
          session->bodies[session->body_count++] = body;
        } else {
          free(body);
          body = NULL;
        }
      }
    }
  }
  nghttp2_data_provider provider;
  provider.source.ptr = body;
  provider.read_callback = body_read_callback;
  int result = nghttp2_submit_response(session->session, stream_id, nv, header_count,
                                       body != NULL ? &provider : NULL);
  for (uint32_t i = 0; i < header_count; i++) {
    free(nv[i].name);
    free(nv[i].value);
  }
  free(nv);
  if (result != 0) {
    return JS_ThrowInternalError(ctx, "unable to submit the HTTP/2 response");
  }
  session->output_len = 0;
  nghttp2_session_send(session->session);
  JSValue output = JS_NewArrayBufferCopy(ctx, session->output, session->output_len);
  return output;
}

static JSValue native_session_close(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  h2_session_t *session = find_session((uint64_t)id);
  if (session == NULL) {
    return JS_UNDEFINED;
  }
  remove_session(session);
  destroy_session(session);
  return JS_UNDEFINED;
}

static void http2_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = session_count; i > 0; i--) {
    h2_session_t *session = sessions[i - 1];
    if (session->context != context) {
      continue;
    }
    remove_session(session);
    destroy_session(session);
  }
}

int jsrt_http2_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, http2_cleanup, context);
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
  DEFINE("sessionCreate", native_session_create, 0);
  DEFINE("sessionFeed", native_session_feed, 2);
  DEFINE("submitResponse", native_submit_response, 4);
  DEFINE("sessionClose", native_session_close, 1);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_http2", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:http2", jsrt_http2_qbc,
                                      jsrt_http2_qbc_size);
}
