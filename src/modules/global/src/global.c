/* Registers the precompiled node:global builtin module. */
#include "global/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_global_qbc[];
extern const uint32_t jsrt_global_qbc_size;

int jsrt_global_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:global", jsrt_global_qbc,
                                      jsrt_global_qbc_size);
}
