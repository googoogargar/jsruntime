/* Registers the precompiled node:console builtin module. */
#include "console/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_console_qbc[];
extern const uint32_t jsrt_console_qbc_size;

int jsrt_console_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:console", jsrt_console_qbc,
                                      jsrt_console_qbc_size);
}
