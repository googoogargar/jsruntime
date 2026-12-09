/* Registers the precompiled acorn + acorn-typescript bundle. */
#include "acorn_typescript/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_acorn_typescript_qbc[];
extern const uint32_t jsrt_acorn_typescript_qbc_size;

int jsrt_acorn_typescript_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:acorn_typescript",
                                      jsrt_acorn_typescript_qbc,
                                      jsrt_acorn_typescript_qbc_size);
}
