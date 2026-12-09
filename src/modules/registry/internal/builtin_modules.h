/*
 * Builtin module registry (generated glue).
 *
 * jsrt_builtin_modules_install() calls every builtin module subproject's
 * install hook, in the order declared by JSRT_BUILTIN_MODULES in the top-level
 * CMakeLists.txt.
 */
#ifndef JSRT_MODULES_REGISTRY_BUILTIN_MODULES_H
#define JSRT_MODULES_REGISTRY_BUILTIN_MODULES_H

#include "internal/module_system.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_builtin_modules_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_MODULES_REGISTRY_BUILTIN_MODULES_H */
