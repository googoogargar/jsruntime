/* Registers the precompiled node:module_transform builtin module. */
#include "module_transform/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_module_transform_qbc[];
extern const uint32_t jsrt_module_transform_qbc_size;

int jsrt_module_transform_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:module_transform",
                                      jsrt_module_transform_qbc,
                                      jsrt_module_transform_qbc_size);
}
