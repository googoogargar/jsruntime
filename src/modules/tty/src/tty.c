/* Registers the precompiled node:tty builtin module. */
#include "tty/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_tty_qbc[];
extern const uint32_t jsrt_tty_qbc_size;

int jsrt_tty_install(jsrt_context_t *context) {
  return jsrt_builtin_module_register(context, "node:tty", jsrt_tty_qbc,
                                      jsrt_tty_qbc_size);
}
