/*
 * HTTP client JNI bridge (OkHttp) internal API.
 */
#ifndef JSRT_MODULES_HTTP_CLIENT_H
#define JSRT_MODULES_HTTP_CLIENT_H

#include "context.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Adds the native `request` primitive to the __jsrt_http object. */
void jsrt_http_client_install(jsrt_context_t *context, JSContext *ctx,
                              JSValueConst native);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_MODULES_HTTP_CLIENT_H */
