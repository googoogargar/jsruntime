/* Registers the precompiled node:inspector builtin module. */
#include "inspector/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_inspector_qbc[];
extern const uint32_t jsrt_inspector_qbc_size;

int jsrt_inspector_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:inspector", jsrt_inspector_qbc,
                                      jsrt_inspector_qbc_size);
}
