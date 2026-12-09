/* Registers the precompiled node:readline builtin module. */
#include "readline/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_readline_qbc[];
extern const uint32_t jsrt_readline_qbc_size;

int jsrt_readline_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:readline", jsrt_readline_qbc,
                                      jsrt_readline_qbc_size);
}
