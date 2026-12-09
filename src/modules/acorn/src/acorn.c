/* Registers the precompiled acorn bundle. */
#include "acorn/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_acorn_qbc[];
extern const uint32_t jsrt_acorn_qbc_size;

int jsrt_acorn_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:acorn", jsrt_acorn_qbc,
                                      jsrt_acorn_qbc_size);
}
