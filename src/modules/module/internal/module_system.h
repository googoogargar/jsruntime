/*
 * Module system (internal API).
 *
 * The loader itself is JavaScript (js/loader.js, precompiled to bytecode); this
 * C side provides the filesystem/compiler primitives it needs, the builtin
 * registry that module subprojects populate, and the entry point for loading a
 * main CommonJS module.
 */
#ifndef JSRT_RUNTIME_MODULE_SYSTEM_H
#define JSRT_RUNTIME_MODULE_SYSTEM_H

#include "context.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install the module system into a context (called once by jsrt_context_new).
 * Returns 0 on success, -1 when an exception was raised. */
JSRT_INTERNAL_API int jsrt_module_install(jsrt_context_t *context);

/* Register a builtin module's exports. `name` should be canonical, e.g.
 * "node:assert"; both "node:assert" and "assert" resolve to it. The context
 * keeps its own reference to `exports`; the caller retains ownership. */
JSRT_INTERNAL_API int jsrt_module_register_builtin(jsrt_context_t *context,
                                                   const char *name,
                                                   JSValue exports);

/* --- Lazy builtin modules ------------------------------------------------ */

/* Loads (and registers) a builtin module on first use. Returns 0 on success. */
typedef int (*jsrt_builtin_provider_fn)(jsrt_context_t *context);

/* Declare a builtin module without evaluating it. The provider runs the first
 * time the module is required (or one of its lazy globals is touched), which
 * keeps runtime startup independent of the number of builtin modules. */
JSRT_INTERNAL_API int jsrt_module_register_provider(
    jsrt_context_t *context, const char *name, jsrt_builtin_provider_fn load);

/* True when the provider for `name` has already been evaluated. */
JSRT_INTERNAL_API bool jsrt_module_is_builtin_loaded(jsrt_context_t *context,
                                                     const char *name);

/* Load `filename` (absolute, or relative to the current directory) as the main
 * CommonJS module and return its exports. Returns JS_EXCEPTION when the module
 * cannot be loaded; the exception is set on the context. */
JSRT_INTERNAL_API JSValue jsrt_module_load_transform_main(jsrt_context_t *context,
                                                         const char *filename);
JSRT_INTERNAL_API JSValue jsrt_module_load_main(jsrt_context_t *context,
                                                const char *filename);

#ifdef __cplusplus
}
#endif

#endif /* JSRT_RUNTIME_MODULE_SYSTEM_H */
