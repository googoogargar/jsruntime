/*
 * HTTP/1.1 parser bridge over llhttp.
 *
 * Each connection owns a parser handle. JS feeds socket bytes; the bridge
 * accumulates the request (method, URL, headers, body) and returns it once the
 * message is complete, together with the number of bytes consumed so pipelined
 * data stays with the JS layer. Bodies are buffered whole for the first
 * version (streaming bodies can come with a later parser mode).
 */
#define _GNU_SOURCE
#include "http_parser.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "quickjs.h"

#include <llhttp.h>

typedef struct {
  char *name;
  size_t name_len;
  char *value;
  size_t value_len;
} header_entry_t;

typedef struct {
  uint64_t id;
  llhttp_t parser;
  llhttp_settings_t settings;
  char *url;
  size_t url_len;
  size_t url_cap;
  header_entry_t *headers;
  size_t header_count;
  size_t header_cap;
  header_entry_t *trailers;
  size_t trailer_count;
  size_t trailer_cap;
  bool in_trailers;
  char *field;
  size_t field_len;
  size_t field_cap;
  char *value;
  size_t value_len;
  size_t value_cap;
  unsigned char *body;
  size_t body_len;
  size_t body_cap;
  bool complete;
  bool failed;
  int http_major;
  int http_minor;
  int method;
  bool keep_alive;
} parser_t;

static parser_t **parsers;
static size_t parser_count;
static size_t parser_cap;
static uint64_t next_parser_id;

static parser_t *find_parser(uint64_t id) {
  for (size_t i = 0; i < parser_count; i++) {
    if (parsers[i]->id == id) {
      return parsers[i];
    }
  }
  return NULL;
}

static void remove_parser(parser_t *parser) {
  for (size_t i = 0; i < parser_count; i++) {
    if (parsers[i] != parser) {
      continue;
    }
    parsers[i] = parsers[--parser_count];
    return;
  }
}

static int append_bytes(char **buffer, size_t *length, size_t *capacity,
                        const char *data, size_t count) {
  if (*length + count + 1 > *capacity) {
    size_t target = (*capacity != 0 ? *capacity * 2 : 128);
    while (target < *length + count + 1) {
      target *= 2;
    }
    char *grown = realloc(*buffer, target);
    if (grown == NULL) {
      return -1;
    }
    *buffer = grown;
    *capacity = target;
  }
  memcpy(*buffer + *length, data, count);
  *length += count;
  (*buffer)[*length] = '\0';
  return 0;
}

static int append_unsigned(unsigned char **buffer, size_t *length,
                           size_t *capacity, const char *data, size_t count) {
  if (*length + count + 1 > *capacity) {
    size_t target = (*capacity != 0 ? *capacity * 2 : 128);
    while (target < *length + count + 1) {
      target *= 2;
    }
    unsigned char *grown = realloc(*buffer, target);
    if (grown == NULL) {
      return -1;
    }
    *buffer = grown;
    *capacity = target;
  }
  memcpy(*buffer + *length, data, count);
  *length += count;
  (*buffer)[*length] = 0;
  return 0;
}

static int commit_header(parser_t *parser, bool trailing) {
  if (parser->field == NULL && parser->value == NULL) {
    return 0;
  }
  const char *name = parser->field != NULL ? parser->field : "";
  const char *value = parser->value != NULL ? parser->value : "";
  header_entry_t **entries = trailing ? &parser->trailers : &parser->headers;
  size_t *count = trailing ? &parser->trailer_count : &parser->header_count;
  size_t *capacity = trailing ? &parser->trailer_cap : &parser->header_cap;
  if (*count == *capacity) {
    size_t cap = *capacity != 0 ? *capacity * 2 : 8;
    header_entry_t *grown = realloc(*entries, cap * sizeof(*grown));
    if (grown == NULL) {
      return -1;
    }
    *entries = grown;
    *capacity = cap;
  }
  header_entry_t *entry = &(*entries)[(*count)++];
  entry->name = strdup(name);
  entry->name_len = strlen(name);
  entry->value = strdup(value);
  entry->value_len = strlen(value);
  if (entry->name == NULL || entry->value == NULL) {
    free(entry->name);
    free(entry->value);
    (*count)--;
    return -1;
  }
  parser->field_len = 0;
  parser->value_len = 0;
  if (parser->field != NULL) {
    parser->field[0] = '\0';
  }
  if (parser->value != NULL) {
    parser->value[0] = '\0';
  }
  return 0;
}

