/*
 * node:url native bridge (C interface used by the module install glue).
 */
#ifndef JSRT_MODULES_URL_NATIVE_H
#define JSRT_MODULES_URL_NATIVE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install the __jsrt_url native object (ada-backed URL handle helpers). */
int jsrt_url_native_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_MODULES_URL_NATIVE_H */
