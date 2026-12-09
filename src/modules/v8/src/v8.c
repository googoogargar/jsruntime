/* Registers the precompiled node:v8 builtin module. */
#include "v8/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_v8_qbc[];
extern const uint32_t jsrt_v8_qbc_size;

int jsrt_v8_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:v8", jsrt_v8_qbc,
                                      jsrt_v8_qbc_size);
}