static int on_url(llhttp_t *llhttp, const char *at, size_t length) {
  parser_t *parser = llhttp->data;
  return append_bytes(&parser->url, &parser->url_len, &parser->url_cap, at,
                      length);
}

static int on_header_field(llhttp_t *llhttp, const char *at, size_t length) {
  parser_t *parser = llhttp->data;
  /* A new field starts: commit the previous pair if it had a value. */
  if (parser->field_len > 0 && parser->value_len > 0) {
    if (commit_header(parser,
                      parser->in_trailers || (llhttp->flags & F_TRAILING) != 0) != 0) {
      return -1;
    }
  }
  return append_bytes(&parser->field, &parser->field_len, &parser->field_cap,
                      at, length);
}

static int on_header_value(llhttp_t *llhttp, const char *at, size_t length) {
  parser_t *parser = llhttp->data;
  return append_bytes(&parser->value, &parser->value_len, &parser->value_cap,
                      at, length);
}

static int on_headers_complete(llhttp_t *llhttp) {
  parser_t *parser = llhttp->data;
  if (commit_header(parser,
                    parser->in_trailers || (llhttp->flags & F_TRAILING) != 0) != 0) {
    return -1;
  }
  parser->in_trailers = true;
  parser->http_major = llhttp->http_major;
  parser->http_minor = llhttp->http_minor;
  parser->method = (int)llhttp->method;
  parser->keep_alive = llhttp_should_keep_alive(llhttp) != 0;
  return 0;
}

static int on_body(llhttp_t *llhttp, const char *at, size_t length) {
  parser_t *parser = llhttp->data;
  return append_unsigned(&parser->body, &parser->body_len, &parser->body_cap,
                         at, length);
}

static int on_message_complete(llhttp_t *llhttp) {
  parser_t *parser = llhttp->data;
  parser->complete = true;
  /* Pause so execute() stops at this message boundary; the JS layer keeps the
   * remaining bytes for the next request. */
  return HPE_PAUSED;
}

static void reset_state(parser_t *parser) {
  parser->url_len = 0;
  if (parser->url != NULL) {
    parser->url[0] = '\0';
  }
  for (size_t i = 0; i < parser->header_count; i++) {
    free(parser->headers[i].name);
    free(parser->headers[i].value);
  }
  parser->header_count = 0;
  for (size_t i = 0; i < parser->trailer_count; i++) {
    free(parser->trailers[i].name);
    free(parser->trailers[i].value);
  }
  parser->trailer_count = 0;
  parser->field_len = 0;
  parser->value_len = 0;
  if (parser->field != NULL) {
    parser->field[0] = '\0';
  }
  if (parser->value != NULL) {
    parser->value[0] = '\0';
  }
  parser->body_len = 0;
  parser->complete = false;
  parser->failed = false;
  parser->in_trailers = false;
}

static JSValue build_request(JSContext *ctx, parser_t *parser, size_t consumed) {
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "done", JS_TRUE);
  JS_SetPropertyStr(ctx, result, "consumed",
                    JS_NewInt64(ctx, (int64_t)consumed));
  JS_SetPropertyStr(ctx, result, "method",
                    JS_NewString(ctx, llhttp_method_name((llhttp_method_t)parser->method)));
  JS_SetPropertyStr(ctx, result, "url",
                    JS_NewString(ctx, parser->url != NULL ? parser->url : "/"));
  char version[16];
  snprintf(version, sizeof(version), "%d.%d", parser->http_major, parser->http_minor);
  JS_SetPropertyStr(ctx, result, "httpVersion", JS_NewString(ctx, version));
  JS_SetPropertyStr(ctx, result, "keepAlive", JS_NewBool(ctx, parser->keep_alive));
  JS_SetPropertyStr(ctx, result, "upgrade", JS_NewBool(ctx, parser->parser.upgrade != 0));
  JSValue headers = JS_NewArray(ctx);
  for (size_t i = 0; i < parser->header_count; i++) {
    JSValue pair = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, pair, 0,
                         JS_NewString(ctx, parser->headers[i].name));
    JS_SetPropertyUint32(ctx, pair, 1,
                         JS_NewString(ctx, parser->headers[i].value));
    JS_SetPropertyUint32(ctx, headers, (uint32_t)i, pair);
  }
  JS_SetPropertyStr(ctx, result, "headers", headers);
  JSValue trailers = JS_NewArray(ctx);
  for (size_t i = 0; i < parser->trailer_count; i++) {
    JSValue pair = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, pair, 0,
                         JS_NewString(ctx, parser->trailers[i].name));
    JS_SetPropertyUint32(ctx, pair, 1,
                         JS_NewString(ctx, parser->trailers[i].value));
    JS_SetPropertyUint32(ctx, trailers, (uint32_t)i, pair);
  }
  JS_SetPropertyStr(ctx, result, "trailers", trailers);
  JS_SetPropertyStr(ctx, result, "body",
                    JS_NewArrayBufferCopy(ctx, parser->body,
                                          parser->body_len));
  return result;
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

