/* Registers the precompiled node:readline/promises builtin module. */
#include "readline_promises/module.h"
#include "internal/builtin_module.h"
extern const uint8_t jsrt_readline_promises_qbc[];
extern const uint32_t jsrt_readline_promises_qbc_size;
int jsrt_readline_promises_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:readline/promises",
                                      jsrt_readline_promises_qbc,
                                      jsrt_readline_promises_qbc_size);
}
