/*
 * HTTP/1.1 parser bridge (llhttp) internal API.
 */
#ifndef JSRT_MODULES_HTTP_PARSER_H
#define JSRT_MODULES_HTTP_PARSER_H

#include <stddef.h>
#include <stdint.h>

#include "context.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

JSValue jsrt_http_parser_create(JSContext *ctx);
JSValue jsrt_http_parser_feed(JSContext *ctx, uint64_t id, const char *data,
                              size_t length);
void jsrt_http_parser_destroy(uint64_t id);
void jsrt_http_parser_cleanup(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_MODULES_HTTP_PARSER_H */
