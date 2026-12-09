/*
 * ShadowRealm installation (internal).
 */
#ifndef JSRT_RUNTIME_SHADOWREALM_H
#define JSRT_RUNTIME_SHADOWREALM_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install the ShadowRealm intrinsic into js_ctx. owner is the runtime context
 * that owns every realm created from js_ctx and later frees their contexts. */
void jsrt_shadowrealm_install(jsrt_context_t *owner, JSContext *js_ctx);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_RUNTIME_SHADOWREALM_H */
