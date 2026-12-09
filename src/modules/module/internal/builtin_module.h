/*
 * Builtin module registration helper.
 *
 * Builtin module sources are normal CommonJS files; the build precompiles them
 * with the CommonJS wrapper (jsrt_precompile_cjs_js), so the bytecode evaluates
 * to a function. This helper evaluates that function with a fresh module
 * object, runs it, and registers the resulting exports under "node:<name>".
 */
#ifndef JSRT_RUNTIME_BUILTIN_MODULE_H
#define JSRT_RUNTIME_BUILTIN_MODULE_H

#include <stdint.h>

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Evaluate a precompiled CommonJS builtin module and register its exports.
 * `name` is the canonical builtin name, e.g. "node:events".
 * Returns 0 on success, -1 when evaluation failed (exception set). */
JSRT_INTERNAL_API int jsrt_builtin_module_register(jsrt_context_t *context,
                                                   const char *name,
                                                   const uint8_t *bytecode,
                                                   uint32_t bytecode_size);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_RUNTIME_BUILTIN_MODULE_H */
