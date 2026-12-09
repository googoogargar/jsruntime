/* Registers the precompiled node:util builtin module. */
#include "util/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_util_qbc[];
extern const uint32_t jsrt_util_qbc_size;

int jsrt_util_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:util", jsrt_util_qbc,
                                      jsrt_util_qbc_size);
}
