/* Registers the precompiled node:constants builtin module. */
#include "constants/module.h"
#include "internal/builtin_module.h"
extern const uint8_t jsrt_constants_qbc[];
extern const uint32_t jsrt_constants_qbc_size;
int jsrt_constants_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:constants", jsrt_constants_qbc,
                                      jsrt_constants_qbc_size);
}
