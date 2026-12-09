/* Registers the precompiled minimatch bundle. */
#include "minimatch/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_minimatch_qbc[];
extern const uint32_t jsrt_minimatch_qbc_size;

int jsrt_minimatch_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:minimatch", jsrt_minimatch_qbc,
                                      jsrt_minimatch_qbc_size);
}
