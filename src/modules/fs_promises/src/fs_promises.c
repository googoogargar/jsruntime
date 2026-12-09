/* Registers the precompiled node:fs/promises builtin module. */
#include "fs_promises/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_fs_promises_qbc[];
extern const uint32_t jsrt_fs_promises_qbc_size;

int jsrt_fs_promises_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:fs/promises",
                                      jsrt_fs_promises_qbc,
                                      jsrt_fs_promises_qbc_size);
}
