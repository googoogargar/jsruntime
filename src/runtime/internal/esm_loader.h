/* Native ES module loader (QuickJS module mechanism). */
#ifndef JSRT_ESM_LOADER_H
#define JSRT_ESM_LOADER_H

#include "context.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

void jsrt_esm_install(jsrt_context_t *context);
JSValue jsrt_esm_load(jsrt_context_t *context, const char *filename);

#ifdef __cplusplus
}
#endif

#endif
