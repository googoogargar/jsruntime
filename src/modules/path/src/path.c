/* Registers the precompiled node:path builtin module. */
#include "path/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_path_qbc[];
extern const uint32_t jsrt_path_qbc_size;

int jsrt_path_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:path", jsrt_path_qbc,
                                      jsrt_path_qbc_size);
}