JSValue jsrt_http_parser_create(JSContext *ctx) {
  parser_t *parser = calloc(1, sizeof(*parser));
  if (parser == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  parser->id = ++next_parser_id;
  llhttp_settings_init(&parser->settings);
  parser->settings.on_url = on_url;
  parser->settings.on_header_field = on_header_field;
  parser->settings.on_header_value = on_header_value;
  parser->settings.on_headers_complete = on_headers_complete;
  parser->settings.on_body = on_body;
  parser->settings.on_message_complete = on_message_complete;
  llhttp_init(&parser->parser, HTTP_REQUEST, &parser->settings);
  parser->parser.data = parser;
  if (parser_count == parser_cap) {
    size_t cap = parser_cap != 0 ? parser_cap * 2 : 8;
    parser_t **grown = realloc(parsers, cap * sizeof(*grown));
    if (grown == NULL) {
      free(parser);
      return JS_ThrowOutOfMemory(ctx);
    }
    parsers = grown;
    parser_cap = cap;
  }
  parsers[parser_count++] = parser;
  return JS_NewInt64(ctx, (int64_t)parser->id);
}

JSValue jsrt_http_parser_feed(JSContext *ctx, uint64_t id, const char *data,
                              size_t length) {
  parser_t *parser = find_parser(id);
  if (parser == NULL) {
    return JS_ThrowTypeError(ctx, "invalid HTTP parser handle");
  }
  if (parser->failed) {
    JSValue error = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, error, "error", JS_TRUE);
    JS_SetPropertyStr(ctx, error, "code",
                      JS_NewString(ctx, "HPE_INVALID_STATE"));
    return error;
  }
  /* Accumulators persist across feeds while a message is incomplete; they are
   * cleared after a message completes. */
  llhttp_errno_t err = llhttp_execute(&parser->parser, data, length);
  if (err == HPE_PAUSED && parser->complete) {
    const char *position = llhttp_get_error_pos(&parser->parser);
    size_t consumed = position != NULL && position >= data
                          ? (size_t)(position - data)
                          : length;
    JSValue request = build_request(ctx, parser, consumed);
    /* Prepare for a pipelined follow-up request. */
    reset_state(parser);
    llhttp_init(&parser->parser, HTTP_REQUEST, &parser->settings);
    parser->parser.data = parser;
    return request;
  }
  if (err != HPE_OK) {
    parser->failed = true;
    JSValue error = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, error, "error", JS_TRUE);
    JS_SetPropertyStr(ctx, error, "code",
                      JS_NewString(ctx, llhttp_errno_name(err)));
    const char *reason = llhttp_get_error_reason(&parser->parser);
    JS_SetPropertyStr(ctx, error, "message",
                      JS_NewString(ctx, reason != NULL ? reason : "parse error"));
    return error;
  }
  JSValue pending = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, pending, "done", JS_FALSE);
  JS_SetPropertyStr(ctx, pending, "consumed", JS_NewInt64(ctx, (int64_t)length));
  return pending;
}

void jsrt_http_parser_destroy(uint64_t id) {
  parser_t *parser = find_parser(id);
  if (parser == NULL) {
    return;
  }
  for (size_t i = 0; i < parser->header_count; i++) {
    free(parser->headers[i].name);
    free(parser->headers[i].value);
  }
  free(parser->headers);
  free(parser->url);
  free(parser->field);
  free(parser->value);
  free(parser->body);
  remove_parser(parser);
  free(parser);
}

void jsrt_http_parser_cleanup(jsrt_context_t *context) {
  (void)context;
  while (parser_count > 0) {
    jsrt_http_parser_destroy(parsers[parser_count - 1]->id);
  }
}
