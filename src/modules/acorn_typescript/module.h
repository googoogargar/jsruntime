/* node:acorn_typescript builtin module (bundled parser + TS plugin). */
#ifndef JSRT_MODULES_ACORN_TYPESCRIPT_H
#define JSRT_MODULES_ACORN_TYPESCRIPT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_acorn_typescript_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
